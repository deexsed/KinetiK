#pragma once

#include "rotate_gizmo.hpp"

#include <kinetik/core/uuid.hpp>
#include <kinetik/rendering/cosmetic_debris.hpp>
#include <kinetik/rendering/editor_camera.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/world/world.hpp>

#include <QPointer>
#include <QImage>
#include <QQuickItem>
#include <QVector3D>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

class StudioDocument;
namespace kinetik::forge { struct CompiledGltfModel; }
Q_MOC_INCLUDE("studio_document.hpp")

class Viewport : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool debugDraw READ debugDraw WRITE setDebugDraw NOTIFY debugDrawChanged)
    Q_PROPERTY(QString colliderError READ colliderError NOTIFY colliderErrorChanged)
    Q_PROPERTY(QString renderError READ renderError NOTIFY renderErrorChanged)
    Q_PROPERTY(bool gridSnap READ gridSnap WRITE setGridSnap NOTIFY gridSnapChanged)
    Q_PROPERTY(StudioDocument* document READ document WRITE setDocument NOTIFY documentChanged)
    Q_PROPERTY(TransformTool transformTool READ transformTool WRITE setTransformTool NOTIFY transformToolChanged)

public:
    enum class TransformTool { Move, Rotate, Scale };
    Q_ENUM(TransformTool)

    explicit Viewport(QQuickItem* parent = nullptr);
    [[nodiscard]] bool debugDraw() const noexcept { return debugDraw_; }
    void setDebugDraw(bool enabled);
    [[nodiscard]] QString colliderError() const { return colliderError_; }
    [[nodiscard]] QString renderError() const { return renderError_; }
    [[nodiscard]] bool gridSnap() const noexcept { return gridSnap_; }
    void setGridSnap(bool enabled);
    [[nodiscard]] TransformTool transformTool() const noexcept { return transformTool_; }
    void setTransformTool(TransformTool tool);
    [[nodiscard]] StudioDocument* document() const noexcept;
    void setDocument(StudioDocument* document);
    void setPreview(std::shared_ptr<const kinetik::forge::CompiledGltfModel> model);
    void renderThumbnail(quint64 ticket, std::shared_ptr<const kinetik::forge::CompiledGltfModel> model,
                         std::optional<kinetik::world::SurfaceFinish> finish);
    void finishThumbnail(quint64 ticket, QImage image);
    struct SceneVisual {
        std::shared_ptr<const kinetik::forge::CompiledGltfModel> model;
        std::array<double, 16> worldFromModel;
        kinetik::core::Uuid entityId;
        std::optional<kinetik::world::SurfaceFinish> finish;
    };
    struct SceneCollider {
        kinetik::serialization::StaticBox box;
        kinetik::world::MotionType motion;
    };
    void setSceneVisuals(std::vector<SceneVisual> visuals, bool complete);
    void frameOpenedScene();
    [[nodiscard]] const kinetik::rendering::EditorCamera& camera() const noexcept { return camera_; }
    Q_INVOKABLE bool frameSelection();
    Q_INVOKABLE void resetCamera();
    Q_INVOKABLE bool cancelTransform();
    using TranslateHandles = std::array<std::optional<kinetik::studio::TranslateHandle>, 3>;
    using RotateHandles = std::array<std::optional<kinetik::studio::RotateHandle>, 3>;
    [[nodiscard]] TranslateHandles translationHandles() const;
    [[nodiscard]] RotateHandles rotationHandles() const;

signals:
    void debugDrawChanged();
    void colliderErrorChanged();
    void renderErrorChanged();
    void gridSnapChanged();
    void transformToolChanged();
    void documentChanged();
    void thumbnailRendered(quint64 ticket, QImage image);

protected:
    QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseUngrabEvent() override;
    void wheelEvent(QWheelEvent* event) override;
    void geometryChange(const QRectF& geometry, const QRectF& previous) override;

private:
    struct DebrisSource {
        kinetik::serialization::StaticBox box;
        std::uint32_t count;
    };
    void refreshSelection();
    void refreshSimulation();
    void refreshSimulationVisuals();
    void refreshColliders(const kinetik::world::LocalTransform* preview = nullptr, bool captureDebrisSources = false);
    [[nodiscard]] const std::vector<SceneVisual>& displayedVisuals() const;
    bool fitContent();
    bool visualsComplete_{};
    bool awaitingSceneFit_{};
    void endCameraDrag();
    bool beginTransform(const QPointF& pointer);
    bool updateTransform(const QPointF& pointer);
    [[nodiscard]] std::optional<double> selectedScaleAnchor(const QString& entityId, std::size_t axis) const;
    [[nodiscard]] bool updateScalePreview(const QString& entityId, std::size_t axis, double factor, double anchor);
    [[nodiscard]] std::optional<std::array<float, 16>> clipFromWorld() const;
    [[nodiscard]] std::optional<QVector3D> displayedSelection() const;

    struct TransformDrag {
        std::variant<kinetik::studio::TranslateHandle, kinetik::studio::RotateHandle> handle;
        TranslateHandles originalHandles;
        kinetik::studio::ScreenPoint start;
        kinetik::studio::ScreenPoint current;
        QString entityId;
        double amount{};
        double scaleAnchor{};

        [[nodiscard]] std::size_t axis() const
        {
            return std::visit([](const auto& selectedHandle) { return selectedHandle.axis; }, handle);
        }
    };

    TransformTool transformTool_{TransformTool::Move};
    bool debugDraw_{};
    bool playing_{};
    bool gridSnap_{};
    bool translationAvailable_{};
    QPointer<StudioDocument> document_;
    kinetik::world::Lighting lighting_;
    std::optional<QVector3D> selectionOrigin_;
    std::optional<kinetik::studio::GizmoAxes> localAxes_;
    std::optional<TransformDrag> transformDrag_;
    kinetik::rendering::EditorCamera camera_;
    std::shared_ptr<const kinetik::forge::CompiledGltfModel> preview_;
    quint64 thumbnailTicket_{};
    std::optional<kinetik::world::SurfaceFinish> thumbnailFinish_;
    std::shared_ptr<const kinetik::forge::CompiledGltfModel> thumbnailModel_;
    std::vector<SceneVisual> sceneVisuals_;
    quint64 sceneVisualsRevision_{};
    std::vector<SceneVisual> simulationVisuals_;
    std::vector<SceneCollider> colliders_;
    std::map<QString, DebrisSource> debrisSources_;
    kinetik::rendering::CosmeticDebris debris_;
    std::span<const kinetik::rendering::DebrisPose> debrisPoses_;
    QString colliderError_;
    QString renderError_;
    std::optional<std::vector<SceneVisual>> scalePreviewVisuals_;
    std::optional<kinetik::rendering::EditorCamera> sceneCamera_;
    QPointF lastCameraPointer_;
    Qt::MouseButton cameraButton_{Qt::NoButton};
};
