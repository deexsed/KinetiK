#include <kinetik/network/presentation.hpp>

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {

using namespace kinetik::network;

void require(bool result, const char* message)
{
    if (!result) {
        throw std::runtime_error{message};
    }
}

bool near(float actual, float expected)
{
    return std::abs(actual - expected) < 1e-5F;
}

void remoteHistory()
{
    Presentation view{0};
    const Snapshot first{1, 10, 0, 0, {{1}, {2}, {4}}};
    const Snapshot last{4, 16, 0, 0, {{2, {6, 12, -6}, {0, 1, 0, 0}, {3, 0, 0}}, {3},
                                      {4, {}, {0, 0, 0, -1}}}};
    require(view.sample(1).empty() && view.accept(first) && view.accept(last) && !view.predict({1, {1}}),
            "Spectator failed to initialize or accepted a local command");
    require(!view.accept(first) && !view.accept(last) && !view.accept({5, 15, 0, 0, {{1}}}) &&
                !view.accept({5, 17, 1, 0, {{1}}}), "Accepted a stale snapshot or spectator input acknowledgement");
    require(view.sample(-1) == first.actors && view.sample(16) == last.actors && view.sample(20) == last.actors &&
                view.sample(std::numeric_limits<double>::quiet_NaN()).empty(),
            "Sampling extrapolated beyond authoritative history");
    const auto sample = view.sample(11.5);
    require(sample.size() == 3 && sample[0] == first.actors[0] && sample[1].id == 2 &&
                sample[1].position == std::array{1.5F, 3.0F, -1.5F} && near(sample[1].velocity[0], 0.75F),
            "Fractional tick lost actor identity, position or velocity across packet loss");
    require(near(sample[1].rotation[1], 0.38268343F) && near(sample[1].rotation[3], 0.92387953F) &&
                validActor(sample[1]) && sample[2] == first.actors[2],
            "Quaternion interpolation took the long arc or failed on antipodal representations");
    require(view.accept({5, 17, 0, 1, {{3}}}) && !view.accept({6, 18, 0, 0, {{4}}}) &&
                view.sample(10) == std::vector<Actor>{{3}}, "Blended poses through a destruction change");
}

void vehiclePlayback()
{
    using kinetik::physics::VehicleKind;
    for (const auto kind : {VehicleKind::tracked, VehicleKind::wheeled}) {
        Actor actor{1};
        actor.vehicle = VehiclePose{kind, kind == VehicleKind::tracked ? 0U : 3U};
        actor.vehicle->turretYaw = 3.1F;
        const Snapshot first{1, 1, 0, 0, {actor}};
        Presentation local{1};
        require(local.accept(first) && local.predict({1, {1, 0, 0, 1}}), "Failed to predict vehicle");
        const auto predicted = local.sample(1).front();
        require(predicted.position[2] < 0 && predicted.vehicle->turretYaw > 3.1F &&
                predicted.vehicle->wheelAngle > 0, "Local movement or visual input was delayed");
        actor.vehicle->turretYaw = -3.1F;
        actor.vehicle->suspensionCompression = 1;
        require(local.accept({2, 4, 1, 0, {actor}}) && local.pendingCount() == 0 &&
                local.sample(4).front() == actor, "Acknowledged motion was applied twice");
        require(local.predict({2, {.steering = 1}}), "Steering input rejected");
        const auto stationary = local.sample(4).front();
        require(stationary.position == actor.position &&
                (stationary.rotation[1] < 0) == (kind == VehicleKind::tracked),
                "Only tracks should pivot at zero speed");
        Presentation remote{0};
        require(remote.accept(first) && remote.accept({2, 4, 0, 0, {actor}}), "Remote vehicle rejected");
        const auto mid = remote.sample(2.5).front().vehicle.value();
        require(std::abs(mid.turretYaw) > 3.14F && near(mid.suspensionCompression, 0.5F),
                "Vehicle visual state crossed the long arc or jumped");
        actor.vehicle.reset();
        require(!remote.accept({3, 7, 0, 0, {actor}}), "Vehicle layout disappeared mid-session");
    }
}

void reconciliation()
{
    for (const float sign : {-1.0F, 1.0F}) {
        Presentation edge{1};
        const Actor initial{1, {sign * 100'000.0F, 0, 0}};
        require(edge.accept({1, 1, 0, 0, {initial}}) && edge.predict({1, {.throttle = sign, .interact = true}}) &&
                    edge.sample(1).at(0) == initial && edge.predict({2, {-sign}}) &&
                    std::abs(edge.sample(1).at(0).position[0]) < 100'000.0F,
                "Prediction crossed a world boundary or blocked the return trip");
    }
    Presentation view{2};
    require(!view.predict({1, {.throttle = 1, .interact = true}}) && view.sample(0).empty() && !view.pendingCount() &&
                !view.accept({1, 1, 1, 0, {{2}}}) &&
                !view.accept({1, 1, 0, 0, {{1}}}) && view.accept({1, 1, 0, 0, {{1}, {2}}}),
            "Prediction started without a valid local baseline");
    require(!view.predict({2, {1}}) && !view.predict({1, {std::numeric_limits<float>::infinity()}}) &&
                view.predict({1, {.throttle = 1, .interact = true}}) && !view.predict({1, {1}}) && view.predict({2, {-0.5F}}) &&
                near(view.sample(1).at(1).position[0], 0.025F), "Prediction did not consume consecutive fixed steps");
    require(!view.accept({2, 2, 2, 0, {{2}}}) && !view.accept({2, 5, 3, 0, {{2}}}) &&
                view.pendingCount() == 2 && view.correctionCount() == 0, "Impossible acknowledgement changed history");
    require(view.accept({2, 3, 1, 0, {{1, {2, 0, 0}}, {2}}}) && view.pendingCount() == 1,
            "Server collision did not consume the acknowledged input");
    const auto halfway = view.sample(2);
    require(halfway.size() == 2 && near(halfway[0].position[0], 1) && near(halfway[1].position[0], -0.025F) &&
                near(halfway[1].velocity[0], -1.5F) && view.correctionCount() == 1 && near(view.correctionP95(), 0.05F),
            "Local prediction lagged behind remote playback or replayed an acknowledged command");
    require(!view.accept({3, 4, 0, 1, {{2}}}) && view.accept({3, 4, 1, 1, {{2}}}) &&
                view.pendingCount() == 1 && near(view.sample(4).at(0).position[0], -0.025F) &&
                view.accept({4, 5, 2, 1, {{2, {-0.025F, 0, 0}}}}) && !view.pendingCount() &&
                view.correctionCount() == 1, "Generation change lost pending input or counted a false correction");
}

void boundsAndMetrics()
{
    Presentation view{1};
    require(view.accept({1, 1, 0, 0, {{1}}}) && view.correctionP95() == 0, "Invalid initial diagnostics");
    for (std::uint32_t i = 1; i <= inputWindow; ++i) {
        require(view.predict({i, {0}}), "Input window filled too early");
    }
    require(!view.predict({inputWindow + 1, {1}}) && view.accept({2, inputWindow + 1, inputWindow, 0, {{1}}}) &&
                view.predict({inputWindow + 1, {0}}), "Input window exceeded its bound or did not recover");
    float x = 0;
    for (std::uint32_t i = 1; i <= 1044; ++i) {
        x += i <= 20 ? static_cast<float>(i) : 1.0F;
        require(view.accept({2 + i, inputWindow + 1 + i, inputWindow + 1, 0, {{1, {x, 0, 0}}}}),
                "Rejected a valid authoritative correction");
        if (i == 20) {
            require(view.correctionP95() == 19, "Wrong nearest-rank p95");
        }
    }
    require(view.correctionCount() == 1044 && view.correctionP95() == 1,
            "Correction history did not evict old samples");
}

} // namespace

int main() try
{
    remoteHistory();
    vehiclePlayback();
    reconciliation();
    boundsAndMetrics();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
