#include <kinetik/network/client.hpp>
#include <kinetik/network/replication.hpp>
#include <kinetik/network/transport.hpp>

#include <algorithm>
#include <format>
#include <stdexcept>
#include <thread>
#include <utility>

namespace kinetik::network {
namespace {

using Clock = core::MonotonicClock;
using namespace std::chrono_literals;
constexpr auto inputInterval = std::chrono::duration_cast<Clock::duration>(core::simulationStep);
using FrameTicks = std::chrono::duration<double, core::SimulationTicks::period>;

} // namespace

struct Client::Impl {
    const serialization::MapPackage& map;
    Roster roster;
    NetworkId controlled;
    serialization::Revision sessionRevision;
    Presentation presentation;
    Transport transport;
    Connection connection;
    bool sentHello{};
    std::optional<serialization::DestructionState> state;
    std::uint64_t generation{};
    Snapshot latest;
    PlaybackClock playback;
    double playbackTick{};
    Clock::time_point receivedAt = Clock::now();
    Clock::time_point frameAt = receivedAt;
    Clock::time_point predictionAt = receivedAt;
    Clock::time_point nextInput{};
    Input history;
    bool pressed{};
    std::uint64_t discarded{};

    Impl(const serialization::MapPackage& source, const char* endpoint, NetworkId seat, SessionContent content)
        : map{source}, roster{source}, controlled{seat}, sessionRevision{content.revision.value_or(source.revision)},
          presentation{controlled, content.maxSpeed}
    {
        if (map.target != serialization::MapTarget::client || (controlled && !std::ranges::binary_search(roster.actors, controlled))) {
            throw std::invalid_argument{"Expected a client package and an existing moving seat"};
        }
        connection = transport.connect(parseEndpoint(endpoint));
    }

    void send(const Message& message)
    {
        const bool critical = reliable(message);
        if (!transport.send(connection, encode(message), critical) && critical) {
            throw std::runtime_error{"Cannot queue session handshake"};
        }
    }

    void receive(Received packet)
    {
        auto decoded = decode(packet.bytes);
        if (!decoded || reliable(*decoded) != packet.reliable || !sentHello) {
            throw std::runtime_error{"Invalid server packet"};
        }
        if (!state) {
            const auto* welcome = std::get_if<Welcome>(&*decoded);
            if (!welcome || welcome->controlled != controlled) {
                throw std::runtime_error{"Server did not confirm the requested seat"};
            }
            state = serialization::decodeDestructionState(welcome->destruction, map);
            generation = welcome->generation;
            send(Ready{});
            return;
        }
        if (const auto* event = std::get_if<Destruction>(&*decoded)) {
            auto next = serialization::decodeDestructionState(event->state, map);
            if (event->generation != generation + 1 || next.tick <= state->tick ||
                next.tick.count() <= latest.tick || next.segments == state->segments) {
                throw std::runtime_error{"Invalid destruction sequence"};
            }
            for (std::size_t i = 0; i < next.segments.size(); ++i) {
                if (next.segments[i].health > state->segments[i].health) {
                    throw std::runtime_error{"Server restored a segment without a new session"};
                }
            }
            state = std::move(next);
            generation = event->generation;
            return;
        }
        auto* snapshot = std::get_if<Snapshot>(&*decoded);
        if (!snapshot || !roster.matches(*snapshot)) {
            throw std::runtime_error{"Unexpected server message or network ID"};
        }
        // Unreliable snapshots can overtake reliable map changes.
        if (snapshot->generation != generation || snapshot->tick < state->tick.count() ||
            !presentation.accept(*snapshot)) {
            ++discarded;
            return;
        }
        receivedAt = Clock::now();
        if (!latest.sequence) {
            nextInput = receivedAt;
        }
        latest = std::move(*snapshot);
    }

