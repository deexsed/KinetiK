#include "asset_browser.hpp"

#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>
#include <QtEndian>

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

AssetBrowser::ThumbnailJob waitForThumbnail(const AssetBrowser& browser)
{
    require(QTest::qWaitFor([&] { return browser.thumbnailJob().has_value(); }, 10'000),
            "Asset Browser did not prepare a thumbnail render job");
    auto job = browser.thumbnailJob().value();
    require(static_cast<bool>(job.model), "Thumbnail request did not carry imported geometry");
    return job;
}

QImage pixels(Qt::GlobalColor color, int edge = AssetBrowser::thumbnailEdge)
{
    QImage image{edge, edge, QImage::Format_RGBA8888};
    image.fill(color);
    return image;
}

QString providerKey(const QUrl& url)
{
    require(url.scheme() == QStringLiteral("image") && url.host() == QStringLiteral("kinetik-asset"),
            "Thumbnail did not expose a URL for the Studio image provider");
    return url.path().mid(1);
}

QByteArray binaryFixture(const QString& source)
{
    QFile fixture{source};
    require(fixture.open(QIODevice::ReadOnly), "Cannot read the source triangle");
    auto document = QJsonDocument::fromJson(fixture.readAll()).object();
    auto buffer = document["buffers"].toArray().first().toObject();
    const auto uri = buffer.take("uri").toString().toLatin1();
    const auto prefix = QByteArrayLiteral("data:application/octet-stream;base64,");
    require(uri.startsWith(prefix), "Triangle fixture must have an embedded buffer");
    auto bin = QByteArray::fromBase64(uri.sliced(prefix.size()));
    require(bin.size() == buffer["byteLength"].toInt(), "Triangle fixture has an invalid buffer length");
    document["buffers"] = QJsonArray{buffer};
    auto json = QJsonDocument{document}.toJson(QJsonDocument::Compact);
    json.append((4 - json.size() % 4) % 4, ' ');
    bin.append((4 - bin.size() % 4) % 4, '\0');

    QByteArray result{"glTF"};
    const auto appendU32 = [&result](quint32 value) {
        const auto little = qToLittleEndian(value);
        result.append(reinterpret_cast<const char*>(&little), sizeof(little));
    };
    appendU32(2);
    appendU32(static_cast<quint32>(12 + 8 + json.size() + 8 + bin.size()));
    appendU32(static_cast<quint32>(json.size()));
    result.append("JSON", 4);
    result.append(json);
    appendU32(static_cast<quint32>(bin.size()));
    result.append("BIN\0", 4);
    result.append(bin);
    return result;
}

void checkBinaryModel(const QString& source, const QString& directory)
{
    AssetBrowser browser;
    const auto root = QUrl::fromLocalFile(directory);
    const auto name = QStringLiteral("Двоичная модель.GLB");
    const auto model = QDir{directory}.filePath(name);
    const auto metaSuffix = QStringLiteral(".asset.meta");
    writeFixture(model, binaryFixture(source));
    browser.openRoot(root);
    waitForIdle(browser);

    browser.importGltf(QUrl::fromLocalFile(model));
    require(browser.busy(), "Importing GLB did not start asynchronous work");
    waitForIdle(browser);
    const auto idRole = browser.roleNames().key("assetId", -1);
    const auto modelRole = browser.roleNames().key("assetIsModel", -1);
    const auto id = rowValue(browser, idRole);
    require(!QUuid::fromString(id).isNull() && metadataId(model + metaSuffix) == id &&
                rowValue(browser, browser.roleNames().key("assetPath", -1)) == name &&
                browser.data(browser.index(0, 0), modelRole).toBool(),
            "GLB import did not expose the UUID and model role required for preview and assignment");

    browser.refresh();
    waitForIdle(browser);
    require(rowValue(browser, idRole) == id, "Refreshing the catalogue changed the GLB UUID");
    browser.previewGltf(id);
    waitForIdle(browser);
    require(browser.previewActive(), "GLB could not be previewed");
    const auto subscription = browser.requestThumbnail(0, id);
    require(subscription != 0, "GLB could not subscribe to thumbnails");
    const auto job = waitForThumbnail(browser);
    require(job.model == browser.preview(), "GLB preview and thumbnail did not use the same compiled model");
    browser.completeThumbnail(job.ticket, pixels(Qt::red));
    browser.releaseThumbnail(subscription);

    const auto uuid = kinetik::core::parseUuid(id.toStdString());
    browser.resolveSceneMeshes({uuid});
    require(QTest::qWaitFor([&] { return browser.sceneMeshes().contains(uuid); }, 10'000) &&
                browser.sceneMeshes().at(uuid) == browser.preview(),
            "A GLB assigned by asset UUID could not resolve its scene mesh");

    const auto malformed = QDir{directory}.filePath(QStringLiteral("Повреждённая модель.glb"));
    writeFixture(malformed, QByteArrayLiteral("glTF"));
    browser.importGltf(QUrl::fromLocalFile(malformed));
    waitForIdle(browser);
    require(!browser.status().isEmpty() && !QFile::exists(malformed + metaSuffix) &&
                rowValue(browser, idRole) == id && browser.previewActive(),
            "Malformed GLB changed the registry or preview");
}

void checkSceneModelBudget(const QString& source, const QString& directory)
{
    AssetBrowser browser{nullptr, 1024};
    QFile fixture{source};
    require(fixture.open(QIODevice::ReadOnly), "Cannot read the scene budget model fixture");
    const auto triangle = fixture.readAll();
    const auto addModel = [&](const QString& name, const QByteArray& bytes) {
        const auto path = QDir{directory}.filePath(name + QStringLiteral(".gltf"));
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto meta = QJsonDocument{QJsonObject{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("id"), id}}};
        writeFixture(path, bytes);
        writeFixture(path + QStringLiteral(".asset.meta"), meta.toJson(QJsonDocument::Compact));
        return kinetik::core::parseUuid(id.toStdString());
    };

    std::vector<kinetik::core::Uuid> aliases;
    std::vector<kinetik::core::Uuid> distinct;
    for (int i = 0; i < 8; ++i) {
        aliases.push_back(addModel(QStringLiteral("Общая модель %1").arg(i), triangle));
        distinct.push_back(addModel(QStringLiteral("Отдельная модель %1").arg(i), triangle + QByteArray(i + 1, ' ')));
    }
    browser.openRoot(QUrl::fromLocalFile(directory));
    waitForIdle(browser);
    require(browser.rowCount() == 16, "Budget fixtures are missing from the catalogue");

    browser.resolveSceneMeshes(aliases);
    require(QTest::qWaitFor([&] { return browser.sceneMeshes().size() == aliases.size(); }, 10'000) &&
                browser.sceneAssetError().isEmpty(), "The scene counted shared model storage more than once");
    const auto previous = browser.sceneMeshes();
    for (const auto& [id, model] : previous) {
        require(model == previous.begin()->second, "Identical sources did not reuse the same compiled model");
    }

    browser.resolveSceneMeshes(distinct);
    require(QTest::qWaitFor([&] { return !browser.sceneAssetError().isEmpty(); }, 10'000) &&
                browser.sceneAssetError().contains(QStringLiteral("memory budget")) &&
                browser.sceneAssetError().contains(QStringLiteral("Отдельная модель")) && browser.sceneMeshes() == previous,
            "An over-budget scene published a partial result or omitted the responsible asset");

    browser.resolveSceneMeshes({distinct.front()});
    require(QTest::qWaitFor([&] { return browser.sceneAssetError().isEmpty(); }, 10'000) &&
                browser.sceneMeshes().size() == 1 && browser.sceneMeshes().contains(distinct.front()),
            "Reducing scene size did not publish a fresh snapshot and clear the budget failure");
}

void checkProjects(AssetBrowser& browser, const QString& source, const QString& parent)
{
    QSignalSpy completed{&browser, &AssetBrowser::projectOperationFinished};
    const auto location = QUrl::fromLocalFile(parent);
    const auto projectName = QStringLiteral("Старая мельница 東");
    const auto checkResult = [&](bool success) {
        waitForIdle(browser);
        require(completed.size() == 1 && completed.takeFirst().at(0).toBool() == success,
                "Project operation did not report exactly one expected result");
    };
    require(browser.createProject(location, projectName) && browser.busy() &&
                !browser.createProject(location, QStringLiteral("Concurrent")),
            "Project jobs did not run exclusively");
    checkResult(true);
    const auto id = browser.projectId();
    const auto file = browser.projectFile();
    const QDir folder{QDir{parent}.filePath(projectName)};
    require(!QUuid::fromString(id).isNull() && browser.projectName() == projectName &&
                browser.rootPath() == folder.filePath(QStringLiteral("assets")) &&
                browser.mapsFolder().toLocalFile() == folder.filePath(QStringLiteral("maps")) &&
                file.toLocalFile() == folder.filePath(QStringLiteral("project.kinproj")) && browser.rowCount() == 0,
            "New project did not expose its identity and content folders");
    const auto gltf = QDir{browser.rootPath()}.filePath(QStringLiteral("Макет.gltf"));
    require(QFile::copy(source, gltf), "Cannot prepare a project asset");
    browser.importGltf(QUrl::fromLocalFile(gltf));
    waitForIdle(browser);
    const auto assetId = metadataId(gltf + QStringLiteral(".asset.meta"));
    browser.refresh();
    waitForIdle(browser);
    require(browser.projectId() == id && browser.rowCount() == 1 && completed.isEmpty(),
            "Asset import or refresh detached the project");
    require(browser.createProject(location, projectName), "Could not submit repeat creation");
    checkResult(false);
    require(browser.createProject(location, QStringLiteral("../outside")), "Could not submit invalid project name");
    checkResult(false);
    require(browser.openProject(QUrl::fromLocalFile(gltf)), "Could not submit invalid manifest");
    checkResult(false);
    require(browser.projectId() == id && browser.projectFile() == file && browser.rowCount() == 1,
            "Failed project switch discarded the previous catalogue");
    require(browser.createProject(location, QStringLiteral("Other")), "Could not create another project");
    checkResult(true);
    require(browser.projectId() != id && browser.rowCount() == 0, "New project retained the previous catalogue");
    const auto other = browser.projectId();
    const auto invalid = gltf + QStringLiteral(".invalid.asset.meta");
    writeFixture(invalid, QByteArrayLiteral("{invalid metadata"));
    require(browser.openProject(file), "Could not submit a project with invalid metadata");
    checkResult(false);
    require(browser.projectId() == other && browser.rowCount() == 0 && QFile::remove(invalid),
            "A registry error replaced the current project");
    const auto previousRoot = browser.root();
    require(browser.openProject(file), "Could not start a cancellable project switch");
    browser.cancelProjectSwitch();
    checkResult(false);
    require(browser.projectId() == other && browser.root() == previousRoot && browser.rowCount() == 0,
            "Cancelled switch replaced the active project or its assets");
    require(browser.openProject(file), "Could not reopen an existing project");
    checkResult(true);
    require(browser.projectId() == id && browser.projectFile() == file &&
                rowValue(browser, browser.roleNames().key("assetId", -1)) == assetId,
            "Reopening a project lost the project ID or asset registry");
}

void checkTextureRevision(AssetBrowser& browser, const QString& source, const QString& directory)
{
    QFile fixture{source};
    require(fixture.open(QIODevice::ReadOnly), "Cannot read the source triangle");
    auto document = QJsonDocument::fromJson(fixture.readAll()).object();
    auto primitive = document["meshes"].toArray().first().toObject()["primitives"].toArray().first().toObject();
    primitive["material"] = 0;
    document["meshes"] = QJsonArray{QJsonObject{{"primitives", QJsonArray{primitive}}}};
    document["images"] = QJsonArray{QJsonObject{{"uri", "color.png"}}};
    document["textures"] = QJsonArray{QJsonObject{{"source", 0}}};
    const QJsonObject pbr{{"baseColorTexture", QJsonObject{{"index", 0}}}};
    document["materials"] = QJsonArray{QJsonObject{{"pbrMetallicRoughness", pbr}}};
    const auto gltf = QDir{directory}.filePath(QStringLiteral("Модель с текстурой.gltf"));
    const auto png = QDir{directory}.filePath(QStringLiteral("color.png"));
    writeFixture(gltf, QJsonDocument{document}.toJson());
    require(pixels(Qt::red, 8).save(png), "Cannot create a PNG dependency");
    browser.openRoot(QUrl::fromLocalFile(directory));
    waitForIdle(browser);
    browser.importGltf(QUrl::fromLocalFile(gltf));
    waitForIdle(browser);
    const auto id = rowValue(browser, browser.roleNames().key("assetId", -1));
    const auto uuid = kinetik::core::parseUuid(id.toStdString());
    const auto thumbnailRole = browser.roleNames().key("assetThumbnail", -1);
    const auto verifySharedModel = [&] {
        require(browser.requestThumbnail(0, id) != 0, "Cannot subscribe to textured model");
        const auto job = waitForThumbnail(browser);
        require(browser.preview() == job.model && browser.sceneMeshes().size() == 1 &&
                    browser.sceneMeshes().at(uuid) == job.model,
                "Scene, preview and thumbnail did not share a compiled revision");
        browser.completeThumbnail(job.ticket, pixels(Qt::white));
        const auto url = browser.data(browser.index(0, 0), thumbnailRole).toUrl();
        require(!url.isEmpty(), "The textured model has no thumbnail URL");
        return url;
    };

    browser.previewGltf(id);
    waitForIdle(browser);
    browser.resolveSceneMeshes({uuid});
    const auto previousUrl = verifySharedModel();
    const auto previous = browser.preview();
    require(pixels(Qt::green, 8).save(png), "Cannot edit the external texture");
    browser.refresh();
    waitForIdle(browser);
    require(browser.preview() && browser.preview() != previous && verifySharedModel() != previousUrl,
            "Editing only the PNG left the preview or thumbnail at the old revision");

    writeFixture(png, QByteArrayLiteral("invalid PNG"));
    browser.refresh();
    waitForIdle(browser);
    require(!browser.previewActive() && browser.requestThumbnail(0, id) != 0 &&
                QTest::qWaitFor([&] {
                    return browser.sceneMeshes().empty() && !browser.sceneAssetError().isEmpty() &&
                           !rowValue(browser, browser.roleNames().key("assetThumbnailError", -1)).isEmpty();
                }, 10'000) && !browser.thumbnailJob(),
            "A corrupt PNG dependency reused a stale visual");
    require(pixels(Qt::red, 8).save(png), "Cannot restore the external texture");
    browser.refresh();
    waitForIdle(browser);
    browser.previewGltf(id);
    waitForIdle(browser);
    require(browser.preview() == previous && verifySharedModel() == previousUrl && browser.sceneAssetError().isEmpty(),
            "Restoring the PNG did not recover the original visual revision");
    browser.resolveSceneMeshes({});
}

void checkThumbnails(AssetBrowser& browser, const QString& fixture, const QString& directory)
{
    const int idRole = browser.roleNames().key(QByteArrayLiteral("assetId"), -1);
    const int sourceRole = browser.roleNames().key(QByteArrayLiteral("assetThumbnail"), -1);
    const int errorRole = browser.roleNames().key(QByteArrayLiteral("assetThumbnailError"), -1);
    require(sourceRole >= Qt::UserRole && errorRole >= Qt::UserRole && sourceRole != errorRole,
            "Thumbnail model roles are missing");
    const auto modelCount = static_cast<int>(AssetBrowser::thumbnailCapacity) + 1;
    for (int i = 0; i < modelCount; ++i) {
        const auto modelPath = QDir{directory}.filePath(QStringLiteral("Модель %1.gltf").arg(i, 3, 10, QLatin1Char('0')));
        require(QFile::copy(fixture, modelPath), "Cannot copy a thumbnail model fixture");
        const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto meta = QJsonDocument{QJsonObject{{QStringLiteral("schemaVersion"), 1}, {QStringLiteral("id"), id}}};
        writeFixture(modelPath + QStringLiteral(".asset.meta"), meta.toJson(QJsonDocument::Compact));
    }

    browser.openRoot(QUrl::fromLocalFile(directory));
    waitForIdle(browser);
    require(browser.rowCount() == modelCount && !browser.thumbnailJob(),
            "Catalogue load eagerly requested thumbnails or lost a fixture row");
    const auto assets = browser.thumbnailImages();
    const auto assetId = [&](int row) { return browser.data(browser.index(row, 0), idRole).toString(); };
    const auto assetUrl = [&](int row) { return browser.data(browser.index(row, 0), sourceRole).toUrl(); };
    require(browser.requestThumbnail(0, assetId(1)) == 0 && browser.requestThumbnail(-1, assetId(0)) == 0,
            "Thumbnail request accepted a mismatched or invalid row");
    const auto first = browser.requestThumbnail(0, assetId(0));
    const auto second = browser.requestThumbnail(1, assetId(1));
    require(first != 0 && second != 0 && first != second, "Visible assets did not receive unique subscriptions");
    const auto firstJob = waitForThumbnail(browser);
    browser.completeThumbnail(firstJob.ticket + 1, pixels(Qt::blue));
    require(assetUrl(0).isEmpty() && assetUrl(1).isEmpty(), "Stale thumbnail completion changed the catalogue");
    browser.completeThumbnail(firstJob.ticket, pixels(Qt::red));
    const auto firstSource = assetUrl(0);
    require(assets->find(providerKey(firstSource)).pixelColor(0, 0) == QColor{Qt::red},
            "Image store did not expose the pixels supplied by the renderer");
    const auto secondJob = waitForThumbnail(browser);
    require(secondJob.ticket != firstJob.ticket, "Distinct visible assets shared a render ticket");
    browser.completeThumbnail(secondJob.ticket, pixels(Qt::green));
    const auto secondSource = assetUrl(1);
    require(secondSource != firstSource && assets->find(providerKey(secondSource)).pixelColor(0, 0) == QColor{Qt::green},
            "Two registered IDs did not resolve to their own images");
    browser.releaseThumbnail(second);

    for (int row = 2; row < modelCount; ++row) {
        const auto subscription = browser.requestThumbnail(row, assetId(row));
        require(subscription != 0, "Could not request the next thumbnail in the catalogue");
        browser.completeThumbnail(waitForThumbnail(browser).ticket, pixels(Qt::yellow));
        browser.releaseThumbnail(subscription);
    }
    require(assetUrl(0) == firstSource && !assets->find(providerKey(firstSource)).isNull(),
            "Cache eviction removed a thumbnail for a subscribed delegate");
    require(assetUrl(1).isEmpty() && assets->find(providerKey(secondSource)).isNull(),
            "Image store retained an evicted thumbnail past its capacity");
    browser.releaseThumbnail(first);

    const auto third = browser.requestThumbnail(1, assetId(1));
    require(third != 0, "Could not schedule an evicted entry");
    const auto staleJob = waitForThumbnail(browser);
    browser.refresh();
    waitForIdle(browser);
    require(assetUrl(0).isEmpty() && assets->find(providerKey(firstSource)).isNull(),
            "Catalogue refresh did not invalidate its image store");
    const auto current = browser.requestThumbnail(1, assetId(1));
    require(current != 0, "Cannot subscribe to a refreshed catalogue row");
    browser.releaseThumbnail(third);
    browser.completeThumbnail(staleJob.ticket, pixels(Qt::blue));
    require(assetUrl(1).isEmpty(), "An old catalogue generation repopulated the refreshed model");
    browser.completeThumbnail(waitForThumbnail(browser).ticket, pixels(Qt::white, AssetBrowser::thumbnailEdge + 1));
    require(assetUrl(1).isEmpty() && !browser.data(browser.index(1, 0), errorRole).toString().isEmpty(),
            "The image store accepted an oversized thumbnail");

    const auto path = QDir{directory}.filePath(QStringLiteral("Модель 001.gltf"));
    QFile modified{path};
    require(modified.open(QIODevice::Append) && modified.write("\n") == 1, "Cannot modify thumbnail source fixture");
    modified.close();
    browser.refresh();
    waitForIdle(browser);
    const auto cancelled = browser.requestThumbnail(2, assetId(2));
    require(cancelled != 0, "Could not request a thumbnail before scrolling it offscreen");
    browser.releaseThumbnail(cancelled);
    require(browser.requestThumbnail(1, assetId(1)) != 0, "Could not request the modified thumbnail");
    browser.completeThumbnail(waitForThumbnail(browser).ticket, pixels(Qt::blue));
    require(assetUrl(2).isEmpty() && assetUrl(1) != secondSource &&
                assets->find(providerKey(assetUrl(1))).pixelColor(0, 0) == QColor{Qt::blue},
            "A hidden request reached the renderer or changing the source did not publish a new image URL");

    const auto asset = assetId(1);
    const auto original = assetUrl(1);
    require(!browser.requestMaterialThumbnail({}, 0) && !browser.requestMaterialThumbnail(asset, -1) &&
                !browser.requestMaterialThumbnail(asset, 4), "Invalid material thumbnail selection was accepted");
    const auto authored = browser.requestMaterialThumbnail(asset, 0);
    const auto url = [&](quint64 token) { return browser.thumbnailPreview(token).value(QStringLiteral("url")).toUrl(); };
    require(authored && url(authored) == original && !browser.thumbnailJob(),
            "Material inspector failed to reuse the original thumbnail");
    const auto chalk = browser.requestMaterialThumbnail(asset, 1);
    const auto graphite = browser.requestMaterialThumbnail(asset, 3);
    const auto firstFinish = waitForThumbnail(browser);
    require(firstFinish.finish == kinetik::world::SurfaceFinish::chalk && url(chalk).isEmpty(),
            "The first material thumbnail requested the wrong finish or reused the source image");
    browser.completeThumbnail(firstFinish.ticket, pixels(Qt::white));
    const auto secondFinish = waitForThumbnail(browser);
    require(secondFinish.finish == kinetik::world::SurfaceFinish::graphite && firstFinish.model == secondFinish.model,
            "Comparison thumbnails did not use the same model snapshot");
    browser.completeThumbnail(secondFinish.ticket, pixels(Qt::gray));
    require(url(chalk) != url(graphite) && url(authored) == original && assetUrl(1) == original &&
                assets->find(providerKey(url(chalk))).pixelColor(0, 0) == QColor{Qt::white} &&
                assets->find(providerKey(url(graphite))).pixelColor(0, 0) == QColor{Qt::gray} &&
                assets->find(providerKey(original)).pixelColor(0, 0) == QColor{Qt::blue},
            "Material previews replaced one another or the original catalogue thumbnail");
    const auto cancelledFinish = browser.requestMaterialThumbnail(asset, 2);
    const auto cancelledJob = waitForThumbnail(browser);
    browser.releaseThumbnail(cancelledFinish);
    browser.completeThumbnail(cancelledJob.ticket, pixels(Qt::red));
    const auto retry = browser.requestMaterialThumbnail(asset, 2);
    require(url(retry).isEmpty(), "A closed material menu published a cancelled render");
    browser.completeThumbnail(waitForThumbnail(browser).ticket, {});
    require(!browser.thumbnailPreview(retry).value(QStringLiteral("error")).toString().isEmpty(),
            "Material preview failure did not provide diagnostics");
    browser.refresh();
    waitForIdle(browser);
    require(url(authored).isEmpty() && url(chalk).isEmpty() && url(graphite).isEmpty() &&
                assets->find(providerKey(original)).isNull(), "Rescan retained stale material images");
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

    checkProjects(browser, arguments.at(1), temporary.path());
    browser.openRoot(root);
    require(browser.busy(), "Opening the asset root did not start asynchronous work");
    waitForIdle(browser);
    require(browser.root() == root && browser.rootPath() == directory && browser.rowCount() == 0 &&
                browser.projectFile().isEmpty() && browser.mapsFolder().isEmpty() && browser.projectId().isEmpty(),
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

    const auto textured = temporary.filePath(QStringLiteral("Текстуры модели"));
    require(QDir{}.mkdir(textured), "Cannot create a texture fixture directory");
    checkTextureRevision(browser, arguments.at(1), textured);
    const auto thumbnails = temporary.filePath(QStringLiteral("Каталог миниатюр"));
    require(QDir{}.mkdir(thumbnails), "Cannot create a thumbnail fixture directory");
    checkThumbnails(browser, arguments.at(1), thumbnails);
    const auto binaryModels = temporary.filePath(QStringLiteral("Двоичные модели"));
    require(QDir{}.mkdir(binaryModels), "Cannot create a GLB fixture directory");
    checkBinaryModel(arguments.at(1), binaryModels);
    const auto budgetModels = temporary.filePath(QStringLiteral("Лимит моделей сцены"));
    require(QDir{}.mkdir(budgetModels), "Cannot create a scene budget fixture directory");
    checkSceneModelBudget(arguments.at(1), budgetModels);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
