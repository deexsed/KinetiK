#include "thumbnail_renderer.hpp"

#include <kinetik/forge/gltf_texture.hpp>
#include <kinetik/forge/gltf_visual.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/vulkan_validation.hpp>
#include <kinetik/world/lighting.hpp>

#include <QBuffer>
#include <QColor>
#include <QImage>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using kinetik::forge::CompiledGltfModel;
using kinetik::serialization::AlphaMode;
using kinetik::serialization::MeshMaterial;
using kinetik::serialization::MeshTexture;
using kinetik::serialization::TextureRole;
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

std::shared_ptr<CompiledGltfModel> modelFor(std::initializer_list<Layer> layers)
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

void checkShadowFiltering(ThumbnailRenderer& renderer)
{
    // Mask out the raised quad for the reference without changing the model bounds or framing.
    const auto draw = [&](float alpha) {
        auto model = modelFor({{0.f, AlphaMode::opaque, 1.f, {}}, {0.5f, AlphaMode::mask, alpha, {}}});
        model->materials.front().baseColor = {0.8f, 0.8f, 0.8f, 1.f};
        model->materials.front().metallic = 0.f;
        for (auto& vertex : std::span{model->mesh.vertices}.subspan(4)) {
            vertex.position[0] *= 0.35f;
            vertex.position[1] *= 0.35f;
        }
        return render(renderer, model);
    };
    const auto lit = draw(0.f);
    const auto shadow = draw(1.f);
    // The shadow lies below and left of the caster. Stay inside the neutral receiver
    // and measure the loss of light, isolating the edge from the underlying shading.
    const auto attenuation = [&](int x, int y) {
        return qGray(lit.pixel(x, y)) - qGray(shadow.pixel(x, y));
    };
    int peak = 0;
    int step = 0;
    for (int y = 66; y <= 79; ++y) {
        for (int x = 36; x <= 54; ++x) {
            const int value = attenuation(x, y);
            peak = std::max(peak, value);
            step = std::max({step, std::abs(value - attenuation(x - 1, y)), std::abs(value - attenuation(x, y - 1))});
        }
    }
    std::cout << "Shadow attenuation peak=" << peak << " maximum adjacent step=" << step << '\n';
    require(peak >= 35, "Masked quad did not cast a distinct shadow");
    require(step <= 16, "Shadow edge has visible steps between adjacent pixels");
}

MeshTexture dataTexture(TextureRole role, int red)
{
    QImage image{4, 4, QImage::Format_RGBA8888};
    image.fill(QColor{red, 255, 0});
    QBuffer png;
    require(png.open(QIODevice::WriteOnly) && image.save(&png, "PNG"), "Could not encode test texture");
    const auto& bytes = png.data();
    return {role, kinetik::forge::compileGltfTexture(
                      std::as_bytes(std::span{bytes.constData(), static_cast<std::size_t>(bytes.size())}), role)};
}

void checkOcclusion(ThumbnailRenderer& renderer)
{
    constexpr float redBase = 0.45f;
    constexpr Rgb emission{0.0f, 0.25f, 0.0f};
    constexpr float redAmbient = redBase * kinetik::world::Lighting{}.ambient;
    const auto packedBlack = dataTexture(TextureRole::metallicRoughness, 0);
    const auto packedWhite = dataTexture(TextureRole::metallicRoughness, 255);
    const auto separateWhite = dataTexture(TextureRole::occlusion, 255);
    const auto separateBlack = dataTexture(TextureRole::occlusion, 0);
    const auto draw = [&](const MeshTexture& packed, float strength, const MeshTexture* separate = nullptr) {
        const auto model = modelFor({{0.0f, AlphaMode::opaque, 1.0f, emission}});
        auto& material = model->materials.front();
        material.baseColor = {redBase, 0.0f, 0.0f, 1.0f};
        material.metallic = 0.0f;
        material.occlusionStrength = strength;
        material.textures[static_cast<std::size_t>(TextureRole::metallicRoughness)] = 0;
        model->textures.push_back(packed);
        if (separate) {
            material.textures[static_cast<std::size_t>(TextureRole::occlusion)] = 1;
            model->textures.push_back(*separate);
        }
        return center(render(renderer, model));
    };

    const auto unoccluded = draw(packedBlack, 0.0f);
    auto halfAmbient = unoccluded;
    halfAmbient[0] -= 0.5f * redAmbient;
    auto noAmbient = unoccluded;
    noAmbient[0] -= redAmbient;
    // The quad receives direct red light and emits green. Only the red ambient contribution may change.
    require(noAmbient[0] > 0.05f && unoccluded[1] >= emission[1] - 0.01f &&
                unoccluded[0] < 0.49f && unoccluded[1] < 0.49f && unoccluded[2] < 0.49f,
            "AO fixture must receive direct light and show emission within the linear tone range");
    expectPixel(draw(packedWhite, 0.0f), unoccluded, "MR red is ignored without AO");
    expectPixel(draw(packedBlack, 0.5f), halfAmbient, "Packed AO at half strength");
    expectPixel(draw(packedBlack, 1.0f), noAmbient, "Packed AO at full strength");
    expectPixel(draw(packedBlack, 1.0f, &separateWhite), unoccluded, "Separate white AO overrides packed black AO");
    expectPixel(draw(packedWhite, 1.0f, &separateBlack), noAmbient, "Separate black AO overrides packed white AO");
}

