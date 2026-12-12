#include <kinetik/physics/jolt_runtime.hpp>

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/RegisterTypes.h>

#include <stdexcept>

namespace kinetik::physics {

JoltRuntime::JoltRuntime()
{
    if (JPH::Factory::sInstance != nullptr) {
        throw std::logic_error{"Jolt types are already registered"};
    }
    JPH::RegisterDefaultAllocator();
    factory_ = std::make_unique<JPH::Factory>();
    JPH::Factory::sInstance = factory_.get();
    try {
        JPH::RegisterTypes();
    } catch (...) {
        JPH::Factory::sInstance = nullptr;
        throw;
    }
}

JoltRuntime::~JoltRuntime()
{
    JPH::UnregisterTypes();
    JPH::Factory::sInstance = nullptr;
}

} // namespace kinetik::physics
