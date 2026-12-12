#include <kinetik/physics/jolt_runtime.hpp>

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/RegisterTypes.h>

#include <cstdarg>
#include <cstdio>
#include <stdexcept>

namespace kinetik::physics {

struct JoltRuntime::Diagnostics {
    static void trace(const char* format, ...)
    {
        std::va_list args;
        va_start(args, format);
        std::vfprintf(stderr, format, args);
        va_end(args);
        std::fputc('\n', stderr);
    }

    JPH::TraceFunction previous = JPH::Trace;
#ifdef JPH_ENABLE_ASSERTS
    JPH::AssertFailedFunction previousAssert = JPH::AssertFailed;
#endif
    Diagnostics()
    {
        JPH::Trace = trace;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = [](const char* expression, const char* message, const char* file, JPH::uint line) {
            std::fprintf(stderr, "Jolt assertion %s:%u: %s %s\n", file, line, expression, message ? message : "");
            return true;
        };
#endif
    }
    ~Diagnostics()
    {
        JPH::Trace = previous;
#ifdef JPH_ENABLE_ASSERTS
        JPH::AssertFailed = previousAssert;
#endif
    }
};

JoltRuntime::JoltRuntime()
{
    if (JPH::Factory::sInstance != nullptr) {
        throw std::logic_error{"Jolt types are already registered"};
    }
    diagnostics_ = std::make_unique<Diagnostics>();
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
