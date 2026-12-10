#pragma once

#include <kinetik/serialization/scene.hpp>

#include <cstddef>
#include <memory>
#include <optional>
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
    };
    struct Create { EntityState entity; };
    struct Erase {
        EntityState entity;
        std::vector<core::Uuid> children;
    };
    struct SetTransform {
        core::Uuid id;
        world::LocalTransform previous;
        world::LocalTransform next;
    };
    struct Reparent {
        core::Uuid id;
        std::optional<core::Uuid> previous;
        std::optional<core::Uuid> next;
    };
    using Command = std::variant<Create, Erase, SetTransform, Reparent>;

    [[nodiscard]] world::EntityHandle entity(const core::Uuid& id) const;
    [[nodiscard]] std::optional<core::Uuid> parentOf(const world::EntityHandle& child) const;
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
