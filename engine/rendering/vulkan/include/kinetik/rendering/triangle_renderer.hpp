#pragma once

#include <kinetik/rendering/pipeline_cache.hpp>

#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/quality.hpp>
#include <kinetik/serialization/mesh_material.hpp>
#include <kinetik/world/surface_finish.hpp>
#include <kinetik/world/lighting.hpp>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace kinetik::serialization {
struct Mesh;
}

namespace kinetik::rendering {

class ColorTexture;
namespace detail {
class ColorPass;
class ShadowPass;
struct VertexStream;
struct TriangleGeometry;
struct SolidMaterials;
struct SolidMesh;
}

[[nodiscard]] vk::UniqueDeviceMemory allocateImageMemory(
    vk::PhysicalDevice adapter, vk::Device device, vk::Image image);

[[nodiscard]] std::filesystem::path defaultTriangleResourceDirectory();
[[nodiscard]] std::span<const DebugVertex> triangleSceneDebugVertices();

// Material data and textures belong to the device, so target recreation can reuse them.
// Load with exclusive host access to the graphics queue. Keep this set and the
// device alive until GPU work using them has completed.
class TriangleMaterials final {
public:
    TriangleMaterials(vk::PhysicalDevice adapter, vk::Device device, vk::Queue queue,
                      std::uint32_t queueFamily, const std::filesystem::path& resourceDirectory);
    ~TriangleMaterials();
    TriangleMaterials(const TriangleMaterials&) = delete;
    TriangleMaterials& operator=(const TriangleMaterials&) = delete;

private:
    friend class TriangleRenderer;
    std::array<std::array<float, 4>, 2> colors_;
    std::unique_ptr<ColorTexture> nearAlbedo_;
    std::unique_ptr<ColorTexture> farAlbedo_;
};

// Destruction order follows framebuffer -> view -> image -> memory.
struct TriangleFramebuffer {
    TriangleFramebuffer() = default;
    TriangleFramebuffer(TriangleFramebuffer&&) noexcept = default;
    TriangleFramebuffer& operator=(TriangleFramebuffer&& other) noexcept;

private:
    friend class TriangleRenderer;

    struct Attachment {
        vk::UniqueDeviceMemory memory;
        vk::UniqueImage image;
        vk::UniqueImageView view;
    };

    Attachment color_;
    Attachment depth_;
    Attachment resolved_;
    vk::UniqueDescriptorPool pool_;
    vk::DescriptorSet scene_;
    vk::UniqueFramebuffer handle;
};

struct SolidMeshSource {
    const serialization::Mesh* mesh;
    std::span<const serialization::MeshMaterial> materials;
    std::span<const serialization::MeshTexture> textures;
};

struct SolidMeshInstance {
    std::size_t meshIndex;
    // Column-major affine matrix, acting on column vectors. Translation is in metres.
    std::array<double, 16> worldFromModel;
    // Replaces every primitive's material for this instance only. Null keeps the authored materials.
    std::optional<world::SurfaceFinish> finish = std::nullopt;
    // Linear RGBA in [0, 1]. Alpha is the tint weight, independent of material opacity.
    std::array<float, 4> albedoTint{};
    // Optional opaque finish. Base alpha masks tint. Warm, cool and red emissive
    // factors select running, auxiliary and rear lamps. Green-dominant white
    // is the reverse cell. Channels are power [0,2], reverse/brake [-1,1],
    // damage [0,1], dust/moisture [-1,1] and thermal phase [0,1] (zero disables).
    std::optional<std::array<float, 5>> surfaceState = std::nullopt;
};

// Counts for solid geometry recorded in one frame, after culling and batching.
// Excludes the demonstration triangles, debug lines and post-processing.
struct SolidDrawStats {
    std::size_t meshes{};
    std::size_t instances{};
    std::uint64_t draws{};
    std::uint64_t triangles{};
    std::uint64_t shadowDraws{};
    std::uint64_t shadowTriangles{};
};

// The next consumer of the output image determines its layout and synchronization.
// present uses the swapchain, sample reads in a fragment shader, transfer copies or blits.
enum class FrameOutput { present, sample, transfer, overlay };

class BlendLimitExceeded final : public std::length_error {
public:
    BlendLimitExceeded() : std::length_error{"Too many visible transparent primitives"} {}
};

// Persistent Vulkan allocations for the installed scene's geometry, material
// uniforms and unique textures. Includes host-visible memory. Texture bytes
// use device requirements after mip selection, decoded bytes include all mips.
struct SceneMemoryStats {
    vk::DeviceSize bytes{};
    std::uint32_t allocations{};
    std::size_t textures{};
    vk::DeviceSize textureBytes{};
    std::size_t decodedTextureBytes{};

