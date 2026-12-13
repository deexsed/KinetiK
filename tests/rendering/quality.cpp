#include <kinetik/rendering/quality.hpp>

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
    return EXIT_SUCCESS;
}
