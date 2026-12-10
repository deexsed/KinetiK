#include <kinetik/serialization/collision_asset.hpp>

#include <blake3.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace kinetik::serialization {
namespace {

constexpr std::array magic{std::byte{'K'}, std::byte{'C'}, std::byte{'O'}, std::byte{'L'}};
constexpr std::uint32_t version = 1;
constexpr std::size_t headerSize = magic.size() + sizeof(version) + Revision{}.size();
constexpr std::size_t payloadPrefix = Uuid{}.size() + sizeof(std::uint32_t);
constexpr std::size_t recordSize = Uuid{}.size() + 10 * sizeof(std::uint32_t);
constexpr std::size_t maxBytes = headerSize + payloadPrefix + maxCollisionBoxes * recordSize;
constexpr std::string_view hexDigits = "0123456789abcdef";
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
static_assert(BLAKE3_OUT_LEN == Revision{}.size());

std::string hex(std::span<const std::byte> bytes)
{
    std::string text;
    text.reserve(bytes.size() * 2);
    for (const auto byte : bytes) {
        const auto value = std::to_integer<unsigned>(byte);
        text.push_back(hexDigits[value >> 4]);
        text.push_back(hexDigits[value & 15]);
    }
    return text;
}

void appendU32(std::vector<std::byte>& bytes, std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8) {
        bytes.push_back(static_cast<std::byte>((value >> shift) & 0xff));
    }
}

void appendFloats(std::vector<std::byte>& bytes, std::span<const float> values)
{
    for (const float value : values) {
        appendU32(bytes, value == 0.0f ? 0 : std::bit_cast<std::uint32_t>(value));
    }
}

// The caller establishes the exact buffer length before handing out field spans.
std::uint32_t takeU32(std::span<const std::byte>& bytes)
{
    std::uint32_t value = 0;
    for (unsigned index = 0; index < 4; ++index) {
        value |= std::to_integer<std::uint32_t>(bytes[index]) << (8 * index);
    }
    bytes = bytes.subspan(4);
    return value;
}

void takeBytes(std::span<const std::byte>& bytes, std::span<std::byte> output)
{
    std::ranges::copy(bytes.first(output.size()), output.begin());
    bytes = bytes.subspan(output.size());
}

void takeFloats(std::span<const std::byte>& bytes, std::span<float> output)
{
    for (float& value : output) {
        const auto bits = takeU32(bytes);
        if (bits == 0x8000'0000u) {
            throw std::runtime_error{"Collision resource has a non-canonical negative zero"};
        }
        value = std::bit_cast<float>(bits);
    }
}

Revision hash(std::span<const std::byte> data)
{
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, data.data(), data.size());
    Revision revision{};
    blake3_hasher_finalize(&hasher, reinterpret_cast<std::uint8_t*>(revision.data()), revision.size());
    return revision;
}

} // namespace

Uuid parseUuid(std::string_view text)
{
    if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-') {
        throw std::runtime_error{"Invalid UUID layout"};
    }
    Uuid uuid{};
    std::size_t offset = 0;
    for (auto& byte : uuid) {
        if (offset == 8 || offset == 13 || offset == 18 || offset == 23) {
            ++offset;
        }
        const auto high = hexDigits.find(text[offset]);
        const auto low = hexDigits.find(text[offset + 1]);
        if (high == std::string_view::npos || low == std::string_view::npos) {
            throw std::runtime_error{"UUID must use lowercase hexadecimal"};
        }
        byte = static_cast<std::byte>((high << 4) | low);
        offset += 2;
    }
    if (uuid == Uuid{}) {
        throw std::runtime_error{"UUID must be nonzero"};
    }
    return uuid;
}

std::string uuidString(const Uuid& uuid)
{
    auto text = hex(uuid);
    for (const auto index : {20, 16, 12, 8}) {
        text.insert(index, 1, '-');
    }
    return text;
}

std::string revisionHex(const Revision& revision)
{
    return hex(revision);
}

