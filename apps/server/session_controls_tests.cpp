#include "session_controls.hpp"

#include <array>
#include <stdexcept>

namespace {
using namespace kinetik;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error{message};
}

void vacantSeat()
{
    const std::array<game::SeatId, 2> ids{1, 2};
    game::TeamDeathmatch match{game::MatchConfig::parse("60,2,1"), ids};
    match.start();
    server::DriverInput driver;
    driver.queue.receive({{{1, {.throttle = 1}, 1}, {2, {.interact = true}, 1}}}, 1);
    std::array<server::SeatCommand, 1> commands{{{1, &driver}}};
    const auto unexpected = [](auto...) { throw std::runtime_error{"Unexpected interaction"}; };
    server::resolveControls(commands, &match, unexpected);
    require(commands.front().control.throttle == 1, "Driver did not move before departure");
    commands.front().driver = nullptr;
    server::resolveControls(commands, &match, unexpected);
    require(commands.front().control == physics::VehicleControl{.brake = 1} && driver.queue.processed() == 1,
            "Vacant seat consumed a queued command or failed to brake");
}

void laterContact(bool endsMatch)
{
    const std::array<game::SeatId, 3> ids{1, 2, 3};
    game::TeamDeathmatch match{game::MatchConfig::parse(endsMatch ? "60,1,1" : "60,2,1"), ids};
    match.start();
    const auto victim = endsMatch ? 3u : 1u;
    require(match.damage(2, victim, 50), "Target must have 50 HP before this tick");

    std::array<server::DriverInput, 3> drivers{};
    std::array<server::SeatCommand, 3> commands{};
    constexpr physics::VehicleControl moving{.throttle = 1, .turret = 1};
    constexpr physics::VehicleControl braking{.brake = 1};
    for (const auto seat : ids) {
        auto& driver = drivers[seat - 1];
        commands[seat - 1] = {seat, &driver};
        auto input = moving;
        input.interact = seat == 2 || (endsMatch && seat == 3);
        driver.queue.receive({{{1, input, 1}, {2, moving, 1}}}, 1);
        driver.feedback = network::ContactFeedback::hit;
    }
    unsigned contacts{};
    server::resolveControls(commands, &match, [&](auto seat, auto&, const auto&) {
        ++contacts;
        require(seat == 2 && match.damage(seat, victim, 50), "Inactive player attempted a contact");
    });
    require(contacts == 1 && match.scores()[1] == 1 && match.players().at(victim).health == 0,
            "One lethal contact must score once");
    require((match.phase() == game::Phase::finished) == endsMatch, "Unexpected match phase");
    for (const auto& command : commands) {
        require(command.driver->queue.processed() == 1, "Input ACK did not advance exactly once");
        if (endsMatch || command.id == victim) {
            require(command.control == braking && command.driver->feedback == network::ContactFeedback::none,
                    "Stale motion or feedback survived a later seat's contact");
            require(command.driver->queue.consume(1).control == physics::VehicleControl{},
                    "Queued motion survived loss of control");
        } else {
            require(command.control.throttle == 1 && command.control.turret == 1, "Active driver lost control");
        }
    }
}
} // namespace

int main()
{
    vacantSeat();
    laterContact(false);
    laterContact(true);
}
