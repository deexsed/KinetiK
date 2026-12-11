#include "workspace_settings.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QTemporaryDir>

#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using kinetik::studio::WorkspaceState;
using kinetik::studio::loadWorkspace;
using kinetik::studio::saveWorkspace;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

} // namespace

int main(int argc, char** argv)
try {
    const QCoreApplication application{argc, argv};
    const QTemporaryDir directory;
    require(directory.isValid(), "Cannot create temporary workspace settings directory");
    const auto file = directory.filePath(QStringLiteral("Настройки Студии.ini"));
    const WorkspaceState expected{QSize{1172, 684}, false, true};
    {
        QSettings settings{file, QSettings::IniFormat};
        require(loadWorkspace(settings) == WorkspaceState{}, "Missing settings use defaults");
        settings.setValue(QStringLiteral("other/key"), 123);
        require(saveWorkspace(settings, expected), "Saving workspace settings fails");
    }
    {
        QSettings settings{file, QSettings::IniFormat};
        require(loadWorkspace(settings) == expected, "Workspace settings fail roundtrip");
        require(settings.value(QStringLiteral("other/key")).toInt() == 123, "Unrelated settings changed");
        require(!saveWorkspace(settings, WorkspaceState{QSize{719, 420}, true, false}), "Accepted undersized window");
        require(!saveWorkspace(settings, WorkspaceState{QSize{960, 16'385}, true, false}), "Accepted oversized window");
        require(loadWorkspace(settings) == expected, "Invalid save partially updates valid settings");
        require(saveWorkspace(settings, WorkspaceState{kinetik::studio::minimumWorkspaceWindowSize, false, true}),
                "Rejected minimum supported window size");
        settings.setValue(QStringLiteral("workspace/windowSize"), QSizeF{1200.5, 800.5});
        require(loadWorkspace(settings).windowSize == WorkspaceState{}.windowSize,
                "Non-integral dimensions use defaults");
        settings.setValue(QStringLiteral("workspace/windowSize"), QStringLiteral("arbitrary text"));
        settings.setValue(QStringLiteral("workspace/guides"), QStringLiteral("0"));
        settings.setValue(QStringLiteral("workspace/snap"), QStringLiteral("true"));
        const auto partiallyInvalid = loadWorkspace(settings);
        require(partiallyInvalid.windowSize == WorkspaceState{}.windowSize && partiallyInvalid.guides && partiallyInvalid.snap,
                "Invalid fields should use individual defaults");
        settings.setValue(QStringLiteral("workspace/guides"), QStringLiteral("false"));
        settings.setValue(QStringLiteral("workspace/snap"), QStringLiteral("yes"));
        require(!loadWorkspace(settings).guides && !loadWorkspace(settings).snap, "Workspace boolean validation failed");
    }

    const auto inaccessible = directory.filePath(QStringLiteral("Каталог вместо файла.ini"));
    require(QDir{}.mkdir(inaccessible), "Cannot prepare unavailable settings destination");
    QSettings invalidSettings{inaccessible, QSettings::IniFormat};
    require(!saveWorkspace(invalidSettings, expected), "Save reported success despite a settings I/O failure");
    require(loadWorkspace(invalidSettings) == WorkspaceState{}, "Settings status failure did not restore defaults");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
