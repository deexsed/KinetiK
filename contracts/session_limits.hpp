#pragma once

#include <cstddef>
#include <cstdint>

namespace kinetik::contracts {

// The 32-seat stress harness uses separate Linux binaries and cannot connect
// to the shipping protocol. Production limits do not depend on input data.
#ifdef KINETIK_STRESS_32
inline constexpr std::uint8_t protocolVersion = 0xf8;
inline constexpr std::size_t maxSeats = 32;
#else
inline constexpr std::uint8_t protocolVersion = 8;
inline constexpr std::size_t maxSeats = 16;
#endif

} // namespace kinetik::contracts
