#include <kinetik/network/presentation.hpp>

#include <kinetik/core/time.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>

namespace kinetik::network {
namespace {

constexpr std::size_t historyLimit = 16;

const Actor* findActor(const Snapshot& snapshot, NetworkId id)
{
    const auto it = std::ranges::lower_bound(snapshot.actors, id, {}, &Actor::id);
    return it != snapshot.actors.end() && it->id == id ? &*it : nullptr;
}

// Short-horizon prediction starts at the last measured velocity. Only the
// authority resolves suspension, contacts and changes to the drivable surface.
void predictVehicle(Actor& actor, const physics::VehicleControl& control)
{
    constexpr float dt = core::simulationStepSeconds;
    auto& pose = *actor.vehicle;
    const auto tuning = physics::vehicleTuning(pose.kind);
    pose.turretYaw = physics::advanceTurretYaw(pose.turretYaw, control.turret, tuning);
    pose.steering = control.steering;
    auto& q = actor.rotation;
    const float forwardX = -2 * (q[0] * q[2] + q[1] * q[3]);
    const float forwardZ = 2 * (q[0] * q[0] + q[1] * q[1]) - 1;
    const float speed = actor.velocity[0] * forwardX + actor.velocity[2] * forwardZ;
    const bool tracked = pose.kind == physics::VehicleKind::tracked;
    const float turn = tracked ? tuning.maxYawRate * (1 - control.brake) * control.steering
                               : speed * std::tan(tuning.maxSteerAngle * control.steering) / tuning.wheelbase;
    const float yaw = turn * dt;
    const float c = std::cos(yaw * 0.5f), s = -std::sin(yaw * 0.5f);
    q = {c * q[0] + s * q[2], c * q[1] + s * q[3], c * q[2] - s * q[0], c * q[3] - s * q[1]};
    const float acceleration = (tracked ? 4.0f : 6.0f) * control.throttle *
                               (tracked ? 1 - std::abs(control.steering) : 1);
    const float driven = std::clamp(speed + acceleration * dt, -tuning.maxSpeed, tuning.maxSpeed);
    const float braking = 10.0f * control.brake * dt;
    const float next = driven - std::clamp(driven, -braking, braking);
    const float delta = next - speed;
    actor.velocity[0] += forwardX * delta;
    actor.velocity[2] += forwardZ * delta;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto position = actor.position[i] + dt * actor.velocity[i];
        if (validCoordinate(position)) {
            actor.position[i] = position;
        }
    }
    const auto side = tracked ? turn * tuning.trackHalfWidth : 0;
    pose.wheelAngle = physics::wrapVehicleAngle(pose.wheelAngle + (next + side) * dt / tuning.wheelRadius);
    pose.rightWheelAngle = physics::wrapVehicleAngle(pose.rightWheelAngle + (next - side) * dt / tuning.wheelRadius);
}

void advance(Actor& actor, const Command& command)
{
    if (actor.vehicle) {
        predictVehicle(actor, command.control);
        return;
    }
    actor.velocity = {command.control.throttle * driveSpeedMps, 0, 0};
    const auto displacement = actor.velocity[0] * core::simulationStepSeconds;
    if (validCoordinate(double{actor.position[0]} + displacement)) {
        actor.position[0] += displacement;
    } else {
        actor.velocity[0] = 0;
    }
}

void interpolate(Actor& actor, const Actor& next, float fraction)
{
    for (std::size_t i = 0; i < actor.position.size(); ++i) {
        actor.position[i] = std::lerp(actor.position[i], next.position[i], fraction);
        actor.velocity[i] = std::lerp(actor.velocity[i], next.velocity[i], fraction);
    }

    if (actor.vehicle && next.vehicle) {
        auto& a = *actor.vehicle;
        const auto& b = *next.vehicle;
        const auto angle = [fraction](float from, float to) {
            return physics::wrapVehicleAngle(from + physics::wrapVehicleAngle(to - from) * fraction);
        };
        a.turretYaw = angle(a.turretYaw, b.turretYaw);
        a.wheelAngle = angle(a.wheelAngle, b.wheelAngle);
        a.rightWheelAngle = angle(a.rightWheelAngle, b.rightWheelAngle);
        a.steering = std::lerp(a.steering, b.steering, fraction);
        a.suspensionCompression = std::lerp(a.suspensionCompression, b.suspensionCompression, fraction);
    }

    // Shortest-arc slerp. Nearly parallel orientations use normalized linear
    // interpolation to avoid dividing by a vanishing sine.
    auto& q = actor.rotation;
    const auto& r = next.rotation;
    const float dot = std::inner_product(q.begin(), q.end(), r.begin(), 0.0F);
    float a = 1.0F - fraction;
    float b = fraction;
    if (std::abs(dot) < 0.9995F) {
        const float angle = std::acos(std::abs(dot));
        a = std::sin(a * angle);
        b = std::sin(b * angle);
    }
    if (dot < 0.0F) {
        b = -b;
    }
    for (std::size_t i = 0; i < q.size(); ++i) {
        q[i] = a * q[i] + b * r[i];
    }
    const float length = std::sqrt(std::inner_product(q.begin(), q.end(), q.begin(), 0.0F));
    for (float& component : q) {
        component /= length;
    }
}

} // namespace

