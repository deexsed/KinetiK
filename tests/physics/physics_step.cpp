#include <kinetik/physics/jolt_runtime.hpp>
#include <Jolt/Jolt.h>

#include <kinetik/core/time.hpp>

#include <Jolt/Core/JobSystemSingleThreaded.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayerInterfaceTable.h>
#include <Jolt/Physics/Collision/BroadPhase/ObjectVsBroadPhaseLayerFilterTable.h>
#include <Jolt/Physics/Collision/ObjectLayerPairFilterTable.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/PhysicsSystem.h>

#ifdef TRACY_ENABLE
#include <tracy/Tracy.hpp>
#endif

#include <cmath>
#include <concepts>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {

using kinetik::core::MonotonicClock;
using kinetik::core::SimulationTicks;
using kinetik::core::simulationStep;
using kinetik::core::simulationStepSeconds;

static_assert(MonotonicClock::is_steady);
static_assert(std::integral<SimulationTicks::rep>);
static_assert(simulationStep * 60u == std::chrono::seconds{1});
static_assert(simulationStepSeconds == 1.0f / 60.0f);
static_assert(std::chrono::duration_cast<MonotonicClock::duration>(simulationStep) ==
              std::chrono::duration_cast<MonotonicClock::duration>(std::chrono::duration<double>{1.0 / 60.0}));

int runFixedStep()
{
    constexpr JPH::ObjectLayer moving = 0;
    constexpr JPH::BroadPhaseLayer broadPhaseMoving{0};
    constexpr float gravity = -9.81f;
    constexpr float initialHeightMetres = 10.0f;
    constexpr float tolerance = 0.00001f;

    JPH::BroadPhaseLayerInterfaceTable layers{1, 1};
    layers.MapObjectToBroadPhaseLayer(moving, broadPhaseMoving);
    JPH::ObjectLayerPairFilterTable pairs{1};
    pairs.EnableCollision(moving, moving);
    JPH::ObjectVsBroadPhaseLayerFilterTable broadPhaseFilter{layers, 1, pairs, 1};
    JPH::TempAllocatorImpl temporary{1024 * 1024};
    JPH::JobSystemSingleThreaded jobs{JPH::cMaxPhysicsJobs};
    JPH::PhysicsSystem physics;
    physics.Init(16, 0, 16, 16, layers, broadPhaseFilter, pairs);
    physics.SetGravity({0.0f, gravity, 0.0f});

    JPH::BodyCreationSettings settings{new JPH::SphereShape{0.5f},
                                       {0.0f, initialHeightMetres, 0.0f},
                                       JPH::Quat::sIdentity(),
                                       JPH::EMotionType::Dynamic, moving};
    settings.mLinearDamping = 0.0f;
    auto& bodies = physics.GetBodyInterface();
    const auto id = bodies.CreateAndAddBody(settings, JPH::EActivation::Activate);
    if (id.IsInvalid()) {
        std::cerr << "Jolt could not create the dynamic sphere\n";
        return EXIT_FAILURE;
    }

    JPH::EPhysicsUpdateError error;
    {
#ifdef TRACY_ENABLE
        ZoneScopedN("Physics tick");
#endif
        error = physics.Update(simulationStepSeconds, 1, &temporary, &jobs);
    }
    const auto position = bodies.GetPosition(id);
    const auto velocity = bodies.GetLinearVelocity(id);
    bodies.RemoveBody(id);
    bodies.DestroyBody(id);

    constexpr float expectedVelocity = gravity * simulationStepSeconds;
    constexpr float expectedHeight = initialHeightMetres + expectedVelocity * simulationStepSeconds;
    std::cout << std::fixed << std::setprecision(9)
              << "dt_s=" << simulationStepSeconds
              << " y_m=" << position.GetY()
              << " vy_mps=" << velocity.GetY()
              << " tolerance=" << tolerance << '\n';
    const auto positionError = (position - JPH::RVec3{0.0f, expectedHeight, 0.0f}).Length();
    const auto velocityError = (velocity - JPH::Vec3{0.0f, expectedVelocity, 0.0f}).Length();
    return error == JPH::EPhysicsUpdateError::None &&
                   positionError <= tolerance && velocityError <= tolerance
               ? EXIT_SUCCESS
               : EXIT_FAILURE;
}

} // namespace

int main()
{
    {
        const kinetik::physics::JoltRuntime owner;
        try {
            const kinetik::physics::JoltRuntime duplicate;
            return EXIT_FAILURE;
        } catch (const std::logic_error&) {
            if (runFixedStep() != EXIT_SUCCESS) {
                return EXIT_FAILURE;
            }
        }
    }
    const kinetik::physics::JoltRuntime runtime;
    return runFixedStep();
}
