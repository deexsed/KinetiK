#include <kinetik/forge/gltf_visual.hpp>
#include <kinetik/rendering/vulkan_validation.hpp>
#include <kinetik/rendering/surface_material.hpp>

#include "asset_browser.hpp"
#include "asset_thumbnail_provider.hpp"
#include "lineup_document.hpp"
#include "scale_gizmo.hpp"
#include "studio_document.hpp"
#include "viewport.hpp"
#include "workspace_settings.hpp"

#include <QDebug>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputMethodEvent>
#include <QLocale>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickItemGrabResult>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QScreen>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariant>
#include <QVulkanInstance>
#include <QWheelEvent>

#include <array>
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
        qCritical("Creating a scene root through the toolbar did not create one object");
        return false;
    }
    const auto parent = document.selectedId();
    if (parent.isEmpty() || !mouse("createChildControl") || document.rowCount() != 2 ||
        document.selectedParentId() != parent) {
        qCritical("Creating a child through the toolbar did not preserve its parent");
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
    auto* hierarchy = window.findChild<QQuickItem*>(QStringLiteral("sceneHierarchy"));
    if (!hierarchy || !mouse("entityNameField")) {
        return false;
    }
    QInputMethodEvent nameEdit;
    const auto name = QStringLiteral("Барьер 東 <b>контроль</b>");
    nameEdit.setCommitString(name);
    auto* nameField = window.activeFocusItem();
    if (!nameField || nameField->objectName() != QStringLiteral("entityNameField")) {
        qCritical() << "Object name field did not receive click focus, active item" << nameField;
        return false;
    }
    QCoreApplication::sendEvent(nameField, &nameEdit);
    QTest::keyClick(&window, Qt::Key_Return);
    if (document.selectedName() != name || document.selectedDisplayName() != document.selectedName()) {
        qCritical("The inspector name edit did not reach the hierarchy model");
        return false;
    }
    hierarchy->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Up);
    if (document.selectedId() != parent || hierarchy->property("currentIndex").toInt() != document.selectedRow()) {
        qCritical("Hierarchy keyboard focus and document selection diverged");
        return false;
    }
    QTest::keyClick(&window, Qt::Key_Down);
    if (document.selectedId() != child) {
        qCritical("Hierarchy Down did not select the child");
        return false;
    }
    QTest::keyClick(&window, Qt::Key_Delete);
    if (document.rowCount() != 1 || !document.undo()) {
        qCritical("Hierarchy Delete and Undo did not change the list as expected");
        return false;
    }
    document.selectRow(0);
    if (document.selectedId() != parent) {
        qCritical("Hierarchy Delete removed a different entity from the selected row");
        return false;
    }
    document.setSelectedId(child);
    if (document.selectedName() != name) {
        qCritical("Undoing the object deletion did not restore its name");
        return false;
    }
    QSignalSpy inspectorRestored{&window, &QQuickWindow::frameSwapped};
    window.update();
    if (inspectorRestored.isEmpty() && !inspectorRestored.wait(2'000)) {
        return false;
    }
    const auto* selectedRow = hierarchy->property("currentItem").value<QQuickItem*>();
    const auto* nameLabel = selectedRow ? selectedRow->findChild<QQuickItem*>(QStringLiteral("hierarchyNameLabel")) : nullptr;
    if (!nameLabel || nameLabel->property("text").toString() != name ||
        nameLabel->property("textFormat").toInt() != Qt::PlainText) {
        qCritical("The hierarchy did not expose the exact object name as plain text");
        return false;
    }
    if (!mouse("positionX")) {
        return false;
    }
    QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
    QInputMethodEvent coordinateEdit;
    coordinateEdit.setCommitString(QLocale{}.toString(1.25, 'f', 2));
    QCoreApplication::sendEvent(window.activeFocusItem(), &coordinateEdit);
    if (!mouse("applyPositionControl") || document.selectedPosition().x() != 1.25f || !document.dirty()) {
        qCritical() << "The inspector did not apply the localized X coordinate" << document.selectedPosition();
        return false;
    }
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport || !viewport->renderError().isEmpty()) return false;
    const auto editedId = document.selectedId();
    const auto editPreserved = [&] {
        return document.dirty() && document.selectedId() == editedId && document.selectedPosition().x() == 1.25f;
    };
    viewport->setPreview(std::make_shared<const kinetik::forge::CompiledGltfModel>());
    if (!QTest::qWaitFor([&] { return !viewport->renderError().isEmpty(); }, 5000) || !editPreserved()) {
        qCritical("Rejected mesh preview did not preserve the pending inspector edit");
        return false;
    }
    viewport->setPreview({});
    if (!QTest::qWaitFor([&] { return viewport->renderError().isEmpty(); }, 5000) || !editPreserved()) {
        qCritical("Studio did not recover from a rejected mesh preview");
        return false;
    }
    // Exceed the visible BLEND limit with a small mesh shared across instances.
    auto layered = std::make_shared<kinetik::forge::CompiledGltfModel>();
    layered->materials.emplace_back().alphaMode = kinetik::serialization::AlphaMode::blend;
    for (const auto& point : std::array<std::array<float, 3>, 3>{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}}) {
        layered->mesh.vertices.push_back({point, {}, {0, 0, 1}, {1, 0, 0, 1}});
    }
    for (std::uint32_t i = 0; i < 1024; ++i) {
        layered->mesh.primitives.push_back({3 * i, 3, 0});
        layered->mesh.indices.insert(layered->mesh.indices.end(), {0, 1, 2});
    }
    const Viewport::SceneVisual visual{layered, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}, {}, {}};
    viewport->setSceneVisuals(std::vector<Viewport::SceneVisual>(1025, visual), true);
    if (!QTest::qWaitFor([&] { return viewport->renderError().contains(QStringLiteral("transparent")); }, 5000) ||
        !editPreserved()) {
        qCritical() << "Studio failed to report an oversized transparent frame" << viewport->renderError();
        return false;
    }
    viewport->setSceneVisuals({}, true);
    if (!QTest::qWaitFor([&] { return viewport->renderError().isEmpty(); }, 5000) || !editPreserved()) {
        qCritical("Studio did not recover from an oversized transparent frame");
        return false;
    }
    if (!mouse("undoControl") || document.selectedPosition().x() != 0.0f || !mouse("redoControl") ||
        document.selectedPosition().x() != 1.25f) {
        qCritical("Inspector position Undo/Redo did not restore the tested values");
        return false;
    }
    const QTemporaryDir directory;
    const auto file = QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка сцены.json")));
    if (!directory.isValid() || !document.saveScene(file) || document.dirty()) {
        return false;
    }
    const auto typeName = [&](const QString& value) {
        // Qt routes window shortcuts only to the active top-level window.
        if (!window.isActive()) {
            window.requestActivate();
            if (!QTest::qWaitFor([&] { return window.isActive(); }, 2'000)) {
                qCritical("Studio did not acquire focus for the rename shortcuts");
                return false;
            }
        }
        nameField->forceActiveFocus();
        QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
        QInputMethodEvent edit;
        edit.setCommitString(value);
        QCoreApplication::sendEvent(nameField, &edit);
        return nameField->hasActiveFocus() && nameField->property("text").toString() == value;
    };
    const auto savedName = QStringLiteral("Новый барьер 東");
    if (!typeName(savedName) || document.selectedName() != name || document.dirty()) {
        qCritical("The name field did not hold a pending rename before the save shortcut");
        return false;
    }
    QTest::keyClick(&window, Qt::Key_S, Qt::ControlModifier);
    if (document.selectedName() != savedName || document.dirty()) {
        qCritical("Save shortcut did not persist the pending name (active=%d, dirty=%d)",
                  window.isActive(), document.dirty());
        return false;
    }
    if (!document.undo() || document.selectedName() != name || !document.dirty() ||
        !document.redo() || document.selectedName() != savedName || document.dirty()) {
        qCritical("The saved rename did not round-trip as one undoable edit");
        return false;
    }
    const auto nextName = QStringLiteral("Несохранённое имя");
    auto* discard = window.findChild<QObject*>(QStringLiteral("discardSceneDialog"));
    if (!discard || !typeName(nextName) || document.dirty()) {
        return false;
    }
    QTest::keyClick(&window, Qt::Key_N, Qt::ControlModifier);
    if (!discard->property("visible").toBool() || document.rowCount() != 2 || document.selectedId() != child ||
        document.selectedName() != nextName || !document.dirty() ||
        !QMetaObject::invokeMethod(discard, "reject") || !document.undo() || document.dirty() ||
        document.selectedName() != savedName || !document.openScene(file)) {
        qCritical("New Scene shortcut did not protect the pending rename as unsaved work");
        return false;
    }
    document.setSelectedId(child);
    const bool passed = document.rowCount() == 2 && document.selectedParentId() == parent &&
                        document.selectedName() == savedName &&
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

QImage captureViewport(Viewport& viewport)
{
    const auto capture = viewport.grabToImage();
    return capture && QTest::qWaitFor([&] { return !capture->image().isNull(); }, 2500)
        ? capture->image() : QImage{};
}

std::optional<std::array<int, 2>> renderedRedRows(Viewport& viewport, double logicalX)
{
    const auto image = captureViewport(viewport);
    if (image.isNull()) {
        return std::nullopt;
    }
    const auto pixelsPerLogical = image.width() / viewport.width();
    // The highlighted scale handle can cover one side of the projected axis.
    // Measure the silhouette on both sides, excluding the axis itself.
    const auto band = [&](double offset) {
        return std::clamp(qRound((logicalX + offset) * pixelsPerLogical), 0, image.width());
    };
    const std::array bands{std::pair{band(-13), band(-5)}, std::pair{band(5), band(13)}};
    std::optional<std::array<int, 2>> rows;
    for (int y = 0; y < image.height(); ++y) {
        for (const auto& [left, right] : bands) {
            int matching = 0;
            for (int x = left; x < right; ++x) {
                const auto pixel = image.pixel(x, y);
                const auto red = qRed(pixel);
                matching += red > 80 && red > 2 * qGreen(pixel) && red > 2 * qBlue(pixel);
            }
            if (right == left || matching < (right - left + 1) / 2) continue;
            if (!rows) {
                rows = std::array{y, y};
            }
            (*rows)[1] = y;
            break;
        }
    }
    return rows;
}

bool exerciseScale(QQuickWindow& window, StudioDocument& document, bool verifyRedBox = false)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport || !chooseTransformTool(window, *viewport, "scaleToolControl", Viewport::TransformTool::Scale)) {
        return false;
    }
    const auto guides = viewport->debugDraw();
    const auto restoreGuides = qScopeGuard([&] { viewport->setDebugDraw(guides); });
    if (verifyRedBox) {
        viewport->setDebugDraw(false);
    }
    const auto toLocal = [&](const QPoint& windowPoint) {
        const auto p = viewport->mapFromScene(windowPoint);
        return kinetik::studio::ScreenPoint{p.x(), p.y()};
    };
    const auto handles = viewport->translationHandles();
    const auto pixels = (viewport->size() * window.effectiveDevicePixelRatio()).toSize().expandedTo({1, 1});
    const auto projection = viewport->camera().viewProjection(static_cast<float>(pixels.width()) /
                                                               static_cast<float>(pixels.height()));
    for (const auto& handle : handles) {
        if (!handle || (verifyRedBox && handle->axis != 1)) {
            continue;
        }
        const QPointF start{handle->screenStart[0], handle->screenStart[1]};
        const QPointF arm{handle->screenEnd[0] - start.x(), handle->screenEnd[1] - start.y()};
        const auto press = viewport->mapToScene(start + arm).toPoint();
        const auto release = viewport->mapToScene(start + 1.55 * arm).toPoint();
        const auto hit = kinetik::studio::pickScaleHandle(handles, projection, viewport->width(), viewport->height(),
                                                         toLocal(press));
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
        const auto expected = document.previewScaleSelectedLocal(document.selectedId(), hit->axis, *factor,
                                                                  verifyRedBox ? -0.5 : 0.0);
        if (!expected) {
            return false;
        }
        const auto measureBox = [&] {
            return verifyRedBox && waitForPreview(window) ? renderedRedRows(*viewport, start.x()) : std::nullopt;
        };
        const auto beforeRows = measureBox();
        const auto drag = [&] {
            QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, press);
            QTest::mouseMove(&window, release);
        };
        const auto finish = [&] { QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, release); };
        drag();
        const bool preview = waitForPreview(window) && document.selectedScale() == original &&
                             document.selectedPosition() == position;
        const auto liveRows = verifyRedBox ? renderedRedRows(*viewport, start.x()) : std::nullopt;
        QTest::keyClick(&window, Qt::Key_Escape);
        finish();
        const bool cancelled = document.hasSelection() && document.selectedScale() == original &&
                               document.selectedPosition() == position;
        const auto cancelledRows = measureBox();
        drag();
        finish();
        const auto scaled = document.selectedScale();
        const QVector3D expectedScale{expected->scale[0], expected->scale[1], expected->scale[2]};
        const QVector3D expectedPosition{expected->position[0], expected->position[1], expected->position[2]};
        const bool committed = (scaled - expectedScale).length() < 1e-5f &&
                               (document.selectedPosition() - expectedPosition).length() < 1e-5f &&
                                document.selectedRotation() == rotation;
        const auto committedRows = measureBox();
        const bool history = document.undo() && document.selectedScale() == original &&
                             document.selectedPosition() == position && document.selectedRotation() == rotation &&
                             document.redo() && document.selectedScale() == scaled;
        qInfo("scale_preview=%d cancel=%d commit=%d undo_redo=%d", preview, cancelled, committed, history);
        if (verifyRedBox) {
            const bool restored = history && document.undo() && document.selectedScale() == original &&
                                  document.selectedPosition() == position;
            if (!beforeRows || !liveRows || !cancelledRows || !committedRows) {
                qCritical("Could not measure the Box in each Scale frame");
                return false;
            }
            const auto topTravel = (*beforeRows)[0] - (*liveRows)[0];
            const auto bottomTravel = (*liveRows)[1] - (*beforeRows)[1];
            qInfo("scale_box_top_travel_px=%d bottom_travel_px=%d", topTravel, bottomTravel);
            qInfo("scale_rows before=%d,%d live=%d,%d cancelled=%d,%d committed=%d,%d restored=%d",
                  (*beforeRows)[0], (*beforeRows)[1], (*liveRows)[0], (*liveRows)[1],
                  (*cancelledRows)[0], (*cancelledRows)[1], (*committedRows)[0], (*committedRows)[1], restored);
            return preview && cancelled && committed && restored && topTravel >= 5 && std::abs(bottomTravel) <= 3 &&
                   *beforeRows == *cancelledRows && *liveRows == *committedRows;
        }
        const QTemporaryDir directory;
        return preview && cancelled && committed && history && directory.isValid() &&
               document.saveScene(QUrl::fromLocalFile(directory.filePath(QStringLiteral("Проверка трансформации.json"))));
    }
    qCritical("No scale handle could be exercised at the current camera angle");
    return false;
}

