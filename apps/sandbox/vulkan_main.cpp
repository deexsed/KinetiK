#include <kinetik/rendering/collider_color.hpp>
#include <kinetik/serialization/kpak.hpp>
#include <kinetik/audio/mixer.hpp>
#include <kinetik/rendering/debug_draw.hpp>
#include <kinetik/rendering/editor_camera.hpp>
#include <kinetik/rendering/quality.hpp>
#include <kinetik/rendering/scene_bounds.hpp>
#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/timings.hpp>
#include <kinetik/rendering/vulkan_validation.hpp>
#include "presentation_target.hpp"
#include <kinetik/serialization/destruction_state.hpp>
#include <kinetik/serialization/map_package.hpp>
#include <kinetik/serialization/mesh.hpp>

#ifdef KINETIK_NETWORK_RUNTIME
#include "match_hud.hpp"
#ifdef KINETIK_ALPHA_CLIENT
#include "feedback.hpp"
#include "frame_window.hpp"
#include "session.hpp"
#include <kinetik/core/file.hpp>
#define SDL_MAIN_HANDLED
#else
#include "duel.hpp"
#include "../../game/bots/depot_driver.hpp"
#endif
#include <kinetik/game/admission.hpp>
#include "network_scene.hpp"
#include "vehicle_camera.hpp"
#include <kinetik/network/client.hpp>
#include <kinetik/rendering/effects.hpp>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_vulkan.h>

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <spanstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace serialization = kinetik::serialization;
using kinetik::core::uuidString;
using kinetik::rendering::EditorCamera;
using kinetik::rendering::SolidMeshInstance;
using kinetik::rendering::SolidMeshSource;
using kinetik::rendering::TriangleRenderer;
using kinetik::rendering::PipelineCache;
using kinetik::rendering::Timings;
using kinetik::rendering::VulkanValidation;
using Clock = std::chrono::steady_clock;

struct SandboxOptions {
#ifdef KINETIK_ALPHA_CLIENT
    const kinetik::client::Match* assignment{};
    kinetik::client::Report* report{};
    std::function<void()> onWindowShown;
#endif
    unsigned frames = 0;
    int width = 960;
    int height = 540;
    unsigned renderPercent = 100;
    bool exercise = false;
    bool benchmarkMatch = false;
    bool validation = true;
    bool debugDraw = false;
    std::filesystem::path resourceDirectory;
    std::filesystem::path mapDirectory;
    std::filesystem::path destructionFile;
    std::filesystem::path music;
    kinetik::rendering::Quality quality = kinetik::rendering::Quality::high;
#ifdef KINETIK_NETWORK_RUNTIME
    std::string endpoint;
    std::filesystem::path lineupPath;
    std::filesystem::path ticketPath;
    bool driver = false;
    bool duel = false;
    kinetik::network::NetworkId vehicle{};
    std::optional<kinetik::core::Uuid> vehicleParts;
    std::vector<kinetik::sandbox::PartRequest> parts;
    std::optional<kinetik::sandbox::HullSurface> hullSurface;
#endif
};

#ifndef KINETIK_ALPHA_CLIENT
SandboxOptions parseOptions(int argc, char** argv)
{
    constexpr auto usage = "Usage: kinetik-sandbox-vulkan [positive-frame-count] [--exercise] [--debug-draw] [--music <wav>] "
                           "[--quality low|medium|high|ultra] [--size WIDTHxHEIGHT] [--render-scale 50..100] [--no-validation] "
                           "[--resources <directory>] [--map <windows-client directory or .kpak> [--destruction <snapshot.kdst>]"
#ifdef KINETIK_NETWORK_RUNTIME
                           " [--connect <ip:port> [--lineup <file> [--ticket <file>]] [--benchmark-match]"
                           " [--driver | --vehicle <network-id> [--duel]]"
                           " [--vehicle-parts <asset-uuid> | --part <instance-uuid>:<chassis-uuid>:<role> ... [--hull-surface clean|dusty|wet]]]"
#endif
                           "]";
    SandboxOptions options;
    bool hasQuality = false;
    bool hasSize = false;
    bool hasScale = false;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument{argv[index]};
        const auto readValue = [&](bool duplicate) {
            if (duplicate || ++index == argc) {
                throw std::runtime_error{usage};
            }
            const std::string_view value{argv[index]};
            if (value.empty() || value.starts_with("--")) {
                throw std::runtime_error{usage};
            }
            return value;
        };
        const auto readPath = [&](std::filesystem::path& path) {
            const auto value = readValue(!path.empty());
            // SDL converts Windows' native command line to UTF-8.
            path = std::u8string{value.begin(), value.end()};
        };
        if (argument == "--resources") {
            readPath(options.resourceDirectory);
        } else if (argument == "--no-validation" && options.validation) {
            options.validation = false;
        } else if (argument == "--render-scale") {
            const auto text = readValue(hasScale);
            const auto end = text.data() + text.size();
            const auto [last, error] = std::from_chars(text.data(), end, options.renderPercent);
            if (error != std::errc{} || last != end || options.renderPercent < 50 || options.renderPercent > 100) {
                throw std::runtime_error{usage};
            }
            hasScale = true;
        } else if (argument == "--size") {
            const auto text = readValue(hasSize);
            const auto separator = text.find('x');
            if (separator == std::string_view::npos) throw std::runtime_error{usage};
            const auto dimension = [&](std::string_view value) {
                int pixels{};
                const auto end = value.data() + value.size();
                const auto [last, error] = std::from_chars(value.data(), end, pixels);
                if (error != std::errc{} || last != end || pixels < 64 || pixels > 4096) {
                    throw std::runtime_error{usage};
                }
                return pixels;
            };
            options.width = dimension(text.substr(0, separator));
            options.height = dimension(text.substr(separator + 1));
            hasSize = true;
        } else if (argument == "--quality") {
            options.quality = kinetik::rendering::parseQuality(readValue(hasQuality));
            hasQuality = true;
        } else if (argument == "--music") {
            readPath(options.music);
        } else if (argument == "--map") {
            readPath(options.mapDirectory);
        } else if (argument == "--destruction") {
            readPath(options.destructionFile);
#ifdef KINETIK_NETWORK_RUNTIME
        } else if (argument == "--lineup") {
            readPath(options.lineupPath);
        } else if (argument == "--ticket") {
            readPath(options.ticketPath);
        } else if (argument == "--benchmark-match" && !options.benchmarkMatch) {
            options.benchmarkMatch = true;
        } else if (argument == "--duel" && !options.duel) {
            options.duel = true;
        } else if (argument == "--connect") {
            options.endpoint = readValue(!options.endpoint.empty());
        } else if (argument == "--hull-surface") {
            using enum kinetik::sandbox::HullSurface;
            const auto preset = readValue(options.hullSurface.has_value());
            if (preset == "clean") options.hullSurface = clean;
            else if (preset == "dusty") options.hullSurface = dusty;
            else if (preset == "wet") options.hullSurface = wet;
            else throw std::invalid_argument{"Expected --hull-surface clean, dusty or wet"};
        } else if (argument == "--vehicle-parts") {
            options.vehicleParts = kinetik::core::parseUuid(readValue(options.vehicleParts.has_value()));
        } else if (argument == "--part") {
            if (options.parts.size() == serialization::maxMapEntities) {
                throw std::runtime_error{"Too many --part bindings"};
            }
            options.parts.push_back(kinetik::sandbox::parsePart(readValue(false)));
        } else if (argument == "--driver" && !options.driver && !options.vehicle) {
            options.driver = true;
        } else if (argument == "--vehicle" && !options.driver && !options.vehicle) {
            const auto value = readValue(false);
            const auto end = value.data() + value.size();
            const auto [last, error] = std::from_chars(value.data(), end, options.vehicle);
            if (error != std::errc{} || last != end || options.vehicle == 0 || options.vehicle > serialization::maxMapEntities) {
                throw std::runtime_error{"--vehicle requires a positive network ID from the map"};
            }
#endif
        } else if (argument == "--exercise" && !options.exercise) {
            options.exercise = true;
        } else if (argument == "--debug-draw" && !options.debugDraw) {
            options.debugDraw = true;
        } else {
            unsigned frames{};
            const auto end = argument.data() + argument.size();
            const auto [last, error] = std::from_chars(argument.data(), end, frames);
            if (options.frames != 0 || error != std::errc{} || last != end || frames == 0) {
                throw std::runtime_error{usage};
            }
            options.frames = frames;
        }
    }
    if (!options.destructionFile.empty() && options.mapDirectory.empty()) {
        throw std::runtime_error{"--destruction requires --map"};
    }
