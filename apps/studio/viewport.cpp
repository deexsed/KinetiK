#include <kinetik/rendering/collider_color.hpp>
#include <kinetik/rendering/scene_bounds.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/timings.hpp>
#include <kinetik/forge/gltf_visual.hpp>
#include <kinetik/physics/box_geometry.hpp>

#include "scale_gizmo.hpp"
#include "scene_picking.hpp"
#include "thumbnail_renderer.hpp"
#include "viewport.hpp"
#include "studio_document.hpp"

#include <QCoreApplication>
#include <QCursor>
#include <QMetaObject>
#include <QMouseEvent>
#include <QQuickWindow>
#include <QSGImageNode>
#include <QSGTexture>
#include <QWheelEvent>

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <functional>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using kinetik::rendering::TriangleRenderer;
using kinetik::rendering::EditorCamera;
using kinetik::studio::ScreenPoint;
using kinetik::studio::WorldPoint;
using TransformTool = Viewport::TransformTool;
constexpr auto colorFormat = vk::Format::eR8G8B8A8Srgb;
constexpr auto qtTextureFormat = vk::Format::eR8G8B8A8Unorm;
constexpr auto sampleLayout = vk::ImageLayout::eShaderReadOnlyOptimal;

struct OffscreenTarget {
    vk::UniqueDeviceMemory memory;
    vk::UniqueImage image;
    vk::UniqueImageView view;
    kinetik::rendering::TriangleFramebuffer framebuffer;
    std::unique_ptr<QSGTexture> texture;
};

template <class Handle>
Handle sceneGraphHandle(QQuickWindow& window, QSGRendererInterface::Resource key)
{
    const auto value = static_cast<Handle*>(window.rendererInterface()->getResource(&window, key));
    if (!value || !*value) {
        throw std::runtime_error{"Qt Quick Vulkan resource is unavailable"};
    }
    return *value;
}

std::uint32_t graphicsQueueFamily(QQuickWindow& window)
{
    const auto* family = static_cast<const std::uint32_t*>(window.rendererInterface()->getResource(
        &window, QSGRendererInterface::GraphicsQueueFamilyIndexResource));
    if (!family) {
        throw std::runtime_error{"Qt Quick Vulkan graphics queue family is unavailable"};
    }
    return *family;
}

vk::Queue graphicsQueue(QQuickWindow& window, vk::Device device, std::uint32_t family)
{
    const auto* index = static_cast<const std::uint32_t*>(window.rendererInterface()->getResource(
        &window, QSGRendererInterface::GraphicsQueueIndexResource));
    if (!index) {
        throw std::runtime_error{"Qt Quick Vulkan graphics queue index is unavailable"};
    }
    return device.getQueue(family, *index);
}

void reportFailure(const std::exception& error)
{
    qCritical("Viewport: %s", error.what());
    auto* app = QCoreApplication::instance();
    QMetaObject::invokeMethod(app, [] { QCoreApplication::exit(EXIT_FAILURE); }, Qt::QueuedConnection);
}

class ExternalCommands final {
public:
    explicit ExternalCommands(QQuickWindow& window) : window_{window} { window_.beginExternalCommands(); }
    ~ExternalCommands() { window_.endExternalCommands(); }
    ExternalCommands(const ExternalCommands&) = delete;
    ExternalCommands& operator=(const ExternalCommands&) = delete;

private:
    QQuickWindow& window_;
};

class TextureNode final : public QSGNode {
public:
    TextureNode(QQuickWindow& window, const std::filesystem::path& resourceDirectory)
        : window_{window},
          adapter_{sceneGraphHandle<VkPhysicalDevice>(window, QSGRendererInterface::PhysicalDeviceResource)},
          device_{sceneGraphHandle<VkDevice>(window, QSGRendererInterface::DeviceResource)},
          queueFamily_{graphicsQueueFamily(window)},
          queue_{graphicsQueue(window, device_, queueFamily_)},
          resourceDirectory_{resourceDirectory},
          pipelineCache_{device_},
          renderer_{adapter_, pipelineCache_, queue_, queueFamily_, colorFormat, kinetik::rendering::FrameOutput::sample, resourceDirectory},
          imageNode_{window.createImageNode()}
    {
        if (adapter_.getProperties().apiVersion < VK_API_VERSION_1_3) {
            throw std::runtime_error{"Qt Quick selected a device below Vulkan 1.3"};
        }
        imageNode_->setFiltering(QSGTexture::Linear);
        imageNode_->setOwnsTexture(false);
        imageNode_->setFlag(QSGNode::OwnedByParent, false);
        appendChildNode(imageNode_.get());
        connection_ = QObject::connect(&window, &QQuickWindow::beforeRendering,
            &window, [this] { render(); }, Qt::DirectConnection);
        finishConnection_ = QObject::connect(&window, &QQuickWindow::afterRendering,
            &window, [this] { renderComplete(); }, Qt::DirectConnection);
    }

    ~TextureNode() override
    {
        QObject::disconnect(connection_);
        QObject::disconnect(finishConnection_);
        if (target_) {
            vkDeviceWaitIdle(device_);
        }
        if (imageNode_->parent() == this) {
            removeChildNode(imageNode_.get());
        }
        offscreenTimings_.report("gpu_offscreen");
        compositionTimings_.report("gpu_qt_composition");
    }

