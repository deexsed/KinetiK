#include <kinetik/network/replication.hpp>

#include <stdexcept>

using namespace kinetik::network;

void require(bool value)
{
    if (!value) {
        throw std::runtime_error{"Replication invariant failed"};
    }
}

int main()
{
    InputQueue queue;
    queue.receive({{{2, {.throttle = 1, .interact = true}}}});
    require(queue.consume() == Command{} && queue.processed() == 0);
    queue.receive({{{1, {.throttle = -1, .interact = false}}, {2, {.throttle = 0, .interact = false}}}});
    require(queue.consume() == Command{1, {.throttle = -1, .interact = false}});
    require(queue.consume() == Command{2, {.throttle = 1, .interact = true}});
    queue.receive({{{2, {.throttle = 1, .interact = true}}, {3 + inputWindow, {.throttle = 1, .interact = false}}}});
    require(queue.duplicates() == 2 && queue.rejected() == 1 && queue.consume() == Command{});
    queue.receive({{{11, {.throttle = 1, .interact = false}}}});
    require(queue.consume() == Command{} && queue.processed() == 3 && queue.gaps() == 1);
    for (std::uint32_t sequence = 4; sequence < 200; ++sequence) {
        queue.receive({{{sequence, {.throttle = 1, .interact = false}}}});
        require(queue.consume().sequence == sequence);
    }
    InputQueue suppressed;
    suppressed.receive({{{2, {.throttle = 1, .interact = true}}}});
    suppressed.neutralizePending();
    suppressed.receive({{{1, {.throttle = 1}}, {2, {.interact = true}}, {3, {.interact = true}}}});
    require(suppressed.consume() == Command{1, {}} && suppressed.processed() == 1);
    require(suppressed.consume() == Command{2, {}} && suppressed.processed() == 2);
    require(suppressed.consume() == Command{3, {.interact = true}} && suppressed.processed() == 3);

    // Lost packets first delivered by redundant history after the next spawn.
    InputQueue lives;
    const Command fresh{4, {.throttle = 1, .interact = true}, 2};
    lives.receive({{{1, {.throttle = 1}}, {2, {.throttle = 1}, 1}, {3, {.interact = true}, 1}, fresh}}, 2);
    for (unsigned i = 1; i < 4; ++i) {
        require(lives.consume(2) == Command{i, {}} && lives.processed() == i);
    }
    require(lives.consume(2) == fresh);
    // A future tag received early cannot grant access when the epoch catches up.
    lives.receive({{{5, {.interact = true}, 3}, {6, {.throttle = 1}, 2}}}, 2);
    require(lives.consume(3) == Command{5, {}} && lives.consume(3) == Command{6, {}});
    lives.receive({{{7, {.interact = true}, 3}}}, std::nullopt);
    require(lives.consume(3) == Command{7, {}});
    lives.receive({{{8, {.interact = true}, 3}}}, 3);
    require(lives.consume(std::nullopt) == Command{8, {}});

    kinetik::serialization::MapPackage map{};
    for (unsigned i = 1; i <= maxActors + 1; ++i) {
        map.entityIds.push_back({std::byte(i)});
        kinetik::serialization::MapBody body{};
        body.entityId = map.entityIds.back();
        if (i != 1) {
            body.motion = kinetik::world::MotionType::kinematic;
        }
        map.bodies.push_back(body);
    }
    const Roster roster{map};
    require(roster.seat == 2 && roster.actors.size() == maxActors);
    Snapshot snapshot;
    for (auto id : roster.actors) {
        snapshot.actors.push_back(Actor{id});
    }
    require(roster.matches(snapshot));
    snapshot.actors.front().id = 1;
    require(!roster.matches(snapshot));
    map.bodies.front().motion = kinetik::world::MotionType::dynamic;
    try {
        const Roster oversized{map};
    } catch (const std::runtime_error&) {
        return 0;
    }
    return 1;
}
