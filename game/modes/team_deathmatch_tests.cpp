#include <kinetik/game/team_deathmatch.hpp>
#include <kinetik/game/pulse.hpp>

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {
using namespace kinetik::game;
using kinetik::core::SimulationTicks;

void check(bool value, const char* error)
{
    if (!value) throw std::runtime_error{error};
}

void rejects(auto&& operation)
{
    try {
        operation();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"Accepted invalid mode settings or roster"};
}

void configuration()
{
    for (const auto text : {"", "1", "1,2", "1,2,3,", "1,,3", "1,2,0", "0,1,1", "1,0,1",
                            "-1,2,1", "1,1,+2", "1,1,1 ", "1,1,601", "1,1001,1", "3601,1,1", "1,65537,1"}) {
        rejects([&] { static_cast<void>(MatchConfig::parse(text)); });
    }
    const auto settings = MatchConfig::parse("3600,1000,600");
    check(settings.duration.count() == 216000 && settings.scoreLimit == 1000 &&
          settings.respawnDelay.count() == 36000, "Configuration units");
    rejects([] { MatchConfig{SimulationTicks{59}, 2, SimulationTicks{60}}.validate(); });
    const TeamDeathmatch match{settings, std::array<SeatId, 2>{1, 2}};
    check(match.config().duration == settings.duration && match.config().scoreLimit == settings.scoreLimit &&
          match.config().respawnDelay == settings.respawnDelay, "Match did not expose its configuration");
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 1>{1}}; });
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 2>{0, 2}}; });
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 2>{1, 1}}; });
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 2>{2, 1}}; });
}

void scoring()
{
    TeamDeathmatch match{MatchConfig::parse("10,2,1"), std::array<SeatId, 4>{2, 7, 15, 20}};
    const auto& attacker = match.players().at(2);
    const auto& victim = match.players().at(7);
    const auto& ally = match.players().at(15);
    auto unexpected = [](SeatId) -> bool { throw std::runtime_error{"Unexpected spawn request"}; };
    match.advance(unexpected);
    check(match.phase() == Phase::waiting && match.remaining().count() == 600 &&
          !match.damage(2, 7, 100) && victim.life == 0 && !attacker.damageDealt && !attacker.kills,
          "Waiting changed game state");
    match.start();
    check(!match.damage(2, 2, 10) && !match.damage(2, 15, 100) && !match.damage(1, 7, 10) &&
          !match.damage(2, 3, 10) && !match.damage(2, 7, 0), "Invalid event affected game state");
    check(match.damage(2, 7, 40) && victim.health == 60 && match.scores()[0] == 0 && victim.life == 0 &&
          attacker.damageDealt == 40 && !attacker.kills,
          "Nonfatal damage");
    check(match.damage(15, 7, 80) && !match.active(7) && !victim.health && match.scores()[0] == 1 &&
          victim.respawnIn.count() == 60 && victim.life == 0 && ally.damageDealt == 60 && ally.kills == 1 &&
          attacker.damageDealt == 40 && !attacker.kills, "Overkill or attribution changed individual stats");
    check(!match.damage(15, 7, 80) && !match.damage(7, 2, 100) && ally.damageDealt == 60 && ally.kills == 1 &&
          !victim.damageDealt && !victim.kills, "Repeated lethal hit or input from a dead player changed stats");
    for (int i = 0; i < 59; ++i) match.advance(unexpected);
    check(victim.respawnIn.count() == 1 && !match.active(7) && victim.life == 0, "Early respawn");
    match.advance([](SeatId id) { check(id == 7, "Wrong spawn"); return false; });
    check(victim.respawnIn.count() == 1 && !match.active(7) && victim.life == 0, "Blocked spawn changed life");
    match.advance([](SeatId id) { return id == 7; });
    check(match.active(7) && victim.health == 100 && !victim.respawnIn.count() && victim.life == 1, "Respawn failed");
    check(match.damage(2, 7, std::numeric_limits<unsigned>::max()) && match.phase() == Phase::finished &&
          match.scores()[0] == 2 && match.scores()[1] == 0 && attacker.damageDealt == 140 && attacker.kills == 1,
          "Score limit or lethal damage accounting");
    const auto time = match.remaining();
    match.start();
    match.advance(unexpected);
    check(!match.damage(2, 20, 100) && !match.damage(2, 7, 100) && match.phase() == Phase::finished &&
          match.remaining() == time && victim.life == 1 && attacker.damageDealt == 140 && attacker.kills == 1 &&
          ally.damageDealt == 60 && ally.kills == 1, "Finished match changed its results");
}

