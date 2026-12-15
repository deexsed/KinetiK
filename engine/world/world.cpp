#include <kinetik/world/world.hpp>

#include <entt/entity/registry.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <string_view>
#include <utility>
#include <vector>

namespace kinetik::world {

bool validEntityName(std::string_view name) noexcept
{
    if (name.empty() || name.size() > maxEntityNameBytes) {
        return false;
    }
    for (std::size_t i = 0; i < name.size();) {
        const auto lead = static_cast<unsigned char>(name[i++]);
        std::uint32_t codePoint = lead;
        std::uint32_t minimum = 0;
        std::size_t continuationCount = 0;
        if (lead >= 0xc2 && lead <= 0xdf) {
            codePoint = lead & 0x1f;
            minimum = 0x80;
            continuationCount = 1;
        } else if (lead >= 0xe0 && lead <= 0xef) {
            codePoint = lead & 0x0f;
            minimum = 0x800;
            continuationCount = 2;
        } else if (lead >= 0xf0 && lead <= 0xf4) {
            codePoint = lead & 0x07;
            minimum = 0x10000;
            continuationCount = 3;
        } else if (lead >= 0x80) {
            return false;
        }
        if (continuationCount > name.size() - i) {
            return false;
        }
        for (std::size_t j = 0; j < continuationCount; ++j) {
            const auto next = static_cast<unsigned char>(name[i++]);
            if ((next & 0xc0) != 0x80) {
                return false;
            }
            codePoint = (codePoint << 6) | (next & 0x3f);
        }
        if (codePoint < minimum || codePoint > 0x10ffff || (codePoint >= 0xd800 && codePoint <= 0xdfff) ||
            codePoint < 0x20 || (codePoint >= 0x7f && codePoint <= 0x9f) ||
            codePoint == 0x2028 || codePoint == 0x2029) {
            return false;
        }
    }
    return true;
}


namespace {

struct WorldIdentity final {};

struct EntityIdentity {
    core::Uuid uuid;
    std::uint64_t incarnation;
    bool pendingDestroy = false;
};

struct TransformComponent {
    LocalTransform local;
    entt::entity parent = entt::null;
};

struct MeshComponent {
    core::Uuid asset;
    std::optional<SurfaceFinish> finish;
};

struct BoxColliderComponent {
    BoxHalfExtents halfExtents;
};

struct NameComponent {
    std::string name;
};

bool allFinite(const auto& values)
{
    return std::ranges::all_of(values, [](const auto value) { return std::isfinite(value); });
}

double squaredNorm(const std::array<float, 4>& rotation)
{
    double sum = 0.0;
    for (const double component : rotation) {
        sum += component * component;
    }
    return sum;
}

AffineMatrix localMatrix(const LocalTransform& transform)
{
    const double x = transform.rotation[0];
    const double y = transform.rotation[1];
    const double z = transform.rotation[2];
    const double w = transform.rotation[3];
    const double k = 2.0 / squaredNorm(transform.rotation);
    const auto& [sx, sy, sz] = transform.scale;
    const auto& [tx, ty, tz] = transform.position;
    return {
        (1.0 - k * (y * y + z * z)) * sx, k * (x * y + z * w) * sx, k * (x * z - y * w) * sx, 0.0,
        k * (x * y - z * w) * sy, (1.0 - k * (x * x + z * z)) * sy, k * (y * z + x * w) * sy, 0.0,
        k * (x * z + y * w) * sz, k * (y * z - x * w) * sz, (1.0 - k * (x * x + y * y)) * sz, 0.0,
        tx, ty, tz, 1.0,
    };
}

AffineMatrix compose(const AffineMatrix& parent, const AffineMatrix& child)
{
    AffineMatrix result{};
    for (std::size_t column = 0; column < 4; ++column) {
        const auto offset = column * 4;
        for (std::size_t row = 0; row < 3; ++row) {
            result[offset + row] = parent[row] * child[offset] +
                                   parent[4 + row] * child[offset + 1] +
                                   parent[8 + row] * child[offset + 2] +
                                   parent[12 + row] * child[offset + 3];
        }
    }
    result[15] = 1.0;
    return result;
}

template <class Left, class Right>
bool sameOwner(const Left& lhs, const Right& rhs) noexcept
{
    return !lhs.owner_before(rhs) && !rhs.owner_before(lhs);
}

class ReadScope final {
public:
    explicit ReadScope(std::size_t& readers) noexcept : readers_{readers} { ++readers_; }
    ~ReadScope() { --readers_; }

