#include "session.hpp"

#include <kinetik/network/replication.hpp>
#include <kinetik/network/transport.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <iostream>
#include <map>
#include <optional>
#include <thread>

namespace {
using namespace kinetik;
using namespace kinetik::network;
using namespace std::chrono_literals;
using Clock = core::MonotonicClock;

std::atomic_flag stopping{};
void stop(int) { stopping.test_and_set(); }

struct Peer {
    bool driver;
    bool ready{};
    Clock::time_point windowStart = Clock::now();
    unsigned messages{};
    InputQueue input;
    std::optional<Clock::time_point> reliableSince;
};

class Session {
public:
    Session(const serialization::MapPackage& map, const serialization::CollisionAsset& collision,
            physics::SimulationWorld& simulation)
        : map_{map}, roster_{map}, world_{simulation}
    {
        if (roster_.seat) {
            const auto id = map_.entityIds[roster_.seat - 1];
            const auto box = std::ranges::find(collision.boxes, id, &serialization::StaticBox::id);
            if (box == collision.boxes.end()) {
                throw std::runtime_error{"Controlled body lacks collision geometry"};
            }
            seat_ = *box;
        }
    }

    void run(const char* endpoint)
    {
        std::cout << "listening_udp=" << transport_.listen(parseEndpoint(endpoint))
                  << " test_session=1 seat=" << roster_.seat << std::endl;
        constexpr auto interval = std::chrono::duration_cast<Clock::duration>(core::simulationStep);
        auto next = Clock::now() + interval;
        auto report = Clock::now() + 1s;
        while (!stopping.test()) {
            transport_.pump([this](Received packet) { receive(packet); });
            std::erase_if(peers_, [this](const auto& pair) { return !transport_.owns(pair.first); });
            const auto now = Clock::now();
            if (now - next > 3 * interval) {
                ++overruns_;
                next = now - 3 * interval;
            }
            while (now >= next) {
                step();
                next += interval;
            }
            sampleNetwork();
            if (now >= report) {
                diagnostics();
                report = now + 1s;
            }
            std::this_thread::sleep_until(std::min(next, now + 2ms));
        }
        diagnostics();
    }

private:
    const serialization::MapPackage& map_;
    Roster roster_;
    physics::SimulationWorld& world_;
    serialization::StaticBox seat_{};
    Transport transport_;
    std::map<Connection, Peer> peers_;
    std::uint64_t generation_{}, sequence_{}, rejected_{}, overruns_{};
    core::SimulationTicks nextInteraction_{};
    float peakPeerRate_{};
    double peakMatchRate_{};
    int peakReliableBytes_{};
    Clock::duration peakReliableAge_{};
    std::size_t snapshotBytes_{};
    std::uint64_t snapshotSends_{}, oversizedSnapshots_{};

    void sampleNetwork()
    {
        const auto now = Clock::now();
        double matchRate = 0;
        for (auto& [id, peer] : peers_) {
            const auto stats = transport_.stats(id);
            if (!stats) {
                peer.reliableSince.reset();
                continue;
            }
            peakPeerRate_ = std::max(peakPeerRate_, stats->outBytesPerSecond);
            matchRate += stats->outBytesPerSecond;

            // Track a continuously nonempty backlog, including bytes awaiting ACK.
            // This is sampled once per pump, not the age of a specific packet.
            const auto outstanding = stats->pendingReliableBytes + stats->unackedReliableBytes;
            if (outstanding == 0) {
                peer.reliableSince.reset();
                continue;
            }
            if (!peer.reliableSince) {
                peer.reliableSince = now;
            }
            peakReliableBytes_ = std::max(peakReliableBytes_, outstanding);
            peakReliableAge_ = std::max(peakReliableAge_, now - *peer.reliableSince);
        }
        // Sum simultaneous rates so peers peaking at different times are not added together.
        peakMatchRate_ = std::max(peakMatchRate_, matchRate);
    }

    void diagnostics() const
    {
        const auto& stats = transport_.diagnostics();
        std::cout << "tick=" << world_.elapsed().count() << " peers=" << peers_.size()
                  << " generation=" << generation_ << " snapshots=" << sequence_
                  << " rejected=" << rejected_ << " overruns=" << overruns_
                  << " tx_bytes=" << stats.sentBytes << " rx_bytes=" << stats.receivedBytes
                  << " peak_peer_tx_Bps=" << std::llround(peakPeerRate_)
                  << " peak_match_tx_Bps=" << std::llround(peakMatchRate_)
                  << " peak_reliable_bytes=" << peakReliableBytes_
                  << " peak_reliable_age_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(peakReliableAge_).count()
                  << " snapshot_bytes=" << snapshotBytes_ << " snapshot_sends=" << snapshotSends_
                  << " snapshots_over_1100=" << oversizedSnapshots_
                  << " dropped=" << stats.droppedUnreliable << " expired=" << stats.expiredConnections;
        for (const auto& [id, peer] : peers_) {
            if (peer.driver) {
                std::cout << " ack=" << peer.input.processed() << " duplicates=" << peer.input.duplicates()
                          << " gaps=" << peer.input.gaps() << " outside_window=" << peer.input.rejected();
            }
        }
        std::cout << std::endl;
    }

    std::vector<std::byte> destructionState() const
    {
        const auto segments = world_.segments();
        return serialization::encodeDestructionState(
            {map_.mapId, map_.revision, world_.elapsed(), {segments.begin(), segments.end()}});
    }

