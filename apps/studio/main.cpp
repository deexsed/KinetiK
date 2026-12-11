#include <kinetik/rendering/vulkan_validation.hpp>

#include "asset_browser.hpp"
#include "studio_document.hpp"
#include "viewport.hpp"
#include "workspace_settings.hpp"

#include <QDebug>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariant>
#include <QVulkanInstance>
#include <QWheelEvent>

#include <cmath>
#include <numbers>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <optional>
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
    // Selection changes the inspector layout. Click the field after Qt has
    // presented that layout so the test uses the same hit target as the user.
    QSignalSpy settled{&window, &QQuickWindow::frameSwapped};
    window.update();
    if (settled.isEmpty() && !settled.wait(2'000)) {
        qCritical("Studio did not present the selected entity inspector");
        return false;
    }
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

bool waitForPreview(QQuickWindow& window)
{
    unsigned frames = 0;
    QObject observer;
    QObject::connect(&window, &QQuickWindow::frameSwapped, &observer, [&] { ++frames; }, Qt::QueuedConnection);
    return QTest::qWaitFor([&] { return frames >= 4; }, 2500);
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
    const bool previewOnly = waitForPreview(window) &&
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

bool chooseTransformTool(QQuickWindow& window, Viewport& viewport, const char* control, Viewport::TransformTool tool)
{
    auto* button = window.findChild<QQuickItem*>(QString::fromLatin1(control));
    if (!button || !button->isEnabled()) {
        return false;
    }
    clickItem(window, *button);
    return viewport.transformTool() == tool && button->property("checked").toBool();
}

bool exerciseRotation(QQuickWindow& window, StudioDocument& document)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport || !chooseTransformTool(window, *viewport, "rotateToolControl", Viewport::TransformTool::Rotate)) {
        return false;
    }
    const auto toLocal = [&](const QPoint& windowPoint) {
        const auto p = viewport->mapFromScene(windowPoint);
        return kinetik::studio::ScreenPoint{p.x(), p.y()};
    };
    const auto toWindow = [&](const kinetik::studio::ScreenPoint& point) {
        return viewport->mapToScene({point[0], point[1]}).toPoint();
    };
    const auto rings = viewport->rotationHandles();
    for (const auto& ring : rings) {
        if (!ring) {
            continue;
        }
        const auto samples = ring->screenPoints.size() - 1;
        for (std::size_t index = 0; index < samples; ++index) {
            const auto press = toWindow(ring->screenPoints[index]);
            const auto release = toWindow(ring->screenPoints[(index + 7) % samples]);
            const auto hit = kinetik::studio::pickRotationHandle(rings, toLocal(press));
            if (!hit || hit->axis != ring->axis) {
                continue;
            }
            const auto angle = kinetik::studio::rotationDelta(*hit, toLocal(press), toLocal(release));
            if (!angle || std::abs(*angle) < 0.5 || std::abs(*angle) > 1.4) {
                continue;
            }
            const auto original = document.selectedRotation();
            const auto position = document.selectedPosition();
            const auto scale = document.selectedScale();
            const auto drag = [&] {
                QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, press);
                QTest::mouseMove(&window, release);
            };
            const auto finish = [&] { QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, release); };
            drag();
            const bool preview = waitForPreview(window) && document.selectedRotation() == original && !document.dirty();
            QTest::keyClick(&window, Qt::Key_Escape);
            finish();
            const bool cancelled = document.hasSelection() && document.selectedRotation() == original && !document.dirty();
            drag();
            finish();
            auto axis = QVector3D{};
            axis[static_cast<int>(hit->axis)] = 1.0f;
            const auto expected = (original * QQuaternion::fromAxisAndAngle(axis,
                static_cast<float>(*angle * 180.0 / std::numbers::pi))).normalized();
            const auto rotated = document.selectedRotation();
            const bool committed = rotated != original && document.dirty() && document.selectedPosition() == position &&
                document.selectedScale() == scale && std::abs(QQuaternion::dotProduct(rotated, expected)) > 0.99999f;
            const bool history = document.undo() && document.selectedRotation() == original && !document.dirty() &&
                               document.redo() && document.selectedRotation() == rotated;
            qInfo("rotate_preview=%d cancel=%d commit=%d undo_redo=%d", preview, cancelled, committed, history);
            return preview && cancelled && committed && history;
        }
    }
    qCritical("No rotation ring could be exercised at the current camera angle");
    return false;
}

