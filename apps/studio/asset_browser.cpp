#include "asset_browser.hpp"
#include "studio_uuid.hpp"

#include <kinetik/core/uuid.hpp>
#include <kinetik/forge/asset_registry.hpp>
#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/forge/gltf_visual.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QPromise>
#include <QtEndian>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <list>
#include <stdexcept>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace {

bool isModelPath(const QString& path)
{
    return path.endsWith(QStringLiteral(".gltf"), Qt::CaseInsensitive) ||
        path.endsWith(QStringLiteral(".glb"), Qt::CaseInsensitive);
}

std::filesystem::path absolutePath(const QUrl& url)
{
    const auto local = url.toLocalFile();
    const std::filesystem::path path{local.toStdWString()};
    if (!url.isLocalFile() || url.hasQuery() || url.hasFragment() || local.contains(QChar::Null) ||
        !local.isValidUtf16() || !path.is_absolute()) {
        throw std::runtime_error{"Choose an absolute local path"};
    }
    return path;
}

std::filesystem::path localPath(const QUrl& url)
{
    auto normalized = absolutePath(url).lexically_normal();
    normalized.make_preferred();
    return normalized;
}

QUrl localUrl(const std::filesystem::path& path)
{
    return QUrl::fromLocalFile(QString::fromStdWString(path.generic_wstring()));
}

QString modelRevision(std::span<const kinetik::forge::GltfSourceFile> inputs)
{
    QCryptographicHash hash{QCryptographicHash::Sha256};
    hash.addData(QByteArrayView{"KinetiK Studio visual v1"});
    for (const auto& source : inputs) {
        const auto byteCount = qToLittleEndian(static_cast<quint64>(source.bytes.size()));
        hash.addData(QByteArrayView{reinterpret_cast<const char*>(&byteCount), sizeof(byteCount)});
        hash.addData(QByteArrayView{reinterpret_cast<const char*>(source.bytes.data()),
                                   static_cast<qsizetype>(source.bytes.size())});
    }
    return QString::fromLatin1(hash.result().toHex());
}

std::size_t modelBytes(const kinetik::forge::CompiledGltfModel& model)
{
    const auto storage = []<typename T>(const std::vector<T>& values) { return values.capacity() * sizeof(T); };
    auto size = sizeof(model) + storage(model.mesh.vertices) + storage(model.mesh.indices) +
                storage(model.mesh.primitives) + storage(model.materials) + storage(model.textures);
    for (const auto& texture : model.textures) {
        size += storage(texture.bytes);
    }
    return size;
}

} // namespace

class AssetBrowser::ModelCache final {
public:
    struct Visual {
        QString revision;
        Model model;
    };

    Visual resolve(const std::filesystem::path& root, const std::filesystem::path& source)
    {
        // Always validate paths and read the current bytes before considering a hit.
        const auto prepared = kinetik::forge::prepareGltfModel(root, source);
        const auto revision = modelRevision(prepared.dependencies());
        const auto hit = std::ranges::find(entries_, revision, &Visual::revision);
        if (hit != entries_.end()) {
            entries_.splice(entries_.begin(), entries_, hit);
            return *hit;
        }

        Visual visual{revision, std::make_shared<const kinetik::forge::CompiledGltfModel>(
                                    kinetik::forge::compileGltfVisual(prepared, textures_))};
        const auto bytes = modelBytes(*visual.model);
        if (bytes <= maxBytes) {
            while (entries_.size() >= maxEntries || retainedBytes_ > maxBytes - bytes) {
                retainedBytes_ -= modelBytes(*entries_.back().model);
                entries_.pop_back();
            }
            entries_.push_front(visual);
            retainedBytes_ += bytes;
        }
        return visual;
    }

private:
    static constexpr std::size_t maxEntries = 64;
    static constexpr std::size_t maxBytes = 192 * 1024 * 1024;
    kinetik::forge::GltfTextureCache textures_;
    std::list<Visual> entries_;
    std::size_t retainedBytes_{};
};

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

AssetBrowser::AssetBrowser(QObject* parent, std::size_t sceneModelBudgetBytes)
    : QAbstractListModel{parent}, sceneModelBudgetBytes_{sceneModelBudgetBytes}, cache_{std::make_unique<ModelCache>()}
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
    case AssetIsModel: return isModelPath(row.path);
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
            {AssetThumbnail, "assetThumbnail"}, {AssetThumbnailError, "assetThumbnailError"},
            {AssetIsModel, "assetIsModel"}};
}

void AssetBrowser::openRoot(const QUrl& root)
{
    if (!busy_) {
        start(root, {});
    }
}

QUrl AssetBrowser::projectFile() const
{
    return project_ ? localUrl(project_->file) : QUrl{};
}

QUrl AssetBrowser::mapsFolder() const
{
    return project_ ? localUrl(project_->maps) : QUrl{};
}

