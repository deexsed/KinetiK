#pragma once

#include <QSize>

class QSettings;

namespace kinetik::studio {

inline constexpr QSize minimumWorkspaceWindowSize{720, 420};

struct WorkspaceState {
    // Window client area in logical pixels. Placement belongs to the application.
    QSize windowSize{960, 540};
    bool guides{true};
    bool snap{false};

    [[nodiscard]] bool operator==(const WorkspaceState&) const = default;
};

// The caller owns the settings location and uses this object on its owning thread.
// Missing or invalid values use per-field defaults. An I/O or format error uses all defaults.
[[nodiscard]] WorkspaceState loadWorkspace(const QSettings& settings);

// Validates the state before changing settings. Returns false if validation or sync fails.
[[nodiscard]] bool saveWorkspace(QSettings& settings, const WorkspaceState& state);

} // namespace kinetik::studio