    void resize(QSize pixels)
    {
        if (target_ && target_->texture->textureSize() == pixels) {
            return;
        }
        const vk::Extent2D extent{static_cast<std::uint32_t>(pixels.width()),
                                 static_cast<std::uint32_t>(pixels.height())};
        auto next = std::make_unique<OffscreenTarget>();
        // The render pass encodes linear RGB into sRGB. Qt Quick imports the same bytes through an UNORM view.
        const std::array viewFormats{qtTextureFormat, colorFormat};
        const vk::ImageFormatListCreateInfo formats{viewFormats};
        vk::ImageCreateInfo imageInfo{vk::ImageCreateFlagBits::eMutableFormat, vk::ImageType::e2D,
                                     qtTextureFormat, {extent.width, extent.height, 1}, 1, 1,
                                     vk::SampleCountFlagBits::e1, vk::ImageTiling::eOptimal,
                                     vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled};
        imageInfo.pNext = &formats;
        next->image = device_.createImageUnique(imageInfo);
        next->memory = kinetik::rendering::allocateImageMemory(adapter_, device_, *next->image);
        device_.bindImageMemory(*next->image, *next->memory, 0);
        next->view = device_.createImageViewUnique(
            {{}, *next->image, vk::ImageViewType::e2D, colorFormat, {},
             {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
        next->framebuffer = renderer_.framebuffer(*next->view, extent);
        next->texture.reset(QNativeInterface::QSGVulkanTexture::fromNative(
            *next->image, static_cast<VkImageLayout>(sampleLayout), &window_, pixels));
        if (!next->texture) {
            throw std::runtime_error{"Qt Quick could not import the offscreen Vulkan image"};
        }
        if (target_) {
            device_.waitIdle();
        }
        imageNode_->setTexture(next->texture.get());
        target_ = std::move(next);
        extent_ = extent;
        qInfo("offscreen=%dx%d final_layout=shader_read_only samples=4", pixels.width(), pixels.height());
    }

    void setRect(const QRectF& bounds) { imageNode_->setRect(bounds); }
    void setCamera(const EditorCamera& camera) { camera_ = camera; }
    void setThumbnail(QPointer<Viewport> viewport, quint64 ticket,
                      const std::shared_ptr<const kinetik::forge::CompiledGltfModel>& model,
                      std::optional<kinetik::world::SurfaceFinish> finish)
    {
        if (model && !thumbnailModel_ && ticket != lastThumbnail_) {
            thumbnailViewport_ = std::move(viewport);
            thumbnailTicket_ = ticket;
            thumbnailFinish_ = finish;
            thumbnailModel_ = model;
        }
    }
    void setLighting(kinetik::world::Lighting lighting) { renderer_.setLighting(lighting); }
    [[nodiscard]] bool hasPreview() const noexcept { return static_cast<bool>(preview_); }
    [[nodiscard]] bool previewUploadFailed() const noexcept { return !previewUploadError_.isEmpty(); }
    [[nodiscard]] bool sceneUploadFailed() const noexcept { return !sceneUploadError_.isEmpty(); }

    // Called during scene graph sync. Retry an oversized frame only after an item update.
    void beginSync() { frameError_.clear(); }
    std::function<void(QString)> reportError;

    void setPreview(const std::shared_ptr<const kinetik::forge::CompiledGltfModel>& preview)
    {
        if (preview_ == preview) {
            previewUploadError_.clear();
            rejectedPreview_.reset();
            return;
        }
        if (preview && preview == rejectedPreview_.lock()) {
            return;
        }
        if (preview_) {
            device_.waitIdle();
        }
        if (preview) {
            const kinetik::rendering::SolidMeshSource source{&preview->mesh, preview->materials, preview->textures};
            try {
                renderer_.setSolidMesh(&source);
            } catch (const vk::DeviceLostError&) {
                throw;
            } catch (const std::exception& error) {
                qWarning("Asset preview upload: %s", error.what());
                previewUploadError_ = Viewport::tr("Could not upload the asset preview. %1")
                                          .arg(QString::fromUtf8(error.what()));
                rejectedPreview_ = preview;
                return;
            }
            qInfo("asset_preview_uploaded vertices=%zu indices=%zu", preview->mesh.vertices.size(),
                  preview->mesh.indices.size());
        } else {
            renderer_.setSolidMesh(nullptr);
        }
        // A different preview changes the memory available to a rejected scene.
        rejectedSceneMeshes_.clear();
        preview_ = preview;
        previewUploadError_.clear();
        rejectedPreview_.reset();
    }

    void setSceneVisuals(quint64 revision, std::span<const Viewport::SceneVisual> scene,
                         std::span<const Viewport::SceneVisual> visuals)
    {
        if (revision == sceneVisualsRevision_ && !rejectedSceneMeshes_.empty()) {
            return;
        }
        // Simulation and gizmo previews change transforms while retaining mesh bindings.
        if (!sceneUploadFailed() && revision == sceneVisualsRevision_ && visuals.size() == sceneInstances_.size() &&
            std::ranges::equal(visuals, sceneInstances_, [this](const auto& visual, const auto& instance) {
                return visual.model == sceneMeshes_[instance.meshIndex];
            })) {
            for (std::size_t i = 0; i < visuals.size(); ++i) {
                sceneInstances_[i].worldFromModel = visuals[i].worldFromModel;
                sceneInstances_[i].finish = visuals[i].finish;
            }
            return;
        }
        std::unordered_map<const kinetik::forge::CompiledGltfModel*, std::size_t> meshIndices;
        std::vector<std::shared_ptr<const kinetik::forge::CompiledGltfModel>> models;
        std::vector<kinetik::rendering::SolidMeshInstance> instances;
        instances.reserve(visuals.size());
        // Keep the document meshes resident across destruction and restart. Only instances disappear.
        for (const auto& visual : scene) {
            if (meshIndices.try_emplace(visual.model.get(), models.size()).second) {
                models.push_back(visual.model);
            }
        }
        sceneVisualsRevision_ = revision;
        if (sceneUploadFailed() && models.size() == rejectedSceneMeshes_.size() &&
            std::ranges::all_of(rejectedSceneMeshes_, [&](const auto& previous) {
                return meshIndices.contains(previous.lock().get());
            })) {
            return;
        }
        for (const auto& visual : visuals) {
            instances.push_back({meshIndices.at(visual.model.get()), visual.worldFromModel, visual.finish});
        }
        if (sceneMeshes_ != models) {
            std::vector<kinetik::rendering::SolidMeshSource> sources;
            sources.reserve(models.size());
            for (const auto& model : models) {
                sources.push_back({&model->mesh, model->materials, model->textures});
            }
            if (!sceneMeshes_.empty()) {
                device_.waitIdle();
            }
            try {
                renderer_.setSolidScene(sources);
            } catch (const vk::DeviceLostError&) {
                throw;
            } catch (const std::exception& error) {
                qWarning("Scene mesh upload: %s", error.what());
                sceneUploadError_ = Viewport::tr("Could not upload the scene meshes. %1")
                                         .arg(QString::fromUtf8(error.what()));
                rejectedSceneMeshes_.assign(models.begin(), models.end());
                return;
            }
            sceneMeshes_ = std::move(models);
            if (previewUploadFailed()) {
                rejectedPreview_.reset();
            }
            const auto stats = renderer_.sceneMemory();
            qInfo("scene_meshes_uploaded meshes=%zu instances=%zu bytes=%llu allocations=%zu textures=%zu "
                  "textureBytes=%llu decodedTextureBytes=%llu", sceneMeshes_.size(), instances.size(),
                  static_cast<unsigned long long>(stats.bytes), static_cast<std::size_t>(stats.allocations),
                  static_cast<std::size_t>(stats.textures), static_cast<unsigned long long>(stats.textureBytes),
                  static_cast<unsigned long long>(stats.decodedTextureBytes));
        }
        sceneInstances_ = std::move(instances);
        sceneUploadError_.clear();
        rejectedSceneMeshes_.clear();
    }
    void setGuides(bool enabled, std::span<const Viewport::SceneCollider> colliders,
                   std::span<const kinetik::rendering::DebrisPose> debris,
                   const std::optional<QVector3D>& selection, TransformTool tool,
                   const Viewport::TranslateHandles& handles, const Viewport::RotateHandles& rings,
                   std::optional<std::size_t> activeAxis, const std::optional<WorldPoint>& spoke,
                   std::optional<double> activeScaleRadius)
    {
        guides_.clear();
        if (kinetik::rendering::drawDebris(guides_, debris) != debris.size()) {
            throw std::logic_error{"Studio debris do not fit the debug draw batch"};
        }
        for (const auto& [box, motion] : colliders) {
            const auto color = kinetik::rendering::colliderColor(motion);
            if (!guides_.orientedBox(box.center, box.halfExtents, box.rotation, color)) {
                throw std::logic_error{"Studio colliders do not fit the debug draw batch"};
            }
        }
        const auto add = [&](const auto& start, const auto& end, const auto& color) {
            if (!guides_.line(start, end, color)) {
                throw std::logic_error{"Studio guides do not fit the debug draw batch"};
            }
        };
        if (enabled) {
            constexpr float side = 15.0f;
            constexpr std::array minor{0.048f, 0.069f, 0.099f, 1.0f};
            constexpr std::array major{0.09f, 0.128f, 0.18f, 1.0f};
            for (int line = -15; line <= 15; ++line) {
                if (line == 0) {
                    continue;
                }
                const auto offset = static_cast<float>(line);
                const auto& color = line % 5 == 0 ? major : minor;
                add(std::array{-side, 0.0f, offset}, std::array{side, 0.0f, offset}, color);
                add(std::array{offset, 0.0f, -side}, std::array{offset, 0.0f, side}, color);
            }
            add(std::array{-side, 0.0f, 0.0f}, std::array{side, 0.0f, 0.0f}, std::array{0.70f, 0.05f, 0.04f, 1.0f});
            add(std::array{0.0f, 0.0f, -side}, std::array{0.0f, 0.0f, side}, std::array{0.06f, 0.28f, 0.75f, 1.0f});
            add(std::array{0.0f, 0.0f, 0.0f}, std::array{0.0f, 1.0f, 0.0f}, std::array{0.08f, 0.55f, 0.18f, 1.0f});
        }
        const auto addWorldLine = [&](const WorldPoint& from, const WorldPoint& to, const std::array<float, 4>& color) {
            const auto toFloat = [](const WorldPoint& point) {
                return std::array{static_cast<float>(point[0]), static_cast<float>(point[1]), static_cast<float>(point[2])};
            };
            add(toFloat(from), toFloat(to), color);
        };
        constexpr std::array axisColors{std::array{0.92f, 0.08f, 0.06f, 1.0f},
                                        std::array{0.09f, 0.82f, 0.26f, 1.0f},
                                        std::array{0.10f, 0.42f, 1.0f, 1.0f}};
        constexpr std::array highlight{0.92f, 0.54f, 0.10f, 1.0f};
        bool hasHandles = false;
        for (const auto& handle : handles) {
            if (!handle) {
                continue;
            }
            hasHandles = true;
            const auto axis = handle->axis;
            const auto& color = activeAxis == axis ? highlight : axisColors[axis];
            addWorldLine(handle->start, handle->end, color);
            if (tool == TransformTool::Scale) {
                const auto radius = activeAxis == axis && activeScaleRadius
                    ? *activeScaleRadius : kinetik::studio::scaleHandleRadius(*handle);
                const auto box = kinetik::studio::scaleHandleBox(*handle, radius);
                const auto& [xMin, yMin, zMin] = box.minimum;
                const auto& [xMax, yMax, zMax] = box.maximum;
                const std::array low{static_cast<float>(xMin), static_cast<float>(yMin), static_cast<float>(zMin)};
                const std::array high{static_cast<float>(xMax), static_cast<float>(yMax), static_cast<float>(zMax)};
                if (!guides_.box(low, high, color)) {
                    throw std::logic_error{"Invalid scale handle bounds"};
                }
                continue;
            }
            auto headBase = handle->end;
            const double length = handle->end[axis] - handle->start[axis];
            headBase[axis] -= length * 0.2;
            for (const auto crossAxis : {(axis + 1) % 3, (axis + 2) % 3}) {
                auto low = headBase;
                auto high = headBase;
                low[crossAxis] -= length * 0.07;
                high[crossAxis] += length * 0.07;
                addWorldLine(low, handle->end, color);
                addWorldLine(high, handle->end, color);
            }
        }
        for (const auto& ring : rings) {
            if (!ring) {
                continue;
            }
            hasHandles = true;
            const bool active = activeAxis == ring->axis;
            const auto& color = active ? highlight : axisColors[ring->axis];
            for (std::size_t index = 1; index < ring->points.size(); ++index) {
                addWorldLine(ring->points[index - 1], ring->points[index], color);
            }
            if (active && spoke) {
                addWorldLine(ring->center, *spoke, highlight);
            }
        }
        if (selection && !hasHandles) {
            constexpr float radius = 0.14f;
            const std::array origin{selection->x(), selection->y(), selection->z()};
            for (std::size_t axis = 0; axis < origin.size(); ++axis) {
                auto low = origin;
                auto high = origin;
                low[axis] -= radius;
                high[axis] += radius;
                add(low, high, highlight);
            }
        }
    }

private:
    void createQueries(int frameSlots)
    {
        const auto properties = adapter_.getQueueFamilyProperties();
        if (queueFamily_ >= properties.size() || frameSlots < 1 || properties[queueFamily_].timestampValidBits == 0) {
            throw std::runtime_error{"Qt Quick graphics queue does not expose GPU timestamps"};
        }
        const auto validBits = properties[queueFamily_].timestampValidBits;
        timestampMask_ = UINT64_MAX >> (64 - validBits);
        timestampPeriod_ = adapter_.getProperties().limits.timestampPeriod;
        queries_ = device_.createQueryPoolUnique(
            {{}, vk::QueryType::eTimestamp, static_cast<std::uint32_t>(frameSlots) * 3});
        sampledSlots_.resize(static_cast<std::size_t>(frameSlots));
        qInfo("offscreen graphics_queue_family=%u timestamp_bits=%u", queueFamily_, validBits);
    }

    void collectTimestamps(std::uint32_t query)
    {
        std::array<std::uint64_t, 3> values{};
        if (vkGetQueryPoolResults(device_, *queries_, query, 3, sizeof(values), values.data(),
                                  sizeof(values[0]), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
            throw std::runtime_error{"Qt Quick frame slot timestamps are unavailable"};
        }
        const auto duration = [&](auto start, auto end) {
            return static_cast<double>((end - start) & timestampMask_) * timestampPeriod_ / 1'000'000.0;
        };
        offscreenTimings_.add(duration(values[0], values[1]));
        compositionTimings_.add(duration(values[1], values[2]));
    }

    void renderThumbnail()
    {
        if (!thumbnailModel_) {
            return;
        }
        const auto complete = [&](QImage image) {
            lastThumbnail_ = thumbnailTicket_;
            thumbnailModel_.reset();
            QMetaObject::invokeMethod(&window_, [viewport = thumbnailViewport_, ticket = lastThumbnail_,
                                                image = std::move(image)]() mutable {
                if (viewport) {
                    viewport->finishThumbnail(ticket, std::move(image));
                }
            }, Qt::QueuedConnection);
        };
        if (thumbnailRenderer_ && thumbnailRenderer_->busy()) {
            if (auto image = thumbnailRenderer_->poll()) {
                complete(std::move(*image));
                return;
            }
        } else {
            try {
                if (!thumbnailRenderer_) {
                    thumbnailRenderer_ = std::make_unique<ThumbnailRenderer>(
                        adapter_, pipelineCache_, queue_, queueFamily_, resourceDirectory_);
                }
                if (!thumbnailRenderer_->start(thumbnailModel_, thumbnailFinish_)) {
                    complete({});
                    return;
                }
            } catch (const std::exception& error) {
                qWarning("Asset thumbnail: %s", error.what());
                complete({});
                return;
            }
        }
        QMetaObject::invokeMethod(&window_, &QQuickWindow::update, Qt::QueuedConnection);
    }

    void render() noexcept
    {
        try {
#ifdef TRACY_ENABLE
            ZoneScopedN("Studio offscreen record");
#endif
            renderThumbnail();
            const ExternalCommands external{window_};
            const vk::CommandBuffer commandBuffer{sceneGraphHandle<VkCommandBuffer>(
                window_, QSGRendererInterface::CommandListResource)};
            const auto state = window_.graphicsStateInfo();
            if (!queries_) {
                createQueries(state.framesInFlight);
            }
            const auto slot = static_cast<std::uint32_t>(state.currentFrameSlot);
            const auto query = slot * 3;
            if (sampledSlots_.at(slot)) {
                collectTimestamps(query);
            }
            commandBuffer.resetQueryPool(*queries_, query, 3);
            commandBuffer.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, *queries_, query);
            const auto aspect = static_cast<float>(extent_.width) / static_cast<float>(extent_.height);
            renderer_.setShadowPivot(camera_.pivot());
            const auto projection = camera_.viewProjection(aspect);
            if (frameError_.isEmpty()) {
                try {
                    renderer_.record(commandBuffer, target_->framebuffer, extent_, projection,
                                     guides_.vertices(), sceneInstances_);
                } catch (const kinetik::rendering::BlendLimitExceeded&) {
                    frameError_ = Viewport::tr("Too many transparent surfaces in view. "
                                               "Move the camera or reduce the number of transparent objects.");
                }
            }
            if (!frameError_.isEmpty()) {
                // The blend limit is checked before recording. A clear frame still
                // transitions the offscreen image for Qt, including after resize.
                renderer_.record(commandBuffer, target_->framebuffer, extent_, projection, {});
            }
            const auto& error = !frameError_.isEmpty() ? frameError_ :
                                previewUploadFailed() ? previewUploadError_ : sceneUploadError_;
            if (publishedError_ != error) {
                publishedError_ = error;
                reportError(error);
            }
            commandBuffer.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *queries_, query + 1);
            activeSlot_ = slot;
        } catch (const std::exception& error) {
            reportFailure(error);
        }
    }

    void renderComplete() noexcept
    {
        if (!activeSlot_) {
            return;
        }
        try {
            const ExternalCommands external{window_};
            const vk::CommandBuffer commands{sceneGraphHandle<VkCommandBuffer>(
                window_, QSGRendererInterface::CommandListResource)};
            const auto slot = *activeSlot_;
            commands.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *queries_, slot * 3 + 2);
            sampledSlots_.at(slot) = true;
            activeSlot_.reset();
        } catch (const std::exception& error) {
            reportFailure(error);
        }
    }

    QQuickWindow& window_;
    vk::PhysicalDevice adapter_;
    vk::Device device_;
    std::uint32_t queueFamily_;
    vk::Queue queue_;
    std::filesystem::path resourceDirectory_;
    kinetik::rendering::PipelineCache pipelineCache_;
    TriangleRenderer renderer_;
    std::unique_ptr<OffscreenTarget> target_;
    std::unique_ptr<QSGImageNode> imageNode_;
    vk::UniqueQueryPool queries_;
    std::vector<bool> sampledSlots_;
    std::optional<std::uint32_t> activeSlot_;
    std::uint64_t timestampMask_{};
    double timestampPeriod_{};
    kinetik::rendering::Timings offscreenTimings_;
    kinetik::rendering::Timings compositionTimings_;
    vk::Extent2D extent_;
    kinetik::rendering::DebugDraw guides_;
    EditorCamera camera_;
    std::shared_ptr<const kinetik::forge::CompiledGltfModel> preview_;
    std::weak_ptr<const kinetik::forge::CompiledGltfModel> rejectedPreview_;
    std::vector<std::shared_ptr<const kinetik::forge::CompiledGltfModel>> sceneMeshes_;
    std::vector<std::weak_ptr<const kinetik::forge::CompiledGltfModel>> rejectedSceneMeshes_;
    std::vector<kinetik::rendering::SolidMeshInstance> sceneInstances_;
    quint64 sceneVisualsRevision_{};
    QString previewUploadError_;
    QString sceneUploadError_;
    QString frameError_;
    std::optional<QString> publishedError_;
    std::unique_ptr<ThumbnailRenderer> thumbnailRenderer_;
    QPointer<Viewport> thumbnailViewport_;
    quint64 thumbnailTicket_{};
    quint64 lastThumbnail_{};
    std::optional<kinetik::world::SurfaceFinish> thumbnailFinish_;
    std::shared_ptr<const kinetik::forge::CompiledGltfModel> thumbnailModel_;
    QMetaObject::Connection connection_;
    QMetaObject::Connection finishConnection_;
};

} // namespace

