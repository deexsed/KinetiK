#pragma once

#include <memory>

namespace JPH {
class Factory;
}

namespace kinetik::physics {

// Construct once on the application thread before starting any physics worlds.
// Destroy on that thread after all worlds and their jobs have stopped.
// Concurrent registration is unsupported. A second owner throws std::logic_error.
class JoltRuntime final {
public:
    JoltRuntime();
    ~JoltRuntime();

    JoltRuntime(const JoltRuntime&) = delete;
    JoltRuntime& operator=(const JoltRuntime&) = delete;

private:
    struct Diagnostics;
    std::unique_ptr<Diagnostics> diagnostics_;
    std::unique_ptr<JPH::Factory> factory_;
};

} // namespace kinetik::physics