void validateStaticBox(const StaticBox& box)
{
    if (box.id == Uuid{}) {
        throw std::runtime_error{"Static box has a zero UUID"};
    }
    if (!std::ranges::all_of(box.center, [](float value) { return std::abs(value) <= 100'000.0f; })) {
        throw std::runtime_error{"Static box center out of bounds"};
    }
    if (!std::ranges::all_of(box.halfExtents, [](float value) { return value >= 0.001f && value <= 10'000.0f; })) {
        throw std::runtime_error{"Static box half-extents out of bounds"};
    }
    double lengthSquared = 0;
    for (const double value : box.rotation) {
        lengthSquared += value * value;
    }
    if (!(std::abs(lengthSquared - 1.0) <= 0.000001)) {
        throw std::runtime_error{"Static box rotation must be a unit quaternion"};
    }
}

EncodedCollision encodeCollisionAsset(const Uuid& mapId, std::span<const StaticBox> boxes)
{
    if (mapId == Uuid{} || boxes.empty() || boxes.size() > maxCollisionBoxes) {
        throw std::runtime_error{"Invalid collision map UUID or box count"};
    }
    std::vector<StaticBox> sorted{boxes.begin(), boxes.end()};
    std::ranges::sort(sorted, {}, &StaticBox::id);
    if (std::ranges::adjacent_find(sorted, {}, &StaticBox::id) != sorted.end()) {
        throw std::runtime_error{"Duplicate static box UUID"};
    }

    EncodedCollision result{};
    auto& bytes = result.bytes;
    bytes.reserve(headerSize + payloadPrefix + sorted.size() * recordSize);
    bytes.insert(bytes.end(), magic.begin(), magic.end());
    appendU32(bytes, version);
    bytes.resize(headerSize);
    bytes.insert(bytes.end(), mapId.begin(), mapId.end());
    appendU32(bytes, static_cast<std::uint32_t>(sorted.size()));
    for (const auto& box : sorted) {
        validateStaticBox(box);
        bytes.insert(bytes.end(), box.id.begin(), box.id.end());
        appendFloats(bytes, box.center);
        appendFloats(bytes, box.halfExtents);
        appendFloats(bytes, box.rotation);
    }
    result.revision = hash(std::span<const std::byte>{bytes}.subspan(headerSize));
    std::ranges::copy(result.revision, bytes.begin() + magic.size() + sizeof(version));
    return result;
}

CollisionAsset decodeCollisionAsset(std::span<const std::byte> bytes)
{
    if (bytes.size() < headerSize + payloadPrefix || bytes.size() > maxBytes ||
        !std::ranges::equal(bytes.first(magic.size()), magic)) {
        throw std::runtime_error{"Invalid collision resource header or size"};
    }
    bytes = bytes.subspan(magic.size());
    if (takeU32(bytes) != version) {
        throw std::runtime_error{"Unsupported collision resource version"};
    }

    CollisionAsset result{};
    takeBytes(bytes, result.revision);
    if (hash(bytes) != result.revision) {
        throw std::runtime_error{"Collision resource integrity check failed"};
    }
    takeBytes(bytes, result.mapId);
    const auto count = takeU32(bytes);
    if (result.mapId == Uuid{} || count == 0 || count > maxCollisionBoxes || bytes.size() != count * recordSize) {
        throw std::runtime_error{"Invalid collision payload UUID, record count or length"};
    }
    result.boxes.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        StaticBox box{};
        takeBytes(bytes, box.id);
        takeFloats(bytes, box.center);
        takeFloats(bytes, box.halfExtents);
        takeFloats(bytes, box.rotation);
        validateStaticBox(box);
        if (!result.boxes.empty() && result.boxes.back().id >= box.id) {
            throw std::runtime_error{"Static box UUIDs are out of order or duplicated"};
        }
        result.boxes.push_back(box);
    }
    return result;
}

CollisionAsset readCollisionAsset(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary | std::ios::ate};
    const std::streamoff size = input.tellg();
    if (size < static_cast<std::streamoff>(headerSize + payloadPrefix) ||
        size > static_cast<std::streamoff>(maxBytes)) {
        throw std::runtime_error{"Cannot open collision resource or size is out of bounds"};
    }
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    if (!input.seekg(0) || !input.read(reinterpret_cast<char*>(data.data()), size) ||
        input.peek() != std::char_traits<char>::eof() || input.bad()) {
        throw std::runtime_error{"Cannot read complete collision resource"};
    }
    return decodeCollisionAsset(data);
}

} // namespace kinetik::serialization
