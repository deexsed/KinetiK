#pragma once

#include <kinetik/rendering/debug_draw.hpp>

#include <vulkan/vulkan.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace kinetik::serialization {
struct Mesh;
}

namespace kinetik::rendering {

class ColorTexture;
namespace detail {
class DebugLinePass;
struct TriangleGeometry;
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

public:
    vk::UniqueFramebuffer handle;
};

struct SolidMeshSource {
    const serialization::Mesh* mesh;
    std::span<const std::array<float, 4>> materialColors;
};

struct SolidMeshInstance {
    std::size_t meshIndex;
    // Column-major affine matrix, acting on column vectors. Translation is in metres.
    std::array<double, 16> worldFromModel;
};

// All methods are render-thread only. The caller owns the device, targets and
// submission and any supplied materials, and keeps them and the renderer alive until GPU completion.
// Recordings are submitted in order on one graphics queue. The indexed demonstration
// mesh is loaded when materials are supplied.
class TriangleRenderer final {
public:
    TriangleRenderer(vk::PhysicalDevice adapter, vk::Device device,
                     vk::Format colorFormat, vk::ImageLayout finalLayout,
                     const std::filesystem::path& resourceDirectory, const TriangleMaterials* materials = nullptr);
    ~TriangleRenderer();
    TriangleRenderer(const TriangleRenderer&) = delete;
    TriangleRenderer& operator=(const TriangleRenderer&) = delete;

    // Uploads a validated, opaque mesh at the world origin. Supply one linear RGBA
    // in [0, 1] for every referenced material slot. A primitive without a slot uses white.
    // Passing nullptr clears the mesh. Inputs are borrowed only for this call.
    // Finish all recordings using the previous mesh before replacing or clearing it.
    // Invalid material data and GPU resource failures throw and leave the old mesh in place.
    void setSolidMesh(const serialization::Mesh* mesh, std::span<const std::array<float, 4>> materialColors);

    // Replaces the scene's GPU mesh table in source order. Inputs are borrowed only
    // during upload. Finish all recordings using the old table before calling.
    // An empty list clears the table. Failures leave the old table in place.
    void setSolidScene(std::span<const SolidMeshSource> sources);

    [[nodiscard]] TriangleFramebuffer framebuffer(vk::ImageView view, vk::Extent2D extent) const;
    void record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent,
                std::span<const DebugVertex> debugVertices = {}) const;
    void record(vk::CommandBuffer commands, vk::Framebuffer target, vk::Extent2D extent,
                const std::array<float, 16>& clipFromWorld, std::span<const DebugVertex> debugVertices,
                std::span<const SolidMeshInstance> instances = {}) const;

private:
    [[nodiscard]] std::unique_ptr<detail::SolidMesh> uploadSolidMesh(const SolidMeshSource& source) const;
    void ensureSolidPipeline();

    static constexpr auto samples_ = vk::SampleCountFlagBits::e4;
    vk::PhysicalDevice adapter_;
    vk::Device device_;
    vk::Format colorFormat_;
    const TriangleMaterials* materials_;
    std::unique_ptr<detail::TriangleGeometry> geometry_;
    vk::UniqueRenderPass renderPass_;
    vk::UniqueDescriptorSetLayout materialLayout_;
    vk::UniqueDescriptorPool materialPool_;
    std::array<vk::DescriptorSet, 2> materialSets_;
    vk::UniquePipelineLayout pipelineLayout_;
    vk::UniquePipeline pipeline_;
    std::filesystem::path resourceDirectory_;
    vk::UniquePipelineLayout solidPipelineLayout_;
    vk::UniquePipeline solidPipeline_;
    std::unique_ptr<detail::SolidMesh> solidMesh_;
    std::vector<std::unique_ptr<detail::SolidMesh>> solidScene_;
    std::unique_ptr<detail::DebugLinePass> debugLines_;
};

} // namespace kinetik::rendering
