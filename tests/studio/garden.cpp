#include "studio_document.hpp"

#include <kinetik/forge/asset_registry.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {

QByteArray readScene(const QString& path)
{
    QFile file{path};
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error{"Cannot read saved garden"};
    const auto bytes = file.readAll();
    if (bytes.isEmpty() || file.error() != QFileDevice::NoError) throw std::runtime_error{"Incomplete garden"};
    return bytes;
}

void authorGarden(const QString& root, const QDir& folder)
{
    const auto registry = kinetik::forge::AssetRegistry::scan(std::filesystem::path{root.toStdWString()});
    std::map<std::filesystem::path, QString> assets;
    for (const auto& asset : registry.assets()) {
        assets.emplace(asset.source, QString::fromStdString(kinetik::core::uuidString(asset.id.value)));
    }
    StudioDocument scene;
    const auto check = [&](bool ok, const char* operation) {
        if (!ok) throw std::runtime_error{std::string{operation} + ": " + scene.errorMessage().toStdString()};
    };
    check(scene.newScene() && scene.rowCount() == 0, "New scene");
    int count = 0;
    const auto place = [&](const char* mesh, const QString& label, double x, double y, double z,
                           double yaw = 0.0) {
        const auto& id = assets.at(mesh);
        const auto name = label + QStringLiteral(" %1").arg(++count, 2, 10, QLatin1Char{'0'});
        check(scene.createEntity(false) && scene.renameSelected(scene.selectedId(), name) &&
                  scene.setSelectedMeshAsset(id) && scene.setSelectedPosition(x, y, z) &&
                  scene.setSelectedRotationDegrees(0, yaw, 0) && scene.selectedMeshAsset() == id &&
                  scene.selectedName() == name && scene.rowCount() == count, mesh);
    };
    place("court-80-44.gltf", QStringLiteral("Брусчатка"), 0, -0.5, 0);
    check(scene.setSelectedBoxCollider(40, 0.5, 22), "Ground");
    place("clock.gltf", QStringLiteral("Часовая башня"), 0, 11, -13);
    check(scene.setSelectedBoxCollider(5.5, 11, 8), "Clock tower");
    for (const int side : {-1, 1}) {
        place("mansard.gltf", QStringLiteral("Гостиница"), side * 17, 9.5, -13);
        check(scene.setSelectedBoxCollider(9.5, 9.5, 7), "Hotel");
        place("kiosk.gltf", QStringLiteral("Ротонда"), side * 33, 3, -13);
        check(scene.setSelectedBoxCollider(3.5, 3, 3.5), "Kiosk");
        for (const int z : {-1, 9, 18}) {
            place("tree.gltf", QStringLiteral("Каштан"), side * 33, 2.8, z, side * z * 17);
            place("lamp.gltf", QStringLiteral("Фонарь"), side * 27, 0, z);
        }
        for (const int z : {0, 11}) {
            place("parterre.gltf", QStringLiteral("Цветник"), side * 13, 1, z);
            check(scene.setSelectedBoxCollider(4, 1, 2), "Flower bed");
            place("tree-small.gltf", QStringLiteral("Аллея"), side * 21, 2.8, z);
            place("lamp-flag.gltf", QStringLiteral("Штандарт"), side * 7, 0, z, side > 0 ? 180 : 0);
        }
        for (const int x : {11, 23}) {
            place("wall.gltf", QStringLiteral("Парадная ограда"), side * x, 1.25, 20);
            check(scene.setSelectedBoxCollider(6, 1.25, 1) &&
                      scene.setSelectedDestructibleSegment(scene.selectedId(), 100, 4), "Garden wall");
            if (x == 23) {
                check(scene.setSelectedSurfaceFinish(scene.selectedId(), 1), "Outer wall material");
            }
        }
    }
    const auto wall = scene.selectedId();
    check(scene.selectedSurfaceFinish() == 1 &&
              scene.undo() && scene.selectedSurfaceFinish() == 0 &&
              scene.redo() && scene.selectedSurfaceFinish() == 1, "Wall material");
    const auto light = [&](StudioDocument::LightField field, float value) {
        check(scene.previewLighting(field, value) && scene.commitLighting(), "Sun settings");
    };
    light(StudioDocument::SunAzimuth, 325);
    light(StudioDocument::SunElevation, 34);
    light(StudioDocument::SunIntensity, 3.8f);
    light(StudioDocument::AmbientLight, 0.35f);
    light(StudioDocument::Exposure, 0.4f);
    const auto lighting = scene.lighting();
    const auto file = folder.filePath(QStringLiteral("Часовой сад.scene.json"));
    const auto copy = folder.filePath(QStringLiteral("Повторное сохранение.scene.json"));
    const auto url = QUrl::fromLocalFile(file);
    check(scene.saveScene(url) && !scene.dirty() && scene.newScene() && scene.rowCount() == 0 &&
              scene.openScene(url) && scene.rowCount() == count && !scene.canUndo(), "Reopen garden");
    scene.setSelectedId(wall);
    check(scene.selectedSurfaceFinish() == 1 && scene.selectedSegmentHealth() == 100 &&
              scene.hasSelectedDestructibleSegment() && scene.lighting() == lighting &&
              scene.selectedPosition() == QVector3D{23, 1.25f, 20}, "Reopened state");
    check(scene.saveScene(QUrl::fromLocalFile(copy)) && readScene(file) == readScene(copy), "Scene round trip");
    std::cout << "garden_entities=" << count << '\n';
}

} // namespace

int main(int argc, char** argv) try
{
    const QCoreApplication app{argc, argv};
    const auto args = app.arguments();
    const bool keep = args.size() == 4 && args.last() == QStringLiteral("--keep");
    if (args.size() != 3 && !keep) throw std::runtime_error{"Expected asset root, temporary root and optional --keep"};
    const QDir root{args.at(2)};
    if (!root.mkpath(QStringLiteral("."))) throw std::runtime_error{"Cannot create test directory"};
    QTemporaryDir folder{root.filePath(QStringLiteral("garden-XXXXXX"))};
    if (!folder.isValid()) throw std::runtime_error{"Cannot create garden directory"};
    authorGarden(args.at(1), QDir{folder.path()});
    if (keep) {
        folder.setAutoRemove(false);
        std::cout << "garden_directory=" << QDir{folder.path()}.dirName().toStdString() << '\n';
    }
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
