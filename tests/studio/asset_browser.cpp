#include "asset_browser.hpp"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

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

void waitForIdle(const AssetBrowser& browser)
{
    require(QTest::qWaitFor([&] { return !browser.busy(); }, 10'000),
            "Asset Browser operation timed out");
}

void writeFixture(const QString& path, const QByteArray& bytes)
{
    QFile file{path};
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush(),
            "Cannot write temporary asset fixture");
}

QString metadataId(const QString& path)
{
    QFile file{path};
    require(file.open(QIODevice::ReadOnly), "Successful import did not write metadata");
    return QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("id")).toString();
}

QString rowValue(const AssetBrowser& browser, int role)
{
    require(browser.rowCount() == 1, "Expected exactly one registered asset");
    return browser.data(browser.index(0, 0), role).toString();
}

} // namespace

int main(int argc, char** argv)
try {
    const QCoreApplication application{argc, argv};
    const auto arguments = QCoreApplication::arguments();
    require(arguments.size() == 3, "Pass the source glTF and the test workspace");
    const auto workspace = arguments.at(2);
    require(QDir{}.mkpath(workspace), "Cannot create test workspace");
    const QDir workspaceDir{workspace};
    const QTemporaryDir temporary{workspaceDir.absoluteFilePath(QStringLiteral("Браузер ресурсов-XXXXXX"))};
    require(temporary.isValid(), "Cannot create isolated Unicode test directory");
    const auto directory = temporary.filePath(QStringLiteral("Исходные модели"));
    const auto outside = temporary.filePath(QStringLiteral("Исходные модели рядом"));
    require(QDir{}.mkdir(directory) && QDir{}.mkdir(outside), "Cannot create test asset roots");
    const auto root = QUrl::fromLocalFile(directory);

    const auto fileName = QStringLiteral("Модель для импорта.gltf");
    const auto gltf = QDir{directory}.filePath(fileName);
    const auto metaSuffix = QStringLiteral(".asset.meta");
    const auto outsideGltf = QDir{outside}.filePath(fileName);
    require(QFile::copy(arguments.at(1), gltf) && QFile::copy(arguments.at(1), outsideGltf),
            "Cannot copy the glTF test fixture");

    AssetBrowser browser;
    const QAbstractItemModelTester tester{&browser, QAbstractItemModelTester::FailureReportingMode::Fatal};
    const int idRole = browser.roleNames().key(QByteArrayLiteral("assetId"), -1);
    const int pathRole = browser.roleNames().key(QByteArrayLiteral("assetPath"), -1);
    require(idRole >= Qt::UserRole && pathRole >= Qt::UserRole && idRole != pathRole,
            "The QML model roles are missing");

    browser.openRoot(root);
    require(browser.busy(), "Opening the asset root did not start asynchronous work");
    waitForIdle(browser);
    require(browser.root() == root && browser.rootPath() == directory && browser.rowCount() == 0,
            "Opening the asset root did not produce an empty registry");

    browser.importGltf(QUrl::fromLocalFile(gltf));
    require(browser.busy(), "Importing glTF did not start asynchronous work");
    waitForIdle(browser);
    const auto id = rowValue(browser, idRole);
    require(!QUuid::fromString(id).isNull() && metadataId(gltf + metaSuffix) == id &&
            rowValue(browser, pathRole) == fileName, "The import did not expose the registered asset");
    const auto successfulStatus = browser.status();

    browser.importGltf(QUrl::fromLocalFile(gltf));
    waitForIdle(browser);
    require(rowValue(browser, idRole) == id && metadataId(gltf + metaSuffix) == id,
            "Reimporting the same glTF changed its persistent UUID");

    const auto alternateRoot = temporary.filePath(QStringLiteral("ИСХОДНЫЕ МОДЕЛИ"));
    const auto alternateGltf = QDir{alternateRoot}.filePath(fileName);
    if (QFile::exists(alternateGltf)) {
        browser.importGltf(QUrl::fromLocalFile(alternateGltf));
        waitForIdle(browser);
        require(browser.status() == successfulStatus && rowValue(browser, idRole) == id,
                "Import through the case-insensitive spelling changed the registered asset");
    }

    const auto malformedGltf = QDir{directory}.filePath(QStringLiteral("Повреждённая модель.gltf"));
    writeFixture(malformedGltf, QByteArrayLiteral("{invalid glTF"));
    browser.importGltf(QUrl::fromLocalFile(malformedGltf));
    waitForIdle(browser);
    require(!browser.status().isEmpty() && browser.status() != successfulStatus &&
            !QFile::exists(malformedGltf + metaSuffix) && rowValue(browser, idRole) == id &&
            rowValue(browser, pathRole) == fileName, "Invalid glTF changed the registry or created metadata");

    browser.importGltf(QUrl::fromLocalFile(outsideGltf));
    waitForIdle(browser);
    require(!browser.status().isEmpty() && !QFile::exists(outsideGltf + metaSuffix) &&
            rowValue(browser, idRole) == id && rowValue(browser, pathRole) == fileName,
            "Import accepted a file from a sibling directory");

    const auto movedName = QStringLiteral("Перемещённая модель.gltf");
    const auto movedGltf = QDir{directory}.filePath(movedName);
    require(QFile::rename(gltf, movedGltf) && QFile::rename(gltf + metaSuffix, movedGltf + metaSuffix),
            "Cannot move the registered asset and its metadata");
    browser.refresh();
    waitForIdle(browser);
    require(rowValue(browser, idRole) == id && rowValue(browser, pathRole) == movedName,
            "Refreshing a moved asset did not preserve its UUID");

    writeFixture(outsideGltf + metaSuffix, QByteArrayLiteral("{invalid metadata"));
    const auto refreshStatus = browser.status();
    browser.openRoot(QUrl::fromLocalFile(outside));
    waitForIdle(browser);
    require(browser.root() == root && browser.rootPath() == directory &&
            !browser.status().isEmpty() && browser.status() != refreshStatus &&
            rowValue(browser, idRole) == id && rowValue(browser, pathRole) == movedName,
            "Opening a corrupt registry did not retain the last successful snapshot");
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
