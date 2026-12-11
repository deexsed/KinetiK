#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/world/world.hpp>

#include <filesystem>
#include <iosfwd>
#include <memory>

namespace kinetik::serialization {

struct LoadedPrefab {
    core::Uuid id;
    std::unique_ptr<world::World> world;
};

// Reads a UTF-8 prefab with exactly one rooted Transform hierarchy. Local
// entity UUIDs are preserved. The returned World is owned by the caller.
// Invalid input and I/O failures throw std::runtime_error.
[[nodiscard]] LoadedPrefab loadPrefab(const std::filesystem::path& path);

// Writes the prefab's UUID and hierarchy. The World and byte stream are
// borrowed on the World owner thread. The caller publishes the output.
// Invalid input and I/O failures throw std::runtime_error.
void savePrefab(std::ostream& output, const core::Uuid& id, const world::World& world);

} // namespace kinetik::serialization
