#include "workspace_settings.hpp"

#include <QMetaType>
#include <QSettings>
#include <QVariant>

namespace kinetik::studio {
namespace {

constexpr auto windowSizeKey = QLatin1StringView{"workspace/windowSize"};
constexpr auto guidesKey = QLatin1StringView{"workspace/guides"};
constexpr auto snapKey = QLatin1StringView{"workspace/snap"};
constexpr int maximumWindowDimension = 16'384;

bool validWindowSize(const QSize& size)
{
    return size.width() >= minimumWorkspaceWindowSize.width() &&
           size.height() >= minimumWorkspaceWindowSize.height() &&
           size.width() <= maximumWindowDimension && size.height() <= maximumWindowDimension;
}

bool readBool(const QVariant& value, bool fallback)
{
    if (value.metaType().id() == QMetaType::Bool) {
        return value.toBool();
    }
    // INI settings represent booleans as text when read in another process.
    if (value.metaType().id() == QMetaType::QString) {
        const auto text = value.toString();
        if (text == QLatin1StringView{"true"}) {
            return true;
        }
        if (text == QLatin1StringView{"false"}) {
            return false;
        }
    }
    return fallback;
}

} // namespace

WorkspaceState loadWorkspace(const QSettings& settings)
{
    WorkspaceState result;
    const auto storedSize = settings.value(windowSizeKey);
    if (storedSize.metaType().id() == QMetaType::QSize && validWindowSize(storedSize.toSize())) {
        result.windowSize = storedSize.toSize();
    }
    result.guides = readBool(settings.value(guidesKey), result.guides);
    result.snap = readBool(settings.value(snapKey), result.snap);
    return settings.status() == QSettings::NoError ? result : WorkspaceState{};
}

bool saveWorkspace(QSettings& settings, const WorkspaceState& state)
{
    if (!validWindowSize(state.windowSize) || settings.status() != QSettings::NoError) {
        return false;
    }
    settings.setValue(windowSizeKey, state.windowSize);
    settings.setValue(guidesKey, state.guides);
    settings.setValue(snapKey, state.snap);
    settings.sync();
    return settings.status() == QSettings::NoError;
}

} // namespace kinetik::studio
