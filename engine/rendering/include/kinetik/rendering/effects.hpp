#pragma once

#include <kinetik/core/time.hpp>
#include <kinetik/rendering/cosmetic_debris.hpp>
#include <kinetik/rendering/quality.hpp>
#include <kinetik/rendering/sun.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/world/world.hpp>

#include <bit>
#include <cstdint>
#include <functional>
#include <numbers>
#include <optional>
#include <random>
#include <stdexcept>

namespace kinetik::rendering {

// One owner per map. Sources and receivers are prevalidated world-space KCOL
// boxes. Events are delivered once per newly destroyed segment. No simulation
// bodies or debug lines are generated. Time must be monotonic within the session.
class DestructionEffects final {
    using Time = core::MonotonicClock::time_point;
    using Box = serialization::StaticBox;
    using Vec = std::array<float, 3>;

public:
    static constexpr auto maximum = qualitySettings(Quality::ultra);

    DestructionEffects(std::size_t particles, std::size_t decals, std::size_t debris, world::Lighting lighting = {})
        : particleLimit_(particles), decalLimit_(decals), debris_{debris}, lighting_{lighting},
          lightForward_{sunAxes(lighting)[2]}
    {
        static_assert(maximum.debrisLimit == maxCosmeticDebris);
        if (particles > maximum.particleLimit || decals > maximum.decalLimit) {
            throw std::invalid_argument{"Effect budget exceeds the maximum quality profile"};
        }
    }

    // Independent budgets. An occupied slot is never stolen from a live effect.
    void emit(Time now, const Box& source, std::uint32_t debrisCount, std::span<const Box> receivers)
    {
        if (debrisCount > world::maxSegmentDebris) {
            throw std::invalid_argument{"Invalid segment debris count"};
        }
        advance(now);
        if (debrisCount) {
            static_cast<void>(debris_.spawn(source, debrisCount, debrisTick()));
        }
        if (decals_.size() < decalLimit_) {
            if (auto mark = project(now, source, receivers)) {
                decals_.push_back(*mark);
            }
        }
        const auto count = std::min<std::size_t>(4 * debrisCount, particleLimit_ - particles_.size());
        if (count == 0) {
            return;
        }
        const auto words = std::bit_cast<std::array<std::uint32_t, 4>>(source.id);
        std::seed_seq seed(words.begin(), words.end());
        std::minstd_rand random{seed};
        const auto unit = [&] { return static_cast<float>(random() >> 7) * 0x1p-24f; };
        for (std::size_t i = 0; i < count; ++i) {
            Vec local;
            for (unsigned axis = 0; axis < 3; ++axis) {
                local[axis] = (2 * unit() - 1) * source.halfExtents[axis];
            }
            const auto offset = rotateOffset(source.rotation, local);
            const auto angle = 2 * std::numbers::pi_v<float> * unit();
            const float speed = 1.5f + 3.5f * unit();
            particles_.push_back({now, add(source.center, offset, 1),
                {std::cos(angle) * speed, 1.5f + 3 * unit(), std::sin(angle) * speed},
                0.38f + 0.48f * unit(), 0.018f + 0.026f * unit()});
        }
    }

    [[nodiscard]] std::size_t debrisTriangles() const noexcept { return debrisTriangles_; }

    // Borrowed triangle list until the next mutation. Uses the common linear
    // RGBA vertex layout with straight alpha, two-sided depth-tested triangles.
    [[nodiscard]] std::span<const DebugVertex> vertices(Time now, const std::array<float, 16>& viewProjection)
    {
        advance(now);
        vertices_.clear();
        for (const auto& mark : decals_) {
            drawMark(mark, elapsed(now, mark.birth));
        }
        const auto start = vertices_.size();
        drawFragments(debris_.poses(debrisTick()), viewProjection);
        debrisTriangles_ = (vertices_.size() - start) / 3;
        if (!particles_.empty()) {
            // The first two rows of the perspective matrix encode scaled camera
            // axes. Vulkan's inverted Y only reverses the two-sided winding.
            const auto axis = [&](unsigned row) {
                const Vec v{viewProjection[row], viewProjection[row + 4], viewProjection[row + 8]};
                const auto length = std::hypot(v[0], v[1], v[2]);
                if (!std::isfinite(length) || length <= 0) {
                    throw std::invalid_argument{"Invalid camera axis for particle trails"};
                }
                return add(Vec{}, v, 1 / length);
            };
            const auto right = axis(0);
            const auto up = axis(1);
            for (const auto& particle : particles_) {
                drawTrail(particle, elapsed(now, particle.birth), right, up);
            }
        }
        return vertices_;
    }

private:
    struct Particle {
        Time birth;
        Vec origin, velocity;
        float lifetime, width;
    };

