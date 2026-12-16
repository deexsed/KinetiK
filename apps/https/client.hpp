#pragma once

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace kinetik::https {

inline void checkCurl(CURLcode code)
{
    if (code != CURLE_OK) {
        throw std::runtime_error{std::string{"HTTPS request: "} + curl_easy_strerror(code)};
    }
}

struct CurlRuntime {
    CurlRuntime()
    {
        // Disable libcurl's optional TLS key log before creating any TLS session.
#ifdef _WIN32
        if (_wputenv_s(L"SSLKEYLOGFILE", L"") != 0) {
#else
        if (unsetenv("SSLKEYLOGFILE") != 0) {
#endif
            throw std::runtime_error{"Cannot disable the TLS key log"};
        }
        checkCurl(curl_global_init(CURL_GLOBAL_DEFAULT));
    }
    ~CurlRuntime() { curl_global_cleanup(); }
    CurlRuntime(const CurlRuntime&) = delete;
    CurlRuntime& operator=(const CurlRuntime&) = delete;
};

using CurlUrl = std::unique_ptr<CURLU, decltype(&curl_url_cleanup)>;

inline CurlUrl endpoint(const char* input, const char* path)
{
    constexpr std::string_view scheme = "https://";
    const std::string_view origin{input};
    auto authority = origin.substr(std::min(origin.size(), scheme.size()));
    if (authority.ends_with('/')) authority.remove_suffix(1);
    if (!origin.starts_with(scheme) || origin.size() > 2048 || authority.empty() ||
        authority.find_first_of("/@?#\\%") != authority.npos ||
        !std::ranges::all_of(authority, [](unsigned char c) { return c > 0x20 && c < 0x7f; })) {
        throw std::invalid_argument{"Expected an HTTPS origin without credentials, a path, query or fragment"};
    }
    CurlUrl url{curl_url(), curl_url_cleanup};
    if (!url || curl_url_set(url.get(), CURLUPART_URL, input, CURLU_DISALLOW_USER) != CURLUE_OK ||
        curl_url_set(url.get(), CURLUPART_PATH, path, 0) != CURLUE_OK) {
        throw std::invalid_argument{"Invalid HTTPS origin"};
    }
    return url;
}

inline void requireCredentialFile(const char* file)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(file), error)) {
        throw std::invalid_argument{"Expected an accessible PEM file"};
    }
}

struct Response {
    std::vector<char> body;
    long status{};
    CURLcode code{};

    std::size_t bytes{};
    std::size_t headers{};
    bool headersTooLarge{};
    bool bodyTooLarge{};

    [[nodiscard]] std::string_view content() const { return {body.data(), bytes}; }

    static std::size_t readBody(char* data, std::size_t element, std::size_t count, void* user) noexcept
    {
        auto& response = *static_cast<Response*>(user);
        if (element != 1 || count > response.body.size() - response.bytes) {
            response.bodyTooLarge = true;
            return CURL_WRITEFUNC_ERROR;
        }
        std::memcpy(response.body.data() + response.bytes, data, count);
        response.bytes += count;
        return count;
    }

    static std::size_t readHeader(char*, std::size_t element, std::size_t count, void* user) noexcept
    {
        constexpr std::size_t maxHeaders = 16 * 1024;
        auto& response = *static_cast<Response*>(user);
        if (element != 1 || count > maxHeaders - response.headers) {
            response.headersTooLarge = true;
            return CURL_WRITEFUNC_ERROR;
        }
        response.headers += count;
        return count;
    }
};

struct SlistCloser {
    void operator()(curl_slist* list) const noexcept { curl_slist_free_all(list); }
};

// libcurl includes the TLS handshake in the connection deadline (ms).
// Account workers also run scrypt, so queued handshakes can wait for two
// batches of registrations. The total post deadline still bounds each call.
enum class ConnectTimeout : long { accounts = 4000, results = 1500 };

