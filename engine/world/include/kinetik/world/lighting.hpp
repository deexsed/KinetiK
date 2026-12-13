#pragma once

namespace kinetik::world {

// Direction towards the sun in a +Y-up world. Azimuth runs from +Z to +X.
// Intensity and ambient are linear multipliers. Exposure is in EV.
struct Lighting {
    float azimuthDegrees = 37.0f;
    float elevationDegrees = 48.0f;
    float intensity = 2.5f;
    float ambient = 0.2f;
    float exposure = 0.0f;

    bool operator==(const Lighting&) const = default;
};

[[nodiscard]] constexpr bool validLighting(const Lighting& light) noexcept
{
    return light.azimuthDegrees >= 0 && light.azimuthDegrees <= 360 &&
           light.elevationDegrees >= 5 && light.elevationDegrees <= 90 &&
           light.intensity >= 0 && light.intensity <= 20 &&
           light.ambient >= 0 && light.ambient <= 2 &&
           light.exposure >= -5 && light.exposure <= 5;
}

} // namespace kinetik::world