    void reject(Connection id, const char* reason)
    {
        ++rejected_;
        transport_.close(id, reason);
        peers_.erase(id);
    }

    void receive(Received packet)
    {
        const auto id = packet.connection;
        const auto it = peers_.find(id);
        // No client message can contain a snapshot or KDST payload.
        if (packet.bytes.size() > 128) {
            return reject(id, "client payload too large");
        }
        const auto message = decode(packet.bytes);
        if (!message || reliable(*message) != packet.reliable) {
            return reject(id, "invalid packet");
        }
        if (it == peers_.end()) {
            const auto* hello = std::get_if<Hello>(&*message);
            if (!hello || hello->map != map_.mapId || hello->revision != map_.revision) {
                return reject(id, "session or content mismatch");
            }
            if (hello->driver && (!roster_.seat || std::ranges::any_of(peers_, [this](const auto& pair) {
                    return pair.second.driver && transport_.owns(pair.first);
                }))) {
                return reject(id, "seat unavailable");
            }
            const Welcome welcome{hello->driver ? roster_.seat : 0U, generation_, destructionState()};
            if (!transport_.send(id, encode(welcome), true)) {
                return reject(id, "cannot send initial state");
            }
            peers_.try_emplace(id, hello->driver);
            return;
        }
        auto& peer = it->second;
        if (peer.ready && std::holds_alternative<Leave>(*message)) {
            peers_.erase(it);
            transport_.close(id, "session left");
            return;
        }
        if (!peer.ready && std::holds_alternative<Ready>(*message)) {
            peer.ready = true;
            transport_.authorize(id);
            return;
        }
        const auto* input = std::get_if<Input>(&*message);
        if (!peer.driver || !peer.ready || !input) {
            return reject(id, "unauthorized command");
        }
        const auto now = Clock::now();
        if (now - peer.windowStart >= 100ms) {
            peer.windowStart = now;
            peer.messages = 0;
        }
        if (++peer.messages > 32) {
            return reject(id, "input limit");
        }
        peer.input.receive(*input);
    }

    void drive(Command command)
    {
        const auto& scene = world_.world();
        const auto pose = scene.localTransform(scene.find(seat_.id).value()).value().value();
        const physics::QueryBox box{pose.position, seat_.halfExtents, pose.rotation};
        const physics::QueryFilter obstacles{true, false, true, seat_.id};
        float speed = command.axis * driveSpeedMps;
        const float distance = speed * core::simulationStepSeconds;
        const float direction = speed < 0 ? -1.0f : 1.0f;
        // The client supplies an action edge, never a target UUID or damage.
        const auto reach = direction * 0.25f;
        if (command.interact && world_.elapsed() >= nextInteraction_ &&
            validCoordinate(double{pose.position[0]} + reach)) {
            const auto nearby = world_.castBox(box, {reach, 0, 0}, obstacles);
            if (nearby && world_.queueDamage(nearby->entity, world::maxSegmentHealth)) {
                nextInteraction_ = world_.elapsed() + core::SimulationTicks{15};
            }
        }
        if (std::abs(distance) < 0.000001f ||
            !validCoordinate(double{pose.position[0]} + distance) ||
            world_.castBox(box, {distance, 0, 0}, obstacles)) {
            speed = 0;
        }
        if (!world_.setKinematicVelocity(seat_.id, {speed, 0, 0})) {
            throw std::runtime_error{"Unable to move the session body"};
        }
    }

    void step()
    {
        if (roster_.seat) {
            Command command{};
            for (auto& [id, peer] : peers_) {
                if (peer.ready && peer.driver) {
                    command = peer.input.consume();
                }
            }
            drive(command);
        }
        world_.step();
        if (!world_.segmentChanges().empty()) {
            const auto payload = encode(Destruction{++generation_, destructionState()});
            for (const auto& [id, peer] : peers_) {
                if (!transport_.send(id, payload, true)) {
                    transport_.close(id, "reliable queue full");
                }
            }
            std::cout << "destruction_tick=" << world_.elapsed().count() << " generation=" << generation_ << std::endl;
        }
        if (world_.elapsed().count() % 3 || peers_.empty()) {
            return;
        }
        Snapshot snapshot{++sequence_, world_.elapsed().count(), 0, generation_, {}};
        const auto& scene = world_.world();
        const auto bodies = world_.bodies();
        for (const auto id : roster_.actors) {
            const auto& uuid = map_.entityIds[id - 1];
            const auto pose = scene.localTransform(scene.find(uuid).value()).value().value();
            const auto body = std::ranges::lower_bound(bodies, uuid, {}, &physics::BodyState::id);
            if (body == bodies.end() || body->id != uuid) {
                throw std::runtime_error{"Replicated body missing from simulation"};
            }
            snapshot.actors.push_back({id, pose.position, pose.rotation, body->velocityMps});
        }
        for (const auto& [id, peer] : peers_) {
            if (peer.ready) {
                snapshot.processed = peer.input.processed();
                const auto payload = encode(snapshot);
                if (transport_.send(id, payload, false)) {
                    snapshotBytes_ = payload.size();
                    ++snapshotSends_;
                    if (payload.size() > 1100) {
                        ++oversizedSnapshots_;
                    }
                }
            }
        }
    }
};

} // namespace

void serve(const char* endpoint, const serialization::MapPackage& map,
           const serialization::CollisionAsset& collision, physics::SimulationWorld& simulation)
{
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    Session{map, collision, simulation}.run(endpoint);
}
