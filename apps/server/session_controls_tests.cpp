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
    auto order = server::contactOrder({});
    server::resolveControls(commands, &match, order, unexpected);
    require(commands.front().control.throttle == 1, "Driver did not move before departure");
    commands.front().driver = nullptr;
    server::resolveControls(commands, &match, order, unexpected);
    require(commands.front().control == physics::VehicleControl{.brake = 1} && driver.queue.processed() == 1,
            "Vacant seat consumed a queued command or failed to brake");
}

void laterContact(bool endsMatch)
{
    const std::array<game::SeatId, 3> ids{1, 2, 3};
    game::TeamDeathmatch match{game::MatchConfig::parse(endsMatch ? "60,1,1" : "60,2,1"), ids};
    match.start();
    auto victim = endsMatch ? 3u : 1u;
    require(match.damage(2, victim, 50), "Target must have 50 HP before this tick");
    if (endsMatch) require(match.damage(3, 2, 50), "Second target must have 50 HP");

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
    auto order = server::contactOrder({});
    server::resolveControls(commands, &match, order, [&](auto seat, auto&, const auto&) {
        ++contacts;
        if (endsMatch && seat == 3) victim = 2;
        require((seat == 2 || (endsMatch && seat == 3)) && match.damage(seat, victim, 50),
                "Inactive player attempted a contact");
    });
    require(contacts == 1 && match.scores()[victim % 2] == 1 && match.players().at(victim).health == 0,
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
void simultaneousContacts(bool endsMatch)
{
    const std::array<game::SeatId, 2> ids{1, 2};
    std::array<unsigned, 2> wins{};
    for (unsigned n = 0; n < 256; ++n) {
        core::Uuid uuid{};
        uuid.back() = static_cast<std::byte>(n);
        auto order = server::contactOrder(uuid);
        game::TeamDeathmatch match{game::MatchConfig::parse(endsMatch ? "60,1,1" : "60,2,1"), ids};
        match.start();
        require(match.damage(1, 2, 50) && match.damage(2, 1, 50), "Both seats must be at 50 HP");
        std::array<server::DriverInput, 2> drivers{};
        std::array<server::SeatCommand, 2> commands{{{1, &drivers[0]}, {2, &drivers[1]}}};
        for (auto& driver : drivers) driver.queue.receive({{{1, {.interact = true}, 1}}}, 1);
        unsigned winner{};
        server::resolveControls(commands, &match, order, [&](auto seat, auto&, const auto&) {
            require(!winner && match.damage(seat, 3 - seat, 50), "Late interaction after elimination");
            winner = seat;
        });
        require(winner && match.scores()[winner - 1] == 1 && match.scores()[2 - winner] == 0,
                "Exactly one team must score");
        require((match.phase() == game::Phase::finished) == endsMatch, "Incorrect score limit");
        for (auto seat : ids) {
            const auto& command = commands[seat - 1];
            require(command.id == seat && command.driver->queue.processed() == 1, "Seat order or ACK changed");
            if (endsMatch || seat != winner)
                require(command.control == physics::VehicleControl{.brake = 1}, "Inactive seat retained control");
        }
        ++wins[winner - 1];
    }
    require(wins[0] >= 96 && wins[1] >= 96, "Simultaneous contacts favor one seat");
}
} // namespace

int main()
{
    vacantSeat();
    laterContact(false);
    laterContact(true);
    simultaneousContacts(false);
    simultaneousContacts(true);
}