bool editInspectorField(QQuickWindow& window, const char* fieldName, const char* actionName, const QString& text)
{
    auto* field = window.findChild<QQuickItem*>(QString::fromLatin1(fieldName));
    auto* action = window.findChild<QQuickItem*>(QString::fromLatin1(actionName));
    if (!field || !action || !field->isVisible() || !field->isEnabled()) {
        return false;
    }
    clickItem(window, *field);
    QTest::keyClick(&window, Qt::Key_A, Qt::ControlModifier);
    QInputMethodEvent input;
    input.setCommitString(text);
    QCoreApplication::sendEvent(field, &input);
    if (!field->hasActiveFocus() || !action->isEnabled()) {
        return false;
    }
    clickItem(window, *action);
    return true;
}

bool clickControl(QQuickWindow& window, const char* name)
{
    auto* control = window.findChild<QQuickItem*>(QString::fromLatin1(name));
    if (!control || !control->isVisible() || !control->isEnabled()) {
        qCritical("Unavailable Studio control: %s", name);
        return false;
    }
    clickItem(window, *control);
    return true;
}

bool scrollInspector(QQuickWindow& window, bool bottom)
{
    auto* scroll = window.findChild<QQuickItem*>(QStringLiteral("inspectorScroll"));
    auto* content = scroll ? scroll->property("contentItem").value<QQuickItem*>() : nullptr;
    if (!content || !waitForPreview(window)) {
        return false;
    }
    const auto end = content->property("contentHeight").toDouble() - content->height();
    return content->setProperty("contentY", bottom ? qMax(0.0, end) : 0.0) && waitForPreview(window);
}

