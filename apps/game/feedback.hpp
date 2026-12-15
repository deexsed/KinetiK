#pragma once
#include <kinetik/audio/mixer.hpp>
#include <kinetik/network/protocol.hpp>
#include <cmath>

namespace kinetik::client {
// Short synthesized cues keep hits, misses and destruction distinct even
// with a low particle budget. The device is optional on headless sessions.
class Feedback {
    static audio::Effect cue(float hz, float end)
    {
        std::vector<std::int16_t> pcm(audio::sampleRate / 7);
        float phase = 0;
        for (std::size_t i=0; i<pcm.size(); ++i) {
            const auto t = static_cast<float>(i) / pcm.size();
            phase += 6.2831853f * std::lerp(hz,end,t) / audio::sampleRate;
            pcm[i] = static_cast<std::int16_t>(8500 * std::sin(phase) * std::min(1.f,t*30.f) * (1-t)*(1-t));
        }
        std::vector<std::vector<std::int16_t>> clips;
        clips.push_back(std::move(pcm));
        return audio::Effect{std::move(clips)};
    }
    audio::Effect hit_{cue(720,1100)}, miss_{cue(240,95)}, segment_{cue(480,165)};
    audio::Mixer mixer_;
    network::ContactFeedback previous_{};
public:
    void update(network::ContactFeedback feedback)
    {
        using enum network::ContactFeedback;
        if (feedback != previous_ && feedback != none) {
            (void)mixer_.play(feedback == hit ? hit_ : feedback == miss ? miss_ : segment_);
        }
        previous_ = feedback;
    }
};
}
