#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <limits>

namespace kinetik::rendering {

// Phase 1 client resource, using little-endian IEEE 754 floats.
struct TriangleMesh {
    static constexpr std::uint32_t expectedMagic = 0x48534D4Bu; // KMSH
    static constexpr std::uint32_t expectedVersion = 1;

    std::uint32_t magic = expectedMagic;
    std::uint32_t version = expectedVersion;
    std::array<std::array<float, 3>, 3> positions{};
};

static_assert(std::endian::native == std::endian::little &&
              std::numeric_limits<float>::is_iec559 && sizeof(TriangleMesh) == 44);

} // namespace kinetik::rendering
