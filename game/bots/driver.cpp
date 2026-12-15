#include "driver.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <stdexcept>

namespace kinetik::bots {
namespace {

// Conservative world-aligned envelope of a box with an arbitrary orientation.
std::array<float, 3> envelope(const serialization::StaticBox& box)
{
    const auto [x, y, z, w] = box.rotation;
    const auto [a, b, c] = box.halfExtents;
    return {
        a * std::abs(1 - 2 * (y*y + z*z)) + b * std::abs(2 * (x*y - z*w)) + c * std::abs(2 * (x*z + y*w)),
        a * std::abs(2 * (x*y + z*w)) + b * std::abs(1 - 2 * (x*x + z*z)) + c * std::abs(2 * (y*z - x*w)),
        a * std::abs(2 * (x*z - y*w)) + b * std::abs(2 * (y*z + x*w)) + c * std::abs(1 - 2 * (x*x + y*y))
    };
}

} // namespace

Driver::Driver(const serialization::MapPackage& map, const serialization::CollisionAsset& collision,
               network::NetworkId seat, game::Weapon weapon) : seat_{seat}, weapon_{weapon}
{
    const auto& boxes = collision.boxes;
    if (!seat || seat > map.entityIds.size() || map.bodies.size() != boxes.size()) {
        throw std::invalid_argument{"Invalid bot seat or collision table"};
    }
    const auto spawn = std::ranges::find(boxes, map.entityIds[seat - 1], &serialization::StaticBox::id);
    if (spawn == boxes.end() || map.bodies[spawn - boxes.begin()].motion != world::MotionType::dynamic) {
        throw std::invalid_argument{"Bot requires a dynamic chassis"};
    }
    clearance_ = std::hypot(spawn->halfExtents[0], spawn->halfExtents[2]);
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        if (map.bodies[i].motion != world::MotionType::staticBody) continue;
        const auto& box = boxes[i];
        const auto [x, y, z] = box.center;
        const auto [dx, dy, dz] = envelope(box);
        if (y + dy < spawn->center[1] - spawn->halfExtents[1] ||
            y - dy > spawn->center[1] + spawn->halfExtents[1]) continue;
        obstacles_.push_back({{x - dx, z - dz}, {x + dx, z + dz}, box.id, map.bodies[i].segment.has_value()});
    }
}

float Driver::distance(Point a, Point b)
{
    return std::hypot(a.x - b.x, a.z - b.z);
}

std::optional<float> Driver::entry(const Obstacle& rect, Point a, Point b, float margin)
{
    float enter = 0, exit = 1;
    const auto overlaps = [&](float start, float delta, float low, float high) {
        low -= margin;
        high += margin;
        if (delta == 0) return start >= low && start <= high;
        const auto t0 = (low - start) / delta;
        const auto t1 = (high - start) / delta;
        enter = std::max(enter, std::min(t0, t1));
        exit = std::min(exit, std::max(t0, t1));
        return enter <= exit;
    };
    if (!overlaps(a.x, b.x - a.x, rect.low.x, rect.high.x) ||
        !overlaps(a.z, b.z - a.z, rect.low.z, rect.high.z)) return std::nullopt;

    // A live vehicle can fit closer to a face than its turning radius.
    // Allow the first or last leg to cross that margin only when moving
    // outward from the same face. Interior edges retain full clearance.
    const auto leavesMargin = [&](Point nearPoint, Point farPoint) {
        return (nearPoint.x < rect.low.x && farPoint.x < rect.low.x - margin) ||
               (nearPoint.x > rect.high.x && farPoint.x > rect.high.x + margin) ||
               (nearPoint.z < rect.low.z && farPoint.z < rect.low.z - margin) ||
               (nearPoint.z > rect.high.z && farPoint.z > rect.high.z + margin);
    };
    if (margin > 0 && ((enter == 0 && leavesMargin(a, b)) || (exit == 1 && leavesMargin(b, a)))) {
        return std::nullopt;
    }
    return enter;
}

bool Driver::clear(Point a, Point b) const
{
    return std::ranges::none_of(obstacles_, [&](const Obstacle& rect) {
        return entry(rect, a, b, clearance_).has_value();
    });
}

void Driver::rebuild(Point from, Point to)
{
    // Bound the local visibility graph, never the list of collision checks.
    // Prefer corners close to the direct route, also when IDs are sparse.
    constexpr std::size_t maxNodes = 64;
    struct Candidate { Point point; float cost; };
    std::vector<Candidate> corners;
    corners.reserve(obstacles_.size() * 4);
    const float inset = clearance_ + 0.5f;
    for (const auto& obstacle : obstacles_) {
        for (const float x : {obstacle.low.x - inset, obstacle.high.x + inset}) {
            for (const float z : {obstacle.low.z - inset, obstacle.high.z + inset}) {
                const Point corner{x, z};
                corners.push_back({corner, distance(from, corner) + distance(corner, to)});
            }
        }
    }
    std::ranges::stable_sort(corners, {}, &Candidate::cost);
    graph_.clear();
    for (const auto& candidate : corners) {
        const auto corner = candidate.point;
        if (!clear(corner, corner)) continue;
        if (std::ranges::any_of(graph_, [&](const Node& node) { return distance(node.position, corner) < 0.01f; })) {
            continue;
        }
        Node node{corner, {}};
        for (std::size_t i = 0; i < graph_.size(); ++i) {
            if (clear(corner, graph_[i].position)) {
                node.neighbours.push_back(i);
                graph_[i].neighbours.push_back(graph_.size());
            }
        }
        graph_.push_back(std::move(node));
        if (graph_.size() == maxNodes) break;
    }
    graphOrigin_ = from;
    graphGoal_ = to;
}

