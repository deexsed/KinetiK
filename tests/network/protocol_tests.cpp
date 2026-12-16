#include <kinetik/network/endpoint_argument.hpp>
#include <kinetik/network/protocol.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

using namespace kinetik::network;
using namespace kinetik::serialization;
using Bytes = std::vector<std::byte>;

void require(bool condition, const char* error)
{
    if (!condition) {
        throw std::runtime_error{error};
    }
}

void invalid(const Message& message)
{
    try {
        static_cast<void>(encode(message));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"Encoded an invalid message"};
}

Bytes check(const Message& message, bool ordered)
{
    require(reliable(message) == ordered, "Wrong delivery policy");
    auto wire = encode(message);
    const auto decoded = decode(wire);
    require(decoded && *decoded == message && encode(*decoded) == wire, "Message roundtrip changed fields");
    for (std::size_t n = 0; n < wire.size(); ++n) {
        require(!decode(std::span{wire}.first(n)), "Accepted a truncated message");
    }
    wire.push_back(std::byte{});
    require(!decode(wire), "Accepted trailing data");
    wire.pop_back();
    return wire;
}

void badByte(Bytes wire, std::size_t offset, unsigned char value)
{
    wire.at(offset) = std::byte{value};
    require(!decode(wire), "Accepted an invalid field");
}

void badFloat(Bytes wire, std::size_t offset, float value)
{
    const auto bits = std::bit_cast<std::uint32_t>(value);
    for (unsigned i = 0; i < 4; ++i) {
        wire.at(offset + i) = static_cast<std::byte>((bits >> (8 * i)) & 255u);
    }
    require(!decode(wire), "Accepted an invalid float");
}