bool exerciseBodyInspector(QQuickWindow& window, StudioDocument& document)
{
    const auto previous = document.selectedId();
    const auto originalCount = document.rowCount();
    if (!document.createEntity(false)) {
        return false;
    }
    const auto scrollToEnd = [&] { return scrollInspector(window, true); };
    const auto click = [&](const char* name) { return clickControl(window, name); };
    const bool added = scrollToEnd() && click("addBoxColliderControl") && document.hasSelectedBoxCollider() &&
        scrollToEnd() && click("addRigidBodyControl") && document.hasSelectedRigidBody() &&
        document.selectedBodyMotion() == StudioDocument::DynamicBody;
    const auto initialMass = document.selectedBodyMassKg();
    auto* removeBox = window.findChild<QQuickItem*>(QStringLiteral("removeBoxColliderControl"));
    const bool applied = added && scrollToEnd() && removeBox && removeBox->isVisible() && !removeBox->isEnabled() &&
        click("bodyContinuousControl") && !document.selectedBodyContinuous() &&
        editInspectorField(window, "bodyMassKg", "applyRigidBodyControl", QLocale{}.toString(12.5, 'f', 1)) &&
        document.selectedBodyMassKg() == 12.5f && document.selectedBodyContinuous();
    const bool history = applied && document.undo() && document.selectedBodyMassKg() == initialMass &&
        !document.selectedBodyContinuous() && document.redo() && document.selectedBodyMassKg() == 12.5f &&
        document.selectedBodyContinuous();
    const bool removed = history && click("removeRigidBodyControl") && !document.hasSelectedRigidBody() &&
        document.hasSelectedBoxCollider() && document.undo() && document.selectedBodyMassKg() == 12.5f;
    qInfo("body_add=%d body_apply=%d body_undo_redo=%d body_remove=%d", added, applied, history, removed);
    if (!removed || !document.undo() || document.selectedBodyMassKg() != initialMass ||
        !document.undo() || document.hasSelectedRigidBody() || !document.undo() || document.hasSelectedBoxCollider() ||
        !document.undo() || document.rowCount() != originalCount) {
        return false;
    }
    document.setSelectedId(previous);
    return document.selectedId() == previous && scrollInspector(window, false);
}

bool exerciseInspector(QQuickWindow& window, StudioDocument& document)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport) {
        return false;
    }
    const auto originalRotation = document.selectedRotation();
    const auto originalScale = document.selectedScale();
    const bool rotated = chooseTransformTool(window, *viewport, "rotateToolControl", Viewport::TransformTool::Rotate) &&
        editInspectorField(window, "rotationZ", "applyRotationControl", QLocale{}.toString(45)) &&
        std::abs(document.selectedRotationDegrees().z() - 45.0f) < 0.01f && document.selectedScale() == originalScale;
    const auto rotation = document.selectedRotation();
    const bool rotationHistory = rotated && document.undo() && document.selectedRotation() == originalRotation &&
                                 document.redo() && document.selectedRotation() == rotation;
    const bool scaled = chooseTransformTool(window, *viewport, "scaleToolControl", Viewport::TransformTool::Scale) &&
        editInspectorField(window, "scaleY", "applyScaleControl", QLocale{}.toString(-2.5, 'f', 1)) &&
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

