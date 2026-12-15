#include <kinetik/network/protocol.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <concepts>
#include <cstring>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace kinetik::network {
namespace {

constexpr std::array prefix{std::byte{'K'}, std::byte{'N'}, std::byte{'E'}, std::byte{'T'},
                            std::byte{contracts::protocolVersion}};
enum class Kind : std::uint8_t {
    hello = 1, welcome = 2, ready = 3, input = 4, snapshot = 5, destruction = 6, leave = 7
};
constexpr auto headerBytes = prefix.size() + 1;
constexpr std::size_t commandBytes = 4 + 4 * 4 + 2;
constexpr std::size_t actorBytes = 2 + 6 * 4 + 4 * 2 + 1;
constexpr std::size_t vehicleBytes = 5 * 2;
constexpr float rotationScale = 32767;
constexpr float poseScale = 10000;
constexpr std::size_t matchBytes = 3 + 2 + 2 * 2;
constexpr std::size_t participantBytes = 1 + 2; // Low life byte and health or respawn status.
// The actor count shares a byte with the phase tag. Zero tag means no match.
constexpr auto phaseShift = 6;
constexpr auto countMask = (1u << phaseShift) - 1;
// Match vehicle layouts carry the team bit and the high four bits of life.
constexpr auto layoutMask = 0b111u;
constexpr auto teamShift = 3;
constexpr auto lifeHighShift = 4;
constexpr auto lifeLowMask = 0xffu;
constexpr auto maxHealth = 100u;
constexpr auto maxLife = 999u;
constexpr auto maxInputEpoch = maxLife + 1u;
constexpr std::uint32_t maxRemainingTicks = 216'000;
// The 24-bit clock packs two effect flags and contact feedback without growing a full snapshot.
constexpr std::uint32_t ticksMask = (1u << 18) - 1;
constexpr std::uint32_t shieldMask = 1u << 18;
constexpr std::uint32_t equipmentMask = 1u << 19;
constexpr auto feedbackShift = 22;
constexpr std::uint32_t feedbackMask = 0b11u << feedbackShift;
constexpr std::uint32_t reservedClockMask = 0xff'ffffu & ~(ticksMask | shieldMask | equipmentMask | feedbackMask);
constexpr std::uint32_t maxRespawnTicks = 36'000;
constexpr std::size_t snapshotFields = 8 + 8 + 4 + 8 + 1;
constexpr std::size_t largestSnapshot = headerBytes + snapshotFields + matchBytes +
    maxActors * (actorBytes + vehicleBytes + participantBytes);
static_assert(largestSnapshot == (maxActors == 32 ? 1580 : 812) &&
              headerBytes + 1 + recentInputs * commandBytes == maxInputBytes);
static_assert(maxActors <= countMask && serialization::maxCollisionBoxes <= std::numeric_limits<std::uint16_t>::max());
static_assert(maxRemainingTicks <= ticksMask && maxHealth + maxRespawnTicks <= std::numeric_limits<std::uint16_t>::max());
static_assert(static_cast<std::uint32_t>(ContactFeedback::segment) <= (feedbackMask >> feedbackShift));
static_assert(maxLife < (1u << 12));
static_assert(maxMessageBytes == headerBytes + 4 + 8 + 4 + serialization::maxDestructionStateBytes);
static_assert(std::numeric_limits<float>::is_iec559 && sizeof(float) == 4);
static_assert(std::endian::native == std::endian::little || std::endian::native == std::endian::big);

bool validStateSize(std::size_t size)
{
    return size >= serialization::minDestructionStateBytes && size <= serialization::maxDestructionStateBytes;
}

bool validInput(const Input& input)
{
    if (input.commands.empty() || input.commands.size() > recentInputs) {
        return false;
    }
    std::uint64_t expected = input.commands.front().sequence;
    for (const auto& command : input.commands) {
        if (!validCommand(command) || command.sequence != expected) {
            return false;
        }
        ++expected;
    }
    return true;
}

bool validHello(const Hello& hello)
{
    return hello.seat <= serialization::maxCollisionBoxes &&
           hello.map != core::Uuid{} && hello.revision != serialization::Revision{};
}

bool validMatch(const Match& match)
{
    const auto [first, second] = match.scores;
    if (match.remainingTicks > maxRemainingTicks || match.scoreLimit == 0 || match.scoreLimit > 1'000 ||
        match.feedback > ContactFeedback::segment ||
        (match.phase != MatchPhase::playing && match.hasPrivateStatus()) ||
        first > match.scoreLimit || second > match.scoreLimit || (first == match.scoreLimit && second == match.scoreLimit)) {
        return false;
    }
    const bool scoreLimit = first == match.scoreLimit || second == match.scoreLimit;
    const bool timeLimit = match.remainingTicks == 0;
    switch (match.phase) {
    case MatchPhase::waiting: return match.remainingTicks >= 60 && first == 0 && second == 0;
    case MatchPhase::playing: return !timeLimit && !scoreLimit;
    // A deciding point ends the match before the clock advances.
    case MatchPhase::finished: return timeLimit != scoreLimit;
    }
    return false;
}

template <std::unsigned_integral T>
constexpr T littleEndian(T value)
{
    if constexpr (std::endian::native == std::endian::big) {
        return std::byteswap(value);
    }
    return value;
}

struct Writer {
    std::vector<std::byte> bytes;