bool Presentation::accept(const Snapshot& snapshot)
{
    if (!validSnapshot(snapshot)) {
        return false;
    }
    const auto* local = controlled_ ? findActor(snapshot, controlled_) : nullptr;
    if (controlled_ && !local) {
        return false;
    }
    const auto* previous = history_.empty() ? nullptr : &history_.back();
    if (previous && (snapshot.sequence <= previous->sequence || snapshot.tick <= previous->tick ||
                     snapshot.generation < previous->generation)) {
        return false;
    }
    if (previous) {
        for (const auto& actor : snapshot.actors) {
            if (const auto* old = findActor(*previous, actor.id); old &&
                (actor.vehicle.has_value() != old->vehicle.has_value() ||
                 (actor.vehicle && (actor.vehicle->kind != old->vehicle->kind ||
                                    actor.vehicle->axles != old->vehicle->axles)))) {
                return false;
            }
        }
    }
    const auto processed = previous ? previous->processed : 0U;
    if (snapshot.processed < processed) {
        return false;
    }
    const auto acknowledged = snapshot.processed - processed;
    if (acknowledged > pending_.size() || (previous && acknowledged > snapshot.tick - previous->tick)) {
        return false;
    }

    // Never blend a remote pose through a reliable change in collision geometry.
    const bool changed = previous && snapshot.generation != previous->generation;
    history_.push_back(snapshot);
    while (history_.size() > (changed ? 1U : historyLimit)) {
        history_.pop_front();
    }
    if (local) {
        pending_.erase(pending_.begin(), pending_.begin() + acknowledged);
        Actor corrected = *local;
        for (const auto& command : pending_) {
            advance(corrected, command);
        }
        if (predicted_) {
            const auto& p = predicted_->position;
            const auto& c = corrected.position;
            const auto metres = std::hypot(c[0] - p[0], c[1] - p[1], c[2] - p[2]);
            if (metres > 0.001F) {
                corrections_[correctionCount_ % corrections_.size()] = metres;
                ++correctionCount_;
            }
        }
        predicted_ = corrected;
    }
    return true;
}

bool Presentation::predict(Command command)
{
    if (!predicted_ || pending_.size() == inputWindow || !validCommand(command)) {
        return false;
    }
    const auto last = pending_.empty() ? history_.back().processed : pending_.back().sequence;
    if (command.sequence - 1U != last) {
        return false;
    }
    pending_.push_back(command);
    advance(*predicted_, command);
    return true;
}

std::vector<Actor> Presentation::sample(double tick) const
{
    if (history_.empty() || !std::isfinite(tick)) {
        return {};
    }
    const auto after = std::ranges::upper_bound(history_, tick, {}, [](const Snapshot& snapshot) {
        return static_cast<double>(snapshot.tick);
    });
    const auto& before = after == history_.begin() ? history_.front() : *std::prev(after);
    const auto start = static_cast<double>(before.tick);
    const float fraction = after != history_.end() && tick > start
        ? static_cast<float>((tick - start) / (static_cast<double>(after->tick) - start)) : 0.0F;
    auto actors = before.actors;
    for (auto& actor : actors) {
        if (actor.id == controlled_) {
            actor = *predicted_;
        } else if (fraction > 0.0F) {
            if (const auto* next = findActor(*after, actor.id)) {
                interpolate(actor, *next, fraction);
            }
        }
    }
    return actors;
}

float Presentation::correctionP95() const
{
    if (!correctionCount_) {
        return 0.0F;
    }
    auto samples = corrections_;
    const auto count = std::min<std::size_t>(correctionCount_, samples.size());
    const auto rank = (count * 95 + 99) / 100;
    std::nth_element(samples.begin(), samples.begin() + (rank - 1), samples.begin() + count);
    return samples[rank - 1];
}

} // namespace kinetik::network
