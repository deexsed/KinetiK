#pragma once

#include <QAbstractListModel>
#include <QFutureWatcher>
#include <QString>
#include <QThreadPool>
#include <QUrl>

#include <expected>
#include <vector>

// The model and its invokables belong to the GUI thread. The browser runs one
// Forge operation at a time and keeps its last successful snapshot on failure.
class AssetBrowser final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QUrl root READ root NOTIFY rootChanged)
    Q_PROPERTY(QString rootPath READ rootPath NOTIFY rootChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)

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

    Q_INVOKABLE void openRoot(const QUrl& root);
    Q_INVOKABLE void refresh();
    // The source and its external buffers stay inside the selected root.
    // Forge validates the geometry before publishing the source metadata.
    Q_INVOKABLE void importGltf(const QUrl& source);

signals:
    void rootChanged();
    void busyChanged();
    void statusChanged();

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
    };
    using Result = std::expected<Snapshot, QString>;

    static Result load(const QUrl& root, const QUrl& source);
    void start(QUrl root, QUrl source);
    void finish();
    void setStatus(QString status);

    QUrl root_;
    std::vector<Row> rows_;
    QString status_;
    bool busy_ = false;
    QFutureWatcher<Result> watcher_;
    QThreadPool worker_;
};
