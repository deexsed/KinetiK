#pragma once

#include <kinetik/core/uuid.hpp>
#include <kinetik/serialization/project.hpp>
#include <kinetik/world/surface_finish.hpp>

#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QString>
#include <QThreadPool>
#include <QUrl>

#include <cstddef>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::forge { struct CompiledGltfModel; }

// The image provider may read this store off the GUI thread. Copies retain
// their pixels after eviction. Only AssetBrowser updates the cache.
class AssetThumbnailImages final {
public:
    [[nodiscard]] QImage find(const QString& key) const;

private:
    friend class AssetBrowser;
    void insert(const QString& key, QImage image);
    void remove(const QString& key);
    void clear();

    mutable QMutex mutex_;
    QHash<QString, QImage> images_;
};

// The model and its invokables belong to the GUI thread. The browser runs one
// Forge operation at a time and keeps its last successful snapshot on failure.
class AssetBrowser final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QUrl root READ root NOTIFY rootChanged)
    Q_PROPERTY(QString rootPath READ rootPath NOTIFY rootChanged)
    Q_PROPERTY(QUrl projectFile READ projectFile NOTIFY projectChanged)
    Q_PROPERTY(QUrl mapsFolder READ mapsFolder NOTIFY projectChanged)
    Q_PROPERTY(QString projectName READ projectName NOTIFY projectChanged)
    Q_PROPERTY(QString projectId READ projectId NOTIFY projectChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool previewActive READ previewActive NOTIFY previewChanged)
    Q_PROPERTY(QString sceneAssetError READ sceneAssetError NOTIFY sceneMeshesChanged)

public:
    explicit AssetBrowser(QObject* parent = nullptr, std::size_t sceneModelBudgetBytes = std::size_t{1} << 30);
    ~AssetBrowser() override;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QUrl root() const { return root_; }
    [[nodiscard]] QString rootPath() const { return root_.toLocalFile(); }
    [[nodiscard]] QUrl projectFile() const;
    [[nodiscard]] QUrl mapsFolder() const;
    [[nodiscard]] QString projectName() const;
    [[nodiscard]] QString projectId() const;
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] QString status() const { return status_; }
    [[nodiscard]] bool previewActive() const noexcept { return static_cast<bool>(preview_); }
    using Model = std::shared_ptr<const kinetik::forge::CompiledGltfModel>;
    [[nodiscard]] const Model& preview() const { return preview_; }
    using SceneMeshes = std::map<kinetik::core::Uuid, Model>;
    [[nodiscard]] const SceneMeshes& sceneMeshes() const noexcept { return sceneMeshes_; }
    [[nodiscard]] QString sceneAssetError() const { return sceneAssetError_; }
    void resolveSceneMeshes(std::vector<kinetik::core::Uuid> assets);

    struct ThumbnailJob {
        quint64 ticket;
        Model model;
        std::optional<kinetik::world::SurfaceFinish> finish;
    };
    static constexpr int thumbnailEdge = 128;
    static constexpr std::size_t thumbnailCapacity = 96;
    [[nodiscard]] std::shared_ptr<const AssetThumbnailImages> thumbnailImages() const { return thumbnailImages_; }
    [[nodiscard]] std::optional<ThumbnailJob> thumbnailJob() const;
    // Return the completed pixels to the GUI thread. A null image reports that
    // the renderer could not complete the job.
    void completeThumbnail(quint64 ticket, QImage image);

    // Subscribe while a delegate is visible. Zero indicates an invalid row,
    // a non-glTF asset or an exhausted subscription budget.
    Q_INVOKABLE quint64 requestThumbnail(int row, const QString& assetId);
    // Same subscription lifetime as catalogue thumbnails. Index zero uses
    // authored materials. Query the snapshot again when dataChanged is emitted.
    Q_INVOKABLE quint64 requestMaterialThumbnail(const QString& assetId, int finishIndex);
    Q_INVOKABLE QVariantMap thumbnailPreview(quint64 subscription) const;
    Q_INVOKABLE void releaseThumbnail(quint64 subscription);
    Q_INVOKABLE void openRoot(const QUrl& root);
    // False means another job is active. Otherwise projectOperationFinished
    // reports the result after the manifest and asset registry have been read.
    Q_INVOKABLE bool createProject(const QUrl& parentFolder, const QString& name);
    Q_INVOKABLE bool openProject(const QUrl& file);
    // Reject publication if the editor changed after confirming a project switch.
    // A newly created project remains available on disk.
    Q_INVOKABLE void cancelProjectSwitch();
    Q_INVOKABLE void refresh();
    // Forge validates geometry and textures inside the selected root before
    // publishing metadata. Each job reads a fresh snapshot of all source bytes.
    Q_INVOKABLE void importGltf(const QUrl& source);
    Q_INVOKABLE void previewGltf(const QString& id);
    Q_INVOKABLE void clearPreview();

