#include "session.hpp"
#include "session_peers.hpp"
#include "result_queue.hpp"
#include "tick_monitor.hpp"

#include <kinetik/game/pulse.hpp>
#include <kinetik/network/replication.hpp>
#include <kinetik/network/transport.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <future>
#include <iostream>
#include <utility>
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

struct Seat {
    serialization::StaticBox shape;
    std::optional<physics::VehicleTuning> tuning;
    core::SimulationTicks nextInteraction{};
    game::Weapon weapon{};
};

class Session {
public:
    Session(const serialization::MapPackage& map, const serialization::CollisionAsset& collision,
            physics::SimulationWorld& simulation, const VehicleAssignments& vehicles,
            const std::optional<MatchRules>& mode, const std::filesystem::path& resultDatabase)
        : map_{map}, roster_{map}, world_{simulation}
    {
        const auto addSeat = [&](NetworkId id, std::optional<physics::VehicleTuning> tuning) {
            const auto uuid = map_.entityIds[id - 1];
            const auto box = std::ranges::find(collision.boxes, uuid, &serialization::StaticBox::id);
            if (box == collision.boxes.end()) {
                throw std::runtime_error{"Controlled body lacks collision geometry"};
            }
            seats_.emplace(id, Seat{*box, tuning});
        };
        if (!mode && roster_.seat) {
            addSeat(roster_.seat, std::nullopt);
        }
        for (const auto& [uuid, tuning] : vehicles) {
            const auto pos = std::ranges::lower_bound(map_.entityIds, uuid);
            if (pos == map_.entityIds.end() || *pos != uuid || !world_.attachVehicle(uuid, tuning)) {
                throw std::invalid_argument{"Vehicle assignment requires a valid dynamic chassis"};
            }
            const auto id = static_cast<NetworkId>(pos - map_.entityIds.begin() + 1);
            addSeat(id, tuning);
            std::cout << "vehicle_id=" << id << " uuid=" << core::uuidString(uuid)
                      << " layout=" << (tuning.kind == physics::VehicleKind::tracked ? "tracked" : "wheeled")
                      << " axles=" << tuning.axles << '\n';
        }
        if (mode) {
            std::vector<NetworkId> ids;
            for (const auto& [seat, _] : seats_) ids.push_back(seat);
            match_.emplace(mode->config, ids, mode->shield);
            if (mode->lineup) {
                sessionRevision_ = mode->lineup->sessionRevision;
                for (auto& [id, seat] : seats_) {
                    const auto& profile = mode->lineup->driver(map_, id);
                    seat.weapon = profile.weapon;
                    if (!match_->applyEffect(id, profile.equipment)) {
                        throw std::invalid_argument{"Cannot equip vehicle"};
                    }
                    std::cout << "lineup_seat=" << id << " role=" << profile.role()
                              << " speed=" << profile.tuning.maxSpeed << " power=" << seat.weapon.power << '\n';
                }
            }
            results_.emplace(resultDatabase);
            admission_ = mode->admission;
            matchId_ = admission_ ? admission_->matchId : server::newMatchId();
            contactOrder_ = server::contactOrder(matchId_);
            std::cout << "match_id=" << core::uuidString(matchId_) << std::endl;
        }
    }

