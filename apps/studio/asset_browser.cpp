#include "asset_browser.hpp"

#include <kinetik/core/uuid.hpp>
#include <kinetik/forge/asset_registry.hpp>
#include <kinetik/forge/gltf_mesh.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QPromise>
#include <QtEndian>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace {

std::filesystem::path localPath(const QUrl& url)
{
    const auto local = url.toLocalFile();
    const std::filesystem::path path{local.toStdWString()};
    if (!url.isLocalFile() || url.hasQuery() || url.hasFragment() || local.contains(QChar::Null) ||
        !path.is_absolute()) {
        throw std::runtime_error{"Choose an absolute local asset path"};
    }
    auto normalized = path.lexically_normal();
    normalized.make_preferred();
    return normalized;
}

QString thumbnailRevision(std::span<const kinetik::forge::GltfSourceFile> inputs)
{
    QCryptographicHash hash{QCryptographicHash::Sha256};
    hash.addData(QByteArrayView{"KinetiK Studio thumbnail v1"});
    for (const auto& source : inputs) {
        const auto byteCount = qToLittleEndian(static_cast<quint64>(source.bytes.size()));
        hash.addData(QByteArrayView{reinterpret_cast<const char*>(&byteCount), sizeof(byteCount)});
        hash.addData(QByteArrayView{reinterpret_cast<const char*>(source.bytes.data()),
                                   static_cast<qsizetype>(source.bytes.size())});
    }
    return QString::fromLatin1(hash.result().toHex());
}

} // namespace

QImage AssetThumbnailImages::find(const QString& key) const
{
    const QMutexLocker lock{&mutex_};
    return images_.value(key);
}

void AssetThumbnailImages::insert(const QString& key, QImage image)
{
    const QMutexLocker lock{&mutex_};
    images_.insert(key, std::move(image));
}

void AssetThumbnailImages::remove(const QString& key)
{
    const QMutexLocker lock{&mutex_};
    images_.remove(key);
}

void AssetThumbnailImages::clear()
{
    const QMutexLocker lock{&mutex_};
    images_.clear();
}

AssetBrowser::AssetBrowser(QObject* parent) : QAbstractListModel{parent}
{
    worker_.setMaxThreadCount(1);
    connect(&watcher_, &QFutureWatcher<Result>::finished, this, &AssetBrowser::finish);
    connect(&sceneWatcher_, &QFutureWatcher<ResolvedScene>::finished, this, &AssetBrowser::finishSceneMeshes);
    connect(&thumbnailWatcher_, &QFutureWatcher<LoadedThumbnail>::finished, this, &AssetBrowser::finishThumbnail);
}

AssetBrowser::~AssetBrowser()
{
    // Forge jobs cannot be interrupted during publication. Let the owned worker
    // finish before the watcher and model state are destroyed.
    worker_.waitForDone();
}

int AssetBrowser::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

QVariant AssetBrowser::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || !checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid)) {
        return {};
    }
    const auto& row = rows_[static_cast<std::size_t>(index.row())];
    switch (role) {
    case AssetId: return row.id;
    case AssetThumbnail: {
        const auto entry = thumbnails_.constFind(row.id);
        return entry == thumbnails_.cend() || entry->imageKey.isEmpty()
            ? QUrl{} : QUrl{QStringLiteral("image://kinetik-asset/") + entry->imageKey};
    }
    case AssetThumbnailError: {
        const auto entry = thumbnails_.constFind(row.id);
        return entry == thumbnails_.cend() ? QString{} : entry->error;
    }
    case AssetPath:
    case Qt::DisplayRole: return row.path;
    default: return {};
    }
}

QHash<int, QByteArray> AssetBrowser::roleNames() const
{
    return {{AssetId, "assetId"}, {AssetPath, "assetPath"},
            {AssetThumbnail, "assetThumbnail"}, {AssetThumbnailError, "assetThumbnailError"}};
}

