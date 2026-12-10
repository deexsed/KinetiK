#pragma once

#include <QQuickItem>

class Viewport : public QQuickItem {
    Q_OBJECT
    Q_PROPERTY(bool debugDraw READ debugDraw WRITE setDebugDraw NOTIFY debugDrawChanged)

public:
    explicit Viewport(QQuickItem* parent = nullptr);
    [[nodiscard]] bool debugDraw() const noexcept { return debugDraw_; }
    void setDebugDraw(bool enabled);

signals:
    void debugDrawChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override;

private:
    bool debugDraw_{};
};