#ifdef KINETIK_NETWORK_RUNTIME
    if ((options.driver || options.vehicle || options.vehicleParts || !options.parts.empty()) && options.endpoint.empty()) {
        throw std::runtime_error{"--driver, --vehicle, --vehicle-parts and --part require --connect"};
    }
    if (!options.ticketPath.empty() && (options.lineupPath.empty() || !options.vehicle)) {
        throw std::runtime_error{"--ticket requires --lineup and --vehicle"};
    }
    if (!options.lineupPath.empty() && (options.endpoint.empty() || options.driver)) {
        throw std::runtime_error{"--lineup requires a connected vehicle or observer"};
    }
    if (options.benchmarkMatch && (options.lineupPath.empty() || options.frames || options.duel ||
                                   options.vehicle != 16 || !options.endpoint.starts_with("127.0.0.1:"))) {
        throw std::runtime_error{"--benchmark-match requires the local depot lineup and vehicle 16 without a frame limit or duel"};
    }
    if (options.duel && ((options.vehicle != 1 && options.vehicle != 2) || !options.endpoint.starts_with("127.0.0.1:"))) {
        throw std::runtime_error{"--duel requires localhost and --vehicle 1 or 2"};
    }
    if (options.hullSurface && !std::ranges::any_of(options.parts, [](const auto& p) { return hullLevel(p.role); })) {
        throw std::invalid_argument{"--hull-surface requires hull part bindings"};
    }
    if (options.vehicleParts && !options.parts.empty()) {
        throw std::runtime_error{"--vehicle-parts and --part cannot be combined"};
    }
    if (!options.endpoint.empty() && (options.mapDirectory.empty() || !options.destructionFile.empty() || options.exercise)) {
        throw std::runtime_error{"--connect requires --map and cannot be combined with --destruction or --exercise"};
    }
#endif
    if (options.exercise && options.frames <= 80) {
        throw std::runtime_error{"--exercise requires a frame count greater than 80"};
    }
    if (options.resourceDirectory.empty()) {
        options.resourceDirectory = kinetik::rendering::defaultTriangleResourceDirectory();
    }
    if (!std::filesystem::is_directory(options.resourceDirectory)) {
        throw std::runtime_error{"The resource path must name an existing directory"};
    }
    options.resourceDirectory = std::filesystem::absolute(options.resourceDirectory);
    return options;
}

#endif

struct ClientMap {
    serialization::MapPackage manifest;
    std::vector<serialization::StaticBox> boxes;
    std::vector<serialization::Mesh> meshes;
    std::vector<serialization::MeshTexture> textures;
    std::vector<std::size_t> visibleMeshes;
    std::vector<SolidMeshInstance> instances;
#ifdef KINETIK_NETWORK_RUNTIME
    std::optional<std::size_t> partsMesh;
    std::vector<kinetik::sandbox::PartBinding> parts;
#endif
    std::optional<kinetik::core::SimulationTicks> destructionTick;
    std::size_t hiddenSegments{};
    kinetik::rendering::DebugDraw colliders;
    std::optional<kinetik::rendering::SceneBox> bounds;

    void drawCollider(kinetik::rendering::DebugDraw& draw, std::size_t index, const serialization::StaticBox& box) const
    {
        const auto color = kinetik::rendering::colliderColor(manifest.bodies[index].motion);
        if (!draw.orientedBox(box.center, box.halfExtents, box.rotation, color)) {
            throw std::runtime_error{"Cannot draw the map collider for " + uuidString(box.id)};
        }
    }

    void upload(TriangleRenderer& renderer) const
    {
        renderer.setLighting(manifest.lighting);
        std::vector<SolidMeshSource> sources;
        sources.reserve(visibleMeshes.size());
        for (const auto index : visibleMeshes) {
            sources.push_back({&meshes[index], manifest.meshes[index].materials, textures});
        }
        renderer.setSolidScene(sources);
        const auto memory = renderer.sceneMemory();
        std::println("scene_memory_bytes={} scene_allocations={} scene_textures={} scene_texture_bytes={} "
                     "scene_decoded_texture_bytes={}", memory.bytes, memory.allocations, memory.textures,
                     memory.textureBytes, memory.decodedTextureBytes);
    }
};

