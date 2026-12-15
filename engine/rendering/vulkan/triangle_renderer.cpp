#include <kinetik/rendering/camera.hpp>
#include <kinetik/rendering/frustum.hpp>
#include <kinetik/rendering/color_texture.hpp>
#include <kinetik/rendering/surface_material.hpp>
#include <kinetik/rendering/sun.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/visual_material.hpp>
#include <kinetik/serialization/mesh.hpp>

#include "debug_line_pass.hpp"
#include "host_buffer.hpp"
#include "shader_module.hpp"
#include "shadow_pass.hpp"
#include "render_graph.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numeric>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace kinetik::rendering {
namespace {

using Float4 = std::array<float, 4>;

using Vertex = serialization::MeshVertex;
using serialization::AlphaMode;
static_assert(offsetof(Vertex, position) == 0 && offsetof(Vertex, texcoord) == 12 &&
              offsetof(Vertex, normal) == 20 && offsetof(Vertex, tangent) == 32 && sizeof(Vertex) == 48);

struct TrianglePushConstants {
    std::array<float, 16> projection;
    Float4 translation;
    Float4 baseColor;
    Float4 lightDirectionAndAmbient;
};
static_assert(offsetof(TrianglePushConstants, projection) == 0);
static_assert(offsetof(TrianglePushConstants, translation) == 64);
static_assert(offsetof(TrianglePushConstants, baseColor) == 80);
static_assert(offsetof(TrianglePushConstants, lightDirectionAndAmbient) == 96);
static_assert(sizeof(TrianglePushConstants) == 112);

struct SolidTransform {
    std::array<float, 16> clipFromModel;
    std::array<Float4, 3> normalFromModel;
    std::array<float, 16> lightFromModel;
    Float4 albedoTint;
};
static_assert(offsetof(SolidTransform, clipFromModel) == 0);
static_assert(offsetof(SolidTransform, normalFromModel) == 64);
static_assert(offsetof(SolidTransform, lightFromModel) == detail::ShadowPass::lightMatrixOffset);
static_assert(offsetof(SolidTransform, albedoTint) == 176);
static_assert(sizeof(SolidTransform) == detail::ShadowPass::instanceStride);
constexpr std::uint32_t pageCapacity = 512;

struct MaterialConstants {
    Float4 baseColor;
    Float4 emissiveMetallic;
    Float4 roughnessNormal;
    Float4 occlusion;
};
static_assert(offsetof(MaterialConstants, baseColor) == 0);
static_assert(offsetof(MaterialConstants, emissiveMetallic) == 16);
static_assert(offsetof(MaterialConstants, roughnessNormal) == 32);
static_assert(offsetof(MaterialConstants, occlusion) == 48);
static_assert(sizeof(MaterialConstants) == 64);

constexpr std::array<double, 16> identity{
    1.0, 0.0, 0.0, 0.0,
    0.0, 1.0, 0.0, 0.0,
    0.0, 0.0, 1.0, 0.0,
    0.0, 0.0, 0.0, 1.0,
};
using detail::depthFormat;
using detail::hdrFormat;
constexpr auto inputType = vk::DescriptorType::eInputAttachment;
constexpr auto shaderStages = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment;
constexpr Float4 lightDirectionAndAmbient{0.6f, 0.0f, 0.8f, 0.2f};
constexpr std::uint32_t materialTextureCount = std::tuple_size_v<decltype(serialization::MeshMaterial{}.textures)>;
static_assert(materialTextureCount == 5);
constexpr auto imageType = vk::DescriptorType::eSampledImage;
constexpr auto samplerType = vk::DescriptorType::eSampler;
constexpr auto uniformType = vk::DescriptorType::eUniformBuffer;
constexpr auto fragmentStage = vk::ShaderStageFlagBits::eFragment;
constexpr vk::PushConstantRange pushConstants{shaderStages, 0, sizeof(TrianglePushConstants)};
struct SceneLight {
    Float4 towardCamera;
    Float4 sun;
};
static_assert(offsetof(SceneLight, sun) == 16 && sizeof(SceneLight) == 32);
constexpr vk::PushConstantRange solidPushConstants{fragmentStage, 0, sizeof(SceneLight)};
constexpr vk::PushConstantRange toneConstants{fragmentStage, 0, sizeof(Float4)};
constexpr auto colorUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransientAttachment;
constexpr auto depthUsage = vk::ImageUsageFlagBits::eDepthStencilAttachment | vk::ImageUsageFlagBits::eTransientAttachment;

SolidTransform solidTransform(const std::array<float, 16>& clipFromWorld,
                              const std::array<float, 16>& lightFromWorld,
                              const std::array<double, 16>& worldFromModel,
                              const Float4& albedoTint = {})
{
    if (!std::ranges::all_of(worldFromModel, [](double value) { return std::isfinite(value); }) ||
        worldFromModel[3] != 0.0 || worldFromModel[7] != 0.0 || worldFromModel[11] != 0.0 ||
        worldFromModel[15] != 1.0) {
        throw std::invalid_argument{"Solid mesh instance requires a finite affine transform"};
    }
    if (!std::ranges::all_of(albedoTint, [](float channel) { return channel >= 0.0f && channel <= 1.0f; })) {
        throw std::invalid_argument{"Solid mesh instance requires a finite albedo tint in [0, 1]"};
    }

    SolidTransform result{};
    result.albedoTint = albedoTint;
    for (std::size_t column = 0; column < 4; ++column) {
        for (std::size_t row = 0; row < 4; ++row) {
            double value = 0.0;
            double light = 0.0;
            for (std::size_t k = 0; k < 4; ++k) {
                value += clipFromWorld[k * 4 + row] * worldFromModel[column * 4 + k];
                light += lightFromWorld[k * 4 + row] * worldFromModel[column * 4 + k];
            }
            if (!std::isfinite(value) || !std::isfinite(light) ||
                std::max(std::abs(value), std::abs(light)) > std::numeric_limits<float>::max()) {
                throw std::invalid_argument{"Solid mesh instance clip transform is outside the float range"};
            }
            result.clipFromModel[column * 4 + row] = static_cast<float>(value);
            result.lightFromModel[column * 4 + row] = static_cast<float>(light);
        }
    }

    using Vector = std::array<double, 3>;
    std::array<Vector, 3> axes{};
    double maxAxis = 0.0;
    for (std::size_t column = 0; column < axes.size(); ++column) {
        for (std::size_t row = 0; row < axes[column].size(); ++row) {
            const auto value = worldFromModel[column * 4 + row];
            axes[column][row] = value;
            maxAxis = std::max(maxAxis, std::abs(value));
        }
    }
    if (maxAxis == 0.0) {
        return result;
    }
    for (auto& axis : axes) {
        for (auto& value : axis) {
            value /= maxAxis;
        }
    }
    const auto cross = [](const Vector& a, const Vector& b) {
        return Vector{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    // Inverse-transpose = cofactor / determinant. Normalizing in the shader
    // cancels all uniform scales except the determinant sign. For rank two,
    // keep the cofactor so surviving faces still have meaningful normals.
    const std::array cofactors{cross(axes[1], axes[2]), cross(axes[2], axes[0]), cross(axes[0], axes[1])};
    const auto& [x, y, z] = axes[0];
    const auto& [nx, ny, nz] = cofactors[0];
    const auto sign = x * nx + y * ny + z * nz < 0.0 ? -1.0 : 1.0;
    double maxCofactor = 0.0;
    for (const auto& column : cofactors) {
        for (const auto value : column) {
            maxCofactor = std::max(maxCofactor, std::abs(value));
        }
    }
    if (maxCofactor > 0.0) {
        for (std::size_t column = 0; column < cofactors.size(); ++column) {
            for (std::size_t row = 0; row < cofactors[column].size(); ++row) {
                result.normalFromModel[column][row] = static_cast<float>(sign * (cofactors[column][row] / maxCofactor));
            }
        }
    }
    return result;
}

void requireMultisampling(vk::PhysicalDevice adapter, vk::Format format, vk::ImageUsageFlags usage,
                          vk::SampleCountFlagBits samples, const char* attachment)
{
    vk::ImageFormatProperties properties{};
    const auto result = adapter.getImageFormatProperties(format, vk::ImageType::e2D, vk::ImageTiling::eOptimal,
                                                          usage, {}, &properties);
    if (result != vk::Result::eSuccess) {
        throw std::runtime_error{std::string{"Cannot query Vulkan "} + attachment + " attachment " +
                                 vk::to_string(format) + ": " + vk::to_string(result)};
    }
    if (!(properties.sampleCounts & samples)) {
        throw std::runtime_error{std::string{attachment} + " attachment " + vk::to_string(format) +
                                 " does not support 4x MSAA"};
    }
}

serialization::Mesh loadDemoMesh(const std::filesystem::path& resourceDirectory)
{
    std::ifstream file{resourceDirectory / "triangle.kmesh", std::ios::binary};
    if (!file) {
        throw std::runtime_error{"Cannot open triangle.kmesh in the resource directory"};
    }
    return serialization::readMesh(file);
}

vk::UniquePipeline createTonePipeline(PipelineCache& cache, vk::RenderPass pass, vk::PipelineLayout layout,
                                      const std::filesystem::path& resources)
{
    const auto device = cache.device();
    const auto vertex = detail::loadShader(device, resources, "tonemap.vs.spv");
    const auto fragment = detail::loadShader(device, resources, "tonemap.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *vertex, "VSMain"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *fragment, "PSMain"}};
    const vk::PipelineVertexInputStateCreateInfo input{};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{{}, vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{{}, 1, nullptr, 1, nullptr};
    vk::PipelineRasterizationStateCreateInfo raster{};
    raster.lineWidth = 1.0f;
    const vk::PipelineMultisampleStateCreateInfo samples{};
    vk::PipelineColorBlendAttachmentState output{};
    output.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                            vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA;
    const vk::PipelineColorBlendStateCreateInfo blend{{}, false, vk::LogicOp::eCopy, output};
    const std::array states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{{}, states};
    return cache.create({{}, stages, &input, &assembly, nullptr, &viewport, &raster,
        &samples, nullptr, &blend, &dynamic, layout, pass, 1});
}

enum class MeshPass { demo, solid, blend };

vk::UniquePipeline createMeshPipeline(PipelineCache& cache, vk::RenderPass renderPass, vk::PipelineLayout layout,
                                      vk::SampleCountFlagBits sampleCount,
                                      const std::filesystem::path& resourceDirectory, MeshPass pass)
{
    const bool textured = pass == MeshPass::demo;
    const bool transparent = pass == MeshPass::blend;
    const auto device = cache.device();
    const auto vertex = detail::loadShader(device, resourceDirectory,
                                          textured ? "triangle-lit.vs.spv" : "triangle-solid.vs.spv");
    const auto fragment = detail::loadShader(device, resourceDirectory,
                                            textured ? "triangle-lit.ps.spv" : "triangle-solid.ps.spv");
    const std::array stages{
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eVertex, *vertex, textured ? "VSMain" : "VSSolid"},
        vk::PipelineShaderStageCreateInfo{{}, vk::ShaderStageFlagBits::eFragment, *fragment, textured ? "PSMain" : "PSSolid"}};
    const std::array bindings{
        vk::VertexInputBindingDescription{0, sizeof(Vertex), vk::VertexInputRate::eVertex},
        vk::VertexInputBindingDescription{1, sizeof(SolidTransform), vk::VertexInputRate::eInstance}};
    std::array<vk::VertexInputAttributeDescription, 16> attributes{
        vk::VertexInputAttributeDescription{0, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, position)},
        vk::VertexInputAttributeDescription{2, 0, vk::Format::eR32G32B32Sfloat, offsetof(Vertex, normal)},
        vk::VertexInputAttributeDescription{1, 0, vk::Format::eR32G32Sfloat, offsetof(Vertex, texcoord)},
        vk::VertexInputAttributeDescription{3, 0, vk::Format::eR32G32B32A32Sfloat, offsetof(Vertex, tangent)}};
    for (std::uint32_t i = 0; i < sizeof(SolidTransform) / sizeof(Float4); ++i) {
        attributes[4 + i] = vk::VertexInputAttributeDescription{
            4 + i, 1, vk::Format::eR32G32B32A32Sfloat, static_cast<std::uint32_t>(i * sizeof(Float4))};
    }
    const auto inputBindings = std::span{bindings}.first(textured ? 1 : bindings.size());
    const auto inputAttributes = std::span{attributes}.first(textured ? 3 : attributes.size());
    const vk::PipelineVertexInputStateCreateInfo vertexInput{{}, inputBindings, inputAttributes};
    const vk::PipelineInputAssemblyStateCreateInfo assembly{{}, vk::PrimitiveTopology::eTriangleList};
    const vk::PipelineViewportStateCreateInfo viewport{{}, 1, nullptr, 1, nullptr};
    const vk::PipelineRasterizationStateCreateInfo rasterization{
        {}, false, false, vk::PolygonMode::eFill, vk::CullModeFlagBits::eNone,
        vk::FrontFace::eCounterClockwise, false, 0.0f, 0.0f, 0.0f, 1.0f};
    const vk::PipelineMultisampleStateCreateInfo samples{{}, sampleCount};
    const vk::PipelineDepthStencilStateCreateInfo depth{{}, true, !transparent, vk::CompareOp::eLess};
    vk::PipelineColorBlendAttachmentState blendAttachment{};
    // The scene is composited over an opaque background. Keep its cleared alpha
    // for Qt even if an OPAQUE glTF supplies zero alpha in its base texture.
    blendAttachment.colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                     vk::ColorComponentFlagBits::eB;
    if (transparent) {
        blendAttachment.blendEnable = true;
        blendAttachment.srcColorBlendFactor = vk::BlendFactor::eSrcAlpha;
        blendAttachment.dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha;
        blendAttachment.colorBlendOp = vk::BlendOp::eAdd;
    }
    const vk::PipelineColorBlendStateCreateInfo blend{{}, false, vk::LogicOp::eCopy, blendAttachment};
    const std::array states{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    const vk::PipelineDynamicStateCreateInfo dynamic{{}, states};

    return cache.create({{}, stages, &vertexInput, &assembly, nullptr, &viewport, &rasterization,
             &samples, &depth, &blend, &dynamic, layout, renderPass});
}

} // namespace

struct detail::TriangleGeometry {
    TriangleGeometry(vk::PhysicalDevice adapter, vk::Device device, const serialization::Mesh& mesh,
                     SceneMemoryBudget* budget = nullptr)
        // Host-coherent writes finish before the first submission that uses either buffer.
        : vertices{adapter, device, vk::BufferUsageFlagBits::eVertexBuffer,
                   mesh.vertices.data(), mesh.vertices.size() * sizeof(Vertex), budget},
          indices{adapter, device, vk::BufferUsageFlagBits::eIndexBuffer,
                  mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t), budget},
          primitives{mesh.primitives}
    {
    }

    void bind(vk::CommandBuffer commands) const
    {
        commands.bindVertexBuffers(0, *vertices.buffer, vk::DeviceSize{0});
        commands.bindIndexBuffer(*indices.buffer, 0, vk::IndexType::eUint32);
    }

    HostBuffer vertices;
    HostBuffer indices;
    std::vector<serialization::MeshPrimitive> primitives;
};

struct detail::SolidMaterials {
    std::vector<std::shared_ptr<ColorTexture>> textures;
    std::unique_ptr<HostBuffer> uniformBuffer;
    vk::UniqueDescriptorPool pool;
    std::vector<vk::DescriptorSet> sets;
};

struct detail::SolidMesh {
    struct BlendedPrimitive {
        std::size_t index;
        std::array<double, 3> centre;
    };

    SolidMesh(vk::PhysicalDevice adapter, vk::Device device, const serialization::Mesh& mesh,
              std::span<const serialization::MeshMaterial> sourceMaterials, SceneMemoryBudget& budget)
        : geometry{adapter, device, mesh, &budget},
          bounds{mesh.vertices[mesh.indices.front()].position, mesh.vertices[mesh.indices.front()].position}
    {
        for (const auto& material : sourceMaterials) {
            modes.push_back(material.alphaMode);
        }
        for (std::size_t i = 0; i < mesh.primitives.size(); ++i) {
            const auto& primitive = mesh.primitives[i];
            const auto mode = alphaMode(primitive);
            hasAlpha |= mode != AlphaMode::opaque;
            if (mode == AlphaMode::blend) {
                const auto& start = mesh.vertices[mesh.indices[primitive.firstIndex]].position;
                MeshBounds box{start, start};
                for (auto index : std::span{mesh.indices}.subspan(primitive.firstIndex, primitive.indexCount)) {
                    box.include(mesh.vertices[index].position);
                }
                BlendedPrimitive entry{i, {}};
                for (int axis = 0; axis < 3; ++axis) {
                    entry.centre[axis] = std::midpoint(box.minimum[axis], box.maximum[axis]);
                }
                blended.push_back(entry);
            }
            const auto& counts = primitive.lodIndexCounts;
            maxLevel = std::max(maxLevel, static_cast<unsigned>(std::ranges::count_if(
                counts, [](auto count) { return count != 0; })));
        }
        for (auto index : mesh.indices) {
            bounds.include(mesh.vertices[index].position);
        }
    }

    [[nodiscard]] AlphaMode alphaMode(const serialization::MeshPrimitive& primitive) const noexcept
    {
        return primitive.materialSlot == serialization::noMeshMaterial
            ? AlphaMode::opaque : modes[primitive.materialSlot];
    }

    TriangleGeometry geometry;
    MeshBounds bounds;
    unsigned maxLevel{};
    bool hasAlpha{};
    std::vector<AlphaMode> modes;
    std::vector<BlendedPrimitive> blended;
    SolidMaterials materials;
};

std::filesystem::path defaultTriangleResourceDirectory()
{
    return KINETIK_TRIANGLE_RESOURCES;
}

std::span<const DebugVertex> triangleSceneDebugVertices()
{
    static const DebugDraw guides = [] {
        DebugDraw batch;
        const auto addLine = [&](std::array<float, 3> start, std::array<float, 3> end, const Float4& color) {
            if (!batch.line(start, end, color)) {
                throw std::logic_error{"Invalid triangle scene guide"};
            }
        };
        constexpr Float4 grid{0.073f, 0.105f, 0.15f, 1.0f};
        for (int rear = 2; rear <= 6; ++rear) {
            const auto z = -static_cast<float>(rear);
            addLine({-3.0f, -0.66f, z}, {3.0f, -0.66f, z}, grid);
        }
        for (int column = -3; column <= 3; ++column) {
            const auto x = static_cast<float>(column);
            addLine({x, -0.66f, -1.0f}, {x, -0.66f, -6.0f}, grid);
        }
        addLine({-1.1f, -0.17f, -2.0f}, {1.1f, -0.17f, -2.0f}, {1.0f, 0.04f, 0.02f, 1.0f});
        addLine({0.0f, -0.66f, -2.0f}, {0.0f, 0.5f, -2.0f}, {0.06f, 1.0f, 0.32f, 1.0f});
        addLine({0.0f, -0.17f, -3.7f}, {0.0f, -0.17f, -1.2f}, {0.08f, 0.38f, 1.0f, 1.0f});
        return batch;
    }();
    return guides.vertices();
}

TriangleMaterials::TriangleMaterials(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                                     std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory)
{
    const auto nearMaterial = readVisualMaterial(resourceDirectory / "triangle-near.kmat");
    const auto farMaterial = readVisualMaterial(resourceDirectory / "triangle-far.kmat");
    const auto upload = [&](const VisualMaterial& material) {
        const auto file = resolveMaterialAlbedo(resourceDirectory, material);
        return std::make_unique<ColorTexture>(adapter, device, queue, queueFamily, file);
    };
    colors_ = {nearMaterial.baseColorLinear, farMaterial.baseColorLinear};
    nearAlbedo_ = upload(nearMaterial);
    if (nearMaterial.albedoTexture != farMaterial.albedoTexture) {
        farAlbedo_ = upload(farMaterial);
    }
}

TriangleMaterials::~TriangleMaterials() = default;

vk::UniqueDeviceMemory allocateImageMemory(vk::PhysicalDevice adapter, vk::Device device, vk::Image image)
{
    return detail::allocateMemory(adapter, device, device.getImageMemoryRequirements(image),
                                  vk::MemoryPropertyFlagBits::eDeviceLocal);
}

TriangleFramebuffer& TriangleFramebuffer::operator=(TriangleFramebuffer&& other) noexcept
{
    if (this != &other) {
        // Release the old framebuffer before its attachments, even on replacement.
        const TriangleFramebuffer previous{std::move(*this)};
        color_ = std::move(other.color_);
        depth_ = std::move(other.depth_);
        resolved_ = std::move(other.resolved_);
        pool_ = std::move(other.pool_);
        scene_ = std::exchange(other.scene_, nullptr);
        handle = std::move(other.handle);
    }
    return *this;
}

TriangleRenderer::TriangleRenderer(vk::PhysicalDevice adapter, PipelineCache& cache, vk::Queue queue,
                                   std::uint32_t queueFamily,
                                   vk::Format colorFormat, FrameOutput output,
                                   const std::filesystem::path& resourceDirectory, const TriangleMaterials* materials,
                                   Quality quality, std::optional<vk::DeviceSize> sceneByteLimit)
    : cache_{cache}, adapter_{adapter}, device_{cache.device()}, queue_{queue}, queueFamily_{queueFamily}, materials_{materials},
      quality_{qualitySettings(quality)},
      sceneByteLimit_{sceneByteLimit.value_or((quality == Quality::low ? 2ull : quality == Quality::medium ? 4ull : 6ull) << 30)},
      sceneAllocationLimit_{adapter.getProperties().limits.maxMemoryAllocationCount / 2},
      resourceDirectory_{resourceDirectory}
{
    const auto device = cache.device();
    requireMultisampling(adapter, hdrFormat, colorUsage, samples_, "HDR color");
    requireMultisampling(adapter, depthFormat, depthUsage, samples_, "depth");
    renderPass_ = detail::sceneGraph(colorFormat, samples_, output).create(device);
    const vk::DescriptorSetLayoutBinding sceneBinding{0, inputType, 1, fragmentStage};
    sceneLayout_ = device.createDescriptorSetLayoutUnique({{}, sceneBinding});
    toneLayout_ = device.createPipelineLayoutUnique({{}, *sceneLayout_, toneConstants});
    tonePipeline_ = createTonePipeline(cache, *renderPass_, *toneLayout_, resourceDirectory);
    using detail::ColorPass;
    debugLines_ = std::make_unique<ColorPass>(adapter, cache, *renderPass_, samples_, resourceDirectory, ColorPass::Mode::guides);
    effects_ = std::make_unique<ColorPass>(adapter, cache, *renderPass_, samples_, resourceDirectory, ColorPass::Mode::effects);
    if (!materials_) {
        return;
    }
    geometry_ = std::make_unique<detail::TriangleGeometry>(adapter, device, loadDemoMesh(resourceDirectory));

    const std::array materialBindings{vk::DescriptorSetLayoutBinding{0, imageType, 1, fragmentStage},
                                      vk::DescriptorSetLayoutBinding{1, samplerType, 1, fragmentStage}};
    materialLayout_ = device.createDescriptorSetLayoutUnique({{}, materialBindings});
    const std::array layouts{*materialLayout_, *materialLayout_};
    constexpr auto materialCount = static_cast<std::uint32_t>(layouts.size());
    const std::array materialSizes{vk::DescriptorPoolSize{imageType, materialCount},
                                   vk::DescriptorPoolSize{samplerType, materialCount}};
    materialPool_ = device.createDescriptorPoolUnique({{}, materialCount, materialSizes});
    const auto sets = device.allocateDescriptorSets({*materialPool_, layouts});
    const std::array albedos{materials_->nearAlbedo_.get(),
        materials_->farAlbedo_ ? materials_->farAlbedo_.get() : materials_->nearAlbedo_.get()};
    for (std::size_t i = 0; i < materialSets_.size(); ++i) {
        materialSets_[i] = sets[i];
        const vk::DescriptorImageInfo image{{}, albedos[i]->view(), vk::ImageLayout::eShaderReadOnlyOptimal};
        const vk::DescriptorImageInfo sampler{albedos[i]->sampler()};
        const std::array writes{vk::WriteDescriptorSet{sets[i], 0, 0, 1, imageType, &image},
                                vk::WriteDescriptorSet{sets[i], 1, 0, 1, samplerType, &sampler}};
        device.updateDescriptorSets(writes, {});
    }

    pipelineLayout_ = device.createPipelineLayoutUnique({{}, *materialLayout_, pushConstants});
    pipeline_ = createMeshPipeline(cache, *renderPass_, *pipelineLayout_, samples_, resourceDirectory_, MeshPass::demo);
}

TriangleRenderer::~TriangleRenderer() = default;

void TriangleRenderer::setLighting(world::Lighting light)
{
    if (!world::validLighting(light)) {
        throw std::invalid_argument{"Scene lighting is outside the supported range"};
    }
    lighting_ = light;
}

struct TriangleRenderer::Uploads {
    using Asset = serialization::MeshTexture;
    struct ByContent {
        bool operator()(const Asset* a, const Asset* b) const noexcept
        {
            if (a == b) return false;
            const bool srgb = serialization::isColorTexture(a->role);
            if (srgb != serialization::isColorTexture(b->role)) return !srgb;
            if (a->bytes.size() != b->bytes.size()) return a->bytes.size() < b->bytes.size();
            return !a->bytes.empty() && std::memcmp(a->bytes.data(), b->bytes.data(), a->bytes.size()) < 0;
        }
    };

    explicit Uploads(detail::SceneMemoryBudget capacity) : initial{capacity}, budget{capacity} {}

    [[nodiscard]] SceneMemoryStats stats() const noexcept
    {
        return {initial.bytes - budget.bytes, initial.allocations - budget.allocations, byContent.size(),
                textureBytes, decodeLimit - remainingTextureBytes};
    }

    static constexpr std::size_t decodeLimit = 512u << 20;
    detail::SceneMemoryBudget initial;
    detail::SceneMemoryBudget budget;
    vk::DeviceSize textureBytes{};
    std::size_t remainingTextureBytes{decodeLimit};
    // Source pointers are borrowed only during this call. Resolve each table entry
    // once, even when many materials refer to the same large KTX2 payload.
    std::map<const Asset*, std::shared_ptr<ColorTexture>> textures;
    std::map<const Asset*, std::shared_ptr<ColorTexture>, ByContent> byContent;
};

TriangleRenderer::Uploads TriangleRenderer::beginUpload() const
{
    return Uploads{{sceneByteLimit_ - sceneMemory_.bytes - previewMemory_.bytes,
                    sceneAllocationLimit_ - sceneMemory_.allocations - previewMemory_.allocations}};
}

void TriangleRenderer::setSolidMesh(const SolidMeshSource* source)
{
    if (!source) {
        solidMesh_.reset();
        previewMemory_ = {};
        return;
    }

    ensureSolidPipeline();
    auto uploads = beginUpload();
    auto next = uploadSolidMesh(*source, uploads);
    solidMesh_ = std::move(next);
    previewMemory_ = uploads.stats();
}

void TriangleRenderer::setSolidScene(std::span<const SolidMeshSource> sources)
{
    std::vector<std::unique_ptr<detail::SolidMesh>> next;
    next.reserve(sources.size());
    if (!sources.empty()) {
        ensureSolidPipeline();
    }
    auto uploads = beginUpload();
    for (const auto& source : sources) {
        next.push_back(uploadSolidMesh(source, uploads));
    }
    solidScene_ = std::move(next);
    sceneMemory_ = uploads.stats();
}

std::unique_ptr<detail::SolidMesh> TriangleRenderer::uploadSolidMesh(const SolidMeshSource& source, Uploads& uploads) const
{
    if (!source.mesh) {
        throw std::invalid_argument{"A solid mesh source is empty"};
    }
    const auto& mesh = *source.mesh;
    serialization::validateMesh(mesh);
    for (const auto& primitive : mesh.primitives) {
        if (primitive.materialSlot != serialization::noMeshMaterial && primitive.materialSlot >= source.materials.size()) {
            throw std::runtime_error{"Mesh primitive references a missing material"};
        }
    }

    if (source.materials.size() > serialization::maxMeshPrimitives) {
        throw std::invalid_argument{"Mesh material table exceeds the primitive limit"};
    }
    auto result = std::make_unique<detail::SolidMesh>(adapter_, device_, mesh, source.materials, uploads.budget);
    result->materials = uploadMaterials(source.materials, source.textures, uploads);
    return result;
}

detail::SolidMaterials TriangleRenderer::uploadMaterials(std::span<const serialization::MeshMaterial> materials,
                                                        std::span<const serialization::MeshTexture> textures,
                                                        Uploads& uploads) const
{
    if (materials.empty()) {
        return {};
    }
    detail::SolidMaterials result;
    const auto count = static_cast<std::uint32_t>(materials.size());
    const std::array poolSizes{vk::DescriptorPoolSize{uniformType, count},
        vk::DescriptorPoolSize{imageType, count * materialTextureCount},
        vk::DescriptorPoolSize{samplerType, count * materialTextureCount}};
    result.pool = device_.createDescriptorPoolUnique({{}, count, poolSizes});
    const std::vector<vk::DescriptorSetLayout> layouts(count, *solidMaterialLayout_);
    result.sets = device_.allocateDescriptorSets({*result.pool, layouts});
    const auto alignment = adapter_.getProperties().limits.minUniformBufferOffsetAlignment;
    constexpr auto materialSize = sizeof(MaterialConstants);
    const auto stride = (materialSize + alignment - 1) & ~(alignment - 1);
    if (stride > std::numeric_limits<std::size_t>::max() / count) {
        throw std::length_error{"Material uniform buffer size exceeds the host address range"};
    }
    const auto byteCount = (count - 1) * stride + materialSize;
    result.uniformBuffer = std::make_unique<detail::HostBuffer>(
        adapter_, device_, vk::BufferUsageFlagBits::eUniformBuffer, byteCount, &uploads.budget);
    const auto memory = *result.uniformBuffer->memory;
    const auto unmap = [device = device_, memory](std::byte*) noexcept { device.unmapMemory(memory); };
    const std::unique_ptr<std::byte, decltype(unmap)> mapped{
        static_cast<std::byte*>(device_.mapMemory(memory, 0, byteCount)), unmap};

    for (std::uint32_t index = 0; index < count; ++index) {
        const auto& material = materials[index];
        if (!serialization::validMeshMaterialFactors(material) ||
            !serialization::validMeshMaterialOcclusionBinding(material)) {
            throw std::runtime_error{"Invalid mesh material factors"};
        }
        const MaterialConstants factors{material.baseColor,
            {material.emissive[0], material.emissive[1], material.emissive[2], material.metallic},
            {material.roughness, material.normalScale,
             material.textures[static_cast<std::size_t>(serialization::TextureRole::normal)] ? 1.0f : 0.0f,
             material.alphaMode == AlphaMode::mask ? material.alphaCutoff : 0.0f},
            {material.occlusionStrength,
             material.textures[static_cast<std::size_t>(serialization::TextureRole::occlusion)] ? 1.0f : 0.0f}};
        const auto offset = index * stride;
        std::memcpy(mapped.get() + static_cast<std::size_t>(offset), &factors, materialSize);
        const vk::DescriptorBufferInfo buffer{*result.uniformBuffer->buffer, offset, materialSize};
        std::array<vk::DescriptorImageInfo, materialTextureCount> images{};
        std::array<vk::DescriptorImageInfo, materialTextureCount> samplers{};
        std::array<vk::WriteDescriptorSet, 1 + 2 * materialTextureCount> writes{};
        const auto set = result.sets[index];
        writes[0] = {set, 0, 0, 1, uniformType, nullptr, &buffer};
        for (std::uint32_t slot = 0; slot < materialTextureCount; ++slot) {
            const auto role = static_cast<serialization::TextureRole>(slot);
            const auto reference = material.textures[slot];
            const ColorTexture* texture = neutralTexture_.get();
            if (reference) {
                if (*reference >= textures.size() || textures[*reference].role != role) {
                    throw std::runtime_error{"Mesh material references an invalid texture role or index"};
                }
                const auto& asset = textures[*reference];
                auto& resource = uploads.textures[&asset];
                if (!resource) {
                    auto& unique = uploads.byContent[&asset];
                    if (!unique) {
                        const auto before = uploads.budget.bytes;
                        unique = std::make_shared<ColorTexture>(adapter_, device_, queue_, queueFamily_, asset.bytes,
                            serialization::isColorTexture(role) ? TextureTransfer::srgb : TextureTransfer::linear,
                            uploads.remainingTextureBytes, quality_.maxTextureEdge, &uploads.budget);
                        uploads.remainingTextureBytes -= unique->decodedBytes();
                        uploads.textureBytes += before - uploads.budget.bytes;
                    }
                    resource = unique;
                }
                result.textures.push_back(resource);
                texture = resource.get();
            }
            images[slot] = {{}, texture->view(), vk::ImageLayout::eShaderReadOnlyOptimal};
            samplers[slot] = vk::DescriptorImageInfo{texture->sampler()};
            writes[1 + slot] = {set, 1 + slot, 0, 1, imageType, &images[slot]};
            writes[1 + materialTextureCount + slot] = {set, 1 + materialTextureCount + slot, 0, 1, samplerType, &samplers[slot]};
        }
        device_.updateDescriptorSets(writes, {});
    }
    return result;
}

void TriangleRenderer::ensureSolidPipeline()
{
    if (!solidPipeline_) {
        std::array<vk::DescriptorSetLayoutBinding, 1 + 2 * materialTextureCount> bindings{};
        bindings[0] = {0, uniformType, 1, fragmentStage};
        for (std::uint32_t slot = 0; slot < materialTextureCount; ++slot) {
            bindings[1 + slot] = {1 + slot, imageType, 1, fragmentStage};
            bindings[1 + materialTextureCount + slot] = {1 + materialTextureCount + slot, samplerType, 1, fragmentStage};
        }
        auto materialLayout = device_.createDescriptorSetLayoutUnique({{}, bindings});
        auto shadows = std::make_unique<detail::ShadowPass>(adapter_, cache_, resourceDirectory_,
                                                           quality_.shadowResolution, *materialLayout);
        const std::array layouts{*materialLayout, shadows->layout()};
        const vk::PipelineLayoutCreateInfo layoutInfo{{}, layouts, solidPushConstants};
        auto layout = device_.createPipelineLayoutUnique(layoutInfo);
        auto pipeline = createMeshPipeline(cache_, *renderPass_, *layout, samples_, resourceDirectory_, MeshPass::solid);
        auto blend = createMeshPipeline(cache_, *renderPass_, *layout, samples_, resourceDirectory_, MeshPass::blend);
        constexpr std::array white{std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255}};
        neutralTexture_ = std::make_unique<ColorTexture>(adapter_, device_, queue_, queueFamily_, white);
        solidMaterialLayout_ = std::move(materialLayout);
        shadows_ = std::move(shadows);
        // The last entry is shared by primitives with no authored material.
        std::array<serialization::MeshMaterial, world::surfaceFinishes.size() + 1> shared{};
        for (const auto finish : world::surfaceFinishes) {
            shared[static_cast<std::size_t>(finish)] = surfaceMaterial(finish);
        }
        // Built-in finishes share a single fixed buffer outside the scene budget.
        Uploads uploads{{std::numeric_limits<vk::DeviceSize>::max(), 1}};
        sharedMaterials_ = std::make_unique<detail::SolidMaterials>(uploadMaterials(shared, {}, uploads));
        solidPipelineLayout_ = std::move(layout);
        solidPipeline_ = std::move(pipeline);
        blendPipeline_ = std::move(blend);
    }
}

TriangleFramebuffer TriangleRenderer::framebuffer(vk::ImageView view, vk::Extent2D extent) const
{
    const auto createAttachment = [&](vk::Format format, vk::ImageUsageFlags usage, vk::ImageAspectFlags aspect,
                                      vk::SampleCountFlagBits samples) {
        TriangleFramebuffer::Attachment attachment;
        attachment.image = device_.createImageUnique(
            {{}, vk::ImageType::e2D, format, {extent.width, extent.height, 1}, 1, 1, samples,
             vk::ImageTiling::eOptimal, usage});
        attachment.memory = allocateImageMemory(adapter_, device_, *attachment.image);
        device_.bindImageMemory(*attachment.image, *attachment.memory, 0);
        attachment.view = device_.createImageViewUnique(
            {{}, *attachment.image, vk::ImageViewType::e2D, format, {}, {aspect, 0, 1, 0, 1}});
        return attachment;
    };
    TriangleFramebuffer target;
    target.color_ = createAttachment(hdrFormat, colorUsage, vk::ImageAspectFlagBits::eColor, samples_);
    target.depth_ = createAttachment(depthFormat, depthUsage, vk::ImageAspectFlagBits::eDepth, samples_);
    target.resolved_ = createAttachment(hdrFormat, colorUsage | vk::ImageUsageFlagBits::eInputAttachment,
                                        vk::ImageAspectFlagBits::eColor, vk::SampleCountFlagBits::e1);
    const vk::DescriptorPoolSize size{inputType, 1};
    target.pool_ = device_.createDescriptorPoolUnique({{}, 1, size});
    target.scene_ = device_.allocateDescriptorSets({*target.pool_, *sceneLayout_}).front();
    const vk::DescriptorImageInfo image{{}, *target.resolved_.view, vk::ImageLayout::eShaderReadOnlyOptimal};
    const vk::WriteDescriptorSet write{target.scene_, 0, 0, 1, inputType, &image};
    device_.updateDescriptorSets(write, {});
    const std::array attachments{*target.color_.view, *target.resolved_.view, *target.depth_.view, view};
    target.handle = device_.createFramebufferUnique({{}, *renderPass_, attachments, extent.width, extent.height, 1});
    return target;
}

void TriangleRenderer::record(vk::CommandBuffer commands, const TriangleFramebuffer& target, vk::Extent2D extent,
                              std::span<const DebugVertex> debugVertices) const
{
    const auto projection = perspectiveProjection(std::numbers::pi_v<float> / 3.0f,
        static_cast<float>(extent.width) / static_cast<float>(extent.height), 0.1f, 100.0f);
    record(commands, target, extent, projection, debugVertices);
}

SolidDrawStats TriangleRenderer::record(vk::CommandBuffer commands, const TriangleFramebuffer& target, vk::Extent2D extent,
                              const std::array<float, 16>& clipFromWorld,
                              std::span<const DebugVertex> debugVertices,
                              std::span<const SolidMeshInstance> instances,
                              std::span<const DebugVertex> effectVertices) const
{
    SolidDrawStats stats;
    const auto sun = sunProjection(lighting_, shadowPivot_, quality_.shadowRadiusMetres, quality_.shadowResolution);
    struct SolidDraw {
        const detail::SolidMesh& mesh;
        vk::DescriptorSet finish;
        std::size_t page;
        std::uint32_t first;
        std::uint32_t count;
        unsigned level;
    };
    std::vector<SolidDraw> solidDraws, shadowDraws;
    struct BlendDraw {
        const detail::SolidMesh* mesh;
        std::size_t primitive;
        std::size_t page;
        std::uint32_t first;
        unsigned level;
        double depth;
    };
    std::vector<BlendDraw> blendDraws;
    std::vector<SolidTransform> transforms;
    const auto append = [&](const detail::SolidMesh& mesh, const SolidTransform& transform, vk::DescriptorSet finish) {
        const bool visible = !mesh.bounds.outsideFrustum(transform.clipFromModel);
        const bool caster = lighting_.intensity > 0 && !mesh.bounds.outsideFrustum(transform.lightFromModel);
        if (!visible && !caster) return false;
        const auto page = transforms.size() / pageCapacity;
        const auto first = static_cast<std::uint32_t>(transforms.size() % pageCapacity);
        const auto level = mesh.maxLevel == 0 ? 0u : std::min(mesh.maxLevel,
            meshDetail(mesh.bounds.minimum, mesh.bounds.maximum, transform.clipFromModel,
                       static_cast<float>(extent.width), static_cast<float>(extent.height), quality_));
        const auto batch = [&](auto& draws, vk::DescriptorSet material) {
            if (draws.empty() || draws.back().page != page || draws.back().first + draws.back().count != first ||
                &draws.back().mesh != &mesh || draws.back().finish != material || draws.back().level != level) {
                draws.push_back({mesh, material, page, first, 0, level});
            }
            ++draws.back().count;
        };
        if (caster) batch(shadowDraws, mesh.hasAlpha ? finish : vk::DescriptorSet{});
        if (visible) {
            if (!finish) {
                if (mesh.blended.size() > (1u << 20) - blendDraws.size()) {
                    throw BlendLimitExceeded{};
                }
                const auto& m = transform.clipFromModel;
                for (const auto& [index, centre] : mesh.blended) {
                    // Clip Z increases with camera distance for both supported projections.
                    const auto depth = m[2] * centre[0] + m[6] * centre[1] + m[10] * centre[2] + m[14];
                    blendDraws.push_back({&mesh, index, page, first, level, depth});
                }
            }
            batch(solidDraws, finish);
            ++stats.instances;
        }
        transforms.push_back(transform);
        return visible;
    };
    if (solidMesh_) {
        stats.meshes = append(*solidMesh_, solidTransform(clipFromWorld, sun.clipFromWorld, identity), {});
    } else {
        // Stable order within each opaque material group. The input remains in entity order for simulation.
        std::vector<const SolidMeshInstance*> ordered;
        ordered.reserve(instances.size());
        for (const auto& instance : instances) ordered.push_back(&instance);
        std::stable_sort(ordered.begin(), ordered.end(), [](const auto* a, const auto* b) {
            return a->meshIndex != b->meshIndex ? a->meshIndex < b->meshIndex : a->finish < b->finish;
        });
        std::size_t previous = solidScene_.size();
        transforms.reserve(instances.size());
        for (const auto* item : ordered) {
            const auto& instance = *item;
            if (instance.meshIndex >= solidScene_.size()) {
                throw std::invalid_argument{"Solid mesh instance references an unknown mesh"};
            }
            vk::DescriptorSet finish{};
            if (instance.finish) {
                if (!world::validSurfaceFinish(*instance.finish)) {
                    throw std::invalid_argument{"Solid mesh instance references an unknown finish"};
                }
                finish = sharedMaterials_->sets[static_cast<std::size_t>(*instance.finish)];
            }
            auto transform = solidTransform(clipFromWorld, sun.clipFromWorld, instance.worldFromModel,
                                            instance.albedoTint);
            if (instance.surfaceState) {
                const auto [power, signal, damage, coating, heat] = *instance.surfaceState;
                if (!(power >= 0 && power <= 2 && signal >= -1 && signal <= 1 && damage >= 0 && damage <= 1 &&
                      coating >= -1 && coating <= 1 && heat >= 0 && heat <= 1)) {
                    throw std::invalid_argument{"Invalid solid surface state"};
                }
                // The normal matrix uses only xyz. Keep zero padding as the ordinary material path.
                transform.normalFromModel[0][3] = 1 + power;
                // Keep the signal and damage as fractions, each secondary channel
                // as a byte in the integer part. No extra vertex attributes.
                transform.normalFromModel[1][3] = (signal + 1) * .25f + std::round(heat * 255);
                transform.normalFromModel[2][3] = damage * .5f + std::round(coating * 127) + 127;
            }
            if (append(*solidScene_[instance.meshIndex], transform, finish) && previous != instance.meshIndex) {
                previous = instance.meshIndex;
                ++stats.meshes;
            }
        }
    }

    std::stable_sort(blendDraws.begin(), blendDraws.end(),
                     [](const auto& a, const auto& b) { return a.depth > b.depth; });
    auto remaining = std::span{transforms};
    for (std::size_t page = 0; !remaining.empty(); ++page) {
        if (page == instancePages_.size()) {
            instancePages_.push_back(std::make_unique<detail::VertexStream>(
                adapter_, device_, pageCapacity * sizeof(SolidTransform)));
        }
        const auto chunk = remaining.first(std::min<std::size_t>(remaining.size(), pageCapacity));
        instancePages_[page]->upload(commands, std::as_bytes(chunk));
        remaining = remaining.subspan(chunk.size());
    }

    if (!solidDraws.empty()) {
        shadows_->begin(commands);
        vk::DescriptorSet boundMask{};
        std::size_t bound = instancePages_.size();
        for (const auto& draw : shadowDraws) {
            if (bound != draw.page) {
                bound = draw.page;
                commands.bindVertexBuffers(1, *instancePages_[bound]->buffer, vk::DeviceSize{0});
            }
            const auto& geometry = draw.mesh.geometry;
            geometry.bind(commands);
            for (const auto& primitive : geometry.primitives) {
                const auto mode = draw.finish ? AlphaMode::opaque : draw.mesh.alphaMode(primitive);
                if (mode == AlphaMode::blend) continue;
                const auto mask = mode == AlphaMode::mask
                    ? draw.mesh.materials.sets[primitive.materialSlot] : vk::DescriptorSet{};
                if (mask != boundMask) {
                    shadows_->bindCaster(commands, mask);
                    boundMask = mask;
                }
                const auto range = primitive.range(draw.level);
                commands.drawIndexed(range.indexCount, draw.count, range.firstIndex, 0, draw.first);
                ++stats.shadowDraws;
                stats.shadowTriangles += std::uint64_t{range.indexCount / 3} * draw.count;
            }
        }
        shadows_->end(commands);
    }
    const vk::Rect2D area{{0, 0}, extent};
    const std::array clear{
        vk::ClearValue{vk::ClearColorValue{std::array{0.019f, 0.025f, 0.04f, 1.0f}}},
        vk::ClearValue{}, // The resolve attachment is overwritten by the pass.
        vk::ClearValue{vk::ClearDepthStencilValue{1.0f, 0}}};
    const vk::Viewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                static_cast<float>(extent.height), 0.0f, 1.0f};
    debugLines_->recordUpload(commands, debugVertices);
    effects_->recordUpload(commands, effectVertices);
    commands.beginRenderPass({*renderPass_, *target.handle, area, clear}, vk::SubpassContents::eInline);
    commands.setViewport(0, viewport);
    commands.setScissor(0, area);
    if (materials_) {
        commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline_);
        geometry_->bind(commands);
        const auto draw = [&](std::size_t material, float cameraX, float cameraZ) {
            const TrianglePushConstants constants{clipFromWorld, {cameraX, 0.0f, cameraZ, 0.0f},
                                                  materials_->colors_[material], lightDirectionAndAmbient};
            commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelineLayout_, 0, materialSets_[material], {});
            commands.pushConstants(*pipelineLayout_, shaderStages, 0,
                                   static_cast<std::uint32_t>(sizeof(constants)), &constants);
            // Each demonstration instance uses one material for all its primitives.
            for (const auto& primitive : geometry_->primitives) {
                commands.drawIndexed(primitive.indexCount, 1, primitive.firstIndex, 0, 0);
            }
        };
        // Draw the near triangle first so its overlap with the far triangle exercises depth testing.
        draw(0, -0.22f, -1.65f);
        draw(1, 0.24f, -2.40f);
    }
    if (!solidDraws.empty()) {
        commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *solidPipeline_);
        const SceneLight light{
            {-clipFromWorld[3], -clipFromWorld[7], -clipFromWorld[11], lighting_.ambient},
            {sun.direction[0], sun.direction[1], sun.direction[2], lighting_.intensity}};
        commands.pushConstants(*solidPipelineLayout_, fragmentStage, 0, sizeof(light), &light);
        const auto shadowSet = shadows_->set();
        commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *solidPipelineLayout_, 1, shadowSet, {});
        std::size_t bound = instancePages_.size();
        const auto bindGeometry = [&](const auto& mesh, std::size_t page) {
            if (bound != page) {
                bound = page;
                commands.bindVertexBuffers(1, *instancePages_[page]->buffer, vk::DeviceSize{0});
            }
            mesh.geometry.bind(commands);
        };
        const auto issue = [&](vk::DescriptorSet set, const auto& range, std::uint32_t count, std::uint32_t first) {
            commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *solidPipelineLayout_, 0, set, {});
            commands.drawIndexed(range.indexCount, count, range.firstIndex, 0, first);
            ++stats.draws;
            stats.triangles += std::uint64_t{range.indexCount / 3} * count;
        };
        for (const auto& draw : solidDraws) {
            bindGeometry(draw.mesh, draw.page);
            for (const auto& primitive : draw.mesh.geometry.primitives) {
                auto set = draw.finish;
                if (!set) {
                    if (draw.mesh.alphaMode(primitive) == AlphaMode::blend) continue;
                    set = primitive.materialSlot == serialization::noMeshMaterial
                        ? sharedMaterials_->sets.back() : draw.mesh.materials.sets[primitive.materialSlot];
                }
                issue(set, primitive.range(draw.level), draw.count, draw.first);
            }
        }
        if (!blendDraws.empty()) {
            commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *blendPipeline_);
            for (const auto& draw : blendDraws) {
                bindGeometry(*draw.mesh, draw.page);
                const auto& primitive = draw.mesh->geometry.primitives[draw.primitive];
                issue(draw.mesh->materials.sets[primitive.materialSlot], primitive.range(draw.level), 1, draw.first);
            }
        }
    }
    effects_->draw(commands, clipFromWorld, static_cast<std::uint32_t>(effectVertices.size()));
    debugLines_->draw(commands, clipFromWorld, static_cast<std::uint32_t>(debugVertices.size()));
    commands.nextSubpass(vk::SubpassContents::eInline);
    commands.bindPipeline(vk::PipelineBindPoint::eGraphics, *tonePipeline_);
    const Float4 exposure{std::exp2(lighting_.exposure), 0, 0, 0};
    commands.pushConstants(*toneLayout_, fragmentStage, 0, sizeof(exposure), &exposure);
    commands.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *toneLayout_, 0, target.scene_, {});
    commands.draw(3, 1, 0, 0);
    commands.endRenderPass();
    return stats;
}

} // namespace kinetik::rendering
