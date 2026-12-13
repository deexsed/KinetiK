#include <kinetik/rendering/quality.hpp>
#include <kinetik/rendering/sun.hpp>

#include <cstdlib>

int main()
{
    using namespace kinetik::rendering;
    constexpr auto low = qualitySettings(parseQuality("low"));
    constexpr auto high = qualitySettings(parseQuality("high"));
    static_assert(low.particleLimit < qualitySettings(parseQuality("medium")).particleLimit);
    static_assert(high.decalLimit < qualitySettings(parseQuality("ultra")).decalLimit);
    try {
        (void)parseQuality("ultra ");
        return EXIT_FAILURE;
    } catch (const std::invalid_argument&) {
    }
    std::array<float, 16> clip{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0.5f, 1};
    const auto level = [&](float width, float height, QualitySettings settings) {
        return meshDetail({-0.125f, -0.125f, -0.125f}, {0.125f, 0.125f, 0.125f}, clip, width, height, settings);
    };
    if (level(1920, 1080, low) != 0 || level(960, 540, low) != 1 || level(540, 960, low) != 1 ||
        level(960, 540, high) != 0 || level(640, 360, low) != 2) return EXIT_FAILURE;
    clip[15] = 4;
    if (level(1920, 1080, low) != 2) return EXIT_FAILURE;
    clip[14] = 0;
    if (level(1920, 1080, low) != 0) return EXIT_FAILURE;

    kinetik::world::Lighting light{.azimuthDegrees = 0, .elevationDegrees = 90};
    const auto zenith = sunProjection(light, {}, 64, 1024);
    const auto& m = zenith.clipFromWorld;
    if (zenith.direction[1] != 1 || m[6] >= 0 || m[14] != 0.5f || m[15] != 1) return EXIT_FAILURE;
    if (sunProjection(light, {0.05, 0, 0}, 64, 1024).clipFromWorld != m) return EXIT_FAILURE;
    const auto shifted = sunProjection(light, {0.08, 0, 0}, 64, 1024);
    if (shifted.clipFromWorld[12] != -2.0f / 1024) return EXIT_FAILURE;
    light.azimuthDegrees = 90;
    light.elevationDegrees = 45;
    const auto east = sunProjection(light, {}, 64, 1024);
    if (east.direction[0] < 0.7f || east.direction[1] < 0.7f || east.clipFromWorld[2] >= 0) return EXIT_FAILURE;
    try {
        (void)sunProjection(light, {}, 64, 0);
        return EXIT_FAILURE;
    } catch (const std::invalid_argument&) {
    }
    return EXIT_SUCCESS;
}