void AssetBrowser::openRoot(const QUrl& root)
{
    if (!busy_) {
        start(root, {});
    }
}

void AssetBrowser::refresh()
{
    if (!root_.isEmpty()) {
        openRoot(root_);
    }
}

void AssetBrowser::importGltf(const QUrl& source)
{
    if (busy_) {
        return;
    }
    if (root_.isEmpty()) {
        setStatus(tr("Open an asset folder first."));
        return;
    }
    if (!source.toLocalFile().endsWith(QStringLiteral(".gltf"), Qt::CaseInsensitive)) {
        setStatus(tr("Choose a .gltf file inside the asset folder."));
        return;
    }
    start(root_, source);
}

void AssetBrowser::previewGltf(const QString& id)
{
    if (!busy_ && !root_.isEmpty() && !id.isEmpty()) {
        start(root_, {}, id);
    }
}

void AssetBrowser::clearPreview()
{
    if (preview_) {
        preview_.reset();
        setStatus(tr("Assets: %1").arg(rows_.size()));
        emit previewChanged();
    }
}

AssetBrowser::Result AssetBrowser::load(const QUrl& root, const QUrl& source, const QString& previewId) try
{
    const auto nativeRoot = localPath(root);
    auto registry = kinetik::forge::AssetRegistry::scan(nativeRoot);
    QString status;
    if (!source.isEmpty()) {
        const auto nativeSource = localPath(source);
        const QDir folder{QString::fromStdWString(nativeRoot.generic_wstring())};
        const auto sourceName = QString::fromStdWString(nativeSource.generic_wstring());
        auto relative = std::filesystem::path{folder.relativeFilePath(sourceName).toStdWString()};
        relative.make_preferred();
        const auto outside = tr("Choose a .gltf file inside the asset folder.");
        if (relative.empty() || relative.has_root_path() || relative == L"." || *relative.begin() == L"..") {
            return std::unexpected{outside};
        }
        const auto candidate = nativeRoot / relative;
        // Qt compares Windows path components case-insensitively. Confirm
        // alternate spellings identify the same file on case-sensitive NTFS too.
        std::error_code error;
        if (candidate != nativeSource && !std::filesystem::equivalent(candidate, nativeSource, error)) {
            return std::unexpected{outside};
        }
        const auto mesh = kinetik::forge::importGltfMesh(nativeRoot, relative);
        static_cast<void>(kinetik::forge::registerAsset(nativeRoot, relative));
        registry = kinetik::forge::AssetRegistry::scan(nativeRoot);
        status = tr("Imported %1 (%2 vertices, %3 triangles).")
                     .arg(QString::fromStdWString(relative.generic_wstring()))
                     .arg(mesh.vertices.size())
                     .arg(mesh.indices.size() / 3);
    }
    if (registry.assets().size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::unexpected{tr("The asset folder contains too many assets.")};
    }
    Snapshot snapshot{root, {}, std::move(status), {}, previewId.isEmpty()};
    if (!previewId.isEmpty()) {
        const kinetik::forge::AssetUuid id{kinetik::core::parseUuid(previewId.toStdString())};
        const auto* asset = registry.find(id);
        if (!asset) {
            return std::unexpected{tr("The selected asset is no longer registered.")};
        }
        snapshot.preview = std::make_shared<const kinetik::forge::GltfModel>(
            kinetik::forge::importSolidGltfModel(nativeRoot, asset->source));
        snapshot.status = tr("Previewing %1").arg(QString::fromStdWString(asset->source.generic_wstring()));
        return snapshot;
    }
    snapshot.rows.reserve(registry.assets().size());
    for (const auto& asset : registry.assets()) {
        snapshot.rows.push_back({QString::fromStdString(kinetik::core::uuidString(asset.id.value)),
                                 QString::fromStdWString(asset.source.generic_wstring())});
    }
    std::ranges::sort(snapshot.rows, {}, &Row::path);
    if (snapshot.status.isEmpty()) {
        snapshot.status = tr("Assets: %1").arg(snapshot.rows.size());
    }
    return snapshot;
} catch (const std::exception& error) {
    return std::unexpected{QString::fromUtf8(error.what())};
}

