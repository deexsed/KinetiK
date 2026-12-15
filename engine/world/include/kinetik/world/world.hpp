#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/world/lighting.hpp>
#include <kinetik/world/surface_finish.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace kinetik::world {

class World;

// A process-local reference to one entity incarnation in its owning World.
// A handle can outlive the entity or its World. It never owns either one.
class EntityHandle final {
public:
    EntityHandle() = default;

    friend bool operator==(const EntityHandle& lhs, const EntityHandle& rhs) noexcept;

private:
    friend class World;

    EntityHandle(const std::shared_ptr<const void>& owner, std::uint32_t key, std::uint64_t incarnation) noexcept;

    std::weak_ptr<const void> owner_;
    std::uint32_t key_ = 0;
    std::uint64_t incarnation_ = 0;
};

enum class WorldError {
    invalidUuid,
    duplicateUuid,
    invalidEntity,
    readInProgress,
    capacityExhausted,
    missingTransform,
    invalidTransform,
    parentCycle,
    transformOverflow,
    missingMesh,
    invalidSurfaceFinish,
    invalidCollider,
    missingCollider,
    invalidRigidBody,
    movingBodyRequiresRoot,
    invalidDestructibleSegment,
    segmentRequiresStatic,
    invalidName,
    invalidLighting,
};

// Right-handed coordinates with +Y up, -Z forward, and positions in metres.
struct LocalTransform {
    std::array<float, 3> position{};
    std::array<float, 4> rotation{0.0f, 0.0f, 0.0f, 1.0f}; // Unit quaternion XYZW.
    std::array<float, 3> scale{1.0f, 1.0f, 1.0f};

    bool operator==(const LocalTransform&) const = default;
};

// Box half extents in local metres, centred at the entity origin.
using BoxHalfExtents = std::array<float, 3>;

enum class MotionType { staticBody, dynamic, kinematic };

inline constexpr float minBodyMassKg = 0.001f;
inline constexpr float maxBodyMassKg = 1'000'000.0f;
inline constexpr float maxBodyFriction = 10.0f;

// Authoring data only. Friction and restitution are dimensionless coefficients.
// Mass is used by dynamic bodies. Continuous requests swept collision detection.
struct RigidBody {
    MotionType motion = MotionType::staticBody;
    float massKg = 1.0f;
    float friction = 0.5f;
    float restitution = 0.0f;
    bool continuous = false;

    bool operator==(const RigidBody&) const = default;
};

// Checks authored values independently of collider ownership and hierarchy.
[[nodiscard]] constexpr bool validRigidBody(const RigidBody& body) noexcept
{
    return (body.motion == MotionType::staticBody || body.motion == MotionType::dynamic ||
            body.motion == MotionType::kinematic) &&
           body.massKg >= minBodyMassKg && body.massKg <= maxBodyMassKg &&
           body.friction >= 0.0f && body.friction <= maxBodyFriction &&
           body.restitution >= 0.0f && body.restitution <= 1.0f;
}

inline constexpr std::uint32_t maxSegmentHealth = 1'000'000;
inline constexpr std::uint32_t maxSegmentDebris = 32;

// Initial damage capacity and requested cosmetic pieces. The owning entity's
// UUID is the fragment ID. Runtime damage belongs to a simulation, not this data.
struct DestructibleSegment {
    std::uint32_t health = 100;
    std::uint32_t debrisCount = 6;

    bool operator==(const DestructibleSegment&) const = default;
};

[[nodiscard]] constexpr bool validDestructibleSegment(const DestructibleSegment& segment) noexcept
{
    return segment.health > 0 && segment.health <= maxSegmentHealth && segment.debrisCount <= maxSegmentDebris;
}

inline constexpr std::size_t maxEntityNameBytes = 256;
// Nonempty bounded UTF-8, excluding control characters and line separators.
[[nodiscard]] bool validEntityName(std::string_view name) noexcept;

// Column-major 4x4 matrix, indexed by column * 4 + row, acting on column vectors.
using AffineMatrix = std::array<double, 16>;

// All access runs on the owning thread. World destruction releases every entity
// and any outstanding destruction requests. Stable UUIDs are unique per World.
class World final {
public:
    World();
    ~World();

    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = delete;
    World& operator=(World&&) = delete;

    // Copies every live entity, including those awaiting flush, on the owner thread.
    // UUIDs and hierarchy are preserved. Handles, read scopes and destruction requests
    // stay with their original World. Allocation failure leaves the source untouched.
    [[nodiscard]] std::unique_ptr<World> clone() const;

    // Scene-wide setting, independent of entities. Mutations during a read
    // scope or outside the valid lighting ranges leave the current value intact.
    [[nodiscard]] Lighting lighting() const noexcept;
    [[nodiscard]] std::expected<void, WorldError> setLighting(Lighting light) noexcept;

