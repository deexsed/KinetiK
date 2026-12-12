#pragma once

#include <kinetik/serialization/collision_asset.hpp>

#include <vector>

namespace kinetik::world { class World; }

namespace kinetik::forge {

// Reads authored boxes on the World's owning thread and returns world-space
// records in UUID order. Boxes are centred at their entity origins. Throws
// std::runtime_error if a collider cannot be represented as a world-space box.
[[nodiscard]] std::vector<serialization::StaticBox> compileCollisionBoxes(const world::World& source);

} // namespace kinetik::forge