QString AssetBrowser::projectName() const
{
    return project_ ? QString::fromStdWString(project_->file.parent_path().filename().wstring()) : QString{};
}

QString AssetBrowser::projectId() const
{
    return project_ ? QString::fromStdString(kinetik::core::uuidString(project_->id)) : QString{};
}

bool AssetBrowser::createProject(const QUrl& parentFolder, const QString& name)
{
    return startProject(parentFolder, name);
}

bool AssetBrowser::openProject(const QUrl& file)
{
    return startProject(file, std::nullopt);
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
    if (!isModelPath(source.toLocalFile())) {
        setStatus(tr("Choose a .gltf or .glb file inside the asset folder."));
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
        previewId_.clear();
        setStatus(tr("Assets: %1").arg(rows_.size()));
        emit previewChanged();
    }
}

AssetBrowser::Result AssetBrowser::load(ModelCache& cache, const QUrl& root, const QUrl& source,
                                        const QString& previewId, bool rescan)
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
        const auto outside = tr("Choose a .gltf or .glb file inside the asset folder.");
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
        const auto visual = cache.resolve(nativeRoot, relative);
        const auto& mesh = visual.model->mesh;
        static_cast<void>(kinetik::forge::registerAsset(nativeRoot, relative));
        registry = kinetik::forge::AssetRegistry::scan(nativeRoot);
        status = tr("Imported %1 (%2 vertices, %3 triangles).")
                     .arg(QString::fromStdWString(relative.generic_wstring()))
                     .arg(mesh.vertices.size())
                     .arg(mesh.triangleCount());
    }
    if (registry.assets().size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::unexpected{tr("The asset folder contains too many assets.")};
    }
    Snapshot snapshot{root, {}, std::move(status), {}, previewId, rescan, {}};
    if (!previewId.isEmpty()) {
        const kinetik::forge::AssetUuid id{kinetik::core::parseUuid(previewId.toStdString())};
        const auto* asset = registry.find(id);
        if (asset) {
            try {
                snapshot.preview = cache.resolve(nativeRoot, asset->source).model;
                if (!rescan) {
                    snapshot.status = tr("Previewing %1").arg(QString::fromStdWString(asset->source.generic_wstring()));
                }
            } catch (const std::exception& error) {
                snapshot.status = QString::fromUtf8(error.what());
            }
        } else {
            snapshot.status = tr("The selected asset is no longer registered.");
        }
        if (!rescan) {
            if (!snapshot.preview) {
                return std::unexpected{std::move(snapshot.status)};
            }
            return snapshot;
        }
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
    ModelCache& cache, const QUrl& root, std::span<const kinetik::core::Uuid> ids, std::size_t modelBudgetBytes)
{
    ResolvedScene result;
    try {
        const auto nativeRoot = localPath(root);
        const auto registry = kinetik::forge::AssetRegistry::scan(nativeRoot);
        std::unordered_set<const kinetik::forge::CompiledGltfModel*> uniqueModels;
        auto remaining = modelBudgetBytes;
        for (const auto& id : ids) {
            try {
                const auto* asset = registry.find(kinetik::forge::AssetUuid{id});
                if (!asset) {
                    throw std::runtime_error{"The asset is missing from the catalog"};
                }
                auto model = cache.resolve(nativeRoot, asset->source).model;
                if (uniqueModels.insert(model.get()).second) {
                    const auto bytes = modelBytes(*model);
                    if (bytes > remaining) {
                        return {{}, tr("Scene model memory budget exceeded while loading %1. "
                                       "The model needs %L2 bytes and %L3 bytes remain out of %L4.")
                                        .arg(QString::fromStdWString(asset->source.generic_wstring()))
                                        .arg(static_cast<qulonglong>(bytes))
                                        .arg(static_cast<qulonglong>(remaining))
                                        .arg(static_cast<qulonglong>(modelBudgetBytes)), true};
                    }
                    remaining -= bytes;
                }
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
    worker_.start([promise = std::move(promise), cache = cache_.get(), root = root_, ids = sceneAssetIds_,
                   budget = sceneModelBudgetBytes_]() mutable {
        promise.start();
        promise.addResult(loadSceneMeshes(*cache, root, ids, budget));
        promise.finish();
    });
}

void AssetBrowser::finishSceneMeshes()
{
    sceneJobRunning_ = false;
    if (startedSceneRequest_ == sceneRequest_) {
        auto future = sceneWatcher_.future();
        auto result = future.takeResult();
        if (!result.overBudget) {
            sceneMeshes_ = std::move(result.meshes);
        }
        sceneAssetError_ = std::move(result.error);
        emit sceneMeshesChanged();
    }
    startSceneMeshes();
    startThumbnail();
}

quint64 AssetBrowser::requestThumbnail(int row, const QString& assetId)
{
    if (row < 0 || row >= rowCount() || rows_[static_cast<std::size_t>(row)].id != assetId) {
        return 0;
    }
    return subscribeThumbnail({row, assetId, std::nullopt});
}

quint64 AssetBrowser::requestMaterialThumbnail(const QString& assetId, int finishIndex)
{
    const auto item = std::ranges::find(rows_, assetId, &Row::id);
    if (item == rows_.end() || finishIndex < 0 || finishIndex > static_cast<int>(kinetik::world::surfaceFinishes.size())) {
        return 0;
    }
    const auto row = static_cast<int>(item - rows_.begin());
    if (!finishIndex) {
        return requestThumbnail(row, assetId);
    }
    return subscribeThumbnail({row, assetId + QLatin1Char('/') + QString::number(finishIndex),
                               kinetik::world::surfaceFinishes[static_cast<std::size_t>(finishIndex - 1)]});
}

QVariantMap AssetBrowser::thumbnailPreview(quint64 subscription) const
{
    const auto source = thumbnailSubscriptions_.find(subscription);
    if (source == thumbnailSubscriptions_.end()) {
        return {{QStringLiteral("error"), tr("Model unavailable.")}};
    }
    const auto entry = thumbnails_.constFind(source->second.key);
    if (entry == thumbnails_.cend()) {
        return {};
    }
    if (!entry->error.isEmpty()) {
        return {{QStringLiteral("error"), entry->error}};
    }
    return {{QStringLiteral("url"), QUrl{QStringLiteral("image://kinetik-asset/") + entry->imageKey}}};
}

quint64 AssetBrowser::subscribeThumbnail(ThumbnailSource source)
{
    if (thumbnailSubscriptions_.size() >= thumbnailCapacity ||
        !isModelPath(rows_[static_cast<std::size_t>(source.row)].path)) {
        return 0;
    }

    const auto subscription = ++thumbnailSerial_;
    if (auto entry = thumbnails_.find(source.key); entry != thumbnails_.end()) {
        entry->lastUsed = subscription;
    }
    thumbnailSubscriptions_.emplace(subscription, std::move(source));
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
        return entry.second.key == assetId;
    });
}

AssetBrowser::LoadedThumbnail AssetBrowser::loadThumbnail(ModelCache& cache, const QUrl& root,
                                                         const QString& path, LoadedThumbnail thumbnail)
{
    try {
        auto visual = cache.resolve(localPath(root), std::filesystem::path{path.toStdWString()});
        thumbnail.revision = std::move(visual.revision);
        thumbnail.model = std::move(visual.model);
    } catch (const std::exception& error) {
        thumbnail.error = QString::fromUtf8(error.what());
    }
    return thumbnail;
}

void AssetBrowser::startThumbnail(const LoadedThumbnail* previous)
{
    if (busy_ || sceneJobRunning_ || thumbnailLoading_ || renderingThumbnail_ || root_.isEmpty()) {
        return;
    }
    const auto next = std::ranges::find_if(thumbnailSubscriptions_, [this](const auto& requested) {
        return !thumbnails_.contains(requested.second.key);
    });
    if (next == thumbnailSubscriptions_.end()) {
        return;
    }

    const auto& source = next->second;
    const auto& path = rows_[static_cast<std::size_t>(source.row)].path;
    LoadedThumbnail thumbnail{source, thumbnailGeneration_, ++thumbnailSerial_, {}, {}, {}};
    // The open material list compares the same immutable snapshot. Avoid
    // reading and hashing the complete model for each adjacent swatch.
    if (previous && previous->generation == thumbnailGeneration_ && previous->source.row == source.row) {
        thumbnail.revision = previous->revision;
        thumbnail.model = previous->model;
        renderingThumbnail_ = std::move(thumbnail);
        emit thumbnailRenderRequested();
        return;
    }
    thumbnailLoading_ = true;
    QPromise<LoadedThumbnail> promise;
    thumbnailWatcher_.setFuture(promise.future());
    worker_.start([promise = std::move(promise), cache = cache_.get(), root = root_,
                   path, thumbnail = std::move(thumbnail)]() mutable {
        promise.start();
        promise.addResult(loadThumbnail(*cache, root, path, std::move(thumbnail)));
        promise.finish();
    }, -1);
}

void AssetBrowser::finishThumbnail()
{
    thumbnailLoading_ = false;
    auto future = thumbnailWatcher_.future();
    if (future.resultCount() != 0) {
        auto thumbnail = future.takeResult();
        if (thumbnail.generation == thumbnailGeneration_ && isThumbnailSubscribed(thumbnail.source.key)) {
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
    return ThumbnailJob{renderingThumbnail_->ticket, renderingThumbnail_->model, renderingThumbnail_->source.finish};
}

void AssetBrowser::completeThumbnail(quint64 ticket, QImage image)
{
    if (!renderingThumbnail_ || renderingThumbnail_->ticket != ticket) {
        return;
    }
    const auto thumbnail = std::move(*renderingThumbnail_);
    renderingThumbnail_.reset();
    if (thumbnail.generation == thumbnailGeneration_ && isThumbnailSubscribed(thumbnail.source.key)) {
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
    startThumbnail(&thumbnail);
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
        imageKey = thumbnail.source.key + QLatin1Char('/') + thumbnail.revision;
        thumbnailImages_->insert(imageKey, std::move(image));
    }
    thumbnails_.insert(thumbnail.source.key, ThumbnailEntry{std::move(imageKey), std::move(error), ++thumbnailSerial_});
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

template <class Operation>
void AssetBrowser::submit(QString status, Operation operation)
{
    busy_ = true;
    emit busyChanged();
    setStatus(std::move(status));
    QPromise<Result> promise;
    watcher_.setFuture(promise.future());
    worker_.start([promise = std::move(promise), cache = cache_.get(), operation = std::move(operation)]() mutable {
        promise.start();
        try {
            promise.addResult(operation(*cache));
        } catch (const std::exception& error) {
            promise.addResult(Result{std::unexpected{QString::fromUtf8(error.what())}});
        }
        promise.finish();
    });
}

void AssetBrowser::cancelProjectSwitch()
{
    if (projectOperation_ == ProjectOperation::opening) {
        projectOperation_ = ProjectOperation::cancelled;
    }
}

bool AssetBrowser::startProject(const QUrl& location, std::optional<QString> name)
{
    if (busy_) {
        return false;
    }
    projectOperation_ = ProjectOperation::opening;
    const auto status = name ? tr("Creating project…") : tr("Opening project…");
    submit(status, [location, name = std::move(name)](ModelCache& cache) -> Result {
        const auto path = absolutePath(location);
        if (name && (name->isEmpty() || !name->isValidUtf16() || name->contains(QChar::Null) ||
                     name->contains('/') || name->contains('\\') || name->contains(':'))) {
            return std::unexpected{tr("Choose one folder name for the new project.")};
        }
        auto project = name ? kinetik::serialization::createProject(path / name->toStdWString(), kinetik::studio::newUuid())
                            : kinetik::serialization::loadProject(path);
        auto result = load(cache, localUrl(project.assets), {}, {}, true);
        if (result) {
            result->project = std::move(project);
        }
        return result;
    });
    return true;
}

void AssetBrowser::start(QUrl root, QUrl source, QString previewId)
{
    const auto status = !previewId.isEmpty() ? tr("Loading preview…") :
                        source.isEmpty() ? tr("Scanning assets…") : tr("Importing glTF…");
    const bool rescan = previewId.isEmpty();
    if (rescan && root == root_) {
        previewId = previewId_;
    }
    submit(status, [root = std::move(root), source = std::move(source),
                    previewId = std::move(previewId), rescan](ModelCache& cache) {
        return load(cache, root, source, previewId, rescan);
    });
}

void AssetBrowser::finish()
{
    const auto projectOperation = std::exchange(projectOperation_, ProjectOperation::none);
    bool projectOpened = false;
    auto future = watcher_.future();
    if (projectOperation == ProjectOperation::cancelled) {
        setStatus(tr("The scene changed during loading. Save your work and reopen the project."));
    } else if (future.resultCount() == 0) {
        setStatus(tr("The asset operation ended without a result."));
    } else {
        auto result = future.takeResult();
        if (result) {
            const bool rootChangedValue = result->root != root_;
            projectOpened = result->project.has_value();
            const bool projectChangedValue = projectOpened || (rootChangedValue && project_);
            if (result->catalogRescanned) {
                beginResetModel();
                resetThumbnails();
                root_ = std::move(result->root);
                if (projectChangedValue) {
                    project_ = std::move(result->project);
                }
                rows_ = std::move(result->rows);
                endResetModel();
            }
            if (rootChangedValue || projectOpened) {
                clearPreview();
                sceneMeshes_.clear();
                sceneAssetError_.clear();
                emit sceneMeshesChanged();
            }
            if (rootChangedValue) {
                emit rootChanged();
            }
            if (projectChangedValue) {
                emit projectChanged();
            }
            if (result->catalogRescanned) {
                ++sceneRequest_;
            }
            setStatus(std::move(result->status));
            if (!result->catalogRescanned || (preview_ && result->previewId == previewId_ && preview_ != result->preview)) {
                preview_ = std::move(result->preview);
                previewId_ = preview_ ? std::move(result->previewId) : QString{};
                emit previewChanged();
            }
        } else {
            setStatus(std::move(result.error()));
        }
    }
    busy_ = false;
    emit busyChanged();
    if (projectOperation != ProjectOperation::none) {
        emit projectOperationFinished(projectOpened);
    }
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
