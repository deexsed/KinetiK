#include <kinetik/rendering/effects.hpp>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using namespace kinetik;
using namespace std::chrono_literals;
using rendering::DestructionEffects;
using serialization::StaticBox;

constexpr auto start = core::MonotonicClock::time_point{} + 1s;
constexpr std::array<float, 16> view{1, 0, 0, 0, 0, -1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
constexpr StaticBox wall{{std::byte{1}}, {0, 1, 0}, {2, 1, 0.1f}, {0, 0, 0, 1}};
constexpr StaticBox floorBox{{std::byte{2}}, {0, -0.25f, 0}, {3, 0.25f, 3}, {0, 0, 0, 1}};
constexpr std::array receivers{floorBox};

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

template<class F>
void rejects(F action)
{
    try {
        action();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"Invalid effect input accepted"};
}

void animation()
{
    DestructionEffects effects{2, 1, 0};
    effects.emit(start, wall, 1, receivers);
    const auto first = effects.vertices(start, view);
    require(first.size() == 36 + 2 * 6, "Independent effect limits failed");
    const auto origin = first[36];
    const auto decal = first.front();
    require(decal.position[1] > 0 && decal.position[1] < 0.01f, "Mark floated above or clipped into support");
    effects.emit(start, wall, 2, receivers);
    require(effects.vertices(start, view)[36].position == origin.position, "Budget stole a live trail");
    const auto animated = effects.vertices(start + 100ms, view);
    require(animated[36].position[1] > origin.position[1] && animated[36].colorLinear[3] < origin.colorLinear[3],
            "Particle failed to move and fade");
    require(animated.front().position == decal.position, "Ground decal followed an airborne particle");
    DestructionEffects skipped{2, 1, 0};
    skipped.emit(start, wall, 1, receivers);
    require(std::ranges::equal(animated, skipped.vertices(start + 100ms, view), [](const auto& a, const auto& b) {
        return a.position == b.position && a.colorLinear == b.colorLinear;
    }), "Skipped frame changed deterministic animation");
    rejects([&] { effects.emit(start, wall, 2, receivers); });
    require(effects.vertices(start + 1s, view).size() == 36, "Trail outlived its lifetime");
    const auto fading = effects.vertices(start + 11s, view);
    require(fading.front().colorLinear[3] < decal.colorLinear[3], "Mark did not fade");
    require(effects.vertices(start + 12s, view).empty(), "Expired mark survived");
    effects.emit(start + 12s, wall, 1, receivers);
    require(effects.vertices(start + 12s, view).size() == 48, "Expired slots were not reused");
}

void support()
{
    DestructionEffects effects{0, 4, 0};
    auto miss = floorBox;
    miss.center[0] = 8;
    effects.emit(start, wall, 0, std::array{miss});
    require(effects.vertices(start, view).empty(), "Mark without support");
    auto slope = floorBox;
    slope.rotation = {0, 0, 0.25881904f, 0.9659258f};
    slope.halfExtents[2] = 0.3f;
    slope.center[1] = 0.1f;
    effects.emit(start, wall, 0, std::array{floorBox, slope});
    const auto mark = effects.vertices(start, view);
    require(mark.size() == 36, "Expected a single closest support");
    for (const auto& vertex : mark) {
        const auto& p = vertex.position;
        const float localY = -0.5f * p[0] + 0.8660254f * (p[1] - slope.center[1]);
        require(std::abs(localY - 0.256f) < 0.0001f && std::abs(p[2]) <= 0.3f, "Mark ignored slope or overhung edge");
    }
}

void fragments()
{
    DestructionEffects effects{0, 0, 2};
    effects.emit(start, wall, 4, {});
    const auto first = effects.vertices(start, view);
    require(first.size() == 12 && effects.debrisTriangles() == 4, "Expected one visible face on two fragments");
    const auto vertex = first.front();
    const auto live = effects.vertices(start + 100ms, view);
    require(live.size() == 36 && live.front().position != vertex.position &&
                live.front().colorLinear[3] == 1, "Fragment did not rotate and move");
    const auto faded = effects.vertices(start + 1100ms, view);
    require(!faded.empty() && faded.front().colorLinear[3] > 0 && faded.front().colorLinear[3] < 1,
            "Fragment did not fade");
    require(effects.vertices(start + 1200ms, view).empty(), "Expired debris survived");
    effects.emit(start + 1200ms, wall, 1, {});
    require(effects.vertices(start + 1200ms, view).size() == 6, "Debris slot was not reused");
}

void stress()
{
    constexpr auto limit = DestructionEffects::maximum;
    rejects([&] { DestructionEffects effects{limit.particleLimit + 1, 0, 0}; });
    rejects([&] { DestructionEffects effects{0, limit.decalLimit + 1, 0}; });
    rejects([&] { DestructionEffects effects{0, 0, limit.debrisLimit + 1}; });
    DestructionEffects effects{limit.particleLimit, limit.decalLimit, limit.debrisLimit};
    rejects([&] { effects.emit(start, wall, world::maxSegmentDebris + 1, receivers); });
    require(effects.vertices(start, view).empty(), "Invalid count mutated the pool");
    for (unsigned i = 0; i < 512; ++i) {
        auto source = wall;
        source.id[1] = static_cast<std::byte>(i & 255);
        source.id[2] = static_cast<std::byte>(i >> 8);
        effects.emit(start, source, world::maxSegmentDebris, receivers);
    }
    const auto all = effects.vertices(start + 100ms, view);
    require(all.size() == rendering::maxEffectVertices, "GPU effect capacity mismatch");
    for (const auto& v : all) {
        require(std::ranges::all_of(v.colorLinear, [](float c) { return c >= 0 && c <= 1; }) &&
                    std::ranges::all_of(v.position, [](float x) { return std::isfinite(x); }),
                "Invalid effect vertex");
    }
}

} // namespace

int main()
{
    try {
        animation();
        support();
        fragments();
        stress();
        return EXIT_SUCCESS;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return EXIT_FAILURE;
    }
}
