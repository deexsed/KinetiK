#pragma once

#include "match_title.hpp"

#include <kinetik/rendering/debug_draw.hpp>

#include <vector>

namespace kinetik::sandbox {

// Input comes from the accepted server snapshot. Output positions are in native
// drawable pixels, independent of the scale used to render the 3D scene.
[[nodiscard]] std::vector<rendering::DebugVertex> matchHud(const MatchView& view, unsigned width,
                                                           unsigned height, float displayScale);

} // namespace kinetik::sandbox
