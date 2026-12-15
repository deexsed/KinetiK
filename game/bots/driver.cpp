#include "driver.hpp"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <limits>
#include <queue>
#include <stdexcept>
#include <utility>

namespace kinetik::bots {
namespace {

constexpr std::size_t maxNodes = 64;
constexpr float cornerPadding = 0.5f; // Metres beyond the chassis clearance.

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
        const auto& box = boxes[i];
        if (map.bodies[i].motion != world::MotionType::staticBody) {
            const auto it = std::ranges::lower_bound(map.entityIds, box.id);
            if (it == map.entityIds.end() || *it != box.id) throw std::invalid_argument{"Unknown moving body"};
            movingShapes_.emplace(static_cast<network::NetworkId>(it - map.entityIds.begin() + 1), box);
            continue;
        }
        const auto [x, y, z] = box.center;
        const auto [dx, dy, dz] = envelope(box);
        StaticBody body{{{x - dx, z - dz}, {x + dx, z + dz}, box.id, map.bodies[i].segment.has_value()},
                        y - dy, y + dy, std::nullopt};
        // A broad inclined slab can span several storeys in its world AABB.
        // Its lower lip, not the summit, determines whether we can enter it.
        const auto& q = box.rotation;
        const float up = std::abs(1.f - 2.f * (q[0]*q[0] + q[2]*q[2]));
        constexpr float minUp = 0.9659258f; // At most 15 degrees for autonomous climbing.
        if (up >= minUp && up < 1.f && std::min(box.halfExtents[0], box.halfExtents[2]) >= clearance_) {
            body.rampStart = body.bottom + 2.f * box.halfExtents[1] * up;
        }
        geometry_.push_back(body);
    }
}

