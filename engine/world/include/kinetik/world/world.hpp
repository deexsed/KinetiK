#pragma once

#include <kinetik/core/uuid.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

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
};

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

    [[nodiscard]] std::expected<EntityHandle, WorldError> create(const core::Uuid& uuid);
    [[nodiscard]] std::optional<EntityHandle> find(const core::Uuid& uuid) const;
    [[nodiscard]] bool isAlive(const EntityHandle& handle) const noexcept;

    // A live entity remains readable until flush. Repeated requests are idempotent.
    [[nodiscard]] std::expected<void, WorldError> requestDestroy(const EntityHandle& handle);
    // Applies pending requests in submission order and returns the removal count.
    [[nodiscard]] std::expected<std::size_t, WorldError> flush();

    // World must outlive the traversal. The visitor borrows its arguments only
    // for that invocation and may copy them.
    // Reads and destruction requests are allowed during traversal. Create and flush
    // report readInProgress. Traversal order is unspecified. A throwing visitor's
    // exception propagates and any accepted requests remain queued.
    void forEach(const std::function<void(const EntityHandle&, const core::Uuid&)>& visitor) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kinetik::world
