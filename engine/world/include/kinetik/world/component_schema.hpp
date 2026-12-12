#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>

namespace kinetik::world {

// Kind is an in-process discriminator. Scene files use the stable text ID.
enum class ComponentKind {
    transform,
    mesh,
    boxCollider,
    rigidBody,
    destructibleSegment,
    name,
};

struct ComponentSchema {
    ComponentKind kind;
    std::string_view id;
    std::uint32_t version;
};

inline constexpr ComponentSchema transformSchema{ComponentKind::transform, "kinetik.transform", 1};
inline constexpr ComponentSchema meshSchema{ComponentKind::mesh, "kinetik.mesh", 1};
inline constexpr ComponentSchema boxColliderSchema{ComponentKind::boxCollider, "kinetik.box_collider", 1};
inline constexpr ComponentSchema rigidBodySchema{ComponentKind::rigidBody, "kinetik.rigid_body", 1};
inline constexpr ComponentSchema destructibleSegmentSchema{
    ComponentKind::destructibleSegment, "kinetik.destructible_segment", 1};
inline constexpr ComponentSchema nameSchema{ComponentKind::name, "kinetik.name", 1};
inline constexpr std::array componentSchemas{transformSchema, meshSchema, boxColliderSchema, rigidBodySchema,
                                             destructibleSegmentSchema, nameSchema};

[[nodiscard]] constexpr const ComponentSchema* findComponentSchema(std::string_view id) noexcept
{
    const auto found = std::ranges::find(componentSchemas, id, &ComponentSchema::id);
    return found == componentSchemas.end() ? nullptr : &*found;
}

} // namespace kinetik::world
