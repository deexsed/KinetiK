include(FetchContent)

set(CROSS_PLATFORM_DETERMINISTIC ON)
set(OVERRIDE_CXX_FLAGS OFF)
set(INTERPROCEDURAL_OPTIMIZATION OFF)
set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "Use the toolchain's dynamic CRT")
set(USE_AVX OFF)
set(USE_AVX2 OFF)
set(USE_SSE4_1 OFF)
set(USE_SSE4_2 OFF)
set(USE_LZCNT OFF)
set(USE_TZCNT OFF)
set(USE_F16C OFF)
set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF)
set(PROFILER_IN_DEBUG_AND_RELEASE OFF)
if(KINETIK_SANITIZERS)
    # UBSan vptr checks in callers require RTTI for Jolt's polymorphic types.
    set(CPP_RTTI_ENABLED ON)
endif()
set(ENABLE_INSTALL OFF)
set(JPH_USE_VK OFF)
set(JPH_USE_DX12 OFF)
set(JPH_USE_MTL OFF)
set(JPH_USE_CPU_COMPUTE OFF)

FetchContent_Declare(jolt
    GIT_REPOSITORY https://github.com/jrouwe/JoltPhysics.git
    GIT_TAG cf16769bb0ede9c45d57d06068ff0689e9702f5c # v5.7.0
    SOURCE_SUBDIR Build
    SYSTEM)
FetchContent_MakeAvailable(jolt)

add_executable(kinetik-physics-step physics_step.cpp)
target_link_libraries(kinetik-physics-step PRIVATE kinetik-core Jolt)
if(KINETIK_TRACY)
    target_link_libraries(kinetik-physics-step PRIVATE Tracy::TracyClient)
endif()

add_test(NAME physics.fixed-step COMMAND kinetik-physics-step)
set_tests_properties(physics.fixed-step PROPERTIES TIMEOUT 20)
