include(FetchContent)

add_library(kinetik-vehicle-control INTERFACE)
target_include_directories(kinetik-vehicle-control INTERFACE include)
target_link_libraries(kinetik-vehicle-control INTERFACE kinetik-core)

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

add_library(kinetik-physics STATIC jolt_runtime.cpp)
target_include_directories(kinetik-physics PUBLIC include)
target_link_libraries(kinetik-physics PRIVATE Jolt)

add_library(kinetik-box-geometry STATIC box_geometry.cpp)
target_include_directories(kinetik-box-geometry PUBLIC include)
target_link_libraries(kinetik-box-geometry PUBLIC kinetik-world kinetik-collision-format)

target_sources(kinetik-physics PRIVATE simulation_world.cpp vehicle_drive.cpp)
target_link_libraries(kinetik-physics PUBLIC kinetik-world kinetik-vehicle-control PRIVATE kinetik-box-geometry)
