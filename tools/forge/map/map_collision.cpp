#include "map_collision.hpp"

#include <kinetik/world/world.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>

namespace kinetik::forge {
namespace {

using Vector = std::array<double, 3>;
using Basis = std::array<Vector, 3>; // Column vectors.

double dot(const Vector& left, const Vector& right)
{
    return left[0] * right[0] + left[1] * right[1] + left[2] * right[2];
}

double handedness(const Basis& axes)
{
    const auto& [x, y, z] = axes;
    return dot(Vector{x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2],
                      x[0] * y[1] - x[1] * y[0]}, z);
}

float toFloat(double value)
{
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max()) {
        throw std::runtime_error{"World-space box coordinate is outside the float range"};
    }
    return static_cast<float>(value);
}

std::array<float, 4> rotationQuaternion(const Basis& axes)
{
    const auto element = [&axes](std::size_t row, std::size_t column) { return axes[column][row]; };
    const auto xx = element(0, 0);
    const auto yy = element(1, 1);
    const auto zz = element(2, 2);
    const std::array fourSquares{1.0 + xx - yy - zz, 1.0 - xx + yy - zz,
                                 1.0 - xx - yy + zz, 1.0 + xx + yy + zz};
    // Start with the largest quaternion component for stability near half-turns.
    const auto largest = std::ranges::max_element(fourSquares);
    const auto component = static_cast<std::size_t>(largest - fourSquares.begin());
    std::array<double, 4> q{};
    q[component] = 0.5 * std::sqrt(*largest);
    const auto factor = 0.25 / q[component];
    if (component == 3) {
        q[0] = (element(2, 1) - element(1, 2)) * factor;
        q[1] = (element(0, 2) - element(2, 0)) * factor;
        q[2] = (element(1, 0) - element(0, 1)) * factor;
    } else {
        const auto j = (component + 1) % 3;
        const auto k = (component + 2) % 3;
        q[j] = (element(j, component) + element(component, j)) * factor;
        q[k] = (element(k, component) + element(component, k)) * factor;
        q[3] = (element(k, j) - element(j, k)) * factor;
    }
    const auto length = std::hypot(std::hypot(q[0], q[1]), std::hypot(q[2], q[3]));
    return {toFloat(q[0] / length), toFloat(q[1] / length),
            toFloat(q[2] / length), toFloat(q[3] / length)};
}

serialization::StaticBox compileBox(const core::Uuid& id, const world::BoxHalfExtents& localHalfExtents,
                                    const world::AffineMatrix& matrix)
{
    serialization::StaticBox box{id, {toFloat(matrix[12]), toFloat(matrix[13]), toFloat(matrix[14])}, {}, {}};
    Basis axes{};
    for (std::size_t axis = 0; axis < axes.size(); ++axis) {
        auto& direction = axes[axis];
        std::ranges::copy_n(matrix.begin() + axis * 4, direction.size(), direction.begin());
        const auto scale = std::hypot(direction[0], direction[1], direction[2]);
        if (!(scale > 0.0) || !std::isfinite(scale)) {
            throw std::runtime_error{"World transform has a collapsed or non-finite box axis"};
        }
        box.halfExtents[axis] = toFloat(localHalfExtents[axis] * scale);
        for (auto& component : direction) {
            component /= scale;
        }
    }

    // The World composes orthogonal transforms in double precision. Allow
    // rounding in the dot products while rejecting shear from the hierarchy.
    constexpr double orthogonalityTolerance = 1e-8;
    if (std::abs(dot(axes[0], axes[1])) > orthogonalityTolerance ||
        std::abs(dot(axes[0], axes[2])) > orthogonalityTolerance ||
        std::abs(dot(axes[1], axes[2])) > orthogonalityTolerance) {
        throw std::runtime_error{"World transform shears the box collider"};
    }

    // A centred box is symmetric under reversal of any single local axis.
    // Reverse one axis of a mirrored basis to represent it by a rotation.
    if (handedness(axes) < 0.0) {
        for (auto& component : axes[2]) {
            component = -component;
        }
    }
    box.rotation = rotationQuaternion(axes);
    serialization::validateStaticBox(box);
    return box;
}

} // namespace

std::vector<serialization::StaticBox> compileStaticBoxes(const world::World& source)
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
            if (boxes.size() >= serialization::maxCollisionBoxes) {
                throw std::runtime_error{"Map exceeds the static box limit"};
            }
            const auto matrix = source.worldMatrix(handle);
            if (!matrix) {
                throw std::runtime_error{"Cannot compute the box world transform"};
            }
            boxes.push_back(compileBox(id, **collider, *matrix));
        } catch (const std::runtime_error& error) {
            throw std::runtime_error{"Static box " + core::uuidString(id) + ": " + error.what()};
        }
    });
    std::ranges::sort(boxes, {}, &serialization::StaticBox::id);
    return boxes;
}

} // namespace kinetik::forge
