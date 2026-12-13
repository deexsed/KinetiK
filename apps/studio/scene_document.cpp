#include "scene_document.hpp"

#include <algorithm>
#include <expected>
#include <map>
#include <set>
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
    case missingMesh: return "a surface finish requires a mesh";
    case invalidSurfaceFinish: return "invalid surface finish";
    case invalidLighting: return "lighting values out of bounds";
    case invalidTransform: return "transform must be finite with a unit quaternion";
    case invalidCollider: return "box half-extents must be finite and positive";
    case missingCollider: return "a rigid body or destructible segment requires a collider";
    case invalidDestructibleSegment: return "invalid segment health or debris count";
    case segmentRequiresStatic: return "a destructible segment requires a static collider";
    case invalidRigidBody: return "invalid motion, mass, friction or restitution";
    case movingBodyRequiresRoot: return "dynamic and kinematic bodies must be scene roots";
    case invalidName: return "use a single-line UTF-8 name of up to 256 bytes";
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

world::EntityHandle findEntity(const world::World& source, const core::Uuid& id)
{
    if (auto handle = source.find(id)) {
        return *handle;
    }
    throw std::runtime_error{"Unknown scene entity " + core::uuidString(id)};
}

std::optional<core::Uuid> readParent(const world::World& source, const world::EntityHandle& child)
{
    const auto parent = checked(source.parent(child), "Read scene parent");
    if (!parent) {
        return std::nullopt;
    }
    return checked(source.uuid(*parent), "Read scene parent UUID");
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
    return findEntity(*world_, id);
}

std::optional<core::Uuid> SceneDocument::parentOf(const world::EntityHandle& child) const
{
    return readParent(*world_, child);
}

bool SceneDocument::create(const core::Uuid& id, std::optional<core::Uuid> parent)
{
    return record(Create{{id, world::LocalTransform{}, parent, {}, {}, {}, {}, {}, {}}});
}

SceneDocument::EntityState SceneDocument::captureEntity(const world::World& source, const world::EntityHandle& handle,
                                                        const core::Uuid& id)
{
    const auto local = checked(source.localTransform(handle), "Read scene transform");
    return {id, local, local ? readParent(source, handle) : std::nullopt,
            checked(source.meshAsset(handle), "Read scene mesh asset"),
            checked(source.surfaceFinish(handle), "Read scene surface finish"),
            checked(source.boxCollider(handle), "Read scene box collider"),
            checked(source.rigidBody(handle), "Read scene rigid body"),
            checked(source.destructibleSegment(handle), "Read scene destructible segment"),
            checked(source.entityName(handle), "Read scene entity name")};
}

