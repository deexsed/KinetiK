#include <kinetik/rendering/color_texture.hpp>
#include <kinetik/rendering/quality.hpp>

#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {

using kinetik::rendering::detail::planTextureUpload;

void require(bool condition, const char* error)
{
    if (!condition) {
        throw std::runtime_error{error};
    }
}

void reject(vk::Extent2D size, std::span<const std::size_t> offsets, std::size_t bytes, std::uint32_t cap)
{
    try {
        static_cast<void>(planTextureUpload(size, offsets, bytes, cap));
    } catch (const std::invalid_argument&) {
        return;
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{"Invalid texture upload was accepted"};
}

} // namespace

int main() try
{
    // KTX2 stores the four RGBA8 images in reverse order, without padding.
    constexpr std::array<std::size_t, 4> offsets{11'010'048, 2'621'440, 524'288, 0};
    constexpr std::size_t decoded = 44'564'480;
    constexpr vk::Extent2D size{4096, 2048};
    using kinetik::rendering::Quality;
    const auto upload = [&](Quality quality) {
        return planTextureUpload(size, offsets, decoded, qualitySettings(quality).maxTextureEdge);
    };
    const auto low = upload(Quality::low);
    const auto medium = upload(Quality::medium);
    const auto high = upload(Quality::high);
    const auto ultra = upload(Quality::ultra);
    require(low.stagingBytes == offsets[1] && low.regions.size() == 2 &&
            low.regions[0].imageExtent == vk::Extent3D{1024, 512, 1} && low.regions[0].bufferOffset == offsets[2] &&
            low.regions[0].imageSubresource.mipLevel == 0 && low.regions[1].imageSubresource.mipLevel == 1 &&
            low.regions[1].bufferOffset == 0, "Low uploaded a discarded level or failed to renumber retained mips");
    require(medium.stagingBytes == offsets[0] && medium.regions.size() == 3 &&
            medium.regions[0].imageExtent == vk::Extent3D{2048, 1024, 1}, "Medium did not retain the 2048 edge");
    require(high.stagingBytes == decoded && ultra.stagingBytes == decoded && high.regions.size() == 4 &&
            high.regions == ultra.regions, "High or Ultra dropped a supported mip");

    constexpr std::array<std::size_t, 3> odd{12, 4, 0};
    const auto portrait = planTextureUpload({3, 5}, odd, 72, 2);
    require(portrait.stagingBytes == 12 && portrait.regions.size() == 2 &&
            portrait.regions[0].imageExtent == vk::Extent3D{1, 2, 1} &&
            portrait.regions[1].imageExtent == vk::Extent3D{1, 1, 1},
            "Odd portrait texture lost a dimension or the terminal mip");
    reject(size, offsets, decoded, 0);
    reject(size, offsets, decoded, 256);
    reject(size, offsets, decoded - 1, 1024);
    reject({0, 5}, odd, 72, 2);
    reject({1, 1}, odd, 72, 2);
    reject({3, 5}, std::array<std::size_t, 3>{8, 4, 0}, 72, 2);
    reject({3, 5}, std::array<std::size_t, 3>{12, 8, 0}, 72, 2);
    reject({3, 5}, std::array<std::size_t, 3>{16, 8, 4}, 76, 2);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
