#pragma once

#include "asset_browser.hpp"

#include <QQuickImageProvider>

#include <memory>
#include <utility>

class AssetThumbnailProvider final : public QQuickImageProvider {
public:
    explicit AssetThumbnailProvider(std::shared_ptr<const AssetThumbnailImages> images)
        : QQuickImageProvider{QQuickImageProvider::Image}, images_{std::move(images)}
    {
    }

    QImage requestImage(const QString& id, QSize* size, const QSize& requestedSize) override
    {
        auto image = images_->find(id);
        if (size) {
            *size = image.size();
        }
        if (!image.isNull() && !requestedSize.isEmpty() &&
            (requestedSize.width() < image.width() || requestedSize.height() < image.height())) {
            image = image.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        return image;
    }

private:
    std::shared_ptr<const AssetThumbnailImages> images_;
};
