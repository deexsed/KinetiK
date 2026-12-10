#include <kinetik/rendering/vulkan_validation.hpp>

#include "studio_document.hpp"
#include "viewport.hpp"

#include <QDebug>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QTest>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariant>
#include <QVulkanInstance>
#include <QWheelEvent>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <print>
#include <string_view>
#include <system_error>

namespace {

void clickItem(QQuickWindow& window, const QQuickItem& item)
{
    const auto center = item.mapToScene({item.width() / 2, item.height() / 2});
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, center.toPoint());
}

void writeQtMessage(QtMsgType level, const QMessageLogContext& context, const QString& message)
{
    const auto text = qFormatLogMessage(level, context, message).toUtf8();
    const std::string_view bytes{text.constData(), static_cast<std::size_t>(text.size())};
    try {
        std::println(stderr, "{}", bytes);
    } catch (const std::system_error&) {
        std::fwrite(bytes.data(), 1, bytes.size(), stderr);
        std::fputc('\n', stderr);
    }
}

bool exerciseInput(QQuickWindow& window)
{
    auto* button = window.findChild<QQuickItem*>(QStringLiteral("guideControl"));
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!button || !viewport || !window.isExposed()) {
        return false;
    }
    const bool initialDebugDraw = viewport->debugDraw();
    clickItem(window, *button);
    const bool buttonAcceptedInput = viewport->debugDraw() != initialDebugDraw;
    clickItem(window, *viewport);
    const bool viewportAcceptedFocus = viewport->hasActiveFocus();
    QTest::keyClick(&window, Qt::Key_F3);
    const bool viewportAcceptedKey = viewport->debugDraw() == initialDebugDraw;
    qInfo("input_button=%d input_viewport_focus=%d input_viewport_key=%d",
          buttonAcceptedInput, viewportAcceptedFocus, viewportAcceptedKey);
    return buttonAcceptedInput && viewportAcceptedFocus && viewportAcceptedKey;
}

bool exerciseDocument(QQuickWindow& window, StudioDocument& document)
{
    const auto mouse = [&](const char* objectName) {
        auto* item = window.findChild<QQuickItem*>(QString::fromLatin1(objectName));
        if (!item || !item->isEnabled() || !item->isVisible()) {
            qCritical("Studio document control unavailable: %s", objectName);
            return false;
        }
        clickItem(window, *item);
        return true;
    };
    if (!document.newScene() || !mouse("createEntityControl") || document.rowCount() != 1) {
        return false;
    }
    const auto parent = document.selectedId();
    if (parent.isEmpty() || !mouse("createChildControl") || document.rowCount() != 2 ||
        document.selectedParentId() != parent) {
        return false;
    }
    const auto child = document.selectedId();
    if (!mouse("positionX")) {
        return false;
    }
    QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
    for (const auto key : {Qt::Key_1, Qt::Key_Period, Qt::Key_2, Qt::Key_5}) {
        QTest::keyClick(&window, key);
    }
    if (!mouse("applyPositionControl") || document.selectedPosition().x() != 1.25f || !document.dirty()) {
        return false;
    }
    if (!mouse("undoControl") || document.selectedPosition().x() != 0.0f || !mouse("redoControl") ||
        document.selectedPosition().x() != 1.25f) {
        return false;
    }
    const QTemporaryDir directory;
    const auto file = QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка сцены.json")));
    if (!directory.isValid() || !document.saveScene(file) || document.dirty() || !document.openScene(file)) {
        return false;
    }
    document.setSelectedId(child);
    const bool passed = document.rowCount() == 2 && document.selectedParentId() == parent &&
                        document.selectedPosition().x() == 1.25f && document.selectedWorldPosition().has_value();
    qInfo("document_create_edit_undo_save_open=%d", passed);
    return passed;
}

bool exerciseCamera(QQuickWindow& window)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport) {
        return false;
    }
    const auto center = viewport->mapToScene({viewport->width() / 2, viewport->height() / 2}).toPoint();
    const auto drag = [&](Qt::MouseButton button, const QPoint& movement) {
        QTest::mousePress(&window, button, Qt::NoModifier, center);
        QTest::mouseMove(&window, center + movement);
        QTest::mouseRelease(&window, button, Qt::NoModifier, center + movement);
    };
    const auto initial = viewport->camera();
    drag(Qt::RightButton, {63, 41});
    const auto orbited = viewport->camera();
    drag(Qt::MiddleButton, {24, -18});
    const auto panned = viewport->camera();
    QWheelEvent zoom{center, window.mapToGlobal(center), {}, {0, 120}, Qt::NoButton, Qt::NoModifier,
                     Qt::NoScrollPhase, false};
    QCoreApplication::sendEvent(&window, &zoom);
    const auto zoomed = viewport->camera();
    QTest::keyClick(&window, Qt::Key_Home);
    const bool reset = viewport->camera() == initial;
    drag(Qt::RightButton, {63, 41});
    QTest::keyClick(&window, Qt::Key_F);
    const bool framed = viewport->camera() != orbited;
    const bool passed = orbited != initial && panned != orbited && zoomed != panned && reset && framed;
    qInfo("camera_orbit_pan_zoom_reset_frame=%d", passed);
    return passed;
}

