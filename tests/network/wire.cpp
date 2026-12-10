#include "wire.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <type_traits>

namespace kinetik::network_test {
namespace {

constexpr std::uint32_t magic = 0x31544e4b; // KNT1, little-endian.
constexpr std::uint8_t version = 1;
enum class Kind : std::uint8_t { hello = 1, initial, worldChange, worldAck, input, snapshot, passed, done, observed };

struct Writer {
    Datagram packet;

    void byte(std::uint8_t value)
    {
        packet.bytes.at(packet.size++) = static_cast<std::byte>(value);
    }

    void integer(std::uint32_t value)
    {
        for (int shift = 0; shift < 32; shift += 8) {
            byte(static_cast<std::uint8_t>(value >> shift));
        }
    }

    void scalar(float value) { integer(std::bit_cast<std::uint32_t>(value)); }

    template <std::size_t Size> void array(const std::array<std::byte, Size>& values)
    {
        for (const auto value : values) {
            byte(std::to_integer<std::uint8_t>(value));
        }
    }

    template <std::size_t Size> void array(const std::array<float, Size>& values)
    {
        for (const auto value : values) {
            scalar(value);
        }
    }

    void world(const WorldChange& value)
    {
        array(value.barrier);
        integer(value.generation);
        integer(value.tick);
    }

    void chassis(const ChassisPacket& value)
    {
        array(value.position);
        array(value.rotation);
        array(value.linearVelocity);
        array(value.angularVelocity);
    }

    void kind(Kind value) { byte(static_cast<std::uint8_t>(value)); }
};

struct Reader {
    std::span<const std::byte> bytes;
    std::size_t offset{};
    bool valid{true};

    std::uint8_t byte()
    {
        if (offset >= bytes.size()) {
            valid = false;
            return 0;
        }
        return std::to_integer<std::uint8_t>(bytes[offset++]);
    }

    std::uint32_t integer()
    {
        std::uint32_t value{};
        for (int shift = 0; shift < 32; shift += 8) {
            value |= static_cast<std::uint32_t>(byte()) << shift;
        }
        return value;
    }

    float scalar(float maximum)
    {
        const auto value = std::bit_cast<float>(integer());
        valid &= std::isfinite(value) && std::abs(value) <= maximum;
        return value;
    }

    template <std::size_t Size> std::array<std::byte, Size> bytesArray()
    {
        std::array<std::byte, Size> values{};
        std::ranges::generate(values, [&] { return static_cast<std::byte>(byte()); });
        return values;
    }

    template <std::size_t Size> std::array<float, Size> floats(float maximum)
    {
        std::array<float, Size> values{};
        std::ranges::generate(values, [&] { return scalar(maximum); });
        return values;
    }

    WorldChange world()
    {
        WorldChange value{bytesArray<16>(), integer(), integer()};
        valid &= value.generation <= 1 && value.tick <= maxTick;
        return value;
    }

