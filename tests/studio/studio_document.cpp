#include "studio_document.hpp"

#include <kinetik/serialization/prefab.hpp>

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>

namespace {

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void checkAnchoredScale()
{
    StudioDocument document;
    constexpr auto mesh = "3ffca77a-34e9-49db-9689-6f2c557429c9";
    require(document.createEntity(false) && document.setSelectedScale(-2, 3, 4) &&
            document.setSelectedRotationDegrees(10, 35, 20) && document.createEntity(true), "Set up transformed parent");
    const auto selected = document.selectedId();
    require(document.setSelectedScale(1, -1, 1) && document.setSelectedRotationDegrees(0, 0, 30) &&
            document.setSelectedMeshAsset(QString::fromLatin1(mesh)) && document.setSelectedBoxCollider(0.5, 0.5, 0.5) &&
            document.createEntity(true), "Set up mirrored selection and its mesh child");
    const auto child = document.selectedId();
    require(document.setSelectedPosition(0, -0.25, 0) && document.setSelectedMeshAsset(QString::fromLatin1(mesh)),
            "Set up a visible child below the local origin");
    document.setSelectedId(selected);
    require(document.selectedColliderInterval(selected, 1) == std::optional{std::array{-0.5, 0.5}} &&
            document.selectedMeshInstancesLocal(selected).size() == 2, "Scale bounds missed the selected subtree");
    const auto oldScale = document.selectedScale();
    const auto oldPosition = document.selectedPosition();
    const auto before = document.meshInstances();
    const auto proposed = document.previewScaleSelectedLocal(selected, 1, 2, 0.5);
    require(proposed && document.selectedScale() == oldScale && document.selectedPosition() == oldPosition,
            "Drag preview edited the committed document");
    const auto preview = document.meshInstances(selected, *proposed);
    require(preview.size() == 2 && document.meshInstances(child, *proposed).empty(), "Preview accepted a stale selection");

    const auto pose = [&](const auto& instances, const QString& id) {
        const auto uuid = kinetik::core::parseUuid(id.toStdString());
        const auto instance = std::ranges::find(instances, uuid, &StudioDocument::MeshInstance::entityId);
        require(instance != instances.end(), "Expected a rendered mesh instance");
        return instance->worldFromModel;
    };
    const auto previous = pose(before, selected);
    const auto expected = pose(preview, selected);
    for (std::size_t component = 0; component < 3; ++component) {
        require(std::abs(previous[12 + component] + 0.5 * previous[4 + component] -
                         expected[12 + component] - 0.5 * expected[4 + component]) < 1e-6,
                "Mirrored scale moved the anchored face under a rotated, nonuniform parent");
    }
    require(pose(preview, child) != pose(before, child), "The child mesh did not scale in preview");
    require(document.scaleSelectedLocal(selected, 1, 2, 0.5) && document.selectedScale().y() == -2 &&
            pose(document.meshInstances(), selected) == expected &&
            pose(document.meshInstances(), child) == pose(preview, child), "Commit differs from drag preview");
    require(document.undo() && document.selectedPosition() == oldPosition && document.selectedScale() == oldScale &&
            pose(document.meshInstances(), child) == pose(before, child), "Scale undo did not restore the subtree");
    require(document.redo() && pose(document.meshInstances(), selected) == expected, "Scale redo did not restore the anchor");
}

int role(const StudioDocument& model, const QByteArray& name)
{
    return model.roleNames().key(name, -1);
}

void checkGizmoTransforms(StudioDocument& document, const QTemporaryDir& folder)
{
    using kinetik::core::parseUuid;
    using kinetik::world::World;
    const auto sceneId = parseUuid("00000000-0000-0000-0000-000000000001");
    const auto ancestorId = parseUuid("00000000-0000-0000-0000-000000000002");
    const auto parentId = parseUuid("00000000-0000-0000-0000-000000000003");
    const auto childId = parseUuid("00000000-0000-0000-0000-000000000004");
    const auto singularId = parseUuid("00000000-0000-0000-0000-000000000005");
    const auto hugeTranslationId = parseUuid("00000000-0000-0000-0000-000000000006");
    constexpr float halfAngle = std::numbers::pi_v<float> / 8.0f;
    const std::array rotation{0.0f, 0.0f, std::sin(halfAngle), std::cos(halfAngle)};
    const kinetik::world::LocalTransform local{.position = {1, -2, 3}, .rotation = rotation, .scale = {-3, 0, 1}};
    World world;
    const auto ancestor = world.create(ancestorId).value();
    const auto parent = world.create(parentId).value();
    const auto child = world.create(childId).value();
    const auto singular = world.create(singularId).value();
    const auto smallScale = world.create(hugeTranslationId).value();
    world.setLocalTransform(ancestor, {.position = {4, 2, -1}, .scale = {2, -3, 4}}).value();
    world.setLocalTransform(parent, {.rotation = rotation, .scale = {0.5f, 2, 1}}).value();
    world.setLocalTransform(child, local).value();
    world.setLocalTransform(singular, {.scale = {1, 0, 1}}).value();
    world.setLocalTransform(smallScale, {.scale = {1e-37f, 1, 1}}).value();
    world.setParent(parent, ancestor).value();
    world.setParent(child, parent).value();
    auto unscaled = local;
    unscaled.scale = {1, 1, 1};
    world.setLocalTransform(child, unscaled).value();
    const auto expectedBasis = world.worldMatrix(child).value();
    world.setLocalTransform(child, local).value();

    const auto path = folder.filePath(QStringLiteral("Проверка перемещения.json"));
    {
        std::ofstream output{std::filesystem::path{path.toStdWString()}, std::ios::binary};
        kinetik::serialization::saveScene(output, sceneId, world);
    }
    const auto file = QUrl::fromLocalFile(path);
    require(document.openScene(file), "Could not open the world-translation scene");
    const auto id = QString::fromStdString(kinetik::core::uuidString(childId));
    document.setSelectedId(id);
    require(document.selectedScale() == QVector3D{-3, 0, 1} &&
            (document.selectedRotationDegrees() - QVector3D{0, 0, 45}).length() < 1e-3f,
            "Inspector did not expose local scale and rotation in degrees");
    const auto origin = document.selectedWorldPosition().value();
    constexpr QVector3D delta{1.5f, -0.25f, 2.0f};
    require(document.canTranslateSelection() && document.translateSelectedWorld(id, delta), "Sheared parent rejected move");
    require((document.selectedWorldPosition().value() - origin - delta).length() < 1e-5f,
            "Moving through a scaled and rotated parent produced the wrong world delta");
    require(document.canUndo() && document.undo() && !document.canUndo() && !document.dirty() &&
            document.selectedPosition() == QVector3D{1, -2, 3}, "World move created more than one command");
    require(document.redo() && document.dirty(), "World move could not be redone");
    require(document.saveScene(file), "Could not save the translated scene");
    const auto saved = kinetik::serialization::loadScene(std::filesystem::path{path.toStdWString()});
    const auto savedChild = saved.world->find(childId).value();
    const auto savedLocal = saved.world->localTransform(savedChild).value().value();
    require(savedLocal.rotation == local.rotation && savedLocal.scale == local.scale &&
            saved.world->parent(savedChild).value() == saved.world->find(parentId), "Translation changed other TRS fields or parent");

    require(document.openScene(file), "Could not reset the undo history");
    document.setSelectedId(QString::fromStdString(kinetik::core::uuidString(parentId)));
    require(!document.translateSelectedWorld(id, delta) && !document.canUndo() && !document.dirty(),
            "Obsolete selection committed a world move");
    document.setSelectedId(id);
    require(document.translateSelectedWorld(id, QVector3D{}) && !document.canUndo(), "Zero delta created a command");
    require(!document.translateSelectedWorld(id, {std::numeric_limits<float>::infinity(), 0, 0}) && !document.canUndo(),
            "Non-finite delta created a command");

    const auto singularText = QString::fromStdString(kinetik::core::uuidString(singularId));
    require(document.reparentSelected(singularText), "Failed to attach to singular parent");
    require(!document.canTranslateSelection() && !document.translateSelectedWorld(id, delta), "Singular parent accepted a move");
    require(document.undo() && !document.canUndo(), "Rejected singular move modified history");

    const auto smallScaleText = QString::fromStdString(kinetik::core::uuidString(hugeTranslationId));
    require(document.reparentSelected(smallScaleText), "Failed to attach to small-scale parent");
    require(document.canTranslateSelection() && !document.translateSelectedWorld(id, {100, 0, 0}),
            "Unrepresentable local position was accepted");
    require(document.undo() && !document.canUndo(), "Rejected oversized move modified history");

    const auto axes = document.selectedLocalAxes().value();
    for (std::size_t axis = 0; axis < axes.size(); ++axis) {
        const auto offset = 4 * axis;
        const auto norm = std::hypot(expectedBasis[offset], expectedBasis[offset + 1], expectedBasis[offset + 2]);
        for (std::size_t component = 0; component < axes[axis].size(); ++component) {
            require(std::abs(axes[axis][component] - expectedBasis[offset + component] / norm) < 1e-12,
                    "Local gizmo frame disagrees with the unscaled world matrix under a sheared parent");
        }
    }
    require(document.rotateSelectedLocal(id, 0, 2.0 * std::numbers::pi) && !document.canUndo(),
            "A complete turn created a command");
    require(!document.rotateSelectedLocal(id, 3, 1.0) &&
            !document.rotateSelectedLocal(id, 0, std::numeric_limits<double>::infinity()) &&
            !document.scaleSelectedLocal(id, 0, 0) && !document.canUndo(), "An invalid edit changed history");

    document.setSelectedId(QString::fromStdString(kinetik::core::uuidString(parentId)));
    require(!document.rotateSelectedLocal(id, 0, 1.0) && !document.scaleSelectedLocal(id, 0, 2.0) &&
            !document.canUndo(), "A stale edit changed history");
    document.setSelectedId(id);
    require(document.rotateSelectedLocal(id, 0, std::numbers::pi / 2.0) && document.dirty(),
            "Could not rotate the selected entity about a local axis");
    const auto rotatedAxes = document.selectedLocalAxes().value();
    require(rotatedAxes != axes && document.undo() && !document.canUndo() &&
            document.selectedLocalAxes() == axes && !document.dirty(), "Rotation did not create exactly one command");
    require(document.redo() && document.selectedLocalAxes() == rotatedAxes, "Rotation could not be redone");
    require(document.saveScene(file), "Could not save the rotated scene");
    const auto rotatedScene = kinetik::serialization::loadScene(std::filesystem::path{path.toStdWString()});
    const auto rotatedChild = rotatedScene.world->find(childId).value();
    const auto rotated = rotatedScene.world->localTransform(rotatedChild).value().value();
    const auto halfSqrt = std::sqrt(0.5f);
    const std::array expectedRotation{rotation[3] * halfSqrt, rotation[2] * halfSqrt,
                                     rotation[2] * halfSqrt, rotation[3] * halfSqrt};
    for (std::size_t component = 0; component < expectedRotation.size(); ++component) {
        require(std::abs(rotated.rotation[component] - expectedRotation[component]) < 1e-6f,
                "Local rotation did not compose as old rotation times delta");
    }
    require(rotated.position == savedLocal.position && rotated.scale == local.scale &&
            rotatedScene.world->parent(rotatedChild).value() == rotatedScene.world->find(parentId),
            "Rotation changed other TRS fields or parent");

    require(document.openScene(file), "Could not reset history before scaling");
    document.setSelectedId(id);
    require(document.scaleSelectedLocal(id, 0, 1.0) && !document.canUndo(), "Identity factor created a command");
    require(!document.scaleSelectedLocal(id, 0, std::numeric_limits<double>::max()) &&
            !document.scaleSelectedLocal(id, 0, std::numeric_limits<double>::denorm_min()) &&
            !document.canUndo(), "Unrepresentable scale changed history");
    require(document.scaleSelectedLocal(id, 0, 2.0) && document.dirty() && document.undo() &&
            !document.canUndo() && !document.dirty(), "Scaling did not create exactly one command");
    require(document.redo() && document.scaleSelectedLocal(id, 1, 2.0) && document.selectedLocalAxes() == rotatedAxes,
            "Scale edit changed the local basis or failed to recover a collapsed axis");
    require(document.saveScene(file), "Could not save the scaled scene");
    const auto scaledScene = kinetik::serialization::loadScene(std::filesystem::path{path.toStdWString()});
    const auto scaledChild = scaledScene.world->find(childId).value();
    const auto scaled = scaledScene.world->localTransform(scaledChild).value().value();
    require(scaled.scale == std::array{-6.0f, 1.0f, 1.0f} && scaled.rotation == rotated.rotation &&
            scaled.position == rotated.position && scaledScene.world->parent(scaledChild).value() == scaledScene.world->find(parentId),
            "Scaling did not preserve the negative sign, recover zero scale, or preserve other fields");

    require(document.reparentSelected(singularText) && !document.selectedLocalAxes(),
            "Singular parent produced local axes");
    require(!document.rotateSelectedLocal(id, 0, 1.0) && !document.scaleSelectedLocal(id, 0, 2.0),
            "Singular parent accepted a local gizmo edit");
}

void checkInspectorTransforms(StudioDocument& document, const QTemporaryDir& folder)
{
    const auto file = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Проверка инспектора.json")));
    const auto id = document.selectedId();
    const auto parent = document.selectedParentId();
    require(!id.isEmpty() && document.saveScene(file) && document.openScene(file), "Could not prepare inspector scene");
    document.setSelectedId(id);
    const auto position = document.selectedPosition();
    const auto originalRotation = document.selectedRotation();
    const auto originalScale = document.selectedScale();
    const auto currentDegrees = document.selectedRotationDegrees();
    require(document.setSelectedRotationDegrees(currentDegrees.x(), currentDegrees.y(), currentDegrees.z()) &&
            document.setSelectedScale(originalScale.x(), originalScale.y(), originalScale.z()) &&
            document.selectedRotation() == originalRotation && !document.dirty() && !document.canUndo(),
            "Applying unchanged inspector values created a command");

    constexpr auto invalid = std::numeric_limits<double>::infinity();
    require(!document.setSelectedRotationDegrees(25, invalid, 60) &&
            !document.setSelectedScale(-3, std::numeric_limits<double>::max(), 0) &&
            !document.setSelectedScale(-3, std::numeric_limits<double>::denorm_min(), 0) &&
            document.selectedRotation() == originalRotation && document.selectedScale() == originalScale &&
            !document.canUndo(), "Invalid inspector values changed the transform");

    constexpr QVector3D degrees{25, -30, 60};
    require(document.setSelectedRotationDegrees(degrees.x(), degrees.y(), degrees.z()) && document.dirty() &&
            (document.selectedRotationDegrees() - degrees).length() < 1e-3f && document.selectedScale() == originalScale &&
            document.selectedPosition() == position && document.selectedParentId() == parent,
            "Inspector rotation did not preserve the remaining local transform fields");
    const auto changedRotation = document.selectedRotation();
    require(document.setSelectedRotationDegrees(degrees.x() + 360.0, degrees.y(), degrees.z() - 720.0) &&
            document.selectedRotation() == changedRotation && document.undo() && !document.canUndo() &&
            document.selectedRotation() == originalRotation && !document.dirty() && document.redo() &&
            document.selectedRotation() == changedRotation, "Inspector rotation created more than one undo command");

    require(document.setSelectedScale(-2, 0, 3.5) && document.selectedScale() == QVector3D{-2, 0, 3.5f} &&
            document.selectedRotation() == changedRotation && document.selectedPosition() == position &&
            document.selectedParentId() == parent && document.undo() && document.selectedScale() == originalScale &&
            document.redo() && document.selectedScale() == QVector3D{-2, 0, 3.5f},
            "Inspector scale did not apply and undo an absolute signed scale");
    require(document.saveScene(file) && document.openScene(file), "Could not save inspector transform edits");
    document.setSelectedId(id);
    require(document.selectedPosition() == position && document.selectedParentId() == parent &&
            document.selectedRotation() == changedRotation && document.selectedScale() == QVector3D{-2, 0, 3.5f},
            "Saved inspector transform edits did not roundtrip");
}

void checkLighting(const QTemporaryDir& folder)
{
    StudioDocument document;
    const auto original = document.lighting();
    const auto file = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Свет на площади.json")));
    require(document.previewLighting(StudioDocument::SunAzimuth, 190) && document.sunAzimuth() == 190 &&
                !document.dirty() && !document.canUndo() && document.displayWorld().lighting() == original,
            "Lighting preview escaped into persistent state");
    document.cancelLighting();
    require(document.lighting() == original && !document.canUndo(), "Lighting cancel made an edit");
    require(!document.previewLighting(-1, 1) && !document.previewLighting(StudioDocument::SunElevation, 4) &&
                !document.previewLighting(StudioDocument::Exposure, std::numeric_limits<float>::infinity()) &&
                document.lighting() == original && !document.dirty(), "Invalid lighting reached the viewport");
    require(document.previewLighting(StudioDocument::Exposure, 1) &&
                document.previewLighting(StudioDocument::Exposure, -3) && document.commitLighting() &&
                document.dirty() && document.undo() && !document.canUndo() && !document.dirty() &&
                document.lighting() == original && document.redo() && document.exposure() == -3,
            "One slider drag was not one undo command");
    const auto apply = [&](int field, float value) {
        return document.previewLighting(field, value) && document.commitLighting();
    };
    const kinetik::world::Lighting expected{360, 5, 20, 2, -3};
    require(apply(StudioDocument::SunAzimuth, 360) && apply(StudioDocument::SunElevation, 5) &&
                apply(StudioDocument::SunIntensity, 20) && apply(StudioDocument::AmbientLight, 2) &&
                document.lighting() == expected && document.saveScene(file) && !document.dirty(),
            "Lighting field mapping or save failed");
    require(document.resetLighting() && document.lighting() == original && document.undo() &&
                document.lighting() == expected && !document.dirty(), "Lighting reset was not undoable");
    require(document.newScene() && document.lighting() == original && document.openScene(file) &&
                document.lighting() == expected && !document.dirty() && !document.canUndo(),
            "Lighting did not survive reopening a scene");
}

void checkBodyEdits()
{
    StudioDocument document;
    require(document.createEntity(false), "Could not create rigid body owner");
    const auto root = document.selectedId();
    const auto setDynamic = [&] { return document.setSelectedRigidBody(root, StudioDocument::DynamicBody,
                                                                       12.5, 0.75, 0.25, true); };
    require(!setDynamic() && !document.hasSelectedRigidBody() && !document.errorMessage().isEmpty(),
            "Accepted body without collider");
    require(document.setSelectedBoxCollider(1, 1, 1) && setDynamic() && document.hasSelectedRigidBody() &&
                document.selectedBodyMotion() == StudioDocument::DynamicBody && document.selectedBodyMassKg() == 12.5f &&
                document.selectedBodyFriction() == 0.75f && document.selectedBodyRestitution() == 0.25f &&
                document.selectedBodyContinuous(), "Inspector did not publish dynamic body settings");
    require(!document.removeSelectedBoxCollider() && document.hasSelectedBoxCollider() &&
                !document.setSelectedRigidBody(root, 999, 1, 1, 1, false) &&
                !document.setSelectedRigidBody(root, StudioDocument::StaticBody, 0, 1, 0, false) &&
                !document.setSelectedRigidBody(root, StudioDocument::StaticBody, 1, 11, 0, false) &&
                !document.setSelectedRigidBody(root, StudioDocument::StaticBody, 1, 0, 1.5, false) &&
                !document.setSelectedRigidBody(root, StudioDocument::StaticBody, 1,
                                               std::numeric_limits<double>::quiet_NaN(), 0, false) &&
                document.selectedBodyMotion() == StudioDocument::DynamicBody && document.undo() &&
                !document.hasSelectedRigidBody() && document.redo() && document.selectedBodyContinuous(),
            "Rejected edits affected the inspector or its history");
    require(document.setSelectedRigidBody(root, StudioDocument::KinematicBody, 1, 0.5, 0, false) &&
                document.undo() && document.selectedBodyMassKg() == 12.5f && document.redo() &&
                document.selectedBodyMotion() == StudioDocument::KinematicBody,
            "Updating a body did not form a single command");
    require(document.createEntity(true) && document.setSelectedBoxCollider(1, 1, 1), "Could not create child");
    const auto child = document.selectedId();
    require(!setDynamic() && !document.removeSelectedRigidBody(root) &&
                !document.setSelectedRigidBody(child, StudioDocument::DynamicBody, 1, 1, 0, false) &&
                document.setSelectedRigidBody(child, StudioDocument::StaticBody, 1, 1, 0, false) &&
                document.removeSelectedRigidBody(child) && !document.hasSelectedRigidBody() &&
                document.hasSelectedBoxCollider(), "Child or stale selection changed an unintended body");
}

QByteArray readSavedFile(const QUrl& file)
{
    QFile input{file.toLocalFile()};
    require(input.open(QIODevice::ReadOnly), "Could not inspect the saved scene or prefab");
    const auto bytes = input.readAll();
    require(!bytes.isEmpty() && input.error() == QFileDevice::NoError, "Could not read all saved bytes");
    return bytes;
}

void checkSegmentEdits(const QTemporaryDir& folder)
{
    StudioDocument document;
    const QAbstractItemModelTester modelTest{&document, QAbstractItemModelTester::FailureReportingMode::Fatal};
    const auto prefab = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Стена из секций.prefab.json")));
    const auto scene = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Секции стены.json")));
    require(document.createEntity(false), "Could not create a segment group");
    const auto group = document.selectedId();
    require(!document.setSelectedDestructibleSegment(group, 50, 0) && !document.hasSelectedDestructibleSegment(),
            "Segment was accepted without a collider");
    require(document.createEntity(true) && document.setSelectedBoxCollider(1, 1, 0.25),
            "Could not create the first segment collider");
    const auto first = document.selectedId();
    require(!document.setSelectedDestructibleSegment(group, 50, 0) &&
                !document.setSelectedDestructibleSegment(first, 0, 1) &&
                !document.setSelectedDestructibleSegment(first, 1, 1.5) &&
                !document.setSelectedDestructibleSegment(first, std::numeric_limits<double>::infinity(), 1) &&
                !document.setSelectedDestructibleSegment(first, document.maxSegmentHealth() + 1, 1) &&
                !document.setSelectedDestructibleSegment(first, 1, document.maxSegmentDebris() + 1) &&
                !document.hasSelectedDestructibleSegment(), "Stale or invalid edit added a segment");
    require(document.setSelectedDestructibleSegment(first, 1, 0) && document.hasSelectedDestructibleSegment() &&
                document.selectedSegmentHealth() == 1 && document.selectedSegmentDebrisCount() == 0 &&
                document.selectedDisplayName().startsWith(QStringLiteral("Segment ")) &&
                !document.removeSelectedDestructibleSegment(group) && document.removeSelectedDestructibleSegment(first) &&
                !document.hasSelectedDestructibleSegment() && document.hasSelectedBoxCollider() &&
                document.undo() && document.selectedSegmentHealth() == 1, "Segment removal damaged the collider or history");
    document.setSelectedId(group);
    require(document.createEntity(true) && document.setSelectedPosition(2, 0, 0) &&
                document.setSelectedBoxCollider(1, 1, 0.25), "Could not create the second segment collider");
    const auto second = document.selectedId();
    require(document.setSelectedRigidBody(second, StudioDocument::StaticBody, 1, 0.25, 0, false) &&
                document.setSelectedDestructibleSegment(second, document.maxSegmentHealth(), document.maxSegmentDebris()),
            "Explicit static body rejected a valid segment");
    document.setSelectedId(group);
    require(document.savePrefab(prefab) && document.newScene() && document.placePrefab(prefab) &&
                document.rowCount() == 3, "Could not place the two-segment prefab");
    const auto placed = document.selectedId();
    document.selectRow(1);
    const auto childA = document.selectedId();
    document.selectRow(2);
    const auto childB = document.selectedId();
    require(placed != group && childA != childB && childA != first && childA != second && childB != first &&
                childB != second && document.undo() && document.rowCount() == 0 && document.redo() &&
                document.saveScene(scene) && document.openScene(scene), "Placed segment IDs or placement history failed");
    for (const auto& child : {childA, childB}) {
        document.setSelectedId(child);
        const auto left = document.selectedPosition().x() == 0.0f;
        require(document.selectedId() == child && document.selectedParentId() == placed &&
                    document.hasSelectedDestructibleSegment() && document.hasSelectedBoxCollider() &&
                    document.selectedSegmentHealth() == (left ? 1u : document.maxSegmentHealth()) &&
                    document.selectedSegmentDebrisCount() == (left ? 0u : document.maxSegmentDebris()),
                "Scene reload lost the fragment UUID, parent, health or debris setting");
    }
    const auto target = document.selectedSegmentHealth() > 1 ? childB : childA;
    document.setSelectedId(target);
    int events = 0;
    QObject::connect(&document, &StudioDocument::segmentDestroyed, &document,
        [&](const QString& id, qulonglong tick) {
            require(id == target && tick == 2, "Incorrect destruction event identity or tick");
            ++events;
        });
    const int health = static_cast<int>(document.maxSegmentHealth());
    require(!document.damageSelectedSegment(target, 1) && document.play() && document.pause() &&
                document.runtimeSegmentHealth() == health && !document.damageSelectedSegment(group, 1) &&
                !document.damageSelectedSegment(target, 0.25) && !document.damageSelectedSegment(target, -1) &&
                !document.damageSelectedSegment(target, std::numeric_limits<double>::quiet_NaN()) &&
                !document.damageSelectedSegment(target, health + 1) && document.simulationTick() == 0,
            "Invalid damage advanced Play or damaged a segment");
    require(document.damageSelectedSegment(target, 25) && document.runtimeSegmentHealth() == health - 25 &&
                document.paused() && events == 0 && document.damageSelectedSegment(target, health) &&
                document.runtimeSegmentHealth() == 0 && events == 1 && !document.damageSelectedSegment(target, 1) &&
                document.simulationTick() == 2 && document.restart() && document.runtimeSegmentHealth() == health &&
                document.stop() && document.runtimeSegmentHealth() == -1 && !document.dirty() &&
                document.selectedSegmentHealth() == document.maxSegmentHealth(),
            "Play failed to isolate, break or restore the selected segment");
}

void checkPlayInEditor(const QTemporaryDir& folder)
{
    StudioDocument document;
    const QAbstractItemModelTester modelTest{&document, QAbstractItemModelTester::FailureReportingMode::Fatal};
    const auto map = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Свободное падение.json")));
    const auto prefab = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Ящик.prefab.json")));
    const auto copy = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Копия симуляции.json")));
    const auto mesh = QStringLiteral("3ffca77a-34e9-49db-9689-6f2c557429c9");
    require(document.createEntity(false) && document.setSelectedPosition(0, -0.5, 0) &&
                document.setSelectedBoxCollider(5, 0.5, 5), "Could not create the static floor");
    const auto floorId = document.selectedId();
    require(document.createEntity(false) && document.setSelectedPosition(0, 2, 0) &&
                document.setSelectedMeshAsset(mesh) && document.setSelectedBoxCollider(0.5, 0.5, 0.5),
            "Could not create the visible box");
    const auto boxId = document.selectedId();
    const auto boxUuid = kinetik::core::parseUuid(boxId.toStdString());
    require(document.setSelectedSurfaceFinish(boxId, 3) &&
                document.setSelectedRigidBody(boxId, StudioDocument::DynamicBody, 1, 0.5, 0, false) &&
                document.saveScene(map) && document.savePrefab(prefab), "Could not save the physical scene");
    const auto mapBytes = readSavedFile(map);
    const auto prefabBytes = readSavedFile(prefab);
    require(document.setSelectedPosition(0, 3, 0) && document.setSelectedPosition(0, 4, 0) && document.undo() &&
                document.dirty() && document.canUndo() && document.canRedo(), "Could not prepare unsaved history");
    const auto& editor = document.displayWorld();
    const auto original = editor.find(boxUuid).value();
    const auto initial = editor.localTransform(original).value().value();
    require(initial.position[1] == 3 && !document.playing() && !document.paused() && !document.singleStep(),
            "Editor advanced without Play");
    require(document.play() && document.playing() && !document.paused() && document.simulationTick() == 0 &&
                &document.displayWorld() != &editor && !document.displayWorld().isAlive(original) &&
                document.selectedId() == boxId && !document.runtimeSelection().isEmpty(),
            "Play did not create an isolated world from the current selection");
    require(!document.singleStep() && !document.setSelectedPosition(0, 10, 0) && !document.saveScene(map),
            "Running simulation accepted a manual step, edit or save");
    require(document.pause() && document.playing() && document.paused() && !document.canUndo() && !document.canRedo(),
            "Pause left Play mode or exposed editor history");
    const auto pausedTick = document.simulationTick();
    QTest::qWait(60);
    require(document.simulationTick() == pausedTick, "Paused simulation kept advancing");
    const auto height = [&] {
        const auto& world = document.displayWorld();
        return world.localTransform(world.find(boxUuid).value()).value().value().position[1];
    };
    require(height() == 3 && document.singleStep() && document.paused() &&
                document.simulationTick() == pausedTick + 1 && height() < 3 && height() > 2.99f,
            "Single-step did not advance one falling tick from the unsaved position");
    const auto meshes = document.meshInstances();
    require(meshes.size() == 1 && meshes.front().entityId == boxUuid && meshes.front().worldFromModel[13] == height(),
            "Viewport received the editor pose instead of the simulation pose");
    require(meshes.front().finish == kinetik::world::SurfaceFinish::graphite &&
                !document.setSelectedSurfaceFinish(boxId, 0) && document.selectedSurfaceFinish() == 3,
            "Play lost or allowed editing of a mesh finish");
    require(editor.localTransform(original).value() == initial && document.dirty(), "Play changed the editor source");
    require(!document.createEntity(false) && !document.deleteSelected() && !document.undo() && !document.redo() &&
                !document.renameSelected(boxId, QStringLiteral("Изменено")) && !document.setSelectedMeshAsset({}) &&
                !document.setSelectedPosition(1, 2, 3) && !document.setSelectedRotationDegrees(1, 2, 3) &&
                !document.setSelectedScale(2, 2, 2) && !document.setSelectedBoxCollider(1, 1, 1) &&
                !document.removeSelectedRigidBody(boxId) &&
                !document.setSelectedRigidBody(boxId, StudioDocument::StaticBody, 2, 1, 0.5, true),
            "Paused simulation accepted a document edit");
    require(!document.translateSelectedWorld(boxId, {0, 1, 0}) && !document.rotateSelectedLocal(boxId, 0, 1) &&
                !document.scaleSelectedLocal(boxId, 0, 2), "Paused simulation accepted a gizmo edit");
    require(!document.newScene() && !document.openScene(map) && !document.placePrefab(prefab) &&
                !document.savePrefab(prefab) && !document.saveScene(copy) && !QFile::exists(copy.toLocalFile()) &&
                readSavedFile(map) == mapBytes && readSavedFile(prefab) == prefabBytes,
            "Play allowed file operations or changed saved data");
    bool contacted = false;
    for (int tick = 0; tick < 120; ++tick) {
        require(document.singleStep(), "Paused simulation rejected a step");
        contacted = contacted || document.contactCount() > 0;
    }
    require(contacted && std::abs(height() - 0.5f) < 0.04f, "Box missed the floor or contact inspection failed");
    require(document.restart() && document.playing() && !document.paused() && document.simulationTick() == 0 &&
                document.contactCount() == 0 && height() == 3, "Restart retained a previous pose, clock or contacts");
    require(document.pause() && document.singleStep() && document.play() && !document.paused() &&
                document.simulationTick() == 1, "Resume reset the simulation");
    require(QTest::qWaitFor([&] { return document.simulationTick() > 1 && height() < 2.995f; }, 2000),
            "Resuming Play did not restart the simulation timer");
    const auto boxInspection = document.runtimeSelection();
    document.setSelectedId(floorId);
    require(document.selectedId() == floorId && !document.runtimeSelection().isEmpty() &&
                document.runtimeSelection() != boxInspection && !document.removeSelectedBoxCollider() &&
                !document.reparentSelected(boxId), "Runtime selection failed or allowed editing the floor");
    require(document.stop() && !document.playing() && !document.paused() && &document.displayWorld() == &editor &&
                document.rowCount() == 2 && document.selectedId() == boxId && document.url() == map &&
                document.dirty() && document.canUndo() && document.canRedo() && height() == 3,
            "Stop lost document identity, selection, dirty state or history");
    QTest::qWait(60);
    require(document.simulationTick() == 0 && document.contactCount() == 0 && height() == 3,
            "Simulation timer or contact state survived Stop");
    require(document.redo() && height() == 4 && document.undo() && height() == 3 && document.undo() &&
                height() == 2 && !document.dirty() && document.redo() && height() == 3,
            "Play changed the editor history or saved revision");
    require(document.play() && document.simulationTick() == 0 && height() == 3 && document.stop() &&
                document.undo() && document.saveScene(map) && readSavedFile(map) == mapBytes,
            "Second Play or save after Stop changed the authored scene");
}

void checkPrefabFiles(const QTemporaryDir& folder)
{
    StudioDocument document;
    const QAbstractItemModelTester modelTest{&document, QAbstractItemModelTester::FailureReportingMode::Fatal};
    const auto prefabPath = folder.filePath(QStringLiteral("Группа моделей prefab 地図 🌍.prefab.json"));
    const auto prefabUrl = QUrl::fromLocalFile(prefabPath);
    const auto prefabFile = std::filesystem::path{prefabPath.toStdWString()};
    const auto scenePath = folder.filePath(QStringLiteral("Карта с экземплярами.json"));
    const auto sceneUrl = QUrl::fromLocalFile(scenePath);
    const auto meshUuid = QStringLiteral("6a05ad18-3098-4811-a3cb-1480923b969c");

    require(document.createEntity(false), "Could not create the prefab root");
    const auto sourceRoot = document.selectedId();
    require(!document.setSelectedSurfaceFinish(sourceRoot, 1) && document.selectedSurfaceFinish() == 0,
            "Entity accepted a surface finish without a mesh");
    require(document.setSelectedMeshAsset(meshUuid) && document.selectedMeshAsset() == meshUuid &&
                document.undo() && document.selectedMeshAsset().isEmpty() &&
                document.redo() && document.selectedMeshAsset() == meshUuid,
            "Assigning a mesh did not form one undoable command");
    require(!document.setSelectedSurfaceFinish({}, 1) && !document.setSelectedSurfaceFinish(sourceRoot, -1) &&
                !document.setSelectedSurfaceFinish(sourceRoot, 4) && document.selectedSurfaceFinish() == 0,
            "Invalid or stale surface edit changed a mesh");
    require(document.setSelectedSurfaceFinish(sourceRoot, 2) && document.selectedSurfaceFinish() == 2 &&
                document.setSelectedSurfaceFinish(sourceRoot, 0) && document.selectedSurfaceFinish() == 0 &&
                document.undo() && document.selectedSurfaceFinish() == 2 &&
                document.redo() && document.selectedSurfaceFinish() == 0 && document.undo(),
            "Resetting to the model material did not form one undoable command");
    const auto local = document.selectedMeshInstancesLocal(sourceRoot);
    require(local.size() == 1 && local.front().finish == kinetik::world::SurfaceFinish::clay,
            "Selected mesh did not expose its surface finish");
    const QVector3D box{0.5f, 2.0f, 1.25f};
    require(document.setSelectedBoxCollider(box.x(), box.y(), box.z()) && document.hasSelectedBoxCollider() &&
                document.selectedBoxHalfExtents() == box && document.undo() &&
                !document.hasSelectedBoxCollider() && document.redo() && document.selectedBoxHalfExtents() == box,
            "Assigning a box collider did not form one undoable command");
    require(!document.setSelectedBoxCollider(0.0, 1.0, 1.0) && document.selectedBoxHalfExtents() == box,
            "Invalid box collider changed the selected component");
    require(document.setSelectedRigidBody(sourceRoot, StudioDocument::DynamicBody, 2, 0.5, 0.125, true),
            "Could not assign prefab body");
    require(document.setSelectedPosition(2, 0, 0) && document.createEntity(true), "Could not create the prefab child");
    const auto sourceChild = document.selectedId();
    require(document.setSelectedPosition(1, 0, 0), "Could not set prefab child position");
    document.setSelectedId(sourceRoot);
    require(document.savePrefab(prefabUrl) && document.rowCount() == 2 && document.selectedId() == sourceRoot,
            "Saving the selected subtree did not leave the source scene intact");

    const auto prefab = kinetik::serialization::loadPrefab(prefabFile);
    const auto sourceRootId = kinetik::core::parseUuid(sourceRoot.toStdString());
    const auto sourceChildId = kinetik::core::parseUuid(sourceChild.toStdString());
    require(prefab.world->parent(prefab.world->find(sourceChildId).value()).value() ==
                prefab.world->find(sourceRootId),
            "Prefab JSON did not retain the original local entity IDs and parent");
    require(prefab.world->meshAsset(prefab.world->find(sourceRootId).value()).value() ==
                kinetik::core::parseUuid(meshUuid.toStdString()),
            "Prefab JSON lost its mesh asset UUID");
    require(prefab.world->surfaceFinish(prefab.world->find(sourceRootId).value()).value() ==
                kinetik::world::SurfaceFinish::clay, "Prefab JSON lost its surface finish");
    require(prefab.world->boxCollider(prefab.world->find(sourceRootId).value()).value() ==
                kinetik::world::BoxHalfExtents{box.x(), box.y(), box.z()},
            "Prefab JSON lost its authored box collider");
    require(prefab.world->rigidBody(prefab.world->find(sourceRootId).value()).value() ==
                kinetik::world::RigidBody{kinetik::world::MotionType::dynamic, 2, 0.5f, 0.125f, true},
            "Prefab JSON lost the rigid body");
    require(document.savePrefab(prefabUrl) && kinetik::serialization::loadPrefab(prefabFile).id == prefab.id,
            "Overwriting the prefab changed its stable UUID");

    require(document.newScene() && document.placePrefab(prefabUrl) && document.rowCount() == 2,
            "Studio could not place a prefab in a new scene");
    const auto firstInstance = document.selectedId();
    require(!firstInstance.isEmpty() && firstInstance != sourceRoot && document.selectedPosition() == QVector3D{2, 0, 0},
            "Placement did not select the new root or preserve its Transform");
    require(document.placePrefab(prefabUrl) && document.rowCount() == 4, "Studio could not place a second instance");
    const auto secondInstance = document.selectedId();
    require(!secondInstance.isEmpty() && secondInstance != firstInstance && secondInstance != sourceRoot,
            "Second placement reused an existing root UUID");
    require(document.undo() && document.rowCount() == 2 && document.redo() && document.rowCount() == 4,
            "Undo and redo did not replay an entire instance");

    require(document.saveScene(sceneUrl) && !document.dirty(), "Could not save the scene with two instances");
    require(!document.placePrefab(sceneUrl) && document.rowCount() == 4 && !document.dirty() &&
                !document.errorMessage().isEmpty(),
            "Placing a scene as a prefab changed the authoring scene");
    require(document.openScene(sceneUrl) && document.rowCount() == 4, "Placed entities did not survive scene reload");
    for (const auto& instance : {firstInstance, secondInstance}) {
        document.setSelectedId(instance);
        require(document.selectedId() == instance && document.selectedParentId().isEmpty() &&
                    document.selectedPosition() == QVector3D{2, 0, 0} && document.selectedMeshAsset() == meshUuid &&
                    document.selectedSurfaceFinish() == 2 && document.selectedBoxHalfExtents() == box,
                "Reopened scene did not preserve a placed root, Transform, mesh, finish and box");
        require(document.hasSelectedRigidBody() && document.selectedBodyMotion() == StudioDocument::DynamicBody &&
                    document.selectedBodyMassKg() == 2 && document.selectedBodyRestitution() == 0.125f &&
                    document.selectedBodyContinuous(), "Reopened scene lost a placed body");
    }
}

} // namespace