    struct Mark {
        Time birth;
        Vec center, tangent, bitangent;
    };

    static constexpr float markLifetime = 12;

    core::SimulationTicks debrisTick() const
    {
        return std::chrono::duration_cast<core::SimulationTicks>(time_ - *origin_);
    }

    static float elapsed(Time now, Time birth)
    {
        return std::chrono::duration<float>(now - birth).count();
    }

    void advance(Time now)
    {
        if (now < time_) {
            throw std::invalid_argument{"Cannot rewind a live effects session"};
        }
        if (!origin_) origin_ = now;
        if (now != time_) {
            std::erase_if(particles_, [&](const Particle& p) { return elapsed(now, p.birth) >= p.lifetime; });
            std::erase_if(decals_, [&](const Mark& m) { return elapsed(now, m.birth) >= markLifetime; });
            time_ = now;
        }
    }

    static Vec add(Vec point, const auto& direction, float scale)
    {
        for (unsigned i = 0; i < 3; ++i) {
            point[i] += static_cast<float>(direction[i]) * scale;
        }
        return point;
    }

    // Intersect the downward ray with upper faces in each receiver's local
    // frame. Keep the nearest support and fit the entire mark inside its edges.
    static std::optional<Mark> project(Time now, const Box& source, std::span<const Box> receivers)
    {
        double nearest = 2 + std::hypot(source.halfExtents[0], source.halfExtents[1], source.halfExtents[2]);
        std::optional<Mark> result;
        for (const auto& box : receivers) {
            const auto [x, y, z, w] = box.rotation;
            const std::array inverse{-x, -y, -z, w};
            const auto start = rotateOffset(inverse, add(source.center, box.center, -1));
            const auto up = rotateOffset(inverse, Vec{0, 1, 0});
            for (unsigned i = 0; i < 3; ++i) {
                if (std::abs(up[i]) < 0.5) {
                    continue;
                }
                const double plane = std::copysign(box.halfExtents[i], up[i]);
                const double distance = (start[i] - plane) / up[i];
                if (distance < 0 || distance >= nearest) {
                    continue;
                }
                const auto u = (i + 1) % 3, v = (i + 2) % 3;
                const auto room = [&](unsigned a) {
                    return box.halfExtents[a] - std::abs(start[a] - distance * up[a]);
                };
                const double available = std::min(room(u), room(v));
                if (available < 0) {
                    continue;
                }
                nearest = distance;
                result.reset();
                if (available < 0.04) {
                    continue;
                }
                const auto tangent = [&](unsigned a) {
                    Vec axis{};
                    axis[a] = static_cast<float>(std::min(available, 1.2));
                    return add(Vec{}, rotateOffset(box.rotation, axis), 1);
                };
                Vec normal{};
                normal[i] = std::copysign(0.006f, static_cast<float>(plane));
                Vec center = source.center;
                center[1] -= static_cast<float>(distance);
                result = Mark{now, add(center, rotateOffset(box.rotation, normal), 1), tangent(u), tangent(v)};
            }
        }
        return result;
    }

    void drawMark(const Mark& mark, float age)
    {
        const float alpha = 0.78f * std::min(1.0f, (markLifetime - age) * 0.5f);
        const DebugVertex center{mark.center, {0.018f, 0.012f, 0.008f, alpha}};
        const auto rim = [&](unsigned i) {
            const float angle = static_cast<float>(i) * std::numbers::pi_v<float> / 6;
            const float radius = i % 2 ? 0.81f : 1;
            const auto point = add(mark.center, mark.tangent, radius * std::cos(angle));
            return DebugVertex{add(point, mark.bitangent, radius * std::sin(angle)), {0.09f, 0.055f, 0.03f, 0}};
        };
        for (unsigned i = 0; i < 12; ++i) {
            vertices_.insert(vertices_.end(), {center, rim(i), rim((i + 1) % 12)});
        }
    }

