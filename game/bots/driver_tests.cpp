#include "driver.hpp"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
using namespace kinetik;

void require(bool condition, const char* failure)
{
    if (!condition) throw std::runtime_error{failure};
}

network::Actor actor(network::NetworkId id, float x, float z, std::uint8_t team)
{
    network::Actor a{};
    a.id = id;
    a.position = {x, 1, z};
    a.vehicle.emplace();
    a.participant = network::Participant{team, 100};
    return a;
}

void checkTraffic()
{
    serialization::MapPackage map{};
    serialization::CollisionAsset collision{};
    for (unsigned i = 1; i <= 4; ++i) {
        const core::Uuid id{static_cast<std::byte>(i)};
        map.entityIds.push_back(id);
        map.bodies.push_back({id, world::MotionType::dynamic, 1, false, 0});
        collision.boxes.push_back({id, {0, 1, static_cast<float>(i * 4)}, {0.8f, 0.5f, 1.5f}, {0, 0, 0, 1}});
    }
    bots::Driver driver{map, collision, 1};
    network::Snapshot frame{};
    frame.match.emplace();
    frame.match->phase = network::MatchPhase::playing;
    frame.actors = {actor(1, 0, 8, 0), actor(2, 0, -8, 1), actor(3, 0, 2, 0), actor(4, 18, 8, 1)};
    const auto alternate = driver.drive(frame);
    require(!alternate.interact && alternate.turret > 0 && alternate.steering > 0,
            "Bot ignored a visible opponent while a teammate blocked the nearer one");
    frame.actors.back().participant->health = 0;
    ++frame.tick;
    const auto detour = driver.drive(frame);
    require(!detour.interact && detour.steering != 0 && detour.brake == 0,
            "Bot drove into its teammate instead of routing around it");
    frame.actors[2].participant->health = 0;
    ++frame.tick;
    const auto wreck = driver.drive(frame);
    require(!wreck.interact && wreck.steering != 0, "Bot ignored a disabled chassis");
    frame.actors[2].position[0] = 9;
    frame.actors[2].participant->health = 100;
    ++frame.actors[2].participant->life;
    ++frame.tick;
    const auto cleared = driver.drive(frame);
    require(cleared.interact && cleared.throttle > 0 && cleared.steering == 0,
            "Bot kept avoiding the previous life of a respawned teammate");
    ++frame.actors.front().participant->life;
    ++frame.tick;
    require(driver.drive(frame).interact, "New life retained the previous cooldown");
}

void checkLevels()
{
    serialization::MapPackage map{};
    serialization::CollisionAsset collision{};
    const core::Uuid chassis{std::byte{1}}, ramp{std::byte{2}}, deck{std::byte{3}}, wall{std::byte{4}};
    map.entityIds = {chassis, ramp, deck, wall};
    map.bodies.push_back({chassis, world::MotionType::dynamic, 1, false, 0});
    for (auto id : {ramp, deck, wall}) map.bodies.push_back({id, world::MotionType::staticBody, 0, false, 0});
    collision.boxes.push_back({chassis, {0, 1, 15}, {1, 0.5f, 1}, {0, 0, 0, 1}});
    // A broad incline rises four metres over twenty metres towards -Z.
    collision.boxes.push_back({ramp, {0, 1.51f, 0}, {5, 0.5f, 10.2f}, {0.09853762f, 0, 0, 0.99513334f}});
    collision.boxes.push_back({deck, {0, 3.5f, -20}, {6, 0.5f, 10}, {0, 0, 0, 1}});
    collision.boxes.push_back({wall, {0, 5, -20}, {2, 1, 0.5f}, {0, 0, 0, 1}});
    bots::Driver driver{map, collision, 1};
    network::Snapshot frame{};
    frame.match.emplace();
    frame.match->phase = network::MatchPhase::playing;
    frame.actors = {actor(1, 0, 15, 0), actor(5, 0, -15, 1)};
    frame.actors[1].position[1] = 5;
    const auto climb = driver.drive(frame);
    require(climb.throttle > 0 && climb.steering == 0, "Bot treated the incline as a wall");
    frame.actors[0].position = {0, 3, 0};
    frame.tick += 120;
    const auto midway = driver.drive(frame);
    require(midway.throttle > 0 && midway.steering == 0, "Bot got stuck inside the ramp envelope");
    frame.actors[0].position = {0, 5, -13};
    frame.actors[1].position = {0, 5, -27};
    frame.tick += 120;
    const auto above = driver.drive(frame);
    require(!above.interact && above.steering != 0, "Bot ignored an obstacle on the upper deck");
    frame.actors[0].position[1] = frame.actors[1].position[1] = 1;
    frame.tick += 120;
    const auto below = driver.drive(frame);
    require(below.throttle > 0 && below.steering == 0 && below.interact, "Bot retained the upper wall below the bridge");
}