bool verifyMaterialPreviews(QQuickWindow& window, const AssetBrowser& assets)
{
    std::array<QRgb, 4> colors{};
    const auto ready = QTest::qWaitFor([&] {
        std::size_t found{};
        const auto inspect = [&](auto&& visit, const QQuickItem* item) -> void {
            if (!item->isVisible()) {
                return;
            }
            if (item->objectName().startsWith(QStringLiteral("materialThumbnail")) &&
                item->property("thumbnailReady").toBool()) {
                const auto slot = item->objectName().back().digitValue();
                const auto url = item->property("source").toUrl();
                const auto image = assets.thumbnailImages()->find(url.path().mid(1));
                if (slot >= 0 && slot < static_cast<int>(colors.size()) && !image.isNull()) {
                    colors[slot] = image.pixel(image.width() / 2, image.height() / 2);
                    ++found;
                }
            }
            for (const auto* child : item->childItems()) {
                visit(visit, child);
            }
        };
        inspect(inspect, window.contentItem());
        return found == colors.size();
    }, 10000);
    const auto [source, chalk, clay, graphite] = colors;
    qInfo("material_previews=%d source=%08x chalk=%08x clay=%08x graphite=%08x",
          ready, source, chalk, clay, graphite);
    return ready && qRed(source) > 2 * qGreen(source) && qGray(chalk) > qGray(clay) &&
           qRed(clay) > qGreen(clay) && qGreen(clay) > qBlue(clay) && qGray(clay) > qGray(graphite);
}

bool exerciseLighting(QQuickWindow& window, Viewport& viewport, StudioDocument& document)
{
    if (!clickControl(window, "lightingControl") || !waitForPreview(window)) {
        return false;
    }
    auto* slider = window.findChild<QQuickItem*>(QStringLiteral("exposureSlider"));
    if (!slider || !slider->isVisible() || slider->width() < 40) {
        return false;
    }
    const auto original = document.lighting();
    const auto baseline = captureViewport(viewport);
    const auto center = slider->mapToScene({slider->width() / 2, slider->height() / 2}).toPoint();
    const auto low = slider->mapToScene({6, slider->height() / 2}).toPoint();
    const auto drag = [&] {
        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, center);
        QTest::mouseMove(&window, low);
    };
    const auto release = [&] { QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, low); };
    drag();
    // Qt Quick can coalesce pointer motion until the next animation frame.
    const auto preview = waitForPreview(window) && document.exposure() < -3 &&
                         document.displayWorld().lighting() == original ? captureViewport(viewport) : QImage{};
    const auto liveExposure = document.exposure();
    const auto focused = slider->hasActiveFocus();
    QTest::keyClick(&window, Qt::Key_Escape);
    release();
    const auto restored = waitForPreview(window) && document.lighting() == original
        ? captureViewport(viewport) : QImage{};
    qInfo("lighting_live_ev=%.2f focused=%d lighting_cancel_ev=%.2f", liveExposure, focused, document.exposure());
    int changed = 0;
    if (!baseline.isNull() && baseline.size() == preview.size() && baseline.size() == restored.size()) {
        for (int y = 0; y < baseline.height(); ++y) {
            for (int x = 0; x < baseline.width(); ++x) {
                const auto pixel = baseline.pixel(x, y);
                const int red = qRed(pixel);
                changed += red > 80 && red > 2 * qGreen(pixel) && red > 2 * qBlue(pixel) &&
                           red - qRed(preview.pixel(x, y)) > 20 &&
                           std::abs(red - qRed(restored.pixel(x, y))) <= 2;
            }
        }
    }
    drag();
    release();
    const auto committed = document.displayWorld().lighting();
    const bool history = committed.exposure < -3 && document.undo() && document.lighting() == original &&
                         document.redo() && document.lighting() == committed && document.undo() &&
                         document.lighting() == original;
    qInfo("lighting_preview_restored_pixels=%d lighting_undo_redo=%d", changed, history);
    return changed >= 32 && history && clickControl(window, "lightingControl") && waitForPreview(window);
}

bool authorSegment(QQuickWindow& window, StudioDocument& document, const AssetBrowser& assets)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport) {
        return false;
    }
    viewport->resetCamera();
    const auto red = [&] { return renderedRedRows(*viewport, viewport->width() / 2).has_value(); };
    if (!scrollInspector(window, false) || !red() || !exerciseLighting(window, *viewport, document) ||
        !clickControl(window, "surfaceFinishControl") ||
        !verifyMaterialPreviews(window, assets)) {
        return false;
    }
    QTest::keyClick(&window, Qt::Key_Down);
    QTest::keyClick(&window, Qt::Key_Return);
    const bool material = document.selectedSurfaceFinish() == 1 && waitForPreview(window) && !red() &&
        document.undo() && waitForPreview(window) && red() && document.redo() && waitForPreview(window) && !red();
    const bool segment = material && scrollInspector(window, true) && clickControl(window, "addBoxColliderControl") &&
        scrollInspector(window, true) && clickControl(window, "addSegmentControl") && scrollInspector(window, true) &&
        editInspectorField(window, "segmentHealth", "applySegmentControl", QStringLiteral("75")) &&
        document.selectedSegmentHealth() == 75 &&
        editInspectorField(window, "segmentDebrisCount", "applySegmentControl", QStringLiteral("12")) &&
        document.selectedSegmentDebrisCount() == 12 && scrollInspector(window, false);
    qInfo("material_pixels_undo_redo=%d segment_authored=%d", material, segment);
    return segment;
}

kinetik::studio::ScreenPoint projectPoint(const Viewport& viewport, const kinetik::studio::WorldPoint& position)
{
    const auto pixels = (viewport.size() * viewport.window()->effectiveDevicePixelRatio()).toSize().expandedTo({1, 1});
    const auto projection = viewport.camera().viewProjection(static_cast<float>(pixels.width()) /
                                                            static_cast<float>(pixels.height()));
    using namespace kinetik::studio;
    return detail::screenPoint(detail::clipPoint(projection, position),
                               {viewport.width() * 0.5, viewport.height() * 0.5});
}

