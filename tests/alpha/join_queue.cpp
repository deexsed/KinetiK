#include "api.hpp"
#include <kinetik/release.hpp>

#include <future>
#include <iostream>
#include <thread>

namespace {
using namespace kinetik::client;
using namespace std::chrono_literals;

void check(bool success, const char* error)
{
    if (!success) throw std::runtime_error{error};
}

void checkRetries()
{
    for (const auto lease : {0s, 3s, 60s, 120s}) {
        std::chrono::steady_clock::duration elapsed{};
        unsigned requests{}, notices{};
        const auto result = joinQueue({}, [&] {
            ++requests;
            if (elapsed < lease) throw ActiveAssignment{};
            return 42;
        }, [&] { ++notices; }, [&](std::stop_token, auto delay) {
            check(delay == (elapsed < 4s ? 1s : 5s), "Unexpected retry interval");
            elapsed += delay;
        });
        check(notices == (lease > 0s ? 1u : 0u), "Repeated or missing notice");
        check(lease <= 60s ? result == 42 : !result, "Incorrect lease handling");
        check(elapsed <= 65s && requests <= 17, "Exceeded retry budget");
    }
    unsigned issued{};
    try {
        (void)joinQueue({}, [&]() -> int { ++issued; throw TemporaryFailure{}; }, [] {});
        throw std::runtime_error{"Uncertain ticket outcome ignored"};
    } catch (const TemporaryFailure&) {
        check(issued == 1, "Repeated a non-idempotent request");
    }

    std::promise<void> waiting;
    auto started = waiting.get_future();
    unsigned attempts{};
    std::jthread worker([&](std::stop_token stop) {
        (void)joinQueue(stop, [&]() -> int { ++attempts; throw ActiveAssignment{}; },
                        [&] { waiting.set_value(); });
    });
    started.get();
    worker.request_stop();
    worker.join();
    check(attempts == 1, "Cancellation issued another ticket request");
}

// The operator supplies an isolated account with an existing, expiring assignment.
void checkInstalled(const fs::path& root)
{
    (void)kinetik::distribution::verify(root);
    const kinetik::https::CurlRuntime runtime;
    const Api api{root};
    std::string token;
    check(bool(std::getline(std::cin, token)) && !token.empty(), "Expected session on stdin");
    const auto metadata = readObject(root / "maps/depot/map.json");
    const Json body{{"map","depot"},{"revision",metadata.at("revision")},
                    {"protocol",kinetik::contracts::protocolVersion}};
    unsigned attempts{};
    const auto ticket = joinQueue({}, [&] {
        ++attempts;
        return api.post("/v1/join",body,token);
    }, [] { std::cout << "waiting_for_lease=1" << std::endl; });
    check(ticket.has_value(), "Lease did not expire");
    const Json key{{"ticketId",ticket->at("ticketId")}};
    const auto state = api.post("/v1/poll",key,token).at("state");
    check(api.post("/v1/cancel",key,token).at("ok") == true, "Cancellation failed");
    check(state == "queued" && attempts > 1, "Expected a conflict followed by a queued ticket");
    std::cout << "attempts=" << attempts << " queued=1 cancelled=1\n";
}
} // namespace

int wmain(int argc, wchar_t** argv) try
{
    if (argc == 1) checkRetries();
    else if (argc == 3 && std::wstring_view{argv[1]} == L"rejoin") checkInstalled(argv[2]);
    else return 2;
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
} catch (...) {
    return 1;
}