Viewport::Viewport(QQuickItem* parent) : QQuickItem{parent}
{
    setFlag(ItemHasContents);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
}

void Viewport::renderThumbnail(quint64 ticket, std::shared_ptr<const kinetik::forge::CompiledGltfModel> model,
                               std::optional<kinetik::world::SurfaceFinish> finish)
{
    thumbnailTicket_ = ticket;
    thumbnailFinish_ = finish;
    thumbnailModel_ = std::move(model);
    update();
}

void Viewport::finishThumbnail(quint64 ticket, QImage image)
{
    if (thumbnailTicket_ == ticket && thumbnailModel_) {
        thumbnailModel_.reset();
        emit thumbnailRendered(ticket, std::move(image));
    }
}

void Viewport::setDebugDraw(bool enabled)
{
    if (debugDraw_ != enabled) {
        debugDraw_ = enabled;
        update();
        emit debugDrawChanged();
    }
}

void Viewport::setGridSnap(bool enabled)
{
    if (gridSnap_ != enabled) {
        cancelTransform();
        gridSnap_ = enabled;
        emit gridSnapChanged();
    }
}

void Viewport::setTransformTool(TransformTool tool)
{
    if (transformTool_ != tool) {
        cancelTransform();
        transformTool_ = tool;
        update();
        emit transformToolChanged();
    }
}

