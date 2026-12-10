#include "scene_document.hpp"

#include <expected>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace kinetik::studio {
namespace {

constexpr std::size_t maxUndoCommands = 256;

std::string_view describe(world::WorldError error) noexcept
{
    using enum world::WorldError;
    switch (error) {
    case invalidUuid: return "UUID must be nonzero";
    case duplicateUuid: return "entity UUID already exists";
    case invalidEntity: return "entity does not exist";
    case readInProgress: return "world traversal in progress";
    case capacityExhausted: return "world capacity exhausted";
    case missingTransform: return "entity requires a Transform";
    case invalidTransform: return "transform must be finite with a unit quaternion";
    case parentCycle: return "parenting would create a cycle";
    case transformOverflow: return "world transform overflow";
    }
    return "unknown world error";
}

template <class T>
T checked(std::expected<T, world::WorldError> result, std::string_view operation)
{
    if (!result) {
        throw std::runtime_error{std::string{operation} + ": " + std::string{describe(result.error())}};
    }
    return std::move(result).value();
}

} // namespace

SceneDocument::SceneDocument(core::Uuid sceneId)
    : SceneDocument(serialization::LoadedScene{sceneId, std::make_unique<world::World>()})
{
}

SceneDocument::SceneDocument(serialization::LoadedScene scene)
    : id_{scene.id}, world_{std::move(scene.world)}
{
    if (id_ == core::Uuid{} || !world_) {
        throw std::runtime_error{"Scene document requires a nonzero scene UUID and an authoring World"};
    }
    if (checked(world_->flush(), "Open scene") != 0) {
        throw std::runtime_error{"Loaded scene contains pending entity destruction"};
    }
    world_->forEach([this](const auto&, const auto&) {
        if (++entityCount_ > serialization::maxSceneEntities) {
            throw std::runtime_error{"Scene exceeds the entity limit"};
        }
    });
    history_.reserve(maxUndoCommands);
}

world::EntityHandle SceneDocument::entity(const core::Uuid& id) const
{
    if (auto handle = world_->find(id)) {
        return *handle;
    }
    throw std::runtime_error{"Unknown scene entity " + core::uuidString(id)};
}

std::optional<core::Uuid> SceneDocument::parentOf(const world::EntityHandle& child) const
{
    const auto parent = checked(world_->parent(child), "Read scene parent");
    if (!parent) {
        return std::nullopt;
    }
    return checked(world_->uuid(*parent), "Read scene parent UUID");
}

bool SceneDocument::create(const core::Uuid& id, std::optional<core::Uuid> parent)
{
    return record(Create{{id, world::LocalTransform{}, parent}});
}

bool SceneDocument::erase(const core::Uuid& id)
{
    const auto selected = entity(id);
    Erase command{{id, checked(world_->localTransform(selected), "Read scene transform"), {}}, {}};
    if (command.entity.local) {
        command.entity.parent = parentOf(selected);
        world_->forEach([&](const world::EntityHandle& candidate, const core::Uuid& candidateId) {
            const auto parent = world_->parent(candidate);
            if (parent && *parent == selected) {
                command.children.push_back(candidateId);
            }
        });
    }
    return record(std::move(command));
}

bool SceneDocument::setLocalTransform(const core::Uuid& id, const world::LocalTransform& local)
{
    const auto previous = checked(world_->localTransform(entity(id)), "Read scene transform");
    if (!previous) {
        throw std::runtime_error{"Edit scene transform: entity requires a Transform"};
    }
    if (*previous == local) {
        return false;
    }
    return record(SetTransform{id, *previous, local});
}

bool SceneDocument::reparent(const core::Uuid& id, std::optional<core::Uuid> parent)
{
    const auto previous = parentOf(entity(id));
    if (previous == parent) {
        return false;
    }
    return record(Reparent{id, previous, parent});
}

void SceneDocument::addEntity(const EntityState& state)
{
    if (entityCount_ >= serialization::maxSceneEntities) {
        throw std::runtime_error{"Scene exceeds the entity limit"};
    }
    std::optional<world::EntityHandle> parent;
    if (state.parent) {
        parent = entity(*state.parent);
        if (!checked(world_->localTransform(*parent), "Read scene parent transform")) {
            throw std::runtime_error{"Create scene entity: parent requires a Transform"};
        }
    }
    const auto created = checked(world_->create(state.id), "Create scene entity");
    try {
        if (state.local) {
            checked(world_->setLocalTransform(created, *state.local), "Set scene entity transform");
        }
        if (parent) {
            checked(world_->setParent(created, parent), "Set scene entity parent");
        }
    } catch (...) {
        checked(world_->requestDestroy(created), "Roll back scene entity creation");
        checked(world_->flush(), "Roll back scene entity creation");
        throw;
    }
    ++entityCount_;
}

void SceneDocument::removeEntity(const core::Uuid& id)
{
    const auto handle = entity(id);
    // Check the read scope before queuing destruction. requestDestroy itself is
    // allowed during a traversal, while a document command needs immediate removal.
    checked(world_->flush(), "Begin scene entity removal");
    checked(world_->requestDestroy(handle), "Remove scene entity");
    checked(world_->flush(), "Remove scene entity");
    --entityCount_;
}

void SceneDocument::apply(const Command& command, bool forward)
{
    std::visit([&](const auto& edit) {
        using Edit = std::remove_cvref_t<decltype(edit)>;
        if constexpr (std::is_same_v<Edit, Create>) {
            if (forward) {
                addEntity(edit.entity);
            } else {
                removeEntity(edit.entity.id);
            }
        } else if constexpr (std::is_same_v<Edit, Erase>) {
            if (forward) {
                removeEntity(edit.entity.id);
            } else {
                addEntity(edit.entity);
                const auto restored = entity(edit.entity.id);
                try {
                    for (const auto& child : edit.children) {
                        checked(world_->setParent(entity(child), restored), "Restore scene child parent");
                    }
                } catch (...) {
                    removeEntity(edit.entity.id);
                    throw;
                }
            }
        } else if constexpr (std::is_same_v<Edit, SetTransform>) {
            checked(world_->setLocalTransform(entity(edit.id), forward ? edit.next : edit.previous),
                    "Edit scene transform");
        } else if constexpr (std::is_same_v<Edit, Reparent>) {
            const auto& parent = forward ? edit.next : edit.previous;
            checked(world_->setParent(entity(edit.id), parent ? std::optional{entity(*parent)} : std::nullopt),
                    "Reparent scene entity");
        }
    }, command);
}

bool SceneDocument::record(Command command)
{
    static_assert(std::is_nothrow_move_constructible_v<Command> && std::is_nothrow_move_assignable_v<Command>);
    apply(command, true);
    if (savedCursor_ && *savedCursor_ > cursor_) {
        savedCursor_.reset();
    }
    history_.erase(history_.begin() + static_cast<std::ptrdiff_t>(cursor_), history_.end());
    if (history_.size() == maxUndoCommands) {
        history_.erase(history_.begin());
        --cursor_;
        if (savedCursor_ == 0) {
            savedCursor_.reset();
        } else if (savedCursor_) {
            --*savedCursor_;
        }
    }
    history_.push_back(std::move(command));
    ++cursor_;
    return true;
}

bool SceneDocument::undo()
{
    if (!canUndo()) {
        return false;
    }
    apply(history_[cursor_ - 1], false);
    --cursor_;
    return true;
}

bool SceneDocument::redo()
{
    if (!canRedo()) {
        return false;
    }
    apply(history_[cursor_], true);
    ++cursor_;
    return true;
}

} // namespace kinetik::studio