    ReadScope(const ReadScope&) = delete;
    ReadScope& operator=(const ReadScope&) = delete;

private:
    std::size_t& readers_;
};

} // namespace

struct World::Impl {
    Lighting lighting;
    const std::shared_ptr<const void> owner = std::make_shared<const WorldIdentity>();
    entt::registry registry;
    std::map<core::Uuid, entt::entity> byUuid;
    std::vector<entt::entity> pendingDestroy;
    std::uint64_t lastIncarnation = 0;
    std::size_t readers = 0;

    [[nodiscard]] EntityHandle handleFor(entt::entity entity, const EntityIdentity& identity) const noexcept
    {
        return EntityHandle{owner, entt::to_integral(entity), identity.incarnation};
    }

    [[nodiscard]] EntityIdentity* resolve(const EntityHandle& handle) noexcept
    {
        if (!sameOwner(handle.owner_, owner)) {
            return nullptr;
        }
        const auto entity = static_cast<entt::entity>(handle.key_);
        auto* identity = registry.try_get<EntityIdentity>(entity);
        return identity && identity->incarnation == handle.incarnation_ ? identity : nullptr;
    }

    [[nodiscard]] std::expected<TransformComponent*, WorldError> resolveTransform(const EntityHandle& handle) noexcept
    {
        if (!resolve(handle)) {
            return std::unexpected{WorldError::invalidEntity};
        }
        if (auto* transform = registry.try_get<TransformComponent>(static_cast<entt::entity>(handle.key_))) {
            return transform;
        }
        return std::unexpected{WorldError::missingTransform};
    }

    [[nodiscard]] std::expected<std::optional<AffineMatrix>, WorldError> matrix(
        const TransformComponent* transform, const TransformComponent* edited, const LocalTransform* replacement) const
    {
        std::optional<AffineMatrix> result;
        while (transform != edited || replacement) {
            const auto local = localMatrix(transform == edited ? *replacement : transform->local);
            result = result ? compose(local, *result) : local;
            if (!allFinite(*result)) {
                return std::unexpected{WorldError::transformOverflow};
            }
            if (transform->parent == entt::null) {
                return !edited || replacement ? result : std::nullopt;
            }
            transform = &registry.get<TransformComponent>(transform->parent);
        }
        return result.value_or(localMatrix(LocalTransform{}));
    }
};

EntityHandle::EntityHandle(const std::shared_ptr<const void>& owner, std::uint32_t key,
                           std::uint64_t incarnation) noexcept
    : owner_{owner}, key_{key}, incarnation_{incarnation}
{
}

bool operator==(const EntityHandle& lhs, const EntityHandle& rhs) noexcept
{
    return lhs.key_ == rhs.key_ && lhs.incarnation_ == rhs.incarnation_ && sameOwner(lhs.owner_, rhs.owner_);
}

World::World() : impl_{std::make_unique<Impl>()} {}
World::~World() = default;

Lighting World::lighting() const noexcept
{
    return impl_->lighting;
}

std::expected<void, WorldError> World::setLighting(Lighting light) noexcept
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!validLighting(light)) {
        return std::unexpected{WorldError::invalidLighting};
    }
    impl_->lighting = light;
    return {};
}

