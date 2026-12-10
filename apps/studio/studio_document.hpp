#pragma once

#include "scene_document.hpp"

#include <QAbstractListModel>
#include <QString>
#include <QUrl>
#include <QVector3D>

#include <memory>
#include <optional>
#include <vector>

class StudioDocument final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(QUrl url READ url NOTIFY documentStateChanged)
    Q_PROPERTY(QString fileName READ fileName NOTIFY documentStateChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY documentStateChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY documentStateChanged)
    Q_PROPERTY(bool canRedo READ canRedo NOTIFY documentStateChanged)
    Q_PROPERTY(QString selectedId READ selectedId WRITE setSelectedId NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelectedTransform READ hasSelectedTransform NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedParentId READ selectedParentId NOTIFY selectionChanged)
    Q_PROPERTY(QVector3D selectedPosition READ selectedPosition NOTIFY selectionChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    explicit StudioDocument(QObject* parent = nullptr);

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QUrl url() const { return url_; }
    [[nodiscard]] QString fileName() const { return url_.fileName(); }
    [[nodiscard]] bool dirty() const noexcept { return document_->dirty(); }
    [[nodiscard]] bool canUndo() const noexcept { return document_->canUndo(); }
    [[nodiscard]] bool canRedo() const noexcept { return document_->canRedo(); }
    [[nodiscard]] QString selectedId() const;
    void setSelectedId(const QString& value);
    [[nodiscard]] bool hasSelection() const noexcept { return selected_.has_value(); }
    [[nodiscard]] bool hasSelectedTransform() const;
    [[nodiscard]] QString selectedParentId() const;
    [[nodiscard]] QVector3D selectedPosition() const;
    [[nodiscard]] std::optional<QVector3D> selectedWorldPosition() const;
    [[nodiscard]] QString errorMessage() const { return error_; }

    // A world-space gizmo requires an invertible parent basis. Commit a delta
    // in metres as one local transform command on the GUI thread.
    [[nodiscard]] bool canTranslateSelection() const;
    [[nodiscard]] bool translateSelectedWorld(const QString& expectedId, const QVector3D& worldDelta);

    Q_INVOKABLE bool newScene();
    Q_INVOKABLE bool openScene(const QUrl& file);
    Q_INVOKABLE bool saveScene(const QUrl& file);
    Q_INVOKABLE bool createEntity(bool asChild);
    Q_INVOKABLE bool deleteSelected();
    Q_INVOKABLE bool setSelectedPosition(double x, double y, double z);
    Q_INVOKABLE bool reparentSelected(const QString& parentId);
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool redo();

signals:
    void documentStateChanged();
    void selectionChanged();
    void errorMessageChanged();

private:
    using Uuid = kinetik::core::Uuid;
    using SceneDocument = kinetik::studio::SceneDocument;
    using LocalTransform = kinetik::world::LocalTransform;
    enum Roles { EntityId = Qt::UserRole + 1, DisplayName, Depth };

    struct Row {
        QString id;
        QString name;
        int depth;
    };

    template <class Operation> bool attempt(Operation&& operation);
    [[nodiscard]] std::optional<LocalTransform> selectedTransform() const;
    void applySelectedTransform(const LocalTransform& local);
    void rebuildHierarchy();
    void publishEdit(bool hierarchyChanged);
    void replaceDocument(std::unique_ptr<SceneDocument> document, const QUrl& url);
    void setError(QString error);

    std::unique_ptr<SceneDocument> document_;
    std::vector<Row> rows_;
    std::optional<Uuid> selected_;
    QUrl url_;
    QString error_;
};
