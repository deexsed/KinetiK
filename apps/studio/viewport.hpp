#pragma once

#include <QQuickItem>

class Viewport : public QQuickItem {
    Q_OBJECT

public:
    explicit Viewport(QQuickItem* parent = nullptr);

protected:
    QSGNode* updatePaintNode(QSGNode* previous, UpdatePaintNodeData*) override;
};
