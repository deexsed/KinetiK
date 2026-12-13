#pragma once

#include "scene_document.hpp"

#include <QAbstractListModel>
#include <QQuaternion>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVector3D>

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

class StudioDocument final : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(bool playing READ playing NOTIFY playStateChanged)
    Q_PROPERTY(float sunAzimuth READ sunAzimuth NOTIFY lightingChanged)
    Q_PROPERTY(float sunElevation READ sunElevation NOTIFY lightingChanged)
    Q_PROPERTY(float sunIntensity READ sunIntensity NOTIFY lightingChanged)
    Q_PROPERTY(float ambientLight READ ambientLight NOTIFY lightingChanged)
    Q_PROPERTY(float exposure READ exposure NOTIFY lightingChanged)
    Q_PROPERTY(bool paused READ paused NOTIFY playStateChanged)
    Q_PROPERTY(qulonglong simulationTick READ simulationTick NOTIFY simulationChanged)
    Q_PROPERTY(int contactCount READ contactCount NOTIFY simulationChanged)
    Q_PROPERTY(QString runtimeSelection READ runtimeSelection NOTIFY simulationChanged)
    Q_PROPERTY(int runtimeSegmentHealth READ runtimeSegmentHealth NOTIFY simulationChanged)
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
    Q_PROPERTY(int selectedSurfaceFinish READ selectedSurfaceFinish NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelectedBoxCollider READ hasSelectedBoxCollider NOTIFY selectionChanged)
    Q_PROPERTY(QVector3D selectedBoxHalfExtents READ selectedBoxHalfExtents NOTIFY selectionChanged)
    Q_PROPERTY(bool hasSelectedRigidBody READ hasSelectedRigidBody NOTIFY selectionChanged)
    Q_PROPERTY(int selectedBodyMotion READ selectedBodyMotion NOTIFY selectionChanged)
    Q_PROPERTY(float selectedBodyMassKg READ selectedBodyMassKg NOTIFY selectionChanged)
    Q_PROPERTY(float selectedBodyFriction READ selectedBodyFriction NOTIFY selectionChanged)
    Q_PROPERTY(float selectedBodyRestitution READ selectedBodyRestitution NOTIFY selectionChanged)
    Q_PROPERTY(bool selectedBodyContinuous READ selectedBodyContinuous NOTIFY selectionChanged)
    Q_PROPERTY(float minBodyMassKg READ minBodyMassKg CONSTANT)
    Q_PROPERTY(float maxBodyMassKg READ maxBodyMassKg CONSTANT)
    Q_PROPERTY(float maxBodyFriction READ maxBodyFriction CONSTANT)
    Q_PROPERTY(bool hasSelectedDestructibleSegment READ hasSelectedDestructibleSegment NOTIFY selectionChanged)
    Q_PROPERTY(uint selectedSegmentHealth READ selectedSegmentHealth NOTIFY selectionChanged)
    Q_PROPERTY(uint selectedSegmentDebrisCount READ selectedSegmentDebrisCount NOTIFY selectionChanged)
    Q_PROPERTY(uint maxSegmentHealth READ maxSegmentHealth CONSTANT)
    Q_PROPERTY(uint maxSegmentDebris READ maxSegmentDebris CONSTANT)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY errorMessageChanged)

