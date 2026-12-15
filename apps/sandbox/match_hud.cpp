#include "match_hud.hpp"
#include "hud_font.hpp"
#include "team_colors.hpp"

#include <cmath>
#include <string_view>
#include <utility>

namespace kinetik::sandbox {
namespace {
using Color = std::array<float, 4>;
constexpr Color panel{0.005f, 0.011f, 0.023f, 0.93f};
constexpr Color inset{0.03f, 0.05f, 0.08f, 0.96f};
constexpr Color white{0.95f, 0.97f, 1, 1};
constexpr Color muted{0.52f, 0.65f, 0.77f, 1};
constexpr Color danger{1, 0.16f, 0.1f, 1};

struct Canvas {
    std::vector<rendering::DebugVertex> vertices;

    void rect(int x, int y, int w, int h, Color color)
    {
        if (w <= 0 || h <= 0) return;
        const auto vertex = [color](int px, int py) -> rendering::DebugVertex {
            return {{static_cast<float>(px), static_cast<float>(py), 0}, color};
        };
        const auto a = vertex(x, y);
        const auto b = vertex(x + w, y);
        const auto c = vertex(x + w, y + h);
        const auto d = vertex(x, y + h);
        vertices.insert(vertices.end(), {a, b, c, a, c, d});
    }