// Requires an enclosing CurlRuntime. One caller at a time, no automatic
// redirects or retries. Callers supply a fixed path and response limit.
class Client {
public:
    Client(const char* origin, const char* path, const char* ca, const char* mediaType,
           std::size_t limit, ConnectTimeout connectTimeout)
        : url_{endpoint(origin, path)}, response_{std::vector<char>(limit)}, easy_{curl_easy_init(), curl_easy_cleanup}
    {
        if (!easy_) throw std::runtime_error{"Cannot initialize the HTTPS client"};
        if (!(curl_version_info(CURLVERSION_NOW)->features & CURL_VERSION_ASYNCHDNS)) {
            throw std::runtime_error{"HTTPS requires libcurl with a deadline-aware DNS resolver"};
        }
        requireCredentialFile(ca);
        header(std::string{"Content-Type: "} + mediaType);
        header(std::string{"Accept: "} + mediaType);
        header("Expect:");
        set(CURLOPT_CURLU, url_.get());
        set(CURLOPT_PROTOCOLS_STR, "https");
        set(CURLOPT_PROXY, "");
        set(CURLOPT_FOLLOWLOCATION, 0L);
        set(CURLOPT_SSL_VERIFYPEER, 1L);
        set(CURLOPT_SSL_VERIFYHOST, 2L);
        set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
        set(CURLOPT_CAINFO, ca);
#ifndef _WIN32
        // Schannel accepts CA files but has no directory-based trust store.
        set(CURLOPT_CAPATH, static_cast<const char*>(nullptr));
#endif
        set(CURLOPT_NOSIGNAL, 1L);
        set(CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(connectTimeout));
        set(CURLOPT_HTTP_CONTENT_DECODING, 0L);
        set(CURLOPT_WRITEDATA, &response_);
        set(CURLOPT_HEADERDATA, &response_);
        set(CURLOPT_WRITEFUNCTION, Response::readBody);
        set(CURLOPT_HEADERFUNCTION, Response::readHeader);
        set(CURLOPT_POST, 1L);
    }

    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void certificate(const char* cert, const char* key)
    {
        requireCredentialFile(cert);
        requireCredentialFile(key);
        set(CURLOPT_SSLCERTTYPE, "PEM");
        set(CURLOPT_SSLCERT, cert);
        set(CURLOPT_SSLKEYTYPE, "PEM");
        set(CURLOPT_SSLKEY, key);
        set(CURLOPT_KEYPASSWD, "");
    }

    void bearer(const std::string& token)
    {
        if (token.size() != 64 || token.find_first_not_of("0123456789abcdef") != token.npos) {
            throw std::invalid_argument{"Invalid session token"};
        }
        header("Authorization: Bearer " + token);
    }

    // Response and content remain valid until the next post or destruction.
    // Callers decide which transfer failures and statuses permit a retry.
    [[nodiscard]] const Response& post(std::string_view body, std::chrono::milliseconds timeout)
    {
        if (timeout.count() <= 0) throw std::invalid_argument{"Expected a positive timeout"};
        response_.bytes = response_.headers = 0;
        response_.headersTooLarge = response_.bodyTooLarge = false;
        set(CURLOPT_HTTPHEADER, headers_.get());
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
        set(CURLOPT_COPYPOSTFIELDS, body.data());
        set(CURLOPT_TIMEOUT_MS, static_cast<long>(timeout.count()));
        response_.code = curl_easy_perform(easy_.get());
        checkCurl(curl_easy_getinfo(easy_.get(), CURLINFO_RESPONSE_CODE, &response_.status));
        if (response_.headersTooLarge) throw std::runtime_error{"HTTPS response headers exceed the limit"};
        return response_;
    }

    [[nodiscard]] curl_off_t retrySeconds() const
    {
        curl_off_t seconds{};
        checkCurl(curl_easy_getinfo(easy_.get(), CURLINFO_RETRY_AFTER, &seconds));
        return seconds;
    }

    void verifyType(std::string_view mediaType) const
    {
        curl_header* type{};
        curl_header* encoding{};
        if (curl_easy_header(easy_.get(), "Content-Type", 0, CURLH_HEADER, -1, &type) != CURLHE_OK ||
            type->amount != 1 || std::string_view{type->value} != mediaType ||
            curl_easy_header(easy_.get(), "Content-Encoding", 0, CURLH_HEADER, -1, &encoding) != CURLHE_MISSING) {
            throw std::runtime_error{"Unexpected HTTPS response media type or content encoding"};
        }
    }

private:
    void header(const std::string& value)
    {
        auto* appended = curl_slist_append(headers_.get(), value.c_str());
        if (!appended) throw std::runtime_error{"Cannot prepare HTTPS headers"};
        headers_.release();
        headers_.reset(appended);
    }

    void set(CURLoption option, auto value) { checkCurl(curl_easy_setopt(easy_.get(), option, value)); }

    CurlUrl url_;
    std::unique_ptr<curl_slist, SlistCloser> headers_;
    Response response_;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy_;
};

} // namespace kinetik::https
