#include "driver.hpp"

#include <kinetik/game/admission.hpp>
#include <kinetik/network/client.hpp>
#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/serialization/kpak.hpp>

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    using namespace kinetik;
    using namespace std::chrono_literals;
    if (argc != 4 && !((argc == 6 || argc == 8) && network::asciiArgument(argv[4]) == "--lineup" &&
                       (argc == 6 || network::asciiArgument(argv[6]) == "--ticket"))) {
        throw std::invalid_argument{"Usage: kinetik-bot <client-package> <ip:port> <seat> [--lineup <file> [--ticket <file>]]"};
    }
    const auto endpoint = network::asciiArgument(argv[2]);
    const auto id = network::asciiArgument(argv[3]);
    const auto end = id.data() + id.size();
    network::NetworkId seat{};
    const auto [cursor, error] = std::from_chars(id.data(), end, seat);
    if (error != std::errc{} || cursor != end || !seat) throw std::invalid_argument{"Invalid bot seat"};
    const serialization::MapSource source{std::filesystem::path{argv[1]}, serialization::MapTarget::client};
    network::SessionContent content;
    game::Weapon weapon;
    if (argc >= 6) {
        const auto lineup = game::loadLineup(argv[5], source.manifest());
        const auto& profile = lineup.driver(source.manifest(), seat);
        weapon = profile.weapon;
        const auto proof = argc == 8 ? game::ticketProof(argv[7], lineup) : lineup.sessionRevision;
        content = {proof, profile.tuning.maxSpeed};
        std::cout << "profile=" << profile.name << " role=" << profile.role() << '\n';
    }
    bots::Driver bot{source.manifest(), source.collision(), seat, weapon};
    network::Client client{source.manifest(), endpoint.c_str(), seat, content};
    physics::VehicleControl input{};
    std::uint64_t sequence{}, generation{};
    bool waiting = false;
    unsigned actions{};
    for (;;) {
        client.update(input);
        input.interact = false;
        const auto& frame = client.latest();
        if (client.ready() && sequence != frame.sequence) {
            sequence = frame.sequence;
            if (generation != client.generation()) {
                bot.updateNavigation([&](const core::Uuid& part) { return client.destroyed(part); });
                generation = client.generation();
            }
            input = bot.drive(frame);
            actions += input.interact;
            if (!waiting && frame.match->phase == network::MatchPhase::waiting) {
                waiting = true;
                std::cout << "seat=" << seat << " waiting=1" << std::endl;
            }
            if (frame.match->phase == network::MatchPhase::finished) {
                const auto scores = frame.match->scores;
                if (!client.leave()) throw std::runtime_error{"Server did not confirm bot departure"};
                std::cout << "seat=" << seat << " score=" << scores[0] << ':' << scores[1]
                          << " generation=" << generation << " actions=" << actions << " result=passed\n";
                return EXIT_SUCCESS;
            }
        }
        std::this_thread::sleep_for(2ms);
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