void AssetBrowser::resolveSceneMeshes(std::vector<kinetik::core::Uuid> assets)
{
    std::ranges::sort(assets);
    const auto duplicates = std::ranges::unique(assets);
    assets.erase(duplicates.begin(), duplicates.end());
    if (sceneAssetIds_ != assets) {
        sceneAssetIds_ = std::move(assets);
        ++sceneRequest_;
        startSceneMeshes();
    }
}

AssetBrowser::ResolvedScene AssetBrowser::loadSceneMeshes(
    const QUrl& root, std::span<const kinetik::core::Uuid> ids)
{
    ResolvedScene result;
    try {
        const auto nativeRoot = localPath(root);
        const auto registry = kinetik::forge::AssetRegistry::scan(nativeRoot);
        for (const auto& id : ids) {
            try {
                const auto* asset = registry.find(kinetik::forge::AssetUuid{id});
                if (!asset) {
                    throw std::runtime_error{"The asset is missing from the catalog"};
                }
                auto model = std::make_shared<const kinetik::forge::GltfModel>(
                    kinetik::forge::importSolidGltfModel(nativeRoot, asset->source));
                result.meshes.emplace(id, std::move(model));
            } catch (const std::exception& error) {
                if (result.error.isEmpty()) {
                    result.error = tr("Mesh %1: %2").arg(
                        QString::fromStdString(kinetik::core::uuidString(id)), QString::fromUtf8(error.what()));
                }
            }
        }
    } catch (const std::exception& error) {
        result.error = QString::fromUtf8(error.what());
    }
    return result;
}

void AssetBrowser::startSceneMeshes()
{
    if (sceneJobRunning_ || busy_ || startedSceneRequest_ == sceneRequest_) {
        return;
    }
    startedSceneRequest_ = sceneRequest_;
    if (sceneAssetIds_.empty() || root_.isEmpty()) {
        sceneMeshes_.clear();
        sceneAssetError_ = sceneAssetIds_.empty() ? QString{} : tr("Choose the asset folder for this scene.");
        emit sceneMeshesChanged();
        return;
    }
    sceneJobRunning_ = true;
    QPromise<ResolvedScene> promise;
    sceneWatcher_.setFuture(promise.future());
    worker_.start([promise = std::move(promise), root = root_, ids = sceneAssetIds_]() mutable {
        promise.start();
        promise.addResult(loadSceneMeshes(root, ids));
        promise.finish();
    });
}

void AssetBrowser::finishSceneMeshes()
{
    sceneJobRunning_ = false;
    if (startedSceneRequest_ == sceneRequest_) {
        auto future = sceneWatcher_.future();
        auto result = future.takeResult();
        sceneMeshes_ = std::move(result.meshes);
        sceneAssetError_ = std::move(result.error);
        emit sceneMeshesChanged();
    }
    startSceneMeshes();
    startThumbnail();
}

quint64 AssetBrowser::requestThumbnail(int row, const QString& assetId)
{
    if (row < 0 || row >= rowCount() || thumbnailSubscriptions_.size() >= thumbnailCapacity) {
        return 0;
    }
    const auto& item = rows_[static_cast<std::size_t>(row)];
    if (item.id != assetId || !item.path.endsWith(QStringLiteral(".gltf"), Qt::CaseInsensitive)) {
        return 0;
    }

    const auto subscription = ++thumbnailSerial_;
    thumbnailSubscriptions_.emplace(subscription, ThumbnailSource{row, assetId});
    if (auto entry = thumbnails_.find(assetId); entry != thumbnails_.end()) {
        entry->lastUsed = subscription;
    }
    startThumbnail();
    return subscription;
}

