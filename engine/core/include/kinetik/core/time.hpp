#pragma once

#include <chrono>
#include <cstdint>
#include <ratio>

namespace kinetik::core {

// Use for elapsed real time and deadlines within this process.
using MonotonicClock = std::chrono::steady_clock;

// Simulation time is an integer count of exact 1/60-second ticks, with a
// separate origin per world. Convert the full duration at clock boundaries.
using SimulationTicks = std::chrono::duration<std::uint64_t, std::ratio<1, 60>>;
inline constexpr SimulationTicks simulationStep{1};

// Floating-point seconds for physics APIs that take a fixed step as float.
inline constexpr float simulationStepSeconds = std::chrono::duration<float>{simulationStep}.count();

} // namespace kinetik::core
