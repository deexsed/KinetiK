#include "scenario.hpp"
#include "scenario_messages.hpp"

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace kinetik::network_test {
namespace {

struct Peer {
    Connection connection{};
    std::optional<std::uint32_t> acknowledgedGeneration;
    std::uint32_t joinedTick{};
    bool observedBarrier{};
    bool passed{};
};

// Bounded input-sequence window with a short gap deadline. On the wire each
// input is repeated in recent bundles; an unrecoverable gap becomes neutral input.
class PendingInput {
public:
    void add(const Input& input)
    {
        for (std::uint8_t index = 0; index < input.count; ++index) {
            const auto sequence = input.first + index;
            if (sequence <= processed_ || sequence - processed_ > inputWindow) {
                ++discarded_;
                continue;
            }
            auto& slot = entries_[sequence % entries_.size()];
            if (slot.has_value()) {
                ++discarded_;
                continue;
            }
            slot = input.throttle[index];
            highest_ = std::max(highest_, sequence);
        }
    }

    [[nodiscard]] float consume()
    {
        const auto sequence = processed_ + 1;
        auto& slot = entries_[sequence % entries_.size()];
        if (slot.has_value()) {
            last_ = *slot;
            slot.reset();
            ++processed_;
            waiting_ = 0;
        } else if (highest_ > processed_ && ++waiting_ >= 8) {
            ++processed_;
            ++skipped_;
            last_ = 0.0F;
            waiting_ = 0;
        }
        return last_;
    }

    [[nodiscard]] std::uint32_t processed() const { return processed_; }
    [[nodiscard]] std::uint32_t discarded() const { return discarded_; }
    [[nodiscard]] std::uint32_t skipped() const { return skipped_; }

private:
    std::array<std::optional<float>, inputWindow> entries_{};
    std::uint32_t processed_{};
    std::uint32_t highest_{};
    std::uint32_t discarded_{};
    std::uint32_t skipped_{};
    int waiting_{};
    float last_{};
};

class Server {
public:
    explicit Server(const ServerOptions& options)
        : asset_{options.asset},
          rig_{test::VehicleKind::tracked, asset_.boxes, spawn, options.barrier},
          world_{asset_.boxes[options.barrier].id, 0, 0}
    {
        settle(rig_);
        const auto address = transport_.listen(parseEndpoint(options.endpoint));
        std::cout << "listening_udp=" << address << std::endl;
    }

    int run()
    {
        const auto deadline = Clock::now() + timeout;
        auto nextTick = Clock::now() + tickInterval;
        auto greatestLateness = Clock::duration::zero();
        while (Clock::now() < deadline) {
            transport_.pump([this](Received received) { process(received); });
            if (courseConfirmed()) {
                const auto milliseconds = std::chrono::duration<double, std::milli>(greatestLateness).count();
                std::cout << "processed_input=" << pending_.processed()
                          << " rejected_duplicate_or_outside_window=" << pending_.discarded()
                          << " skipped_input=" << pending_.skipped()
                          << " max_tick_lateness_ms=" << milliseconds
                          << " late_join_generation=" << *peer(Role::lateObserver).acknowledgedGeneration
                          << " rejected_messages=" << rejected_ << '\n';
                sendMessage(transport_, peer(Role::driver).connection, Done{});
                sendMessage(transport_, peer(Role::lateObserver).connection, Done{});
                // Keep the transport alive while it acknowledges the final reliable sends.
                const auto drainDeadline = Clock::now() + 2s;
                while (Clock::now() < drainDeadline &&
                       (transport_.connected(peer(Role::driver).connection) ||
                        transport_.connected(peer(Role::lateObserver).connection))) {
                    transport_.pump([](Received) {});
                    std::this_thread::sleep_for(1ms);
                }
                return EXIT_SUCCESS;
            }
            const auto now = Clock::now();
            if (now >= nextTick) {
                greatestLateness = std::max(greatestLateness, now - nextTick);
                step();
                nextTick += tickInterval;
            } else {
                std::this_thread::sleep_until(std::min(nextTick, now + 1ms));
            }
        }
        throw std::runtime_error("server did not complete the barrier and reconnect scenario before deadline");
    }

private:
    Peer& peer(Role role) { return peers_.at(static_cast<std::size_t>(role) - 1); }
    const Peer& peer(Role role) const { return peers_.at(static_cast<std::size_t>(role) - 1); }

    void reject(Connection connection, const char* reason)
    {
        ++rejected_;
        transport_.close(connection, reason);
    }

    void process(Received received)
    {
        const auto id = received.connection;
        const auto decoded = decodeMessage(received);
        if (!decoded) {
            reject(id, "invalid wire message or protocol version");
            return;
        }
        const auto& message = *decoded;
        const auto current = std::ranges::find(peers_, id, &Peer::connection);
        if (const auto* hello = std::get_if<Hello>(&message)) {
            const bool isLate = hello->role == Role::lateObserver;
            auto& entry = peer(hello->role);
            if (current != peers_.end() || entry.connection != k_HSteamNetConnection_Invalid ||
                hello->revision != asset_.revision || (isLate && !peer(Role::observer).passed)) {
                reject(id, "invalid role, revision or reconnect attempt");
                return;
            }
            transport_.authorize(id);
            entry.connection = id;
            entry.joinedTick = ticks_;
            auto initialWorld = world_;
            initialWorld.tick = ticks_;
            sendMessage(transport_, id, Initial{asset_.revision, initialWorld, chassisPacket(rig_.state())});
            return;
        }
        if (current == peers_.end()) {
            reject(id, "send reliable hello first");
            return;
        }
        if (const auto* ack = std::get_if<WorldAck>(&message)) {
            if (ack->generation > world_.generation) {
                reject(id, "ack for unknown world generation");
                return;
            }
            if (!current->acknowledgedGeneration || ack->generation > *current->acknowledgedGeneration) {
                current->acknowledgedGeneration = ack->generation;
                if (ack->generation == 1 && current != peers_.begin() + 2) {
                    const auto elapsed = Clock::now() - openedAt_;
                    std::cout << "barrier_ack_rtt_ms="
                              << std::chrono::duration<double, std::milli>(elapsed).count()
                              << " role=" << (current == peers_.begin() ? "driver" : "observer") << '\n';
                    if (elapsed > barrierAckLimit) {
                        throw std::runtime_error("acknowledged collision change exceeded 500 ms");
                    }
                }
            }
        } else if (const auto* input = std::get_if<Input>(&message); input && current == peers_.begin()) {
            pending_.add(*input);
        } else if (const auto* observed = std::get_if<BarrierObserved>(&message); observed &&
                   world_.generation == 0 && current != peers_.begin() + 2 &&
                   current->acknowledgedGeneration == 0u && observed->tick >= current->joinedTick &&
                   observed->tick <= ticks_) {
            current->observedBarrier = true;
        } else if (std::holds_alternative<CoursePassed>(message) && current != peers_.begin() + 2 &&
                   current->acknowledgedGeneration == 1u && crossedExit_) {
            current->passed = true;
            if (current == peers_.begin() + 1) {
                sendMessage(transport_, id, CoursePassed{});
            }
        } else {
            reject(id, "message not allowed in this session state");
        }
    }

    [[nodiscard]] bool courseConfirmed() const
    {
        return world_.generation == 1 && peer(Role::driver).passed && peer(Role::observer).passed &&
               peer(Role::lateObserver).acknowledgedGeneration == 1u;
    }

    void step()
    {
#ifdef TRACY_ENABLE
        ZoneScopedN("Network authoritative tick");
#endif
        if (!transport_.connected(peer(Role::driver).connection)) {
            return;
        }
        ++ticks_;
        const auto throttle = pending_.consume();
        rig_.step(crossedExit_ ? test::DriverInput{0, 0, 1} : test::DriverInput{throttle});
        const auto state = chassisPacket(rig_.state());
        crossedExit_ |= reachedExit(state);
        if (world_.generation == 0) {
            if (penetratedBarrier(state)) {
                throw std::runtime_error("authoritative chassis penetrated the closed barrier");
            }
            const bool stopped = rig_.barrierContact() && std::abs(state.linearVelocity[2]) < 0.30F;
            blockedTicks_ = stopped ? blockedTicks_ + 1 : 0;
            if (blockedTicks_ >= 30 && peer(Role::driver).observedBarrier &&
                peer(Role::observer).observedBarrier &&
                transport_.connected(peer(Role::observer).connection)) {
                rig_.setBarrier(false);
                if (rig_.barrierEnabled()) {
                    throw std::runtime_error("authoritative barrier body remained after removal");
                }
                world_.generation = 1;
                world_.tick = ticks_;
                openedAt_ = Clock::now();
                std::cout << "barrier_opened tick=" << ticks_ << " z_m=" << state.position[2]
                          << " vz_mps=" << state.linearVelocity[2] << '\n';
                sendMessage(transport_, peer(Role::driver).connection, world_);
                sendMessage(transport_, peer(Role::observer).connection, world_);
            }
        }
        if (ticks_ % 3 == 0) {
            const Snapshot snapshot{++sequence_, ticks_, pending_.processed(), world_.generation,
                                    world_.generation == 0 && rig_.barrierContact(), state};
            for (const auto& entry : peers_) {
                if (transport_.connected(entry.connection)) {
                    sendMessage(transport_, entry.connection, snapshot);
                }
            }
        }
    }

    const serialization::CollisionAsset& asset_;
    VehicleRig rig_;
    WorldChange world_;
    Transport transport_;
    std::array<Peer, 3> peers_{};
    PendingInput pending_;
    Clock::time_point openedAt_{};
    std::uint32_t ticks_{};
    std::uint32_t sequence_{};
    std::uint32_t rejected_{};
    int blockedTicks_{};
    bool crossedExit_{};
};

} // namespace

int runServer(const ServerOptions& options)
{
    return Server{options}.run();
}

} // namespace kinetik::network_test