StudioDocument* Viewport::document() const noexcept
{
    return document_.data();
}

void Viewport::setDocument(StudioDocument* document)
{
    if (document_.data() == document) {
        return;
    }
    if (document_) {
        disconnect(document_, nullptr, this, nullptr);
    }
    document_ = document;
    lighting_ = document ? document->lighting() : kinetik::world::Lighting{};
    playing_ = false;
    if (document_) {
        connect(document_, &StudioDocument::lightingChanged, this, [this] {
            lighting_ = document_->lighting();
            update();
        });
        connect(document_, &StudioDocument::selectionChanged, this, &Viewport::refreshSelection);
        connect(document_, &StudioDocument::simulationChanged, this, &Viewport::refreshSimulation);
        connect(document_, &StudioDocument::segmentDestroyed, this, [this](const QString& id, qulonglong tick) {
            if (const auto source = debrisSources_.find(id); source != debrisSources_.end()) {
                const auto& [box, count] = source->second;
                debrisPoses_ = {};
                static_cast<void>(debris_.spawn(box, count, kinetik::core::SimulationTicks{tick}));
            }
        });
        connect(document_, &StudioDocument::worldChanged, this, [this] { refreshColliders(); });
        connect(document_, &QObject::destroyed, this, [this] {
            lighting_ = {};
            refreshSimulation();
            emit documentChanged();
        });
    }
    refreshSimulation();
    emit documentChanged();
}