std::unique_ptr<World> World::clone() const
{
    auto result = std::make_unique<World>();
    const auto& source = std::as_const(impl_->registry);
    auto& target = *result->impl_;
    target.lighting = impl_->lighting;

    // Recreate identities before resolving parent links, regardless of creation order.
    for (const auto& entry : impl_->byUuid) {
        static_cast<void>(result->create(entry.first).value());
    }
    for (const auto& [uuid, entity] : impl_->byUuid) {
        const auto copy = target.byUuid.at(uuid);
        if (const auto* transform = source.try_get<TransformComponent>(entity)) {
            auto local = *transform;
            if (local.parent != entt::null) {
                local.parent = target.byUuid.at(source.get<EntityIdentity>(local.parent).uuid);
            }
            target.registry.emplace<TransformComponent>(copy, local);
        }
        const auto copyValue = [&]<class T>(const T* component) {
            if (component) {
                target.registry.emplace<T>(copy, *component);
            }
        };
        copyValue(source.try_get<NameComponent>(entity));
        copyValue(source.try_get<MeshComponent>(entity));
        copyValue(source.try_get<BoxColliderComponent>(entity));
        copyValue(source.try_get<RigidBody>(entity));
        copyValue(source.try_get<DestructibleSegment>(entity));
    }
    return result;
}

std::expected<EntityHandle, WorldError> World::create(const core::Uuid& uuid)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (uuid == core::Uuid{}) {
        return std::unexpected{WorldError::invalidUuid};
    }
    constexpr auto maxEntities = entt::entt_traits<entt::entity>::entity_mask;
    if (impl_->byUuid.size() == maxEntities || impl_->lastIncarnation == std::numeric_limits<std::uint64_t>::max()) {
        return std::unexpected{WorldError::capacityExhausted};
    }
    const auto [entry, inserted] = impl_->byUuid.try_emplace(uuid, entt::null);
    if (!inserted) {
        return std::unexpected{WorldError::duplicateUuid};
    }

    entt::entity entity = entt::null;
    const auto incarnation = impl_->lastIncarnation + 1;
    try {
        entity = impl_->registry.create();
        const auto& identity = impl_->registry.emplace<EntityIdentity>(entity, EntityIdentity{uuid, incarnation});
        entry->second = entity;
        impl_->lastIncarnation = incarnation;
        return impl_->handleFor(entity, identity);
    } catch (...) {
        if (entity != entt::null) {
            impl_->registry.destroy(entity);
        }
        impl_->byUuid.erase(entry);
        throw;
    }
}

std::optional<EntityHandle> World::find(const core::Uuid& uuid) const
{
    const auto entry = impl_->byUuid.find(uuid);
    if (entry == impl_->byUuid.end()) {
        return std::nullopt;
    }
    const auto entity = entry->second;
    return impl_->handleFor(entity, std::as_const(impl_->registry).get<EntityIdentity>(entity));
}

bool World::isAlive(const EntityHandle& handle) const noexcept
{
    return impl_->resolve(handle) != nullptr;
}

std::expected<core::Uuid, WorldError> World::uuid(const EntityHandle& handle) const
{
    if (const auto* identity = impl_->resolve(handle)) {
        return identity->uuid;
    }
    return std::unexpected{WorldError::invalidEntity};
}

std::expected<void, WorldError> World::setLocalTransform(const EntityHandle& handle, const LocalTransform& local)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    const auto transform = impl_->resolveTransform(handle);
    if (!transform && transform.error() != WorldError::missingTransform) {
        return std::unexpected{transform.error()};
    }
    if (!allFinite(local.position) || !allFinite(local.scale) ||
        !(std::abs(squaredNorm(local.rotation) - 1.0) <= 1e-6)) {
        return std::unexpected{WorldError::invalidTransform};
    }
    if (transform) {
        (*transform)->local = local;
    } else {
        impl_->registry.emplace<TransformComponent>(static_cast<entt::entity>(handle.key_), TransformComponent{local});
    }
    return {};
}

