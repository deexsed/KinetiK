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

void advance(Actor& actor, const Command& command)
{
    actor.velocity = {command.axis * driveSpeedMps, 0, 0};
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
