#pragma once

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string_view>
#include <vector>

namespace kinetik::rendering {

class Timings final {
public:
    static constexpr std::size_t capacity = 4096;
    explicit Timings(std::size_t maxSamples = capacity) noexcept : maxSamples_{maxSamples} {}
    [[nodiscard]] std::size_t size() const noexcept { return samples_.size(); }

    void add(double milliseconds)
    {
        if (samples_.size() < maxSamples_) {
            samples_.push_back(milliseconds);
        }
    }

    [[nodiscard]] double p95() const
    {
        if (samples_.empty()) return 0;
        auto copy = samples_;
        const auto position = copy.begin() + static_cast<std::ptrdiff_t>(std::ceil(copy.size()*0.95)-1);
        std::nth_element(copy.begin(),position,copy.end());
        return *position;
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
    std::size_t maxSamples_;
    std::vector<double> samples_;
};

} // namespace kinetik::rendering