void checkWallClearance()
{
    serialization::MapPackage map{};
    serialization::CollisionAsset collision{};
    const core::Uuid chassis{std::byte{1}}, wall{std::byte{2}};
    map.entityIds = {chassis, wall};
    map.bodies.push_back({chassis, world::MotionType::dynamic, 1, false, 0});
    map.bodies.push_back({wall, world::MotionType::staticBody, 0, false, 0});
    // The chassis fits with a 25 cm gap, but its turning circle overlaps the wall.
    collision.boxes.push_back({chassis, {0, 1, -1.75f}, {1, 0.5f, 1}, {0, 0, 0, 1}});
    collision.boxes.push_back({wall, {0, 1, 0}, {3, 1, 0.5f}, {0, 0, 0, 1}});
    bots::Driver driver{map, collision, 1};
    network::Snapshot frame{};
    frame.match.emplace();
    frame.match->phase = network::MatchPhase::playing;
    frame.actors = {actor(1, 0, -1.75f, 0), actor(2, 0, -14, 1)};
    const auto escape = driver.drive(frame);
    require(escape.throttle > 0 && escape.steering == 0 && escape.brake == 0,
            "Bot could not leave the wall clearance zone");

    frame.actors[0].position[2] = 1.75f;
    const auto blocked = driver.drive(frame);
    require(!blocked.interact && blocked.steering != 0 && blocked.throttle == 0,
            "Bot must route around the wall when starting near its face");

    frame.actors[0].position[2] = 14;
    frame.actors[1].position[2] = -1.75f;
    const auto approach = driver.drive(frame);
    require(!approach.interact && approach.steering != 0 && approach.brake == 0,
            "Bot could not approach an opponent beside the far face of a wall");

    frame.actors[0].position[2] = 0;
    require(driver.drive(frame) == physics::VehicleControl{.brake = 1},
            "Bot treated a position inside solid geometry as a clearance margin");
}

void checkShortReachGate()
{
    serialization::MapPackage map{};
    serialization::CollisionAsset collision{};
    const core::Uuid chassis{std::byte{1}}, gate{std::byte{2}}, left{std::byte{3}}, right{std::byte{4}};
    map.entityIds = {chassis, gate, left, right};
    map.bodies.push_back({chassis, world::MotionType::dynamic, 1, false, 0});
    map.bodies.push_back({gate, world::MotionType::staticBody, 0, false, 0});
    map.bodies.back().segment.emplace();
    collision.boxes.push_back({chassis, {0, 1, 7}, {1, 0.5f, 1}, {0, 0, 0, 1}});
    collision.boxes.push_back({gate, {0, 1, 0}, {3, 1, 0.5f}, {0, 0, 0, 1}});
    for (const auto& id : {left, right}) {
        map.bodies.push_back({id, world::MotionType::staticBody, 0, false, 0});
        collision.boxes.push_back({id, {id == left ? -3.5f : 3.5f, 1, 0}, {0.5f, 1, 20}, {0, 0, 0, 1}});
    }
    bots::Driver driver{map, collision, 1, {.reach = 6.5f}};
    network::Snapshot frame{};
    frame.match.emplace();
    frame.match->phase = network::MatchPhase::playing;
    frame.actors = {actor(1, 0, 7, 0), actor(5, 0, -7, 1)};
    const auto open = driver.drive(frame);
    require(open.interact && open.brake == 1, "Bot ignored a gate in reach with its opponent farther away");
    require(!driver.drive(frame).interact, "Bot ignored cooldown while waiting for gate removal");
    driver.updateNavigation([&](const auto& id) { return id == gate; });
    frame.tick += 60;
    const auto resume = driver.drive(frame);
    require(!resume.interact && resume.throttle > 0 && resume.steering == 0,
            "Bot failed to resume movement through an opened gate");

    bots::Driver shortRange{map, collision, 1, {.reach = 4.f}};
    const auto approach = shortRange.drive(frame);
    require(!approach.interact && approach.throttle > 0 && approach.steering == 0,
            "Bot did not approach a distant gate in a corridor");
    frame.actors.front().position[2] = 4.f;
    require(shortRange.drive(frame).interact, "Bot failed to open the gate after approaching");
}