    void update(physics::VehicleControl control)
    {
        if (!physics::validControl(control)) {
            throw std::invalid_argument{"Invalid vehicle control"};
        }
        const auto before = presentation.inputEpoch();
        transport.pump([this](Received packet) { receive(packet); });
        const auto now = Clock::now();
        if (!transport.owns(connection) || now - receivedAt > 8s) {
            throw std::runtime_error{"Disconnected or server snapshot deadline exceeded"};
        }
        if (!sentHello && transport.connected(connection)) {
            send(Hello{map.mapId, sessionRevision, controlled});
            sentHello = true;
        }
        if (!latest.sequence) {
            return;
        }
        playbackTick = playback.advance(latest.tick, FrameTicks{now - frameAt}.count(),
                                        FrameTicks{now - receivedAt}.count());
        frameAt = now;
        if (!controlled) {
            return;
        }
        const auto epoch = presentation.inputEpoch();
        // This frame's edge was sampled before pumping the network.
        if (before != epoch) {
            pressed = false;
            control = {};
        }
        pressed |= control.interact;
        // Bound catch-up after a stalled frame. Keep sending history even when
        // prediction is full so packet loss cannot deadlock acknowledgement.
        nextInput = std::max(nextInput, now - 3 * inputInterval);
        if (now < nextInput) {
            return;
        }
        while (now >= nextInput) {
            nextInput += inputInterval;
            if (presentation.pendingCount() == inputWindow) {
                nextInput = now + inputInterval;
                break;
            }
            auto& recent = history.commands;
            control.interact = pressed;
            const Command command{recent.empty() ? 1U : recent.back().sequence + 1U, control, epoch};
            if (!presentation.predict(command)) {
                throw std::runtime_error{"Input sequence exhausted"};
            }
            // Resending a full input window must not replay the last visual step.
            predictionAt = nextInput - inputInterval;
            pressed = false;
            if (recent.size() == recentInputs) {
                recent.erase(recent.begin());
            }
            recent.push_back(command);
        }
        send(history);
    }
};

Client::Client(const serialization::MapPackage& map, const char* endpoint, NetworkId seat, SessionContent content)
    : impl_{std::make_unique<Impl>(map, endpoint, seat, content)} {}
Client::~Client() = default;
void Client::update(physics::VehicleControl control) { impl_->update(control); }
bool Client::leave()
{
    if (!ready()) {
        impl_->transport.close(impl_->connection, "cancelled");
        return true;
    }
    impl_->send(Leave{});
    const auto deadline = Clock::now() + 2s;
    while (impl_->transport.owns(impl_->connection) && Clock::now() < deadline) {
        impl_->transport.pump([](Received) {});
        std::this_thread::sleep_for(2ms);
    }
    impl_->transport.close(impl_->connection, "left");
    const auto& close = impl_->transport.diagnostics().lastPeerClose;
    return close && close->connection == impl_->connection && close->code == static_cast<int>(CloseCode::sessionLeft);
}
bool Client::ready() const noexcept { return impl_->latest.sequence != 0; }
bool Client::destroyed(const core::Uuid& id) const noexcept { return impl_->state && impl_->state->destroyed(id); }
std::uint64_t Client::generation() const noexcept { return impl_->generation; }
const Snapshot& Client::latest() const noexcept { return impl_->latest; }
float Client::correctionP95() const { return impl_->presentation.correctionP95(); }

const Snapshot& Client::displaySnapshot() const
{
    return impl_->presentation.displaySnapshot(impl_->playbackTick);
}

std::vector<Actor> Client::sample() const
{
    const double elapsed = FrameTicks{impl_->frameAt - impl_->predictionAt}.count();
    return impl_->presentation.sample(impl_->playbackTick, static_cast<float>(std::clamp(elapsed, 0.0, 1.0)));
}

std::string Client::diagnostics() const
{
    const auto stats = impl_->transport.stats(impl_->connection);
    const auto& totals = impl_->transport.diagnostics();
    return std::format("tick={} snapshot={} ack={} generation={} ping_ms={} pending={} discarded={} "
                       "corrections={} correction_p95_m={:.4f} sent_bytes={} received_bytes={}",
                       latest().tick, latest().sequence, latest().processed, generation(), stats ? stats->pingMs : -1,
                       impl_->presentation.pendingCount(), impl_->discarded, impl_->presentation.correctionCount(),
                       impl_->presentation.correctionP95(), totals.sentBytes, totals.receivedBytes);
}

} // namespace kinetik::network
