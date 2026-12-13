#include <kinetik/audio/mixer.hpp>

#include <miniaudio.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>

namespace kinetik::audio {
namespace {

void check(ma_result result)
{
    if (result != MA_SUCCESS) {
        throw std::runtime_error{std::string{"miniaudio: "} + ma_result_description(result)};
    }
}

// Transfer ownership to the backend deleter only after successful initialization.
template<class T, auto release>
struct Destroy {
    void operator()(T* value) const noexcept
    {
        release(value);
        delete value;
    }
};

template<class T, auto release>
using Handle = std::unique_ptr<T, Destroy<T, release>>;

template<class T, auto release, class Init>
Handle<T, release> create(Init init)
{
    auto object = std::make_unique<T>();
    check(init(object.get()));
    return Handle<T, release>{object.release()};
}

void validateGain(float gain)
{
    if (!(gain >= 0 && gain <= 1)) {
        throw std::invalid_argument{"Audio gain must be in [0, 1]"};
    }
}

void validate(Position position)
{
    for (float component : position) {
        if (!(std::abs(component) <= 1'000'000)) {
            throw std::invalid_argument{"Audio coordinates out of range"};
        }
    }
}

// Only canonical RIFF PCM16 with a fixed fmt chunk and one data chunk.
// Validate all sizes before allocating samples or starting the streaming decoder.
struct Wave {
    std::ifstream file;
    std::uint32_t bytes{};