void endpointArguments()
{
    using Native = std::filesystem::path::string_type;
    require(asciiArgument(std::filesystem::path{"[::1]:27015"}.native()) == "[::1]:27015",
            "Native endpoint lost an IPv6 delimiter");
    for (const auto& value : {std::filesystem::path{u8"адрес"}.native(), Native(1, 0)}) {
        try {
            static_cast<void>(asciiArgument(value));
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error{"Converted non-ASCII or embedded NUL in an endpoint"};
    }
}

void handshake()
{
    Hello hello{{std::byte{1}}, {std::byte{2}}, 257};
    const auto wire = check(hello, true);
    require(wire.size() == 58 && wire[6] == std::byte{1} && wire[22] == std::byte{2} && wire[54] == std::byte{1} && wire[55] == std::byte{1},
            "Hello changed UUID, revision or role offsets");
    badByte(wire, 0, 0);
    badByte(wire, 4, 4);
    badByte(wire, 4, 5);
    badByte(wire, 4, 6);
    badByte(wire, 4, 7);
    badByte(wire, 4, 0xf7);
    badByte(wire, 4, maxActors == 32 ? 8 : 0xf8); // No mixed stress/production sessions.
    badByte(wire, 5, 255);
    badByte(wire, 6, 0);
    badByte(wire, 22, 0);
    badByte(wire, 55, 17);
    invalid(Hello{{}, hello.revision, 1});
    invalid(Hello{hello.map, {}, 0});
    check(Ready{}, true);
    check(Leave{}, true);
    require(!decode(Bytes(maxMessageBytes + 1)), "Accepted an oversized message");
}

void inputs()
{
    const auto wire = check(Input{{{1, {-0.5F, 1, 0, 0, true}, 1'000}, {2, {1.0F, 0, 0.5F, -1}, 0}}}, false);
    constexpr unsigned char expected[]{
        'K', 'N', 'E', 'T', maxActors == 32 ? 0xf8 : 8, 4, 2,
        1, 0, 0, 0, 0, 0, 0, 0xbf, 0, 0, 0x80, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0, 0xd1, 0x07,
        2, 0, 0, 0, 0, 0, 0x80, 0x3f, 0, 0, 0, 0, 0, 0, 0, 0x3f, 0, 0, 0x80, 0xbf, 0, 0};
    require(std::ranges::equal(wire, std::as_bytes(std::span{expected})), "Nonportable input encoding");
    badByte(wire, 6, 0);
    badByte(wire, 6, 9);
    badByte(wire, 7, 0);
    badByte(wire, 27, 0xd3); // Epoch 1001, interact set.
    badByte(wire, 28, 0x80); // Epoch outside range due to high bits.
    badFloat(wire, 15, -1.01f);
    badFloat(wire, 19, -0.1f);
    badFloat(wire, 23, std::numeric_limits<float>::infinity());
    badByte(wire, 29, 1);
    badByte(wire, 29, 3);
    badFloat(wire, 11, std::numeric_limits<float>::quiet_NaN());
    badFloat(wire, 11, std::numeric_limits<float>::infinity());
    badFloat(wire, 11, -1.001F);
    badFloat(wire, 33, 1.001F);
    badFloat(wire, 37, -1.001F);
    badFloat(wire, 41, 1.001F);
    badFloat(wire, 45, -1.001F);
    invalid(Input{});
    invalid(Input{{{0, {0}}}});
    invalid(Input{{{1, {2}}}});
    invalid(Input{{{1, {}, 1'001}}});
    const auto firstLife = check(Input{{{1, {}, 1}}}, false);
    require(firstLife[27] == std::byte{2} && firstLife[28] == std::byte{}, "First input life tag changed");
    invalid(Input{{{1, {0}}, {3, {0}}}});
    constexpr auto last = std::numeric_limits<std::uint32_t>::max();
    invalid(Input{{{last, {0}}, {0, {0}}}});
    Input full;
    for (std::uint32_t i = 0; i < recentInputs; ++i) {
        full.commands.push_back({last - static_cast<std::uint32_t>(recentInputs - 1) + i, {.throttle = -1.0F, .interact = true}});
    }
    require(check(full, false).size() == maxInputBytes && maxInputBytes == 183, "Full input packet size changed");
    full.commands.push_back({1, {0}});
    invalid(full);
}

void snapshots()
{
    Snapshot frame{1, 0x0102030405060708ULL, 42, 0x123456789ULL, {{1}, {2}}};
    const auto wire = check(frame, false);
    require(wire[14] == std::byte{8} && wire[21] == std::byte{1} && wire[22] == std::byte{42} &&
            wire[26] == std::byte{0x89} && wire[30] == std::byte{1}, "Snapshot integer order changed");
    badByte(wire, 6, 0);
    badByte(wire, 34, 17);
    badByte(wire, 35, 0);
    badByte(wire, 36, 17);
    badByte(wire, 70, 1);
    badByte(wire, 69, 5);
    badByte(wire, 35, 3);
    badFloat(wire, 37, 100'001.0F);
    badFloat(wire, 41, std::numeric_limits<float>::quiet_NaN());
    badByte(wire, 56, 0);
    badByte(wire, 50, 0x80);
    badFloat(wire, 61, 501);
    badFloat(wire, 65, std::numeric_limits<float>::quiet_NaN());
    invalid(Snapshot{});
    frame.actors.clear();
    check(frame, false);
    for (NetworkId id = 1; id <= maxActors; ++id) {
        frame.actors.push_back(Actor{id, {-100'000, 0, 100'000}, {0, 1, 0, 0}, {300, 0, -400}});
    }
    frame.actors.back().id = 4096;
    require(check(frame, false).size() == 35 + maxActors * 35, "Full snapshot size changed");
    for (auto& actor : frame.actors) {
        actor.vehicle = VehiclePose{kinetik::physics::VehicleKind::wheeled, 4, -1, 0.5f, -3, 3, 0.75f};
    }
    frame.actors.front().vehicle = VehiclePose{kinetik::physics::VehicleKind::tracked};
    const auto fleet = check(frame, false);
    require(fleet.size() == 35 + maxActors * 45, "Full vehicle snapshot changed size");
    badByte(fleet, 69, 0);
    badByte(fleet, 69, 5);
    badByte(fleet, 69, 9); // Team and life bits are absent outside a match.
    badByte(fleet, 73, 0x7f);
    badByte(fleet, 79, 0xff);
    frame.actors.back().id = 4097;
    invalid(frame);
    frame.actors.back().id = maxActors;
    frame.actors.push_back(Actor{maxActors + 1});
    invalid(frame);
    frame.actors = {{1}, {1}};
    invalid(frame);
    frame.actors = {{1, {}, {}}};
    invalid(frame);
}

void compactPoses()
{
    constexpr float pi = std::numbers::pi_v<float>;
    Snapshot frame{1, 2, 0, 0, {{1, {2.125f,-99.25f,99999.f}, {}, {0.125f,-0.5f,400.f}}}};
    auto& source = frame.actors.front();
    for (int i=-16384; i<=16384; ++i) {
        const float t = static_cast<float>(i) / 16384;
        const float angle = t*pi;
        const auto c = std::cos(angle), s = std::sin(angle);
        // A full turn with changing axis and both quaternion signs.
        source.rotation = {s*c, s*s*c, s*s*s, c};
        source.vehicle = VehiclePose{kinetik::physics::VehicleKind::wheeled, 4,
                                     t, angle, -angle, angle/2, std::abs(t)};
        const auto decoded = decode(encode(frame));
        require(decoded && std::holds_alternative<Snapshot>(*decoded), "Rejected a legal compact pose");
        const auto& actor = std::get<Snapshot>(*decoded).actors.front();
        require(actor.position == source.position && actor.velocity == source.velocity && actor.vehicle &&
                validActor(actor), "Compact encoding changed motion or produced an invalid pose");
        double errorSquared = 0;
        for (std::size_t k=0; k<4; ++k) {
            const double difference = actor.rotation[k] - source.rotation[k];
            errorSquared += difference*difference;
        }
        require(errorSquared <= 3.2e-5 * 3.2e-5, "Quaternion error outside quantization budget");
        const auto& pose = *actor.vehicle;
        constexpr float bound = 0.0000505f;
        require(std::abs(pose.steering-t) <= bound && std::abs(pose.turretYaw-angle) <= bound &&
                std::abs(pose.wheelAngle+angle) <= bound && std::abs(pose.rightWheelAngle-angle/2) <= bound &&
                std::abs(pose.suspensionCompression-std::abs(t)) <= bound, "Vehicle pose outside quantization budget");
    }
    const auto packet = encode(frame);
    badByte(packet, 72, 0xb9); // 31417 exceeds the largest encoded yaw.
    badByte(packet, 74, 0x47); // -31417
    badByte(packet, 70, 0x11); // 10001 exceeds full steering.
    badByte(packet, 78, 0x11); // 10001 exceeds full compression.

    // Exercise every signed code in each domain, including reserved values.
    // Keep the three other quaternion components zero when changing W.
    source.rotation = {0,0,0,1};
    auto wire = encode(frame);
    const auto field = [&](std::size_t offset, int value, bool valid) {
        const auto low = wire[offset], high = wire[offset+1];
        const auto bits = static_cast<std::uint16_t>(value);
        wire[offset] = static_cast<std::byte>(bits & 255);
        wire[offset+1] = static_cast<std::byte>(bits >> 8);
        const auto decoded = decode(wire);
        require(decoded.has_value() == valid, "Invalid compact field domain");
        if (decoded && offset != 55) require(encode(*decoded)==wire, "Noncanonical pose code");
        wire[offset] = low;
        wire[offset+1] = high;
    };
    for (int code=-32768; code<=32767; ++code) {
        field(55, code, std::abs(code)>=32766 && std::abs(code)<=32767);
        field(70, code, std::abs(code)<=10000);
        field(72, code, std::abs(code)<=31416);
        field(78, code, code>=0 && code<=10000);
    }
}

void matchSnapshots()
{
    const VehiclePose vehicle{kinetik::physics::VehicleKind::tracked};
    Snapshot frame{1, 2, 0, 0, {{.id = 1, .vehicle = vehicle, .participant = Participant{0, 100, 0}},
                                {.id = 2, .vehicle = vehicle, .participant = Participant{1, 100, 0}}, {.id = 3}},
                   Match{MatchPhase::waiting, 216'000, 1'000, {0, 0}}};
    const auto waiting = check(frame, false);
    require(waiting[34] == std::byte{0x43} && waiting[35] == std::byte{0xC0} && waiting[36] == std::byte{0x4B} &&
            waiting[37] == std::byte{0x03} && waiting[38] == std::byte{0xE8} && waiting[39] == std::byte{0x03},
            "Incorrect match header layout");
    badByte(waiting, 37, 0x43); // Waiting has no contact feedback.
    badByte(waiting, 37, 0x07);
    badByte(waiting, 37, 0x0B);
    badByte(waiting, 40, 1); // Waiting scores must be zero.
    badByte(waiting, 90, 101); // Waiting vehicles must be healthy.
    badByte(waiting, 126, 1); // A match requires both teams.
    badByte(waiting, 126, 8); // Reserved zero layout combined with a team bit.
    badByte(waiting, 126, 13); // Unknown base vehicle layout combined with a team bit.

    const auto rejects = [&](const auto& change) {
        auto changed = frame;
        change(changed);
        invalid(changed);
    };
    rejects([](auto& value) { value.match.reset(); });
    rejects([](auto& value) { value.match->phase = static_cast<MatchPhase>(3); });
    rejects([](auto& value) { value.match->scoreLimit = 0; });
    rejects([](auto& value) { value.match->scoreLimit = 1'001; });
    rejects([](auto& value) { value.match->remainingTicks = 59; });
    rejects([](auto& value) { value.match->remainingTicks = 216'001; });
    rejects([](auto& value) { value.match->feedback = ContactFeedback::miss; });
    rejects([](auto& value) { value.match->shielded = true; });
    rejects([](auto& value) { value.match->equipped = true; });
    rejects([](auto& value) { value.actors[0].participant.reset(); });
    rejects([](auto& value) { value.actors[0].vehicle.reset(); });
    rejects([](auto& value) { value.actors[0].participant->team = 2; });
    rejects([](auto& value) { value.actors[0].participant->health = 99; });
    rejects([](auto& value) { value.actors[0].participant->respawnTicks = 1; });
    frame.match->remainingTicks = 60;
    check(frame, false);

    frame.match = Match{MatchPhase::playing, 1, 3, {0, 2}};
    frame.actors[0].participant = Participant{0, 0, 36'000, 1};
    frame.actors[1].participant->health = 1;
    const auto playing = check(frame, false);
    require(playing[89] == std::byte{1} && playing[90] == std::byte{0x04} && playing[91] == std::byte{0x8D},
            "Destroyed participant timer has incorrect layout");
    badByte(playing, 90, 0x05); // Respawn timer exceeds the allowed range.
    badByte(playing, 138, 0); // Zero status has no representation.
    badByte(playing, 35, 0); // A playing match cannot have expired time.
    badByte(playing, 4, 5); // KNET 5 does not carry contact feedback.
    badByte(playing, 4, 6); // KNET 6 does not carry active effect flags.
    for (const auto reserved : {0x10, 0x20}) {
        badByte(playing, 37, static_cast<unsigned char>(0x80 | reserved));
    }
    auto feedbackFrame = frame;
    feedbackFrame.match->remainingTicks = 216'000;
    for (const auto feedback : {ContactFeedback::none, ContactFeedback::miss, ContactFeedback::hit, ContactFeedback::segment}) {
        feedbackFrame.match->feedback = feedback;
        for (unsigned flags = 0; flags < 4; ++flags) {
            feedbackFrame.match->shielded = (flags & 1u) != 0;
            feedbackFrame.match->equipped = (flags & 2u) != 0;
            const auto packed = check(feedbackFrame, false);
            const auto highByte = static_cast<std::byte>(0x03u | (flags << 2) | (static_cast<unsigned>(feedback) << 6));
            require(packed[35] == std::byte{0xC0} && packed[36] == std::byte{0x4B} && packed[37] == highByte,
                    "Private effects or contact feedback changed the clock layout");
        }
    }
    rejects([](auto& value) { value.match->feedback = static_cast<ContactFeedback>(4); });
    rejects([](auto& value) { value.actors[0].participant->respawnTicks = 0; });
    rejects([](auto& value) { value.actors[0].participant->respawnTicks = 36'001; });
    rejects([](auto& value) { value.actors[0].participant->life = 2; });
    rejects([](auto& value) { value.match->scores[1] = 0; });
    rejects([](auto& value) { value.match->scores[0] = value.match->scoreLimit; });
    rejects([](auto& value) { value.match->phase = MatchPhase::finished; });

    frame.match->phase = MatchPhase::finished;
    frame.match->scores[1] = 3;
    frame.actors[0].participant->life = 2;
    const auto finished = check(frame, false);
    badByte(finished, 35, 0); // A score-limit win stops the clock before its last decrement.
    rejects([](auto& value) { value.match->remainingTicks = 0; });
    badByte(finished, 37, 0x80); // Finished has no contact feedback.
    badByte(finished, 37, 0x04);
    badByte(finished, 37, 0x08);
    rejects([](auto& value) { value.match->feedback = ContactFeedback::hit; });
    rejects([](auto& value) {
        value.actors[0].participant = Participant{0, 100, 0, 3}; // Respawns cannot reach the score limit.
    });
    rejects([](auto& value) { value.match->scores[0] = value.match->scoreLimit; });
    rejects([](auto& value) { value.match->scores[1] = value.match->scoreLimit + 1; });
    frame.match->remainingTicks = 0;
    frame.match->scores[1] = 2;
    frame.actors[0].participant->life = 1;
    check(frame, false);

    auto longMatch = frame;
    longMatch.match = Match{MatchPhase::finished, 1, 1'000, {1'000, 0}};
    longMatch.actors[0].participant = Participant{0, 100, 0, 0};
    longMatch.actors[1].participant = Participant{1, 0, 1, 999};
    const auto packedLife = check(longMatch, false);
    require(packedLife[126] == std::byte{0x39} && packedLife[137] == std::byte{0xE7} &&
            packedLife[138] == std::byte{101} && packedLife[139] == std::byte{}, "Incorrect packed life or minimum respawn status");
    // Exercise every possible byte at each of the packed field boundaries.
    // Accepted mutations must have a unique representation on the wire.
    for (const auto offset : {126, 137, 138, 139}) {
        auto mutated = packedLife;
        for (unsigned value = 0; value < 256; ++value) {
            mutated[offset] = static_cast<std::byte>(value);
            if (const auto decoded = decode(mutated)) {
                require(encode(*decoded) == mutated, "Noncanonical participant field accepted");
            }
        }
    }
    badByte(packedLife, 137, 0xE8); // Life 1000 exceeds the protocol maximum.
    badByte(packedLife, 137, 0xE6); // Deaths no longer add up to the opponent score.
    longMatch.actors[1].participant->life = 1'000;
    invalid(longMatch);

    frame.actors.clear();
    frame.match = Match{MatchPhase::finished, 0, 1'000, {maxActors / 2, maxActors / 2}};
    for (NetworkId id = 1; id <= maxActors; ++id) {
        frame.actors.push_back({.id = id, .vehicle = vehicle,
                               .participant = Participant{static_cast<std::uint8_t>(id % 2), 0, 36'000}});
    }
    constexpr auto snapshotBytes = maxActors == 32 ? 1580 : 812;
    require(check(frame, false).size() == snapshotBytes, "Maximum match snapshot exceeded the datagram budget");
    frame.match->phase = MatchPhase::playing;
    frame.match->remainingTicks = 216'000;
    frame.match->feedback = ContactFeedback::segment;
    frame.match->shielded = true;
    frame.match->equipped = true;
    require(check(frame, false).size() == snapshotBytes, "Private status exceeded the datagram budget");
}

void destruction()
{
    // The network layer owns the envelope. KDST contents are validated by the session.
    const Bytes data(minDestructionStateBytes, std::byte{0x42});
    const auto welcome = check(Welcome{0, 0, data}, true);
    badByte(welcome, 7, 17);
    badByte(welcome, 18, 99);
    badByte(welcome, 18, 101);
    badByte(welcome, 21, 255);
    invalid(Welcome{4097, 0, data});
    invalid(Welcome{1, 0, Bytes(minDestructionStateBytes - 1)});
    const auto events = check(Destruction{1, data}, true);
    badByte(events, 6, 0);
    badByte(events, 14, 0);
    invalid(Destruction{0, data});
    invalid(Destruction{1, Bytes(maxDestructionStateBytes + 1)});
    const auto full = check(Welcome{4096, 0xff11223344556677ULL, Bytes(maxDestructionStateBytes)}, true);
    require(full.size() == maxMessageBytes, "Maximum KDST does not fit the transport envelope");
}

} // namespace

int main() try
{
    endpointArguments();
    handshake();
    inputs();
    snapshots();
    compactPoses();
    matchSnapshots();
    destruction();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
