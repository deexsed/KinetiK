#pragma once

#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/world/world.hpp>

namespace kinetik::physics {

// Resolve a centred local box into a world-space pose and positive half extents
// in metres. Throws std::runtime_error for shear, degenerate or out-of-range geometry.
[[nodiscard]] serialization::StaticBox worldBox(const core::Uuid& id, const world::BoxHalfExtents& localHalfExtents,
                                                 const world::AffineMatrix& matrix);

} // namespace kinetik::physics
