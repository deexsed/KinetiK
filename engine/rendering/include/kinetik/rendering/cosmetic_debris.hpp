#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/world/world.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <span>
#include <stdexcept>

namespace kinetik::rendering {

struct DebrisPose {
    core::Uuid source;
    std::uint32_t index;
    std::array<float, 3> center; // World metres.
    std::array<float, 3> halfExtents;
    std::array<float, 4> rotation; // Unit XYZW.
    float opacity;

    bool operator==(const DebrisPose&) const = default;
};

// Local, single-owner visual effect. Never creates simulation bodies. Time must
// advance monotonically within a map session. Call reset before restarting or seeking.
class CosmeticDebris final {
public:
    static constexpr core::SimulationTicks lifetime{72};

    explicit CosmeticDebris(std::size_t capacity = maxCosmeticDebris) : capacity_{capacity}
    {
        if (capacity > maxCosmeticDebris) throw std::invalid_argument{"Invalid debris budget"};
    }

    void reset() noexcept
    {
        size_ = 0;
        tick_ = {};
    }

    // Returns the number admitted. Live pieces take priority over new ones.
    // Repeated destruction of a live source cannot restart or duplicate its burst.
    // Invalid geometry, counts or out-of-order ticks throw before changing the pool.
    [[nodiscard]] std::size_t spawn(const serialization::StaticBox& source, std::uint32_t count,
                                    core::SimulationTicks tick)
    {
        if (count > world::maxSegmentDebris) {
            throw std::invalid_argument{"Too many debris pieces for one segment"};
        }
        serialization::validateStaticBox(source);
        advance(tick);
        for (const auto& piece : std::span{pieces_}.first(size_)) {
            if (piece.initial.source == source.id) {
                return 0;
            }
        }
        const auto admitted = std::min<std::size_t>(count, capacity_ - size_);
        std::uint32_t seed = 2166136261u;
        for (const auto byte : source.id) {
            seed = (seed ^ std::to_integer<std::uint32_t>(byte)) * 16777619u;
        }
        std::minstd_rand random{seed};
        for (std::uint32_t index = 0; index < admitted; ++index) {
            pieces_[size_++] = makePiece(source, index, tick, random);
        }
        return admitted;
    }

    // Borrowed until the next mutation. Evaluate from the birth pose so skipped
    // frames, redraws and pause do not change trajectories.
    [[nodiscard]] std::span<const DebrisPose> poses(core::SimulationTicks tick)
    {
        advance(tick);
        for (std::size_t i = 0; i < size_; ++i) {
            const auto& piece = pieces_[i];
            const auto age = tick - piece.birth;
            const float seconds = std::chrono::duration<float>{age}.count();
            auto& pose = poses_[i];
            pose = piece.initial;
            for (std::size_t axis = 0; axis < 3; ++axis) {
                pose.center[axis] += seconds * piece.velocity[axis];
            }
            pose.center[1] -= 0.5f * 9.81f * seconds * seconds;
            pose.rotation = spin(piece, seconds);
            pose.opacity = std::min(1.0f, static_cast<float>((lifetime - age).count()) / 18.0f);
        }
        return std::span{poses_}.first(size_);
    }

private:
    struct Piece {
        DebrisPose initial;
        core::SimulationTicks birth;
        std::array<float, 3> velocity;
        std::array<float, 3> spinAxis;
        float radiansPerSecond;
    };

    void advance(core::SimulationTicks tick)
    {
        if (tick < tick_) {
            throw std::invalid_argument{"Cosmetic debris needs a reset before rewinding"};
        }
        if (tick != tick_) {
            const auto active = std::span{pieces_}.first(size_);
            const auto expired = std::ranges::remove_if(active, [tick](const Piece& piece) {
                return tick - piece.birth >= lifetime;
            });
            size_ -= expired.size();
            tick_ = tick;
        }
    }

    static Piece makePiece(const serialization::StaticBox& source, std::uint32_t index,
                           core::SimulationTicks tick, std::minstd_rand& random)
    {
        const auto unit = [&] { return static_cast<float>(random() >> 7) * 0x1p-24f; };
        // Visit each cell of a 4 x 4 x 2 subdivision once, distributing even small bursts.
        static_assert(world::maxSegmentDebris <= 32);
        const auto cell = (13u * index + 5u) % 32u;
        const std::array coordinates{cell % 4, (cell / 4) % 4, cell / 16};
        DebrisPose pose{source.id, index, {}, {}, source.rotation, 1.0f};
        std::array<float, 3> offset;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float radius = source.halfExtents[axis] / (axis == 2 ? 2.0f : 4.0f);
            pose.halfExtents[axis] = std::min(radius * (0.36f + 0.42f * unit()), 0.18f);
            offset[axis] = (2 * static_cast<float>(coordinates[axis]) + 1) * radius - source.halfExtents[axis];
        }
        const auto delta = rotateOffset(source.rotation, offset);
        const double speedScale = (1.0 + 2.0 * unit()) / std::hypot(delta[0], delta[1], delta[2]);
        std::array<float, 3> velocity;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            pose.center[axis] = static_cast<float>(source.center[axis] + delta[axis]);
            velocity[axis] = static_cast<float>(speedScale * delta[axis]);
        }
        velocity[1] += 2.5f + 1.5f * unit();
        const float azimuth = 2 * std::numbers::pi_v<float> * unit();
        const float y = 2 * unit() - 1;
        const float horizontal = std::sqrt(1 - y * y);
        return {pose, tick, velocity, {horizontal * std::cos(azimuth), y, horizontal * std::sin(azimuth)},
                4.0f + 7.0f * unit()};
    }

    static std::array<float, 4> spin(const Piece& piece, float seconds)
    {
        const auto& [x, y, z, w] = piece.initial.rotation;
        const float angle = 0.5f * piece.radiansPerSecond * seconds;
        const auto sine = std::sin(angle);
        const auto a = piece.spinAxis[0] * sine;
        const auto b = piece.spinAxis[1] * sine;
        const auto c = piece.spinAxis[2] * sine;
        const auto d = std::cos(angle);
        std::array result{x * d + w * a + y * c - z * b, y * d + w * b + z * a - x * c,
                          z * d + w * c + x * b - y * a, w * d - x * a - y * b - z * c};
        const auto length = std::hypot(std::hypot(result[0], result[1]), std::hypot(result[2], result[3]));
        for (auto& value : result) {
            value /= length;
        }
        return result;
    }

    std::array<Piece, maxCosmeticDebris> pieces_{};
    std::array<DebrisPose, maxCosmeticDebris> poses_{};
    std::size_t capacity_;
    std::size_t size_{};
    core::SimulationTicks tick_{};
};

// Append complete pieces in pool order. Returns the count that fit, leaving earlier guides intact.
[[nodiscard]] inline std::size_t drawDebris(DebugDraw& draw, std::span<const DebrisPose> poses)
{
    std::size_t drawn = 0;
    for (const auto& pose : poses) {
        if (!draw.orientedBox(pose.center, pose.halfExtents, pose.rotation, {1.0f, 0.72f, 0.32f, pose.opacity})) {
            break;
        }
        ++drawn;
    }
    return drawn;
}

} // namespace kinetik::rendering
