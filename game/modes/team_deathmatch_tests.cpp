#include <kinetik/game/team_deathmatch.hpp>

#include <cstdio>
#include <cstdlib>
#include <limits>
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
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 1>{1}}; });
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 2>{0, 2}}; });
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 2>{1, 1}}; });
    rejects([&] { TeamDeathmatch{settings, std::array<SeatId, 2>{2, 1}}; });
}

void scoring()
{
    TeamDeathmatch match{MatchConfig::parse("10,2,1"), std::array<SeatId, 3>{2, 7, 15}};
    const auto& victim = match.players().at(7);
    auto unexpected = [](SeatId) -> bool { throw std::runtime_error{"Unexpected spawn request"}; };
    match.advance(unexpected);
    check(match.phase() == Phase::waiting && match.remaining().count() == 600 &&
          !match.damage(2, 7, 100) && victim.life == 0, "Waiting changed game state");
    match.start();
    check(!match.damage(2, 2, 10) && !match.damage(2, 15, 100) && !match.damage(1, 7, 10) &&
          !match.damage(2, 3, 10) && !match.damage(2, 7, 0), "Invalid event affected game state");
    check(match.damage(2, 7, 40) && victim.health == 60 && match.scores()[0] == 0 && victim.life == 0,
          "Nonfatal damage");
    check(match.damage(15, 7, 60) && !match.active(7) && !victim.health && match.scores()[0] == 1 &&
          victim.respawnIn.count() == 60 && victim.life == 0, "Team score or spawn deadline");
    check(!match.damage(2, 7, 100) && !match.damage(7, 2, 100), "Dead seat participated");
    for (int i = 0; i < 59; ++i) match.advance(unexpected);
    check(victim.respawnIn.count() == 1 && !match.active(7) && victim.life == 0, "Early respawn");
    match.advance([](SeatId id) { check(id == 7, "Wrong spawn"); return false; });
    check(victim.respawnIn.count() == 1 && !match.active(7) && victim.life == 0, "Blocked spawn changed life");
    match.advance([](SeatId id) { return id == 7; });
    check(match.active(7) && victim.health == 100 && !victim.respawnIn.count() && victim.life == 1, "Respawn failed");
    check(match.damage(2, 7, std::numeric_limits<unsigned>::max()) && match.phase() == Phase::finished &&
          match.scores()[0] == 2 && match.scores()[1] == 0, "Score limit");
    const auto time = match.remaining();
    match.start();
    match.advance(unexpected);
    check(!match.damage(2, 7, 100) && match.phase() == Phase::finished && match.remaining() == time && victim.life == 1,
          "Finished match restarted");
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
} // namespace

int main() try {
    configuration();
    scoring();
    consecutiveRespawns();
    timeout();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return EXIT_FAILURE;
}