ClientMap loadClientMap(const SandboxOptions& options)
{
    const serialization::MapSource source{options.mapDirectory, serialization::MapTarget::client};
    const auto& destructionFile = options.destructionFile;
    ClientMap map{};
    map.manifest = source.manifest();
    std::optional<serialization::DestructionState> destruction;
    if (!destructionFile.empty()) {
        destruction = serialization::readDestructionState(destructionFile, map.manifest);
        map.destructionTick = destruction->tick;
    }
    static_assert(serialization::maxCollisionBoxes * kinetik::rendering::debugBoxVertices <=
                  kinetik::rendering::maxDebugVertices);
    map.boxes = source.collision().boxes;
    for (std::size_t i = 0; i < map.boxes.size(); ++i) {
        const auto& box = map.boxes[i];
        if (destruction && destruction->destroyed(box.id)) {
            ++map.hiddenSegments;
            continue;
        }
        map.drawCollider(map.colliders, i, box);
    }

    std::vector<kinetik::rendering::SceneBounds> localBounds;
    localBounds.reserve(map.manifest.meshes.size());
    map.meshes.reserve(map.manifest.meshes.size());
    auto remaining = serialization::maxMapClientResourceBytes;
    std::future<std::vector<std::byte>> next;
    for (std::size_t i = 0; i < map.manifest.meshes.size(); ++i) {
        auto bytes = next.valid() ? next.get() : source.mesh(i, remaining);
        remaining -= bytes.size();
        if (i + 1 < map.manifest.meshes.size()) {
            next = source.meshAsync(i + 1, remaining);
        }
        std::ispanstream stream{std::span{reinterpret_cast<char*>(bytes.data()), bytes.size()}};
        auto& mesh = map.meshes.emplace_back(serialization::readMesh(stream));
        auto& bounds = localBounds.emplace_back();
        for (const auto index : mesh.indices) {
            bounds.include(mesh.vertices[index].position);
        }
    }

#ifdef KINETIK_NETWORK_RUNTIME
    map.parts = kinetik::sandbox::resolveParts(map.manifest, options.parts, map.boxes, map.meshes);
#endif
    map.textures.reserve(map.manifest.textures.size());
    for (std::size_t i = 0; i < map.manifest.textures.size(); ++i) {
        auto bytes = source.texture(i, remaining);
        remaining -= bytes.size();
        map.textures.push_back({map.manifest.textures[i].role, std::move(bytes)});
    }

    kinetik::rendering::SceneBounds worldBounds;
    // Verify every packaged resource above, but upload only meshes with surviving instances.
    std::vector<std::optional<std::size_t>> gpuIndices(map.meshes.size());
    const auto uploadIndex = [&](std::size_t index) {
        auto& gpuIndex = gpuIndices[index];
        if (!gpuIndex) {
            gpuIndex = map.visibleMeshes.size();
            map.visibleMeshes.push_back(index);
        }
        return *gpuIndex;
    };
#ifdef KINETIK_NETWORK_RUNTIME
    if (options.vehicleParts) {
        const auto resource = std::ranges::find(map.manifest.meshes, *options.vehicleParts, &serialization::MapMesh::assetId);
        if (resource == map.manifest.meshes.end()) {
            throw std::runtime_error{"--vehicle-parts asset UUID is missing from the map"};
        }
        const auto index = static_cast<std::size_t>(resource - map.manifest.meshes.begin());
        if (!kinetik::sandbox::unitPartsMesh(map.meshes[index])) {
            throw std::runtime_error{"--vehicle-parts requires a centred unit cube with one primitive and twelve triangles"};
        }
        map.partsMesh = uploadIndex(index);
    }
#endif
    map.instances.reserve(map.manifest.instances.size());
    for (const auto& instance : map.manifest.instances) {
        if (destruction && destruction->destroyed(instance.entityId)) {
            continue;
        }
        // The manifest decoder guarantees ascending assets and validates instance references.
        const auto resource = std::ranges::lower_bound(map.manifest.meshes, instance.assetId, {},
                                                       &serialization::MapMesh::assetId);
        const auto index = static_cast<std::size_t>(resource - map.manifest.meshes.begin());
        map.instances.push_back({uploadIndex(index), instance.worldFromModel, instance.finish});
        if (!worldBounds.include(localBounds[index], instance.worldFromModel)) {
            throw std::runtime_error{"Map mesh world coordinates exceed the GPU float range"};
        }
    }
    // Include collider-only entities in the initial view. F3 must not move the camera.
    for (const auto& vertex : map.colliders.vertices()) {
        worldBounds.include(vertex.position);
    }
    map.bounds = worldBounds.box();
    return map;
}

struct Video final {
    Video()
    {
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            throw std::runtime_error{SDL_GetError()};
        }
    }
    ~Video() { SDL_Quit(); }
    Video(const Video&) = delete;
    Video& operator=(const Video&) = delete;
};

constexpr SDL_MouseID exerciseMouse = 0xFFFFFFF0u;

void pushExerciseInput(SDL_WindowID windowId, SDL_EventType type, SDL_Keycode key = SDLK_ESCAPE)
{
    SDL_Event event{};
    event.type = type;
    if (type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        event.button.windowID = windowId;
        event.button.which = exerciseMouse;
        event.button.button = SDL_BUTTON_LEFT;
    } else if (type == SDL_EVENT_KEY_DOWN) {
        event.key.windowID = windowId;
        event.key.key = key;
    } else {
        event.window.windowID = windowId;
    }
    if (!SDL_PushEvent(&event)) {
        throw std::runtime_error{"Could not queue SDL exercise input"};
    }
}

struct Adapter {
    vk::PhysicalDevice device;
    std::uint32_t queueFamily;
    std::uint32_t timestampBits;
};

Adapter selectAdapter(vk::Instance instance, vk::SurfaceKHR surface)
{
    for (const auto device : instance.enumeratePhysicalDevices()) {
        if (device.getProperties().apiVersion < VK_API_VERSION_1_3) {
            continue;
        }
        const auto extensions = device.enumerateDeviceExtensionProperties();
        const auto swapchainAvailable = std::ranges::any_of(extensions, [](const auto& extension) {
            return std::string_view{extension.extensionName.data()} == VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        });
        if (!swapchainAvailable) {
            continue;
        }
        const auto families = device.getQueueFamilyProperties();
        for (std::uint32_t index = 0; index < families.size(); ++index) {
            const auto& family = families[index];
            if ((family.queueFlags & vk::QueueFlagBits::eGraphics) && family.timestampValidBits &&
                device.getSurfaceSupportKHR(index, surface)) {
                return {device, index, family.timestampValidBits};
            }
        }
    }
    throw std::runtime_error{"No Vulkan 1.3 device with swapchain, timestamps and a graphics/present queue"};
}

struct Swapchain {
    vk::Extent2D extent;
    vk::Extent2D output;
    vk::UniqueSwapchainKHR handle;
    std::unique_ptr<TriangleRenderer> renderer;
    std::unique_ptr<kinetik::rendering::OverlayPass> overlay;
    std::vector<kinetik::sandbox::PresentationTarget> images;
};