    void append(std::span<const std::byte> data)
    {
        bytes.insert(bytes.end(), data.begin(), data.end());
    }

    void byte(std::uint8_t value) { bytes.push_back(static_cast<std::byte>(value)); }

    void begin(Kind kind, std::size_t payload)
    {
        bytes.reserve(headerBytes + payload);
        append(prefix);
        byte(std::to_underlying(kind));
    }

    template <std::unsigned_integral T> void integer(T value)
    {
        append(std::bit_cast<std::array<std::byte, sizeof(T)>>(littleEndian(value)));
    }

    void scalar(float value) { integer(std::bit_cast<std::uint32_t>(value)); }

    // validSnapshot bounds every component before quantization.
    void fixed(float value, float scale)
    {
        integer(static_cast<std::uint16_t>(std::lround(value * scale)));
    }

    void state(std::uint64_t generation, std::span<const std::byte> data)
    {
        integer(generation);
        integer(static_cast<std::uint32_t>(data.size()));
        append(data);
    }
};

struct Reader {
    std::span<const std::byte> bytes;

    // Each message checks the complete fixed part and each variable table before reading.
    template <std::unsigned_integral T> T integer()
    {
        T value;
        std::memcpy(&value, bytes.data(), sizeof(T));
        bytes = bytes.subspan(sizeof(T));
        return littleEndian(value);
    }

    float scalar() { return std::bit_cast<float>(integer<std::uint32_t>()); }

    float fixed(float scale)
    {
        return std::bit_cast<std::int16_t>(integer<std::uint16_t>()) / scale;
    }

    float angle()
    {
        const auto value = fixed(poseScale);
        // The nearest lattice point to pi lies just outside the legal range.
        return std::abs(value) == 31416 / poseScale ? std::copysign(std::numbers::pi_v<float>,value) : value;
    }

    bool rotation(std::array<float,4>& quaternion)
    {
        double squared = 0;
        for (auto& component : quaternion) {
            component = fixed(rotationScale);
            if (std::abs(component) > 1) return false;
            squared += static_cast<double>(component) * component;
        }
        // Four half-step errors have Euclidean norm <= 1/32767.
        // Include the source unit-length tolerance and float rounding.
        if (std::abs(squared - 1) > 0.000064) return false;
        const auto inverse = 1.0 / std::sqrt(squared);
        for (auto& component : quaternion) component = static_cast<float>(component * inverse);
        return true;
    }

    bool state(std::uint64_t& generation, std::vector<std::byte>& data)
    {
        if (bytes.size() < 8 + 4) {
            return false;
        }
        generation = integer<std::uint64_t>();
        const auto size = integer<std::uint32_t>();
        if (!validStateSize(size) || bytes.size() != size) {
            return false;
        }
        data.assign(bytes.begin(), bytes.end());
        return true;
    }
};

} // namespace

bool validCommand(const Command& command) noexcept
{
    return command.sequence > 0 && command.inputEpoch <= maxInputEpoch && physics::validControl(command.control);
}