    void drawFragments(std::span<const DebrisPose> poses, const std::array<float, 16>& clip)
    {
        if (poses.empty()) return;
        // Linear depth is monotonic for both supported projections. The alpha
        // pass tests against the scene depth but does not write depth itself.
        struct Piece { float depth; const DebrisPose* pose; };
        std::array<Piece, maxCosmeticDebris> order;
        for (std::size_t i = 0; i < poses.size(); ++i) {
            const auto& p = poses[i].center;
            order[i] = {clip[2] * p[0] + clip[6] * p[1] + clip[10] * p[2], &poses[i]};
        }
        auto pieces = std::span{order}.first(poses.size());
        std::ranges::sort(pieces, std::greater{}, &Piece::depth);
        for (const auto& piece : pieces) drawFragment(*piece.pose, clip);
    }

    void drawFragment(const DebrisPose& pose, const std::array<float, 16>& clip)
    {
        const auto corners = DebugDraw::orientedCorners(pose.center, pose.halfExtents, pose.rotation);
        if (!corners) throw std::runtime_error{"Invalid debris pose"};
        // Outward winding, paired by local axis. In Vulkan screen space a
        // front face has negative signed area. Keep W to avoid division near the eye.
        constexpr unsigned faces[6][4]{{0,4,7,3}, {1,2,6,5}, {0,1,5,4}, {3,7,6,2}, {0,3,2,1}, {4,5,6,7}};
        std::array<std::array<double, 3>, 8> screen;
        for (unsigned i = 0; i < corners->size(); ++i) {
            const auto& p = (*corners)[i];
            const auto row = [&](unsigned r) {
                return double(clip[r]) * p[0] + double(clip[r + 4]) * p[1] + double(clip[r + 8]) * p[2] + clip[r + 12];
            };
            screen[i] = {row(0), row(1), row(3)};
        }
        const auto& [x, y, z, w] = pose.rotation;
        const auto localForward = rotateOffset({-x, -y, -z, w}, lightForward_);
        for (unsigned axis = 0; axis < 3; ++axis) {
            for (unsigned side = 0; side < 2; ++side) {
                const auto& face = faces[2 * axis + side];
                const auto& a = screen[face[0]];
                const auto& b = screen[face[1]];
                const auto& c = screen[face[2]];
                const double area = a[0] * (b[1]*c[2] - b[2]*c[1]) + a[1] * (b[2]*c[0] - b[0]*c[2]) +
                                    a[2] * (b[0]*c[1] - b[1]*c[0]);
                if (area >= 0) continue;
                const auto cosine = static_cast<float>(side ? -localForward[axis] : localForward[axis]);
                const float light = lighting_.ambient + lighting_.intensity * std::max(0.0f, cosine) / std::numbers::pi_v<float>;
                const std::array color{0.46f * light, 0.31f * light, 0.21f * light, pose.opacity};
                for (const auto index : {0, 1, 2, 0, 2, 3}) {
                    vertices_.push_back({(*corners)[face[index]], color});
                }
                break;
            }
        }
    }

    void drawTrail(const Particle& particle, float age, const Vec& right, const Vec& up)
    {
        auto point = add(particle.origin, particle.velocity, age);
        point[1] -= 4.905f * age * age;
        Vec velocity = particle.velocity;
        velocity[1] -= 9.81f * age;
        const auto dot = [&](const Vec& v) { return velocity[0] * v[0] + velocity[1] * v[1] + velocity[2] * v[2]; };
        const float x = dot(right), y = dot(up);
        const float speed = std::hypot(x, y);
        const Vec axis = speed > 0.001f ? add(add(Vec{}, right, x / speed), up, y / speed) : up;
        const Vec side = speed > 0.001f ? add(add(Vec{}, right, -y / speed), up, x / speed) : right;
        const float life = 1 - age / particle.lifetime;
        const float width = particle.width * (0.45f + 0.55f * life);
        const std::array color{1.0f, 0.23f + 0.51f * life, 0.12f * life, life * (2 - life)};
        const DebugVertex left{add(point, side, -width), color};
        const DebugVertex rightEdge{add(point, side, width), color};
        const DebugVertex tip{add(point, axis, width), color};
        const DebugVertex tail{add(point, axis, -width - 0.055f * speed), {0.78f, 0.09f, 0.01f, 0}};
        vertices_.insert(vertices_.end(), {left, tip, rightEdge, rightEdge, tail, left});
    }

    std::size_t particleLimit_, decalLimit_;
    CosmeticDebris debris_;
    world::Lighting lighting_;
    std::array<double, 3> lightForward_;
    std::size_t debrisTriangles_{};
    std::optional<Time> origin_;
    Time time_{};
    std::vector<Particle> particles_;
    std::vector<Mark> decals_;
    std::vector<DebugVertex> vertices_;
};

} // namespace kinetik::rendering