bool SceneDocument::erase(const core::Uuid& id)
{
    const auto selected = entity(id);
    Erase command{captureEntity(*world_, selected, id), {}};
    if (command.entity.local) {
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

bool SceneDocument::setMeshAsset(const core::Uuid& id, std::optional<core::Uuid> asset)
{
    const auto handle = entity(id);
    const auto previous = checked(world_->meshAsset(handle), "Read scene mesh asset");
    if (previous == asset) {
        return false;
    }
    const auto removedFinish = asset ? std::nullopt : checked(world_->surfaceFinish(handle), "Read scene surface finish");
    return record(SetMeshAsset{id, previous, asset, removedFinish});
}

bool SceneDocument::setSurfaceFinish(const core::Uuid& id, std::optional<world::SurfaceFinish> finish)
{
    const auto previous = checked(world_->surfaceFinish(entity(id)), "Read scene surface finish");
    if (previous == finish) {
        return false;
    }
    return record(SetSurfaceFinish{id, previous, finish});
}

bool SceneDocument::setLighting(world::Lighting light)
{
    const auto previous = world_->lighting();
    return previous != light && record(SetLighting{previous, light});
}

bool SceneDocument::setBoxCollider(const core::Uuid& id, std::optional<world::BoxHalfExtents> box)
{
    const auto previous = checked(world_->boxCollider(entity(id)), "Read scene box collider");
    if (previous == box) {
        return false;
    }
    return record(SetBoxCollider{id, previous, box});
}

bool SceneDocument::setRigidBody(const core::Uuid& id, std::optional<world::RigidBody> body)
{
    const auto previous = checked(world_->rigidBody(entity(id)), "Read scene rigid body");
    if (previous == body) {
        return false;
    }
    return record(SetRigidBody{id, previous, body});
}

bool SceneDocument::setDestructibleSegment(const core::Uuid& id, std::optional<world::DestructibleSegment> segment)
{
    const auto previous = checked(world_->destructibleSegment(entity(id)), "Read scene destructible segment");
    if (previous == segment) {
        return false;
    }
    return record(SetSegment{id, previous, segment});
}

bool SceneDocument::setName(const core::Uuid& id, std::optional<std::string> name)
{
    auto previous = checked(world_->entityName(entity(id)), "Read scene entity name");
    if (previous == name) {
        return false;
    }
    return record(SetName{id, std::move(previous), std::move(name)});
}

std::vector<SceneDocument::EntityState> SceneDocument::prefabSubtree(const world::World& source,
                                                                   std::optional<core::Uuid> root)
{
    std::map<std::optional<core::Uuid>, std::vector<EntityState>> children;
    std::vector<EntityState> result;
    std::size_t count = 0;
    source.forEach([&](const world::EntityHandle& handle, const core::Uuid& id) {
        if (++count > serialization::maxSceneEntities) {
            throw std::runtime_error{"Prefab source exceeds the entity limit"};
        }
        auto state = captureEntity(source, handle, id);
        if (!state.local) {
            if (!root || id == root) {
                throw std::runtime_error{"Prefab entities require a Transform"};
            }
            return;
        }
        if (root && id == *root) {
            state.parent.reset();
            result.push_back(std::move(state));
        } else {
            children[state.parent].push_back(std::move(state));
        }
    });

    if (!root) {
        const auto roots = children.find(std::nullopt);
        if (roots == children.end() || roots->second.size() != 1) {
            throw std::runtime_error{"Prefab requires exactly one root"};
        }
        result.push_back(roots->second.front());
    } else if (result.empty()) {
        throw std::runtime_error{"Unknown prefab root " + core::uuidString(*root)};
    }

    for (std::size_t i = 0; i < result.size(); ++i) {
        const auto branch = children.find(result[i].id);
        if (branch != children.end()) {
            auto& siblings = branch->second;
            std::ranges::sort(siblings, {}, &EntityState::id);
            result.insert(result.end(), siblings.begin(), siblings.end());
        }
    }
    if (!root && result.size() != count) {
        throw std::runtime_error{"Prefab contains entities outside its root hierarchy"};
    }
    return result;
}

serialization::LoadedPrefab SceneDocument::copyPrefab(const core::Uuid& root, const core::Uuid& prefabId) const
{
    if (prefabId == core::Uuid{}) {
        throw std::runtime_error{"Prefab UUID must be nonzero"};
    }
    const auto states = prefabSubtree(*world_, root);
    auto snapshot = std::make_unique<world::World>();
    for (const auto& state : states) {
        createEntity(*snapshot, state);
    }
    return {prefabId, std::move(snapshot)};
}

core::Uuid SceneDocument::instantiatePrefab(const serialization::LoadedPrefab& prefab,
                                            std::span<const core::Uuid> newIds,
                                            std::optional<core::Uuid> parent)
{
    if (!prefab.world || prefab.id == core::Uuid{}) {
        throw std::runtime_error{"Prefab requires a nonzero UUID and an authoring World"};
    }
    auto states = prefabSubtree(*prefab.world, std::nullopt);
    if (newIds.size() != states.size()) {
        throw std::runtime_error{"Prefab placement requires one new UUID per entity"};
    }
    if (states.size() > serialization::maxSceneEntities - entityCount_) {
        throw std::runtime_error{"Scene exceeds the entity limit"};
    }
    std::set<core::Uuid> used;
    std::map<core::Uuid, core::Uuid> remapped;
    for (std::size_t i = 0; i < states.size(); ++i) {
        const auto& id = newIds[i];
        if (id == core::Uuid{} || world_->find(id) || !used.insert(id).second) {
            throw std::runtime_error{"Prefab placement UUIDs must be nonzero and unique in the scene"};
        }
        remapped.emplace(states[i].id, id);
    }
    for (auto& state : states) {
        state.id = remapped.at(state.id);
        state.parent = state.parent ? std::optional{remapped.at(*state.parent)} : parent;
    }
    const auto placedRoot = states.front().id;
    record(PlacePrefab{std::move(states)});
    return placedRoot;
}

void SceneDocument::createEntity(world::World& target, const EntityState& state)
{
    std::optional<world::EntityHandle> parent;
    if (state.parent) {
        parent = findEntity(target, *state.parent);
        if (!checked(target.localTransform(*parent), "Read scene parent transform")) {
            throw std::runtime_error{"Create scene entity: parent requires a Transform"};
        }
    }
    const auto created = checked(target.create(state.id), "Create scene entity");
    try {
        if (state.local) {
            checked(target.setLocalTransform(created, *state.local), "Set scene entity transform");
        }
        if (parent) {
            checked(target.setParent(created, parent), "Set scene entity parent");
        }
        if (state.meshAsset) {
            checked(target.setMeshAsset(created, state.meshAsset), "Set scene mesh asset");
        }
        if (state.finish) {
            checked(target.setSurfaceFinish(created, state.finish), "Set scene surface finish");
        }
        if (state.boxCollider) {
            checked(target.setBoxCollider(created, state.boxCollider), "Set scene box collider");
        }
        if (state.body) {
            checked(target.setRigidBody(created, state.body), "Set scene rigid body");
        }
        if (state.segment) {
            checked(target.setDestructibleSegment(created, state.segment), "Set scene destructible segment");
        }
        if (state.name) {
            checked(target.setEntityName(created, state.name), "Set scene entity name");
        }
    } catch (...) {
        checked(target.requestDestroy(created), "Roll back scene entity creation");
        checked(target.flush(), "Roll back scene entity creation");
        throw;
    }
}

void SceneDocument::addEntity(const EntityState& state)
{
    if (entityCount_ >= serialization::maxSceneEntities) {
        throw std::runtime_error{"Scene exceeds the entity limit"};
    }
    createEntity(*world_, state);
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
        } else if constexpr (std::is_same_v<Edit, PlacePrefab>) {
            auto count = edit.entities.size();
            if (forward) {
                count = 0;
                try {
                    for (const auto& state : edit.entities) {
                        addEntity(state);
                        ++count;
                    }
                } catch (...) {
                    while (count != 0) {
                        removeEntity(edit.entities[--count].id);
                    }
                    throw;
                }
            } else {
                while (count != 0) {
                    removeEntity(edit.entities[--count].id);
                }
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
        } else if constexpr (std::is_same_v<Edit, SetMeshAsset>) {
            const auto handle = entity(edit.id);
            checked(world_->setMeshAsset(handle, forward ? edit.next : edit.previous), "Set scene mesh asset");
            if (!forward && edit.removedFinish) {
                checked(world_->setSurfaceFinish(handle, edit.removedFinish), "Restore scene surface finish");
            }
        } else if constexpr (std::is_same_v<Edit, SetSurfaceFinish>) {
            checked(world_->setSurfaceFinish(entity(edit.id), forward ? edit.next : edit.previous),
                    "Set scene surface finish");
        } else if constexpr (std::is_same_v<Edit, SetLighting>) {
            checked(world_->setLighting(forward ? edit.next : edit.previous), "Set scene lighting");
        } else if constexpr (std::is_same_v<Edit, SetBoxCollider>) {
            checked(world_->setBoxCollider(entity(edit.id), forward ? edit.next : edit.previous),
                    "Set scene box collider");
        } else if constexpr (std::is_same_v<Edit, SetRigidBody>) {
            checked(world_->setRigidBody(entity(edit.id), forward ? edit.next : edit.previous),
                    "Set scene rigid body");
        } else if constexpr (std::is_same_v<Edit, SetSegment>) {
            checked(world_->setDestructibleSegment(entity(edit.id), forward ? edit.next : edit.previous),
                    "Set scene destructible segment");
        } else if constexpr (std::is_same_v<Edit, SetName>) {
            checked(world_->setEntityName(entity(edit.id), forward ? edit.next : edit.previous),
                    "Set scene entity name");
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
