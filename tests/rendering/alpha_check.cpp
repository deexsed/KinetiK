#include "thumbnail_renderer.hpp"

#include <kinetik/forge/gltf_visual.hpp>
#include <kinetik/rendering/vulkan_validation.hpp>

#include <QColor>

#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <thread>
#include <utility>

namespace {

using kinetik::forge::CompiledGltfModel;
using kinetik::serialization::AlphaMode;
using kinetik::serialization::MeshMaterial;
using kinetik::world::SurfaceFinish;
using Rgb = std::array<float, 3>;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

std::pair<vk::PhysicalDevice, std::uint32_t> selectAdapter(vk::Instance instance)
{
    for (const auto adapter : instance.enumeratePhysicalDevices()) {
        if (adapter.getProperties().apiVersion < VK_API_VERSION_1_3) {
            continue;
        }
        const auto queues = adapter.getQueueFamilyProperties();
        for (std::uint32_t family = 0; family < queues.size(); ++family) {
            if (queues[family].queueFlags & vk::QueueFlagBits::eGraphics) {
                return {adapter, family};
            }
        }
    }
    throw std::runtime_error{"No Vulkan 1.3 graphics device"};
}

struct Layer {
    float z;
    AlphaMode mode;
    float alpha;
    Rgb emission;
    float cutoff = 0.5f;
};

std::shared_ptr<const CompiledGltfModel> modelFor(std::initializer_list<Layer> layers)
{
    auto model = std::make_shared<CompiledGltfModel>();
    auto& mesh = model->mesh;
    for (const auto& layer : layers) {
        const auto firstVertex = static_cast<std::uint32_t>(mesh.vertices.size());
        const auto firstIndex = static_cast<std::uint32_t>(mesh.indices.size());
        const auto slot = static_cast<std::uint32_t>(model->materials.size());
        for (const auto& [x, y] : std::array{std::array{-1.0f, -1.0f}, std::array{1.0f, -1.0f},
                                            std::array{1.0f, 1.0f}, std::array{-1.0f, 1.0f}}) {
            mesh.vertices.push_back({{x, y, layer.z}, {}, {0.0f, 0.0f, 1.0f}});
        }
        for (const auto index : {0u, 1u, 2u, 0u, 2u, 3u}) {
            mesh.indices.push_back(firstVertex + index);
        }
        mesh.primitives.push_back({firstIndex, 6, slot});
        MeshMaterial material;
        material.baseColor = {0.0f, 0.0f, 0.0f, layer.alpha};
        material.emissive = layer.emission;
        material.alphaMode = layer.mode;
        material.alphaCutoff = layer.cutoff;
        model->materials.push_back(material);
    }
    return model;
}

QImage render(ThumbnailRenderer& renderer, const std::shared_ptr<const CompiledGltfModel>& model,
              std::optional<SurfaceFinish> finish = std::nullopt)
{
    using namespace std::chrono_literals;
    require(renderer.start(model, finish), "Could not submit thumbnail rendering");
    const auto deadline = std::chrono::steady_clock::now() + 10s;
    do {
        if (auto image = renderer.poll()) {
            require(!image->isNull(), "Could not read thumbnail pixels");
            return std::move(*image);
        }
        std::this_thread::sleep_for(1ms);
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error{"Timed out waiting for thumbnail pixels"};
}

float linearChannel(int channel)
{
    const auto srgb = static_cast<float>(channel) / 255.0f;
    return srgb <= 0.04045f ? srgb / 12.92f : std::pow((srgb + 0.055f) / 1.055f, 2.4f);
}

Rgb center(const QImage& image)
{
    const auto pixel = image.pixelColor(image.width() / 2, image.height() / 2);
    require(pixel.alpha() == 255, "Thumbnail center pixel is not opaque after compositing");
    return {linearChannel(pixel.red()), linearChannel(pixel.green()), linearChannel(pixel.blue())};
}

Rgb mix(const Rgb& source, const Rgb& destination, float alpha)
{
    return {std::lerp(destination[0], source[0], alpha), std::lerp(destination[1], source[1], alpha),
            std::lerp(destination[2], source[2], alpha)};
}

void expectPixel(const Rgb& actual, const Rgb& expected, const char* scenario)
{
    // Allow sRGB encoding and HDR attachment rounding. Fixtures stay in the linear part of the tone curve.
    constexpr float tolerance = 0.01f;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (std::abs(actual[i] - expected[i]) > tolerance) {
            std::cerr << scenario << ", channel " << i << ", expected " << expected[i] << ", read " << actual[i] << '\n';
            throw std::runtime_error{"Thumbnail pixel mismatch"};
        }
    }
}

void checkAlpha(ThumbnailRenderer& renderer)
{
    using enum AlphaMode;
    constexpr Rgb red{0.4f, 0.0f, 0.0f};
    constexpr Rgb green{0.0f, 0.4f, 0.0f};
    const auto draw = [&](std::initializer_list<Layer> layers) { return center(render(renderer, modelFor(layers))); };
    const auto redOpaque = draw({{0.0f, opaque, 1.0f, red}});
    const auto greenOpaque = draw({{0.0f, opaque, 1.0f, green}});
    const auto background = draw({{0.0f, mask, 0.25f, red}});
    require(redOpaque[0] > background[0] + 0.2f && greenOpaque[1] > background[1] + 0.2f,
            "Thumbnail fixtures must show the opaque layers against the background");
    expectPixel(background, {0.019f, 0.025f, 0.04f}, "MASK below cutoff");
    expectPixel(draw({{0.0f, opaque, 0.0f, red}}), redOpaque, "OPAQUE with alpha zero");
    expectPixel(draw({{0.0f, mask, 0.5f, red}}), redOpaque, "MASK at cutoff");
    expectPixel(draw({{0.0f, blend, 0.0f, red}}), background, "BLEND with alpha zero");
    expectPixel(draw({{0.0f, blend, 1.0f, red}}), redOpaque, "BLEND with alpha one");
    expectPixel(draw({{0.0f, blend, 0.5f, red}}), mix(redOpaque, background, 0.5f), "BLEND with alpha one half");

    // The thumbnail camera is on the positive Z side of these overlapping quads.
    constexpr Layer near{0.3f, blend, 0.5f, red};
    constexpr Layer far{-0.3f, blend, 0.5f, green};
    const auto composite = mix(redOpaque, mix(greenOpaque, background, 0.5f), 0.5f);
    expectPixel(draw({near, far}), composite, "BLEND layers submitted near first");
    expectPixel(draw({far, near}), composite, "BLEND layers submitted far first");
    expectPixel(draw({far, {0.3f, opaque, 0.0f, red}}), redOpaque, "Opaque layer occludes BLEND behind it");
    expectPixel(draw({{-0.3f, opaque, 1.0f, green}, near}), mix(redOpaque, greenOpaque, 0.5f),
                "BLEND composites over an opaque layer behind it");

    constexpr auto finish = SurfaceFinish::chalk;
    const auto opaqueModel = modelFor({{0.0f, opaque, 1.0f, red}});
    const auto blendModel = modelFor({{0.0f, blend, 0.0f, red}});
    const auto overridden = center(render(renderer, opaqueModel, finish));
    require(overridden[1] > background[1] + 0.05f, "Opaque surface finish must cover the background");
    expectPixel(center(render(renderer, blendModel)), background, "BLEND asset before applying a finish");
    expectPixel(center(render(renderer, blendModel, finish)), overridden, "Opaque finish overrides BLEND");
}

} // namespace

int wmain(int argc, wchar_t** argv) try
{
    require(argc == 2, "Usage: kinetik-render-alpha-check <renderer-resource-directory>");
    const vk::ApplicationInfo app{"KinetiK alpha check", 0, "KinetiK", 0, VK_API_VERSION_1_3};
    constexpr auto validationLayer = "VK_LAYER_KHRONOS_validation";
    constexpr auto extension = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    auto instance = vk::createInstanceUnique({{}, &app, validationLayer, extension});
    const kinetik::rendering::VulkanValidation validation{*instance};
    {
        const auto [adapter, family] = selectAdapter(*instance);
        constexpr float priority = 1.0f;
        const vk::DeviceQueueCreateInfo queue{{}, family, 1, &priority};
        auto device = adapter.createDeviceUnique({{}, queue});
        kinetik::rendering::PipelineCache cache{*device};
        ThumbnailRenderer renderer{adapter, cache, device->getQueue(family, 0), family, argv[1]};
        checkAlpha(renderer);
    }
    require(validation.errors() == 0, "Vulkan validation failed");
    std::cout << "Vulkan thumbnail alpha checks passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