bool validActor(const Actor& actor) noexcept
{
    if (actor.id == 0 || actor.id > serialization::maxCollisionBoxes ||
        !std::ranges::all_of(actor.position, validCoordinate)) {
        return false;
    }
    if (actor.participant) {
        const auto& [team, health, respawnTicks, life] = *actor.participant;
        if (!actor.vehicle || team > 1 || health > maxHealth || life > maxLife ||
            (health == 0 ? respawnTicks == 0 || respawnTicks > maxRespawnTicks : respawnTicks != 0)) {
            return false;
        }
    }
    if (actor.vehicle) {
        const auto& v = *actor.vehicle;
        const bool tracked = v.kind == physics::VehicleKind::tracked && v.axles == 0;
        const bool wheeled = v.kind == physics::VehicleKind::wheeled && v.axles >= 2 && v.axles <= 4;
        constexpr auto pi = std::numbers::pi_v<float>;
        if ((!tracked && !wheeled) || !(std::abs(v.steering) <= 1 && std::abs(v.turretYaw) <= pi &&
              std::abs(v.wheelAngle) <= pi && std::abs(v.rightWheelAngle) <= pi &&
              v.suspensionCompression >= 0 && v.suspensionCompression <= 1)) {
            return false;
        }
    }
    const auto squaredLength = [](const auto& values) {
        double sum = 0;
        for (const double v : values) {
            sum += v * v;
        }
        return sum;
    };
    // Permit float rounding at the Jolt speed limit while retaining the world quaternion tolerance.
    return std::abs(squaredLength(actor.rotation) - 1.0) <= 1e-6 &&
           squaredLength(actor.velocity) <= 500.001 * 500.001;
}

bool validSnapshot(const Snapshot& snapshot) noexcept
{
    if (snapshot.sequence == 0 || snapshot.actors.size() > maxActors ||
        (snapshot.match && !validMatch(*snapshot.match))) {
        return false;
    }
    NetworkId previous = 0;
    std::array<bool, 2> teams{};
    std::array<unsigned, 2> deaths{};
    for (const auto& actor : snapshot.actors) {
        if (actor.id <= previous || !validActor(actor) ||
            actor.participant.has_value() != (snapshot.match.has_value() && actor.vehicle.has_value())) {
            return false;
        }
        if (actor.participant) {
            const auto& participant = *actor.participant;
            teams[participant.team] = true;
            if (participant.life >= snapshot.match->scoreLimit ||
                (snapshot.match->phase == MatchPhase::waiting && participant.health != maxHealth)) {
                return false;
            }
            deaths[participant.team] += participant.life + (participant.health == 0 ? 1u : 0u);
        }
        previous = actor.id;
    }
    return !snapshot.match || (teams[0] && teams[1] && deaths[0] == snapshot.match->scores[1] &&
                               deaths[1] == snapshot.match->scores[0]);
}

bool reliable(const Message& message) noexcept
{
    return !std::holds_alternative<Input>(message) && !std::holds_alternative<Snapshot>(message);
}