std::expected<std::optional<LocalTransform>, WorldError> World::localTransform(const EntityHandle& handle) const
{
    const auto transform = impl_->resolveTransform(handle);
    if (transform) {
        return (*transform)->local;
    }
    if (transform.error() == WorldError::missingTransform) {
        return std::nullopt;
    }
    return std::unexpected{transform.error()};
}

std::expected<void, WorldError> World::setMeshAsset(const EntityHandle& handle, std::optional<core::Uuid> asset)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto entity = static_cast<entt::entity>(handle.key_);
    auto& registry = impl_->registry;
    if (asset) {
        if (*asset == core::Uuid{}) {
            return std::unexpected{WorldError::invalidUuid};
        }
        if (!registry.all_of<TransformComponent>(entity)) {
            return std::unexpected{WorldError::missingTransform};
        }
        registry.get_or_emplace<MeshComponent>(entity).asset = *asset;
    } else if (registry.all_of<MeshComponent>(entity)) {
        registry.remove<MeshComponent>(entity);
    }
    return {};
}

std::expected<std::optional<core::Uuid>, WorldError> World::meshAsset(const EntityHandle& handle) const
{
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto& registry = std::as_const(impl_->registry);
    if (const auto* mesh = registry.try_get<MeshComponent>(static_cast<entt::entity>(handle.key_))) {
        return mesh->asset;
    }
    return std::nullopt;
}

std::expected<void, WorldError> World::setSurfaceFinish(const EntityHandle& handle,
                                                      std::optional<SurfaceFinish> finish)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    if (finish && !validSurfaceFinish(*finish)) {
        return std::unexpected{WorldError::invalidSurfaceFinish};
    }
    if (auto* mesh = impl_->registry.try_get<MeshComponent>(static_cast<entt::entity>(handle.key_))) {
        mesh->finish = finish;
    } else if (finish) {
        return std::unexpected{WorldError::missingMesh};
    }
    return {};
}

std::expected<std::optional<SurfaceFinish>, WorldError> World::surfaceFinish(const EntityHandle& handle) const
{
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto& registry = std::as_const(impl_->registry);
    if (const auto* mesh = registry.try_get<MeshComponent>(static_cast<entt::entity>(handle.key_))) {
        return mesh->finish;
    }
    return std::nullopt;
}

std::expected<void, WorldError> World::setBoxCollider(const EntityHandle& handle,
                                                    std::optional<BoxHalfExtents> halfExtents)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto entity = static_cast<entt::entity>(handle.key_);
    auto& registry = impl_->registry;
    if (halfExtents) {
        if (!std::ranges::all_of(*halfExtents, [](float extent) { return std::isfinite(extent) && extent > 0.0f; })) {
            return std::unexpected{WorldError::invalidCollider};
        }
        if (!registry.all_of<TransformComponent>(entity)) {
            return std::unexpected{WorldError::missingTransform};
        }
        registry.emplace_or_replace<BoxColliderComponent>(entity, BoxColliderComponent{*halfExtents});
    } else if (registry.all_of<BoxColliderComponent>(entity)) {
        if (registry.any_of<RigidBody, DestructibleSegment>(entity)) {
            return std::unexpected{WorldError::missingCollider};
        }
        registry.remove<BoxColliderComponent>(entity);
    }
    return {};
}

std::expected<std::optional<BoxHalfExtents>, WorldError> World::boxCollider(const EntityHandle& handle) const
{
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto& registry = std::as_const(impl_->registry);
    if (const auto* box = registry.try_get<BoxColliderComponent>(static_cast<entt::entity>(handle.key_))) {
        return box->halfExtents;
    }
    return std::nullopt;
}

