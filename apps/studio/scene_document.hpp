#pragma once

#include <kinetik/serialization/prefab.hpp>
#include <kinetik/serialization/scene.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace kinetik::studio {

// Owns the authoring World and its undo history. Access and mutation run on the
// owning thread. Borrowed World access must not overlap a document mutation.
class SceneDocument final {
public:
    explicit SceneDocument(core::Uuid sceneId);
    explicit SceneDocument(serialization::LoadedScene scene);
    SceneDocument(const SceneDocument&) = delete;
    SceneDocument& operator=(const SceneDocument&) = delete;

    [[nodiscard]] const world::World& world() const noexcept { return *world_; }
    [[nodiscard]] const core::Uuid& id() const noexcept { return id_; }

    // Edits throw std::runtime_error on rejected input and return false for a no-op.
    // Transform edits and reparenting require a Transform. Reparenting keeps local TRS.
    [[nodiscard]] bool create(const core::Uuid& id, std::optional<core::Uuid> parent = {});
    [[nodiscard]] bool erase(const core::Uuid& id);
    [[nodiscard]] bool setLocalTransform(const core::Uuid& id, const world::LocalTransform& local);
    [[nodiscard]] bool reparent(const core::Uuid& id, std::optional<core::Uuid> parent);
    // Assigns an external mesh UUID to an entity with a Transform. An empty
    // value removes the reference. Resource loading belongs to the caller.
    [[nodiscard]] bool setMeshAsset(const core::Uuid& id, std::optional<core::Uuid> asset);
    [[nodiscard]] bool setSurfaceFinish(const core::Uuid& id, std::optional<world::SurfaceFinish> finish);
    [[nodiscard]] bool setLighting(world::Lighting light);
    [[nodiscard]] bool setBoxCollider(const core::Uuid& id, std::optional<world::BoxHalfExtents> box);
    // A body requires a collider. Removal restores the implicit static collider.
    [[nodiscard]] bool setRigidBody(const core::Uuid& id, std::optional<world::RigidBody> body);
    // Each segment uses its owner UUID and requires a static collider.
    [[nodiscard]] bool setDestructibleSegment(const core::Uuid& id, std::optional<world::DestructibleSegment> segment);
    [[nodiscard]] bool setName(const core::Uuid& id, std::optional<std::string> name);

    // Returns an independent snapshot with template IDs and components preserved.
    // The selected root is detached from its scene parent.
    [[nodiscard]] serialization::LoadedPrefab copyPrefab(const core::Uuid& root, const core::Uuid& prefabId) const;
    // Supply one new entity ID per template entity. IDs are assigned breadth-first
    // starting at the root, sorting siblings by template UUID. Placement is one
    // undoable command and returns the new root ID.
    [[nodiscard]] core::Uuid instantiatePrefab(const serialization::LoadedPrefab& prefab,
                                                std::span<const core::Uuid> newIds,
                                                std::optional<core::Uuid> parent = {});

    [[nodiscard]] bool canUndo() const noexcept { return cursor_ != 0; }
    [[nodiscard]] bool canRedo() const noexcept { return cursor_ < history_.size(); }
    [[nodiscard]] bool dirty() const noexcept { return savedCursor_ != cursor_; }
    [[nodiscard]] bool undo();
    [[nodiscard]] bool redo();
    void markSaved() noexcept { savedCursor_ = cursor_; }

private:
    struct EntityState {
        core::Uuid id;
        std::optional<world::LocalTransform> local;
        std::optional<core::Uuid> parent;
        std::optional<core::Uuid> meshAsset;
        std::optional<world::SurfaceFinish> finish;
        std::optional<world::BoxHalfExtents> boxCollider;
        std::optional<world::RigidBody> body;
        std::optional<world::DestructibleSegment> segment;
        std::optional<std::string> name;
    };
    struct Create { EntityState entity; };
    struct PlacePrefab { std::vector<EntityState> entities; };
    struct Erase {
        EntityState entity;
        std::vector<core::Uuid> children;
    };
    struct SetTransform {
        core::Uuid id;
        world::LocalTransform previous;
        world::LocalTransform next;
    };
    struct SetLighting {
        world::Lighting previous;
        world::Lighting next;
    };
    struct Reparent {
        core::Uuid id;
        std::optional<core::Uuid> previous;
        std::optional<core::Uuid> next;
    };
    template <class T>
    struct SetComponent {
        core::Uuid id;
        std::optional<T> previous;
        std::optional<T> next;
    };
    struct SetMeshAsset {
        core::Uuid id;
        std::optional<core::Uuid> previous;
        std::optional<core::Uuid> next;
        std::optional<world::SurfaceFinish> removedFinish;
    };
    using SetSurfaceFinish = SetComponent<world::SurfaceFinish>;
    using SetBoxCollider = SetComponent<world::BoxHalfExtents>;
    using SetName = SetComponent<std::string>;
    using SetRigidBody = SetComponent<world::RigidBody>;
    using SetSegment = SetComponent<world::DestructibleSegment>;
    using Command = std::variant<Create, Erase, SetTransform, Reparent, PlacePrefab, SetMeshAsset, SetBoxCollider,
                                 SetName, SetRigidBody, SetSegment, SetSurfaceFinish, SetLighting>;

    [[nodiscard]] world::EntityHandle entity(const core::Uuid& id) const;
    [[nodiscard]] std::optional<core::Uuid> parentOf(const world::EntityHandle& child) const;
    [[nodiscard]] static EntityState captureEntity(const world::World& source, const world::EntityHandle& handle,
                                                    const core::Uuid& id);
    [[nodiscard]] static std::vector<EntityState> prefabSubtree(const world::World& source,
                                                               std::optional<core::Uuid> root);
    static void createEntity(world::World& target, const EntityState& state);
    void addEntity(const EntityState& state);
    void removeEntity(const core::Uuid& id);
    bool record(Command command);
    void apply(const Command& command, bool forward);

    core::Uuid id_;
    std::unique_ptr<world::World> world_;
    std::size_t entityCount_ = 0;
    std::vector<Command> history_;
    std::size_t cursor_ = 0;
    std::optional<std::size_t> savedCursor_ = 0;
};

} // namespace kinetik::studio