std::vector<std::byte> encode(const Message& message)
{
    Writer writer;
    std::visit([&](const auto& value) {
        using T = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::same_as<T, Hello>) {
            if (!validHello(value)) {
                throw std::invalid_argument{"Missing map identity or revision"};
            }
            writer.begin(Kind::hello, value.map.size() + value.revision.size() + 4);
            writer.append(value.map);
            writer.append(value.revision);
            writer.integer(value.seat);
        } else if constexpr (std::same_as<T, Welcome>) {
            if (value.controlled > serialization::maxCollisionBoxes || !validStateSize(value.destruction.size())) {
                throw std::invalid_argument{"Invalid welcome actor or state length"};
            }
            writer.begin(Kind::welcome, 4 + 8 + 4 + value.destruction.size());
            writer.integer(value.controlled);
            writer.state(value.generation, value.destruction);
        } else if constexpr (std::same_as<T, Ready>) {
            writer.begin(Kind::ready, 0);
        } else if constexpr (std::same_as<T, Leave>) {
            writer.begin(Kind::leave, 0);
        } else if constexpr (std::same_as<T, Input>) {
            if (!validInput(value)) {
                throw std::invalid_argument{"Invalid command batch"};
            }
            writer.begin(Kind::input, 1 + value.commands.size() * commandBytes);
            writer.byte(static_cast<std::uint8_t>(value.commands.size()));
            for (const auto& command : value.commands) {
                writer.integer(command.sequence);
                writer.scalar(command.control.throttle);
                writer.scalar(command.control.steering);
                writer.scalar(command.control.brake);
                writer.scalar(command.control.turret);
                const auto tag = (static_cast<unsigned>(command.inputEpoch) << 1) | static_cast<unsigned>(command.control.interact);
                writer.integer(static_cast<std::uint16_t>(tag));
            }
        } else if constexpr (std::same_as<T, Snapshot>) {
            if (!validSnapshot(value)) {
                throw std::invalid_argument{"Invalid snapshot"};
            }
            const auto maxActorBytes = actorBytes + vehicleBytes + (value.match ? participantBytes : 0);
            writer.begin(Kind::snapshot, snapshotFields + (value.match ? matchBytes : 0) + value.actors.size() * maxActorBytes);
            writer.integer(value.sequence);
            writer.integer(value.tick);
            writer.integer(value.processed);
            writer.integer(value.generation);
            const auto phase = value.match ? std::to_underlying(value.match->phase) + 1u : 0u;
            writer.byte(static_cast<std::uint8_t>((phase << phaseShift) | value.actors.size()));
            if (value.match) {
                const auto& match = *value.match;
                const auto clock = match.remainingTicks | (match.shielded ? shieldMask : 0u) |
                                   (match.equipped ? equipmentMask : 0u) |
                                   (static_cast<std::uint32_t>(match.feedback) << feedbackShift);
                writer.integer(static_cast<std::uint16_t>(clock));
                writer.byte(static_cast<std::uint8_t>(clock >> 16));
                writer.integer(match.scoreLimit);
                writer.integer(match.scores[0]);
                writer.integer(match.scores[1]);
            }
            for (const auto& actor : value.actors) {
                writer.integer(static_cast<std::uint16_t>(actor.id));
                for (float v : actor.position) {
                    writer.scalar(v);
                }
                for (float v : actor.rotation) {
                    writer.fixed(v, rotationScale);
                }
                for (float v : actor.velocity) {
                    writer.scalar(v);
                }
                if (actor.vehicle) {
                    const auto& pose = *actor.vehicle;
                    auto layout = pose.axles ? pose.axles : 1u;
                    if (actor.participant) {
                        const auto& participant = *actor.participant;
                        layout |= (static_cast<unsigned>(participant.team) << teamShift) |
                                  ((static_cast<unsigned>(participant.life) >> 8) << lifeHighShift);
                    }
                    writer.byte(static_cast<std::uint8_t>(layout));
                    writer.fixed(pose.steering, poseScale);
                    writer.fixed(pose.turretYaw, poseScale);
                    writer.fixed(pose.wheelAngle, poseScale);
                    writer.fixed(pose.rightWheelAngle, poseScale);
                    writer.fixed(pose.suspensionCompression, poseScale);
                } else {
                    writer.byte(0);
                }
                if (actor.participant) {
                    const auto& participant = *actor.participant;
                    writer.byte(static_cast<std::uint8_t>(participant.life & lifeLowMask));
                    const auto status = participant.health ? participant.health : maxHealth + participant.respawnTicks;
                    writer.integer(static_cast<std::uint16_t>(status));
                }
            }
        } else if constexpr (std::same_as<T, Destruction>) {
            if (value.generation == 0 || !validStateSize(value.state.size())) {
                throw std::invalid_argument{"Invalid destruction generation or state length"};
            }
            writer.begin(Kind::destruction, 8 + 4 + value.state.size());
            writer.state(value.generation, value.state);
        }
    }, message);
    return std::move(writer.bytes);
}