bool exerciseScale(QQuickWindow& window, StudioDocument& document)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport || !chooseTransformTool(window, *viewport, "scaleToolControl", Viewport::TransformTool::Scale)) {
        return false;
    }
    const auto toLocal = [&](const QPoint& windowPoint) {
        const auto p = viewport->mapFromScene(windowPoint);
        return kinetik::studio::ScreenPoint{p.x(), p.y()};
    };
    const auto handles = viewport->translationHandles();
    for (const auto& handle : handles) {
        if (!handle) {
            continue;
        }
        const QPointF start{handle->screenStart[0], handle->screenStart[1]};
        const QPointF arm{handle->screenEnd[0] - start.x(), handle->screenEnd[1] - start.y()};
        const auto press = viewport->mapToScene(start + 0.90 * arm).toPoint();
        const auto release = viewport->mapToScene(start + 1.55 * arm).toPoint();
        const auto hit = kinetik::studio::pickTranslationHandle(handles, toLocal(press));
        if (!hit || handle->axis != hit->axis) {
            continue;
        }
        const auto factor = kinetik::studio::scaleFactor(*hit, toLocal(press), toLocal(release));
        if (!factor || *factor < 1.2 || *factor > 3.0) {
            continue;
        }
        const auto rotation = document.selectedRotation();
        const auto position = document.selectedPosition();
        const auto original = document.selectedScale();
        const auto drag = [&] {
            QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, press);
            QTest::mouseMove(&window, release);
        };
        const auto finish = [&] { QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, release); };
        drag();
        const bool preview = waitForPreview(window) && document.selectedScale() == original;
        QTest::keyClick(&window, Qt::Key_Escape);
        finish();
        const bool cancelled = document.hasSelection() && document.selectedScale() == original;
        drag();
        finish();
        auto expected = original;
        expected[static_cast<int>(hit->axis)] *= static_cast<float>(*factor);
        const auto scaled = document.selectedScale();
        const bool committed = (scaled - expected).length() < 1e-5f && document.selectedPosition() == position &&
                               document.selectedRotation() == rotation;
        const bool history = document.undo() && document.selectedScale() == original && document.selectedRotation() == rotation &&
                           document.redo() && document.selectedScale() == scaled;
        qInfo("scale_preview=%d cancel=%d commit=%d undo_redo=%d", preview, cancelled, committed, history);
        const QTemporaryDir directory;
        return preview && cancelled && committed && history && directory.isValid() &&
               document.saveScene(QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка трансформации.json"))));
    }
    qCritical("No scale handle could be exercised at the current camera angle");
    return false;
}