    explicit Wave(const std::filesystem::path& path, bool music)
    {
        static_assert(std::endian::native == std::endian::little);
        if (!std::filesystem::is_regular_file(path)) {
            throw std::runtime_error{"Expected a regular WAV file"};
        }
#ifdef _WIN32
        // Deny concurrent writers until the streaming decoder has been released.
        file.open(path, std::ios::binary | std::ios::ate, _SH_DENYWR);
#else
        file.open(path, std::ios::binary | std::ios::ate);
#endif
        const auto size = file.tellg();
        if (size < 44 || size > 44 + (music ? 512 * 1024 * 1024 : 10 * sampleRate * 2)) {
            throw std::runtime_error{"WAV size out of bounds"};
        }
        struct Header {
            char riff[4];
            std::uint32_t riffBytes;
            char waveFmt[8];
            std::uint32_t fmtBytes;
            std::uint16_t encoding;
            std::uint16_t channels;
            std::uint32_t rate;
            std::uint32_t bytesPerSecond;
            std::uint16_t blockSize;
            std::uint16_t bits;
            char data[4];
            std::uint32_t dataBytes;
        } header;
        static_assert(sizeof(Header) == 44);
        if (!file.seekg(0).read(reinterpret_cast<char*>(&header), sizeof header)) {
            throw std::runtime_error{"Cannot read WAV header"};
        }
        bytes = header.dataBytes;
        if (std::memcmp(header.riff, "RIFF", 4) || std::memcmp(header.waveFmt, "WAVEfmt ", 8) ||
            std::memcmp(header.data, "data", 4) || header.riffBytes != size - std::streamoff{8} ||
            header.fmtBytes != 16 || header.encoding != 1 || header.bits != 16 ||
            header.channels < 1 || header.channels > (music ? 2 : 1) ||
            header.rate < 8000 || header.rate > 96000 || (!music && header.rate != sampleRate) ||
            header.blockSize != header.channels * 2 || header.bytesPerSecond != header.rate * header.blockSize ||
            !bytes || bytes != size - std::streamoff{44} || bytes % header.blockSize) {
            throw std::runtime_error{"Expected canonical PCM16 WAV with supported channels and sample rate"};
        }
    }
};

struct Voice {
    std::shared_ptr<const std::vector<std::int16_t>> samples;
    Handle<ma_audio_buffer_ref, ma_audio_buffer_ref_uninit> buffer;
    Handle<ma_sound, ma_sound_uninit> sound;
};

struct Track {
    Wave wave;
    Handle<ma_sound, ma_sound_uninit> sound;
};

} // namespace

Effect::Effect(std::vector<std::vector<std::int16_t>> clips)
{
    if (clips.empty() || clips.size() > 8) {
        throw std::invalid_argument{"Expected 1 to 8 sound variations"};
    }
    for (auto& clip : clips) {
        if (clip.empty() || clip.size() > 10 * sampleRate) {
            throw std::invalid_argument{"Invalid effect length"};
        }
        clips_.push_back(std::make_shared<const std::vector<std::int16_t>>(std::move(clip)));
    }
}

Effect Effect::load(const std::filesystem::path& wav)
{
    Wave wave{wav, false};
    std::vector<std::vector<std::int16_t>> clips(1);
    clips[0].resize(wave.bytes / 2);
    if (!wave.file.read(reinterpret_cast<char*>(clips[0].data()), wave.bytes)) {
        throw std::runtime_error{"Incomplete effect data"};
    }
    return Effect{std::move(clips)};
}

struct Mixer::State {
    Handle<ma_engine, ma_engine_uninit> engine;
    Handle<ma_sound_group, ma_sound_group_uninit> effects;
    Handle<ma_sound_group, ma_sound_group_uninit> music;
    std::vector<std::unique_ptr<Voice>> voices;
    std::unique_ptr<Track> track;
};

Mixer::Mixer(Output output, unsigned voiceLimit) : state_{std::make_unique<State>()}
{
    if (voiceLimit == 0 || voiceLimit > 128 || (output != Output::device && output != Output::offline)) {
        throw std::invalid_argument{"Invalid audio output or voice limit"};
    }
    auto config = ma_engine_config_init();
    config.noDevice = output == Output::offline;
    config.channels = 2;
    config.sampleRate = sampleRate;
    state_->engine = create<ma_engine, ma_engine_uninit>([&](auto* engine) {
        return ma_engine_init(&config, engine);
    });
    const auto group = [&](auto* value) {
        return ma_sound_group_init(state_->engine.get(), MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, value);
    };
    state_->effects = create<ma_sound_group, ma_sound_group_uninit>(group);
    state_->music = create<ma_sound_group, ma_sound_group_uninit>(group);
    state_->voices.resize(voiceLimit);
}

Mixer::~Mixer() = default;

void Mixer::setListener(const Listener& listener)
{
    validate(listener.position);
    validate(listener.forward);
    const auto [x, y, z] = listener.forward;
    const auto length = std::hypot(x, y, z);
    if (length < 1e-6f || std::hypot(x, z) < length * 1e-5f) {
        throw std::invalid_argument{"Invalid listener orientation"};
    }
    const auto [px, py, pz] = listener.position;
    ma_engine_listener_set_position(state_->engine.get(), 0, px, py, pz);
    ma_engine_listener_set_direction(state_->engine.get(), 0, x / length, y / length, z / length);
}

void Mixer::setGain(Group group, float gain)
{
    validateGain(gain);
    if (group != Group::effects && group != Group::music) {
        throw std::invalid_argument{"Invalid audio group"};
    }
    ma_sound_group_set_volume(group == Group::effects ? state_->effects.get() : state_->music.get(), gain);
}

bool Mixer::play(const Effect& effect, Event event)
{
    validateGain(event.gain);
    if (event.source) {
        validate(*event.source);
    }
    if (effect.clips_.empty()) {
        throw std::invalid_argument{"Empty audio effect"};
    }
    auto& voices = state_->voices;
    auto slot = std::ranges::find_if(voices, [](const auto& voice) {
        return !voice || ma_sound_at_end(voice->sound.get());
    });
    if (slot == voices.end()) {
        return false;
    }
    auto voice = std::make_unique<Voice>();
    voice->samples = effect.clips_[event.variation % effect.clips_.size()];
    voice->buffer = create<ma_audio_buffer_ref, ma_audio_buffer_ref_uninit>([&](auto* buffer) {
        return ma_audio_buffer_ref_init(ma_format_s16, 1, voice->samples->data(), voice->samples->size(), buffer);
    });
    voice->buffer->sampleRate = sampleRate;
    voice->sound = create<ma_sound, ma_sound_uninit>([&](auto* sound) {
        return ma_sound_init_from_data_source(state_->engine.get(), voice->buffer.get(),
            event.source ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION, state_->effects.get(), sound);
    });
    if (event.source) {
        const auto [x, y, z] = *event.source;
        ma_sound_set_position(voice->sound.get(), x, y, z);
    }
    ma_sound_set_volume(voice->sound.get(), event.gain);
    check(ma_sound_start(voice->sound.get()));
    *slot = std::move(voice);
    return true;
}

void Mixer::playMusic(const std::filesystem::path& wav)
{
    auto track = std::make_unique<Track>(Wave{wav, true});
    track->sound = create<ma_sound, ma_sound_uninit>([&](auto* sound) {
        constexpr auto flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_LOOPING | MA_SOUND_FLAG_NO_SPATIALIZATION;
#ifdef _WIN32
        return ma_sound_init_from_file_w(state_->engine.get(), wav.c_str(), flags, state_->music.get(), nullptr, sound);
#else
        return ma_sound_init_from_file(state_->engine.get(), wav.c_str(), flags, state_->music.get(), nullptr, sound);
#endif
    });
    check(ma_sound_start(track->sound.get()));
    state_->track = std::move(track);
}

void Mixer::stopMusic() noexcept
{
    state_->track.reset();
}

void Mixer::render(std::span<float> stereo)
{
    if (ma_engine_get_device(state_->engine.get()) || stereo.empty() || stereo.size() % 2) {
        throw std::invalid_argument{"Expected complete stereo frames and offline output"};
    }
    check(ma_engine_read_pcm_frames(state_->engine.get(), stereo.data(), stereo.size() / 2, nullptr));
}

} // namespace kinetik::audio
