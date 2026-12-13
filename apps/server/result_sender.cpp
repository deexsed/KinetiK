#include "result_contract.hpp"
#include "result_message.hpp"
#include "result_queue.hpp"

#include <curl/curl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

namespace {

using namespace std::chrono_literals;
using kinetik::core::MonotonicClock;
using kinetik::server::MatchResult;
using kinetik::server::ResultQueue;

using kinetik::results::mediaType;
constexpr std::size_t maxHeaders = 16 * 1024;
constexpr unsigned maxRecords = 100;
constexpr unsigned maxAttempts = 3;
constexpr auto deadlineBudget = 60s;

void checkCurl(CURLcode code)
{
    if (code != CURLE_OK) {
        throw std::runtime_error{std::string{"HTTPS sender: "} + curl_easy_strerror(code)};
    }
}

struct CurlRuntime {
    CurlRuntime()
    {
        // Disable libcurl's optional TLS key log before creating any TLS session.
        if (unsetenv("SSLKEYLOGFILE") != 0) {
            throw std::runtime_error{"Cannot disable the TLS key log"};
        }
        checkCurl(curl_global_init(CURL_GLOBAL_DEFAULT));
    }
    ~CurlRuntime() { curl_global_cleanup(); }
    CurlRuntime(const CurlRuntime&) = delete;
    CurlRuntime& operator=(const CurlRuntime&) = delete;
};

using CurlUrl = std::unique_ptr<CURLU, decltype(&curl_url_cleanup)>;

CurlUrl endpoint(const char* input)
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
        curl_url_set(url.get(), CURLUPART_PATH, kinetik::results::endpoint, 0) != CURLUE_OK) {
        throw std::invalid_argument{"Invalid HTTPS origin"};
    }
    return url;
}

void requireCredentialFile(const char* file)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        throw std::invalid_argument{"Expected accessible PEM files for the CA, client certificate and client key"};
    }
}

struct Response {
    std::array<char, kinetik::results::maxReceiptBytes> body{};
    std::size_t bytes{};
    std::size_t headers{};
    bool headersTooLarge{};
    bool bodyTooLarge{};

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
        auto& response = *static_cast<Response*>(user);
        if (element != 1 || count > maxHeaders - response.headers) {
            response.headersTooLarge = true;
            return CURL_WRITEFUNC_ERROR;
        }
        response.headers += count;
        return count;
    }
};

bool transientStatus(long status)
{
    return status == 408 || status == 425 || status == 429 || status == 500 || status == 502 ||
           status == 503 || status == 504;
}

bool transientTransfer(CURLcode code)
{
    return code == CURLE_COULDNT_RESOLVE_HOST || code == CURLE_COULDNT_CONNECT || code == CURLE_OPERATION_TIMEDOUT ||
           code == CURLE_SEND_ERROR || code == CURLE_RECV_ERROR || code == CURLE_GOT_NOTHING || code == CURLE_PARTIAL_FILE ||
           code == CURLE_HTTP2 || code == CURLE_HTTP2_STREAM;
}

struct SlistCloser {
    void operator()(curl_slist* list) const noexcept { curl_slist_free_all(list); }
};