void checkSceneMemory(vk::PhysicalDevice adapter, kinetik::rendering::PipelineCache& cache,
                      vk::Queue queue, std::uint32_t family, const std::filesystem::path& resources)
{
    using namespace kinetik::rendering;
    constexpr auto format = vk::Format::eR8G8B8A8Srgb;
    TriangleRenderer renderer{adapter, cache, queue, family, format, FrameOutput::transfer, resources};
    const auto empty = renderer.sceneMemory();
    require(empty == SceneMemoryStats{}, "Fresh renderer has nonzero scene statistics");

    const auto quad = modelFor({{0.0f, AlphaMode::opaque, 1.0f, {}}});
    const std::array baseColor{dataTexture(TextureRole::baseColor, 0)};
    auto emissive = baseColor;
    emissive.front().role = TextureRole::emissive;
    require(emissive.front().bytes.data() != baseColor.front().bytes.data(), "Texture fixtures share source storage");
    MeshMaterial baseMaterial;
    baseMaterial.textures[static_cast<std::size_t>(TextureRole::baseColor)] = 0;
    MeshMaterial emissiveMaterial;
    emissiveMaterial.textures[static_cast<std::size_t>(TextureRole::emissive)] = 0;
    std::array sources{
        SolidMeshSource{&quad->mesh, std::span{&baseMaterial, 1}, baseColor},
        SolidMeshSource{&quad->mesh, std::span{&emissiveMaterial, 1}, emissive}};
    const auto oneSource = std::span{sources}.first(1);
    renderer.setSolidScene(oneSource);
    const auto single = renderer.sceneMemory();
    require(single.textures == 1 && single.allocations == 4 && single.textureBytes > 0 &&
                single.decodedTextureBytes > 0 && single.bytes > single.textureBytes,
            "Single source must allocate two geometry buffers, one material buffer and one texture");

    renderer.setSolidScene(sources);
    const auto shared = renderer.sceneMemory();
    require(shared.textures == 1 && shared.allocations == 7 && shared.textureBytes == single.textureBytes &&
                shared.decodedTextureBytes == single.decodedTextureBytes && shared.bytes > single.bytes,
            "Identical sRGB blobs must share one texture across sources and material roles");

    std::array<MeshMaterial, 16> additionalMaterials;
    additionalMaterials.fill(emissiveMaterial);
    sources.back().materials = additionalMaterials;
    renderer.setSolidScene(sources);
    const auto many = renderer.sceneMemory();
    require(many.allocations == shared.allocations && many.textures == shared.textures &&
                many.textureBytes == shared.textureBytes && many.decodedTextureBytes == shared.decodedTextureBytes,
            "Additional materials must share their source's uniform buffer and texture");

    sources.back().materials = std::span{&emissiveMaterial, 1};
    const std::array distinctTexture{dataTexture(TextureRole::emissive, 255)};
    require(distinctTexture.front().bytes != baseColor.front().bytes, "Distinct texture fixture encoded identically");
    sources.back().textures = distinctTexture;
    renderer.setSolidScene(sources);
    const auto distinct = renderer.sceneMemory();
    require(distinct.textures == 2 && distinct.allocations == 8 && distinct.bytes > shared.bytes &&
                distinct.textureBytes > shared.textureBytes && distinct.decodedTextureBytes > shared.decodedTextureBytes,
            "Different KTX2 blobs must allocate separate textures");

    auto wrongTransfer = baseColor;
    wrongTransfer.front().role = TextureRole::metallicRoughness;
    MeshMaterial linearMaterial;
    linearMaterial.textures[static_cast<std::size_t>(TextureRole::metallicRoughness)] = 0;
    sources.back() = {&quad->mesh, std::span{&linearMaterial, 1}, wrongTransfer};
    try {
        renderer.setSolidScene(sources);
        throw std::logic_error{"Scene accepted an sRGB texture in a linear slot"};
    } catch (const std::runtime_error& error) {
        require(std::string_view{error.what()}.contains("linear DFD"), "Wrong transfer failed for an unexpected reason");
    }
    require(renderer.sceneMemory() == distinct, "Transfer rejection changed the active scene statistics");
    sources.back() = {&quad->mesh, std::span{&emissiveMaterial, 1}, emissive};
    renderer.setSolidScene(sources);
    require(renderer.sceneMemory() == shared, "Renderer could not replace the scene after a transfer rejection");
    renderer.setSolidScene({});
    require(renderer.sceneMemory() == empty, "Clearing the scene retained memory statistics");

    TriangleRenderer limited{adapter, cache, queue, family, format, FrameOutput::transfer, resources, nullptr,
                             Quality::high, single.bytes};
    const auto requireBudgetRejection = [&](std::span<const SolidMeshSource> replacement) {
        try {
            limited.setSolidScene(replacement);
        } catch (const std::length_error&) {
            return;
        }
        throw std::runtime_error{"Scene upload exceeded its allocation byte budget"};
    };
    requireBudgetRejection(sources);
    require(limited.sceneMemory() == empty, "Failed initial upload retained memory statistics");
    limited.setSolidScene(oneSource);
    require(limited.sceneMemory() == single, "Renderer could not upload a scene after a budget rejection");
    requireBudgetRejection(oneSource);
    require(limited.sceneMemory() == single, "Budget rejection changed the active scene statistics");
    limited.setSolidScene({});
    require(limited.sceneMemory() == empty, "Clearing the scene did not release its byte budget");
    limited.setSolidMesh(&oneSource.front());
    requireBudgetRejection(oneSource);
    require(limited.sceneMemory() == empty, "Preview memory leaked into the installed scene statistics");
    limited.setSolidMesh(nullptr);
    limited.setSolidScene(oneSource);
    require(limited.sceneMemory() == single, "Renderer could not reuse the released scene budget");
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
        checkShadowFiltering(renderer);
        checkOcclusion(renderer);
        checkSceneMemory(adapter, cache, device->getQueue(family, 0), family, argv[1]);
    }
    require(validation.errors() == 0, "Vulkan validation failed");
    std::cout << "Vulkan thumbnail alpha, shadow filtering, AO and scene memory checks passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