    bool operator==(const SceneMemoryStats&) const = default;
};

// All methods are render-thread only. The caller owns the pipeline cache, device, targets and
// submission and any supplied materials, and keeps them and the renderer alive until GPU completion.
// Recordings are submitted in order on one graphics queue. The indexed demonstration
// mesh is loaded when materials are supplied.
class TriangleRenderer final {
public:
    // The optional limit covers scene, preview and their pending replacements
    // together. A missing value selects the quality profile's byte budget.
    TriangleRenderer(vk::PhysicalDevice adapter, PipelineCache& cache, vk::Queue queue, std::uint32_t queueFamily,
                     vk::Format colorFormat, FrameOutput output,
                     const std::filesystem::path& resourceDirectory, const TriangleMaterials* materials = nullptr,
                     Quality quality = Quality::high, std::optional<vk::DeviceSize> sceneByteLimit = std::nullopt);
    ~TriangleRenderer();
    TriangleRenderer(const TriangleRenderer&) = delete;
    TriangleRenderer& operator=(const TriangleRenderer&) = delete;

    // Uploads a mesh with its material and KTX2 tables at the world origin.
    // Passing nullptr clears the mesh. Inputs are borrowed only for this call.
    // Finish all recordings using the previous mesh before replacing or clearing it.
    // Invalid material data and GPU resource failures throw and leave the old mesh in place.
    void setSolidMesh(const SolidMeshSource* source);

    // Replaces the scene's GPU mesh table in source order. Inputs are borrowed only
    // during upload. Finish all recordings using the old table before calling.
    // An empty list clears the table. Failures leave the old table in place.
    // A byte or allocation count limit throws std::length_error before allocation.
    void setSolidScene(std::span<const SolidMeshSource> sources);
    [[nodiscard]] SceneMemoryStats sceneMemory() const noexcept { return sceneMemory_; }

    // Subsequent recordings copy the light into the command buffer.
    // Invalid values throw invalid_argument and preserve the current light.
    void setLighting(world::Lighting light);

    // Centre of the directional shadow volume in world metres, copied on the render thread.
    void setShadowPivot(std::array<double, 3> pivot) noexcept { shadowPivot_ = pivot; }

    [[nodiscard]] TriangleFramebuffer framebuffer(vk::ImageView view, vk::Extent2D extent) const;
    void record(vk::CommandBuffer commands, const TriangleFramebuffer& target, vk::Extent2D extent,
                std::span<const DebugVertex> debugVertices = {}) const;
    // The blend queue is bounded to 1,048,576 visible primitive instances.
    // Exceeding this limit throws BlendLimitExceeded before recording commands.
    SolidDrawStats record(vk::CommandBuffer commands, const TriangleFramebuffer& target, vk::Extent2D extent,
                const std::array<float, 16>& clipFromWorld, std::span<const DebugVertex> debugVertices,
                std::span<const SolidMeshInstance> instances = {},
                std::span<const DebugVertex> effectVertices = {}) const;

private:
    struct Uploads;
    [[nodiscard]] Uploads beginUpload() const;
    [[nodiscard]] std::unique_ptr<detail::SolidMesh> uploadSolidMesh(const SolidMeshSource& source, Uploads& uploads) const;
    [[nodiscard]] detail::SolidMaterials uploadMaterials(std::span<const serialization::MeshMaterial> materials,
                                                        std::span<const serialization::MeshTexture> textures,
                                                        Uploads& uploads) const;
    void ensureSolidPipeline();

    static constexpr auto samples_ = vk::SampleCountFlagBits::e4;
    PipelineCache& cache_;
    vk::PhysicalDevice adapter_;
    vk::Device device_;
    vk::Queue queue_;
    std::uint32_t queueFamily_;
    const TriangleMaterials* materials_;
    QualitySettings quality_;
    vk::DeviceSize sceneByteLimit_;
    std::uint32_t sceneAllocationLimit_;
    SceneMemoryStats sceneMemory_;
    SceneMemoryStats previewMemory_;
    world::Lighting lighting_;
    std::array<double, 3> shadowPivot_{};
    std::unique_ptr<detail::TriangleGeometry> geometry_;
    vk::UniqueRenderPass renderPass_;
    vk::UniqueDescriptorSetLayout sceneLayout_;
    vk::UniquePipelineLayout toneLayout_;
    vk::UniquePipeline tonePipeline_;
    vk::UniqueDescriptorSetLayout materialLayout_;
    vk::UniqueDescriptorPool materialPool_;
    std::array<vk::DescriptorSet, 2> materialSets_;
    vk::UniquePipelineLayout pipelineLayout_;
    vk::UniquePipeline pipeline_;
    std::filesystem::path resourceDirectory_;
    vk::UniqueDescriptorSetLayout solidMaterialLayout_;
    std::unique_ptr<detail::ShadowPass> shadows_;
    vk::UniquePipelineLayout solidPipelineLayout_;
    vk::UniquePipeline solidPipeline_;
    vk::UniquePipeline blendPipeline_;
    std::unique_ptr<ColorTexture> neutralTexture_;
    std::unique_ptr<detail::SolidMaterials> sharedMaterials_;
    std::unique_ptr<detail::SolidMesh> solidMesh_;
    std::vector<std::unique_ptr<detail::SolidMesh>> solidScene_;
    std::unique_ptr<detail::ColorPass> debugLines_;
    std::unique_ptr<detail::ColorPass> effects_;
    mutable std::vector<std::unique_ptr<detail::VertexStream>> instancePages_;
};

} // namespace kinetik::rendering
