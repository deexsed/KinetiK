#include <kinetik/audio/mixer.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

using namespace kinetik::audio;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

template<class Exception, class Function>
void rejects(Function call)
{
    try {
        call();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error{"Audio accepted invalid input"};
}

std::array<double, 2> measure(Mixer& mixer)
{
    std::array<float, 2048> samples;
    mixer.render(samples);
    std::array<double, 2> result{};
    // Ignore the first half to allow for the mixer gain ramp.
    for (std::size_t i = samples.size() / 2; i < samples.size(); ++i) {
        require(std::isfinite(samples[i]), "Non-finite audio output");
        result[i % 2] += std::abs(samples[i]) / 512.0;
    }
    return result;
}

void testEffects()
{
    Mixer mixer{Output::offline, 1};
    const Effect effect{{std::vector<std::int16_t>(2000, 8192), std::vector<std::int16_t>(2000, 16384)}};
    require(mixer.play(effect), "First voice rejected");
    require(!mixer.play(effect), "Voice limit exceeded");
    const auto base = measure(mixer);
    require(base[0] > 0.1 && base[0] == base[1], "Non-spatial mono effect was not centred");
    measure(mixer);
    require(mixer.play(effect, {.variation = 3}), "Completed voice was not recycled");
    require(std::abs(measure(mixer)[0] - 2 * base[0]) < 0.001, "Wrong variation");
    measure(mixer);
    mixer.setGain(Group::effects, 0.5f);
    require(mixer.play(effect, {.gain = 0.5f}), "Gain test voice rejected");
    require(std::abs(measure(mixer)[0] - 0.25 * base[0]) < 0.001, "Effect and group gains did not multiply");
}

void testSpatial()
{
    Mixer mixer{Output::offline};
    require(mixer.play(Effect{{std::vector<std::int16_t>(8192, 12000)}}, {.source = Position{1, 0, 0}}),
            "Spatial voice rejected");
    const auto right = measure(mixer);
    require(right[1] > 0.1 && right[1] > right[0] * 1.5, "Source did not pan right");
    mixer.setListener({.forward = {0, 0, 3}});
    const auto left = measure(mixer);
    require(left[0] > 0.1 && left[0] > left[1] * 1.5, "Listener rotation did not reverse stereo");
    mixer.setListener({.position = {-9, 0, 0}, .forward = {0, 0, 1}});
    const auto distant = measure(mixer);
    require(distant[0] > 0 && distant[0] < left[0] * 0.2, "Spatial attenuation failed");
}

void writeWave(const std::filesystem::path& path, bool truncated)
{
    std::ofstream file{path, std::ios::binary};
    const auto write = [&](auto value) {
        file.write(reinterpret_cast<const char*>(&value), sizeof value);
    };
    const std::vector<std::int16_t> samples(48000, 8192);
    const auto bytes = static_cast<std::uint32_t>(samples.size() * 2);
    file.write("RIFF", 4);
    write(bytes + 36u);
    file.write("WAVEfmt ", 8);
    write(16u);
    write(std::uint16_t{1});
    write(std::uint16_t{1});
    write(sampleRate);
    write(sampleRate * 2);
    write(std::uint16_t{2});
    write(std::uint16_t{16});
    file.write("data", 4);
    write(bytes);
    file.write(reinterpret_cast<const char*>(samples.data()), truncated ? bytes - 1 : bytes);
    file.close();
    require(file.good(), "Could not create WAV fixture");
}

void testFiles(const std::filesystem::path& root)
{
    std::filesystem::create_directories(root);
    const auto directory = root / std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    require(std::filesystem::create_directory(directory), "Cannot create isolated audio fixture directory");
    const auto wav = directory / u8"Тест звука.wav";
    const auto truncated = directory / u8"Обрезанный файл.wav";
    writeWave(wav, false);
    writeWave(truncated, true);
    Mixer mixer{Output::offline, 1};
    mixer.setGain(Group::effects, 0);
    require(mixer.play(Effect::load(wav)), "WAV effect rejected");
    require(measure(mixer)[0] == 0, "Effect mute failed");
    mixer.playMusic(wav);
    require(measure(mixer)[0] > 0.1, "Music stream muted by effects group or voice limit");
    rejects<std::runtime_error>([&] { mixer.playMusic(truncated); });
    rejects<std::runtime_error>([&] { (void)Effect::load(truncated); });
    require(measure(mixer)[0] > 0.1, "Bad music replacement stopped playback");
    mixer.setGain(Group::music, 0);
    require(measure(mixer)[0] == 0, "Music mute failed");
    mixer.setGain(Group::effects, 1);
    require(measure(mixer)[0] > 0.1, "Music mute affected effects");
    mixer.setGain(Group::effects, 0);
    mixer.setGain(Group::music, 1);
    require(measure(mixer)[0] > 0.1, "Music unmute failed");
    // Move past the one-second track boundary into the next buffered page.
    for (unsigned i = 0; i < 44; ++i) {
        require(measure(mixer)[0] > 0.1, "Music did not loop");
    }
    mixer.stopMusic();
    require(measure(mixer)[0] == 0, "Music continued after stop");
    std::filesystem::remove(wav);
    std::filesystem::remove(truncated);
    std::filesystem::remove(directory);
}

void testInvalid()
{
    rejects<std::invalid_argument>([] { Mixer mixer{Output::offline, 0}; });
    rejects<std::invalid_argument>([] { Effect effect{{}}; });
    Mixer mixer{Output::offline};
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    rejects<std::invalid_argument>([&] { mixer.setGain(Group::music, nan); });
    rejects<std::invalid_argument>([&] { mixer.setListener({.forward = {0, 1, 0}}); });
    rejects<std::invalid_argument>([&] { mixer.setListener({.position = {nan, 0, 0}}); });
    rejects<std::invalid_argument>([&] { (void)mixer.play(Effect{{{1, 2}}}, {.gain = -1}); });
    rejects<std::invalid_argument>([&] { std::array<float, 3> output; mixer.render(output); });
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
#else
int main(int argc, char** argv)
#endif
{
    try {
        require(argc == 2, "Expected test directory");
        testInvalid();
        testEffects();
        testSpatial();
        testFiles(argv[1]);
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