bool exerciseInspector(QQuickWindow& window, StudioDocument& document)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport) {
        return false;
    }
    const auto edit = [&](const char* fieldName, const char* actionName, std::initializer_list<Qt::Key> keys) {
        auto* field = window.findChild<QQuickItem*>(QString::fromLatin1(fieldName));
        auto* action = window.findChild<QQuickItem*>(QString::fromLatin1(actionName));
        if (!field || !action || !field->isVisible() || !field->isEnabled()) {
            return false;
        }
        clickItem(window, *field);
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        for (const auto key : keys) {
            QTest::keyClick(&window, key);
        }
        if (!action->isEnabled()) {
            return false;
        }
        clickItem(window, *action);
        return true;
    };
    const auto originalRotation = document.selectedRotation();
    const auto originalScale = document.selectedScale();
    const bool rotated = chooseTransformTool(window, *viewport, "rotateToolControl", Viewport::TransformTool::Rotate) &&
        edit("rotationZ", "applyRotationControl", {Qt::Key_4, Qt::Key_5}) &&
        std::abs(document.selectedRotationDegrees().z() - 45.0f) < 0.01f && document.selectedScale() == originalScale;
    const auto rotation = document.selectedRotation();
    const bool rotationHistory = rotated && document.undo() && document.selectedRotation() == originalRotation &&
                                 document.redo() && document.selectedRotation() == rotation;
    const bool scaled = chooseTransformTool(window, *viewport, "scaleToolControl", Viewport::TransformTool::Scale) &&
        edit("scaleY", "applyScaleControl", {Qt::Key_Minus, Qt::Key_2, Qt::Key_Period, Qt::Key_5}) &&
        document.selectedScale() == QVector3D{originalScale.x(), -2.5f, originalScale.z()} &&
        document.selectedRotation() == rotation;
    const auto scale = document.selectedScale();
    const bool scaleHistory = scaled && document.undo() && document.selectedScale() == originalScale &&
                              document.redo() && document.selectedScale() == scale;
    qInfo("inspector_rotation=%d scale=%d undo_redo=%d", rotated, scaled, rotationHistory && scaleHistory);
    const QTemporaryDir directory;
    return rotated && scaled && rotationHistory && scaleHistory && directory.isValid() &&
           document.saveScene(QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка инспектора.json"))));
}

bool exerciseAssetPanel(QQuickWindow& window, StudioDocument& document, AssetBrowser& assets,
                        const QTemporaryDir& directory, const QUrl& mapOutput, QDeadlineTimer deadline)
{
    const auto find = [&window](const char* name) {
        return window.findChild<QQuickItem*>(QString::fromLatin1(name));
    };
    const auto* tab = find("assetsTab");
    const auto* hierarchy = find("hierarchyTab");
    const auto* list = find("assetList");
    const auto* folder = find("assetFolderControl");
    const auto* importButton = find("importGltfControl");
    const auto* refresh = find("refreshAssetsControl");
    if (!tab || !hierarchy || !list || !folder || !importButton || !refresh ||
        !QTest::qWaitFor([&assets] { return !assets.busy(); }, deadline)) {
        return false;
    }

    clickItem(window, *tab);
    const bool hasRoot = !assets.root().isEmpty();
    if (!mapOutput.isEmpty() && (!hasRoot || assets.rowCount() != 1)) {
        qCritical("Map exercise output requires an asset root with exactly one model");
        return false;
    }
    if (!list->isVisible() || !folder->isEnabled() || importButton->isEnabled() != hasRoot ||
        refresh->isEnabled() != hasRoot || list->property("count").toInt() != assets.rowCount()) {
        return false;
    }
    if (hasRoot) {
        const auto count = assets.rowCount();
        clickItem(window, *refresh);
        if (!QTest::qWaitFor([&assets] { return !assets.busy(); }, deadline) ||
            assets.rowCount() != count || list->property("count").toInt() != count) {
            return false;
        }
        if (count == 1) {
            auto* preview = find("assetPreviewControl");
            auto* back = find("closeAssetPreviewControl");
            if (!preview || !back ||
                !QTest::qWaitFor([list] { return list->height() >= 28.0; }, deadline)) {
                return false;
            }
            QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, list->mapToScene({12, 14}).toPoint());
            if (!preview->isEnabled()) {
                return false;
            }
            clickItem(window, *preview);
            if (!QTest::qWaitFor([&assets] { return !assets.busy() && assets.previewActive(); }, deadline)) {
                qCritical().noquote() << assets.status();
                return false;
            }
            QSignalSpy shown{&window, &QQuickWindow::frameSwapped};
            for (int frame = 0; frame < 3; ++frame) {
                window.update();
                if (!shown.wait(2'000)) {
                    return false;
                }
            }
            if (!back->isEnabled() || !back->isVisible()) {
                return false;
            }
            clickItem(window, *back);
            if (assets.previewActive()) {
                return false;
            }
            qInfo("asset_preview=1 returned_to_scene=1");
            auto* assign = find("assignMeshControl");
            if (!assign || !document.createEntity(false)) {
                return false;
            }
            QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, list->mapToScene({12, 14}).toPoint());
            if (!assign->isEnabled()) {
                return false;
            }
            clickItem(window, *assign);
            const auto asset = document.selectedMeshAsset();
            const auto source = document.selectedId();
            if (asset.isEmpty() || !QTest::qWaitFor([&assets] { return !assets.sceneMeshes().empty(); }, deadline)) {
                qCritical().noquote() << assets.sceneAssetError();
                return false;
            }
            const auto prefab = QUrl::fromLocalFile(directory.filePath(QStringLiteral("Меш.prefab.json")));
            const auto map = mapOutput.isEmpty()
                ? QUrl::fromLocalFile(directory.filePath(QStringLiteral("Карта с мешем.json"))) : mapOutput;
            if (!document.setSelectedBoxCollider(0.5, 0.5, 0.5) || !document.savePrefab(prefab) ||
                !document.placePrefab(prefab) || document.selectedMeshAsset() != asset ||
                !document.hasSelectedBoxCollider() || !document.setSelectedPosition(1.8, 0.0, 0.0)) {
                qCritical().noquote() << document.errorMessage();
                return false;
            }
            const auto placed = document.selectedId();
            if (placed == source || !document.saveScene(map) || !document.openScene(map) ||
                document.meshInstances().size() != 2) {
                return false;
            }
            document.setSelectedId(placed);
            if (document.selectedMeshAsset() != asset || !document.hasSelectedBoxCollider()) {
                return false;
            }
            if (auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"))) {
                viewport->resetCamera();
            }
            qInfo("asset_scene_assign_place_reload=1 instances=2");
        }
    }
    clickItem(window, *hierarchy);
    const bool passed = !list->isVisible();
    qInfo("asset_panel=%d registered_assets=%d", passed, assets.rowCount());
    return passed;
}

