#pragma once

#include "translate_gizmo.hpp"

#include <kinetik/rendering/editor_camera.hpp>

#include <QPointer>
#include <QQuickItem>
#include <QVector3D>

#include <optional>

class StudioDocument;
Q_MOC_INCLUDE("studio_document.hpp")

class Viewport : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool debugDraw READ debugDraw WRITE setDebugDraw NOTIFY debugDrawChanged)
    Q_PROPERTY(bool gridSnap READ gridSnap WRITE setGridSnap NOTIFY gridSnapChanged)
    Q_PROPERTY(StudioDocument* document READ document WRITE setDocument NOTIFY documentChanged)

public:
    explicit Viewport(QQuickItem* parent = nullptr);
    [[nodiscard]] bool debugDraw() const noexcept { return debugDraw_; }
    void setDebugDraw(bool enabled);
    [[nodiscard]] bool gridSnap() const noexcept { return gridSnap_; }
    void setGridSnap(bool enabled);
    [[nodiscard]] StudioDocument* document() const noexcept;
    void setDocument(StudioDocument* document);
    [[nodiscard]] const kinetik::rendering::EditorCamera& camera() const noexcept { return camera_; }
    Q_INVOKABLE bool frameSelection();
    Q_INVOKABLE void resetCamera();
    Q_INVOKABLE bool cancelTranslation();
    using TranslateHandles = std::array<std::optional<kinetik::studio::TranslateHandle>, 3>;
    [[nodiscard]] TranslateHandles translationHandles() const;

signals:
    void debugDrawChanged();
    void gridSnapChanged();
    void documentChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseUngrabEvent() override;
    void wheelEvent(QWheelEvent* event) override;
    void geometryChange(const QRectF& geometry, const QRectF& previous) override;

private:
    void refreshSelection();
    void endCameraDrag();
    bool updateTranslation(const QPointF& pointer);
    [[nodiscard]] std::optional<QVector3D> displayedSelection() const;

    struct TranslationDrag {
        kinetik::studio::TranslateHandle handle;
        TranslateHandles originalHandles;
        kinetik::studio::ScreenPoint start;
        QString entityId;
        double delta{};
    };

    bool debugDraw_{};
    bool gridSnap_{};
    bool translationAvailable_{};
    QPointer<StudioDocument> document_;
    std::optional<QVector3D> selectionOrigin_;
    std::optional<TranslationDrag> translation_;
    kinetik::rendering::EditorCamera camera_;
    QPointF lastCameraPointer_;
    Qt::MouseButton cameraButton_{Qt::NoButton};
};