Swapchain createSwapchain(const Adapter& adapter, PipelineCache& cache, vk::Queue queue, vk::SurfaceKHR surface,
                          vk::Extent2D requested, vk::SwapchainKHR previous,
                          const std::filesystem::path& resourceDirectory,
                          const kinetik::rendering::TriangleMaterials* materials, kinetik::rendering::Quality quality,
                          unsigned percent, bool withOverlay)
{
    const auto device = cache.device();
    const auto capabilities = adapter.device.getSurfaceCapabilitiesKHR(surface);
    const auto formats = adapter.device.getSurfaceFormatsKHR(surface);
    if (formats.empty() || !(capabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eColorAttachment)) {
        throw std::runtime_error{"Surface does not support a color attachment swapchain"};
    }
    const auto selected = std::ranges::find_if(formats, [](const auto& format) {
        return (format.format == vk::Format::eB8G8R8A8Srgb || format.format == vk::Format::eR8G8B8A8Srgb) &&
               format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
    });
    if (selected == formats.end()) {
        throw std::runtime_error{"Surface has no 8-bit sRGB presentation format"};
    }
    const auto format = *selected;
    auto extent = capabilities.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = std::clamp(requested.width, capabilities.minImageExtent.width,
                                  capabilities.maxImageExtent.width);
        extent.height = std::clamp(requested.height, capabilities.minImageExtent.height,
                                   capabilities.maxImageExtent.height);
    }
    auto imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount != 0) {
        imageCount = std::min(imageCount, capabilities.maxImageCount);
    }
    const std::array alphaModes{vk::CompositeAlphaFlagBitsKHR::eOpaque,
                                vk::CompositeAlphaFlagBitsKHR::ePreMultiplied,
                                vk::CompositeAlphaFlagBitsKHR::ePostMultiplied,
                                vk::CompositeAlphaFlagBitsKHR::eInherit};
    const auto alpha = std::ranges::find_if(alphaModes, [&](auto mode) {
        return static_cast<bool>(capabilities.supportedCompositeAlpha & mode);
    });
    if (alpha == alphaModes.end()) {
        throw std::runtime_error{"Surface reports no composite alpha mode"};
    }
    Swapchain result{};
    result.output = extent;
    const auto scale = [percent](std::uint32_t value) {
        return std::max(1u, static_cast<std::uint32_t>((std::uint64_t{value} * percent + 50) / 100));
    };
    result.extent = vk::Extent2D{scale(extent.width), scale(extent.height)};
    const bool scaled = result.extent != extent;
    if (scaled) {
        constexpr auto blit = vk::FormatFeatureFlagBits::eBlitSrc | vk::FormatFeatureFlagBits::eBlitDst |
                              vk::FormatFeatureFlagBits::eSampledImageFilterLinear;
        if (!(capabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eTransferDst) ||
            (adapter.device.getFormatProperties(format.format).optimalTilingFeatures & blit) != blit) {
            throw std::runtime_error{"The presentation surface does not support filtered render scaling"};
        }
    }
    vk::ImageUsageFlags usage = scaled ? vk::ImageUsageFlagBits::eTransferDst : vk::ImageUsageFlagBits::eColorAttachment;
    if (withOverlay) usage |= vk::ImageUsageFlagBits::eColorAttachment;
    result.handle = device.createSwapchainKHRUnique(
        {{}, surface, imageCount, format.format, format.colorSpace, extent, 1,
         usage, vk::SharingMode::eExclusive, {},
         capabilities.currentTransform, *alpha, vk::PresentModeKHR::eFifo, true, previous});
    using kinetik::rendering::FrameOutput;
    const auto output = scaled ? FrameOutput::transfer : withOverlay ? FrameOutput::overlay : FrameOutput::present;
    if (withOverlay) {
        result.overlay = std::make_unique<kinetik::rendering::OverlayPass>(adapter.device, cache, format.format,
                                                                          scaled, resourceDirectory);
    }
    result.renderer = std::make_unique<TriangleRenderer>(adapter.device, cache, queue, adapter.queueFamily, format.format,
                                                         output, resourceDirectory, materials, quality);
    for (const auto image : device.getSwapchainImagesKHR(*result.handle)) {
        result.images.emplace_back(adapter.device, device, image, format.format, result.extent, result.output,
                                   *result.renderer, result.overlay.get());
    }
    std::println("render_extent={}x{}", result.extent.width, result.extent.height);
    std::cout << "swapchain=" << extent.width << 'x' << extent.height << " images=" << result.images.size()
              << " format=" << vk::to_string(format.format) << " present=FIFO samples=4\n";
    return result;
}

struct DrainDevice final {
    explicit DrainDevice(vk::Device device) : device_{device} {}
    ~DrainDevice() { vkDeviceWaitIdle(device_); }
    DrainDevice(const DrainDevice&) = delete;
    DrainDevice& operator=(const DrainDevice&) = delete;
private:
    vk::Device device_;
};

