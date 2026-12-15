#include "frame_window.hpp"

#include <chrono>
#include <stdexcept>

int main()
{
    using namespace std::chrono_literals;
    using kinetik::client::FrameWindow;
    FrameWindow samples;
    const FrameWindow::Clock::time_point start{};
    samples.record(start);
    samples.record(start);
    if (samples.frames() || samples.p95Us()) throw std::runtime_error{"Initial frame has no duration"};
    for (int i=1; i<=3000; ++i) samples.record(start + i*20ms);
    if (samples.frames()!=3000 || samples.p95Us()!=20000)
        throw std::runtime_error{"Short match sampling failed"};
    auto now=start+60s;
    for (int i=1; i<=30000; ++i) {
        now+=10ms;
        samples.record(now);
    }
    samples.record(now+1s);
    if (samples.frames()!=30000 || samples.p95Us()!=10000)
        throw std::runtime_error{"Warmup, measurement length or cutoff changed"};
    FrameWindow stall;
    stall.record(start);
    for (int i=1; i<=18; ++i) stall.record(start+i*5ms);
    stall.record(start+140ms);
    if (stall.p95Us()!=50000) throw std::runtime_error{"Dropped an in-match stall"};
}
