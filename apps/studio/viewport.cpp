#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/timings.hpp>
#include <kinetik/forge/gltf_mesh.hpp>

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
#include <memory>
#include <numeric>
#include <optional>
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
          renderer_{adapter_, device_, colorFormat, sampleLayout, resourceDirectory},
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
    void setPreview(const std::shared_ptr<const kinetik::forge::GltfModel>& preview)
    {
        if (preview_ == preview) {
            return;
        }
        if (preview_) {
            device_.waitIdle();
        }
        if (preview) {
            renderer_.setSolidMesh(&preview->mesh, preview->materialColors);
            qInfo("asset_preview_uploaded vertices=%zu indices=%zu", preview->mesh.vertices.size(),
                  preview->mesh.indices.size());
        } else {
            renderer_.setSolidMesh(nullptr, {});
        }
        preview_ = preview;
    }

    void setSceneVisuals(std::span<const Viewport::SceneVisual> visuals)
    {
        std::unordered_map<const kinetik::forge::GltfModel*, std::size_t> meshIndices;
        std::vector<std::shared_ptr<const kinetik::forge::GltfModel>> models;
        std::vector<kinetik::rendering::SolidMeshInstance> instances;
        instances.reserve(visuals.size());
        for (const auto& visual : visuals) {
            const auto [slot, inserted] = meshIndices.try_emplace(visual.model.get(), models.size());
            if (inserted) {
                models.push_back(visual.model);
            }
            instances.push_back({slot->second, visual.worldFromModel});
        }
        if (sceneMeshes_ != models) {
            std::vector<kinetik::rendering::SolidMeshSource> sources;
            sources.reserve(models.size());
            for (const auto& model : models) {
                sources.push_back({&model->mesh, model->materialColors});
            }
            if (!sceneMeshes_.empty()) {
                device_.waitIdle();
            }
            renderer_.setSolidScene(sources);
            sceneMeshes_ = std::move(models);
            if (!sceneMeshes_.empty()) {
                qInfo("scene_meshes_uploaded meshes=%zu instances=%zu", sceneMeshes_.size(), instances.size());
            }
        }
        sceneInstances_ = std::move(instances);
    }
    void setGuides(bool enabled, const std::optional<QVector3D>& selection, TransformTool tool,
                   const Viewport::TranslateHandles& handles, const Viewport::RotateHandles& rings,
                   std::optional<std::size_t> activeAxis, const std::optional<WorldPoint>& spoke)
    {
        guides_.clear();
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
                const auto& start = handle->start;
                const auto& end = handle->end;
                const auto radius = static_cast<float>(std::max(0.02, 0.065 * std::hypot(
                    end[0] - start[0], end[1] - start[1], end[2] - start[2])));
                const std::array low{static_cast<float>(end[0]) - radius, static_cast<float>(end[1]) - radius,
                                     static_cast<float>(end[2]) - radius};
                const std::array high{static_cast<float>(end[0]) + radius, static_cast<float>(end[1]) + radius,
                                      static_cast<float>(end[2]) + radius};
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

    void render() noexcept
    {
        try {
#ifdef TRACY_ENABLE
            ZoneScopedN("Studio offscreen record");
#endif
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
            renderer_.record(commandBuffer, *target_->framebuffer.handle, extent_, camera_.viewProjection(aspect),
                             guides_.vertices(), sceneInstances_);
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
    std::shared_ptr<const kinetik::forge::GltfModel> preview_;
    std::vector<std::shared_ptr<const kinetik::forge::GltfModel>> sceneMeshes_;
    std::vector<kinetik::rendering::SolidMeshInstance> sceneInstances_;
    QMetaObject::Connection connection_;
    QMetaObject::Connection finishConnection_;
};

} // namespace

Viewport::Viewport(QQuickItem* parent) : QQuickItem{parent}
{
    setFlag(ItemHasContents);
    setAcceptedMouseButtons(Qt::LeftButton | Qt::RightButton | Qt::MiddleButton);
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
    if (document_) {
        connect(document_, &StudioDocument::selectionChanged, this, &Viewport::refreshSelection);
        connect(document_, &QObject::destroyed, this, [this] {
            refreshSelection();
            emit documentChanged();
        });
    }
    refreshSelection();
    emit documentChanged();
}

void Viewport::refreshSelection()
{
    cancelTransform();
    selectionOrigin_ = document_ ? document_->selectedWorldPosition() : std::nullopt;
    translationAvailable_ = selectionOrigin_ && document_->canTranslateSelection();
    localAxes_ = selectionOrigin_ ? document_->selectedLocalAxes() : std::nullopt;
    update();
}

std::optional<QVector3D> Viewport::displayedSelection() const
{
    if (preview_) {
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
    unsetCursor();
    setKeepMouseGrab(false);
    update();
    return true;
}

bool Viewport::beginTransform(const QPointF& pointer)
{
    const ScreenPoint point{pointer.x(), pointer.y()};
    if (transformTool_ == TransformTool::Rotate) {
        const auto ring = kinetik::studio::pickRotationHandle(rotationHandles(), point);
        if (!ring) {
            return false;
        }
        transformDrag_ = TransformDrag{*ring, {}, point, point, document_->selectedId()};
    } else {
        const auto handles = translationHandles();
        const auto handle = kinetik::studio::pickTranslationHandle(handles, point);
        if (!handle) {
            return false;
        }
        transformDrag_ = TransformDrag{*handle, handles, point, point, document_->selectedId()};
    }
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
        drag.amount = *amount;
        drag.current = point;
        update();
    }
    return true;
}

bool Viewport::frameSelection()
{
    cancelTransform();
    if (preview_) {
        endCameraDrag();
        return framePreview();
    }
    if (!selectionOrigin_ || !camera_.frame({selectionOrigin_->x(), selectionOrigin_->y(), selectionOrigin_->z()})) {
        return false;
    }
    endCameraDrag();
    update();
    return true;
}

void Viewport::resetCamera()
{
    cancelTransform();
    endCameraDrag();
    camera_ = EditorCamera{};
    if (preview_) {
        framePreview();
    }
    update();
}

void Viewport::setPreview(std::shared_ptr<const kinetik::forge::GltfModel> model)
{
    if (preview_ == model) {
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
        framePreview();
    } else if (sceneCamera_) {
        camera_ = *sceneCamera_;
        sceneCamera_.reset();
    }
    update();
}

void Viewport::setSceneVisuals(std::vector<SceneVisual> visuals)
{
    sceneVisuals_ = std::move(visuals);
    update();
}

bool Viewport::framePreview()
{
    const auto& vertices = preview_->mesh.vertices;
    if (vertices.empty() || width() <= 0.0 || height() <= 0.0) {
        return false;
    }
    auto low = vertices.front().position;
    auto high = low;
    for (const auto& vertex : vertices) {
        for (std::size_t axis = 0; axis < low.size(); ++axis) {
            low[axis] = std::min(low[axis], vertex.position[axis]);
            high[axis] = std::max(high[axis], vertex.position[axis]);
        }
    }
    std::array<float, 3> centre{};
    std::array<double, 3> halfSize{};
    for (std::size_t axis = 0; axis < centre.size(); ++axis) {
        centre[axis] = std::midpoint(low[axis], high[axis]);
        halfSize[axis] = (static_cast<double>(high[axis]) - low[axis]) / 2.0;
    }
    const auto radius = std::hypot(halfSize[0], halfSize[1], halfSize[2]);
    if (!camera_.frameSphere(centre, radius, width() / height())) {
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
        if (accepted && document_ && completed.amount != 0.0) {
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
                static_cast<void>(document_->scaleSelectedLocal(completed.entityId, completed.axis(), 1.0 + completed.amount));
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
        update();
    }
    event->accept();
}

void Viewport::geometryChange(const QRectF& geometry, const QRectF& previous)
{
    QQuickItem::geometryChange(geometry, previous);
    if (geometry.size() != previous.size()) {
        cancelTransform();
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
            node = created.get();
        }
        const auto pixels = (size() * window()->effectiveDevicePixelRatio()).toSize();
        node->resize(pixels.expandedTo({1, 1}));
        node->setPreview(preview_);
        node->setSceneVisuals(sceneVisuals_);
        node->setRect(boundingRect());
        auto handles = transformDrag_ ? transformDrag_->originalHandles : translationHandles();
        const auto rings = rotationHandles();
        std::optional<std::size_t> activeAxis;
        std::optional<WorldPoint> spoke;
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
                for (std::size_t i = 0; i < handle.end.size(); ++i) {
                    handle.end[i] += (handle.end[i] - handle.start[i]) * amount;
                }
            } else {
                spoke = kinetik::studio::rotationPoint(std::get<kinetik::studio::RotateHandle>(transformDrag_->handle),
                                                      transformDrag_->current);
            }
        }
        node->setGuides(debugDraw_, displayedSelection(), transformTool_, handles, rings, activeAxis, spoke);
        node->setCamera(camera_);
        return created ? created.release() : previous;
    } catch (const std::exception& error) {
        reportFailure(error);
        return previous;
    }
}
