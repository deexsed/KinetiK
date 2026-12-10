#include <kinetik/rendering/vulkan_validation.hpp>

#include "viewport.hpp"

#include <QDebug>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QTimer>
#include <QVariant>
#include <QVulkanInstance>

#include <cstdlib>
#include <exception>

int main(int argc, char** argv) try
{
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
                          << "primary_screen=" << QGuiApplication::primaryScreen()->name();
        QTimer samples;
        if (app.arguments().contains("--exercise")) {
            QObject::connect(&samples, &QTimer::timeout, window, &QQuickWindow::update);
            samples.start(16);
            QTimer::singleShot(400, window, [window] { window->setProperty("dimmed", true); });
            QTimer::singleShot(800, window, [window] { window->resize(720, 420); });
            QTimer::singleShot(1600, window, &QQuickWindow::hide);
            QTimer::singleShot(2400, window, &QQuickWindow::show);
            QTimer::singleShot(4000, window, &QQuickWindow::close);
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