    void run(const char* endpoint)
    {
        std::cout << "listening_udp=" << transport_.listen(parseEndpoint(endpoint))
                  << " test_session=1 seat=" << (match_ ? 0 : roster_.seat) << std::endl;
        constexpr auto interval = server::TickMonitor::interval;
        server::TickMonitor monitor;
        const auto* samples = std::getenv("KINETIK_TICK_SAMPLES");
        const bool detailed = samples && std::string_view{samples} == "1";
        Clock::duration work{}, output{}, sleeping{}, wakeLate{};
        auto next = Clock::now() + interval;
        auto report = Clock::now() + 1s;
        while (!stopping.test()) {
            const auto pumpStart = Clock::now();
            transport_.pump([this](Received packet) { receive(packet); });
            std::erase_if(peers_, [this](const auto& pair) { return !transport_.owns(pair.first); });
            sampleNetwork();
            const auto now = Clock::now();
            if (now >= drainedAt_) break;
            work += now - pumpStart;
            if (now - next > 3 * interval) {
                ++overruns_;
                next = now - 3 * interval;
            }
            while (now >= next) {
                const auto start = Clock::now();
                step();
                const auto end = Clock::now();
                work += end - start;
                monitor.sample(std::cout, work, physicsCost_);
                if (detailed) {
                    std::cout << "sample=" << world_.elapsed().count()
                              << " work_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(work).count()
                              << " physics_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(physicsCost_).count()
                              << " end_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(end.time_since_epoch()).count()
                              << " output_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(output).count()
                              << " sleep_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(sleeping).count()
                              << " wake_late_ns=" << std::chrono::duration_cast<std::chrono::nanoseconds>(wakeLate).count()
                              << " tx_bytes=" << transport_.diagnostics().sentBytes
                              << " snapshot_sends=" << snapshotSends_
                              << " segments=" << world_.segmentChanges().size() << '\n';
                    // This sample is written after end. Charge it and the
                    // monitor flush to the next interval between completions.
                    output = Clock::now() - end;
                    sleeping = wakeLate = {};
                }
                work = {};
                next += interval;
            }
            if (now >= report) {
                const auto before = detailed ? Clock::now() : Clock::time_point{};
                diagnostics();
                if (detailed) output += Clock::now() - before;
                report = now + 1s;
            }
            const auto wake = std::min(next, now + 2ms);
            const auto before = detailed ? Clock::now() : Clock::time_point{};
            std::this_thread::sleep_until(wake);
            if (detailed) {
                const auto after = Clock::now();
                sleeping += after - before;
                wakeLate += std::max(Clock::duration::zero(), after - std::max(wake, before));
            }
        }
        if (commit_.valid()) announceResult();
        monitor.flush(std::cout);
        diagnostics();
    }

private:
    const serialization::MapPackage& map_;
    serialization::Revision sessionRevision_{map_.revision};
    std::optional<game::Admission> admission_;
    Roster roster_;
    physics::SimulationWorld& world_;
    std::map<NetworkId, Seat> seats_;
    std::optional<game::TeamDeathmatch> match_;
    std::optional<server::ResultQueue> results_;
    core::Uuid matchId_{};
    std::minstd_rand contactOrder_;
    std::future<std::uint64_t> commit_;
    Clock::time_point drainedAt_{Clock::time_point::max()};
    Clock::duration physicsCost_{};
    Transport transport_;
    server::Peers peers_;
    std::uint64_t generation_{}, sequence_{}, rejected_{}, inputLimitDisconnects_{}, overruns_{};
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
                  << " input_limit_disconnects=" << inputLimitDisconnects_
                  << " tx_bytes=" << stats.sentBytes << " rx_bytes=" << stats.receivedBytes
                  << " peak_peer_tx_Bps=" << std::llround(peakPeerRate_)
                  << " peak_match_tx_Bps=" << std::llround(peakMatchRate_)
                  << " peak_reliable_bytes=" << peakReliableBytes_
                  << " peak_reliable_age_ms=" << std::chrono::duration_cast<std::chrono::milliseconds>(peakReliableAge_).count()
                  << " snapshot_bytes=" << snapshotBytes_ << " snapshot_sends=" << snapshotSends_
                  << " snapshots_over_1100=" << oversizedSnapshots_
                  << " dropped=" << stats.droppedUnreliable << " expired=" << stats.expiredConnections;
        for (const auto& [id, peer] : peers_) {
            if (peer.seat) {
                std::cout << " driver=" << peer.seat << " ack=" << peer.driver.queue.processed() << " duplicates=" << peer.driver.queue.duplicates()
                          << " gaps=" << peer.driver.queue.gaps() << " outside_window=" << peer.driver.queue.rejected();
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
        if (packet.bytes.size() > maxInputBytes) {
            return reject(id, "client payload too large");
        }
        const auto message = decode(packet.bytes);
        if (!message || reliable(*message) != packet.reliable) {
            return reject(id, "invalid packet");
        }
        if (it == peers_.end()) {
            const auto* hello = std::get_if<Hello>(&*message);
            if (!hello || hello->map != map_.mapId ||
                (admission_ && hello->seat ? !admission_->accepts(hello->seat, hello->revision)
                                           : hello->revision != sessionRevision_)) {
                return reject(id, "session or content mismatch");
            }
            if (hello->seat && (!seats_.contains(hello->seat) || std::ranges::any_of(peers_, [this, hello](const auto& pair) {
                    return pair.second.seat == hello->seat && transport_.owns(pair.first);
                }))) {
                return reject(id, "seat unavailable");
            }
            if (!hello->seat) {
                const auto observers = std::ranges::count_if(peers_, [this](const auto& pair) {
                    return !pair.second.seat && transport_.owns(pair.first);
                });
                if (static_cast<std::size_t>(observers) >= observerCapacity(seats_.size())) {
                    return reject(id, "observer capacity reached");
                }
            }
            const Welcome welcome{hello->seat, generation_, destructionState()};
            if (!transport_.send(id, encode(welcome), true)) {
                return reject(id, "cannot send initial state");
            }
            peers_.try_emplace(id, hello->seat);
            return;
        }
        auto& peer = it->second;
        if (peer.ready && std::holds_alternative<Leave>(*message)) {
            peers_.erase(it);
            transport_.close(id, "session left", false, CloseCode::sessionLeft);
            return;
        }
        if (!peer.ready && std::holds_alternative<Ready>(*message)) {
            peer.ready = true;
            transport_.authorize(id);
            return;
        }
        const auto* input = std::get_if<Input>(&*message);
        if (!peer.seat || !peer.ready || !input) {
            return reject(id, "unauthorized command");
        }
        if (!peer.admitInput(packet.receivedAt)) {
            ++inputLimitDisconnects_;
            return reject(id, "input limit");
        }
        peer.driver.queue.receive(*input, server::inputEpoch(match_ ? &*match_ : nullptr, peer.seat));
        if (match_ && !match_->active(peer.seat)) peer.driver.queue.neutralizePending();
    }

    ContactFeedback contact(NetworkId source, const core::Uuid& target)
    {
        if (match_) {
            const auto it = std::ranges::lower_bound(map_.entityIds, target);
            if (it != map_.entityIds.end() && *it == target) {
                const auto id = static_cast<NetworkId>(it - map_.entityIds.begin() + 1);
                if (seats_.contains(id)) {
                    return seats_.at(source).weapon.contact(*match_, source, id) ? ContactFeedback::hit : ContactFeedback::miss;
                }
            }
        }
        return world_.queueDamage(target, world::maxSegmentHealth) ? ContactFeedback::segment : ContactFeedback::miss;
    }

    static physics::QueryBox seatBox(const serialization::StaticBox& shape, const auto& scene, auto entity)
    {
        const auto pose = scene.localTransform(entity).value().value();
        return {pose.position, shape.halfExtents, pose.rotation};
    }

    ContactFeedback interact(NetworkId id, Seat& seat, const physics::VehicleControl& control)
    {
        const auto& shape = seat.shape;
        const auto& scene = world_.world();
        const auto entity = scene.find(shape.id).value();
        const auto box = seatBox(shape, scene, entity);
        const physics::QueryFilter obstacles{true, true, true, shape.id};
        if (match_) {
            // Resolve the pulse against the last completed authoritative pose.
            // A miss costs the same cooldown as a hit.
            seat.nextInteraction = world_.elapsed() + seat.weapon.cooldown;
            const auto yaw = world_.vehicleState(shape.id).value().turretYaw;
            const auto travel = game::Pulse::displacement(scene.worldMatrix(entity).value(), yaw, seat.weapon.reach);
            for (std::size_t i = 0; i < travel.size(); ++i) {
                if (!validCoordinate(double{box.center[i]} + travel[i])) return ContactFeedback::miss;
            }
            const auto hit = world_.raycast(box.center, travel, obstacles);
            return hit ? contact(id, hit->entity) : ContactFeedback::miss;
        }
        // Free driving still uses a short bumper sweep in the direction of travel.
        const float reach = control.throttle < 0 ? -0.25f : 0.25f;
        std::array<float, 3> travel{reach, 0, 0};
        if (seat.tuning) {
            const auto matrix = scene.worldMatrix(entity).value();
            const auto scale = std::hypot(matrix[8], matrix[9], matrix[10]);
            for (std::size_t i = 0; i < 3; ++i) {
                travel[i] = static_cast<float>(-reach * matrix[8 + i] / scale);
            }
        }
        bool inside = true;
        for (std::size_t i = 0; i < travel.size(); ++i) {
            inside &= validCoordinate(double{box.center[i]} + travel[i]);
        }
        auto outcome = ContactFeedback::miss;
        if (inside) {
            if (const auto nearby = world_.castBox(box, travel, obstacles)) {
                outcome = contact(id, nearby->entity);
            }
        }
        if (outcome != ContactFeedback::miss) {
            seat.nextInteraction = world_.elapsed() + core::SimulationTicks{15};
        }
        return outcome;
    }

    void driveKinematic(const Seat& seat, const physics::VehicleControl& control)
    {
        const auto& shape = seat.shape;
        const auto& scene = world_.world();
        const auto entity = scene.find(shape.id).value();
        const auto box = seatBox(shape, scene, entity);
        const physics::QueryFilter obstacles{true, true, true, shape.id};
        float speed = control.throttle * driveSpeedMps;
        const float distance = speed * core::simulationStepSeconds;
        if (std::abs(distance) < 0.000001f ||
            !validCoordinate(double{box.center[0]} + distance) ||
            world_.castBox(box, {distance, 0, 0}, obstacles)) {
            speed = 0;
        }
        if (!world_.setKinematicVelocity(shape.id, {speed, 0, 0})) {
            throw std::runtime_error{"Unable to move the session body"};
        }
    }

    void announceResult()
    {
        const auto tick = commit_.get();
        // Registered instances stop after drivers have had time to observe
        // the durable result. Free test sessions keep accepting observers.
        if (admission_) drainedAt_ = Clock::now() + 12s;
        const auto [first, second] = match_->scores();
        std::cout << "match_finished_tick=" << tick << " scores=" << first << ',' << second
                  << " remaining_ticks=" << match_->remaining().count() << std::endl;
    }

    void step()
    {
        if (match_ && match_->phase() == game::Phase::waiting) {
            const auto ready = std::ranges::count_if(peers_, [](const auto& pair) {
                return pair.second.ready && pair.second.seat != 0;
            });
            if (static_cast<std::size_t>(ready) == seats_.size()) {
                match_->start();
                std::cout << "match_started_tick=" << world_.elapsed().count() << std::endl;
            }
        }
        const bool playing = match_ && match_->phase() == game::Phase::playing;
        std::array<server::SeatCommand, maxActors> pending{};
        std::size_t count{};
        for (const auto& [id, seat] : seats_) {
            pending.at(count++) = {id, server::driverFor(peers_, id)};
        }
        auto commands = std::span{pending}.first(count);
        server::resolveControls(commands, match_ ? &*match_ : nullptr, contactOrder_, [&](NetworkId id, auto& driver, const auto& control) {
            auto& seat = seats_.at(id);
            if (world_.elapsed() < seat.nextInteraction) return;
            const auto outcome = interact(id, seat, control);
            if (match_) {
                driver.feedback = outcome;
                driver.feedbackUntil = world_.elapsed() + core::SimulationTicks{30};
            }
        });
        for (const auto& [id, input, control] : commands) {
            const auto& seat = seats_.at(id);
            if (!seat.tuning) {
                driveKinematic(seat, control);
            } else if (!world_.controlVehicle(seat.shape.id, control)) {
                throw std::runtime_error{"Unable to drive the assigned chassis"};
            }
        }
        const auto physicsStart = Clock::now();
        world_.step();
        physicsCost_ = Clock::now() - physicsStart;
        if (playing) {
            match_->advance([&](NetworkId id) {
                auto& seat = seats_.at(id);
                if (!world_.respawnVehicle(seat.shape.id)) return false;
                seat.nextInteraction = world_.elapsed();
                return true;
            });
            if (match_->phase() == game::Phase::finished) {
                // Transfer sole ownership of the database and a frozen result. A slow
                // sync must not stall transport pumping or batch up incoming commands.
                server::MatchResult result{matchId_, map_.mapId, map_.revision, world_.elapsed().count(),
                    match_->config(), match_->remaining(), match_->scores(), match_->players()};
                commit_ = std::async(std::launch::async, [queue = std::move(*results_), result = std::move(result)]() mutable {
                    static_cast<void>(queue.enqueue(result));
                    return result.finishTick;
                });
                results_.reset();
            }
        }
        if (!world_.segmentChanges().empty()) {
            const auto payload = encode(Destruction{++generation_, destructionState()});
            server::broadcastDestruction(peers_, transport_, payload);
            std::cout << "destruction_tick=" << world_.elapsed().count() << " generation=" << generation_ << std::endl;
        }
        if (commit_.valid()) {
            if (commit_.wait_for(0ms) != std::future_status::ready) return;
            announceResult();
        }
        if (world_.elapsed().count() % 3 || peers_.empty()) {
            return;
        }
        Snapshot snapshot{++sequence_, world_.elapsed().count(), 0, generation_, {}};
        if (match_) {
            const auto phase = match_->phase() == game::Phase::waiting ? MatchPhase::waiting :
                match_->phase() == game::Phase::playing ? MatchPhase::playing : MatchPhase::finished;
            snapshot.match = Match{phase, static_cast<std::uint32_t>(match_->remaining().count()),
                                   match_->scoreLimit(), match_->scores()};
        }
        const auto& scene = world_.world();
        const auto bodies = world_.bodies();
        for (const auto id : roster_.actors) {
            const auto& uuid = map_.entityIds[id - 1];
            const auto pose = scene.localTransform(scene.find(uuid).value()).value().value();
            const auto body = std::ranges::lower_bound(bodies, uuid, {}, &physics::BodyState::id);
            if (body == bodies.end() || body->id != uuid) {
                throw std::runtime_error{"Replicated body missing from simulation"};
            }
            Actor actor{id, pose.position, pose.rotation, body->velocityMps};
            if (const auto seat = seats_.find(id); seat != seats_.end() && seat->second.tuning) {
                if (match_) {
                    const auto& player = match_->players().at(id);
                    actor.participant = Participant{player.team, player.health,
                        static_cast<std::uint32_t>(player.respawnIn.count()), player.life};
                }
                const auto& tuning = *seat->second.tuning;
                const auto state = world_.vehicleState(uuid).value();
                actor.vehicle = VehiclePose{tuning.kind, tuning.kind == physics::VehicleKind::tracked ? 0U : tuning.axles,
                    state.steering, state.turretYaw, state.wheelAngle, state.rightWheelAngle, state.suspensionCompression};
            }
            snapshot.actors.push_back(actor);
        }
        for (const auto& [id, peer] : peers_) {
            if (peer.ready) {
                snapshot.processed = peer.driver.queue.processed();
                if (snapshot.match) {
                    // The snapshot is reused across recipients. Never inherit another driver's cue.
                    const bool active = peer.seat && match_->active(peer.seat);
                    snapshot.match->shielded = active && (match_->shielded(peer.seat) ||
                        match_->hasEffect(peer.seat, game::guardSource));
                    snapshot.match->equipped = active && match_->hasEffect(peer.seat, game::equipmentSource);
                    snapshot.match->feedback = active && world_.elapsed() <= peer.driver.feedbackUntil
                        ? peer.driver.feedback : ContactFeedback::none;
                }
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
           const serialization::CollisionAsset& collision, physics::SimulationWorld& simulation,
           const VehicleAssignments& vehicles, std::optional<MatchRules> mode,
           const std::filesystem::path& resultDatabase)
{
    std::signal(SIGINT, stop);
    std::signal(SIGTERM, stop);
    Session{map, collision, simulation, vehicles, mode, resultDatabase}.run(endpoint);
}
