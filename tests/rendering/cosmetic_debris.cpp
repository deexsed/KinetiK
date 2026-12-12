#include <kinetik/rendering/cosmetic_debris.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using namespace kinetik::rendering;
using kinetik::core::SimulationTicks;
using kinetik::serialization::StaticBox;

constexpr StaticBox source{{std::byte{1}}, {2, 3, 4}, {1, 2, 3}, {0.5f, 0.5f, 0.5f, 0.5f}};

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void trajectory()
{
    CosmeticDebris pool;
    constexpr SimulationTicks start{100};
    require(pool.spawn(source, 32, start) == 32, "Full segment burst was rejected");
    const auto initial = pool.poses(start);
    require(initial.size() == 32, "Incorrect birth count");
    for (std::size_t index = 0; index < initial.size(); ++index) {
        const auto& pose = initial[index];
        require(pose.source == source.id && pose.index == index && pose.opacity == 1.0f &&
                pose.rotation == source.rotation, "Source identity or box orientation was lost");
        for (std::size_t axis = 0; axis < 3; ++axis) {
            // The source quaternion permutes local XYZ into world YZX.
            const auto worldAxis = (axis + 1) % 3;
            require(pose.halfExtents[axis] > 0 &&
                    std::abs(pose.center[worldAxis] - source.center[worldAxis]) + pose.halfExtents[axis] <=
                        source.halfExtents[axis], "Debris started outside the source");
        }
    }
    const auto first = initial.front();
    const auto middle = pool.poses(start + SimulationTicks{15}).front();
    const auto later = pool.poses(start + SimulationTicks{30}).front();
    const auto acceleration = (later.center[1] - 2 * middle.center[1] + first.center[1]) * 16;
    require(std::abs(acceleration + 9.81f) < 0.001f && later.rotation != first.rotation,
            "Debris lost gravity or angular velocity");
    const auto fade = pool.poses(start + SimulationTicks{63});
    require(fade.front().opacity == 0.5f, "Fade does not follow simulation time");
    DebugDraw draw;
    require(drawDebris(draw, fade) == 32 && draw.vertices().size() == 32 * debugBoxVertices &&
            draw.vertices().front().colorLinear[3] == 0.5f, "Fading geometry not submitted");
    require(pool.poses(start + CosmeticDebris::lifetime).empty(), "Expired debris remained visible");
    pool.reset();
    require(pool.spawn(source, 1, {}) == 1 && pool.poses(SimulationTicks{30}).front() == later,
            "Restart or frame cadence changed the trajectory");
}

void limits()
{
    CosmeticDebris pool;
    constexpr auto burst = kinetik::world::maxSegmentDebris;
    require(pool.spawn(source, 0, {}) == 0 && pool.poses({}).empty(), "Zero count emitted debris");
    require(pool.spawn(source, burst - 1, {}) == burst - 1, "First burst did not fit");
    constexpr SimulationTicks second{12};
    require(pool.spawn(source, burst, second) == 0, "Repeated event duplicated live pieces");
    auto box = source;
    for (std::size_t i = 1; i < maxCosmeticDebris / burst; ++i) {
        box.id[0] = static_cast<std::byte>(i + 1);
        require(pool.spawn(box, burst, second) == burst, "Pool dropped a burst despite available room");
    }
    box.id[0] = std::byte{100};
    require(pool.spawn(box, burst, second) == 1, "Burst did not use the last slot");
    box.id[0] = std::byte{101};
    require(pool.spawn(box, burst, second) == 0, "Full pool exceeded its budget");
    const auto poses = pool.poses(second);
    require(poses.size() == maxCosmeticDebris && poses.front().source == source.id &&
            poses.back().source[0] == std::byte{100} && poses.back().index == 0, "Overflow evicted live debris");

    DebugDraw draw;
    constexpr std::array color{0.0f, 1.0f, 0.5f, 1.0f};
    for (std::size_t i = 0; i < kinetik::serialization::maxCollisionBoxes; ++i) {
        require(draw.orientedBox(source.center, source.halfExtents, source.rotation, color), "Collider batch overflow");
    }
    for (std::size_t i = 0; i < 1024; ++i) {
        require(draw.line({}, source.center, color), "Guides did not fit beside colliders");
    }
    require(drawDebris(draw, poses) == maxCosmeticDebris && draw.vertices().size() == maxDebugVertices,
            "Full debris batch did not fit beside guides and colliders");
    require(drawDebris(draw, poses) == 0 && draw.vertices().size() == maxDebugVertices,
            "Overflow changed the completed batch");
    require(pool.spawn(box, burst, CosmeticDebris::lifetime) == burst - 1,
            "Expiry did not free exactly the oldest slots");
    const auto survivors = pool.poses(CosmeticDebris::lifetime + second);
    require(survivors.size() == burst - 1 && survivors.front().source == box.id,
            "Expired bursts displaced surviving pieces");
    pool.reset();
    require(pool.poses({}).empty(), "Reset retained stale poses");
}

void rejection()
{
    CosmeticDebris pool;
    const auto rejected = [](const auto& call) {
        try {
            static_cast<void>(call());
        } catch (const std::invalid_argument&) {
            return;
        } catch (const std::runtime_error&) {
            return;
        }
        throw std::runtime_error{"Invalid burst or time was accepted"};
    };
    constexpr SimulationTicks start{5};
    require(pool.spawn(source, 1, start) == 1, "Could not seed pool");
    const auto pose = pool.poses(start).front();
    rejected([&] { return pool.poses({}); });
    rejected([&] { return pool.spawn(source, 33, SimulationTicks{999}); });
    auto invalid = source;
    invalid.rotation = {};
    rejected([&] { return pool.spawn(invalid, 1, SimulationTicks{999}); });
    require(pool.poses(start).size() == 1 && pool.poses(start).front() == pose,
            "Rejected event advanced time or removed debris");
    const auto last = SimulationTicks::max();
    require(pool.spawn(source, 1, last - CosmeticDebris::lifetime) == 1 && pool.poses(last).empty(),
            "Expiry wrapped at maximum tick");
}

} // namespace

int main() try
{
    trajectory();
    limits();
    rejection();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
