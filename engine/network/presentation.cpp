#include <kinetik/network/presentation.hpp>

#include <kinetik/core/time.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numeric>
#include <stdexcept>

namespace kinetik::network {
namespace {

constexpr std::size_t historyLimit = 16;
constexpr double interpolationTicks = 6;
constexpr float displayResetDistance = 0.5F;

const Actor* findActor(const Snapshot& snapshot, NetworkId id)
{
    const auto it = std::ranges::lower_bound(snapshot.actors, id, {}, &Actor::id);
    return it != snapshot.actors.end() && it->id == id ? &*it : nullptr;
}

float positionDistance(const Actor& a, const Actor& b)
{
    return std::hypot(a.position[0] - b.position[0], a.position[1] - b.position[1],
                      a.position[2] - b.position[2]);
}

bool consistentMatch(const Snapshot& previous, const Snapshot& next)
{
    if (!previous.match || !next.match) {
        return previous.match.has_value() == next.match.has_value();
    }
    const auto& from = *previous.match;
    const auto& to = *next.match;
    if (to.phase < from.phase || to.scoreLimit != from.scoreLimit ||
        to.scores[0] < from.scores[0] || to.scores[1] < from.scores[1] ||
        to.remainingTicks > from.remainingTicks || from.remainingTicks - to.remainingTicks > next.tick - previous.tick) {
        return false;
    }
    if (from.phase == MatchPhase::finished) {
        return from == to;
    }
    return to.phase != MatchPhase::waiting || to.remainingTicks == from.remainingTicks;
}

bool hasControl(const Snapshot& baseline, const Actor& actor)
{
    return !baseline.match || (baseline.match->phase == MatchPhase::playing &&
                               actor.participant && actor.participant->health != 0);
}

bool consistentParticipant(const Participant& from, const Participant& to,
                           MatchPhase previousPhase, std::uint64_t elapsedTicks)
{
    if (previousPhase == MatchPhase::finished) return from == to;
    if (from.team != to.team || to.life < from.life) return false;
    if (to.life != from.life) return from.respawnTicks <= elapsedTicks;
    // This mode has no healing. A blocked spawn holds the timer at one tick.
    if (from.health) return to.health <= from.health;
    return !to.health && to.respawnTicks <= from.respawnTicks &&
           from.respawnTicks - to.respawnTicks <= elapsedTicks;
}

bool separateLife(const Actor& from, const Actor& to)
{
    return from.participant && to.participant &&
        (from.participant->life != to.participant->life ||
         (from.participant->health == 0) != (to.participant->health == 0));
}

// Short-horizon prediction starts at the last measured velocity. Only the
// authority resolves suspension, contacts and changes to the drivable surface.
void predictVehicle(Actor& actor, const physics::VehicleControl& control, std::optional<float> maxSpeed)
{
    constexpr float dt = core::simulationStepSeconds;
    auto& pose = *actor.vehicle;
    auto tuning = physics::vehicleTuning(pose.kind);
    if (maxSpeed) tuning.maxSpeed = *maxSpeed;
    pose.turretYaw = physics::advanceTurretYaw(pose.turretYaw, control.turret, tuning);
    auto& q = actor.rotation;
    const float forwardX = -2 * (q[0] * q[2] + q[1] * q[3]);
    const float forwardZ = 2 * (q[0] * q[0] + q[1] * q[1]) - 1;
    const float speed = actor.velocity[0] * forwardX + actor.velocity[2] * forwardZ;
    const bool tracked = pose.kind == physics::VehicleKind::tracked;
    pose.steering = tracked ? physics::advanceTrackedSteering(tuning, control, speed, pose.steering) : control.steering;
    const float turn = tracked ? tuning.maxYawRate * pose.steering
                               : physics::wheeledYawRate(tuning, control.steering, speed);
    const float yaw = turn * dt;
    const float c = std::cos(yaw * 0.5f), s = -std::sin(yaw * 0.5f);
    q = {c * q[0] + s * q[2], c * q[1] + s * q[3], c * q[2] - s * q[0], c * q[3] - s * q[1]};
    const float norm = std::sqrt(std::inner_product(q.begin(), q.end(), q.begin(), 0.0f));
    for (auto& component : q) {
        component /= norm;
    }
    const bool slowing = tracked && physics::trackedStopping(control, speed);
    const float acceleration = slowing ? 0 : (tracked ? 8.0f : 6.0f) * control.throttle * (1 - control.brake);
    const float driven = std::clamp(speed + acceleration * dt, -tuning.maxSpeed, tuning.maxSpeed);
    const float braking = (tracked ? physics::trackedDeceleration * (slowing ? 1.0f : control.brake)
                                   : 10.0f * control.brake) * dt;
    const float next = driven - std::clamp(driven, -braking, braking);
    const float delta = next - speed;
    // Rotate the horizontal travel with the chassis. Otherwise pending turns
    // slide along the old tangent until the next authoritative snapshot.
    const float vx = actor.velocity[0] + forwardX * delta;
    const float vz = actor.velocity[2] + forwardZ * delta;
    actor.velocity[0] = vx * std::cos(yaw) - vz * std::sin(yaw);
    actor.velocity[2] = vx * std::sin(yaw) + vz * std::cos(yaw);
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

void advance(Actor& actor, const Command& command, std::optional<float> maxSpeed)
{
    if (actor.vehicle) {
        predictVehicle(actor, command.control, maxSpeed);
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

double PlaybackClock::advance(std::uint64_t latest, double elapsedTicks, double sinceReceipt)
{
    const double end = static_cast<double>(latest);
    const double target = std::clamp(end + sinceReceipt - interpolationTicks, 0.0, end);
    if (!tick_ || target - *tick_ > 2 * interpolationTicks) {
        tick_ = target;
    } else {
        const double expected = *tick_ + elapsedTicks;
        const double rate = std::clamp((target - expected) / interpolationTicks, -0.05, 0.05);
        tick_ = std::min(end, expected + rate * elapsedTicks);
    }
    return *tick_;
}

Presentation::Presentation(NetworkId controlled, std::optional<float> maxSpeed)
    : controlled_{controlled}, maxSpeed_{maxSpeed}
{
    if (maxSpeed) {
        auto tuning = physics::vehicleTuning(physics::VehicleKind::tracked);
        tuning.maxSpeed = *maxSpeed;
        if (!controlled || !physics::validTuning(tuning)) throw std::invalid_argument{"Invalid prediction speed"};
    }
}

bool Presentation::accept(const Snapshot& snapshot)
{
    if (!validSnapshot(snapshot)) {
        return false;
    }
    const auto* local = controlled_ ? findActor(snapshot, controlled_) : nullptr;
    if (snapshot.match && snapshot.match->hasPrivateStatus() &&
        (!local || !hasControl(snapshot, *local))) {
        return false;
    }
    if (controlled_ && !local) {
        return false;
    }
    const auto* previous = history_.empty() ? nullptr : &history_.back();
    if (previous && (snapshot.sequence <= previous->sequence || snapshot.tick <= previous->tick ||
                     snapshot.generation < previous->generation || !consistentMatch(*previous, snapshot))) {
        return false;
    }
    if (previous) {
        // TDM snapshots always contain the full roster, including disconnected seats.
        if (snapshot.match && previous->actors.size() != snapshot.actors.size()) return false;
        for (const auto& actor : snapshot.actors) {
            const auto* old = findActor(*previous, actor.id);
            if (!old && snapshot.match) return false;
            if (old &&
                (actor.vehicle.has_value() != old->vehicle.has_value() ||
                 (actor.vehicle && (actor.vehicle->kind != old->vehicle->kind ||
                                    actor.vehicle->axles != old->vehicle->axles)) ||
                 (actor.participant && !consistentParticipant(*old->participant, *actor.participant,
                                                               previous->match->phase, snapshot.tick - previous->tick)))) {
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
    const auto* oldLocal = previous && local ? findActor(*previous, controlled_) : nullptr;
    const bool localDiscontinuity = oldLocal && snapshot.match &&
        (previous->match->phase != snapshot.match->phase || separateLife(*oldLocal, *local));
    history_.push_back(snapshot);
    while (history_.size() > (changed ? 1U : historyLimit)) {
        history_.pop_front();
    }
    if (local) {
        pending_.erase(pending_.begin(), pending_.begin() + acknowledged);
        const bool allowPrediction = hasControl(snapshot, *local);
        if ((localDiscontinuity || !allowPrediction) && !pending_.empty()) {
            // Preserve sequence accounting but do not replay controls from before the new life or phase.
            predictionSuppressedThrough_ = pending_.back().sequence;
        }
        Actor corrected = *local;
        if (allowPrediction) {
            for (const auto& command : pending_) {
                if (command.sequence > predictionSuppressedThrough_) {
                    advance(corrected, command, maxSpeed_);
                }
            }
        }
        if (predicted_ && !localDiscontinuity) {
            const auto metres = positionDistance(corrected, *predicted_);
            if (metres > 0.001F) {
                corrections_[correctionCount_ % corrections_.size()] = metres;
                ++correctionCount_;
            }
        }
        predicted_ = corrected;
        if (changed || localDiscontinuity || !allowPrediction ||
            (displayTo_ && positionDistance(corrected, *displayTo_) > displayResetDistance)) {
            displayFrom_.reset();
            displayTo_.reset();
        }
    }
    return true;
}

std::uint16_t Presentation::inputEpoch() const noexcept
{
    if (!predicted_ || !predicted_->participant || !hasControl(history_.back(), *predicted_)) return 0;
    return activeInputEpoch(predicted_->participant->life);
}

bool Presentation::predict(Command command)
{
    if (!predicted_ || pending_.size() == inputWindow || !validCommand(command) || command.inputEpoch != inputEpoch()) {
        return false;
    }
    const auto last = pending_.empty() ? history_.back().processed : pending_.back().sequence;
    if (command.sequence - 1U != last) {
        return false;
    }
    pending_.push_back(command);
    if (!hasControl(history_.back(), *predicted_)) {
        predictionSuppressedThrough_ = command.sequence;
        return true;
    }
    if (predicted_->vehicle) {
        displayFrom_ = displayTo_.value_or(*predicted_);
        displayTo_ = displayFrom_;
        displayTo_->velocity = predicted_->velocity;
        advance(*displayTo_, command, maxSpeed_);
    }
    advance(*predicted_, command, maxSpeed_);
    if (displayTo_) {
        // Keep physics and diagnostics exact. Absorb small reconciliation
        // errors over several fixed steps without filtering steering input.
        if (positionDistance(*predicted_, *displayTo_) > displayResetDistance) {
            displayFrom_ = displayTo_ = predicted_;
        } else {
            interpolate(*displayTo_, *predicted_, 1.0F / 3.0F);
        }
    }
    return true;
}

std::size_t Presentation::playbackIndex(double tick) const
{
    const auto after = std::ranges::upper_bound(history_, tick, {}, [](const Snapshot& snapshot) {
        return static_cast<double>(snapshot.tick);
    });
    return after == history_.begin() ? 0 : static_cast<std::size_t>(after - history_.begin() - 1);
}

const Snapshot& Presentation::displaySnapshot(double tick) const
{
    if (history_.empty() || !std::isfinite(tick)) {
        throw std::logic_error{"No valid playback frame"};
    }
    return controlled_ ? history_.back() : history_[playbackIndex(tick)];
}

std::vector<Actor> Presentation::sample(double tick, std::optional<float> localFraction) const
{
    if (history_.empty() || !std::isfinite(tick) ||
        (localFraction && !(*localFraction >= 0 && *localFraction <= 1))) {
        return {};
    }
    const auto index = playbackIndex(tick);
    const auto& before = history_[index];
    const auto after = history_.begin() + static_cast<std::ptrdiff_t>(index + 1);
    const auto start = static_cast<double>(before.tick);
    const float fraction = after != history_.end() && tick > start
        ? static_cast<float>((tick - start) / (static_cast<double>(after->tick) - start)) : 0.0F;
    auto actors = before.actors;
    for (auto& actor : actors) {
        if (actor.id == controlled_) {
            actor = *predicted_;
            if (localFraction && displayFrom_ && displayTo_) {
                actor = *displayFrom_;
                interpolate(actor, *displayTo_, *localFraction);
                actor.participant = predicted_->participant;
            }
        } else if (fraction > 0.0F) {
            if (const auto* next = findActor(*after, actor.id); next &&
                !separateLife(actor, *next)) {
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
