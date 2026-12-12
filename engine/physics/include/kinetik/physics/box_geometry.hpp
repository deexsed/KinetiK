#pragma once

#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/world/world.hpp>

namespace kinetik::physics {

// Requires a live collider entity. Throws std::runtime_error when a moving
// ancestor would make a separately simulated descendant follow two poses.
void validateColliderHierarchy(const world::World& scene, const world::EntityHandle& entity);

// Resolve a centred local box into a world-space pose and positive half extents
// in metres. Throws std::runtime_error for shear, degenerate or out-of-range geometry.
[[nodiscard]] serialization::StaticBox worldBox(const core::Uuid& id, const world::BoxHalfExtents& localHalfExtents,
                                                 const world::AffineMatrix& matrix);

} // namespace kinetik::physics