void checkDriver()
{
    serialization::MapPackage map{};
    serialization::CollisionAsset collision{};
    const core::Uuid chassis{std::byte{1}}, gate{std::byte{2}};
    map.entityIds = {chassis, gate};
    map.bodies.push_back({chassis, world::MotionType::dynamic, 1, false, 0});
    map.bodies.push_back({gate, world::MotionType::staticBody, 0, false, 0});
    collision.boxes.push_back({chassis, {0, 1, 7}, {1, 0.5f, 1}, {0, 0, 0, 1}});
    collision.boxes.push_back({gate, {0, 1, 0}, {3, 1, 0.5f}, {0, 0, 0, 1}});
    // The arena has more geometry than a local visibility graph can contain.
    // Put the actual obstruction last so truncating the collider list fails.
    for (unsigned i = 0; i < 80; ++i) {
        const core::Uuid id{std::byte{1}, static_cast<std::byte>(i + 1)};
        map.entityIds.insert(map.entityIds.end() - 1, id);
        map.bodies.insert(map.bodies.end() - 1, {id, world::MotionType::staticBody, 0, false, 0});
        collision.boxes.insert(collision.boxes.end() - 1,
                               {id, {100.f + 4.f * i, 1, 0}, {1, 1, 1}, {0, 0, 0, 1}});
    }
    bots::Driver driver{map, collision, 1};
    network::Snapshot frame{};
    frame.match.emplace();
    frame.actors = {actor(1, 0, 7, 0), actor(3, 4, 5, 0), actor(4, 0, -7, 1), actor(5, -2, 4, 1)};
    frame.actors.back().participant->health = 0;
    const physics::VehicleControl stopped{.brake = 1};
    require(driver.drive(frame) == stopped, "Bot acted while waiting");
    frame.match->phase = network::MatchPhase::playing;
    const auto detour = driver.drive(frame);
    require(!detour.interact && detour.steering != 0 && detour.turret == 0,
            "Bot ignored a solid obstacle or selected an ally or a dead opponent");
    map.bodies.back().segment.emplace();
    bots::Driver attacker{map, collision, 1};
    require(attacker.drive(frame).interact, "Bot failed to open a destructible route");
    require(!attacker.drive(frame).interact, "Bot repeated an interaction within the same tick");
    attacker.updateNavigation([&](const core::Uuid& id) { return id == gate; });
    frame.tick += 60;
    const auto straight = attacker.drive(frame);
    require(straight.throttle > 0 && straight.steering == 0 && straight.interact,
            "Bot did not reuse an opened route");
    frame.actors[2].participant->health = 0;
    require(attacker.drive(frame) == stopped, "Bot targeted a fallen opponent");
    frame.actors.back().participant->health = 100;
    frame.actors.back().position = {14, 1, 7};
    const auto tracked = attacker.drive(frame);
    require(tracked.steering > 0 && tracked.turret > 0 && tracked.throttle == 0 && !tracked.interact,
            "Tracked bot failed to pivot towards a new opponent");
    frame.actors.front().vehicle->kind = physics::VehicleKind::wheeled;
    const auto wheeled = attacker.drive(frame);
    require(wheeled.throttle > 0 && wheeled.steering > 0 && physics::validControl(wheeled),
            "Wheeled bot tried to pivot in place");
    frame.actors.front().participant->health = 0;
    require(attacker.drive(frame) == stopped, "Bot continued after defeat");
    frame.actors.front().participant->health = 100;
    ++frame.actors.front().participant->life;
    require(attacker.drive(frame).throttle > 0, "Bot failed to resume after respawn");
    frame.match->phase = network::MatchPhase::finished;
    require(attacker.drive(frame) == stopped, "Bot continued after match end");
}

} // namespace

int main() try
{
    checkDriver();
    checkWallClearance();
    checkShortReachGate();
    checkTraffic();
    checkLevels();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
