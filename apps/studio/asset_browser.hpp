#pragma once

#include <kinetik/core/uuid.hpp>

#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QString>
#include <QThreadPool>
#include <QUrl>

#include <expected>
#include <map>
#include <memory>
#include <span>
#include <vector>

namespace kinetik::forge { struct GltfModel; }

// The model and its invokables belong to the GUI thread. The browser runs one
// Forge operation at a time and keeps its last successful snapshot on failure.
class AssetBrowser final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QUrl root READ root NOTIFY rootChanged)
    Q_PROPERTY(QString rootPath READ rootPath NOTIFY rootChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(bool previewActive READ previewActive NOTIFY previewChanged)
    Q_PROPERTY(QString sceneAssetError READ sceneAssetError NOTIFY sceneMeshesChanged)

public:
    explicit AssetBrowser(QObject* parent = nullptr);
    ~AssetBrowser() override;

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QUrl root() const { return root_; }
    [[nodiscard]] QString rootPath() const { return root_.toLocalFile(); }
    [[nodiscard]] bool busy() const noexcept { return busy_; }
    [[nodiscard]] QString status() const { return status_; }
    [[nodiscard]] bool previewActive() const noexcept { return static_cast<bool>(preview_); }
    [[nodiscard]] const std::shared_ptr<const kinetik::forge::GltfModel>& preview() const { return preview_; }
    using SceneMeshes = std::map<kinetik::core::Uuid, std::shared_ptr<const kinetik::forge::GltfModel>>;
    [[nodiscard]] const SceneMeshes& sceneMeshes() const noexcept { return sceneMeshes_; }
    [[nodiscard]] QString sceneAssetError() const { return sceneAssetError_; }
    void resolveSceneMeshes(std::vector<kinetik::core::Uuid> assets);

    Q_INVOKABLE void openRoot(const QUrl& root);
    Q_INVOKABLE void refresh();
    // The source and its external buffers stay inside the selected root.
    // Forge validates the geometry before publishing the source metadata.
    Q_INVOKABLE void importGltf(const QUrl& source);
    Q_INVOKABLE void previewGltf(const QString& id);
    Q_INVOKABLE void clearPreview();

signals:
    void rootChanged();
    void busyChanged();
    void statusChanged();
    void previewChanged();
    void sceneMeshesChanged();

private:
    enum Roles { AssetId = Qt::UserRole + 1, AssetPath };

    struct Row {
        QString id;
        QString path;
    };
    struct Snapshot {
        QUrl root;
        std::vector<Row> rows;
        QString status;
        std::shared_ptr<const kinetik::forge::GltfModel> preview;
        bool catalogRescanned{};
    };
    using Result = std::expected<Snapshot, QString>;
    struct ResolvedScene {
        SceneMeshes meshes;
        QString error;
    };

    static Result load(const QUrl& root, const QUrl& source, const QString& previewId);
    static ResolvedScene loadSceneMeshes(const QUrl& root, std::span<const kinetik::core::Uuid> ids);
    void startSceneMeshes();
    void finishSceneMeshes();
    void start(QUrl root, QUrl source, QString previewId = {});
    void finish();
    void setStatus(QString status);

    QUrl root_;
    std::vector<Row> rows_;
    QString status_;
    std::shared_ptr<const kinetik::forge::GltfModel> preview_;
    std::vector<kinetik::core::Uuid> sceneAssetIds_;
    SceneMeshes sceneMeshes_;
    QString sceneAssetError_;
    std::size_t sceneRequest_{};
    std::size_t startedSceneRequest_{};
    bool sceneJobRunning_{};
    bool busy_ = false;
    QFutureWatcher<Result> watcher_;
    QFutureWatcher<ResolvedScene> sceneWatcher_;
    QThreadPool worker_;
};