std::expected<void, WorldError> World::setRigidBody(const EntityHandle& handle, std::optional<RigidBody> body)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto entity = static_cast<entt::entity>(handle.key_);
    auto& registry = impl_->registry;
    if (!body) {
        registry.remove<RigidBody>(entity);
        return {};
    }
    if (!registry.all_of<BoxColliderComponent>(entity)) {
        return std::unexpected{WorldError::missingCollider};
    }
    if (!validRigidBody(*body)) {
        return std::unexpected{WorldError::invalidRigidBody};
    }
    if (body->motion != MotionType::staticBody && registry.all_of<DestructibleSegment>(entity)) {
        return std::unexpected{WorldError::segmentRequiresStatic};
    }
    if (body->motion != MotionType::staticBody && registry.get<TransformComponent>(entity).parent != entt::null) {
        return std::unexpected{WorldError::movingBodyRequiresRoot};
    }
    registry.emplace_or_replace<RigidBody>(entity, *body);
    return {};
}

std::expected<std::optional<RigidBody>, WorldError> World::rigidBody(const EntityHandle& handle) const
{
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto& registry = std::as_const(impl_->registry);
    if (const auto* body = registry.try_get<RigidBody>(static_cast<entt::entity>(handle.key_))) {
        return *body;
    }
    return std::nullopt;
}

std::expected<void, WorldError> World::setDestructibleSegment(
    const EntityHandle& handle, std::optional<DestructibleSegment> segment)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto entity = static_cast<entt::entity>(handle.key_);
    auto& registry = impl_->registry;
    if (!segment) {
        registry.remove<DestructibleSegment>(entity);
        return {};
    }
    if (!registry.all_of<BoxColliderComponent>(entity)) {
        return std::unexpected{WorldError::missingCollider};
    }
    if (const auto* body = registry.try_get<RigidBody>(entity); body && body->motion != MotionType::staticBody) {
        return std::unexpected{WorldError::segmentRequiresStatic};
    }
    if (!validDestructibleSegment(*segment)) {
        return std::unexpected{WorldError::invalidDestructibleSegment};
    }
    registry.emplace_or_replace<DestructibleSegment>(entity, *segment);
    return {};
}

std::expected<std::optional<DestructibleSegment>, WorldError> World::destructibleSegment(
    const EntityHandle& handle) const
{
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto& registry = std::as_const(impl_->registry);
    if (const auto* segment = registry.try_get<DestructibleSegment>(static_cast<entt::entity>(handle.key_))) {
        return *segment;
    }
    return std::nullopt;
}

std::expected<void, WorldError> World::setEntityName(const EntityHandle& handle, std::optional<std::string> name)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto entity = static_cast<entt::entity>(handle.key_);
    auto& registry = impl_->registry;
    if (name) {
        if (!validEntityName(*name)) {
            return std::unexpected{WorldError::invalidName};
        }
        registry.emplace_or_replace<NameComponent>(entity, NameComponent{std::move(*name)});
    } else {
        registry.remove<NameComponent>(entity);
    }
    return {};
}

std::expected<std::optional<std::string>, WorldError> World::entityName(const EntityHandle& handle) const
{
    if (!impl_->resolve(handle)) {
        return std::unexpected{WorldError::invalidEntity};
    }
    const auto& registry = std::as_const(impl_->registry);
    if (const auto* name = registry.try_get<NameComponent>(static_cast<entt::entity>(handle.key_))) {
        return name->name;
    }
    return std::nullopt;
}

std::expected<void, WorldError> World::setParent(const EntityHandle& child, std::optional<EntityHandle> parent)
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    const auto childTransform = impl_->resolveTransform(child);
    if (!childTransform) {
        return std::unexpected{childTransform.error()};
    }

    entt::entity parentEntity = entt::null;
    if (parent) {
        if (const auto transform = impl_->resolveTransform(*parent); !transform) {
            return std::unexpected{transform.error()};
        }
        parentEntity = static_cast<entt::entity>(parent->key_);
        const auto childEntity = static_cast<entt::entity>(child.key_);
        if (const auto* body = impl_->registry.try_get<RigidBody>(childEntity);
            body && body->motion != MotionType::staticBody) {
            return std::unexpected{WorldError::movingBodyRequiresRoot};
        }
        for (auto ancestor = parentEntity; ancestor != entt::null;
             ancestor = impl_->registry.get<TransformComponent>(ancestor).parent) {
            if (ancestor == childEntity) {
                return std::unexpected{WorldError::parentCycle};
            }
        }
    }
    (*childTransform)->parent = parentEntity;
    return {};
}

