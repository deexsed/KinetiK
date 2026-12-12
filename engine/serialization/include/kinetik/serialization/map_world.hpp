#pragma once

#include <kinetik/serialization/map_package.hpp>

#include <memory>

namespace kinetik::serialization {

// Borrows decoded KMAP and KCOL for this call. Builds an independent headless
// World owned by the caller on the current thread. Every entity keeps its UUID.
// Physics poses are absolute, with scale already baked into the box extents.
// Entities without bodies are identity-only. Invalid pairs throw std::runtime_error.
[[nodiscard]] std::unique_ptr<world::World> makeMapWorld(const MapPackage& manifest, const CollisionAsset& collision);

} // namespace kinetik::serialization
