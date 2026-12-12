#include "map_collision.hpp"

#include <kinetik/physics/box_geometry.hpp>

#include <algorithm>
#include <stdexcept>
#include <string>

namespace kinetik::forge {

std::vector<serialization::StaticBox> compileCollisionBoxes(const world::World& source)
{
    std::vector<serialization::StaticBox> boxes;
    source.forEach([&](const auto& handle, const auto& id) {
        try {
            const auto collider = source.boxCollider(handle);
            if (!collider) {
                throw std::runtime_error{"Cannot read the local box collider"};
            }
            if (!*collider) {
                return;
            }
            physics::validateColliderHierarchy(source, handle);
            if (boxes.size() >= serialization::maxCollisionBoxes) {
                throw std::runtime_error{"Map exceeds the box collider limit"};
            }
            const auto matrix = source.worldMatrix(handle);
            if (!matrix) {
                throw std::runtime_error{"Cannot compute the box world transform"};
            }
            boxes.push_back(physics::worldBox(id, **collider, *matrix));
        } catch (const std::runtime_error& error) {
            throw std::runtime_error{"Box collider " + core::uuidString(id) + ": " + error.what()};
        }
    });
    std::ranges::sort(boxes, {}, &serialization::StaticBox::id);
    return boxes;
}

} // namespace kinetik::forge
