#include "source.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <fstream>
#include <memory>

namespace kinetik::distribution {
namespace {
using Internet = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;

class Request {
public:
    explicit Request(const std::wstring& address, std::uint64_t offset, std::uint64_t expected)
    {
        URL_COMPONENTS url{};
        url.dwStructSize = sizeof url;
        url.dwHostNameLength = url.dwUrlPathLength = url.dwExtraInfoLength =
            url.dwUserNameLength = url.dwPasswordLength = static_cast<DWORD>(-1);
        require(WinHttpCrackUrl(address.c_str(), 0, 0, &url) && url.nScheme == INTERNET_SCHEME_HTTPS &&
                    url.dwHostNameLength && !url.dwUserNameLength && !url.dwPasswordLength && !url.dwExtraInfoLength,
                "Expected an HTTPS feed without user information, query or fragment");
        const std::wstring host{url.lpszHostName, url.dwHostNameLength};
        const std::wstring path{url.lpszUrlPath, url.dwUrlPathLength};
        session_.reset(WinHttpOpen(L"KinetiK/1", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0));
        require(session_ && WinHttpSetTimeouts(session_.get(), 5000, 5000, 10000, 15000), "Cannot initialize HTTPS");
        DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
        require(WinHttpSetOption(session_.get(), WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof protocols),
                "Cannot require TLS 1.2 or newer");
        connection_.reset(WinHttpConnect(session_.get(), host.c_str(), url.nPort, 0));
        require(connection_ != nullptr, "Cannot connect to feed");
        request_.reset(WinHttpOpenRequest(connection_.get(), L"GET", path.c_str(), nullptr, nullptr, nullptr,
                                         WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
        DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
        require(request_ && WinHttpSetOption(request_.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof disabled),
                "Cannot configure HTTPS request");
        std::wstring headers = L"Accept-Encoding: identity\r\n";
        if (offset) headers += L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n";
        if (!WinHttpSendRequest(request_.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                                nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request_.get(), nullptr)) {
            const auto error = GetLastError();
            throw std::runtime_error{"HTTPS request failed (WinHTTP " + std::to_string(error) + ")"};
        }
        DWORD status{}, size = sizeof status;
        require(WinHttpQueryHeaders(request_.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    nullptr, &status, &size, nullptr) && (status == 200 || (offset && status == 206)),
                "Unexpected HTTP response");
        if (status == 206) {
            const auto range = L"bytes " + std::to_wstring(offset) + L"-" + std::to_wstring(expected - 1) + L"/" +
                               std::to_wstring(expected);
            std::array<wchar_t, 128> buffer{};
            size = sizeof buffer;
            require(WinHttpQueryHeaders(request_.get(), WINHTTP_QUERY_CONTENT_RANGE, nullptr,
                                        buffer.data(), &size, nullptr) &&
                        std::wstring_view{buffer.data(), size / sizeof(wchar_t)} == range,
                    "Unexpected HTTP range");
            resumed = true;
        }
    }

    void read(std::uint64_t limit, auto&& write)
    {
        using Clock = std::chrono::steady_clock;
        const auto until = Clock::now() + std::chrono::minutes{30};
        std::array<char, 65536> block;
        DWORD count{};
        do {
            require(Clock::now() < until && WinHttpReadData(request_.get(), block.data(),
                                                           static_cast<DWORD>(block.size()), &count),
                    "HTTPS transfer interrupted");
            require(count <= limit, "Response exceeds declared size");
            if (count) write(std::string_view{block.data(), count});
            limit -= count;
        } while (count);
    }

    bool resumed{};
private:
    Internet session_{nullptr, WinHttpCloseHandle};
    Internet connection_{nullptr, WinHttpCloseHandle};
    Internet request_{nullptr, WinHttpCloseHandle};
};

} // namespace

Source::Source(std::wstring_view source)
{
    require(!source.empty() && source.size() <= 2048, "Invalid source");
    if (source.starts_with(L"https://")) {
        require(source.find_first_of(L"\\?#@") == source.npos, "Unsupported HTTPS origin");
        origin_ = source;
        if (!origin_.ends_with('/')) origin_ += L'/';
    } else {
        require(!source.contains(L"://"), "Expected local directory or HTTPS");
        directory_ = fs::absolute(source);
        require(directory_.root_name().native().size() == 2, "Expected local mirror");
        checkDirectory(directory_);
    }
}

std::string Source::manifest(std::string_view channel) const
{
    require(validChannel(channel), "Invalid feed channel");
    const std::string name = std::string{channel} + ".krel";
    if (origin_.empty()) return readSmall(directory_ / name, maxEnvelope);
    Request request{origin_ + std::wstring{name.begin(), name.end()}, 0, 0};
    std::string result;
    request.read(maxEnvelope, [&](std::string_view block) { result += block; });
    return result;
}

void Source::download(const File& file, const fs::path& destination, std::uint64_t offset) const
{
    require(offset < file.bytes, "Invalid resume offset");
    std::ofstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    const auto start = [&](bool resume) {
        stream.open(destination, std::ios::binary | (resume ? std::ios::app : std::ios::trunc));
    };
    const auto write = [&](std::string_view block) {
        stream.write(block.data(), static_cast<std::streamsize>(block.size()));
    };
    if (origin_.empty()) {
        const auto objects = directory_ / "objects";
        checkDirectory(objects);
        const auto object = objects / file.hash;
        checkFile(object);
        std::ifstream input{object, std::ios::binary};
        input.seekg(static_cast<std::streamoff>(offset));
        require(input.good(), "Cannot read object from local mirror");
        start(offset != 0);
        std::array<char, 65536> block;
        auto remaining = file.bytes - offset;
        while (remaining) {
            const auto size = static_cast<std::streamsize>(std::min<std::uint64_t>(remaining, block.size()));
            input.read(block.data(), size);
            if (input.gcount()) write({block.data(), static_cast<std::size_t>(input.gcount())});
            require(input.gcount() == size, "Local transfer interrupted");
            remaining -= static_cast<std::uint64_t>(size);
        }
        require(input.peek() == EOF, "Oversized local object");
    } else {
        Request request{origin_ + L"objects/" + std::wstring{file.hash.begin(), file.hash.end()}, offset, file.bytes};
        start(request.resumed);
        request.read(file.bytes - (request.resumed ? offset : 0), write);
    }
    stream.close();
}

} // namespace kinetik::distribution