std::expected<std::optional<EntityHandle>, WorldError> World::parent(const EntityHandle& child) const
{
    const auto transform = impl_->resolveTransform(child);
    if (!transform) {
        return std::unexpected{transform.error()};
    }
    const auto entity = (*transform)->parent;
    if (entity == entt::null) {
        return std::nullopt;
    }
    return impl_->handleFor(entity, std::as_const(impl_->registry).get<EntityIdentity>(entity));
}

std::expected<AffineMatrix, WorldError> World::worldMatrix(const EntityHandle& handle) const
{
    const auto found = impl_->resolveTransform(handle);
    if (!found) {
        return std::unexpected{found.error()};
    }
    return impl_->matrix(*found, nullptr, nullptr).transform([](auto result) { return *result; });
}

std::expected<AffineMatrix, WorldError> World::worldMatrixWithLocal(
    const EntityHandle& handle, const EntityHandle& edited, const LocalTransform& local) const
{
    const auto target = impl_->resolveTransform(handle);
    const auto editedTransform = impl_->resolveTransform(edited);
    if (!target || !editedTransform) {
        return std::unexpected{!target ? target.error() : editedTransform.error()};
    }
    if (!allFinite(local.position) || !allFinite(local.rotation) || !allFinite(local.scale) ||
        std::abs(squaredNorm(local.rotation) - 1.0) > 1e-6) {
        return std::unexpected{WorldError::invalidTransform};
    }
    return impl_->matrix(*target, *editedTransform, &local).transform([](auto result) { return *result; });
}

std::optional<AffineMatrix> World::localMatrixInSubtree(const EntityHandle& handle, const EntityHandle& ancestor) const
{
    const auto target = impl_->resolveTransform(handle);
    const auto root = impl_->resolveTransform(ancestor);
    if (!target || !root) {
        return std::nullopt;
    }
    return impl_->matrix(*target, *root, nullptr).value_or(std::nullopt);
}

std::expected<void, WorldError> World::requestDestroy(const EntityHandle& handle)
{
    auto* identity = impl_->resolve(handle);
    if (!identity) {
        return std::unexpected{WorldError::invalidEntity};
    }
    if (!identity->pendingDestroy) {
        impl_->pendingDestroy.push_back(static_cast<entt::entity>(handle.key_));
        identity->pendingDestroy = true;
    }
    return {};
}

std::expected<std::size_t, WorldError> World::flush()
{
    if (readInProgress()) {
        return std::unexpected{WorldError::readInProgress};
    }
    const auto count = impl_->pendingDestroy.size();
    if (count == 0) {
        return 0;
    }
    const auto& registry = std::as_const(impl_->registry);
    for (const auto [entity, transform] : registry.view<TransformComponent>().each()) {
        if (transform.parent != entt::null && registry.get<EntityIdentity>(transform.parent).pendingDestroy) {
            impl_->registry.get<TransformComponent>(entity).parent = entt::null;
        }
    }
    for (const auto entity : impl_->pendingDestroy) {
        impl_->byUuid.erase(impl_->registry.get<EntityIdentity>(entity).uuid);
        impl_->registry.destroy(entity);
    }
    impl_->pendingDestroy.clear();
    return count;
}

bool World::readInProgress() const noexcept
{
    return impl_->readers != 0;
}

void World::forEach(const std::function<void(const EntityHandle&, const core::Uuid&)>& visitor) const
{
    const ReadScope reading{impl_->readers};
    const auto view = std::as_const(impl_->registry).view<EntityIdentity>();
    for (const auto [entity, identity] : view.each()) {
        visitor(impl_->handleFor(entity, identity), identity.uuid);
    }
}

} // namespace kinetik::world
