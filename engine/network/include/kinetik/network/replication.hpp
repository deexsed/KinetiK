#pragma once

#include <kinetik/network/presentation.hpp>
#include <kinetik/serialization/map_package.hpp>

namespace kinetik::network {

// IDs are one-based indices in the immutable, canonical KMAP entity table.
// Zero denotes a spectator. The first kinematic body is the local test seat.
struct Roster {
    explicit Roster(const serialization::MapPackage& map);
    std::vector<NetworkId> actors;
    NetworkId seat{};
    [[nodiscard]] bool matches(const Snapshot& snapshot) const noexcept;
};

// Per connection. Consume at most one sequence per server tick. A missing
// sequence becomes neutral once it leaves the redundant input history.
class InputQueue {
public:
    void receive(const Input& input);
    [[nodiscard]] Command consume();
    [[nodiscard]] std::uint32_t processed() const noexcept { return processed_; }
    [[nodiscard]] std::uint64_t duplicates() const noexcept { return duplicates_; }
    [[nodiscard]] std::uint64_t rejected() const noexcept { return rejected_; }
    [[nodiscard]] std::uint64_t gaps() const noexcept { return gaps_; }

private:
    std::array<Command, inputWindow> queue_{};
    std::uint32_t processed_{};
    std::uint32_t latest_{};
    std::uint64_t duplicates_{}, rejected_{}, gaps_{};
};

} // namespace kinetik::network