bool exerciseTranslation(QQuickWindow& window, StudioDocument& document)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    auto* snapControl = window.findChild<QQuickItem*>(QStringLiteral("gridSnapControl"));
    if (!viewport || !snapControl) {
        return false;
    }
    const auto handles = viewport->translationHandles();
    if (!handles[0]) {
        qCritical("Studio translation handle is unavailable");
        return false;
    }
    const auto& axis = *handles[0];
    const QPointF start{axis.screenStart[0], axis.screenStart[1]};
    const QPointF arm{axis.screenEnd[0] - start.x(), axis.screenEnd[1] - start.y()};
    const auto press = viewport->mapToScene(start + 0.65 * arm).toPoint();
    const auto midpoint = viewport->mapToScene(start + 1.00 * arm).toPoint();
    const auto release = viewport->mapToScene(start + 1.38 * arm).toPoint();
    const auto point = [&](const QPoint& windowPoint) {
        const auto local = viewport->mapFromScene(windowPoint);
        return kinetik::studio::ScreenPoint{local.x(), local.y()};
    };
    const auto beginDrag = [&] { QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, press); };
    const auto finishDrag = [&] { QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, release); };
    const auto original = document.selectedPosition();
    beginDrag();
    QTest::mouseMove(&window, release);
    QObject previewObserver;
    unsigned previewFrames = 0;
    QObject::connect(&window, &QQuickWindow::frameSwapped, &previewObserver, [&] { ++previewFrames; },
                     Qt::QueuedConnection);
    const bool previewOnly = QTest::qWaitFor([&] { return previewFrames >= 4; }, 2500) &&
                             document.selectedPosition() == original && !document.dirty();
    QTest::keyClick(&window, Qt::Key_Escape);
    finishDrag();
    const bool cancelled = document.hasSelection() && document.selectedPosition() == original && !document.canUndo();

    beginDrag();
    QTest::mouseMove(&window, midpoint);
    QTest::mouseMove(&window, release);
    finishDrag();
    const auto freeDelta = kinetik::studio::translationDelta(axis, point(press), point(release), std::nullopt);
    const auto moved = document.selectedPosition();
    const bool freeMove = freeDelta && std::abs(*freeDelta) > 0.05 && document.dirty() &&
        std::abs(moved.x() - original.x() - *freeDelta) < 1e-5 && moved.y() == original.y() && moved.z() == original.z();
    const bool oneUndo = document.undo() && document.selectedPosition() == original && !document.canUndo();

    clickItem(window, *snapControl);
    beginDrag();
    QTest::mouseMove(&window, release);
    finishDrag();
    const auto snapped = document.selectedPosition();
    const auto snappedDelta = kinetik::studio::translationDelta(axis, point(press), point(release), 1.0);
    const bool snappedMove = viewport->gridSnap() && snappedDelta && snapped.x() != original.x() &&
        std::abs(snapped.x() - original.x() - *snappedDelta) < 1e-5 && snapped.x() == std::round(snapped.x());
    const bool snappedUndo = document.undo() && document.selectedPosition() == original && !document.canUndo() &&
        document.redo() && document.selectedPosition() == snapped;
    qInfo("gizmo_preview=%d cancel=%d translate=%d one_undo=%d snap=%d snap_undo=%d",
          previewOnly, cancelled, freeMove, oneUndo, snappedMove, snappedUndo);
    if (!previewOnly || !cancelled || !freeMove || !oneUndo || !snappedMove || !snappedUndo) {
        return false;
    }
    const QTemporaryDir directory;
    return directory.isValid() && document.saveScene(QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка привязки.json"))));
}