void consecutiveRespawns()
{
    TeamDeathmatch match{MatchConfig::parse("10,3,1"), std::array<SeatId, 2>{1, 2}};
    const auto& victim = match.players().at(2);
    match.start();
    for (const auto previous : {0, 1}) {
        check(match.damage(1, 2, 100) && victim.life == previous, "A kill advanced the respawn count");
        for (int i = 0; i < 60; ++i) {
            match.advance([](SeatId seat) { return seat == 2; });
        }
        check(victim.life == previous + 1 && victim.health == 100 && victim.team == 1 && match.players().at(1).life == 0,
              "Successful respawn did not advance exactly one player's life");
    }
}

void statisticsSurviveRespawn()
{
    TeamDeathmatch match{MatchConfig::parse("10,3,1"), std::array<SeatId, 3>{1, 2, 3}};
    const auto& player = match.players().at(1);
    match.start();
    check(match.damage(1, 2, 100), "Player did not score its first kill");
    for (int i = 0; i < 60; ++i) match.advance([](SeatId) { return true; });
    check(match.damage(2, 1, 100) && !player.health && player.damageDealt == 100 && player.kills == 1,
          "Death changed individual stats");
    for (int i = 0; i < 60; ++i) match.advance([](SeatId) { return true; });
    check(player.health == 100 && player.life == 1 && player.damageDealt == 100 && player.kills == 1,
          "Respawn changed individual stats");
    check(match.damage(1, 2, 100) && player.damageDealt == 200 && player.kills == 2,
          "A player could not add to their stats after respawning");
}

void timeout()
{
    for (const bool draw : {false, true}) {
        TeamDeathmatch match{MatchConfig::parse("1,2,1"), std::array<SeatId, 2>{1, 2}};
        match.start();
        if (!draw) check(match.damage(2, 1, 100), "Second team could not score");
        for (int i = 0; i < 60; ++i) {
            check(match.phase() == Phase::playing, "Premature timeout");
            match.advance([](SeatId) -> bool { throw std::runtime_error{"Respawn on final tick"}; });
        }
        check(match.phase() == Phase::finished && !match.remaining().count() &&
              match.scores()[0] == 0 && match.scores()[1] == (draw ? 0 : 1), "Wrong timed result");
    }
}

void pulseDirection()
{
    constexpr float turn = std::numbers::pi_v<float> / 2;
    // A rotated vehicle with different width and length, far from the origin.
    const std::array<double, 16> pose{0,0,2,0, 0,1,0,0, -3,0,0,0, 40,1,2,1};
    const auto straight = Pulse::displacement(pose, 0);
    check(straight == std::array{Pulse::range, 0.f, 0.f}, "Pulse ignored chassis heading");
    for (const float side : {-1.f, 1.f}) {
        const auto lateral = Pulse::displacement(pose, side * turn);
        check(std::abs(lateral[0]) < 0.00001f && lateral[1] == 0 && lateral[2] == side * Pulse::range,
              "Pulse direction disagrees with local yaw");
        const auto diagonal = Pulse::displacement(pose, side * turn / 2);
        check(std::abs(diagonal[0] - side * diagonal[2]) < 0.00001f &&
              std::abs(std::hypot(diagonal[0], diagonal[2]) - Pulse::range) < 0.00001f,
              "Visual scale changed pulse direction or range");
    }
    rejects([&] { (void)Pulse::displacement({}, 0); });
    rejects([&] { (void)Pulse::displacement(pose, std::numeric_limits<float>::quiet_NaN()); });
}