bool exerciseDestruction(QQuickWindow& window, Viewport& viewport, StudioDocument& document,
                         const QString& source, const QString& cargo)
{
    document.setSelectedId(source);
    const auto click = [&](const char* name) { return clickControl(window, name); };
    const auto red = [&] { return renderedRedRows(viewport, projectPoint(viewport, {0, 0, 0})[0]).has_value(); };
    if (!waitForPreview(window) || !red() || !click("playControl") || !waitForPreview(window) ||
        !click("pauseControl") || !document.paused()) {
        qCritical("Could not pause destruction scene: playing=%d paused=%d", document.playing(), document.paused());
        return false;
    }
    const auto step = [&](int count) {
        for (int i = 0; i < count; ++i) {
            if (!document.singleStep()) {
                return false;
            }
        }
        return waitForPreview(window);
    };
    const auto cargoHeight = [&] {
        document.setSelectedId(cargo);
        const auto height = document.selectedPosition().y();
        document.setSelectedId(source);
        return height;
    };
    if (!step(90)) {
        return false;
    }
    const auto supported = cargoHeight();
    if (std::abs(supported - 0.7f) > 0.03f || !waitForPreview(window) ||
        !click("damageSegmentControl") || document.runtimeSegmentHealth() != 50 || !red() ||
        !click("breakSegmentControl") || document.runtimeSegmentHealth() != 0 || !step(6) || red()) {
        qCritical("Damage preview failed: supported=%f health=%d", supported, document.runtimeSegmentHealth());
        return false;
    }
    const auto debrisPixels = [&] {
        const auto image = captureViewport(viewport);
        if (image.isNull()) {
            return -1;
        }
        int count = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const auto p = image.pixel(x, y);
                count += qRed(p) > 175 && qGreen(p) > 120 && qRed(p) > qGreen(p) + 12 &&
                         qGreen(p) > qBlue(p) + 30;
            }
        }
        return count;
    };
    const auto pieces = debrisPixels();
    if (!step(72)) {
        return false;
    }
    const auto expired = debrisPixels();
    const auto fallen = cargoHeight();
    qInfo("segment_support_y=%.3f fallen_y=%.3f debris_pixels=%d expired=%d", supported, fallen, pieces, expired);
    if (expired < 0 || pieces < expired + 12 || fallen >= -1 || !click("restartControl") ||
        document.runtimeSegmentHealth() != 75 || !waitForPreview(window) || !red() || !click("stopControl") ||
        document.dirty() || document.selectedId() != source || document.selectedSegmentHealth() != 75 ||
        document.selectedSegmentDebrisCount() != 12 || cargoHeight() != 2.0f) {
        return false;
    }
    qInfo("segment_break_restart_stop=1 editor_restored=1");
    return true;
}

