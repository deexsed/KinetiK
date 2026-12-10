#include <kinetik/rendering/triangle_renderer.hpp>
#include <kinetik/rendering/timings.hpp>
#include <kinetik/rendering/vulkan_validation.hpp>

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
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <optional>
#include <print>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using kinetik::rendering::TriangleRenderer;
using kinetik::rendering::Timings;
using kinetik::rendering::VulkanValidation;
using Clock = std::chrono::steady_clock;

struct SandboxOptions {
    unsigned frames = 0;
    bool exercise = false;
    bool debugDraw = false;
    std::filesystem::path resourceDirectory;
};

SandboxOptions parseOptions(int argc, char** argv)
{
    constexpr auto usage = "Usage: kinetik-sandbox-vulkan [positive-frame-count] [--exercise] [--debug-draw] [--resources <directory>]";
    SandboxOptions options;
    for (int index = 1; index < argc; ++index) {
        const std::string_view argument{argv[index]};
        if (argument == "--resources") {
            if (!options.resourceDirectory.empty() || ++index == argc) {
                throw std::runtime_error{usage};
            }
            const std::string_view directory{argv[index]};
            if (directory.empty() || directory.starts_with("--")) {
                throw std::runtime_error{usage};
            }
            // SDL supplies command-line arguments in UTF-8 on Windows.
            options.resourceDirectory = std::u8string{directory.begin(), directory.end()};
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
    struct Image {
        vk::UniqueImageView view;
        kinetik::rendering::TriangleFramebuffer framebuffer;
        vk::UniqueSemaphore rendered;
    };

    vk::Extent2D extent;
    vk::UniqueSwapchainKHR handle;
    std::unique_ptr<TriangleRenderer> renderer;
    std::vector<Image> images;
};

Swapchain createSwapchain(const Adapter& adapter, vk::Device device, vk::SurfaceKHR surface,
                          vk::Extent2D requested, vk::SwapchainKHR previous,
                          const std::filesystem::path& resourceDirectory,
                          const kinetik::rendering::TriangleMaterials& materials)
{
    const auto capabilities = adapter.device.getSurfaceCapabilitiesKHR(surface);
    const auto formats = adapter.device.getSurfaceFormatsKHR(surface);
    if (formats.empty() || !(capabilities.supportedUsageFlags & vk::ImageUsageFlagBits::eColorAttachment)) {
        throw std::runtime_error{"Surface does not support a color attachment swapchain"};
    }
    const auto srgb = std::ranges::find_if(formats, [](const auto& format) {
        return format.format == vk::Format::eB8G8R8A8Srgb &&
               format.colorSpace == vk::ColorSpaceKHR::eSrgbNonlinear;
    });
    const auto selected = srgb != formats.end() ? srgb : std::ranges::find_if(formats, [&](const auto& format) {
        return static_cast<bool>(adapter.device.getFormatProperties(format.format).optimalTilingFeatures &
                                 vk::FormatFeatureFlagBits::eColorAttachmentBlend);
    });
    if (selected == formats.end()) {
        throw std::runtime_error{"Surface has no color attachment format with blending support"};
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
    result.extent = extent;
    result.handle = device.createSwapchainKHRUnique(
        {{}, surface, imageCount, format.format, format.colorSpace, extent, 1,
         vk::ImageUsageFlagBits::eColorAttachment, vk::SharingMode::eExclusive, {},
         capabilities.currentTransform, *alpha, vk::PresentModeKHR::eFifo, true, previous});
    result.renderer = std::make_unique<TriangleRenderer>(adapter.device, device, format.format,
                                                         vk::ImageLayout::ePresentSrcKHR, resourceDirectory, &materials);
    for (const auto image : device.getSwapchainImagesKHR(*result.handle)) {
        auto view = device.createImageViewUnique(
            {{}, image, vk::ImageViewType::e2D, format.format, {},
             {vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1}});
        auto framebuffer = result.renderer->framebuffer(*view, extent);
        result.images.push_back({std::move(view), std::move(framebuffer), device.createSemaphoreUnique({})});
    }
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

unsigned runWindow(SDL_Window* window, vk::Instance instance, vk::SurfaceKHR surface, const SandboxOptions& options)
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
    const auto queue = device->getQueue(adapter.queueFamily, 0);
    const kinetik::rendering::TriangleMaterials materials{adapter.device, *device, queue,
                                                         adapter.queueFamily, resourceDirectory};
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
    bool debugDraw = options.debugDraw;
    const auto windowId = SDL_GetWindowID(window);
    unsigned rendered = 0;
    Timings frameMs, cpuMs, gpuMs;
    const auto tickMask = UINT64_MAX >> (64 - adapter.timestampBits);
    std::optional<Clock::time_point> restoreAt;
    while (!quit) {
        SDL_Event event{};
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) {
                quit = true;
                break;
            }
            if (event.type == SDL_EVENT_WINDOW_FOCUS_GAINED || event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                focused = event.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            }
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
            if (focused && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F3 && !event.key.repeat) {
                debugDraw = !debugDraw;
                ++debugToggles;
            }
            rebuild |= event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                       event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED ||
                       event.type == SDL_EVENT_WINDOW_RESTORED;
        }
        if (quit || (frameLimit != 0 && rendered >= frameLimit)) {
            break;
        }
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
        if (rebuild) {
            device->waitIdle();
            std::cout << "display_scale=" << SDL_GetWindowDisplayScale(window)
                      << " pixel_density=" << SDL_GetWindowPixelDensity(window) << '\n';
            auto next = createSwapchain(adapter, *device, surface,
                {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)},
                swapchain ? *swapchain->handle : vk::SwapchainKHR{}, resourceDirectory, materials);
            swapchain.emplace(std::move(next));
            rebuild = false;
            previousFrame = Clock::now();
        }

#ifdef TRACY_ENABLE
        ZoneScopedN("Sandbox frame");
#endif
        std::uint32_t index{};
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
        const auto guides = debugDraw ? kinetik::rendering::triangleSceneDebugVertices()
                                      : std::span<const kinetik::rendering::DebugVertex>{};
        swapchain->renderer->record(commands, *target.framebuffer.handle, swapchain->extent, guides);
        commands.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *queries, 1);
        commands.end();
        const vk::PipelineStageFlags color = vk::PipelineStageFlagBits::eColorAttachmentOutput;
        queue.submit(vk::SubmitInfo{*acquired, color, commands, *target.rendered}, *fence);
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
        if (exerciseShutdown) {
            ++rendered;
            pushExerciseInput(windowId, SDL_EVENT_WINDOW_FOCUS_LOST);
            pushExerciseInput(windowId, SDL_EVENT_MOUSE_BUTTON_DOWN);
            pushExerciseInput(windowId, SDL_EVENT_WINDOW_FOCUS_GAINED);
            pushExerciseInput(windowId, SDL_EVENT_MOUSE_BUTTON_DOWN);
            pushExerciseInput(windowId, SDL_EVENT_KEY_DOWN);
            continue;
        }
        if (device->waitForFences(*fence, true, UINT64_MAX) != vk::Result::eSuccess) {
            throw std::runtime_error{"Vulkan frame fence wait failed"};
        }
        device->resetFences(*fence);
        const auto timestamps = device->getQueryPoolResults<std::uint64_t>(
            *queries, 0, 2, 2 * sizeof(std::uint64_t), sizeof(std::uint64_t),
            vk::QueryResultFlagBits::e64);
        if (timestamps.result != vk::Result::eSuccess) {
            throw std::runtime_error{"Vulkan timestamp query failed"};
        }
        const auto end = Clock::now();
        ++rendered;
        if (rendered > 30 && !rebuild) {
            using Milliseconds = std::chrono::duration<double, std::milli>;
            const auto elapsed = (timestamps.value[1] - timestamps.value[0]) & tickMask;
            cpuMs.add(Milliseconds{submit - begin}.count());
            frameMs.add(Milliseconds{end - previousFrame}.count());
            gpuMs.add(static_cast<double>(elapsed) * properties.limits.timestampPeriod / 1'000'000.0);
        }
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
    }
    frameMs.report("frame");
    cpuMs.report("cpu_record_submit");
    gpuMs.report("gpu");
    return rendered;
}