void finalTick()
{
    // Seats are sparse and all odd. Teams must follow roster order, not ID parity.
    constexpr std::array<SeatId, 4> seats{3, 7, 11, 15};
    for (const bool decidingPoint : {false, true}) {
        TeamDeathmatch match{MatchConfig::parse("2,2,1"), seats};
        match.start();
        check(match.damage(3, 7, 100) && match.damage(15, 11, 100), "Both teams must be able to score");
        for (int tick = 1; tick < 120; ++tick) {
            match.advance([](SeatId id) { return id == 11; });
        }
        check(match.remaining().count() == 1 && !match.active(7) && match.active(11) &&
              match.players().at(7).respawnIn.count() == 1 && match.players().at(11).life == 1,
              "Blocked respawn affected the other team or the match clock");
        if (decidingPoint) {
            check(match.damage(15, 3, 100) && match.phase() == Phase::finished,
                  "Deciding point on the last playable tick did not end the match immediately");
        }
        match.advance([](SeatId) -> bool { throw std::runtime_error{"Blocked spawn retried at match end"}; });
        check(match.phase() == Phase::finished && match.scores()[0] == 1 &&
              match.scores()[1] == (decidingPoint ? 2 : 1) && match.remaining().count() == (decidingPoint ? 1u : 0u),
              "Incorrect final score or termination reason");
        check(!match.damage(11, 15, 100) && match.players().at(15).health == 100 &&
              match.players().at(15).kills == match.scores()[1] && match.players().at(7).life == 0,
              "Final player statistics changed after the match");
    }
}
void respawnShield()
{
    constexpr std::array<SeatId, 2> seats{3, 7};
    const auto config = MatchConfig::parse("60,3,1");
    for (const auto input : {"", "1", "0,50", "601,50", "1,0", "1,100", "1,50,", "1,-1", "1,5x"}) {
        rejects([&] { (void)RespawnShield::parse(input); });
    }
    rejects([&] { (void)MatchConfig::parse("60,65537,1"); });
    rejects([&] { TeamDeathmatch invalid{config, seats, RespawnShield{SimulationTicks{1}, 50}}; });

    TeamDeathmatch match{config, seats, RespawnShield::parse("1,50")};
    const auto& target = match.players().at(7);
    match.start();
    check(match.damage(3, 7, 100) && !target.health, "Shield applied to initial spawn");
    for (int i = 0; i < 125; ++i) match.advance([](SeatId) { return false; });
    check(!target.life && !match.active(7), "Blocked spawn activated a player");
    match.advance([](SeatId) { return true; });
    check(target.life == 1 && match.damage(3, 7, 51) && target.health == 74, "First shield tick or rounding");
    check(match.damage(7, 3, 10) && match.players().at(3).health == 90, "Shield leaked to another seat");
    for (int i = 0; i < 59; ++i) match.advance([](SeatId) { return false; });
    check(match.damage(3, 7, 50) && target.health == 49, "Shield expired early");
    match.advance([](SeatId) { return false; });
    check(match.damage(3, 7, 49) && !target.health && match.players().at(3).damageDealt == 200,
          "Shield outlived its duration or inflated damage statistics");
    for (int i = 0; i < 60; ++i) match.advance([](SeatId) { return true; });
    check(target.life == 2 && match.damage(3, 7, 50) && target.health == 75, "Shield failed to renew");
    check(match.damage(3, 7, std::numeric_limits<unsigned>::max()) && match.phase() == Phase::finished &&
          match.players().at(3).damageDealt == 300, "Protected final elimination or damage cap");
}
} // namespace

int main() try {
    configuration();
    respawnShield();
    scoring();
    consecutiveRespawns();
    statisticsSurviveRespawn();
    timeout();
    finalTick();
    pulseDirection();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return EXIT_FAILURE;
}