signals:
    void rootChanged();
    void projectChanged();
    void projectOperationFinished(bool success);
    void busyChanged();
    void statusChanged();
    void previewChanged();
    void sceneMeshesChanged();
    void thumbnailRenderRequested();

private:
    enum Roles { AssetId = Qt::UserRole + 1, AssetPath, AssetThumbnail, AssetThumbnailError, AssetIsModel };

    struct Row {
        QString id;
        QString path;
    };
    struct Snapshot {
        QUrl root;
        std::vector<Row> rows;
        QString status;
        Model preview;
        QString previewId;
        bool catalogRescanned{};
        std::optional<kinetik::serialization::Project> project;
    };
    using Result = std::expected<Snapshot, QString>;
    struct ResolvedScene {
        SceneMeshes meshes;
        QString error;
        bool overBudget{};
    };
    struct ThumbnailSource {
        int row;
        QString key;
        std::optional<kinetik::world::SurfaceFinish> finish;
    };
    struct LoadedThumbnail {
        ThumbnailSource source;
        quint64 generation;
        quint64 ticket;
        QString revision;
        Model model;
        QString error;
    };
    struct ThumbnailEntry {
        QString imageKey;
        QString error;
        quint64 lastUsed;
    };

    class ModelCache;
    static Result load(ModelCache& cache, const QUrl& root, const QUrl& source, const QString& previewId,
                       bool rescan);
    static ResolvedScene loadSceneMeshes(ModelCache& cache, const QUrl& root, std::span<const kinetik::core::Uuid> ids,
                                         std::size_t modelBudgetBytes);
    static LoadedThumbnail loadThumbnail(ModelCache& cache, const QUrl& root, const QString& path, LoadedThumbnail thumbnail);
    void startSceneMeshes();
    void finishSceneMeshes();
    quint64 subscribeThumbnail(ThumbnailSource source);
    void startThumbnail(const LoadedThumbnail* previous = nullptr);
    void finishThumbnail();
    void publishThumbnail(const LoadedThumbnail& thumbnail, QImage image, QString error);
    void resetThumbnails();
    [[nodiscard]] bool isThumbnailSubscribed(const QString& assetId) const;
    void start(QUrl root, QUrl source, QString previewId = {});
    bool startProject(const QUrl& location, std::optional<QString> name);
    template <class Operation> void submit(QString status, Operation operation);
    void finish();
    void setStatus(QString status);

    QUrl root_;
    std::optional<kinetik::serialization::Project> project_;
    enum class ProjectOperation { none, opening, cancelled };
    ProjectOperation projectOperation_ = ProjectOperation::none;
    std::vector<Row> rows_;
    QString status_;
    Model preview_;
    QString previewId_;
    std::vector<kinetik::core::Uuid> sceneAssetIds_;
    SceneMeshes sceneMeshes_;
    QString sceneAssetError_;
    const std::size_t sceneModelBudgetBytes_;
    std::size_t sceneRequest_{};
    std::size_t startedSceneRequest_{};
    bool sceneJobRunning_{};
    bool busy_ = false;
    quint64 thumbnailGeneration_{};
    quint64 thumbnailSerial_{};
    bool thumbnailLoading_{};
    std::map<quint64, ThumbnailSource> thumbnailSubscriptions_;
    QHash<QString, ThumbnailEntry> thumbnails_;
    std::optional<LoadedThumbnail> renderingThumbnail_;
    const std::shared_ptr<AssetThumbnailImages> thumbnailImages_ = std::make_shared<AssetThumbnailImages>();
    QFutureWatcher<Result> watcher_;
    QFutureWatcher<ResolvedScene> sceneWatcher_;
    QFutureWatcher<LoadedThumbnail> thumbnailWatcher_;
    // Exclusively accessed by the serial worker, joined in the destructor.
    const std::unique_ptr<ModelCache> cache_;
    QThreadPool worker_;
};
