#include <kinetik/rendering/vulkan_validation.hpp>

#include "viewport.hpp"

#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QTest>
#include <QTimer>
#include <QVariant>
#include <QVulkanInstance>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <print>
#include <string_view>
#include <system_error>

namespace {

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
    auto* button = window.findChild<QQuickItem*>(QStringLiteral("dimControl"));
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!button || !viewport || !window.isExposed()) {
        return false;
    }
    const auto buttonCenter = button->mapToScene({button->width() / 2, button->height() / 2});
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, buttonCenter.toPoint());
    const bool buttonAcceptedInput = window.property("dimmed").toBool() && button->hasActiveFocus();
    const auto viewportCenter = viewport->mapToScene({viewport->width() / 2, viewport->height() / 2});
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, viewportCenter.toPoint());
    const bool viewportAcceptedFocus = viewport->hasActiveFocus();
    QTest::keyClick(&window, Qt::Key_D);
    const bool viewportAcceptedKey = !window.property("dimmed").toBool();
    const bool initialDebugDraw = viewport->debugDraw();
    QTest::keyClick(&window, Qt::Key_F3);
    const bool debugDrawChanged = viewport->debugDraw() != initialDebugDraw;
    QTest::keyClick(&window, Qt::Key_F3);
    const bool debugDrawRestored = viewport->debugDraw() == initialDebugDraw;
    qInfo("input_button=%d input_viewport_focus=%d input_viewport_key=%d",
          buttonAcceptedInput, viewportAcceptedFocus, viewportAcceptedKey);
    qInfo("input_debug_draw=%d", debugDrawChanged && debugDrawRestored);
    return buttonAcceptedInput && viewportAcceptedFocus && viewportAcceptedKey && debugDrawChanged && debugDrawRestored;
}

bool exerciseWindow(QQuickWindow& window)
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

    if (!waitForFrames("startup") || !exerciseInput(window)) {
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

    int result;
    {
        QQmlApplicationEngine engine;
        engine.setInitialProperties({{QStringLiteral("debugDraw"), app.arguments().contains("--debug-draw")}});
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
        if (app.arguments().contains("--exercise")) {
            QTimer::singleShot(0, window, [window] {
                const bool passed = exerciseWindow(*window);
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