void Viewport::refreshSimulation()
{
    const bool wasPlaying = playing_;
    playing_ = document_ && document_->playing();
    const kinetik::core::SimulationTicks tick{playing_ ? document_->simulationTick() : 0};
    const bool newSession = !wasPlaying || tick == kinetik::core::SimulationTicks::zero();
    if (newSession) {
        debrisPoses_ = {};
        debris_.reset();
        debrisSources_.clear();
    }
    if (playing_ && preview_) {
        setPreview({});
    }
    refreshSelection();
    refreshSimulationVisuals();
    refreshColliders(nullptr, playing_ && newSession);
    debrisPoses_ = debris_.poses(tick);
}

void Viewport::refreshSimulationVisuals()
{
    simulationVisuals_.clear();
    if (!playing_) {
        return;
    }
    const auto& world = document_->displayWorld();
    simulationVisuals_.reserve(sceneVisuals_.size());
    for (const auto& visual : sceneVisuals_) {
        if (const auto entity = world.find(visual.entityId)) {
            if (const auto mesh = world.meshAsset(*entity); !mesh || !*mesh) {
                continue;
            }
            if (const auto transform = world.worldMatrix(*entity)) {
                simulationVisuals_.push_back({visual.model, *transform, visual.entityId, visual.finish});
            }
        }
    }
}

const std::vector<Viewport::SceneVisual>& Viewport::displayedVisuals() const
{
    if (playing_) {
        return simulationVisuals_;
    }
    return scalePreviewVisuals_ ? *scalePreviewVisuals_ : sceneVisuals_;
}

void Viewport::refreshColliders(const kinetik::world::LocalTransform* preview, bool captureDebrisSources)
{
    // Only the GUI thread reads the World. The scene graph sees copied poses during sync.
    colliders_.clear();
    QString error;
    if (document_) {
        const auto& world = document_->displayWorld();
        const auto edited = preview ? world.find(kinetik::core::parseUuid(document_->selectedId().toStdString()))
                                    : std::nullopt;
        world.forEach([&](const auto& entity, const auto& id) {
            const auto collider = world.boxCollider(entity);
            if (!collider || !*collider) {
                return;
            }
            try {
                const auto matrix = edited ? world.worldMatrixWithLocal(entity, *edited, *preview) : world.worldMatrix(entity);
                if (!matrix) {
                    throw std::runtime_error{"Cannot resolve the collider transform"};
                }
                const auto body = world.rigidBody(entity);
                const auto motion = body && *body ? (**body).motion : kinetik::world::MotionType::staticBody;
                colliders_.push_back({kinetik::physics::worldBox(id, **collider, *matrix), motion});
                // Simulation removes the collider before publishing a destruction event.
                if (captureDebrisSources) {
                    const auto segment = world.destructibleSegment(entity);
                    if (segment && *segment && (**segment).debrisCount != 0) {
                        const auto key = QString::fromStdString(kinetik::core::uuidString(id));
                        debrisSources_.emplace(key, DebrisSource{colliders_.back().box, (**segment).debrisCount});
                    }
                }
            } catch (const std::runtime_error& failure) {
                if (error.isEmpty()) {
                    error = tr("Box collider %1: %2").arg(QString::fromStdString(kinetik::core::uuidString(id)),
                                                        QString::fromUtf8(failure.what()));
                }
            }
        });
    }
    if (colliderError_ != error) {
        colliderError_ = std::move(error);
        emit colliderErrorChanged();
    }
    update();
}