std::optional<Message> decode(std::span<const std::byte> bytes)
{
    if (bytes.size() < headerBytes || bytes.size() > maxMessageBytes ||
        !std::ranges::equal(bytes.first(prefix.size()), prefix)) {
        return std::nullopt;
    }
    Reader reader{bytes.subspan(headerBytes)};
    switch (static_cast<Kind>(bytes[prefix.size()])) {
    case Kind::hello: {
        Hello hello;
        if (reader.bytes.size() != hello.map.size() + hello.revision.size() + 4) {
            return std::nullopt;
        }
        std::ranges::copy(reader.bytes.first(hello.map.size()), hello.map.begin());
        std::ranges::copy(reader.bytes.subspan(hello.map.size(), hello.revision.size()), hello.revision.begin());
        reader.bytes = reader.bytes.last(4);
        hello.seat = reader.integer<NetworkId>();
        if (validHello(hello)) {
            return hello;
        }
        break;
    }
    case Kind::welcome: {
        if (reader.bytes.size() < 4) {
            return std::nullopt;
        }
        Welcome welcome;
        welcome.controlled = reader.integer<NetworkId>();
        if (welcome.controlled <= serialization::maxCollisionBoxes && reader.state(welcome.generation, welcome.destruction)) {
            return welcome;
        }
        break;
    }
    case Kind::ready:
        if (reader.bytes.empty()) {
            return Ready{};
        }
        break;
    case Kind::leave:
        if (reader.bytes.empty()) {
            return Leave{};
        }
        break;
    case Kind::input: {
        if (reader.bytes.empty()) {
            return std::nullopt;
        }
        const auto count = reader.integer<std::uint8_t>();
        if (count == 0 || count > recentInputs || reader.bytes.size() != count * commandBytes) {
            return std::nullopt;
        }
        Input input;
        input.commands.resize(count);
        for (auto& command : input.commands) {
            command.sequence = reader.integer<std::uint32_t>();
            command.control.throttle = reader.scalar();
            command.control.steering = reader.scalar();
            command.control.brake = reader.scalar();
            command.control.turret = reader.scalar();
            const auto tag = reader.integer<std::uint16_t>();
            command.control.interact = (tag & 1u) != 0;
            command.inputEpoch = static_cast<std::uint16_t>(tag >> 1);
        }
        if (validInput(input)) {
            return input;
        }
        break;
    }
    case Kind::snapshot: {
        if (reader.bytes.size() < snapshotFields) {
            return std::nullopt;
        }
        Snapshot snapshot;
        snapshot.sequence = reader.integer<std::uint64_t>();
        snapshot.tick = reader.integer<std::uint64_t>();
        snapshot.processed = reader.integer<std::uint32_t>();
        snapshot.generation = reader.integer<std::uint64_t>();
        const auto layoutByte = reader.integer<std::uint8_t>();
        const auto phase = layoutByte >> phaseShift;
        const auto count = layoutByte & countMask;
        if (phase) {
            if (reader.bytes.size() < matchBytes) {
                return std::nullopt;
            }
            const auto ticksLow = reader.integer<std::uint16_t>();
            const auto ticksHigh = reader.integer<std::uint8_t>();
            const auto clock = (static_cast<std::uint32_t>(ticksHigh) << 16) | ticksLow;
            if ((clock & reservedClockMask) != 0) {
                return std::nullopt;
            }
            snapshot.match = Match{static_cast<MatchPhase>(phase - 1), clock & ticksMask,
                                   reader.integer<std::uint16_t>(),
                                   {reader.integer<std::uint16_t>(), reader.integer<std::uint16_t>()},
                                   static_cast<ContactFeedback>(clock >> feedbackShift),
                                   (clock & shieldMask) != 0, (clock & equipmentMask) != 0};
        }
        const auto maxActorBytes = actorBytes + vehicleBytes + (snapshot.match ? participantBytes : 0);
        if (count > maxActors || reader.bytes.size() < count * actorBytes ||
            reader.bytes.size() > count * maxActorBytes) {
            return std::nullopt;
        }
        snapshot.actors.resize(count);
        for (auto& actor : snapshot.actors) {
            if (reader.bytes.size() < actorBytes) {
                return std::nullopt;
            }
            actor.id = reader.integer<std::uint16_t>();
            std::ranges::generate(actor.position, [&] { return reader.scalar(); });
            if (!reader.rotation(actor.rotation)) return std::nullopt;
            std::ranges::generate(actor.velocity, [&] { return reader.scalar(); });
            const auto rawLayout = reader.integer<std::uint8_t>();
            if (rawLayout) {
                const auto layout = snapshot.match ? rawLayout & layoutMask : rawLayout;
                if (layout == 0 || layout > 4 || reader.bytes.size() < vehicleBytes) {
                    return std::nullopt;
                }
                using physics::VehicleKind;
                actor.vehicle = VehiclePose{layout == 1 ? VehicleKind::tracked : VehicleKind::wheeled,
                    layout == 1 ? 0U : layout, reader.fixed(poseScale), reader.angle(), reader.angle(),
                    reader.angle(), reader.fixed(poseScale)};
                if (snapshot.match) {
                    if (reader.bytes.size() < participantBytes) {
                        return std::nullopt;
                    }
                    const auto lifeLow = reader.integer<std::uint8_t>();
                    const auto status = reader.integer<std::uint16_t>();
                    if (status == 0 || status > maxHealth + maxRespawnTicks) {
                        return std::nullopt;
                    }
                    const auto life = (static_cast<unsigned>(rawLayout >> lifeHighShift) << 8) | lifeLow;
                    const auto team = static_cast<std::uint8_t>((rawLayout >> teamShift) & 1u);
                    const auto alive = status <= maxHealth;
                    actor.participant = Participant{team, static_cast<std::uint8_t>(alive ? status : 0),
                                                   alive ? 0u : status - maxHealth, static_cast<std::uint16_t>(life)};
                }
            }
        }
        if (reader.bytes.empty() && validSnapshot(snapshot)) {
            return snapshot;
        }
        break;
    }
    case Kind::destruction: {
        Destruction destruction;
        if (reader.state(destruction.generation, destruction.state) && destruction.generation != 0) {
            return destruction;
        }
        break;
    }
    }
    return std::nullopt;
}

} // namespace kinetik::network