class Sender {
public:
    Sender(const char* origin, const char* ca, const char* cert, const char* key)
        : url_{endpoint(origin)}, easy_{curl_easy_init(), curl_easy_cleanup}
    {
        if (!easy_) throw std::runtime_error{"Cannot initialize the HTTPS sender"};
        if (!(curl_version_info(CURLVERSION_NOW)->features & CURL_VERSION_ASYNCHDNS)) {
            throw std::runtime_error{"Result sender requires libcurl with a deadline-aware DNS resolver"};
        }
        requireCredentialFile(ca);
        requireCredentialFile(cert);
        requireCredentialFile(key);
        for (const auto& header : {std::string{"Content-Type: "} + mediaType, std::string{"Accept: "} + mediaType,
                                   std::string{"Expect:"}}) {
            auto* appended = curl_slist_append(headers_.get(), header.c_str());
            if (!appended) throw std::runtime_error{"Cannot prepare HTTPS headers"};
            headers_.release();
            headers_.reset(appended);
        }
        set(CURLOPT_CURLU, url_.get());
        set(CURLOPT_PROTOCOLS_STR, "https");
        set(CURLOPT_PROXY, "");
        set(CURLOPT_FOLLOWLOCATION, 0L);
        set(CURLOPT_SSL_VERIFYPEER, 1L);
        set(CURLOPT_SSL_VERIFYHOST, 2L);
        set(CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_2));
        set(CURLOPT_CAINFO, ca);
        set(CURLOPT_CAPATH, static_cast<const char*>(nullptr));
        set(CURLOPT_SSLCERTTYPE, "PEM");
        set(CURLOPT_SSLCERT, cert);
        set(CURLOPT_SSLKEYTYPE, "PEM");
        set(CURLOPT_SSLKEY, key);
        set(CURLOPT_KEYPASSWD, "");
        set(CURLOPT_NOSIGNAL, 1L);
        set(CURLOPT_CONNECTTIMEOUT_MS, 1500L);
        set(CURLOPT_HTTP_CONTENT_DECODING, 0L);
        set(CURLOPT_HTTPHEADER, headers_.get());
        set(CURLOPT_WRITEFUNCTION, Response::readBody);
        set(CURLOPT_HEADERFUNCTION, Response::readHeader);
        set(CURLOPT_POST, 1L);
    }

    void send(const MatchResult& record, MonotonicClock::time_point deadline)
    {
        const auto wire = kinetik::server::resultMessage(record);
        if (wire.empty() || wire.size() > kinetik::results::maxPayloadBytes) {
            throw std::runtime_error{"Encoded match result exceeds the transport bounds"};
        }
        const std::string_view id{reinterpret_cast<const char*>(record.matchId.data()), record.matchId.size()};
        const auto expected = kinetik::results::makeReceipt(id, wire);
        if (expected.empty() || expected.size() > kinetik::results::maxReceiptBytes) {
            throw std::runtime_error{"Expected receipt exceeds the transport bounds"};
        }
        set(CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(wire.size()));
        set(CURLOPT_COPYPOSTFIELDS, wire.data());

        for (unsigned attempt = 0; attempt < maxAttempts; ++attempt) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - MonotonicClock::now());
            if (left <= 0ms) throw std::runtime_error{"Result sender deadline exceeded"};
            auto& response = response_;
            response = {};
            set(CURLOPT_TIMEOUT_MS, static_cast<long>(std::min(left, 4000ms).count()));
            set(CURLOPT_WRITEDATA, &response);
            set(CURLOPT_HEADERDATA, &response);
            const auto code = curl_easy_perform(easy_.get());
            long status{};
            checkCurl(curl_easy_getinfo(easy_.get(), CURLINFO_RESPONSE_CODE, &status));
            if (response.headersTooLarge) throw std::runtime_error{"HTTPS response headers exceed the limit"};
            if (code == CURLE_OK && status == 200) {
                verifyReceipt(response, expected);
                return;
            }
            if (response.bodyTooLarge && (status < 300 || !transientStatus(status))) {
                throw std::runtime_error{"HTTPS response body exceeds the receipt limit"};
            }
            if (code != CURLE_OK && !transientTransfer(code) && !response.bodyTooLarge) checkCurl(code);
            if (status != 0 && status != 200 && !transientStatus(status)) {
                throw std::runtime_error{"Permanent HTTPS response status " + std::to_string(status)};
            }
            if (attempt + 1 == maxAttempts) {
                throw std::runtime_error{status != 0 && status != 200
                    ? "Transient HTTPS response status persisted after retries: " + std::to_string(status)
                    : std::string{"HTTPS transfer failed after retries: "} + curl_easy_strerror(code)};
            }
            auto delay = 250ms * (1u << attempt);
            if (status == 429 || status == 503) {
                curl_off_t retrySeconds{};
                checkCurl(curl_easy_getinfo(easy_.get(), CURLINFO_RETRY_AFTER, &retrySeconds));
                if (retrySeconds > 5) throw std::runtime_error{"Backend requested a retry outside the sender's backoff budget"};
                delay = std::max(delay, std::chrono::milliseconds{1000 * retrySeconds});
            }
            if (MonotonicClock::now() + delay >= deadline) throw std::runtime_error{"Result sender deadline exceeded"};
            std::this_thread::sleep_for(delay);
        }
    }

private:
    void set(CURLoption option, auto value) { checkCurl(curl_easy_setopt(easy_.get(), option, value)); }

    void verifyReceipt(const Response& response, std::string_view expected) const
    {
        curl_header* type{};
        curl_header* encoding{};
        if (curl_easy_header(easy_.get(), "Content-Type", 0, CURLH_HEADER, -1, &type) != CURLHE_OK ||
            type->amount != 1 || std::string_view{type->value} != mediaType ||
            curl_easy_header(easy_.get(), "Content-Encoding", 0, CURLH_HEADER, -1, &encoding) != CURLHE_MISSING) {
            throw std::runtime_error{"Unexpected HTTPS receipt media type or content encoding"};
        }
        if (std::string_view{response.body.data(), response.bytes} != expected) {
            throw std::runtime_error{"HTTPS receipt does not confirm the exact match result"};
        }
    }

    CurlUrl url_;
    std::unique_ptr<curl_slist, SlistCloser> headers_;
    Response response_;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> easy_;
};

} // namespace

int main(int argc, char** argv) try
{
    if (argc != 6) {
        throw std::invalid_argument{"Usage: kinetik-result-sender <database> <https-origin> <ca.pem> <client.pem> <client.key>"};
    }
    const CurlRuntime curl;
    Sender sender{argv[2], argv[3], argv[4], argv[5]};
    ResultQueue queue{argv[1], ResultQueue::Access::existing};
    const auto deadline = MonotonicClock::now() + deadlineBudget;
    unsigned sent = 0;
    for (; sent < maxRecords; ++sent) {
        const auto next = queue.next();
        if (!next) break;
        sender.send(*next, deadline);
        if (!queue.acknowledge(*next)) throw std::runtime_error{"Confirmed result changed or left the queue"};
    }
    std::cout << "results_acknowledged=" << sent << '\n';
    if (queue.next()) throw std::runtime_error{"Match result backlog remains"};
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
