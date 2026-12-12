#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/world/world.hpp>

#include <cstddef>
#include <filesystem>
#include <iosfwd>
#include <memory>

namespace kinetik::serialization {

struct LoadedScene {
    core::Uuid id;
    std::unique_ptr<world::World> world;
};

inline constexpr std::size_t maxSceneBytes = 4 * 1024 * 1024;
inline constexpr std::size_t maxSceneEntities = 4096;

// Reads UTF-8 Source JSON and returns a new, fully initialized World.
// Mesh instances without a finish retain their embedded visual materials.
// Invalid input and I/O failures throw std::runtime_error. Runs on the World owner thread.
[[nodiscard]] LoadedScene loadScene(const std::filesystem::path& path);

// Writes UTF-8 Source JSON to an open byte stream. The World and stream are borrowed.
// The caller owns publication of the output. Invalid input and I/O failures throw std::runtime_error.
void saveScene(std::ostream& output, const core::Uuid& id, const world::World& world);

} // namespace kinetik::serialization