bool exerciseWindow(QQuickWindow& window, StudioDocument& document)
{
    unsigned frames = 0;
    unsigned invalidations = 0;
    QTimer updates;
    QObject::connect(&updates, &QTimer::timeout, &window, &QQuickWindow::update);
    QObject::connect(&window, &QQuickWindow::frameSwapped, &updates, [&] { ++frames; },
                     Qt::QueuedConnection);
    QObject::connect(&window, &QQuickWindow::sceneGraphInvalidated, &updates, [&] { ++invalidations; },
                     Qt::QueuedConnection);
    updates.start(16);

    const QDeadlineTimer deadline{30'000};
    const auto waitForFrames = [&](const char* phase) {
        const auto target = frames + 12;
        if (!QTest::qWaitFor([&] { return frames >= target && window.isExposed(); }, deadline)) {
            qCritical("Studio did not present frames during %s", phase);
            return false;
        }
        return true;
    };
    const auto hide = [&] {
        const auto previous = invalidations;
        window.hide();
        return QTest::qWaitFor([&] { return invalidations > previous && !window.isExposed(); }, deadline);
    };

    if (!waitForFrames("startup") || !exerciseInput(window) || !exerciseDocument(window, document) ||
        !waitForFrames("document edits") || !exerciseCamera(window) || !waitForFrames("camera navigation") ||
        !exerciseTranslation(window, document) || !waitForFrames("gizmo translation")) {
        qCritical("Studio input exercise failed");
        return false;
    }
    window.resize(720, 420);
    if (!waitForFrames("resize") || !hide()) {
        qCritical("Studio failed to resize or release the hidden scene graph");
        return false;
    }
    window.show();
    if (!waitForFrames("show") || !hide()) {
        qCritical("Studio failed to reopen or release the scene graph before destruction");
        return false;
    }
    window.destroy();
    if (window.handle()) {
        qCritical("Studio native window destruction failed");
        return false;
    }
    window.show();
    const bool recreated = waitForFrames("native window recreation") && window.handle();
    qInfo("window_recreated=%d", recreated);
    return recreated;
}

}

int main(int argc, char** argv) try
{
    qInstallMessageHandler(writeQtMessage);
    const QGuiApplication app{argc, argv};
    QGuiApplication::setWindowIcon(QIcon{QStringLiteral(":/studio/branding/studio-app.png")});
    QCommandLineParser parser;
    parser.addHelpOption();
    const QCommandLineOption exerciseOption{QStringLiteral("exercise"), QStringLiteral("Run the Studio input and lifecycle checks")};
    const QCommandLineOption debugOption{QStringLiteral("debug-draw"), QStringLiteral("Show viewport guides")};
    const QCommandLineOption sceneOption{QStringLiteral("scene"), QStringLiteral("Open an existing scene"), QStringLiteral("file")};
    parser.addOptions({exerciseOption, debugOption, sceneOption});
    parser.process(app);
    QVulkanInstance instance;
    instance.setApiVersion({1, 3});
    instance.setFlags(QVulkanInstance::NoDebugOutputRedirect);
    instance.setLayers({"VK_LAYER_KHRONOS_validation"});
    instance.setExtensions({VK_EXT_DEBUG_UTILS_EXTENSION_NAME});
    if (!instance.supportedLayers().contains("VK_LAYER_KHRONOS_validation") || !instance.create()) {
        qCritical("Vulkan validation instance failed (%d)", instance.errorCode());
        return EXIT_FAILURE;
    }
    const kinetik::rendering::VulkanValidation validation{instance.vkInstance()};
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
    qmlRegisterType<Viewport>("KinetiK", 1, 0, "VulkanViewport");
    qmlRegisterUncreatableType<StudioDocument>("KinetiK", 1, 0, "StudioDocument", QStringLiteral("Owned by Studio"));
    StudioDocument document;
    if (parser.isSet(sceneOption) && !document.openScene(QUrl::fromLocalFile(QFileInfo{parser.value(sceneOption)}.absoluteFilePath()))) {
        qCritical().noquote() << document.errorMessage();
        return EXIT_FAILURE;
    }

    int result;
    {
        QQmlApplicationEngine engine;
        engine.setInitialProperties({{QStringLiteral("debugDraw"), parser.isSet(debugOption) || !parser.isSet(exerciseOption)},
                                     {QStringLiteral("document"), QVariant::fromValue(&document)}});
        engine.load(QUrl{"qrc:/Main.qml"});
        auto* window = engine.rootObjects().isEmpty() ? nullptr
            : qobject_cast<QQuickWindow*>(engine.rootObjects().front());
        if (!window) {
            return EXIT_FAILURE;
        }
        window->setPersistentGraphics(false);
        window->setPersistentSceneGraph(false);
        window->setVulkanInstance(&instance);
        for (auto* screen : QGuiApplication::screens()) {
            if (screen != QGuiApplication::primaryScreen()) {
                window->setScreen(screen);
                window->setPosition(screen->availableGeometry().center() -
                                    QPoint{window->width() / 2, window->height() / 2});
                break;
            }
        }
        window->show();
        qInfo().noquote() << "screen=" << window->screen()->name()
                          << "primary_screen=" << QGuiApplication::primaryScreen()->name()
                          << "device_pixel_ratio=" << window->effectiveDevicePixelRatio();
        if (parser.isSet(exerciseOption)) {
            QTimer::singleShot(0, window, [window, &document] {
                const bool passed = exerciseWindow(*window, document);
                window->close();
                QCoreApplication::exit(passed ? EXIT_SUCCESS : EXIT_FAILURE);
            });
        }
        result = app.exec();
    }
    const auto errors = validation.errors();
    qInfo("validation_errors=%u", errors);
    return errors == 0 ? result : EXIT_FAILURE;
} catch (const std::exception& error) {
    qCritical("%s", error.what());
    return EXIT_FAILURE;
}