unsigned runWindow(SDL_Window* window, vk::Instance instance, vk::SurfaceKHR surface, const SandboxOptions& options,
                   const ClientMap* map)
{
    const auto frameLimit = options.frames;
    const auto exercise = options.exercise;
    const auto& resourceDirectory = options.resourceDirectory;
    const auto adapter = selectAdapter(instance, surface);
    const auto properties = adapter.device.getProperties();
    const auto version = properties.apiVersion;
    std::cout << "gpu=" << properties.deviceName.data()
              << " api=" << VK_API_VERSION_MAJOR(version) << '.' << VK_API_VERSION_MINOR(version)
              << '.' << VK_API_VERSION_PATCH(version) << " driver_raw=" << properties.driverVersion
              << " max_image_2d=" << properties.limits.maxImageDimension2D
              << " timestamp_period_ns=" << properties.limits.timestampPeriod
              << " timestamp_bits=" << adapter.timestampBits << " family=" << adapter.queueFamily
              << " extension=VK_KHR_swapchain optional_features=none\n";

    constexpr float priority = 1.0f;
    const vk::DeviceQueueCreateInfo queueInfo{{}, adapter.queueFamily, 1, &priority};
    constexpr auto swapchainExtension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    auto device = adapter.device.createDeviceUnique({{}, queueInfo, {}, swapchainExtension});
    PipelineCache pipelineCache{*device};
    const auto queue = device->getQueue(adapter.queueFamily, 0);
    std::optional<kinetik::rendering::TriangleMaterials> materials;
    if (!map) {
        materials.emplace(adapter.device, *device, queue, adapter.queueFamily, resourceDirectory);
    }
    const auto pool = device->createCommandPoolUnique(
        {vk::CommandPoolCreateFlagBits::eResetCommandBuffer, adapter.queueFamily});
    const auto buffers = device->allocateCommandBuffersUnique({*pool, vk::CommandBufferLevel::ePrimary, 1});
    const auto commands = *buffers.front();
    const auto acquired = device->createSemaphoreUnique({});
    const auto fence = device->createFenceUnique({});
    const auto queries = device->createQueryPoolUnique({{}, vk::QueryType::eTimestamp, 2});
    std::optional<Swapchain> swapchain;
    const DrainDevice drain{*device};

    auto previousFrame = Clock::now();
    bool rebuild = true;
    bool quit = false;
    bool focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
    bool exerciseKey = false;
    unsigned exerciseClicks = 0;
    unsigned debugToggles = 0;
    unsigned colliderFrames = 0;
    bool debugDraw = options.debugDraw;
    bool withOverlay = false;
    const auto windowId = SDL_GetWindowID(window);
    unsigned rendered = 0;
    kinetik::rendering::SolidDrawStats lastFrame;
    constexpr auto measurement = std::chrono::seconds{300};
    const std::size_t limit = options.benchmarkMatch ? 1024 * measurement.count() : Timings::capacity;
    Timings frameMs{limit}, cpuMs{limit}, gpuMs{limit};
    Timings prepareMs{limit}, acquireMs{limit}, presentMs{limit}, fenceMs{limit}, readbackMs{limit};
    std::optional<Clock::time_point> matchStart, captureStart;
    constexpr unsigned warmupFrames = 30;
    struct SlowFrame {
        unsigned frame;
        double total, prepare, acquire, recordSubmit, present, fence, readback, gpu;
    };
    std::vector<SlowFrame> slowFrames;
    slowFrames.reserve(std::min<std::size_t>(frameLimit, Timings::capacity));
    const auto tickMask = UINT64_MAX >> (64 - adapter.timestampBits);
    std::optional<Clock::time_point> restoreAt;
    EditorCamera mapCamera;
    std::array<float, 16> mapViewProjection{};
    if (map && map->bounds && map->bounds->centre != std::array<float, 3>{} && !mapCamera.frame(map->bounds->centre)) {
        throw std::runtime_error{"Map centre is outside the editor camera's supported range"};
    }
#ifdef KINETIK_NETWORK_RUNTIME
    std::optional<kinetik::network::Client> client;
    kinetik::sandbox::NetworkScene scene;
    const auto quality = kinetik::rendering::qualitySettings(options.quality);
    kinetik::rendering::DestructionEffects effects{quality.particleLimit, quality.decalLimit, quality.debrisLimit,
                                                  map ? map->manifest.lighting : kinetik::world::Lighting{}};
    std::size_t peakDebrisTriangles{};
    kinetik::sandbox::VehicleCamera vehicleCamera;
    bool announcedFrame = false;
    auto previousSample = Clock::now();
#ifndef KINETIK_ALPHA_CLIENT
    auto nextReport = Clock::now();
#endif
    kinetik::network::NetworkId seat{};
    std::optional<kinetik::game::Lineup> lineup;
    std::string profileTitle;
    std::uint64_t viewSnapshot{};
    kinetik::sandbox::MatchDisplay matchDisplay;
#ifdef KINETIK_ALPHA_CLIENT
    std::optional<kinetik::client::Feedback> feedback;
    kinetik::client::FrameWindow frameWindow;
    try { feedback.emplace(); }
    catch (const std::runtime_error&) { std::cerr << "Audio device unavailable\n"; }
#else
    kinetik::sandbox::DuelDriver duel;
    kinetik::game::DepotDriver depot;
#endif
    std::optional<Clock::time_point> duelEnd;
    std::optional<kinetik::sandbox::MatchView> match;
    bool hudDirty = false;
#ifdef KINETIK_ALPHA_CLIENT
    constexpr auto controlsTitle = "KinetiK — Team Deathmatch";
#else
    const auto controlsTitle = options.vehicle
        ? "KinetiK - WASD: drive | Shift: brake | Q/E: rotate pod | Space: interact | F3: colliders"
        : options.driver ? "KinetiK - Driver | A/D or arrows: move | Space: interact | F3: colliders"
                         : "KinetiK - Spectator | F3: colliders";
#endif
    if (!options.endpoint.empty()) {
        seat = options.driver ? kinetik::network::Roster{map->manifest}.seat : options.vehicle;
        if (options.driver && !seat) {
            throw std::runtime_error{"--driver requires a kinematic body"};
        }
        if (options.vehicle) {
            if (seat > map->manifest.entityIds.size()) {
                throw std::runtime_error{"Unknown vehicle network ID"};
            }
            const auto& id = map->manifest.entityIds[seat - 1];
            const auto body = std::ranges::find(map->manifest.bodies, id, &serialization::MapBody::entityId);
            if (body == map->manifest.bodies.end() || body->motion != kinetik::world::MotionType::dynamic) {
                throw std::runtime_error{"--vehicle requires a dynamic chassis"};
            }
        }
        kinetik::network::SessionContent content;
#ifdef KINETIK_ALPHA_CLIENT
        {
            lineup = kinetik::game::parseLineup(options.assignment->lineup, map->manifest);
            content.revision = kinetik::game::proofFor(*lineup, options.assignment->ticket);
#else
        if (!options.lineupPath.empty()) {
            lineup = kinetik::game::loadLineup(options.lineupPath, map->manifest);
            content.revision = options.ticketPath.empty() ? lineup->sessionRevision
                : kinetik::game::ticketProof(options.ticketPath, *lineup);
#endif
            if (seat) {
                const auto& profile = lineup->driver(map->manifest, seat);
                content.maxSpeed = profile.tuning.maxSpeed;
                profileTitle = std::format(" | {} ({})", profile.name, profile.role());
            }
        }
        client.emplace(map->manifest, options.endpoint.c_str(), seat, content);
        if (!SDL_SetWindowTitle(window, options.benchmarkMatch ? "KinetiK | Автозамер | Подключение" : controlsTitle)) {
            throw std::runtime_error{SDL_GetError()};
        }
    }
#endif
    std::optional<kinetik::audio::Mixer> audio;
    if (!options.music.empty()) {
        audio.emplace();
        audio->playMusic(options.music);
    }
    while (!quit) {
#ifdef KINETIK_NETWORK_RUNTIME
        bool interact = false;
#endif
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                quit = true;
                break;
            }
            if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                focused = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
#ifdef KINETIK_NETWORK_RUNTIME
                interact = false;
#endif
            }
#ifdef KINETIK_NETWORK_RUNTIME
            if (focused && event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_SPACE &&
                !event.key.repeat) {
                interact = true;
            }
#endif
            if (focused && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_LEFT) {
                if (event.button.which == exerciseMouse) {
                    ++exerciseClicks;
                } else {
                    std::cout << "viewport_click x=" << event.button.x << " y=" << event.button.y << '\n';
                }
            }
            if (focused && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
                exerciseKey = exercise && rendered >= frameLimit;
                quit = true;
                break;
            }
#ifndef KINETIK_ALPHA_CLIENT
            if (focused && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F3 && !event.key.repeat) {
                debugDraw = !debugDraw;
                ++debugToggles;
            }
#endif
            rebuild |= event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                       event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED ||
                       event.type == SDL_EVENT_WINDOW_RESTORED;
        }
        if (quit || (frameLimit != 0 && rendered >= frameLimit)) {
            break;
        }
#ifdef KINETIK_NETWORK_RUNTIME
        if (client) {
            kinetik::physics::VehicleControl control;
            if (duelEnd && Clock::now() >= *duelEnd) break;
#ifndef KINETIK_ALPHA_CLIENT
            if (options.benchmarkMatch) {
                control.brake = 1;
                if (captureStart && client->ready() && scene.generation && scene.visibleBoxes.size() + 8 == map->boxes.size()) {
                    control = depot.drive(client->latest(), seat);
                }
            } else if (options.duel) {
                if (client->ready()) control = duel.drive(client->latest(), seat);
            } else
#endif
            if (focused && (options.driver || options.vehicle)) {
                const auto* keys = SDL_GetKeyboardState(nullptr);
                const auto axis = [](bool positive, bool negative) {
                    return static_cast<float>(positive) - static_cast<float>(negative);
                };
                const bool right = keys[SDL_SCANCODE_D] || keys[SDL_SCANCODE_RIGHT];
                const bool left = keys[SDL_SCANCODE_A] || keys[SDL_SCANCODE_LEFT];
                const bool forward = keys[SDL_SCANCODE_W] || keys[SDL_SCANCODE_UP];
                const bool back = keys[SDL_SCANCODE_S] || keys[SDL_SCANCODE_DOWN];
                if (options.vehicle) {
                    control.brake = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT] ? 1.0F : 0.0F;
                    control.throttle = control.brake > 0 ? 0.0F : axis(forward, back);
                    control.steering = axis(right, left);
                    control.turret = axis(keys[SDL_SCANCODE_E], keys[SDL_SCANCODE_Q]);
                } else {
                    control.throttle = axis(right || forward, left || back);
                }
                control.interact = client->ready() && interact;
            }
            client->update(control);
#ifndef KINETIK_ALPHA_CLIENT
            if (Clock::now() >= nextReport) {
                std::println("{}", client->diagnostics());
                nextReport = Clock::now() + std::chrono::seconds{1};
            }