void Viewport::refreshSelection()
{
    cancelTransform();
    selectionOrigin_ = document_ ? document_->selectedWorldPosition() : std::nullopt;
    translationAvailable_ = !playing_ && selectionOrigin_ && document_->canTranslateSelection();
    localAxes_ = !playing_ && selectionOrigin_ ? document_->selectedLocalAxes() : std::nullopt;
    update();
}

std::optional<QVector3D> Viewport::displayedSelection() const
{
    if (preview_ || playing_) {
        return std::nullopt;
    }
    auto position = selectionOrigin_;
    if (position && transformDrag_ && transformTool_ == TransformTool::Move) {
        const auto axis = static_cast<int>(transformDrag_->axis());
        (*position)[axis] = static_cast<float>(static_cast<double>((*position)[axis]) + transformDrag_->amount);
    }
    return position;
}

std::optional<std::array<float, 16>> Viewport::clipFromWorld() const
{
    if (!window() || width() <= 0.0 || height() <= 0.0) {
        return std::nullopt;
    }
    const auto pixels = (size() * window()->effectiveDevicePixelRatio()).toSize().expandedTo({1, 1});
    const auto aspect = static_cast<float>(pixels.width()) / static_cast<float>(pixels.height());
    return camera_.viewProjection(aspect);
}

Viewport::TranslateHandles Viewport::translationHandles() const
{
    const auto origin = displayedSelection();
    const auto projection = clipFromWorld();
    if (!origin || !projection) {
        return {};
    }
    const WorldPoint center{origin->x(), origin->y(), origin->z()};
    if (transformTool_ == TransformTool::Move && translationAvailable_) {
        return kinetik::studio::translationHandles(*projection, center, width(), height());
    }
    if (transformTool_ == TransformTool::Scale && localAxes_) {
        return kinetik::studio::translationHandles(*projection, center, *localAxes_, width(), height());
    }
    return {};
}

Viewport::RotateHandles Viewport::rotationHandles() const
{
    const auto projection = clipFromWorld();
    if (preview_ || transformTool_ != TransformTool::Rotate || !projection || !selectionOrigin_ || !localAxes_) {
        return {};
    }
    const auto& origin = *selectionOrigin_;
    return kinetik::studio::rotationHandles(*projection, {origin.x(), origin.y(), origin.z()},
                                            *localAxes_, width(), height());
}

bool Viewport::cancelTransform()
{
    if (!transformDrag_) {
        return false;
    }
    transformDrag_.reset();
    if (scalePreviewVisuals_) {
        scalePreviewVisuals_.reset();
        refreshColliders();
    }
    unsetCursor();
    setKeepMouseGrab(false);
    update();
    return true;
}

bool Viewport::beginTransform(const QPointF& pointer)
{
    if (!document_ || playing_) {
        return false;
    }
    const ScreenPoint point{pointer.x(), pointer.y()};
    const auto entityId = document_->selectedId();
    if (transformTool_ == TransformTool::Rotate) {
        const auto ring = kinetik::studio::pickRotationHandle(rotationHandles(), point);
        if (!ring) {
            return false;
        }
        transformDrag_ = TransformDrag{*ring, {}, point, point, entityId};
    } else if (transformTool_ == TransformTool::Scale) {
        const auto projection = clipFromWorld();
        if (!projection) {
            return false;
        }
        const auto handles = translationHandles();
        const auto handle = kinetik::studio::pickScaleHandle(handles, *projection, width(), height(), point);
        if (!handle) {
            return false;
        }
        const auto anchor = selectedScaleAnchor(entityId, handle->axis);
        if (!anchor) {
            return false;
        }
        transformDrag_ = TransformDrag{*handle, handles, point, point, entityId, 0.0, *anchor};
    } else {
        const auto handles = translationHandles();
        const auto handle = kinetik::studio::pickTranslationHandle(handles, point);
        if (!handle) {
            return false;
        }
        transformDrag_ = TransformDrag{*handle, handles, point, point, entityId};
    }
    return true;
}

std::optional<double> Viewport::selectedScaleAnchor(const QString& entityId, std::size_t axis) const
{
    auto bounds = document_->selectedColliderInterval(entityId, axis);
    std::map<kinetik::core::Uuid, const kinetik::forge::CompiledGltfModel*> models;
    for (const auto& visual : sceneVisuals_) {
        models.emplace(visual.entityId, visual.model.get());
    }
    for (const auto& instance : document_->selectedMeshInstancesLocal(entityId)) {
        const auto model = models.find(instance.entityId);
        if (model == models.end()) {
            return std::nullopt;
        }
        const auto& mesh = model->second->mesh;
        const auto& matrix = instance.worldFromModel;
        for (const auto index : mesh.indices) {
            const auto& point = mesh.vertices[index].position;
            const auto coordinate = matrix[axis] * point[0] + matrix[4 + axis] * point[1] +
                                    matrix[8 + axis] * point[2] + matrix[12 + axis];
            if (!std::isfinite(coordinate)) {
                return std::nullopt;
            }
            if (!bounds) {
                bounds = std::array{coordinate, coordinate};
            } else {
                (*bounds)[0] = std::min((*bounds)[0], coordinate);
                (*bounds)[1] = std::max((*bounds)[1], coordinate);
            }
        }
    }
    return kinetik::studio::scaleAnchor(bounds, document_->selectedScale()[static_cast<int>(axis)]);
}

bool Viewport::updateScalePreview(const QString& entityId, std::size_t axis, double factor, double anchor)
{
    if (factor == 1.0) {
        scalePreviewVisuals_.reset();
        refreshColliders();
        return true;
    }
    if (!document_) {
        return false;
    }
    const auto proposed = document_->previewScaleSelectedLocal(entityId, axis, factor, anchor);
    if (!proposed) {
        return false;
    }
    std::map<kinetik::core::Uuid, std::array<double, 16>> matrices;
    for (const auto& instance : document_->meshInstances(entityId, *proposed)) {
        matrices.emplace(instance.entityId, instance.worldFromModel);
    }
    auto visuals = sceneVisuals_;
    for (auto& visual : visuals) {
        const auto matrix = matrices.find(visual.entityId);
        if (matrix == matrices.end()) {
            return false;
        }
        visual.worldFromModel = matrix->second;
    }
    scalePreviewVisuals_ = std::move(visuals);
    refreshColliders(&*proposed);
    return true;
}

