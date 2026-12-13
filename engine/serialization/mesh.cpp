#include <kinetik/serialization/mesh.hpp>

#include "little_endian.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <istream>
#include <limits>
#include <ostream>
#include <span>
#include <stdexcept>

namespace kinetik::serialization {
namespace {

constexpr std::array magic{std::byte{'K'}, std::byte{'M'}, std::byte{'S'}, std::byte{'H'}};
constexpr std::size_t fieldSize = sizeof(std::uint32_t);
constexpr auto headerSize = magic.size() + 4 * fieldSize;
constexpr auto vertexSize = 12 * fieldSize;
constexpr auto primitiveSize = 5 * fieldSize;
static_assert(maxMeshFileBytes == headerSize + vertexSize * maxMeshVertices +
    fieldSize * maxMeshIndices + primitiveSize * maxMeshPrimitives);
constexpr std::uint32_t indicesPerTriangle = 3;
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

std::uint32_t takeU32(std::span<const std::byte>& bytes)
{
    const auto value = detail::decodeU32(bytes.first<fieldSize>());
    bytes = bytes.subspan(fieldSize);
    return value;
}

void appendU32(std::vector<std::byte>& bytes, std::uint32_t value)
{
    const auto field = detail::encodeU32(value);
    bytes.insert(bytes.end(), field.begin(), field.end());
}

void readExact(std::istream& input, std::span<std::byte> bytes)
{
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        throw std::runtime_error{"Invalid compiled mesh size"};
    }
}

void validateCounts(std::size_t vertices, std::size_t indices, std::size_t primitives)
{
    if (vertices == 0 || vertices > maxMeshVertices || indices == 0 || indices > maxMeshIndices ||
        indices % indicesPerTriangle != 0 || primitives == 0 || primitives > maxMeshPrimitives ||
        primitives > indices / indicesPerTriangle) {
        throw std::runtime_error{"Invalid compiled mesh counts"};
    }
}

std::size_t payloadSize(std::size_t vertices, std::size_t indices, std::size_t primitives)
{
    return vertices * vertexSize + indices * fieldSize + primitives * primitiveSize;
}

} // namespace

void validateMesh(const Mesh& mesh)
{
    validateCounts(mesh.vertices.size(), mesh.indices.size(), mesh.primitives.size());
    for (const auto& vertex : mesh.vertices) {
        const auto finite = [](float value) { return std::isfinite(value); };
        if (!std::ranges::all_of(vertex.position, finite) || !std::ranges::all_of(vertex.texcoord, finite) ||
            !std::ranges::all_of(vertex.normal, finite) || !std::ranges::all_of(vertex.tangent, finite)) {
            throw std::runtime_error{"Non-finite mesh coordinate"};
        }
        const auto& [x, y, z] = vertex.normal;
        const double lengthSquared = static_cast<double>(x) * x + static_cast<double>(y) * y +
                                     static_cast<double>(z) * z;
        if (std::abs(lengthSquared - 1.0) > 0.0001) {
            throw std::runtime_error{"Mesh normal must have unit length"};
        }
        const auto& [tx, ty, tz, handedness] = vertex.tangent;
        if (handedness == 0.0f) {
            if (tx != 0.0f || ty != 0.0f || tz != 0.0f) {
                throw std::runtime_error{"Missing mesh tangent must be zero"};
            }
        } else {
            const auto length = static_cast<double>(tx) * tx + static_cast<double>(ty) * ty + static_cast<double>(tz) * tz;
            const auto dot = static_cast<double>(tx) * x + static_cast<double>(ty) * y + static_cast<double>(tz) * z;
            if (std::abs(handedness) != 1.0f || std::abs(length - 1.0) > 0.0001 || std::abs(dot) > 0.0001) {
                throw std::runtime_error{"Mesh tangent must be an orthonormal basis with signed handedness"};
            }
        }
    }
    if (!std::ranges::all_of(mesh.indices, [&mesh](std::uint32_t value) { return value < mesh.vertices.size(); })) {
        throw std::runtime_error{"Mesh vertex index out of bounds"};
    }
    std::size_t nextIndex = 0;
    std::vector<bool> usedByBase;
    for (const auto& primitive : mesh.primitives) {
        if (primitive.firstIndex != nextIndex || primitive.indexCount == 0 ||
            primitive.indexCount % indicesPerTriangle != 0 || primitive.indexCount > mesh.indices.size() - nextIndex) {
            throw std::runtime_error{"Invalid mesh primitive range"};
        }
        nextIndex += primitive.indexCount;
        if (primitive.lodIndexCounts == std::array<std::uint32_t, 2>{}) {
            continue;
        }
        usedByBase.resize(mesh.vertices.size());
        const auto base = std::span{mesh.indices}.subspan(primitive.firstIndex, primitive.indexCount);
        for (const auto index : base) {
            usedByBase[index] = true;
        }
        auto previous = primitive.indexCount;
        for (const auto count : primitive.lodIndexCounts) {
            if (count && (count >= previous || count % indicesPerTriangle || count > mesh.indices.size() - nextIndex)) {
                throw std::runtime_error{"Invalid mesh LOD range"};
            }
            for (const auto index : std::span{mesh.indices}.subspan(nextIndex, count)) {
                if (!usedByBase[index]) {
                    throw std::runtime_error{"Mesh LOD references a vertex outside the base primitive"};
                }
            }
            previous = count;
            nextIndex += count;
        }
        for (const auto index : base) {
            usedByBase[index] = false;
        }
    }
    if (nextIndex != mesh.indices.size()) {
        throw std::runtime_error{"Mesh primitive ranges must cover all indices"};
    }
}