#endif
            // A late joiner must never see the intact map before the initial state.
            if (!client->ready()) {
                SDL_Delay(2);
                continue;
            }
            const auto& snapshot = client->displaySnapshot();
            if (snapshot.sequence != viewSnapshot) {
                viewSnapshot = snapshot.sequence;
                const auto next = matchDisplay.update(snapshot, seat);
                if (options.benchmarkMatch && next) {
                    if (!matchStart && next->phase == kinetik::network::MatchPhase::playing) {
                        matchStart = Clock::now();
                    }
                    if (next->phase == kinetik::network::MatchPhase::finished) {
                        throw std::runtime_error{"Match ended before the benchmark completed"};
                    }
                }
#ifdef KINETIK_ALPHA_CLIENT
                if (feedback && next) feedback->update(next->feedback);
                constexpr bool closeOnResult = true;
#else
                const bool closeOnResult = options.duel;
#endif
                if (closeOnResult && !duelEnd && next && next->phase == kinetik::network::MatchPhase::finished) {
#ifndef KINETIK_ALPHA_CLIENT
                    std::println("duel_final={}:{} result={}", next->scores[0], next->scores[1], matchResult(*next));
#endif
                    duelEnd = Clock::now() + std::chrono::seconds{5};
                }
                if (next != match) {
                    rebuild |= next.has_value() != withOverlay;
                    match = next;
                    withOverlay = match.has_value();
                    hudDirty = withOverlay;
                    auto title = (match ? kinetik::sandbox::matchTitle(*match) : std::string{controlsTitle}) + profileTitle;
                    if (options.benchmarkMatch && match) {
                        using Seconds = std::chrono::seconds;
                        const auto deadline = captureStart.value_or(matchStart.value_or(Clock::now()) + Seconds{60}) + measurement;
                        const auto left = std::max(Seconds{0}, std::chrono::ceil<Seconds>(deadline - Clock::now())).count();
                        title = std::format("KinetiK | Автозамер 1080p Low | {} | До конца {}:{:02}",
                                            captureStart ? "Запись" : "Прогрев", left / 60, left % 60);
                    }
                    if (!SDL_SetWindowTitle(window, title.c_str())) throw std::runtime_error{SDL_GetError()};
                }
            }
        }
#endif
        if (restoreAt && Clock::now() >= *restoreAt) {
            if (!SDL_RestoreWindow(window)) {
                throw std::runtime_error{SDL_GetError()};
            }
            restoreAt.reset();
        }
        int width{}, height{};
        if (!SDL_GetWindowSizeInPixels(window, &width, &height)) {
            throw std::runtime_error{SDL_GetError()};
        }
        if (width <= 0 || height <= 0 || (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) {
            SDL_Delay(16);
            continue;
        }
        std::span<const SolidMeshInstance> instances;
        std::span<const kinetik::rendering::DebugVertex> guides;
        std::span<const kinetik::rendering::DebugVertex> effectVertices;
        if (map) {
            instances = map->instances;
        }
        if (debugDraw) {
            guides = map ? map->colliders.vertices() : kinetik::rendering::triangleSceneDebugVertices();
        }
        if (rebuild) {
            device->waitIdle();
            std::cout << "display_scale=" << SDL_GetWindowDisplayScale(window)
                      << " pixel_density=" << SDL_GetWindowPixelDensity(window) << '\n';
            auto next = createSwapchain(adapter, pipelineCache, queue, surface,
                {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)},
                swapchain ? *swapchain->handle : vk::SwapchainKHR{}, resourceDirectory,
                materials ? &*materials : nullptr, options.quality, options.renderPercent, withOverlay);
            if (map) {
                map->upload(*next.renderer);
                const auto aspect = static_cast<float>(next.extent.width) / static_cast<float>(next.extent.height);
                if (map->bounds) {
                    (void)mapCamera.frameBox(*map->bounds, aspect);
                }
                mapViewProjection = mapCamera.viewProjection(aspect);
                next.renderer->setShadowPivot(mapCamera.pivot());
            }
            swapchain.emplace(std::move(next));
#ifdef KINETIK_NETWORK_RUNTIME
            hudDirty = withOverlay;
#endif
            rebuild = false;
            previousFrame = Clock::now();
        }
#ifdef KINETIK_NETWORK_RUNTIME
        if (client) {
            scene.synchronize(map->manifest, map->boxes, map->instances, client->generation(),
                              [&](const auto& id) { return client->destroyed(id); }, map->parts);
            const auto actors = client->sample();
            scene.apply(actors, map->partsMesh, lineup ? &*lineup : nullptr);
            const auto aspect = static_cast<float>(swapchain->extent.width) / static_cast<float>(swapchain->extent.height);
            const auto now = Clock::now();
            if (!options.driver && vehicleCamera.update(actors, options.vehicle, scene, aspect,
                                                        std::chrono::duration<double>(now - previousSample).count())) {
                mapViewProjection = vehicleCamera.viewProjection(aspect);
                swapchain->renderer->setShadowPivot(vehicleCamera.pivot());
            }
            previousSample = now;
            instances = scene.present(actors, now, quality, mapViewProjection,
                static_cast<float>(swapchain->extent.width), static_cast<float>(swapchain->extent.height),
                options.hullSurface.value_or(kinetik::sandbox::HullSurface::clean));
            scene.emitEffects(effects, now, map->manifest);
            effectVertices = scene.withTrails(effects.vertices(now, mapViewProjection), actors, now, quality,
                                              mapViewProjection);
            peakDebrisTriangles = std::max(peakDebrisTriangles, effects.debrisTriangles());
            if (debugDraw) {
                scene.colliders.clear();
                for (const auto index : scene.visibleBoxes) {
                    map->drawCollider(scene.colliders, index, scene.boxes[index]);
                }
                guides = scene.colliders.vertices();
            }
        }
#endif

#ifdef TRACY_ENABLE
        ZoneScopedN("Sandbox frame");
#endif
        std::uint32_t index{};
        const auto acquiring = Clock::now();
        const auto acquireResult = device->acquireNextImageKHR(*swapchain->handle, UINT64_MAX,
                                                               *acquired, {}, &index);
        if (acquireResult == vk::Result::eErrorOutOfDateKHR) {
            rebuild = true;
            continue;
        }
        if (acquireResult != vk::Result::eSuccess && acquireResult != vk::Result::eSuboptimalKHR) {
            throw std::runtime_error{vk::to_string(acquireResult)};
        }

        const auto begin = Clock::now();
        commands.reset();
        commands.begin({vk::CommandBufferUsageFlagBits::eOneTimeSubmit});
        commands.resetQueryPool(*queries, 0, 2);
        commands.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, *queries, 0);
        const auto& target = swapchain->images.at(index);
        if (map) {
            lastFrame = swapchain->renderer->record(commands, target.framebuffer, swapchain->extent,
                                                     mapViewProjection, guides, instances, effectVertices);
            if (!guides.empty()) {
                ++colliderFrames;
            }
        } else {
            swapchain->renderer->record(commands, target.framebuffer, swapchain->extent, guides);
        }
        target.resolve(commands, swapchain->extent, swapchain->output);
#ifdef KINETIK_NETWORK_RUNTIME
        if (swapchain->overlay) {
            if (hudDirty) {
                const auto output = swapchain->output;
                const auto triangles = kinetik::sandbox::matchHud(*match, output.width, output.height,
                                                                  SDL_GetWindowDisplayScale(window));
                swapchain->overlay->upload(commands, triangles);
                hudDirty = false;
            }
            swapchain->overlay->record(commands, *target.overlayFramebuffer, swapchain->output);
        }
