#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/serialization/collision_asset.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

namespace kinetik::network_test {

using serialization::Revision;

constexpr std::size_t recentInputs = 8;
constexpr std::uint32_t inputWindow = 64;
constexpr std::uint32_t maxTick = 3600;

enum class Role : std::uint8_t { driver = 1, observer, lateObserver };

struct ChassisPacket {
    std::array<float, 3> position{};
    std::array<float, 4> rotation{};
    std::array<float, 3> linearVelocity{};
    std::array<float, 3> angularVelocity{};
};

struct WorldChange {
    core::Uuid barrier{};
    std::uint32_t generation{};
    std::uint32_t tick{};
};

struct Hello {
    Revision revision{};
    Role role{};
};

struct Initial {
    Revision revision{};
    WorldChange world;
    ChassisPacket chassis;
};

struct WorldAck { std::uint32_t generation{}; };

struct Input {
    std::uint32_t first{};
    std::uint8_t count{};
    std::array<float, recentInputs> throttle{};
};

struct Snapshot {
    std::uint32_t sequence{};
    std::uint32_t tick{};
    std::uint32_t processedInput{};
    std::uint32_t generation{};
    bool barrierContact{};
    ChassisPacket chassis;
};

struct CoursePassed {};
struct Done {};
struct BarrierObserved { std::uint32_t tick{}; };

using Message = std::variant<Hello, Initial, WorldChange, WorldAck, Input, Snapshot, CoursePassed, Done, BarrierObserved>;

struct Datagram {
    std::array<std::byte, 160> bytes{};
    std::size_t size{};
};

[[nodiscard]] Datagram encode(const Message& message);
[[nodiscard]] std::optional<Message> decode(std::span<const std::byte> bytes);

} // namespace kinetik::network_test
