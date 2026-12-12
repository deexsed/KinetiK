#include <kinetik/serialization/destruction_state.hpp>
#include <kinetik/core/file.hpp>

#include <kinetik/serialization/map_package.hpp>

#include "little_endian.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace kinetik::serialization {
namespace {

constexpr std::array magic{std::byte{'K'}, std::byte{'D'}, std::byte{'S'}, std::byte{'T'}};
constexpr std::uint32_t version = 1;
constexpr auto digestSize = Revision{}.size();
constexpr auto segmentSize = core::Uuid{}.size() + sizeof(std::uint32_t);
static_assert(minDestructionStateBytes == magic.size() + sizeof(version) + core::Uuid{}.size() +
                                        2 * digestSize + sizeof(std::uint64_t) + sizeof(std::uint32_t));
static_assert(maxDestructionStateBytes == minDestructionStateBytes + maxCollisionBoxes * segmentSize);

void validateHeader(const DestructionState& state, std::size_t count)
{
    if (state.map == core::Uuid{} || state.revision == Revision{}) {
        throw std::runtime_error{"Missing destruction state map identity or revision"};
    }
    if (state.tick == core::SimulationTicks::max() || count > maxCollisionBoxes) {
        throw std::runtime_error{"Invalid destruction state tick or segment count"};
    }
}

void validateSegment(const world::SegmentState& segment, const core::Uuid& previous)
{
    if (segment.id <= previous || segment.health > world::maxSegmentHealth) {
        throw std::runtime_error{"Invalid destruction state segment UUID, order or health"};
    }
}

} // namespace

std::vector<std::byte> encodeDestructionState(const DestructionState& state)
{
    validateHeader(state, state.segments.size());
    std::vector<std::byte> bytes;
    bytes.reserve(minDestructionStateBytes + segmentSize * state.segments.size());
    const auto append = [&](const auto& field) { bytes.insert(bytes.end(), field.begin(), field.end()); };
    append(magic);
    append(detail::encodeU32(version));
    append(state.map);
    append(state.revision);
    append(detail::encodeU32(static_cast<std::uint32_t>(state.tick.count())));
    append(detail::encodeU32(static_cast<std::uint32_t>(state.tick.count() >> 32)));
    append(detail::encodeU32(static_cast<std::uint32_t>(state.segments.size())));
    core::Uuid previous{};
    for (const auto& segment : state.segments) {
        validateSegment(segment, previous);
        append(segment.id);
        append(detail::encodeU32(segment.health));
        previous = segment.id;
    }
    append(mapContentHash(bytes));
    return bytes;
}

DestructionState decodeDestructionState(std::span<const std::byte> bytes)
{
    if (bytes.size() < minDestructionStateBytes || bytes.size() > maxDestructionStateBytes ||
        !std::ranges::equal(bytes.first(magic.size()), magic)) {
        throw std::runtime_error{"Invalid destruction state header or size"};
    }
    auto data = bytes.first(bytes.size() - digestSize);
    if (!std::ranges::equal(bytes.last(digestSize), mapContentHash(data))) {
        throw std::runtime_error{"Destruction state checksum mismatch"};
    }
    // The minimum size covers the fixed header. Validate the full record
    // extent before reserving memory or reading the first segment.
    data = data.subspan(magic.size());
    const auto takeU32 = [&] {
        const auto value = detail::decodeU32(data.first<4>());
        data = data.subspan(4);
        return value;
    };
    const auto takeBytes = [&](auto& field) {
        std::ranges::copy(data.first(field.size()), field.begin());
        data = data.subspan(field.size());
    };
    if (takeU32() != version) {
        throw std::runtime_error{"Unsupported destruction state version"};
    }
    DestructionState state{};
    takeBytes(state.map);
    takeBytes(state.revision);
    const auto low = takeU32();
    const auto high = takeU32();
    state.tick = core::SimulationTicks{(std::uint64_t{high} << 32) | low};
    const auto count = takeU32();
    validateHeader(state, count);
    if (data.size() != count * segmentSize) {
        throw std::runtime_error{"Destruction state record count does not match its size"};
    }
    state.segments.reserve(count);
    core::Uuid previous{};
    for (std::uint32_t i = 0; i < count; ++i) {
        world::SegmentState segment{};
        takeBytes(segment.id);
        segment.health = takeU32();
        validateSegment(segment, previous);
        state.segments.push_back(segment);
        previous = segment.id;
    }
    return state;
}

DestructionState decodeDestructionState(std::span<const std::byte> bytes, const MapPackage& map)
{
    auto state = decodeDestructionState(bytes);
    if (state.map != map.mapId || state.revision != map.revision) {
        throw std::runtime_error{"Destruction snapshot belongs to another map or revision"};
    }
    std::size_t index = 0;
    for (const auto& body : map.bodies) {
        if (!body.segment) {
            continue;
        }
        if (index == state.segments.size() ||
            !state.segments[index].matches(body.entityId, body.segment->health, state.tick)) {
            throw std::runtime_error{"Snapshot segment does not match the map"};
        }
        ++index;
    }
    if (index != state.segments.size()) {
        throw std::runtime_error{"Snapshot contains extra segments"};
    }
    return state;
}

bool DestructionState::destroyed(const core::Uuid& id) const noexcept
{
    const auto it = std::ranges::lower_bound(segments, id, {}, &world::SegmentState::id);
    return it != segments.end() && it->id == id && it->health == 0;
}

DestructionState readDestructionState(const std::filesystem::path& path, const MapPackage& map)
{
    const auto bytes = core::readBoundedFile(path, minDestructionStateBytes, maxDestructionStateBytes);
    if (!bytes) {
        throw std::runtime_error{"Cannot read destruction snapshot or size out of bounds"};
    }
    return decodeDestructionState(*bytes, map);
}

} // namespace kinetik::serialization
