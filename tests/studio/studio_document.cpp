#include "studio_document.hpp"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdlib>
#include <iostream>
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
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