void AssetBrowser::releaseThumbnail(quint64 subscription)
{
    thumbnailSubscriptions_.erase(subscription);
}

bool AssetBrowser::isThumbnailSubscribed(const QString& assetId) const
{
    return std::ranges::any_of(thumbnailSubscriptions_, [&assetId](const auto& entry) {
        return entry.second.id == assetId;
    });
}

AssetBrowser::LoadedThumbnail AssetBrowser::loadThumbnail(const QUrl& root, const QString& path,
                                                         LoadedThumbnail thumbnail)
{
    try {
        const auto prepared = kinetik::forge::prepareGltfModel(localPath(root), std::filesystem::path{path.toStdWString()});
        thumbnail.imageKey = thumbnail.source.id + QLatin1Char('/') + thumbnailRevision(prepared.dependencies());
        thumbnail.model = std::make_shared<const kinetik::forge::GltfModel>(prepared.compileSolid());
    } catch (const std::exception& error) {
        thumbnail.error = QString::fromUtf8(error.what());
    }
    return thumbnail;
}

void AssetBrowser::startThumbnail()
{
    if (busy_ || sceneJobRunning_ || thumbnailLoading_ || renderingThumbnail_ || root_.isEmpty()) {
        return;
    }
    const auto next = std::ranges::find_if(thumbnailSubscriptions_, [this](const auto& requested) {
        return !thumbnails_.contains(requested.second.id);
    });
    if (next == thumbnailSubscriptions_.end()) {
        return;
    }

    const auto& source = next->second;
    const auto& path = rows_[static_cast<std::size_t>(source.row)].path;
    LoadedThumbnail thumbnail{source, thumbnailGeneration_, ++thumbnailSerial_, {}, {}, {}};
    thumbnailLoading_ = true;
    QPromise<LoadedThumbnail> promise;
    thumbnailWatcher_.setFuture(promise.future());
    worker_.start([promise = std::move(promise), root = root_, path, thumbnail = std::move(thumbnail)]() mutable {
        promise.start();
        promise.addResult(loadThumbnail(root, path, std::move(thumbnail)));
        promise.finish();
    }, -1);
}

void AssetBrowser::finishThumbnail()
{
    thumbnailLoading_ = false;
    auto future = thumbnailWatcher_.future();
    if (future.resultCount() != 0) {
        auto thumbnail = future.takeResult();
        if (thumbnail.generation == thumbnailGeneration_ && isThumbnailSubscribed(thumbnail.source.id)) {
            if (thumbnail.model) {
                renderingThumbnail_ = std::move(thumbnail);
                emit thumbnailRenderRequested();
            } else {
                publishThumbnail(thumbnail, {}, std::move(thumbnail.error));
            }
        }
    }
    startThumbnail();
}

std::optional<AssetBrowser::ThumbnailJob> AssetBrowser::thumbnailJob() const
{
    if (!renderingThumbnail_) {
        return std::nullopt;
    }
    return ThumbnailJob{renderingThumbnail_->ticket, renderingThumbnail_->model};
}

void AssetBrowser::completeThumbnail(quint64 ticket, QImage image)
{
    if (!renderingThumbnail_ || renderingThumbnail_->ticket != ticket) {
        return;
    }
    const auto thumbnail = std::move(*renderingThumbnail_);
    renderingThumbnail_.reset();
    if (thumbnail.generation == thumbnailGeneration_ && isThumbnailSubscribed(thumbnail.source.id)) {
        if (image.width() <= thumbnailEdge && image.height() <= thumbnailEdge) {
            image = image.convertToFormat(QImage::Format_RGBA8888);
            if (image.sizeInBytes() > thumbnailEdge * thumbnailEdge * 4) {
                image = {};
            }
        } else {
            image = {};
        }
        const auto error = image.isNull() ? tr("Could not render an asset thumbnail.") : QString{};
        publishThumbnail(thumbnail, std::move(image), error);
    }
    startThumbnail();
}

