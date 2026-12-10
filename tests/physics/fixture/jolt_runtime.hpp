#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/RegisterTypes.h>

#include <optional>
#include <stdexcept>

namespace kinetik::test {

// The caller creates one runtime per process before creating any Jolt worlds.
// All Jolt objects must be destroyed on the owning thread before the runtime.
class JoltRuntime final {
public:
    JoltRuntime()
    {
        if (JPH::Factory::sInstance != nullptr) {
            throw std::logic_error{"Jolt types are already registered"};
        }
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = &factory_.emplace();
        JPH::RegisterTypes();
    }

    ~JoltRuntime()
    {
        JPH::UnregisterTypes();
        JPH::Factory::sInstance = nullptr;
    }

    JoltRuntime(const JoltRuntime&) = delete;
    JoltRuntime& operator=(const JoltRuntime&) = delete;

private:
    std::optional<JPH::Factory> factory_;
};

} // namespace kinetik::test
