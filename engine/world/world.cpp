#include <kinetik/world/world.hpp>

#include <entt/entity/registry.hpp>

#include <limits>
#include <map>
#include <utility>
#include <vector>

namespace kinetik::world {
namespace {

struct WorldIdentity final {};

struct EntityIdentity {
    core::Uuid uuid;
    std::uint64_t incarnation;
    bool pendingDestroy = false;
};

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

std::expected<EntityHandle, WorldError> World::create(const core::Uuid& uuid)
{
    if (impl_->readers != 0) {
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
    if (impl_->readers != 0) {
        return std::unexpected{WorldError::readInProgress};
    }
    const auto count = impl_->pendingDestroy.size();
    for (const auto entity : impl_->pendingDestroy) {
        impl_->byUuid.erase(impl_->registry.get<EntityIdentity>(entity).uuid);
        impl_->registry.destroy(entity);
    }
    impl_->pendingDestroy.clear();
    return count;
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
