#pragma once

#include <QPointer>
#include <QQuickItem>
#include <QVector3D>

#include <optional>

class StudioDocument;
Q_MOC_INCLUDE("studio_document.hpp")

class Viewport : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool debugDraw READ debugDraw WRITE setDebugDraw NOTIFY debugDrawChanged)
    Q_PROPERTY(StudioDocument* document READ document WRITE setDocument NOTIFY documentChanged)

public:
    explicit Viewport(QQuickItem* parent = nullptr);
    [[nodiscard]] bool debugDraw() const noexcept { return debugDraw_; }
    void setDebugDraw(bool enabled);
    [[nodiscard]] StudioDocument* document() const noexcept;
    void setDocument(StudioDocument* document);

signals:
    void debugDrawChanged();
    void documentChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override;

private:
    void refreshSelection();

    bool debugDraw_{};
    QPointer<StudioDocument> document_;
    std::optional<QVector3D> selectionOrigin_;
};
