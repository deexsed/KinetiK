#include "tick_monitor.hpp"

#include <chrono>
#include <iostream>
#include <sstream>

int main()
{
    using namespace std::chrono_literals;
    using kinetik::server::TickMonitor;
    TickMonitor monitor;
    std::ostringstream output;
    monitor.flush(output);
    for (int i = 60; i >= 2; --i) monitor.sample(output, i * 1ms, 10us);
    if (!output.str().empty()) {
        std::cerr << "Premature tick window publication\n";
        return 1;
    }
    monitor.sample(output, 1ms, 10us);
    if (output.str() != "tick_count=60 tick_p95_ns=57000000 tick_p99_ns=60000000 "
                        "tick_over_budget=44 physics_ns=600000\n") {
        std::cerr << "Wrong full-window statistics: " << output.str();
        return 1;
    }
    output.str({});
    monitor.sample(output, TickMonitor::interval, 1ms);
    monitor.sample(output, 17ms, 2ms);
    monitor.flush(output);
    monitor.flush(output);
    if (output.str() != "tick_count=2 tick_p95_ns=17000000 tick_p99_ns=17000000 "
                        "tick_over_budget=1 physics_ns=3000000\n") {
        std::cerr << "Wrong partial window or boundary: " << output.str();
        return 1;
    }
}
