#include <kinetik/serialization/map_world.hpp>

#include <stdexcept>

namespace kinetik::serialization {

std::unique_ptr<world::World> makeMapWorld(const MapPackage& manifest, const CollisionAsset& collision)
{
    validateMapCollision(manifest, collision);
    auto result = std::make_unique<world::World>();
    if (manifest.target == MapTarget::client && !result->setLighting(manifest.lighting)) {
        throw std::runtime_error{"Cannot initialize map lighting"};
    }
    std::size_t index = 0;
    for (const auto& id : manifest.entityIds) {
        const auto entity = result->create(id);
        if (!entity) {
            throw std::runtime_error{"Cannot create map entity " + core::uuidString(id)};
        }
        // Both tables are ordered by entity UUID. Nonphysical entities may occur between bodies.
        if (index == manifest.bodies.size() || manifest.bodies[index].entityId != id) {
            continue;
        }
        const auto& body = manifest.bodies[index];
        const auto& box = collision.boxes[index];
        validateStaticBox(box);
        if (!result->setLocalTransform(*entity, {.position = box.center, .rotation = box.rotation}) ||
            !result->setBoxCollider(*entity, box.halfExtents) ||
            !result->setRigidBody(*entity, mapRigidBody(manifest, body)) ||
            (body.segment && !result->setDestructibleSegment(*entity, body.segment))) {
            throw std::runtime_error{"Cannot initialize map body " + core::uuidString(id)};
        }
        ++index;
    }
    return result;
}

} // namespace kinetik::serialization