#endif
        commands.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *queries, 1);
        commands.end();
        const vk::PipelineStageFlags waitStage = target.scaled ? vk::PipelineStageFlagBits::eTransfer
                                                               : vk::PipelineStageFlagBits::eColorAttachmentOutput;
        queue.submit(vk::SubmitInfo{*acquired, waitStage, commands, *target.rendered}, *fence);
        const auto submit = Clock::now();
        const bool exerciseShutdown = exercise && rendered + 1 == frameLimit;
        if (exerciseShutdown) {
            std::cout << "shutdown_fence_pending=" << (device->getFenceStatus(*fence) == vk::Result::eNotReady)
                      << '\n';
        }

        const vk::PresentInfoKHR present{*target.rendered, *swapchain->handle, index};
        const auto presented = queue.presentKHR(&present);
        if (presented != vk::Result::eSuccess && presented != vk::Result::eSuboptimalKHR &&
            presented != vk::Result::eErrorOutOfDateKHR) {
            throw std::runtime_error{vk::to_string(presented)};
        }
        rebuild = acquireResult == vk::Result::eSuboptimalKHR || presented != vk::Result::eSuccess;
#ifdef KINETIK_NETWORK_RUNTIME
        if (client && !announcedFrame && presented != vk::Result::eErrorOutOfDateKHR) {
            std::cout << "network_frame_ready=1" << std::endl;
            announcedFrame = true;
        }
#endif
        if (exerciseShutdown) {
            ++rendered;
            pushExerciseInput(windowId, SDL_EVENT_WINDOW_FOCUS_LOST);
            pushExerciseInput(windowId, SDL_EVENT_MOUSE_BUTTON_DOWN);
            pushExerciseInput(windowId, SDL_EVENT_WINDOW_FOCUS_GAINED);
            pushExerciseInput(windowId, SDL_EVENT_MOUSE_BUTTON_DOWN);
            pushExerciseInput(windowId, SDL_EVENT_KEY_DOWN);
            continue;
        }
        const auto beforeFence = Clock::now();
        if (device->waitForFences(*fence, true, UINT64_MAX) != vk::Result::eSuccess) {
            throw std::runtime_error{"Vulkan frame fence wait failed"};
        }
        const auto afterFence = Clock::now();
        device->resetFences(*fence);
        const auto timestamps = device->getQueryPoolResults<std::uint64_t>(
            *queries, 0, 2, 2 * sizeof(std::uint64_t), sizeof(std::uint64_t),
            vk::QueryResultFlagBits::e64);
        if (timestamps.result != vk::Result::eSuccess) {
            throw std::runtime_error{"Vulkan timestamp query failed"};
        }
        const auto end = Clock::now();
        ++rendered;
        if (rendered == warmupFrames && map) {
            std::cout << "warmup_complete=1" << std::endl;
        }
#ifdef KINETIK_ALPHA_CLIENT
        if (options.assignment->diagnostics && match && match->phase == kinetik::network::MatchPhase::playing)
            frameWindow.record(end);
#else
        const bool capture = options.benchmarkMatch ? captureStart.has_value() : rendered > warmupFrames && !rebuild;
        if (capture && frameMs.size() < limit) {
            using Milliseconds = std::chrono::duration<double, std::milli>;
            const auto elapsed = (timestamps.value[1] - timestamps.value[0]) & tickMask;
            const double total = Milliseconds{end - previousFrame}.count();
            const double prepare = Milliseconds{acquiring - previousFrame}.count();
            const double acquire = Milliseconds{begin - acquiring}.count();
            const double recordSubmit = Milliseconds{submit - begin}.count();
            const double presentTime = Milliseconds{beforeFence - submit}.count();
            const double wait = Milliseconds{afterFence - beforeFence}.count();
            const double readback = Milliseconds{end - afterFence}.count();
            const double gpu = static_cast<double>(elapsed) * properties.limits.timestampPeriod / 1'000'000.0;
            frameMs.add(total);
            prepareMs.add(prepare);
            acquireMs.add(acquire);
            cpuMs.add(recordSubmit);
            presentMs.add(presentTime);
            fenceMs.add(wait);
            readbackMs.add(readback);
            gpuMs.add(gpu);
            if (total > 16.67) {
                slowFrames.push_back({rendered, total, prepare, acquire, recordSubmit, presentTime, wait, readback, gpu});
            }
        }
        if (captureStart) {
            if (end - *captureStart >= measurement) {
                std::println("benchmark_elapsed_ms={}", std::chrono::duration<double, std::milli>{end - *captureStart}.count());
                break;
            }
            if (frameMs.size() == limit) {
                throw std::runtime_error{"Match benchmark exceeded the sample limit"};
            }
        } else if (matchStart && end - *matchStart >= std::chrono::seconds{60}) {
            captureStart = end;
            std::cout << "benchmark_started=1" << std::endl;
        }
#endif
        previousFrame = end;
        if (exercise && (rendered == 24 || rendered == 32)) {
            pushExerciseInput(windowId, SDL_EVENT_WINDOW_FOCUS_GAINED);
            pushExerciseInput(windowId, SDL_EVENT_KEY_DOWN, SDLK_F3);
        }
        if (exercise && rendered == 40 && !SDL_SetWindowSize(window, 720, 420)) {
            throw std::runtime_error{SDL_GetError()};
        }
        if (exercise && rendered == 80) {
            if (!SDL_MinimizeWindow(window)) {
                throw std::runtime_error{SDL_GetError()};
            }
            restoreAt = Clock::now() + std::chrono::milliseconds{500};
        }
#ifdef TRACY_ENABLE
        FrameMark;
#endif
    }
    if (exercise) {
        std::cout << "input_accepted_clicks=" << exerciseClicks << " input_escape=" << exerciseKey << '\n';
        std::cout << "input_debug_toggles=" << debugToggles << '\n';
        if (exerciseClicks != 1 || !exerciseKey || debugToggles != 2 || debugDraw != options.debugDraw) {
            throw std::runtime_error{"SDL input exercise failed"};
        }
        if (map) {
            std::println("collider_frames={} collider_vertices={}", colliderFrames, map->colliders.vertices().size());
            const auto expected = map->colliders.vertices().empty() ? 0u : (options.debugDraw ? rendered - 8 : 8);
            if (colliderFrames != expected) {
                throw std::runtime_error{"F3 did not toggle the collision overlay on the expected frames"};
            }
        }
    }
#ifdef KINETIK_NETWORK_RUNTIME
    if (client) {
#ifndef KINETIK_ALPHA_CLIENT
        std::println("peak_debris_triangles={}", peakDebrisTriangles);
        std::println("{} visible_colliders={} hidden_segments={}", client->diagnostics(), scene.visibleBoxes.size(),
                     scene.generation ? map->boxes.size() - scene.visibleBoxes.size() : 0);
#endif
        if (!client->leave()) {
            std::cerr << "Server did not confirm session exit in time\n";
        }
    }
#endif
#ifdef KINETIK_ALPHA_CLIENT
    *options.report = {frameWindow.frames(), frameWindow.p95Us(), duelEnd.has_value()};
