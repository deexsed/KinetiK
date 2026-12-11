#pragma once

#include "scene_document.hpp"

#include <QAbstractListModel>
#include <QQuaternion>
#include <QString>
#include <QUrl>
#include <QVector3D>

#include <array>
#include <cstddef>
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
    Q_PROPERTY(int selectedRow READ selectedRow NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedName READ selectedName NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedDisplayName READ selectedDisplayName NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelectedTransform READ hasSelectedTransform NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedParentId READ selectedParentId NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedParentName READ selectedParentName NOTIFY selectionChanged)
    Q_PROPERTY(QVector3D selectedPosition READ selectedPosition NOTIFY selectionChanged)
    Q_PROPERTY(QVector3D selectedRotationDegrees READ selectedRotationDegrees NOTIFY selectionChanged)
    Q_PROPERTY(QVector3D selectedScale READ selectedScale NOTIFY selectionChanged)
    Q_PROPERTY(QString selectedMeshAsset READ selectedMeshAsset NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelectedBoxCollider READ hasSelectedBoxCollider NOTIFY selectionChanged)
    Q_PROPERTY(QVector3D selectedBoxHalfExtents READ selectedBoxHalfExtents NOTIFY selectionChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    using LocalTransform = kinetik::world::LocalTransform;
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
    [[nodiscard]] int selectedRow() const;
    [[nodiscard]] QString selectedName() const;
    [[nodiscard]] QString selectedDisplayName() const;
    [[nodiscard]] bool hasSelection() const noexcept { return selected_.has_value(); }
    [[nodiscard]] bool hasSelectedTransform() const;
    [[nodiscard]] QString selectedParentId() const;
    [[nodiscard]] QString selectedParentName() const;
    [[nodiscard]] QVector3D selectedPosition() const;
    [[nodiscard]] QQuaternion selectedRotation() const;
    [[nodiscard]] QVector3D selectedRotationDegrees() const;
    [[nodiscard]] QVector3D selectedScale() const;
    [[nodiscard]] QString selectedMeshAsset() const;
    [[nodiscard]] bool hasSelectedBoxCollider() const;
    [[nodiscard]] QVector3D selectedBoxHalfExtents() const;
    struct MeshInstance {
        kinetik::core::Uuid asset;
        kinetik::world::AffineMatrix worldFromModel;
        kinetik::core::Uuid entityId;
    };
    [[nodiscard]] std::vector<MeshInstance> meshInstances() const;
    [[nodiscard]] std::vector<MeshInstance> meshInstances(const QString& expectedId,
                                                         const LocalTransform& preview) const;
    [[nodiscard]] std::vector<MeshInstance> selectedMeshInstancesLocal(const QString& expectedId) const;
    [[nodiscard]] std::optional<std::array<double, 2>> selectedColliderInterval(const QString& expectedId,
                                                                               std::size_t axis) const;
    [[nodiscard]] std::optional<QVector3D> selectedWorldPosition() const;
    [[nodiscard]] QString errorMessage() const { return error_; }

    // A world-space gizmo requires an invertible parent basis. Commit a delta
    // in metres as one local transform command on the GUI thread.
    [[nodiscard]] bool canTranslateSelection() const;
    [[nodiscard]] bool translateSelectedWorld(const QString& expectedId, const QVector3D& worldDelta);

    // World directions of the selected entity's local axes, without its own scale.
    [[nodiscard]] std::optional<std::array<std::array<double, 3>, 3>> selectedLocalAxes() const;
    // Both edits use a local axis index (0=X, 1=Y, 2=Z) and commit on the GUI thread.
    // They report rejected edits through errorMessage. Scale uses a positive factor.
    [[nodiscard]] bool rotateSelectedLocal(const QString& expectedId, std::size_t axis, double radians);
    [[nodiscard]] bool scaleSelectedLocal(const QString& expectedId, std::size_t axis, double factor, double anchor = 0);
    [[nodiscard]] std::optional<LocalTransform> previewScaleSelectedLocal(const QString& expectedId,
        std::size_t axis, double factor, double anchor) const;

    Q_INVOKABLE bool newScene();
    Q_INVOKABLE bool openScene(const QUrl& file);
    Q_INVOKABLE bool saveScene(const QUrl& file);
    Q_INVOKABLE bool savePrefab(const QUrl& file);
    Q_INVOKABLE bool placePrefab(const QUrl& file);
    Q_INVOKABLE void selectRow(int row);
    Q_INVOKABLE bool renameSelected(const QString& expectedId, const QString& name);
    Q_INVOKABLE bool setSelectedMeshAsset(const QString& assetId);
    Q_INVOKABLE bool setSelectedBoxCollider(double x, double y, double z);
    Q_INVOKABLE bool removeSelectedBoxCollider();
    Q_INVOKABLE bool createEntity(bool asChild);
    Q_INVOKABLE bool deleteSelected();
    Q_INVOKABLE bool setSelectedPosition(double x, double y, double z);
    Q_INVOKABLE bool setSelectedRotationDegrees(double x, double y, double z);
    Q_INVOKABLE bool setSelectedScale(double x, double y, double z);
    Q_INVOKABLE bool reparentSelected(const QString& parentId);
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool redo();

signals:
    void documentStateChanged();
    void worldChanged();
    void selectionChanged();
    void errorMessageChanged();

private:
    using Uuid = kinetik::core::Uuid;
    using SceneDocument = kinetik::studio::SceneDocument;
    enum Roles { EntityId = Qt::UserRole + 1, DisplayName, Depth };

    struct Row {
        QString id;
        QString name;
        int depth;
    };

    template <class Operation> bool attempt(Operation&& operation);
    [[nodiscard]] std::optional<LocalTransform> selectedTransform() const;
    [[nodiscard]] std::optional<kinetik::world::BoxHalfExtents> selectedBox() const;
    void applySelectedBox(std::optional<kinetik::world::BoxHalfExtents> box);
    [[nodiscard]] LocalTransform transformForEdit(const QString& expectedId) const;
    [[nodiscard]] LocalTransform scaledTransform(const QString& expectedId, std::size_t axis,
                                                  double factor, double anchor) const;
    [[nodiscard]] std::vector<MeshInstance> meshInstances(std::optional<kinetik::world::EntityHandle> edited,
                                                         const LocalTransform* preview) const;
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