bool exercisePrefab(QQuickWindow& window, StudioDocument& document, const QTemporaryDir& directory)
{
    auto* control = window.findChild<QQuickItem*>(QStringLiteral("prefabControl"));
    auto* menu = window.findChild<QObject*>(QStringLiteral("prefabMenu"));
    if (!control || !menu || !document.hasSelectedTransform()) {
        return false;
    }
    clickItem(window, *control);
    if (!QTest::qWaitFor([menu] { return menu->property("visible").toBool(); }, QDeadlineTimer{2'000})) {
        return false;
    }
    QTest::keyClick(&window, Qt::Key_Escape);
    if (!QTest::qWaitFor([menu] { return !menu->property("visible").toBool(); }, QDeadlineTimer{2'000})) {
        return false;
    }
    const auto source = document.selectedId();
    const auto count = document.rowCount();
    const auto file = QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка.prefab.json")));
    if (!document.savePrefab(file) || !document.placePrefab(file)) {
        qCritical().noquote() << document.errorMessage();
        return false;
    }
    const auto placed = document.selectedId();
    if (placed.isEmpty() || placed == source || document.rowCount() <= count || !document.undo() ||
        document.rowCount() != count || !document.redo()) {
        return false;
    }
    document.setSelectedId(placed);
    const bool passed = document.selectedId() == placed && document.undo() && document.rowCount() == count;
    document.setSelectedId(source);
    qInfo("prefab_save_place_undo_redo=%d", passed);
    return passed;
}

bool exerciseWindow(QQuickWindow& window, StudioDocument& document, AssetBrowser& assets,
                    const QTemporaryDir& directory, const QUrl& mapOutput)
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
        !exerciseTranslation(window, document) || !waitForFrames("gizmo translation") ||
        !exerciseRotation(window, document) || !waitForFrames("gizmo rotation") ||
        !exerciseScale(window, document) || !waitForFrames("gizmo scale") ||
        !exerciseInspector(window, document) || !waitForFrames("inspector numeric edit") ||
        !exercisePrefab(window, document, directory) || !waitForFrames("prefab placement") ||
        !exerciseAssetPanel(window, document, assets, directory, mapOutput, deadline)) {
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
    const QCommandLineOption assetsOption{QStringLiteral("asset-root"), QStringLiteral("Open a source asset folder"),
                                         QStringLiteral("directory")};
    const QCommandLineOption mapOutputOption{QStringLiteral("exercise-map-output"),
        QStringLiteral("Save the map built by the asset exercise"), QStringLiteral("file")};
    parser.addOptions({exerciseOption, debugOption, sceneOption, assetsOption, mapOutputOption});
    parser.process(app);
    const bool exercising = parser.isSet(exerciseOption);
    QUrl mapOutput;
    if (parser.isSet(mapOutputOption)) {
        if (!exercising || !parser.isSet(assetsOption) || parser.value(mapOutputOption).isEmpty()) {
            qCritical("Map exercise output requires --exercise and --asset-root");
            return EXIT_FAILURE;
        }
        mapOutput = QUrl::fromLocalFile(parser.value(mapOutputOption));
    }
    std::optional<QTemporaryDir> exerciseDirectory;
    std::optional<QSettings> settings;
    if (exercising) {
        exerciseDirectory.emplace();
        if (!exerciseDirectory->isValid()) {
            qCritical("Cannot create isolated workspace settings");
            return EXIT_FAILURE;
        }
        settings.emplace(exerciseDirectory->filePath(QStringLiteral("workspace.ini")), QSettings::IniFormat);
        if (!kinetik::studio::saveWorkspace(*settings, {{960, 540}, false, true})) {
            qCritical("Cannot prepare isolated workspace settings");
            return EXIT_FAILURE;
        }
    } else {
        settings.emplace(QSettings::IniFormat, QSettings::UserScope, QStringLiteral("KinetiK"), QStringLiteral("Studio"));
    }
    auto workspace = kinetik::studio::loadWorkspace(*settings);
    workspace.guides = workspace.guides || parser.isSet(debugOption);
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
    qmlRegisterUncreatableType<AssetBrowser>("KinetiK", 1, 0, "AssetBrowser", QStringLiteral("Owned by Studio"));
    StudioDocument document;
    AssetBrowser assets;
    if (parser.isSet(assetsOption)) {
        assets.openRoot(QUrl::fromLocalFile(QFileInfo{parser.value(assetsOption)}.absoluteFilePath()));
    }
    if (parser.isSet(sceneOption) && !document.openScene(QUrl::fromLocalFile(QFileInfo{parser.value(sceneOption)}.absoluteFilePath()))) {
        qCritical().noquote() << document.errorMessage();
        return EXIT_FAILURE;
    }

    int result;
    {
        QSize windowedSize;
        QQmlApplicationEngine engine;
        constexpr auto minimum = kinetik::studio::minimumWorkspaceWindowSize;
        engine.setInitialProperties({{QStringLiteral("width"), workspace.windowSize.width()},
                                     {QStringLiteral("height"), workspace.windowSize.height()},
                                     {QStringLiteral("minimumWidth"), minimum.width()},
                                     {QStringLiteral("minimumHeight"), minimum.height()},
                                     {QStringLiteral("debugDraw"), workspace.guides},
                                     {QStringLiteral("gridSnap"), workspace.snap},
                                     {QStringLiteral("document"), QVariant::fromValue(&document)},
                                     {QStringLiteral("assets"), QVariant::fromValue(&assets)}});
        engine.load(QUrl{"qrc:/Main.qml"});
        auto* window = engine.rootObjects().isEmpty() ? nullptr
            : qobject_cast<QQuickWindow*>(engine.rootObjects().front());
        if (!window) {
            return EXIT_FAILURE;
        }
        if (auto* viewport = window->findChild<Viewport*>(QStringLiteral("vulkanViewport"))) {
            QObject::connect(&assets, &AssetBrowser::previewChanged, viewport, [viewport, &assets] {
                viewport->setPreview(assets.preview());
            });
            const auto refreshVisuals = [viewport, &document, &assets] {
                std::vector<kinetik::core::Uuid> ids;
                std::vector<Viewport::SceneVisual> visuals;
                for (const auto& instance : document.meshInstances()) {
                    ids.push_back(instance.asset);
                    if (const auto mesh = assets.sceneMeshes().find(instance.asset); mesh != assets.sceneMeshes().end()) {
                        visuals.push_back({mesh->second, instance.worldFromModel});
                    }
                }
                viewport->setSceneVisuals(std::move(visuals));
                assets.resolveSceneMeshes(std::move(ids));
            };
            QObject::connect(&document, &StudioDocument::worldChanged, viewport, refreshVisuals);
            QObject::connect(&assets, &AssetBrowser::sceneMeshesChanged, viewport, refreshVisuals);
            refreshVisuals();
        } else {
            qCritical("Studio viewport is unavailable");
            return EXIT_FAILURE;
        }
        window->setPersistentGraphics(false);
        window->setPersistentSceneGraph(false);
        window->setVulkanInstance(&instance);
        auto* targetScreen = QGuiApplication::primaryScreen();
        for (auto* screen : QGuiApplication::screens()) {
            if (screen != QGuiApplication::primaryScreen()) {
                targetScreen = screen;
                break;
            }
        }
        if (targetScreen) {
            const auto available = targetScreen->availableGeometry();
            window->setScreen(targetScreen);
            window->resize(workspace.windowSize.boundedTo(available.size().expandedTo(minimum)));
            window->setPosition(available.center() - QPoint{window->width() / 2, window->height() / 2});
        }
        windowedSize = window->size();
        const auto trackWindowedSize = [window, &windowedSize] {
            if (window->visibility() == QWindow::Windowed) {
                windowedSize = window->size();
            }
        };
        QObject::connect(window, &QWindow::widthChanged, window, trackWindowedSize);
        QObject::connect(window, &QWindow::heightChanged, window, trackWindowedSize);
        window->show();
        qInfo().noquote() << "screen=" << window->screen()->name()
                          << "primary_screen=" << QGuiApplication::primaryScreen()->name()
                          << "device_pixel_ratio=" << window->effectiveDevicePixelRatio();
        if (exercising) {
            QTimer::singleShot(0, window, [window, &document, &assets, &exerciseDirectory, workspace, mapOutput] {
                auto* viewport = window->findChild<Viewport*>(QStringLiteral("vulkanViewport"));
                const bool restored = viewport && window->size() == workspace.windowSize &&
                    viewport->debugDraw() == workspace.guides && viewport->gridSnap() && workspace.snap;
                qInfo("workspace_restored=%d", restored);
                if (restored) {
                    viewport->setGridSnap(false);
                }
                const bool passed = restored && exerciseWindow(*window, document, assets, *exerciseDirectory, mapOutput);
                window->close();
                QCoreApplication::exit(passed ? EXIT_SUCCESS : EXIT_FAILURE);
            });
        }
        result = app.exec();
        if (result == EXIT_SUCCESS) {
            const kinetik::studio::WorkspaceState updated{windowedSize, window->property("debugDraw").toBool(),
                                                          window->property("gridSnap").toBool()};
            const bool saved = kinetik::studio::saveWorkspace(*settings, updated);
            if (!saved) {
                qWarning("Cannot save Studio workspace settings");
            }
            if (exercising) {
                const QSettings reread{settings->fileName(), QSettings::IniFormat};
                const bool persisted = saved && updated.windowSize == minimum &&
                    kinetik::studio::loadWorkspace(reread) == updated;
                qInfo("workspace_saved=%d", persisted);
                result = persisted ? EXIT_SUCCESS : EXIT_FAILURE;
            }
        }
    }
    const auto errors = validation.errors();
    qInfo("validation_errors=%u", errors);
    return errors == 0 ? result : EXIT_FAILURE;
} catch (const std::exception& error) {
    qCritical("%s", error.what());
    return EXIT_FAILURE;
}
