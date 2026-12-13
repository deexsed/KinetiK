#include <kinetik/network/replication.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace kinetik::network {

Roster::Roster(const serialization::MapPackage& map)
{
    for (const auto& body : map.bodies) {
        if (body.motion == world::MotionType::staticBody) {
            continue;
        }
        const auto it = std::ranges::lower_bound(map.entityIds, body.entityId);
        if (it == map.entityIds.end() || *it != body.entityId || actors.size() == maxActors) {
            throw std::runtime_error{"Unknown network body or too many moving bodies for one snapshot"};
        }
        const auto id = static_cast<NetworkId>(it - map.entityIds.begin() + 1);
        actors.push_back(id);
        if (!seat && body.motion == world::MotionType::kinematic) {
            seat = id;
        }
    }
}

bool Roster::matches(const Snapshot& snapshot) const noexcept
{
    return std::ranges::equal(actors, snapshot.actors, {}, {}, &Actor::id);
}

void InputQueue::receive(const Input& input, std::optional<std::uint16_t> epoch)
{
    for (const auto& command : input.commands) {
        const auto seq = command.sequence;
        if (!validCommand(command) || (seq > processed_ && seq - processed_ > inputWindow)) {
            ++rejected_;
        } else if (seq <= processed_ || queue_[seq % inputWindow].sequence == seq) {
            ++duplicates_;
        } else {
            queue_[seq % inputWindow] = command.inputEpoch == epoch ? command : Command{seq, {}};
            latest_ = std::max(latest_, seq);
        }
    }
}

Command InputQueue::consume(std::optional<std::uint16_t> epoch)
{
    if (processed_ == latest_) {
        return {};
    }
    const auto next = processed_ + 1;
    const auto command = queue_[next % inputWindow];
    if (command.sequence == next) {
        processed_ = next;
        return next <= neutralThrough_ || command.inputEpoch != epoch ? Command{next, {}} : command;
    }
    if (latest_ - next >= recentInputs) {
        processed_ = next;
        ++gaps_;
    }
    return {};
}

} // namespace kinetik::network