std::optional<Driver::Point> Driver::waypoint(Point from, Point to)
{
    if (clear(from, to)) return to;
    const float refreshDistance = 2 * clearance_;
    if (!graphOrigin_ || distance(from, *graphOrigin_) > refreshDistance || distance(to, graphGoal_) > refreshDistance) {
        rebuild(from, to);
    }
    using Step = std::pair<float, std::size_t>;
    std::priority_queue<Step, std::vector<Step>, std::greater<>> queue;
    std::vector<float> costs(graph_.size(), std::numeric_limits<float>::infinity());
    std::vector<Point> first(graph_.size());
    for (std::size_t i = 0; i < graph_.size(); ++i) {
        const auto p = graph_[i].position;
        if (!clear(from, p)) continue;
        first[i] = p;
        costs[i] = distance(from, p);
        queue.emplace(costs[i], i);
    }
    float best = std::numeric_limits<float>::infinity();
    std::optional<Point> result;
    while (!queue.empty()) {
        const auto [cost, i] = queue.top();
        queue.pop();
        if (cost > costs[i] || cost >= best) continue;
        const auto& node = graph_[i];
        const float total = cost + distance(node.position, to);
        if (total < best && clear(node.position, to)) {
            result = first[i];
            best = total;
        }
        for (auto j : node.neighbours) {
            const float candidate = cost + distance(node.position, graph_[j].position);
            if (candidate >= costs[j]) continue;
            first[j] = first[i];
            costs[j] = candidate;
            queue.emplace(candidate, j);
        }
    }
    return result;
}

physics::VehicleControl Driver::drive(const network::Snapshot& frame)
{
    if (!frame.match) throw std::runtime_error{"Bot requires a TDM match"};
    const auto self = std::ranges::find(frame.actors, seat_, &network::Actor::id);
    if (self == frame.actors.end() || !self->vehicle || !self->participant) {
        throw std::runtime_error{"Missing bot vehicle"};
    }
    physics::VehicleControl command{};
    command.brake = 1.f;
    if (frame.match->phase != network::MatchPhase::playing || !self->participant->health) return command;
    const Point origin{self->position[0], self->position[2]};
    Point target{};
    float nearest = std::numeric_limits<float>::infinity();
    for (const auto& other : frame.actors) {
        if (!other.participant || !other.participant->health ||
            other.participant->team == self->participant->team) continue;
        const Point candidate{other.position[0], other.position[2]};
        const auto metres = distance(origin, candidate);
        if (metres < nearest) {
            nearest = metres;
            target = candidate;
        }
    }
    if (!std::isfinite(nearest) || nearest < 0.01f) return command;
    const auto [x, y, z, w] = self->rotation;
    const float heading = std::atan2(-2 * (x*z + y*w), 1 - 2 * (x*x + y*y));
    const auto bearing = [&](Point point) {
        return physics::wrapVehicleAngle(std::atan2(point.x - origin.x, origin.z - point.z) - heading);
    };
    const float error = physics::wrapVehicleAngle(bearing(target) - self->vehicle->turretYaw);
    command.turret = std::clamp(error * 2.f, -1.f, 1.f);
    // A closed gate can be reached before the opponent. Only the first obstruction
    // matters, and a solid wall takes precedence over a coincident segment.
    float fraction = 1.f;
    bool blocked = false;
    for (const auto& obstacle : obstacles_) {
        const auto hit = entry(obstacle, origin, target, 0.f);
        if (hit && (*hit < fraction || (*hit == fraction && !obstacle.segment))) {
            fraction = *hit;
            blocked = !obstacle.segment;
        }
    }
    const float contact = fraction * nearest;
    const bool visible = !blocked && contact <= weapon_.reach;
    if (visible && std::abs(error) < 0.03f && frame.tick >= nextAction_) {
        command.interact = true;
        nextAction_ = frame.tick + weapon_.cooldown.count() + 3;
    }
    if (visible && (fraction < 1.f || nearest <= 8.f)) return command;
    if (!blocked && fraction < 1.f) {
        // Plan to an accessible point in front of the gate, even in a corridor
        // where no path to the opponent exists until destruction is confirmed.
        const float approach = (contact - 0.5f * (clearance_ + weapon_.reach)) / nearest;
        target = {std::lerp(origin.x, target.x, approach), std::lerp(origin.z, target.z, approach)};
    }
    const auto next = waypoint(origin, target);
    if (!next) return command;
    const float turn = bearing(*next);
    command.steering = std::clamp(turn * 1.5f, -1.f, 1.f);
    command.brake = 0;
    if (std::abs(turn) < 0.6f) command.throttle = 0.6f;
    else if (self->vehicle->kind == physics::VehicleKind::wheeled) command.throttle = 0.25f;
    return command;
}

} // namespace kinetik::bots