bool Viewport::updateTransform(const QPointF& pointer)
{
    auto& drag = *transformDrag_;
    const ScreenPoint point{pointer.x(), pointer.y()};
    std::optional<double> amount;
    if (const auto* ring = std::get_if<kinetik::studio::RotateHandle>(&drag.handle)) {
        amount = kinetik::studio::rotationDelta(*ring, drag.start, point);
    } else {
        const auto& handle = std::get<kinetik::studio::TranslateHandle>(drag.handle);
        if (transformTool_ == TransformTool::Scale) {
            if (const auto factor = kinetik::studio::scaleFactor(handle, drag.start, point)) {
                amount = *factor - 1.0;
            }
        } else {
            amount = kinetik::studio::translationDelta(handle, drag.start, point,
                gridSnap_ ? std::optional{1.0} : std::nullopt);
            constexpr auto limit = std::numeric_limits<float>::max();
            if (amount && (std::abs(*amount) > limit || std::abs(handle.start[handle.axis] + *amount) > limit)) {
                return false;
            }
        }
    }
    if (!amount) {
        return false;
    }
    if (*amount != drag.amount || (transformTool_ == TransformTool::Rotate && point != drag.current)) {
        if (transformTool_ == TransformTool::Scale &&
            !updateScalePreview(drag.entityId, drag.axis(), 1.0 + *amount, drag.scaleAnchor)) {
            return false;
        }
        drag.amount = *amount;
        drag.current = point;
        update();
    }
    return true;
}

bool Viewport::frameSelection()
{
    cancelTransform();
    awaitingSceneFit_ = false;
    endCameraDrag();
    if (preview_ || !selectionOrigin_) {
        return fitContent();
    }
    if (!camera_.frame({selectionOrigin_->x(), selectionOrigin_->y(), selectionOrigin_->z()})) {
        return false;
    }
    update();
    return true;
}

void Viewport::frameOpenedScene()
{
    awaitingSceneFit_ = false;
    if (!document_ || document_->url().isEmpty()) return;
    resetCamera();
    // Initial scene loading may resolve meshes after the colliders are visible.
    awaitingSceneFit_ = !visualsComplete_ || width() <= 0 || height() <= 0;
}

void Viewport::resetCamera()
{
    awaitingSceneFit_ = false;
    cancelTransform();
    endCameraDrag();
    camera_ = EditorCamera{};
    fitContent();
    update();
}

void Viewport::setPreview(std::shared_ptr<const kinetik::forge::CompiledGltfModel> model)
{
    if (preview_ == model || (playing_ && model)) {
        return;
    }
    cancelTransform();
    endCameraDrag();
    if (model && !preview_) {
        sceneCamera_ = camera_;
    }
    preview_ = std::move(model);
    if (preview_) {
        camera_ = EditorCamera{};
        static_cast<void>(camera_.orbit(120.0, 0.0));
        fitContent();
    } else if (sceneCamera_) {
        camera_ = *sceneCamera_;
        sceneCamera_.reset();
    }
    update();
}

void Viewport::setSceneVisuals(std::vector<SceneVisual> visuals, bool complete)
{
    if (transformTool_ == TransformTool::Scale) {
        cancelTransform();
    }
    sceneVisuals_ = std::move(visuals);
    ++sceneVisualsRevision_;
    visualsComplete_ = complete;
    refreshSimulationVisuals();
    if (awaitingSceneFit_ && complete && !preview_ && width() > 0 && height() > 0) {
        awaitingSceneFit_ = false;
        fitContent();
    }
    update();
}

bool Viewport::fitContent()
{
    if (width() <= 0 || height() <= 0) return false;
    using kinetik::rendering::SceneBounds;
    const auto boundsOf = [](const auto& mesh) {
        SceneBounds bounds;
        for (const auto index : mesh.indices) bounds.include(mesh.vertices[index].position);
        return bounds;
    };
    SceneBounds scene;
    if (preview_) {
        scene = boundsOf(preview_->mesh);
    } else {
        std::map<const kinetik::forge::CompiledGltfModel*, SceneBounds> models;
        for (const auto& visual : displayedVisuals()) {
            auto [it, added] = models.try_emplace(visual.model.get());
            if (added) it->second = boundsOf(visual.model->mesh);
            if (!scene.include(it->second, visual.worldFromModel)) return false;
        }
        for (const auto& collider : colliders_) {
            const auto& box = collider.box;
            const auto points = kinetik::rendering::DebugDraw::orientedCorners(
                box.center, box.halfExtents, box.rotation);
            if (!points) return false;
            for (const auto& point : *points) scene.include(point);
        }
    }
    const auto box = scene.box();
    if (!box || !camera_.frameBox(*box, width() / height())) {
        return false;
    }
    update();
    return true;
}

void Viewport::mousePressEvent(QMouseEvent* event)
{
    if (cameraButton_ != Qt::NoButton || transformDrag_) {
        event->ignore();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        if (beginTransform(event->position())) {
            setKeepMouseGrab(true);
            setCursor(QCursor{Qt::ClosedHandCursor});
            forceActiveFocus(Qt::MouseFocusReason);
            update();
            event->accept();
        } else if (const auto projection = clipFromWorld(); document_ && !preview_ && projection) {
            std::vector<kinetik::studio::ScenePickInstance> candidates;
            const auto& visuals = displayedVisuals();
            candidates.reserve(visuals.size());
            for (const auto& visual : visuals) {
                candidates.push_back({visual.model->mesh, visual.worldFromModel, visual.entityId});
            }
            const auto point = event->position();
            const auto entity = kinetik::studio::pickSceneMesh(candidates, *projection, width(), height(),
                                                               {point.x(), point.y()});
            document_->setSelectedId(entity ? QString::fromStdString(kinetik::core::uuidString(*entity)) : QString{});
            forceActiveFocus(Qt::MouseFocusReason);
            event->accept();
        } else {
            event->ignore();
        }
        return;
    }
    cameraButton_ = event->button();
    lastCameraPointer_ = event->position();
    setKeepMouseGrab(true);
    setCursor(QCursor{Qt::ClosedHandCursor});
    forceActiveFocus(Qt::MouseFocusReason);
    event->accept();
}