bool exerciseAssetPanel(QQuickWindow& window, StudioDocument& document, AssetBrowser& assets, QString& boxAsset,
                        const QTemporaryDir& directory, const QUrl& mapOutput, const QUrl& importSource,
                        QDeadlineTimer deadline)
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
    if (!waitForPreview(window)) {
        qCritical("Studio did not present the Assets tab");
        return false;
    }
    const bool hasRoot = !assets.root().isEmpty();
    if (!importSource.isEmpty()) {
        if (!hasRoot || assets.rowCount() != 0 || !importButton->isEnabled()) {
            qCritical("Import exercise requires an empty asset registry");
            return false;
        }
        assets.importGltf(importSource);
        if (!QTest::qWaitFor([&assets] { return !assets.busy(); }, deadline) || assets.rowCount() != 1) {
            qCritical("Studio failed to register the exercise model");
            return false;
        }
        qInfo("studio_imported_models=1");
    }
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
            const auto sourceName = QFileInfo{assets.data(assets.index(0), Qt::DisplayRole).toString()}.completeBaseName();
            const bool verifyRedBox = sourceName == QStringLiteral("Box") || sourceName == QStringLiteral("Коробка");
            const bool avocado = sourceName == QStringLiteral("Avocado");
            const bool lantern = sourceName == QStringLiteral("Lantern");
            const bool verifyTextures = avocado || lantern;
            const auto colorPixels = [avocado](const QImage& image) {
                int colored = 0;
                for (int y = 0; y < image.height(); ++y) {
                    for (int x = 0; x < image.width(); ++x) {
                        const auto pixel = image.pixel(x, y);
                        const auto red = qRed(pixel);
                        const auto green = qGreen(pixel);
                        const auto blue = qBlue(pixel);
                        colored += avocado ? green > red + 5 && green > blue + 8
                                           : red > green + 5 && red > blue + 8;
                    }
                }
                return colored;
            };
            if (!QTest::qWaitFor([list] { return list->height() >= 28.0; }, deadline)) {
                return false;
            }
            QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, list->mapToScene({12, 14}).toPoint());
            if (verifyRedBox || verifyTextures) {
                QQuickItem* imageItem = nullptr;
                if (!QTest::qWaitFor([&] {
                    const auto* row = list->property("currentItem").value<QQuickItem*>();
                    imageItem = row ? row->findChild<QQuickItem*>(QStringLiteral("assetThumbnailImage")) : nullptr;
                    return imageItem && imageItem->property("thumbnailReady").toBool();
                }, deadline)) {
                    const auto roles = assets.roleNames();
                    const auto index = assets.index(0);
                    qCritical() << "The visible asset row did not display its thumbnail"
                                << imageItem << list->property("currentIndex")
                                << assets.data(index, roles.key(QByteArrayLiteral("assetThumbnail")))
                                << assets.data(index, roles.key(QByteArrayLiteral("assetThumbnailError")));
                    return false;
                }
                const auto url = imageItem->property("source").toUrl();
                const auto image = assets.thumbnailImages()->find(url.path().mid(1));
                if (image.size() != QSize{128, 128}) {
                    qCritical("The thumbnail does not contain the expected 128×128 render");
                    return false;
                }
                if (verifyRedBox) {
                    const auto pixel = image.pixel(image.width() / 2, image.height() / 2);
                    if (qRed(pixel) < 70 || qRed(pixel) < 2 * qGreen(pixel) || qRed(pixel) < 2 * qBlue(pixel)) {
                        qCritical("The thumbnail does not contain the Box model's red material");
                        return false;
                    }
                }
                if (verifyTextures) {
                    const auto colored = colorPixels(image);
                    qInfo("asset_thumbnail_texture_pixels=%d", colored);
                    if (colored < 24) {
                        qCritical("Textured thumbnail does not contain the source model's color variation");
                        return false;
                    }
                }
                qInfo("asset_thumbnail_rendered=1 width=%d height=%d", image.width(), image.height());
            }
            auto* preview = find("assetPreviewControl");
            auto* back = find("closeAssetPreviewControl");
            if (!preview || !back) {
                return false;
            }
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
            auto authoredScale = 1.0;
            auto authoredHeight = 0.0;
            std::array boxExtents{0.5, 0.5, 0.5};
            if (verifyTextures) {
                using kinetik::forge::CompiledGltfModel;
                auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
                const auto model = assets.preview();
                if (!viewport || !model || model->mesh.vertices.empty()) {
                    return false;
                }
                const auto expectedTextures = avocado ? 3u : 4u;
                std::array<unsigned, kinetik::serialization::MeshMaterial{}.textures.size()> roles{};
                for (const auto& texture : model->textures) {
                    ++roles.at(static_cast<std::size_t>(texture.role));
                }
                if (model->textures.size() != expectedTextures || roles != std::array{1u, 1u, 1u, lantern ? 1u : 0u, 0u}) {
                    qCritical("The glTF preview did not compile all expected texture roles");
                    return false;
                }
                const auto capture = [&] {
                    const auto result = viewport->grabToImage();
                    return result && QTest::qWaitFor([&] { return !result->image().isNull(); }, deadline)
                        ? result->image() : QImage{};
                };
                const auto guides = viewport->debugDraw();
                const auto restore = qScopeGuard([&] {
                    viewport->setPreview(model);
                    viewport->setDebugDraw(guides);
                });
                viewport->setDebugDraw(false);
                const auto textured = capture();
                const auto camera = viewport->camera();
                auto reference = std::make_shared<CompiledGltfModel>(CompiledGltfModel{model->mesh, model->materials, {}});
                for (auto& material : reference->materials) {
                    material.textures.fill(std::nullopt);
                    material.occlusionStrength = 0.0f;
                }
                viewport->setPreview(reference);
                const auto untextured = capture();
                if (textured.isNull() || untextured.size() != textured.size() || camera != viewport->camera()) {
                    qCritical() << "Cannot compare textured and reference frames"
                                << textured.size() << untextured.size()
                                << "camera changed" << (camera != viewport->camera())
                                << "deadline expired" << deadline.hasExpired() << viewport->renderError();
                    return false;
                }
                const auto difference = [](QRgb first, QRgb second) {
                    return std::max({std::abs(qRed(first) - qRed(second)), std::abs(qGreen(first) - qGreen(second)),
                                     std::abs(qBlue(first) - qBlue(second))});
                };
                const auto background = textured.pixel(0, 0);
                int modelPixels = 0;
                int changed = 0;
                for (int y = 0; y < textured.height(); ++y) {
                    for (int x = 0; x < textured.width(); ++x) {
                        const auto texel = textured.pixel(x, y);
                        if (difference(texel, background) >= 12) {
                            ++modelPixels;
                            changed += difference(texel, untextured.pixel(x, y)) >= 20;
                        }
                    }
                }
                const auto colored = colorPixels(textured);
                qInfo("asset_preview_textures=%zu color_pixels=%d changed_pixels=%d model_pixels=%d",
                      model->textures.size(), colored, changed, modelPixels);
                if (colored < 24 || changed < std::max(64, modelPixels / 4)) {
                    qCritical("Textured preview does not differ from its untextured reference");
                    return false;
                }

                auto low = model->mesh.vertices.front().position;
                auto high = low;
                for (const auto& vertex : model->mesh.vertices) {
                    for (std::size_t axis = 0; axis < low.size(); ++axis) {
                        low[axis] = std::min(low[axis], vertex.position[axis]);
                        high[axis] = std::max(high[axis], vertex.position[axis]);
                    }
                }
                const auto extent = std::max({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
                if (!(extent > 0.0f) || !std::isfinite(extent)) {
                    qCritical("The textured fixture has invalid bounds");
                    return false;
                }
                authoredScale = 1.0 / extent;
                authoredHeight = -low[1] * authoredScale;
                for (std::size_t axis = 0; axis < boxExtents.size(); ++axis) {
                    boxExtents[axis] = std::max(std::abs(low[axis]), std::abs(high[axis]));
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
            if (!assign || (verifyRedBox && !document.newScene()) || !document.createEntity(false)) {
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
            if ((verifyTextures && (!document.setSelectedScale(authoredScale, authoredScale, authoredScale) ||
                                   !document.setSelectedPosition(0.0, authoredHeight, 0.0))) ||
                !(verifyRedBox ? authorSegment(window, document, assets)
                              : document.setSelectedBoxCollider(boxExtents[0], boxExtents[1], boxExtents[2])) ||
                !document.savePrefab(prefab) ||
                !document.placePrefab(prefab) || document.selectedMeshAsset() != asset ||
                !document.hasSelectedBoxCollider() || !document.setSelectedPosition(1.8, authoredHeight, 0.0)) {
                qCritical().noquote() << document.errorMessage();
                return false;
            }
            const auto placed = document.selectedId();
            QString cargo;
            if (verifyRedBox) {
                document.setSelectedId(source);
                if (!document.setSelectedSurfaceFinish(source, 0) || !document.createEntity(false) ||
                    !document.setSelectedPosition(0, 2, 0) || !document.setSelectedBoxCollider(0.2, 0.2, 0.2) ||
                    !document.setSelectedRigidBody(document.selectedId(), StudioDocument::DynamicBody, 1, 0.5, 0, false)) {
                    return false;
                }
                cargo = document.selectedId();
            }
            if (placed == source || !document.saveScene(map) || !document.openScene(map) ||
                document.meshInstances().size() != 2) {
                return false;
            }
            document.setSelectedId(placed);
            if (document.selectedMeshAsset() != asset || !document.hasSelectedBoxCollider()) {
                return false;
            }
            auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
            if (!viewport) {
                return false;
            }
            viewport->resetCamera();
            if (verifyRedBox) {
                if (!QTest::qWaitFor([&] { return assets.sceneMeshes().size() == 1; }, deadline)) {
                    return false;
                }
                if (document.selectedSurfaceFinish() != 1 || document.selectedSegmentHealth() != 75 ||
                    !exerciseDestruction(window, *viewport, document, source, cargo)) {
                    qCritical("Destruction exercise failed");
                    return false;
                }
                document.setSelectedId(placed);
                if (!document.setSelectedSurfaceFinish(placed, 0)) {
                    return false;
                }
                const auto point = projectPoint(*viewport, {1.8, 0.15, 0.25});
                const auto clickViewport = [&](const QPointF& value) {
                    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, viewport->mapToScene(value).toPoint());
                };
                document.setSelectedId({});
                clickViewport({point[0], point[1]});
                const bool selected = document.selectedId() == placed;
                clickViewport({viewport->width() * 0.1, viewport->height() * 0.12});
                const bool cleared = !document.hasSelection();
                qInfo("mesh_click_select=%d empty_click_clears=%d", selected, cleared);
                if (!selected || !cleared) {
                    return false;
                }
                document.setSelectedId(placed);
                if (!exerciseScale(window, document, true)) {
                    return false;
                }
                boxAsset = asset;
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

bool exercisePlay(QQuickWindow& window, StudioDocument& document, const QString& boxAsset)
{
    const double extent = boxAsset.isEmpty() ? 0.35 : 0.5;
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    if (!viewport || !document.newScene() || !document.createEntity(false) ||
        !document.setSelectedPosition(0, -0.25, 0) || !document.setSelectedBoxCollider(2, 0.25, 2) ||
        !document.createEntity(false) || !document.setSelectedPosition(0, 1.5, 0) ||
        !document.setSelectedBoxCollider(extent, extent, extent) ||
        !document.setSelectedRigidBody(document.selectedId(), StudioDocument::DynamicBody, 1, 0.5, 0, false)) {
        return false;
    }
    if (!boxAsset.isEmpty() && (!document.setSelectedMeshAsset(boxAsset) || !document.setSelectedScale(0.7, 0.7, 0.7))) {
        return false;
    }
    viewport->resetCamera();
    const auto click = [&](const char* name) { return clickControl(window, name); };
    const auto bodyY = [&]() -> double {
        if (!waitForPreview(window)) {
            return -1;
        }
        if (!boxAsset.isEmpty()) {
            const auto rows = renderedRedRows(*viewport, viewport->width() / 2);
            return rows ? ((*rows)[0] + (*rows)[1]) * 0.5 : -1;
        }
        const auto image = captureViewport(*viewport);
        if (image.isNull()) {
            return -1;
        }
        double sum = 0;
        int count = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const auto pixel = image.pixel(x, y);
                if (qRed(pixel) > 135 && qRed(pixel) > qGreen(pixel) + 20 && qGreen(pixel) > qBlue(pixel) + 30) {
                    sum += y;
                    ++count;
                }
            }
        }
        return count >= 32 ? sum / count : -1;
    };
    const auto initial = document.selectedPosition();
    if (!waitForPreview(window) || !click("playControl") || !document.playing() ||
        !QTest::qWaitFor([&] { return document.simulationTick() >= 3; }, 2000) ||
        !click("pauseControl") || !document.paused()) {
        return false;
    }
    const auto tick = document.simulationTick();
    const auto before = bodyY();
    auto* label = window.findChild<QQuickItem*>(QStringLiteral("runtimeSelectionLabel"));
    if (!label || !label->isVisible() || label->property("text").toString().isEmpty() ||
        document.simulationTick() != tick || !click("singleStepControl") ||
        document.simulationTick() != tick + 1 || !document.paused() ||
        !click("playControl") || !QTest::qWaitFor([&] { return document.simulationTick() >= 65; }, 3000) ||
        !click("pauseControl")) {
        return false;
    }
    const auto after = bodyY();
    const auto height = document.selectedPosition().y();
    qInfo("runtime_box_y_px=%.1f settled_y_px=%.1f height_m=%.3f", before, after, height);
    if (before < 0 || after < before + 10 || std::abs(height - 0.35f) > 0.025f ||
        !click("restartControl") || document.paused() || document.simulationTick() != 0 ||
        document.selectedPosition() != initial || !click("stopControl") || document.playing() ||
        document.selectedPosition() != initial || !document.canUndo()) {
        return false;
    }
    qInfo("play_pause_step_resume_restart_stop=1 editor_restored=1");
    return true;
}

bool exerciseSceneFraming(QQuickWindow& window, StudioDocument& document, const QTemporaryDir& directory)
{
    auto* viewport = window.findChild<Viewport*>(QStringLiteral("vulkanViewport"));
    const auto path = QUrl::fromLocalFile(directory.filePath(QStringLiteral("Дальний двор.json")));
    if (!viewport || !document.newScene() || !document.createEntity(false) ||
        !document.setSelectedPosition(80, 2, -40) || !document.setSelectedBoxCollider(40, 2, 22) ||
        !document.saveScene(path) || !document.openScene(path)) return false;

    const auto opened = viewport->camera();
    if (opened.pivot() != std::array{80.0, 2.0, -40.0} || document.hasSelection()) return false;
    document.selectRow(0);
    if (!document.setSelectedPosition(60, 2, -40) || viewport->camera() != opened) return false;
    document.setSelectedId({});
    if (!clickControl(window, "frameSelectionControl") ||
        viewport->camera().pivot() != std::array{60.0, 2.0, -40.0}) return false;
    if (!document.undo() || viewport->camera().pivot()[0] != 60.0) return false;
    viewport->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Home);
    const bool restored = viewport->camera() == opened;
    qInfo("scene_open_frame_edit_home=%d", restored);
    return restored;
}

bool exerciseWindow(QQuickWindow& window, StudioDocument& document, AssetBrowser& assets,
                    const QTemporaryDir& directory, const QUrl& mapOutput, const QUrl& importSource)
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

    const QDeadlineTimer deadline{mapOutput.isEmpty() && importSource.isEmpty() ? 30'000 : 180'000};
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

    QString boxAsset;
    if (!waitForFrames("startup") || !exerciseInput(window) || !exerciseDocument(window, document) ||
        !waitForFrames("document edits") || !exerciseCamera(window) || !waitForFrames("camera navigation") ||
        !exerciseTranslation(window, document) || !waitForFrames("gizmo translation") ||
        !exerciseRotation(window, document) || !waitForFrames("gizmo rotation") ||
        !exerciseScale(window, document) || !waitForFrames("gizmo scale") ||
        !exerciseInspector(window, document) || !waitForFrames("inspector numeric edit") ||
        !exercisePrefab(window, document, directory) || !waitForFrames("prefab placement") ||
        !exerciseBodyInspector(window, document) || !waitForFrames("body inspector") ||
        !exerciseAssetPanel(window, document, assets, boxAsset, directory, mapOutput, importSource, deadline) ||
        !exercisePlay(window, document, boxAsset) || !exerciseSceneFraming(window, document, directory)) {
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
    const QCommandLineOption projectOption{QStringLiteral("exercise-project"),
        QStringLiteral("Exercise creation or reopening of a Studio project"), QStringLiteral("directory")};
    const QCommandLineOption mapOutputOption{QStringLiteral("exercise-map-output"),
        QStringLiteral("Save the map built by the asset exercise"), QStringLiteral("file")};
    const QCommandLineOption importOption{QStringLiteral("exercise-import"),
        QStringLiteral("Import a model into an empty asset registry during the exercise"), QStringLiteral("file")};
    parser.addOptions({exerciseOption, debugOption, sceneOption, assetsOption, projectOption, mapOutputOption, importOption});
    parser.process(app);
    const bool exercising = parser.isSet(exerciseOption);
    const bool projectExercise = parser.isSet(projectOption);
    if (projectExercise && (!exercising || parser.isSet(assetsOption) || parser.value(projectOption).isEmpty())) {
        qCritical("Use --exercise-project with --exercise and a project directory only");
        return EXIT_FAILURE;
    }
    const bool hasAssetSource = projectExercise || parser.isSet(assetsOption);
    QUrl importSource;
    if (parser.isSet(importOption)) {
        if (!exercising || !hasAssetSource || parser.value(importOption).isEmpty()) {
            qCritical("Import exercise requires --exercise and an asset source");
            return EXIT_FAILURE;
        }
        importSource = QUrl::fromLocalFile(parser.value(importOption));
    }
    QUrl mapOutput;
    if (parser.isSet(mapOutputOption)) {
        if (!exercising || !hasAssetSource || parser.value(mapOutputOption).isEmpty()) {
            qCritical("Map exercise output requires --exercise and an asset source");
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
    qmlRegisterType<LineupDocument>("KinetiK", 1, 0, "LineupDocument");
    qmlRegisterUncreatableType<StudioDocument>("KinetiK", 1, 0, "StudioDocument", QStringLiteral("Owned by Studio"));
    qmlRegisterUncreatableType<AssetBrowser>("KinetiK", 1, 0, "AssetBrowser", QStringLiteral("Owned by Studio"));
    StudioDocument document;
    AssetBrowser assets;
    QObject::connect(&document, &StudioDocument::playStateChanged, &assets, [&] {
        if (document.playing()) {
            assets.clearPreview();
        }
    });
    if (projectExercise) {
        const QFileInfo folder{parser.value(projectOption)};
        const bool exists = folder.exists();
        const bool started = exists
            ? assets.openProject(QUrl::fromLocalFile(folder.absoluteFilePath() + QStringLiteral("/project.kinproj")))
            : assets.createProject(QUrl::fromLocalFile(folder.absolutePath()), folder.fileName());
        if (!started || !QTest::qWaitFor([&] { return !assets.busy(); }, 30000) || assets.projectId().isEmpty()) {
            qCritical("Could not prepare Studio project");
            return EXIT_FAILURE;
        }
        qInfo().noquote() << (exists ? "project_opened=" : "project_created=") << assets.projectId();
    } else if (parser.isSet(assetsOption)) {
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
        engine.addImageProvider(QStringLiteral("kinetik-asset"), new AssetThumbnailProvider(assets.thumbnailImages()));
        constexpr auto minimum = kinetik::studio::minimumWorkspaceWindowSize;
        QVariantList finishProperties;
        for (const auto finish : kinetik::world::surfaceFinishes) {
            const auto rgb = kinetik::rendering::surfaceColorSrgb(finish);
            const auto material = kinetik::rendering::surfaceMaterial(finish);
            finishProperties.append(QVariantMap{{QStringLiteral("color"), QColor{rgb[0], rgb[1], rgb[2]}},
                                               {QStringLiteral("metallic"), material.metallic},
                                               {QStringLiteral("roughness"), material.roughness}});
        }
        engine.setInitialProperties({{QStringLiteral("width"), workspace.windowSize.width()},
                                     {QStringLiteral("finishProperties"), finishProperties},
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
            const auto renderThumbnail = [viewport, &assets] {
                if (const auto job = assets.thumbnailJob()) {
                    viewport->renderThumbnail(job->ticket, job->model, job->finish);
                }
            };
            QObject::connect(&assets, &AssetBrowser::thumbnailRenderRequested, viewport, renderThumbnail);
            QObject::connect(viewport, &Viewport::thumbnailRendered, &assets, &AssetBrowser::completeThumbnail);
            renderThumbnail();
            QObject::connect(&assets, &AssetBrowser::previewChanged, viewport, [viewport, &assets] {
                viewport->setPreview(assets.preview());
            });
            const auto refreshVisuals = [viewport, &document, &assets] {
                std::vector<kinetik::core::Uuid> ids;
                std::vector<Viewport::SceneVisual> visuals;
                for (const auto& instance : document.meshInstances()) {
                    ids.push_back(instance.asset);
                    if (const auto mesh = assets.sceneMeshes().find(instance.asset); mesh != assets.sceneMeshes().end()) {
                        visuals.push_back({mesh->second, instance.worldFromModel, instance.entityId, instance.finish});
                    }
                }
                const bool complete = visuals.size() == ids.size();
                viewport->setSceneVisuals(std::move(visuals), complete);
                assets.resolveSceneMeshes(std::move(ids));
            };
            QObject::connect(&document, &StudioDocument::worldChanged, viewport, refreshVisuals);
            QObject::connect(&assets, &AssetBrowser::sceneMeshesChanged, viewport, refreshVisuals);
            refreshVisuals();
            QObject::connect(&document, &StudioDocument::sceneReplaced, viewport, &Viewport::frameOpenedScene);
            viewport->frameOpenedScene();
        } else {
            qCritical("Studio viewport is unavailable");
            return EXIT_FAILURE;
        }
        window->setPersistentGraphics(false);
        window->setPersistentSceneGraph(false);
        window->setVulkanInstance(&instance);
        if (auto* targetScreen = QGuiApplication::primaryScreen()) {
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
            QTimer::singleShot(0, window, [window, &document, &assets, &exerciseDirectory, workspace, mapOutput, importSource] {
                auto* viewport = window->findChild<Viewport*>(QStringLiteral("vulkanViewport"));
                const bool restored = viewport && window->size() == workspace.windowSize &&
                    viewport->debugDraw() == workspace.guides && viewport->gridSnap() && workspace.snap;
                qInfo("workspace_restored=%d", restored);
                if (restored) {
                    viewport->setGridSnap(false);
                }
                const bool passed = restored &&
                    exerciseWindow(*window, document, assets, *exerciseDirectory, mapOutput, importSource);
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