    ChassisPacket chassis()
    {
        ChassisPacket value{floats<3>(512.0F), floats<4>(1.001F), floats<3>(100.0F), floats<3>(100.0F)};
        float norm{};
        for (const auto component : value.rotation) {
            norm += component * component;
        }
        valid &= std::abs(norm - 1.0F) <= 0.005F;
        return value;
    }
};

} // namespace

Datagram encode(const Message& message)
{
    Writer writer;
    writer.integer(magic);
    writer.byte(version);
    std::visit([&](const auto& value) {
        using T = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<T, Hello>) {
            writer.kind(Kind::hello);
            writer.array(value.revision);
            writer.byte(static_cast<std::uint8_t>(value.role));
        } else if constexpr (std::is_same_v<T, Initial>) {
            writer.kind(Kind::initial);
            writer.array(value.revision);
            writer.world(value.world);
            writer.chassis(value.chassis);
        } else if constexpr (std::is_same_v<T, WorldChange>) {
            writer.kind(Kind::worldChange);
            writer.world(value);
        } else if constexpr (std::is_same_v<T, WorldAck>) {
            writer.kind(Kind::worldAck);
            writer.integer(value.generation);
        } else if constexpr (std::is_same_v<T, Input>) {
            if (value.count == 0 || value.count > value.throttle.size()) {
                throw std::logic_error("invalid input batch dimension");
            }
            writer.kind(Kind::input);
            writer.integer(value.first);
            writer.byte(value.count);
            for (std::uint8_t index = 0; index < value.count; ++index) {
                writer.scalar(value.throttle[index]);
            }
        } else if constexpr (std::is_same_v<T, Snapshot>) {
            writer.kind(Kind::snapshot);
            writer.integer(value.sequence);
            writer.integer(value.tick);
            writer.integer(value.processedInput);
            writer.integer(value.generation);
            writer.byte(value.barrierContact ? 1 : 0);
            writer.chassis(value.chassis);
        } else if constexpr (std::is_same_v<T, CoursePassed>) {
            writer.kind(Kind::passed);
        } else if constexpr (std::is_same_v<T, Done>) {
            writer.kind(Kind::done);
        } else if constexpr (std::is_same_v<T, BarrierObserved>) {
            writer.kind(Kind::observed);
            writer.integer(value.tick);
        }
    }, message);
    return writer.packet;
}

std::optional<Message> decode(std::span<const std::byte> bytes)
{
    constexpr auto capacity = Datagram{}.bytes.size();
    if (bytes.size() < 6 || bytes.size() > capacity) {
        return {};
    }

    Reader reader{bytes};
    if (reader.integer() != magic || reader.byte() != version) {
        return {};
    }
    Message message;
    switch (static_cast<Kind>(reader.byte())) {
    case Kind::hello: {
        Hello hello{reader.bytesArray<32>(), static_cast<Role>(reader.byte())};
        reader.valid &= hello.role >= Role::driver && hello.role <= Role::lateObserver;
        message = hello;
        break;
    }
    case Kind::initial:
        message = Initial{reader.bytesArray<32>(), reader.world(), reader.chassis()};
        break;
    case Kind::worldChange:
        message = reader.world();
        break;
    case Kind::worldAck: {
        WorldAck ack{reader.integer()};
        reader.valid &= ack.generation <= 1;
        message = ack;
        break;
    }
    case Kind::input: {
        Input input{reader.integer(), reader.byte()};
        if (input.first == 0 || input.first > maxTick ||
            input.count == 0 || input.count > input.throttle.size() ||
            input.count > maxTick + 1 - input.first) {
            return {};
        }
        for (std::uint8_t index = 0; index < input.count; ++index) {
            input.throttle[index] = reader.scalar(1.0F);
        }
        message = input;
        break;
    }
    case Kind::snapshot: {
        Snapshot snapshot{reader.integer(), reader.integer(), reader.integer(), reader.integer()};
        const auto contact = reader.byte();
        snapshot.barrierContact = contact == 1;
        snapshot.chassis = reader.chassis();
        reader.valid &= snapshot.sequence > 0 && snapshot.sequence <= snapshot.tick &&
                        snapshot.tick <= maxTick && snapshot.processedInput <= maxTick && snapshot.generation <= 1 &&
                        contact <= 1 && (snapshot.generation == 0 || contact == 0);
        message = snapshot;
        break;
    }
    case Kind::passed:
        message = CoursePassed{};
        break;
    case Kind::done:
        message = Done{};
        break;
    case Kind::observed: {
        BarrierObserved observed{reader.integer()};
        reader.valid &= observed.tick > 0 && observed.tick <= maxTick;
        message = observed;
        break;
    }
    default:
        return {};
    }
    if (!reader.valid || reader.offset != bytes.size()) {
        return {};
    }
    return message;
}

} // namespace kinetik::network_test
