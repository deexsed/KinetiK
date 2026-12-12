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

constexpr std::array prefix{std::byte{'K'}, std::byte{'N'}, std::byte{'E'}, std::byte{'T'}, std::byte{2}};
enum class Kind : std::uint8_t {
    hello = 1, welcome = 2, ready = 3, input = 4, snapshot = 5, destruction = 6, leave = 7
};
constexpr auto headerBytes = prefix.size() + 1;
constexpr std::size_t commandBytes = 4 + 4 * 4 + 1;
constexpr std::size_t actorBytes = 4 + 10 * 4 + 1;
constexpr std::size_t vehicleBytes = 5 * 4;
constexpr std::size_t snapshotFields = 8 + 8 + 4 + 8 + 1;
constexpr std::size_t largestSnapshot = headerBytes + snapshotFields + maxActors * (actorBytes + vehicleBytes);
static_assert(largestSnapshot <= 1100 && headerBytes + 1 + recentInputs * commandBytes == maxInputBytes);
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
    return command.sequence > 0 && physics::validControl(command.control);
}

bool validActor(const Actor& actor) noexcept
{
    if (actor.id == 0 || actor.id > serialization::maxCollisionBoxes ||
        !std::ranges::all_of(actor.position, validCoordinate)) {
        return false;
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
    if (snapshot.sequence == 0 || snapshot.actors.size() > maxActors) {
        return false;
    }
    NetworkId previous = 0;
    for (const auto& actor : snapshot.actors) {
        if (actor.id <= previous || !validActor(actor)) {
            return false;
        }
        previous = actor.id;
    }
    return true;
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
                writer.byte(command.control.interact);
            }
        } else if constexpr (std::same_as<T, Snapshot>) {
            if (!validSnapshot(value)) {
                throw std::invalid_argument{"Invalid snapshot"};
            }
            writer.begin(Kind::snapshot, snapshotFields + value.actors.size() * (actorBytes + vehicleBytes));
            writer.integer(value.sequence);
            writer.integer(value.tick);
            writer.integer(value.processed);
            writer.integer(value.generation);
            writer.byte(static_cast<std::uint8_t>(value.actors.size()));
            for (const auto& actor : value.actors) {
                writer.integer(actor.id);
                for (float v : actor.position) {
                    writer.scalar(v);
                }
                for (float v : actor.rotation) {
                    writer.scalar(v);
                }
                for (float v : actor.velocity) {
                    writer.scalar(v);
                }
                if (actor.vehicle) {
                    const auto& pose = *actor.vehicle;
                    writer.byte(static_cast<std::uint8_t>(pose.axles ? pose.axles : 1));
                    writer.scalar(pose.steering);
                    writer.scalar(pose.turretYaw);
                    writer.scalar(pose.wheelAngle);
                    writer.scalar(pose.rightWheelAngle);
                    writer.scalar(pose.suspensionCompression);
                } else {
                    writer.byte(0);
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
            const auto interact = reader.integer<std::uint8_t>();
            if (interact > 1) {
                return std::nullopt;
            }
            command.control.interact = interact != 0;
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
        const auto count = reader.integer<std::uint8_t>();
        if (count > maxActors || reader.bytes.size() < count * actorBytes ||
            reader.bytes.size() > count * (actorBytes + vehicleBytes)) {
            return std::nullopt;
        }
        snapshot.actors.resize(count);
        for (auto& actor : snapshot.actors) {
            if (reader.bytes.size() < actorBytes) {
                return std::nullopt;
            }
            actor.id = reader.integer<NetworkId>();
            std::ranges::generate(actor.position, [&] { return reader.scalar(); });
            std::ranges::generate(actor.rotation, [&] { return reader.scalar(); });
            std::ranges::generate(actor.velocity, [&] { return reader.scalar(); });
            const auto layout = reader.integer<std::uint8_t>();
            if (layout) {
                if (layout > 4 || reader.bytes.size() < vehicleBytes) {
                    return std::nullopt;
                }
                using physics::VehicleKind;
                actor.vehicle = VehiclePose{layout == 1 ? VehicleKind::tracked : VehicleKind::wheeled,
                    layout == 1 ? 0U : layout, reader.scalar(), reader.scalar(), reader.scalar(),
                    reader.scalar(), reader.scalar()};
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