void Viewport::mouseMoveEvent(QMouseEvent* event)
{
    if (transformDrag_) {
        if (event->buttons().testFlag(Qt::LeftButton)) {
            updateTransform(event->position());
            event->accept();
        } else {
            cancelTransform();
            event->ignore();
        }
        return;
    }
    if (cameraButton_ == Qt::NoButton || !event->buttons().testFlag(cameraButton_)) {
        endCameraDrag();
        event->ignore();
        return;
    }
    const auto movement = event->position() - lastCameraPointer_;
    lastCameraPointer_ = event->position();
    const bool changed = cameraButton_ == Qt::RightButton
        ? camera_.orbit(movement.x(), movement.y()) : camera_.pan(movement.x(), movement.y(), height());
    if (changed) {
        awaitingSceneFit_ = false;
        update();
    }
    event->accept();
}

void Viewport::mouseReleaseEvent(QMouseEvent* event)
{
    if (transformDrag_ && event->button() == Qt::LeftButton) {
        const bool accepted = updateTransform(event->position());
        const auto completed = std::move(*transformDrag_);
        cancelTransform();
        if (accepted && document_ && !playing_ && completed.amount != 0.0) {
            // The document publishes an error message if the commit is rejected.
            switch (transformTool_) {
            case TransformTool::Move: {
                QVector3D delta;
                delta[static_cast<int>(completed.axis())] = static_cast<float>(completed.amount);
                static_cast<void>(document_->translateSelectedWorld(completed.entityId, delta));
                break;
            }
            case TransformTool::Rotate:
                static_cast<void>(document_->rotateSelectedLocal(completed.entityId, completed.axis(), completed.amount));
                break;
            case TransformTool::Scale:
                static_cast<void>(document_->scaleSelectedLocal(completed.entityId, completed.axis(),
                                                                1.0 + completed.amount, completed.scaleAnchor));
                break;
            }
        }
        event->accept();
        return;
    }
    if (event->button() != cameraButton_) {
        event->ignore();
        return;
    }
    endCameraDrag();
    event->accept();
}

void Viewport::mouseUngrabEvent()
{
    cancelTransform();
    endCameraDrag();
}

void Viewport::endCameraDrag()
{
    if (cameraButton_ != Qt::NoButton) {
        cameraButton_ = Qt::NoButton;
        unsetCursor();
        setKeepMouseGrab(false);
    }
}

void Viewport::wheelEvent(QWheelEvent* event)
{
    if (transformDrag_) {
        event->accept();
        return;
    }
    const double steps = event->pixelDelta().isNull() ? event->angleDelta().y() / 120.0 : event->pixelDelta().y() / 40.0;
    if (steps == 0.0) {
        event->ignore();
        return;
    }
    if (camera_.zoom(steps)) {
        awaitingSceneFit_ = false;
        update();
    }
    event->accept();
}

void Viewport::geometryChange(const QRectF& geometry, const QRectF& previous)
{
    QQuickItem::geometryChange(geometry, previous);
    if (geometry.size() != previous.size()) {
        cancelTransform();
        if (awaitingSceneFit_ && !preview_ && width() > 0 && height() > 0) {
            awaitingSceneFit_ = !visualsComplete_;
            fitContent();
        }
    }
}

QSGNode* Viewport::updatePaintNode(QSGNode* previous, UpdatePaintNodeData*)
{
    if (width() <= 0 || height() <= 0) {
        delete previous;
        return nullptr;
    }
    try {
        std::unique_ptr<TextureNode> created;
        auto* node = static_cast<TextureNode*>(previous);
        if (!node) {
            created = std::make_unique<TextureNode>(*window(), kinetik::rendering::defaultTriangleResourceDirectory());
            created->reportError = [owner = window(), viewport = QPointer<Viewport>{this}](QString error) {
                QMetaObject::invokeMethod(owner, [viewport, error = std::move(error)] {
                    if (viewport && viewport->renderError_ != error) {
                        viewport->renderError_ = error;
                        emit viewport->renderErrorChanged();
                    }
                }, Qt::QueuedConnection);
            };
            node = created.get();
        }
        const auto pixels = (size() * window()->effectiveDevicePixelRatio()).toSize();
        node->resize(pixels.expandedTo({1, 1}));
        node->beginSync();
        node->setPreview(preview_);
        node->setLighting(node->hasPreview() ? kinetik::world::Lighting{} : lighting_);
        node->setThumbnail(this, thumbnailTicket_, thumbnailModel_, thumbnailFinish_);
        node->setSceneVisuals(sceneVisualsRevision_, sceneVisuals_, displayedVisuals());
        if (node->previewUploadFailed()) node->setPreview(preview_);
        node->setRect(boundingRect());
        auto handles = transformDrag_ ? transformDrag_->originalHandles : translationHandles();
        const auto rings = rotationHandles();
        std::optional<std::size_t> activeAxis;
        std::optional<WorldPoint> spoke;
        std::optional<double> activeScaleRadius;
        if (transformDrag_) {
            activeAxis = transformDrag_->axis();
            const auto amount = transformDrag_->amount;
            if (transformTool_ == TransformTool::Move) {
                // Preserve the geometry held by the pointer while its world depth changes.
                for (auto& handle : handles) {
                    if (handle) {
                        handle->start[*activeAxis] += amount;
                        handle->end[*activeAxis] += amount;
                    }
                }
            } else if (transformTool_ == TransformTool::Scale) {
                auto& handle = *handles[*activeAxis];
                activeScaleRadius = kinetik::studio::scaleHandleRadius(handle);
                for (std::size_t i = 0; i < handle.end.size(); ++i) {
                    handle.end[i] += (handle.end[i] - handle.start[i]) * amount;
                }
            } else {
                spoke = kinetik::studio::rotationPoint(std::get<kinetik::studio::RotateHandle>(transformDrag_->handle),
                                                      transformDrag_->current);
            }
        }
        const auto colliders = !preview_ && (debugDraw_ || playing_)
            ? std::span<const SceneCollider>{colliders_} : std::span<const SceneCollider>{};
        if (!node->previewUploadFailed() && !node->sceneUploadFailed()) {
            node->setGuides(debugDraw_, colliders, debrisPoses_, displayedSelection(), transformTool_, handles, rings,
                            activeAxis, spoke, activeScaleRadius);
        }
        if (!node->previewUploadFailed()) {
            node->setCamera(camera_);
        }
        return created ? created.release() : previous;
    } catch (const std::exception& error) {
        reportFailure(error);
        return previous;
    }
}