Mesh readMesh(std::istream& input)
{
    std::array<std::byte, headerSize> header{};
    readExact(input, header);
    if (!std::ranges::equal(std::span{header}.first<magic.size()>(), magic)) {
        throw std::runtime_error{"Invalid compiled mesh magic"};
    }
    auto fields = std::span<const std::byte>{header}.subspan(magic.size());
    if (takeU32(fields) != meshVersion) {
        throw std::runtime_error{"Unsupported compiled mesh version"};
    }
    const auto vertices = takeU32(fields);
    const auto indices = takeU32(fields);
    const auto primitives = takeU32(fields);
    validateCounts(vertices, indices, primitives);

    std::vector<std::byte> payload(payloadSize(vertices, indices, primitives));
    readExact(input, payload);
    if (input.peek() != std::char_traits<char>::eof() || input.bad()) {
        throw std::runtime_error{"Invalid compiled mesh size"};
    }

    Mesh mesh{};
    mesh.vertices.resize(vertices);
    mesh.indices.resize(indices);
    mesh.primitives.resize(primitives);
    auto remaining = std::span<const std::byte>{payload};
    const auto readCoordinates = [&remaining](std::span<float> coordinates) {
        for (auto& value : coordinates) {
            value = std::bit_cast<float>(takeU32(remaining));
        }
    };
    for (auto& vertex : mesh.vertices) {
        readCoordinates(vertex.position);
        readCoordinates(vertex.texcoord);
        readCoordinates(vertex.normal);
        readCoordinates(vertex.tangent);
    }
    for (auto& index : mesh.indices) {
        index = takeU32(remaining);
    }
    for (auto& primitive : mesh.primitives) {
        primitive = {takeU32(remaining), takeU32(remaining), takeU32(remaining),
                     {takeU32(remaining), takeU32(remaining)}};
    }
    validateMesh(mesh);
    return mesh;
}

void writeMesh(std::ostream& output, const Mesh& mesh)
{
    validateMesh(mesh);
    std::vector<std::byte> bytes;
    bytes.reserve(headerSize + payloadSize(mesh.vertices.size(), mesh.indices.size(), mesh.primitives.size()));
    bytes.insert(bytes.end(), magic.begin(), magic.end());
    appendU32(bytes, meshVersion);
    appendU32(bytes, static_cast<std::uint32_t>(mesh.vertices.size()));
    appendU32(bytes, static_cast<std::uint32_t>(mesh.indices.size()));
    appendU32(bytes, static_cast<std::uint32_t>(mesh.primitives.size()));
    const auto writeCoordinates = [&bytes](std::span<const float> coordinates) {
        for (const auto value : coordinates) {
            appendU32(bytes, std::bit_cast<std::uint32_t>(value));
        }
    };
    for (const auto& vertex : mesh.vertices) {
        writeCoordinates(vertex.position);
        writeCoordinates(vertex.texcoord);
        writeCoordinates(vertex.normal);
        writeCoordinates(vertex.tangent);
    }
    for (const auto index : mesh.indices) {
        appendU32(bytes, index);
    }
    for (const auto& primitive : mesh.primitives) {
        appendU32(bytes, primitive.firstIndex);
        appendU32(bytes, primitive.indexCount);
        appendU32(bytes, primitive.materialSlot);
        for (const auto count : primitive.lodIndexCounts) {
            appendU32(bytes, count);
        }
    }
    if (!output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        throw std::runtime_error{"Cannot write the compiled mesh"};
    }
}

} // namespace kinetik::serialization