    void text(int center, int y, int scale, std::string_view value, Color color)
    {
        int x = center - (static_cast<int>(value.size()) * 6 - 1) * scale / 2;
        for (const char ch : value) {
            int top = y;
            for (const auto bits : hudGlyph(ch)) {
                // Emit one quad for each contiguous horizontal run of ink.
                int start = 0;
                for (int col = 0; col <= 5; ++col) {
                    if (col < 5 && (bits & (16 >> col))) continue;
                    if (col > start) rect(x + start * scale, top, (col - start) * scale, scale, color);
                    start = col + 1;
                }
                top += scale;
            }
            x += 6 * scale;
        }
    }
};

std::string clockText(unsigned seconds)
{
    return std::format("{}:{:02}", seconds / 60, seconds % 60);
}
} // namespace

std::vector<rendering::DebugVertex> matchHud(const MatchView& view, unsigned width, unsigned height, float displayScale)
{
    using network::MatchPhase;
    if (!width || !height) return {};
    const int w = static_cast<int>(width);
    const int h = static_cast<int>(height);
    const int center = w / 2;
    const int desired = static_cast<int>(std::round(std::max(h / 360.0f,
        2.0f * (std::isfinite(displayScale) ? std::clamp(displayScale, 1.0f, 4.0f) : 1.0f))));
    const int u = std::min({desired, w / 184, h / 104});
    Canvas canvas;
    canvas.vertices.reserve(4096);
    if (u == 0) {
        // Preserve readable one-pixel strokes even in the smallest supported window.
        if (w >= 64 && h >= 64) {
            canvas.rect(center - 31, 1, 62, 29, panel);
            canvas.text(center - 15, 3, 1, std::to_string(view.scores[0]), teamColors[0]);
            canvas.text(center + 15, 3, 1, std::to_string(view.scores[1]), teamColors[1]);
            canvas.text(center, 12, 1, clockText(view.seconds), white);
            canvas.text(center, 21, 1, std::format("LIMIT {}", view.scoreLimit), muted);
            auto status = matchResult(view, true);
            if (view.phase == MatchPhase::waiting) status = "WAIT";
            if (view.phase == MatchPhase::playing) {
                status = view.respawnSeconds ? "IN " + clockText(view.respawnSeconds)
                                             : std::string{contactLabel(view.feedback)};
            }
            if (view.waitingForSpawn) status = "SPAWN WAIT";
            if (!status.empty()) {
                canvas.rect(center - 31, h - 29, 62, 13, panel);
                canvas.text(center, h - 26, 1, status, white);
            }
            auto label = view.team ? std::format("T{} HP {}", *view.team + 1, view.health) : "SPECTATOR";
            if (const auto effects = effectLabel(view, true); view.team && !effects.empty()) {
                label = std::format("T{} {} {}", *view.team + 1, view.health, effects);
            }
            if (view.phase == MatchPhase::finished) label = finishReason(view, true);
            canvas.rect(center - 31, h - 15, 62, 13, panel);
            canvas.text(center, h - 12, 1, label, muted);
        }
        return std::move(canvas.vertices);
    }

    const int top = 5 * u;
    canvas.rect(center - 88 * u, top, 176 * u, 29 * u, panel);
    canvas.rect(center - 34 * u, top, 68 * u, 29 * u, inset);
    for (unsigned i = 0; i < 2; ++i) {
        const auto x = center + (i ? 61 : -61) * u;
        const auto mine = view.team && *view.team == i;
        canvas.rect(x - 27 * u, top, 54 * u, u, teamColors[i]);
        canvas.text(x, top + 3 * u, u, std::format("TEAM {}", i + 1), teamColors[i]);
        canvas.text(x, top + 12 * u, 2 * u, std::to_string(view.scores[i]), white);
        if (mine) canvas.rect(x - 9 * u, top + 28 * u, 18 * u, u, teamColors[i]);
    }
    canvas.text(center, top + 3 * u, 2 * u, clockText(view.seconds),
                view.seconds <= 10 && view.phase == MatchPhase::playing ? danger : white);
    canvas.text(center, top + 20 * u, u, std::format("LIMIT {}", view.scoreLimit), muted);

    auto status = matchResult(view);
    if (view.phase == MatchPhase::waiting) status = "WAITING FOR PLAYERS";
    if (view.waitingForSpawn) status = "WAITING FOR SPAWN";
    if (view.respawnSeconds) status = "RESPAWN IN " + clockText(view.respawnSeconds);
    if (view.feedback != network::ContactFeedback::none) status = contactLabel(view.feedback);
    if (!status.empty()) {
        const int y = top + 31 * u;
        // Keep feedback above the centre of the action even at high DPI.
        // The panel has 3u padding on each side of the seven glyph rows.
        const int padding = 3 * u;
        const int available = h / 2 - 2 * u - y - 2 * padding;
        const int scale = std::min(status.size() <= 12 ? 2 * u : u, available / 7);
        const int half = (static_cast<int>(status.size()) * 3 + 4) * scale;
        canvas.rect(center - half, y, 2 * half, 7 * scale + 2 * padding, panel);
        canvas.text(center, y + padding, scale, status, white);
    }

    if (view.phase == MatchPhase::finished || !view.team) {
        const auto label = view.phase == MatchPhase::finished
            ? finishReason(view) : "SPECTATOR";
        canvas.rect(center - 39 * u, h - 20 * u, 78 * u, 14 * u, panel);
        canvas.text(center, h - 17 * u, u, label, muted);
    } else {
        const int x = center - 52 * u;
        const int y = h - 26 * u;
        const auto color = view.health <= 25 ? danger : teamColors[*view.team];
        if (const auto effects = effectLabel(view); !effects.empty()) {
            canvas.rect(x + 10 * u, y - 15 * u, 84 * u, 13 * u, inset);
            canvas.text(center, y - 12 * u, u, effects, white);
        }
        canvas.rect(x, y, 104 * u, 20 * u, panel);
        canvas.text(x + 22 * u, y + 3 * u, u, std::format("TEAM {}", *view.team + 1), teamColors[*view.team]);
        canvas.text(x + 81 * u, y + 3 * u, u, std::format("{} HP", view.health), white);
        canvas.rect(x + 4 * u, y + 13 * u, 96 * u, 4 * u, inset);
        canvas.rect(x + 4 * u, y + 13 * u, (96 * u * static_cast<int>(view.health) + 50) / 100, 4 * u, color);
    }
    return std::move(canvas.vertices);
}

} // namespace kinetik::sandbox
