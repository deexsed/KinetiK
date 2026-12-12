#include "scenario.hpp"
#include "scenario_messages.hpp"

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <thread>
#include <vector>

namespace kinetik::network_test {
namespace {

struct Corrections {
    std::vector<float> clearTrack;
    std::vector<float> inContact;

    void report()
    {
        const auto percentile = [](std::vector<float>& samples) {
            if (samples.empty()) {
                return 0.0F;
            }
            std::ranges::sort(samples);
            return samples[(95 * samples.size() + 99) / 100 - 1];
        };
        const auto clearP95 = percentile(clearTrack);
        std::cout << "corrections_clear=" << clearTrack.size() << " correction_clear_p95_m=" << clearP95
                  << " corrections_contact=" << inContact.size() << " correction_contact_p95_m="
                  << percentile(inContact) << '\n';
        if (clearP95 > 0.5F) {
            throw std::runtime_error("clear-track correction p95 exceeds 0.5 metres");
        }
    }
};

struct Command {
    std::uint32_t sequence;
    float throttle;
};

class Client {
public:
    Client(const ServerOptions& options, Role role)
        : asset_{options.asset},
          barrierId_{asset_.boxes[options.barrier].id},
          rig_{test::VehicleKind::tracked, asset_.boxes, spawn, options.barrier},
          endpoint_{parseEndpoint(options.endpoint)},
          role_{role}
    {
        settle(rig_);
        connection_ = transport_.connect(endpoint_);
    }

    int run()
    {
        const auto deadline = Clock::now() + timeout;
        auto nextTick = Clock::now() + tickInterval;
        while (Clock::now() < deadline && !done_) {
            transport_.pump([this](Received received) { process(received); });
            if (reconnect_) {
                beginLateJoin();
            }
            if (!done_ && !transport_.owns(connection_)) {
                throw std::runtime_error("UDP connection terminated before scenario completion");
            }
            if (!helloSent_ && transport_.connected(connection_)) {
                sendMessage(transport_, connection_, Hello{asset_.revision, role_});
                helloSent_ = true;
            }
            const auto now = Clock::now();
            if (now >= nextTick) {
                if (role_ == Role::driver && world_ && !done_) {
                    predict();
                }
                nextTick += tickInterval;
            } else {
                std::this_thread::sleep_until(std::min(nextTick, now + 1ms));
            }
        }
        if (!done_) {
            throw std::runtime_error("client did not complete the barrier and reconnect scenario before deadline");
        }
        if (role_ == Role::driver) {
            corrections_.report();
        }
        std::cout << "verified_closed_contact=" << witnessedBarrier_
                  << " verified_crossed_after_change=" << passed_
                  << " verified_late_join=" << (role_ == Role::lateObserver) << '\n';
        transport_.close(connection_, "verified scenario");
        return EXIT_SUCCESS;
    }

private:
    void beginLateJoin()
    {
        if (role_ != Role::observer || !passed_) {
            throw std::logic_error("invalid reconnect stage");
        }
        transport_.close(connection_, "reconnect with fresh collision world");
        connection_ = transport_.connect(endpoint_);
        world_.reset();
        rig_.setBarrier(true);
        sequence_ = 0;
        helloSent_ = false;
        reconnect_ = false;
        role_ = Role::lateObserver;
    }

    void applyWorld(const WorldChange& state)
    {
        if (state.barrier != barrierId_) {
            throw std::runtime_error("world state has unexpected barrier ID");
        }
        const bool enabled = state.generation == 0;
        rig_.setBarrier(enabled);
        if (rig_.barrierEnabled() != enabled) {
            throw std::runtime_error("local collision did not match the applied world generation");
        }
        world_ = state;
        sendMessage(transport_, connection_, WorldAck{state.generation});
        std::cout << "applied_collision_generation=" << state.generation
                  << " server_tick=" << state.tick
                  << " role=" << static_cast<unsigned>(role_) << '\n';
    }

    void process(Received received)
    {
        if (received.connection != connection_) {
            return;
        }
        const auto decoded = decodeMessage(received);
        if (!decoded) {
            throw std::runtime_error("server delivered an invalid wire message");
        }
        const auto& message = *decoded;
        if (const auto* init = std::get_if<Initial>(&message)) {
            if (world_ || init->revision != asset_.revision ||
                init->world.generation != (role_ == Role::lateObserver ? 1u : 0u)) {
                throw std::runtime_error("initial collision state mismatches role or content revision");
            }
            applyWorld(init->world);
            rig_.restoreState(chassisState(init->chassis));
        } else if (const auto* changed = std::get_if<WorldChange>(&message)) {
            if (!world_ || world_->generation != 0 || changed->generation != 1 ||
                changed->tick < world_->tick || !witnessedBarrier_) {
                throw std::runtime_error("barrier change arrived before the local closed-barrier check");
            }
            applyWorld(*changed);
        } else if (const auto* snapshot = std::get_if<Snapshot>(&message)) {
            applySnapshot(*snapshot);
        } else if (std::holds_alternative<CoursePassed>(message)) {
            reconnect_ = true;
        } else if (std::holds_alternative<Done>(message)) {
            if (!world_ || world_->generation != 1 || !passed_ || !witnessedBarrier_) {
                throw std::runtime_error("completion received before scenario checks passed");
            }
            done_ = true;
        } else {
            throw std::runtime_error("server sent an unexpected message kind");
        }
    }

