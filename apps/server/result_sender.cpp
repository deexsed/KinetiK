#include "result_contract.hpp"
#include "result_message.hpp"
#include "result_queue.hpp"

#include "../https/client.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

using namespace std::chrono_literals;
using kinetik::core::MonotonicClock;
using kinetik::server::MatchResult;
using kinetik::server::ResultQueue;

using kinetik::results::mediaType;
using kinetik::https::Client;
using kinetik::https::CurlRuntime;
using kinetik::https::checkCurl;
constexpr unsigned maxRecords = 100;
constexpr unsigned maxAttempts = 3;
constexpr auto deadlineBudget = 60s;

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

class Sender {
public:
    Sender(const char* origin, const char* ca, const char* cert, const char* key)
        : client_{origin, kinetik::results::endpoint, ca, mediaType, kinetik::results::maxReceiptBytes,
                  kinetik::https::ConnectTimeout::results}
    {
        client_.certificate(cert, key);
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
        for (unsigned attempt = 0; attempt < maxAttempts; ++attempt) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - MonotonicClock::now());
            if (left <= 0ms) throw std::runtime_error{"Result sender deadline exceeded"};
            const auto& response = client_.post(wire, std::min(left, 4000ms));
            const auto status = response.status;
            const auto code = response.code;
            if (code == CURLE_OK && status == 200) {
                client_.verifyType(mediaType);
                if (response.content() != expected) {
                    throw std::runtime_error{"HTTPS receipt does not confirm the exact match result"};
                }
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
                const auto retrySeconds = client_.retrySeconds();
                if (retrySeconds > 5) throw std::runtime_error{"Backend requested a retry outside the sender's backoff budget"};
                delay = std::max(delay, std::chrono::milliseconds{1000 * retrySeconds});
            }
            if (MonotonicClock::now() + delay >= deadline) throw std::runtime_error{"Result sender deadline exceeded"};
            std::this_thread::sleep_for(delay);
        }
    }

private:
    Client client_;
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
