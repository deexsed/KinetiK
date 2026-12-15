#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/physics/vehicle.hpp>
#include <kinetik/serialization/destruction_state.hpp>
#include <session_limits.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

namespace kinetik::network {

using NetworkId = std::uint32_t;
inline constexpr std::size_t recentInputs = 8;
inline constexpr std::size_t maxInputBytes = 7 + recentInputs * 22;
inline constexpr std::size_t maxActors = contracts::maxSeats;
// Check before narrowing a cast endpoint to float, just as SimulationWorld does.
[[nodiscard]] constexpr bool validCoordinate(double metres) noexcept
{
    return metres >= -100'000 && metres <= 100'000;
}
inline constexpr std::size_t maxMessageBytes = 6 + 4 + 8 + 4 + serialization::maxDestructionStateBytes;

// Reserve zero for non-match or inactive input. A match ends at or before 1000 points.
[[nodiscard]] constexpr std::uint16_t activeInputEpoch(std::uint16_t life) noexcept
{
    return static_cast<std::uint16_t>(life + 1);
}

struct Command {
    std::uint32_t sequence{};
    physics::VehicleControl control{};
    std::uint16_t inputEpoch{}; // Zero outside active TDM play, otherwise life + 1.
    bool operator==(const Command&) const = default;
};

struct VehiclePose {
    physics::VehicleKind kind{};
    unsigned axles{}; // zero for tracks
    float steering{}, turretYaw{}, wheelAngle{}, rightWheelAngle{}, suspensionCompression{};
    bool operator==(const VehiclePose&) const = default;
};

struct Participant {
    std::uint8_t team{}; // Index into Match::scores.
    std::uint8_t health{}; // 0..100, zero means destroyed.
    std::uint32_t respawnTicks{}; // Remaining simulation ticks, zero for a live vehicle.
    std::uint16_t life{}; // Successful respawns since match start. Initial life is zero.
    bool operator==(const Participant&) const = default;
};

struct Actor {
    NetworkId id{};
    std::array<float, 3> position{}; // metres
    std::array<float, 4> rotation{0, 0, 0, 1}; // unit quaternion XYZW
    std::array<float, 3> velocity{}; // metres per second
    std::optional<VehiclePose> vehicle = std::nullopt;
    std::optional<Participant> participant = std::nullopt;
    bool operator==(const Actor&) const = default;
};

struct Hello {
    core::Uuid map{};
    serialization::Revision revision{};
    NetworkId seat{}; // zero requests an observer connection
    bool operator==(const Hello&) const = default;
};

struct Welcome {
    NetworkId controlled{}; // zero for observers
    std::uint64_t generation{};
    std::vector<std::byte> destruction;
    bool operator==(const Welcome&) const = default;
};

struct Ready {
    bool operator==(const Ready&) const = default;
};

struct Leave {
    bool operator==(const Leave&) const = default;
};

struct Input {
    std::vector<Command> commands; // nonempty consecutive sequence, oldest first
    bool operator==(const Input&) const = default;
};

enum class MatchPhase : std::uint8_t { waiting, playing, finished };
enum class ContactFeedback : std::uint8_t { none, miss, hit, segment };

struct Match {
    MatchPhase phase{};
    std::uint32_t remainingTicks{}; // Simulation ticks.
    std::uint16_t scoreLimit{};
    std::array<std::uint16_t, 2> scores{};
    ContactFeedback feedback{}; // Recipient's contact result during play.
    bool shielded{}; // Private, active driver only. Includes guard and respawn protection.
    bool equipped{}; // The recipient's equipment effect is active.
    [[nodiscard]] bool hasPrivateStatus() const noexcept
    {
        return feedback != ContactFeedback::none || shielded || equipped;
    }
    bool operator==(const Match&) const = default;
};

struct Snapshot {
    std::uint64_t sequence{};
    std::uint64_t tick{};
    std::uint32_t processed{};
    std::uint64_t generation{};
    std::vector<Actor> actors; // strictly increasing network IDs
    std::optional<Match> match = std::nullopt; // When present, every vehicle has a Participant.
    bool operator==(const Snapshot&) const = default;
};

struct Destruction {
    std::uint64_t generation{};
    std::vector<std::byte> state;
    bool operator==(const Destruction&) const = default;
};

using Message = std::variant<Hello, Welcome, Ready, Input, Snapshot, Destruction, Leave>;

[[nodiscard]] bool validCommand(const Command& command) noexcept;
[[nodiscard]] bool validActor(const Actor& actor) noexcept;
[[nodiscard]] bool validSnapshot(const Snapshot& snapshot) noexcept;

// Stateless and synchronous. Inputs are borrowed for the call and results own their data.
// Invalid outgoing messages throw std::invalid_argument. Malformed packets return nullopt.
// Only the KDST envelope is validated here. The receiver must decode its contents against
// the loaded map and enforce direction, authorization, sequence and session state.
[[nodiscard]] std::vector<std::byte> encode(const Message& message);
[[nodiscard]] std::optional<Message> decode(std::span<const std::byte> bytes);
[[nodiscard]] bool reliable(const Message& message) noexcept;

} // namespace kinetik::network
