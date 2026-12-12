#include <kinetik/serialization/destruction_state.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {

using namespace kinetik::serialization;
using kinetik::core::SimulationTicks;
using kinetik::core::Uuid;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void rejected(const auto& operation, std::string_view reason)
{
    try {
        operation();
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains(reason), error.what());
        return;
    }
    throw std::runtime_error{"Invalid destruction state accepted"};
}

void checkBytes(const DestructionState& state)
{
    const auto bytes = encodeDestructionState(state);
    MapPackage package{};
    package.mapId = state.map;
    package.revision = state.revision;
    rejected([&] { static_cast<void>(decodeDestructionState(bytes, package)); }, "extra segments");
    for (const auto& segment : state.segments) {
        MapBody body{};
        body.entityId = segment.id;
        body.segment = kinetik::world::DestructibleSegment{kinetik::world::maxSegmentHealth, 0};
        package.bodies.push_back(body);
    }
    require(!state.destroyed(state.segments.front().id) && state.destroyed(state.segments.back().id) &&
                !state.destroyed(state.map), "Incorrect destruction visibility");
    package.bodies.front().segment->health = 1;
    rejected([&] { static_cast<void>(decodeDestructionState(bytes, package)); }, "segment");
    package.bodies.front().segment->health = kinetik::world::maxSegmentHealth;
    require(decodeDestructionState(bytes, package) == state, "Matching map rejected");
    package.revision[0] ^= std::byte{1};
    rejected([&] { static_cast<void>(decodeDestructionState(bytes, package)); }, "revision");
    package.revision = state.revision;
    package.mapId[0] ^= std::byte{1};
    rejected([&] { static_cast<void>(decodeDestructionState(bytes, package)); }, "another map");
    const std::span<const std::byte> packet{bytes};
    constexpr std::array header{std::byte{'K'}, std::byte{'D'}, std::byte{'S'}, std::byte{'T'},
                                std::byte{1}, std::byte{}, std::byte{}, std::byte{}};
    constexpr std::array tick{std::byte{8}, std::byte{7}, std::byte{6}, std::byte{5},
                              std::byte{4}, std::byte{3}, std::byte{2}, std::byte{1}};
    require(bytes.size() == 140 && std::ranges::equal(packet.first(8), header) &&
                std::ranges::equal(packet.subspan(8, 16), state.map) && std::ranges::equal(packet.subspan(24, 32), state.revision) &&
                std::ranges::equal(packet.subspan(56, 8), tick) && bytes[64] == std::byte{2} &&
                std::ranges::equal(packet.subspan(68, 16), state.segments.front().id) &&
                bytes[84] == std::byte{0x03} && bytes[85] == std::byte{0x02} && bytes[86] == std::byte{0x01} &&
                std::ranges::equal(packet.subspan(88, 16), state.segments.back().id) &&
                std::ranges::equal(packet.last(32), mapContentHash(packet.first(108))),
            "KDST v1 wire fields changed");
    auto unaligned = bytes;
    unaligned.insert(unaligned.begin(), std::byte{});
    const auto restored = decodeDestructionState(std::span{unaligned}.subspan(1));
    require(restored == state && encodeDestructionState(restored) == bytes, "Snapshot roundtrip changed state");
    for (std::size_t size = 0; size < packet.size(); ++size) {
        rejected([&] { static_cast<void>(decodeDestructionState(packet.first(size))); }, "");
    }
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        auto corrupted = bytes;
        corrupted[i] ^= std::byte{1};
        rejected([&] { static_cast<void>(decodeDestructionState(corrupted)); }, i < 4 ? "header" : "checksum");
    }

    // Recompute the checksum to exercise validation independently of corruption detection.
    const auto malformed = [&](const auto& modify, std::string_view reason) {
        auto changed = bytes;
        changed.resize(108);
        modify(changed);
        const auto digest = mapContentHash(changed);
        changed.insert(changed.end(), digest.begin(), digest.end());
        rejected([&] { static_cast<void>(decodeDestructionState(changed)); }, reason);
    };
    malformed([](auto& data) { data[4] = std::byte{2}; }, "version");
    malformed([](auto& data) { data[8] = std::byte{}; }, "identity");
    malformed([](auto& data) { data[24] = std::byte{}; }, "revision");
    malformed([](auto& data) { std::ranges::fill_n(data.begin() + 56, 8, std::byte{255}); }, "tick");
    malformed([](auto& data) { data[64] = std::byte{1}; }, "record count");
    malformed([](auto& data) { data[67] = std::byte{255}; }, "segment count");
    malformed([](auto& data) { data[68] = std::byte{}; }, "UUID");
    malformed([](auto& data) { data[88] = data[68]; }, "order");
    malformed([](auto& data) { std::swap(data[68], data[88]); }, "order");
    malformed([](auto& data) { data[87] = std::byte{255}; }, "health");
    malformed([](auto& data) { data.push_back(std::byte{}); }, "record count");
}

void checkLimits(DestructionState state)
{
    const auto invalid = [&](const auto& modify, std::string_view reason) {
        auto changed = state;
        modify(changed);
        rejected([&] { static_cast<void>(encodeDestructionState(changed)); }, reason);
    };
    invalid([](auto& s) { s.map = {}; }, "identity");
    invalid([](auto& s) { s.revision = {}; }, "revision");
    invalid([](auto& s) { s.tick = SimulationTicks::max(); }, "tick");
    invalid([](auto& s) { s.segments[0].id = {}; }, "UUID");
    invalid([](auto& s) { s.segments[1].id = s.segments[0].id; }, "order");
    invalid([](auto& s) { std::ranges::reverse(s.segments); }, "order");
    invalid([](auto& s) { s.segments[0].health = kinetik::world::maxSegmentHealth + 1; }, "health");
    state.tick = {};
    state.segments.clear();
    const auto empty = encodeDestructionState(state);
    require(empty.size() == minDestructionStateBytes && decodeDestructionState(empty) == state,
            "Empty map at tick zero did not roundtrip");
    for (std::size_t n = 1; n <= maxCollisionBoxes; ++n) {
        state.segments.push_back({Uuid{std::byte(n / 256), std::byte(n % 256)}, kinetik::world::maxSegmentHealth});
    }
    auto full = encodeDestructionState(state);
    require(full.size() == maxDestructionStateBytes && decodeDestructionState(full) == state,
            "Maximum snapshot did not roundtrip");
    full.push_back(std::byte{});
    rejected([&] { static_cast<void>(decodeDestructionState(full)); }, "size");
    state.segments.push_back({Uuid{std::byte{255}}, 1});
    rejected([&] { static_cast<void>(encodeDestructionState(state)); }, "segment count");
}

} // namespace

int main() try
{
    const DestructionState state{Uuid{std::byte{1}}, Revision{std::byte{2}}, SimulationTicks{0x0102030405060708ULL},
                                 {{Uuid{std::byte{3}}, 0x010203}, {Uuid{std::byte{4}}, 0}}};
    checkBytes(state);
    checkLimits(state);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