#else
    if (map) {
        std::println("frames={} rendered_meshes={} rendered_instances={} draw_calls_per_frame={} triangles_per_frame={}",
                     rendered, lastFrame.meshes, lastFrame.instances, lastFrame.draws, lastFrame.triangles);
        std::println("shadow_draws={} shadow_triangles={}", lastFrame.shadowDraws, lastFrame.shadowTriangles);
    }
    std::println("pipelines_created={} pipeline_feedback={} pipeline_cache_hits={}",
                 pipelineCache.created(), pipelineCache.reported(), pipelineCache.hits());
    frameMs.report("frame");
    prepareMs.report("prepare");
    acquireMs.report("acquire");
    cpuMs.report("cpu_record_submit");
    presentMs.report("present");
    fenceMs.report("fence_wait");
    readbackMs.report("readback");
    gpuMs.report("gpu");
    std::println("frames_over_budget={}", slowFrames.size());
    for (const auto& sample : slowFrames) {
        std::println("slow_frame={} total_ms={:.5f} prepare_ms={:.5f} acquire_ms={:.5f} "
                     "cpu_record_submit_ms={:.5f} present_ms={:.5f} fence_wait_ms={:.5f} readback_ms={:.5f} gpu_ms={:.5f}",
                     sample.frame, sample.total, sample.prepare, sample.acquire, sample.recordSubmit,
                     sample.present, sample.fence, sample.readback, sample.gpu);
    }
#endif
    return rendered;
}

std::optional<unsigned> runSandbox(const SandboxOptions& options, const ClientMap* map)
{
    const Video video;
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{
        SDL_CreateWindow(map ? "KinetiK - Map" : "KinetiK - Vulkan triangle", options.width, options.height,
                         SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                             SDL_WINDOW_HIDDEN | (options.benchmarkMatch ? SDL_WINDOW_NOT_FOCUSABLE : 0)),
        SDL_DestroyWindow};
    if (!window) {
        throw std::runtime_error{SDL_GetError()};
    }
    const auto primary = SDL_GetPrimaryDisplay();
    if (!primary) {
        throw std::runtime_error{SDL_GetError()};
    }
    const auto centered = SDL_WINDOWPOS_CENTERED_DISPLAY(primary);
    int x = centered;
#ifdef KINETIK_NETWORK_RUNTIME
    if (options.duel) {
        SDL_Rect area{};
        if (!SDL_GetDisplayUsableBounds(primary, &area)) throw std::runtime_error{SDL_GetError()};
        x = area.x + area.w * (options.vehicle == 1 ? 1 : 3) / 4 - options.width / 2;
    }
#endif
    if (!SDL_SetWindowPosition(window.get(), x, centered)) {
        throw std::runtime_error{SDL_GetError()};
    }
    if (!SDL_ShowWindow(window.get())) {
        throw std::runtime_error{SDL_GetError()};
    }
#ifdef KINETIK_ALPHA_CLIENT
    options.onWindowShown();
#endif
    std::cout << "display=" << SDL_GetDisplayForWindow(window.get())
              << " primary_display=" << SDL_GetPrimaryDisplay() << '\n';
    std::uint32_t count{};
    const auto required = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!required) {
        throw std::runtime_error{SDL_GetError()};
    }
    std::vector<const char*> extensions(required, required + count);
    std::vector<const char*> layers;
    if (options.validation) {
        extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        layers.push_back("VK_LAYER_KHRONOS_validation");
    }
    const vk::ApplicationInfo appInfo{"KinetiK Sandbox", 0, "KinetiK", 0, VK_API_VERSION_1_3};
    auto instance = vk::createInstanceUnique({{}, &appInfo, layers, extensions});
    std::optional<VulkanValidation> validation;
    if (options.validation) validation.emplace(*instance);
    unsigned rendered;
    {
        VkSurfaceKHR rawSurface{};
        if (!SDL_Vulkan_CreateSurface(window.get(), *instance, nullptr, &rawSurface)) {
            throw std::runtime_error{SDL_GetError()};
        }
        const vk::UniqueSurfaceKHR surface{vk::SurfaceKHR{rawSurface}, {*instance}};
        rendered = runWindow(window.get(), *instance, *surface, options, map);
    }
    if (!validation) {
        std::cout << "validation=disabled\n";
        return rendered;
    }
    const auto errors = validation->errors();
    std::cout << "validation_errors=" << errors << '\n';
    if (errors != 0) {
        return std::nullopt;
    }
    return rendered;
}

} // namespace

#ifdef KINETIK_ALPHA_CLIENT
kinetik::client::Report kinetik::client::play(const Match& match, std::function<void()> onWindowShown)
{
    SDL_SetMainReady();
    Report report;
    SandboxOptions options;
    options.assignment = &match;
    options.onWindowShown = std::move(onWindowShown);
    options.report = &report;
    options.validation = false;
    options.width = 1920;
    options.height = 1080;
    options.quality = rendering::Quality::low;
    options.resourceDirectory = match.root / "phase1-client";
    const auto arena = match.root / "maps" / match.map;
    options.mapDirectory = arena / "windows-client.kpak";
    options.endpoint = match.endpoint;
    options.vehicle = match.seat;
    const auto parts = core::readBoundedFile(arena / "vehicle-parts.txt",1,128*1024);
    if (!parts) throw std::runtime_error{"Vehicle parts unavailable"};
    std::ispanstream lines{std::span{reinterpret_cast<const char*>(parts->data()),parts->size()}};
    for (std::string line; std::getline(lines,line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (!line.empty()) options.parts.push_back(sandbox::parsePart(line));
    }
    const auto map = loadClientMap(options);
    if (serialization::revisionHex(map.manifest.revision) != match.revision ||
        !runSandbox(options,&map)) throw std::runtime_error{"Cannot start assigned match"};
    return report;
}
#else
int main(int argc, char** argv)
{
    try {
        const auto options = parseOptions(argc, argv);
        const auto map = options.mapDirectory.empty() ? std::nullopt
            : std::optional{loadClientMap(options)};
        const auto resourceDirectoryUtf8 = options.resourceDirectory.u8string();
        std::println("resource_directory={}", reinterpret_cast<const char*>(resourceDirectoryUtf8.c_str()));
        const auto rendered = runSandbox(options, map ? &*map : nullptr);
        if (!rendered) {
            return EXIT_FAILURE;
        }
        if (map) {
            std::println("map={} revision={}", uuidString(map->manifest.mapId),
                         serialization::revisionHex(map->manifest.revision));
            if (map->destructionTick) {
                std::println("destruction_tick={} hidden_segments={} visible_colliders={}", map->destructionTick->count(),
                             map->hiddenSegments, map->colliders.vertices().size() / kinetik::rendering::debugBoxVertices);
            }
            for (const auto& entity : map->manifest.entityIds) {
                std::println("entity={}", uuidString(entity));
            }
        }
        if (options.exercise) {
            constexpr unsigned recreatedFrames = 60;
            auto recreated = options;
            recreated.frames = recreatedFrames;
            recreated.exercise = false;
            if (runSandbox(recreated, map ? &*map : nullptr) != recreatedFrames) {
                std::cerr << "Sandbox recreation did not complete the requested frames\n";
                return EXIT_FAILURE;
            }
            std::cout << "window_recreated=1 frames=" << recreatedFrames << '\n';
        }
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
#endif