void AssetBrowser::publishThumbnail(const LoadedThumbnail& thumbnail, QImage image, QString error)
{
    std::optional<QModelIndex> evicted;
    // This image was requested by a subscribed asset without a cached entry.
    // If the cache is full, at least one of its entries has no subscription.
    if (thumbnails_.size() == static_cast<qsizetype>(thumbnailCapacity)) {
        auto victim = thumbnails_.end();
        for (auto entry = thumbnails_.begin(); entry != thumbnails_.end(); ++entry) {
            if (!isThumbnailSubscribed(entry.key()) &&
                (victim == thumbnails_.end() || entry->lastUsed < victim->lastUsed)) {
                victim = entry;
            }
        }
        if (victim == thumbnails_.end()) {
            return;
        }
        const auto victimId = victim.key();
        if (!victim->imageKey.isEmpty()) {
            thumbnailImages_->remove(victim->imageKey);
        }
        thumbnails_.erase(victim);
        const auto row = std::ranges::find(rows_, victimId, &Row::id);
        if (row != rows_.end()) {
            evicted = index(static_cast<int>(row - rows_.begin()), 0);
        }
    }

    QString imageKey;
    if (!image.isNull()) {
        imageKey = thumbnail.imageKey;
        thumbnailImages_->insert(imageKey, std::move(image));
    }
    thumbnails_.insert(thumbnail.source.id, ThumbnailEntry{std::move(imageKey), std::move(error), ++thumbnailSerial_});
    if (evicted) {
        emit dataChanged(*evicted, *evicted, {AssetThumbnail, AssetThumbnailError});
    }
    const auto changed = index(thumbnail.source.row, 0);
    emit dataChanged(changed, changed, {AssetThumbnail, AssetThumbnailError});
}

void AssetBrowser::resetThumbnails()
{
    ++thumbnailGeneration_;
    thumbnailSubscriptions_.clear();
    thumbnails_.clear();
    thumbnailImages_->clear();
}

void AssetBrowser::start(QUrl root, QUrl source, QString previewId)
{
    busy_ = true;
    emit busyChanged();
    setStatus(!previewId.isEmpty() ? tr("Loading preview…") :
              source.isEmpty() ? tr("Scanning assets…") : tr("Importing glTF…"));

    QPromise<Result> promise;
    watcher_.setFuture(promise.future());
    // The pool task owns its inputs and never accesses the model or its watcher.
    worker_.start([promise = std::move(promise), root = std::move(root), source = std::move(source),
                   previewId = std::move(previewId)]() mutable {
        promise.start();
        promise.addResult(load(root, source, previewId));
        promise.finish();
    });
}

void AssetBrowser::finish()
{
    auto future = watcher_.future();
    if (future.resultCount() == 0) {
        setStatus(tr("The asset operation ended without a result."));
    } else {
        auto result = future.takeResult();
        if (result) {
            const bool rootChangedValue = result->root != root_;
            if (result->catalogRescanned) {
                beginResetModel();
                resetThumbnails();
                root_ = std::move(result->root);
                rows_ = std::move(result->rows);
                endResetModel();
            }
            if (rootChangedValue) {
                clearPreview();
                sceneMeshes_.clear();
                sceneAssetError_.clear();
                emit sceneMeshesChanged();
                emit rootChanged();
            }
            if (result->catalogRescanned) {
                ++sceneRequest_;
            }
            setStatus(std::move(result->status));
            if (result->preview) {
                preview_ = std::move(result->preview);
                emit previewChanged();
            }
        } else {
            setStatus(std::move(result.error()));
        }
    }
    busy_ = false;
    emit busyChanged();
    startSceneMeshes();
    startThumbnail();
}

void AssetBrowser::setStatus(QString status)
{
    if (status_ != status) {
        status_ = std::move(status);
        emit statusChanged();
    }
}
