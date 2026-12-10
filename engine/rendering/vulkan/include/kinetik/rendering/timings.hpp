#pragma once

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string_view>
#include <vector>

namespace kinetik::rendering {

class Timings final {
public:
    void add(double milliseconds)
    {
        constexpr std::size_t capacity = 4096;
        if (samples_.size() < capacity) {
            samples_.push_back(milliseconds);
        }
    }

    void report(std::string_view name)
    {
        if (samples_.empty()) {
            return;
        }
        std::ranges::sort(samples_);
        const auto percentile = [&](double fraction) {
            return samples_[static_cast<std::size_t>(std::ceil(fraction * samples_.size())) - 1];
        };
        std::cout << name << "_ms n=" << samples_.size()
                  << " p50=" << percentile(0.50) << " p95=" << percentile(0.95)
                  << " p99=" << percentile(0.99) << '\n';
    }

private:
    std::vector<double> samples_;
};

} // namespace kinetik::rendering