    [[nodiscard]] std::expected<EntityHandle, WorldError> create(const core::Uuid& uuid);
    [[nodiscard]] std::optional<EntityHandle> find(const core::Uuid& uuid) const;
    [[nodiscard]] bool isAlive(const EntityHandle& handle) const noexcept;
    [[nodiscard]] std::expected<core::Uuid, WorldError> uuid(const EntityHandle& handle) const;
    // Assigns a nonempty UTF-8 name of at most maxEntityNameBytes bytes, or removes
    // the component with nullopt. Control characters and line separators are
    // rejected. A name is independent of Transform. Reads return an owned copy.
    [[nodiscard]] std::expected<void, WorldError> setEntityName(const EntityHandle& handle,
                                                               std::optional<std::string> name);
    [[nodiscard]] std::expected<std::optional<std::string>, WorldError> entityName(const EntityHandle& handle) const;

    // A newly created entity has no transform. Sets or adds finite local TRS.
    // The quaternion must be unit length within 1e-6 in squared norm.
    [[nodiscard]] std::expected<void, WorldError> setLocalTransform(const EntityHandle& handle, const LocalTransform& local);
    [[nodiscard]] std::expected<std::optional<LocalTransform>, WorldError> localTransform(const EntityHandle& handle) const;
    // Assigns a persistent mesh asset UUID or clears the component with nullopt.
    // Assigning requires Transform and a nonzero UUID. Resolution belongs to the
    // caller. Access uses the same entity lifetime and read-scope rules as TRS.
    [[nodiscard]] std::expected<void, WorldError> setMeshAsset(const EntityHandle& handle, std::optional<core::Uuid> asset);
    [[nodiscard]] std::expected<std::optional<core::Uuid>, WorldError> meshAsset(const EntityHandle& handle) const;
    // A finish overrides embedded materials for this instance only. It requires a mesh,
    // survives asset replacement and is cleared with the mesh or explicitly with nullopt.
    [[nodiscard]] std::expected<void, WorldError> setSurfaceFinish(const EntityHandle& handle,
                                                                  std::optional<SurfaceFinish> finish);
    [[nodiscard]] std::expected<std::optional<SurfaceFinish>, WorldError> surfaceFinish(const EntityHandle& handle) const;
    // Assigns a box with finite, positive half extents, or clears it with nullopt.
    // Assigning requires a Transform. Remove any segment and rigid body before clearing its box.
    [[nodiscard]] std::expected<void, WorldError> setBoxCollider(const EntityHandle& handle,
                                                                std::optional<BoxHalfExtents> halfExtents);
    [[nodiscard]] std::expected<std::optional<BoxHalfExtents>, WorldError> boxCollider(const EntityHandle& handle) const;
    // A box without an explicit body is static. Assigning requires a collider and,
    // for moving bodies, a root Transform. Mass and friction use the inclusive limits
    // above, restitution is in [0, 1]. Reads return a copy. Failed writes preserve state.
    [[nodiscard]] std::expected<void, WorldError> setRigidBody(const EntityHandle& handle,
                                                              std::optional<RigidBody> body);
    [[nodiscard]] std::expected<std::optional<RigidBody>, WorldError> rigidBody(const EntityHandle& handle) const;
    // Segments require a box with implicit or explicit static motion. Passing nullopt
    // removes only the segment. Invalid settings or motion leave all components intact.
    [[nodiscard]] std::expected<void, WorldError> setDestructibleSegment(
        const EntityHandle& handle, std::optional<DestructibleSegment> segment);
    [[nodiscard]] std::expected<std::optional<DestructibleSegment>, WorldError> destructibleSegment(
        const EntityHandle& handle) const;
    // Both entities need transforms. Clearing or changing the parent preserves local TRS.
    [[nodiscard]] std::expected<void, WorldError> setParent(const EntityHandle& child, std::optional<EntityHandle> parent);
    [[nodiscard]] std::expected<std::optional<EntityHandle>, WorldError> parent(const EntityHandle& child) const;
    // Composes parent * local using T * R * S. Reports non-finite composition.
    [[nodiscard]] std::expected<AffineMatrix, WorldError> worldMatrix(const EntityHandle& handle) const;
    // Evaluates the same hierarchy with one prospective local transform.
    [[nodiscard]] std::expected<AffineMatrix, WorldError> worldMatrixWithLocal(
        const EntityHandle& handle, const EntityHandle& edited, const LocalTransform& local) const;
    // Maps a subtree entity into its ancestor's local space, excluding the
    // ancestor's Transform. Unrelated, invalid and overflowed poses are absent.
    [[nodiscard]] std::optional<AffineMatrix> localMatrixInSubtree(const EntityHandle& handle,
                                                                const EntityHandle& ancestor) const;

    // A live entity remains readable until flush. Repeated requests are idempotent.
    [[nodiscard]] std::expected<void, WorldError> requestDestroy(const EntityHandle& handle);
    // Applies pending requests in submission order and returns the removal count.
    // Children of removed parents become roots and keep their local TRS.
    [[nodiscard]] std::expected<std::size_t, WorldError> flush();

    // True on the owner thread until the outermost forEach exits, including exceptional exits.
    [[nodiscard]] bool readInProgress() const noexcept;

    // World must outlive the traversal. The visitor borrows its arguments only
    // for that invocation and may copy them.
    // Reads and destruction requests are allowed during traversal. Other writes
    // report readInProgress. Traversal order is unspecified. A throwing visitor's
    // exception propagates and any accepted requests remain queued.
    void forEach(const std::function<void(const EntityHandle&, const core::Uuid&)>& visitor) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kinetik::world