std::optional<unsigned> runSandbox(const SandboxOptions& options)
{
    const Video video;
    const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{
        SDL_CreateWindow("KinetiK - Vulkan triangle", 960, 540,
                         SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                             SDL_WINDOW_HIDDEN),
        SDL_DestroyWindow};
    if (!window) {
        throw std::runtime_error{SDL_GetError()};
    }
    int displayCount = 0;
    const std::unique_ptr<SDL_DisplayID, decltype(&SDL_free)> displays{
        SDL_GetDisplays(&displayCount), SDL_free};
    if (!displays) {
        throw std::runtime_error{SDL_GetError()};
    }
    if (displayCount > 1) {
        const auto primary = SDL_GetPrimaryDisplay();
        const auto secondary = std::find_if(displays.get(), displays.get() + displayCount,
                                            [primary](auto display) { return display != primary; });
        if (secondary != displays.get() + displayCount) {
            const auto centered = SDL_WINDOWPOS_CENTERED_DISPLAY(*secondary);
            if (!SDL_SetWindowPosition(window.get(), centered, centered)) {
                throw std::runtime_error{SDL_GetError()};
            }
        }
    }
    if (!SDL_ShowWindow(window.get())) {
        throw std::runtime_error{SDL_GetError()};
    }
    std::cout << "display=" << SDL_GetDisplayForWindow(window.get())
              << " primary_display=" << SDL_GetPrimaryDisplay() << '\n';
    std::uint32_t count{};
    const auto required = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!required) {
        throw std::runtime_error{SDL_GetError()};
    }
    std::vector<const char*> extensions(required, required + count);
    extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    const vk::ApplicationInfo appInfo{"KinetiK Sandbox", 0, "KinetiK", 0, VK_API_VERSION_1_3};
    constexpr auto validationLayer = "VK_LAYER_KHRONOS_validation";
    auto instance = vk::createInstanceUnique({{}, &appInfo, validationLayer, extensions});
    const VulkanValidation validation{*instance};
    unsigned rendered;
    {
        VkSurfaceKHR rawSurface{};
        if (!SDL_Vulkan_CreateSurface(window.get(), *instance, nullptr, &rawSurface)) {
            throw std::runtime_error{SDL_GetError()};
        }
        const vk::UniqueSurfaceKHR surface{vk::SurfaceKHR{rawSurface}, {*instance}};
        rendered = runWindow(window.get(), *instance, *surface, options);
    }
    const auto errors = validation.errors();
    std::cout << "validation_errors=" << errors << '\n';
    if (errors != 0) {
        return std::nullopt;
    }
    return rendered;
}

} // namespace

int main(int argc, char** argv)
{
    try {
        const auto options = parseOptions(argc, argv);
        const auto resourceDirectoryUtf8 = options.resourceDirectory.u8string();
        std::println("resource_directory={}", reinterpret_cast<const char*>(resourceDirectoryUtf8.c_str()));
        if (!runSandbox(options)) {
            return EXIT_FAILURE;
        }
        if (options.exercise) {
            constexpr unsigned recreatedFrames = 60;
            auto recreated = options;
            recreated.frames = recreatedFrames;
            recreated.exercise = false;
            if (runSandbox(recreated) != recreatedFrames) {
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