int main(int argc, char** argv) try
{
    const QCoreApplication app{argc, argv};
    StudioDocument document;
    const QAbstractItemModelTester modelTest{&document, QAbstractItemModelTester::FailureReportingMode::Fatal};
    require(document.rowCount() == 0 && !document.dirty(), "New scene is not clean and empty");
    require(document.createEntity(false), "Failed to create a root");
    const auto root = document.selectedId();
    require(document.setSelectedPosition(2, 0, 0), "Failed to edit root position");
    require(document.createEntity(true), "Failed to create a child");
    const auto child = document.selectedId();
    require(document.selectedParentId() == root && document.rowCount() == 2, "Missing child or parent");
    require(document.selectedRow() == 1 && document.selectedDisplayName() == QStringLiteral("Object 2"),
            "Unnamed objects need a readable hierarchy label");
    require(!document.renameSelected(root, QStringLiteral("Wrong object")) &&
            document.renameSelected(child, QStringLiteral(" Барьер 東 ")) &&
            document.selectedName() == QStringLiteral("Барьер 東") && document.undo() && document.selectedName().isEmpty() &&
            document.redo() && document.selectedDisplayName() == QStringLiteral("Барьер 東"),
            "Name edit and its undo/redo did not update the hierarchy");
    const auto row = document.index(1, 0);
    require(document.data(row, role(document, "entityId")).toString() == child &&
            document.data(row, role(document, "depth")).toInt() == 1, "Incorrect hierarchy roles");
    require(document.setSelectedPosition(1, 0, 0), "Failed to edit child position");
    require(document.selectedWorldPosition() == QVector3D{3, 0, 0}, "Preview origin ignored parent transform");
    require(document.undo() && document.selectedPosition() == QVector3D{}, "Undo did not restore the child's local position");
    require(document.redo() && document.selectedPosition() == QVector3D{1, 0, 0}, "Redo did not restore the edit");

    const QTemporaryDir folder;
    require(folder.isValid(), "Failed to create a temporary directory");
    const auto file = QUrl::fromLocalFile(folder.filePath(QStringLiteral("Карта мира 地図 🌍.json")));
    require(document.saveScene(file) && !document.dirty() && document.url() == file, "Atomic save under Unicode path failed");
    require(document.setSelectedPosition(5, 0, 0) && document.dirty(), "Local edit does not mark the scene dirty");
    require(!document.saveScene(QUrl::fromLocalFile(folder.path())) && document.dirty() && document.url() == file,
            "Failed save changed the document's revision or file");
    require(document.openScene(file) && !document.dirty() && !document.canUndo(), "Open did not replace the document and history");
    document.setSelectedId(child);
    require(document.selectedParentId() == root && document.selectedPosition() == QVector3D{1, 0, 0} &&
            document.selectedName() == QStringLiteral("Барьер 東"),
            "Saved file did not preserve hierarchy and transform");

    const auto corruptFile = folder.filePath(QStringLiteral("Повреждённая сцена.json"));
    QFile corrupt{corruptFile};
    require(corrupt.open(QIODevice::WriteOnly) && corrupt.write("{\"schemaVersion\":999}") > 0,
            "Failed to prepare a rejected scene");
    corrupt.close();
    require(!document.openScene(QUrl::fromLocalFile(corruptFile)) && !document.errorMessage().isEmpty(),
            "Invalid scene did not report a diagnostic");
    require(document.rowCount() == 2 && document.url() == file && document.selectedId() == child,
            "Failed open modified the active document");
    checkGizmoTransforms(document, folder);
    checkAnchoredScale();
    checkInspectorTransforms(document, folder);
    checkLighting(folder);
    checkBodyEdits();
    checkSegmentEdits(folder);
    checkPlayInEditor(folder);
    checkPrefabFiles(folder);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