void Driver::selectLevel(const network::Actor& self)
{
    const auto [x, y, z] = self.position;
    const float halfHeight = movingShapes_.at(seat_).halfExtents[1];
    const float bottom = y - halfHeight;
    const float top = y + halfHeight;
    // A landing can intersect the horizontal slice before we reach its
    // elevation. Only exempt a touching surface at the ramp's upper edge.
    const StaticBody* incline = nullptr;
    for (const auto& body : geometry_) {
        if (!body.rampStart || *body.rampStart > bottom || body.top < bottom) continue;
        const auto& r = body.bounds;
        if (x >= r.low.x && x <= r.high.x && z >= r.low.z && z <= r.high.z &&
            (!incline || body.top < incline->top)) incline = &body;
    }
    const auto landing = [&](const StaticBody& deck) {
        constexpr float seam = 0.01f; // metres
        if (!incline || std::abs(incline->top - deck.top) > seam) return false;
        const auto& d = deck.bounds;
        const auto& r = incline->bounds;
        return d.low.x <= r.high.x + seam && d.high.x >= r.low.x - seam &&
               d.low.z <= r.high.z + seam && d.high.z >= r.low.z - seam;
    };
    std::size_t count = 0;
    for (const auto& body : geometry_) {
        if (body.bottom > top || body.rampStart.value_or(body.top) <= bottom || landing(body)) continue;
        if (count == obstacles_.size()) {
            obstacles_.push_back(body.bounds);
            graphOrigin_.reset();
        } else if (obstacles_[count].id != body.bounds.id) {
            obstacles_[count] = body.bounds;
            graphOrigin_.reset();
        }
        ++count;
    }
    if (count != obstacles_.size()) {
        obstacles_.resize(count);
        graphOrigin_.reset();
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

void Driver::readTraffic(const network::Snapshot& frame, const network::Actor& self)
{
    traffic_.clear();
    const float height = movingShapes_.at(seat_).halfExtents[1];
    for (const auto& actor : frame.actors) {
        if (actor.id == seat_) continue;
        const auto shape = movingShapes_.find(actor.id);
        if (shape == movingShapes_.end()) continue;
        auto box = shape->second;
        box.rotation = actor.rotation;
        const auto [dx, dy, dz] = envelope(box);
        const auto [x, y, z] = actor.position;
        if (std::abs(self.position[1] - y) > height + dy) continue;
        traffic_.push_back({{x - dx, z - dz}, {x + dx, z + dz}, box.id, false, actor.id});
    }
}

bool Driver::clear(Point a, Point b, std::span<const Obstacle> obstacles) const
{
    return std::ranges::none_of(obstacles, [&](const Obstacle& rect) {
        return entry(rect, a, b, clearance_).has_value();
    });
}

void Driver::rebuild(Point from, Point to)
{
    // Bound the local visibility graph, never the list of collision checks.
    // Prefer corners close to the direct route, also when IDs are sparse.
    struct Candidate { Point point; float cost; };
    std::vector<Candidate> corners;
    corners.reserve((obstacles_.size() + traffic_.size()) * 4);
    const float inset = clearance_ + cornerPadding;
    const auto addCorners = [&](const Obstacle& obstacle) {
        for (const float x : {obstacle.low.x - inset, obstacle.high.x + inset}) {
            for (const float z : {obstacle.low.z - inset, obstacle.high.z + inset}) {
                const Point corner{x, z};
                corners.push_back({corner, distance(from, corner) + distance(corner, to)});
            }
        }
    };
    std::ranges::for_each(obstacles_, addCorners);
    std::ranges::for_each(traffic_, addCorners);
    graphTraffic_ = traffic_;
    std::ranges::stable_sort(corners, {}, &Candidate::cost);
    graph_.clear();
    for (const auto& candidate : corners) {
        const auto corner = candidate.point;
        if (!clear(corner, corner, obstacles_)) continue;
        if (std::ranges::any_of(graph_, [&](const Node& node) { return distance(node.position, corner) < 0.01f; })) {
            continue;
        }
        Node node{corner, {}};
        for (std::size_t i = 0; i < graph_.size(); ++i) {
            if (clear(corner, graph_[i].position, obstacles_)) {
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
    const auto available = [&](Point a, Point b) {
        return clear(a, b, traffic_) && clear(a, b, obstacles_);
    };
    if (available(from, to)) return to;
    // Only the corner candidates are cached. Check every edge against the
    // current snapshot, even if a moving obstacle has shifted less than the inset.
    const bool sameTraffic = std::ranges::equal(graphTraffic_, traffic_, [](const Obstacle& a, const Obstacle& b) {
        return a.actor == b.actor && distance(a.low, b.low) < cornerPadding &&
               distance(a.high, b.high) < cornerPadding;
    });
    const float refreshDistance = 2 * clearance_;
    if (!graphOrigin_ || !sameTraffic || distance(from, *graphOrigin_) > refreshDistance || distance(to, graphGoal_) > refreshDistance) {
        rebuild(from, to);
    }
    using Step = std::pair<float, std::size_t>;
    std::priority_queue<Step, std::vector<Step>, std::greater<>> queue;
    std::vector<float> costs(graph_.size(), std::numeric_limits<float>::infinity());
    std::vector<Point> first(graph_.size());
    std::bitset<maxNodes> occupied;
    for (std::size_t i = 0; i < graph_.size(); ++i) {
        const auto p = graph_[i].position;
        // The margin exception is only valid for real endpoints, not a
        // cached graph node that another body has since occupied.
        if (!clear(p, p, traffic_)) {
            occupied.set(i);
            continue;
        }
        if (!available(from, p)) continue;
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
        if (total < best && available(node.position, to)) {
            result = first[i];
            best = total;
        }
        for (auto j : node.neighbours) {
            const float candidate = cost + distance(node.position, graph_[j].position);
            if (occupied[j] || candidate >= costs[j] || !clear(node.position, graph_[j].position, traffic_)) continue;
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
    if (life_ != self->participant->life) {
        life_ = self->participant->life;
        nextAction_ = 0;
        graphOrigin_.reset();
    }
    selectLevel(*self);
    readTraffic(frame, *self);
    const Point origin{self->position[0], self->position[2]};
    Point target{};
    network::NetworkId selected{};
    float nearest = std::numeric_limits<float>::infinity();
    float fraction = 1.f;
    bool blocked = true;
    for (const auto& other : frame.actors) {
        if (!other.participant || !other.participant->health ||
            other.participant->team == self->participant->team) continue;
        const Point candidate{other.position[0], other.position[2]};
        const auto metres = distance(origin, candidate);
        if (metres < 0.01f || (!blocked && metres >= nearest)) continue;
        // A gate can be reached before the opponent. Solid geometry, including
        // another chassis, takes precedence over a coincident segment.
        float first = 1.f;
        bool occluded = false;
        const auto consider = [&](const Obstacle& obstacle) {
            if (obstacle.actor == other.id) return;
            const auto hit = entry(obstacle, origin, candidate, 0.f);
            if (hit && (*hit < first || (*hit == first && !obstacle.segment))) {
                first = *hit;
                occluded = !obstacle.segment;
            }
        };
        std::ranges::for_each(obstacles_, consider);
        std::ranges::for_each(traffic_, consider);
        // Prefer an unobstructed route, then distance, then canonical seat order.
        if (std::pair{occluded, metres} >= std::pair{blocked, nearest}) continue;
        selected = other.id;
        target = candidate;
        nearest = metres;
        fraction = first;
        blocked = occluded;
    }
    if (!selected) return command;
    std::erase_if(traffic_, [&](const Obstacle& body) { return body.actor == selected; });
    const auto [x, y, z, w] = self->rotation;
    const float heading = std::atan2(-2 * (x*z + y*w), 1 - 2 * (x*x + y*y));
    const auto bearing = [&](Point point) {
        return physics::wrapVehicleAngle(std::atan2(point.x - origin.x, origin.z - point.z) - heading);
    };
    const float error = physics::wrapVehicleAngle(bearing(target) - self->vehicle->turretYaw);
    command.turret = std::clamp(error * 2.f, -1.f, 1.f);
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