public:
    using LocalTransform = kinetik::world::LocalTransform;
    enum BodyMotion {
        StaticBody = static_cast<int>(kinetik::world::MotionType::staticBody),
        DynamicBody = static_cast<int>(kinetik::world::MotionType::dynamic),
        KinematicBody = static_cast<int>(kinetik::world::MotionType::kinematic)
    };
    Q_ENUM(BodyMotion)
    enum LightField { SunAzimuth, SunElevation, SunIntensity, AmbientLight, Exposure };
    Q_ENUM(LightField)
    explicit StudioDocument(QObject* parent = nullptr);
    ~StudioDocument() override;
    [[nodiscard]] bool playing() const noexcept { return play_ != nullptr; }
    [[nodiscard]] bool paused() const noexcept { return playing() && !timer_.isActive(); }
    [[nodiscard]] qulonglong simulationTick() const noexcept;
    [[nodiscard]] int contactCount() const noexcept;
    [[nodiscard]] QString runtimeSelection() const;
    [[nodiscard]] int runtimeSegmentHealth() const;
    Q_INVOKABLE bool damageSelectedSegment(const QString& expectedId, double amount);
    [[nodiscard]] const kinetik::world::World& displayWorld() const noexcept;
    // Preview is GUI-thread state only. One committed gesture creates one history entry.
    [[nodiscard]] kinetik::world::Lighting lighting() const noexcept;
    [[nodiscard]] float sunAzimuth() const noexcept { return lighting().azimuthDegrees; }
    [[nodiscard]] float sunElevation() const noexcept { return lighting().elevationDegrees; }
    [[nodiscard]] float sunIntensity() const noexcept { return lighting().intensity; }
    [[nodiscard]] float ambientLight() const noexcept { return lighting().ambient; }
    [[nodiscard]] float exposure() const noexcept { return lighting().exposure; }
    Q_INVOKABLE bool previewLighting(int field, float value);
    Q_INVOKABLE void cancelLighting();
    Q_INVOKABLE bool commitLighting();
    Q_INVOKABLE bool resetLighting();
    Q_INVOKABLE bool play();
    Q_INVOKABLE bool pause();
    Q_INVOKABLE bool restart();
    Q_INVOKABLE bool singleStep();
    Q_INVOKABLE bool stop();

    [[nodiscard]] int rowCount(const QModelIndex& parent = {}) const override;
    [[nodiscard]] QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    [[nodiscard]] QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] QUrl url() const { return url_; }
    [[nodiscard]] QString fileName() const { return url_.fileName(); }
    [[nodiscard]] bool dirty() const noexcept { return document_->dirty(); }
    [[nodiscard]] bool canUndo() const noexcept { return !playing() && document_->canUndo(); }
    [[nodiscard]] bool canRedo() const noexcept { return !playing() && document_->canRedo(); }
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
    // Index 0 uses the model material, followed by world::surfaceFinishes.
    [[nodiscard]] int selectedSurfaceFinish() const;
    [[nodiscard]] bool hasSelectedBoxCollider() const;
    [[nodiscard]] QVector3D selectedBoxHalfExtents() const;
    // Unassigned fields read the World defaults so adding a body uses the same material.
    [[nodiscard]] bool hasSelectedRigidBody() const { return selectedBody().has_value(); }
    [[nodiscard]] int selectedBodyMotion() const { return static_cast<int>(bodySettings().motion); }
    [[nodiscard]] float selectedBodyMassKg() const { return bodySettings().massKg; }
    [[nodiscard]] float selectedBodyFriction() const { return bodySettings().friction; }
    [[nodiscard]] float selectedBodyRestitution() const { return bodySettings().restitution; }
    [[nodiscard]] bool selectedBodyContinuous() const { return bodySettings().continuous; }
    [[nodiscard]] static constexpr float minBodyMassKg() noexcept { return kinetik::world::minBodyMassKg; }
    [[nodiscard]] static constexpr float maxBodyMassKg() noexcept { return kinetik::world::maxBodyMassKg; }
    [[nodiscard]] static constexpr float maxBodyFriction() noexcept { return kinetik::world::maxBodyFriction; }
    [[nodiscard]] bool hasSelectedDestructibleSegment() const { return selectedSegment().has_value(); }
    [[nodiscard]] uint selectedSegmentHealth() const { return segmentSettings().health; }
    [[nodiscard]] uint selectedSegmentDebrisCount() const { return segmentSettings().debrisCount; }
    [[nodiscard]] static constexpr uint maxSegmentHealth() noexcept { return kinetik::world::maxSegmentHealth; }
    [[nodiscard]] static constexpr uint maxSegmentDebris() noexcept { return kinetik::world::maxSegmentDebris; }
    struct MeshInstance {
        kinetik::core::Uuid asset;
        kinetik::world::AffineMatrix worldFromModel;
        kinetik::core::Uuid entityId;
        std::optional<kinetik::world::SurfaceFinish> finish;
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
    Q_INVOKABLE bool setSelectedSurfaceFinish(const QString& expectedId, int index);
    Q_INVOKABLE bool setSelectedBoxCollider(double x, double y, double z);
    Q_INVOKABLE bool removeSelectedBoxCollider();
    Q_INVOKABLE bool setSelectedRigidBody(const QString& expectedId, int motion, double massKg, double friction,
                                          double restitution, bool continuous);
    Q_INVOKABLE bool removeSelectedRigidBody(const QString& expectedId);
    Q_INVOKABLE bool setSelectedDestructibleSegment(const QString& expectedId, double health, double debrisCount);
    Q_INVOKABLE bool removeSelectedDestructibleSegment(const QString& expectedId);
    Q_INVOKABLE bool createEntity(bool asChild);
    Q_INVOKABLE bool deleteSelected();
    Q_INVOKABLE bool setSelectedPosition(double x, double y, double z);
    Q_INVOKABLE bool setSelectedRotationDegrees(double x, double y, double z);
    Q_INVOKABLE bool setSelectedScale(double x, double y, double z);
    Q_INVOKABLE bool reparentSelected(const QString& parentId);
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool redo();

signals:
    void sceneReplaced();
    void lightingChanged();
    void playStateChanged();
    void simulationChanged();
    void segmentDestroyed(const QString& id, qulonglong tick);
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

    template <class Operation> bool attempt(Operation&& operation, bool selectionOnly = false);
    void publishPlayState();
    void runSimulation();
    bool advanceSimulation(int steps);
    struct PlaySession;
    [[nodiscard]] std::optional<LocalTransform> selectedTransform() const;
    [[nodiscard]] std::optional<kinetik::world::BoxHalfExtents> selectedBox() const;
    void applySelectedBox(std::optional<kinetik::world::BoxHalfExtents> box);
    [[nodiscard]] std::optional<kinetik::world::RigidBody> selectedBody() const;
    [[nodiscard]] kinetik::world::RigidBody bodySettings() const
    {
        return selectedBody().value_or(kinetik::world::RigidBody{});
    }
    void applySelectedBody(const QString& expectedId, std::optional<kinetik::world::RigidBody> body);
    [[nodiscard]] std::optional<kinetik::world::DestructibleSegment> selectedSegment() const;
    [[nodiscard]] kinetik::world::DestructibleSegment segmentSettings() const
    {
        return selectedSegment().value_or(kinetik::world::DestructibleSegment{});
    }
    void applySelectedSegment(const QString& expectedId, std::optional<kinetik::world::DestructibleSegment> segment);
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
    std::optional<kinetik::world::Lighting> lightingPreview_;
    std::vector<Row> rows_;
    std::optional<Uuid> selected_;
    QUrl url_;
    QString error_;
    std::unique_ptr<PlaySession> play_;
    QTimer timer_;
};
