#include "studio_document.hpp"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <array>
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

int role(const StudioDocument& model, const QByteArray& name)
{
    return model.roleNames().key(name, -1);
}

void checkWorldTranslation(StudioDocument& document, const QTemporaryDir& folder)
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
    const kinetik::world::LocalTransform local{.position = {1, -2, 3}, .rotation = rotation, .scale = {3, 2, 1}};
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

    const auto path = folder.filePath(QStringLiteral("Проверка перемещения.json"));
    {
        std::ofstream output{std::filesystem::path{path.toStdWString()}, std::ios::binary};
        kinetik::serialization::saveScene(output, sceneId, world);
    }
    const auto file = QUrl::fromLocalFile(path);
    require(document.openScene(file), "Could not open the world-translation scene");
    const auto id = QString::fromStdString(kinetik::core::uuidString(childId));
    document.setSelectedId(id);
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
    require(document.selectedParentId() == root && document.selectedPosition() == QVector3D{1, 0, 0},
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
    checkWorldTranslation(document, folder);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
