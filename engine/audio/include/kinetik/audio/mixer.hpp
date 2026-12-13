#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::audio {

inline constexpr unsigned sampleRate = 48'000;
using Position = std::array<float, 3>;

// Right-handed, metres, +Y up. Forward must not be vertical.
struct Listener {
    Position position{};
    Position forward{0, 0, -1};
};

struct Event {
    std::optional<Position> source; // No source means non-spatial playback.
    float gain{1};
    std::uint32_t variation{}; // Deterministic selector modulo the number of clips.
};

enum class Group { effects, music };

// One to eight mono PCM16 variations at sampleRate, up to ten seconds each.
// Samples are immutable and shared with each voice until playback ends.
class Effect final {
public:
    explicit Effect(std::vector<std::vector<std::int16_t>> clips);
    [[nodiscard]] static Effect load(const std::filesystem::path& wav);
private:
    friend class Mixer;
    std::vector<std::shared_ptr<const std::vector<std::int16_t>>> clips_;
};

enum class Output { device, offline };

// Calls, including destruction, belong to one control thread. Resource loading
// is synchronous. Invalid input throws invalid_argument, I/O and backend
// failures throw runtime_error. A full voice budget drops the new effect.
class Mixer final {
public:
    explicit Mixer(Output output = Output::device, unsigned voiceLimit = 32);
    ~Mixer();

    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    void setListener(const Listener& listener);
    void setGain(Group group, float gain); // Linear [0, 1].
    [[nodiscard]] bool play(const Effect& effect, Event event = {});
    // One independent looping stream. Path is an explicitly selected local
    // PCM16 WAV file. A failed replacement leaves the previous track playing.
    void playMusic(const std::filesystem::path& wav);
    void stopMusic() noexcept;

    // Offline only, interleaved stereo float at sampleRate.
    void render(std::span<float> stereo);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace kinetik::audio