    void applySnapshot(const Snapshot& snapshot)
    {
        // Early snapshots for a future collision generation are dropped until
        // the reliable event arrives. They must not drive the local collider.
        if (!world_ || snapshot.sequence <= sequence_ || snapshot.generation != world_->generation) {
            return;
        }
        sequence_ = snapshot.sequence;
        if (snapshot.generation == 0) {
            if (penetratedBarrier(snapshot.chassis)) {
                throw std::runtime_error("replicated chassis penetrated the closed barrier");
            }
            if (!witnessedBarrier_ && snapshot.barrierContact && std::abs(snapshot.chassis.linearVelocity[2]) < 0.30F) {
                witnessedBarrier_ = true;
                sendMessage(transport_, connection_, BarrierObserved{snapshot.tick});
            }
        }
        if (role_ == Role::driver) {
            reconcile(snapshot);
        }
        if (!passed_ && snapshot.generation == 1 && reachedExit(snapshot.chassis)) {
            if (!witnessedBarrier_) {
                throw std::runtime_error("client never observed the closed barrier stop");
            }
            passed_ = true;
            sendMessage(transport_, connection_, CoursePassed{});
        }
    }

    void predict()
    {
        if (pending_.size() == inputWindow || sentSequence_ == maxTick) {
            return;
        }
        const auto throttle = passed_ ? 0.0F : 1.0F;
        pending_.push_back({++sentSequence_, throttle});
        rig_.step(passed_ ? test::DriverInput{0, 0, 1} : test::DriverInput{throttle});
        checkPrediction();

        Input bundle{};
        bundle.count = static_cast<std::uint8_t>(std::min(pending_.size(), recentInputs));
        const auto first = pending_.end() - bundle.count;
        bundle.first = first->sequence;
        for (std::uint8_t index = 0; index < bundle.count; ++index) {
            bundle.throttle[index] = (first + index)->throttle;
        }
        sendMessage(transport_, connection_, bundle);
    }

    void reconcile(const Snapshot& snapshot)
    {
#ifdef TRACY_ENABLE
        ZoneScopedN("Reconcile local vehicle snapshot");
#endif
        if (snapshot.processedInput < acknowledgedInput_ || snapshot.processedInput > sentSequence_) {
            throw std::runtime_error("server acknowledged an invalid input sequence");
        }
        acknowledgedInput_ = snapshot.processedInput;
        while (!pending_.empty() && pending_.front().sequence <= acknowledgedInput_) {
            pending_.pop_front();
        }
        const auto predicted = rig_.state();
        bool inContact = rig_.barrierContact() || snapshot.barrierContact;
        rig_.restoreState(chassisState(snapshot.chassis));
        for (const auto& command : pending_) {
            rig_.step(passed_ ? test::DriverInput{0, 0, 1} : test::DriverInput{command.throttle});
            inContact |= rig_.barrierContact();
        }
        checkPrediction();
        const auto corrected = rig_.state();
        float squared{};
        for (std::size_t axis = 0; axis < predicted.position.size(); ++axis) {
            const auto delta = corrected.position[axis] - predicted.position[axis];
            squared += delta * delta;
        }
        if (squared > 0.001F * 0.001F) {
            (inContact ? corrections_.inContact : corrections_.clearTrack).push_back(std::sqrt(squared));
        }
    }

    void checkPrediction() const
    {
        if (world_->generation == 0 && penetratedBarrier(chassisPacket(rig_.state()))) {
            throw std::runtime_error("predicted chassis penetrated the closed barrier");
        }
    }

    const serialization::CollisionAsset& asset_;
    core::Uuid barrierId_;
    VehicleRig rig_;
    Transport transport_;
    SteamNetworkingIPAddr endpoint_;
    Role role_;
    Connection connection_{};
    std::deque<Command> pending_;
    std::optional<WorldChange> world_;
    Corrections corrections_;
    std::uint32_t sequence_{};
    std::uint32_t sentSequence_{};
    std::uint32_t acknowledgedInput_{};
    bool helloSent_{};
    bool witnessedBarrier_{};
    bool passed_{};
    bool reconnect_{};
    bool done_{};
};

} // namespace

int runClient(const ServerOptions& options, Role role)
{
    return Client{options, role}.run();
}

} // namespace kinetik::network_test
