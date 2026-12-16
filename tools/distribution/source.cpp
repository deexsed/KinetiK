#include "source.hpp"
#include "response.hpp"

#include <windows.h>
#include <winhttp.h>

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
                                    nullptr, &status, &size, nullptr), "Missing HTTP status");
        std::array<wchar_t, 128> buffer{};
        if (status == 206) {
            size = sizeof buffer;
            require(WinHttpQueryHeaders(request_.get(), WINHTTP_QUERY_CONTENT_RANGE, nullptr,
                                        buffer.data(), &size, nullptr), "Missing HTTP range");
        }
        const auto length = status == 206 ? size / sizeof(wchar_t) : 0;
        start = responseOffset(status, {buffer.data(), length}, offset, expected);
    }

    std::size_t read(std::span<char> block)
    {
        DWORD count{};
        require(Clock::now() < until_ && WinHttpReadData(request_.get(), block.data(),
                                                        static_cast<DWORD>(block.size()), &count),
                "HTTPS transfer interrupted");
        return count;
    }

    std::uint64_t start{};
private:
    using Clock = std::chrono::steady_clock;
    const Clock::time_point until_ = Clock::now() + std::chrono::minutes{30};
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
    std::array<char, maxEnvelope> block;
    while (const auto count = request.read(block)) {
        require(count <= maxEnvelope - result.size(), "Response exceeds declared size");
        result.append(block.data(), count);
    }
    return result;
}

bool Source::download(const File& file, const fs::path& destination, std::uint64_t offset) const
{
    require(offset < file.bytes, "Invalid resume offset");
    if (origin_.empty()) {
        const auto objects = directory_ / "objects";
        checkDirectory(objects);
        const auto object = objects / file.hash;
        checkFile(object);
        std::ifstream input{object, std::ios::binary};
        input.seekg(static_cast<std::streamoff>(offset));
        require(input.good(), "Cannot read object from local mirror");
        return writeObject(destination, file.bytes, offset, [&](std::span<char> block) {
            input.read(block.data(), static_cast<std::streamsize>(block.size()));
            require(!input.bad(), "Local transfer interrupted");
            return static_cast<std::size_t>(input.gcount());
        });
    }
    Request request{origin_ + L"objects/" + std::wstring{file.hash.begin(), file.hash.end()}, offset, file.bytes};
    return writeObject(destination, file.bytes, request.start, [&](std::span<char> block) { return request.read(block); });
}

} // namespace kinetik::distribution
