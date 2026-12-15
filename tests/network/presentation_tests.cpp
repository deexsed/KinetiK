#include <kinetik/network/presentation.hpp>

#include <algorithm>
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

void trackedTransitions()
{
    using namespace kinetik::physics;
    Actor car{1};
    car.vehicle = VehiclePose{VehicleKind::tracked};
    Presentation drive{1};
    Presentation limited{1, 4.f};
    auto moving = car;
    moving.velocity[2] = -4.f;
    require(limited.accept({1, 1, 0, 0, {moving}}) && limited.predict({1, {.throttle = 1.f}}) &&
            near(limited.sample(1).front().velocity[2], -4.f), "Prediction ignored the profile speed");
    require(drive.accept({1, 1, 0, 0, {car}}), "Missing tracked baseline");
    std::uint32_t sequence = 0;
    const auto step = [&](VehicleControl input) {
        require(drive.predict({++sequence, input}), "Rejected tracked input");
        return drive.sample(1).front();
    };
    const auto launch = step({1, 1});
    require(launch.velocity[2] < 0 && launch.rotation[1] < 0 && launch.rotation[1] > -0.003f, "Forward turn stalled or snapped at launch");
    Actor turn;
    for (int i = 0; i < 14; ++i) {
        turn = step({1, 1});
    }
    require(turn.position[0] > 0 && turn.position[2] < 0 && turn.velocity[0] > 0 && turn.rotation[1] < 0 &&
                turn.vehicle->wheelAngle > turn.vehicle->rightWheelAngle && turn.vehicle->rightWheelAngle > 0,
            "Moving turn slid along its old tangent or reversed an inner track");
    const auto coast = step({});
    const auto speed = [](const Actor& a) { return std::hypot(a.velocity[0], a.velocity[2]); };
    require(near(speed(turn) - speed(coast), trackedDeceleration * kinetik::core::simulationStepSeconds),
            "Released throttle did not slow the predicted chassis");
    const auto waiting = step({0, 1});
    require(waiting.rotation[1] < coast.rotation[1] && speed(waiting) < speed(coast),
            "Lifting the throttle interrupted the turn or failed to slow the chassis");
    Actor pivot;
    for (int i = 0; i < 9; ++i) {
        pivot = step({0, 1});
    }
    require(near(speed(pivot), 0) && pivot.rotation[1] < waiting.rotation[1], "Delayed pivot failed to start");

    car.velocity[2] = -12;
    Presentation reverse{1};
    require(reverse.accept({1, 1, 0, 0, {car}}) && reverse.predict({1, {-1, 1}}), "Reverse input rejected");
    const auto stopping = reverse.sample(1).front();
    require(stopping.velocity[2] > -12 && stopping.velocity[2] < 0 && near(stopping.rotation[1], 0),
            "Reverse turned before braking");
    for (std::uint32_t i = 2; i <= 56; ++i) {
        require(reverse.predict({i, {-1, 1}}), "Reverse replay failed");
    }
    const auto backing = reverse.sample(1).front();
    require(backing.velocity[2] > 0 && backing.rotation[1] > 0, "Reverse used forward yaw");
}

void stationaryWheels()
{
    for (unsigned axles : {2u, 3u, 4u}) {
        Actor actor{1};
        actor.vehicle = VehiclePose{kinetik::physics::VehicleKind::wheeled, axles};
        Presentation local{1};
        require(local.accept({1, 0, 0, 0, {actor}}), "Missing wheeled baseline");
        for (std::uint32_t tick = 1; tick <= 30; ++tick) {
            const float steering = tick <= 10 ? -1.0F : tick <= 20 ? 1.0F : 0.0F;
            require(local.predict({tick, {.steering = steering}}), "Wheeled steering rejected");
            const auto pose = local.sample(tick, 1.0F).front();
            require(pose.rotation == actor.rotation && pose.position == actor.position &&
                    near(pose.vehicle->steering, steering), "Stationary wheeled prediction pivoted or ignored steering");
        }
    }
}

void steeringOnset()
{
    Actor actor{1};
    actor.vehicle = VehiclePose{kinetik::physics::VehicleKind::tracked};
    Presentation local{1};
    require(local.accept({1, 0, 0, 0, {actor}}), "Missing local baseline");
    float yaw = 0;
    for (std::uint32_t tick = 1; tick <= 12; ++tick) {
        require(local.predict({tick, {.steering = 1}}), "Failed to predict onset");
        const float demand = std::min(1.0f, static_cast<float>(tick) / 6.0f);
        for (const float fraction : {0.5f, 1.0f}) {
            const auto pose = local.sample(tick, fraction).front();
            const float next = -2 * std::atan2(pose.rotation[1], pose.rotation[3]);
            require(near(next - yaw, demand * 1.6f / 120.0f), "Steering onset skipped a ramp step");
            yaw = next;
        }
        if (tick == 3) {
            const auto confirmed = local.sample(tick).front();
            require(local.accept({2, tick, tick, 0, {confirmed}}), "Mid-turn snapshot rejected");
        }
    }
}

void framePacing()
{
    PlaybackClock clock;
    double previous = clock.advance(30, 0, 0);
    // 120 Hz rendering, snapshots alternately arrive a tick late and on time.
    for (int frame = 1; frame <= 36; ++frame) {
        const auto packet = (frame / 12) * 2 + (frame % 12 >= 8 ? 1 : 0);
        const auto arrival = packet * 6 + (packet % 2) * 2;
        const auto tick = clock.advance(30U + static_cast<unsigned>(packet * 3), 0.5, (frame - arrival) * 0.5);
        require(tick - previous >= 0.474 && tick - previous <= 0.526, "Packet jitter changed frame pacing");
        previous = tick;
    }
    require(clock.advance(48, 12, 12) == 48 && clock.advance(48, 1, 13) == 48,
            "Playback extrapolated through an empty buffer");

    Actor actor{1};
    actor.vehicle = VehiclePose{kinetik::physics::VehicleKind::tracked};
    // Check reconciliation at steady lock independently of the initial ramp.
    actor.vehicle->steering = 1;
    Presentation local{1};
    require(local.accept({1, 0, 0, 0, {actor}}), "Missing local baseline");
    float yaw = 0;
    for (std::uint32_t tick = 1; tick <= 24; ++tick) {
        require(local.predict({tick, {.steering = 1}}), "Cannot predict a continuous turn");
        for (const float fraction : {0.5F, 1.0F}) {
            const auto pose = local.sample(tick, fraction).front();
            const float next = -2 * std::atan2(pose.rotation[1], pose.rotation[3]);
            require(validActor(pose) && next - yaw > 0.007F && next - yaw < 0.014F,
                    "Reconciliation reversed, froze or skipped a turn frame");
            yaw = next;
        }
        if (tick % 3 == 0) {
            // The surface limits actual yaw to 1.2 rad/s instead of 1.6.
            const float half = 0.6F * static_cast<float>(tick) * kinetik::core::simulationStepSeconds;
            actor.rotation = {0, -std::sin(half), 0, std::cos(half)};
            actor.vehicle->steering = 1;
            require(local.accept({tick / 3 + 1, tick, tick, 0, {actor}}) && local.sample(tick).front() == actor,
                    "Display smoothing contaminated the authoritative pose");
        }
    }
    require(local.sample(24, 1.1F).empty() && local.sample(24, -1.0F).empty(), "Invalid frame phase accepted");
    actor.position[0] = 4;
    require(local.accept({10, 27, 24, 1, {actor}}) && local.sample(27, 0.5F).front() == actor,
            "Local rendering interpolated through a changed collision generation");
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

void largeVehicleCorrection()
{
    Actor actor{1};
    actor.vehicle = VehiclePose{kinetik::physics::VehicleKind::tracked};
    Presentation local{1};
    require(local.accept({1, 1, 0, 0, {actor}}) && local.predict({1, {.throttle = 1}}),
            "Missing local vehicle prediction");
    const auto displayed = local.sample(2, 1.0F).front();
    actor.position[0] = 0.10F;
    require(local.accept({2, 2, 0, 0, {actor}}) && local.sample(2, 1.0F).front() == displayed,
            "Small correction skipped display smoothing");

    actor.position[0] = 0.70F;
    require(local.accept({3, 3, 0, 0, {actor}}) && local.pendingCount() == 1,
            "Large correction discarded pending input");
    const auto replayed = local.sample(3).front();
    require(replayed.position[2] < 0 && local.sample(3, 0.0F).front() == replayed &&
                local.sample(3, 1.0F).front() == replayed,
            "Display used a stale pose until the next input step");
}

Snapshot matchFrame()
{
    const VehiclePose vehicle{kinetik::physics::VehicleKind::tracked};
    return {1, 10, 0, 0, {{.id = 1, .vehicle = vehicle, .participant = Participant{0, 100, 0}},
                           {.id = 2, .vehicle = vehicle, .participant = Participant{1, 100, 0}}},
            Match{MatchPhase::waiting, 120, 3, {0, 0}}};
}

void matchTransitions()
{
    Presentation view{0};
    auto frame = matchFrame();
    require(view.accept(frame), "Waiting baseline rejected");
    ++frame.sequence;
    ++frame.tick;
    frame.match->remainingTicks = 119;
    require(!view.accept(frame), "Waiting clock changed");
    frame.match->remainingTicks = 120;
    require(view.accept(frame), "Repeated waiting snapshot rejected");

    frame.sequence += 3;
    frame.tick += 9;
    frame.match->phase = MatchPhase::playing;
    frame.match->remainingTicks = 115;
    frame.match->scores = {1, 1};
    for (auto& actor : frame.actors) actor.participant->life = 1;
    require(view.accept(frame), "Playing snapshot rejected after missing the start");
    ++frame.sequence;
    frame.tick += 3;
    const auto rejects = [&](const auto& change) {
        auto bad = frame;
        change(bad);
        require(!view.accept(bad), "Inconsistent match transition accepted");
    };
    rejects([](auto& bad) { bad.match->remainingTicks = 111; });
    rejects([](auto& bad) { bad.match->remainingTicks = 116; });
    rejects([](auto& bad) { bad.match->scores[0] = 0; });
    rejects([](auto& bad) { bad.match->scoreLimit = 4; });
    rejects([](auto& bad) { std::swap(bad.actors[0].participant->team, bad.actors[1].participant->team); });
    rejects([](auto& bad) {
        bad.match.reset();
        for (auto& actor : bad.actors) actor.participant.reset();
    });
    rejects([](auto& bad) { bad.match = Match{MatchPhase::waiting, 115, 3, {0, 0}}; });

    frame.match = Match{MatchPhase::finished, 113, 3, {1, 3}};
    frame.actors[0].participant = Participant{0, 0, 60, 2};
    require(view.accept(frame), "Early clock stop at the score limit rejected");
    const auto beforeEnd = frame.tick - 0.25;
    require(view.displaySnapshot(beforeEnd).match->phase == MatchPhase::playing &&
                view.displaySnapshot(beforeEnd).match->scores[1] == 1 &&
                view.sample(beforeEnd).front().participant->health == 100,
            "Spectator announced the result before displaying the last elimination");
    require(view.displaySnapshot(frame.tick).match == frame.match &&
                view.sample(frame.tick).front().participant->health == 0,
            "Spectator missed the result on the elimination frame");
    ++frame.sequence;
    ++frame.tick;
    rejects([](auto& bad) { --bad.match->remainingTicks; });
    rejects([](auto& bad) { ++bad.match->scores[0]; });
    rejects([](auto& bad) { --bad.actors[0].participant->respawnTicks; });
    require(view.accept(frame), "Stable finished snapshot rejected");

    Presentation shortMatch{0};
    auto immediateFinish = matchFrame();
    ++immediateFinish.sequence;
    ++immediateFinish.tick;
    immediateFinish.match->phase = MatchPhase::finished;
    immediateFinish.match->scoreLimit = 1;
    immediateFinish.match->scores[1] = 1;
    immediateFinish.actors[0].participant = Participant{0, 0, 60};
    auto waiting = matchFrame();
    waiting.match->scoreLimit = 1;
    require(shortMatch.accept(waiting) && shortMatch.accept(immediateFinish),
            "Match start and finish in one snapshot interval rejected");
    Presentation lateJoin{0};
    require(lateJoin.accept(frame), "Late join after a match finished rejected");
}

void feedbackRecipients()
{
    auto frame = matchFrame();
    frame.match->phase = MatchPhase::playing;
    Presentation observer{0}, driver{1};
    require(observer.accept(frame) && driver.accept(frame), "Playing baseline rejected");
    require(driver.predict({1, {.interact = true}, 1}), "Driver action rejected");
    ++frame.sequence;
    ++frame.tick;
    --frame.match->remainingTicks;
    frame.match->feedback = ContactFeedback::miss;
    require(!observer.accept(frame), "Observer accepted private feedback");
    frame.match->feedback = ContactFeedback::none;
    frame.match->shielded = true;
    require(!observer.accept(frame), "Observer accepted a private shield");
    frame.match->shielded = false;
    frame.match->equipped = true;
    require(!observer.accept(frame), "Observer accepted private equipment");
    frame.match->shielded = true;
    frame.match->feedback = ContactFeedback::miss;
    require(!observer.accept(frame), "Observer accepted combined private status");
    frame.processed = 1;
    require(driver.accept(frame), "Active driver lost feedback");
    frame.match->feedback = ContactFeedback::none;
    frame.match->shielded = frame.match->equipped = false;
    frame.processed = 0;
    require(observer.accept(frame), "Rejected feedback advanced observer history");

    ++frame.sequence;
    ++frame.tick;
    --frame.match->remainingTicks;
    ++frame.match->scores[1];
    frame.actors.front().participant = Participant{0, 0, 59};
    frame.processed = 1;
    frame.match->equipped = true;
    require(!driver.accept(frame), "Inactive driver accepted stale equipment");
    frame.match->equipped = false;
    frame.match->shielded = true;
    require(!driver.accept(frame), "Inactive driver accepted stale protection");
    frame.match->shielded = false;
    frame.match->feedback = ContactFeedback::miss;
    require(!driver.accept(frame), "Inactive driver accepted stale feedback");
    frame.match->feedback = ContactFeedback::none;
    require(driver.accept(frame), "Rejected feedback advanced driver history");
}

void matchPlayback()
{
    auto frame = matchFrame();
    Presentation local{1};
    Presentation remote{0};
    require(local.accept(frame) && remote.accept(frame) && local.predict({1, {1, 1, 0, 1}}) &&
                local.sample(frame.tick, 0.5F).front() == frame.actors[0], "Waiting input moved the vehicle");

    ++frame.sequence;
    frame.tick += 3;
    frame.match->phase = MatchPhase::playing;
    frame.match->remainingTicks -= 2;
    require(local.accept(frame) && remote.accept(frame) && local.sample(frame.tick).front() == frame.actors[0],
            "Entering play replayed input sent while waiting");
    require(local.inputEpoch() == 1 && !local.predict({2, {1, 1, 0, 1}}) &&
                local.predict({2, {1, 1, 0, 1}, 1}) && local.sample(frame.tick).front().position[2] < 0,
            "Playing input did not predict motion");

    auto death = frame;
    ++death.sequence;
    death.tick += 3;
    death.match->remainingTicks -= 3;
    ++death.match->scores[1];
    death.actors[0].participant = Participant{0, 0, 5};
    death.actors[0].position[0] = 0.25F;
    require(local.accept(death) && remote.accept(death) && local.sample(death.tick, 0.5F).front() == death.actors[0] &&
                remote.sample(death.tick - 1).front() == frame.actors[0] && remote.sample(death.tick).front() == death.actors[0],
            "Playback interpolated through death");
    require(local.displaySnapshot(death.tick - 1).match == death.match &&
                remote.displaySnapshot(death.tick - 1).match == frame.match,
            "Driver and spectator HUDs used the wrong playback clocks");
    require(local.predict({3, {1, 1, 0, 1}}) && local.sample(death.tick, 0.5F).front() == death.actors[0],
            "Dead input moved the vehicle or steering");

    auto premature = death;
    ++premature.sequence;
    ++premature.tick;
    --premature.match->remainingTicks;
    premature.actors[0].participant->respawnTicks = 1;
    require(!local.accept(premature), "Respawn timer advanced faster than server ticks");
    premature.actors[0].participant = Participant{0, 100, 0, 1};
    require(!local.accept(premature), "Respawn before the server deadline accepted");

    auto respawn = death;
    respawn.sequence += 3;
    respawn.tick += 9;
    respawn.match->remainingTicks -= 9;
    respawn.actors[0] = frame.actors[0];
    respawn.actors[0].participant->life = 1;
    respawn.actors[0].position[0] = 0.4F;
    require(local.accept(respawn) && remote.accept(respawn) && local.sample(respawn.tick, 0.5F).front() == respawn.actors[0] &&
                remote.sample(respawn.tick - 1).front() == death.actors[0] && remote.sample(respawn.tick).front() == respawn.actors[0],
            "Playback interpolated through respawn or replayed pre-spawn input");
    Presentation missedDeath{0};
    require(missedDeath.accept(frame) && missedDeath.accept(respawn) &&
                missedDeath.sample(respawn.tick - 1).front() == frame.actors[0],
            "Playback blended through a death and respawn hidden by packet loss");

    ++respawn.sequence;
    ++respawn.tick;
    --respawn.match->remainingTicks;
    require(local.accept(respawn) && local.pendingCount() == 3 && local.sample(respawn.tick).front() == respawn.actors[0] &&
                local.inputEpoch() == 2 && !local.predict({4, {1, 1, 0, 1}, 1}) &&
                local.predict({4, {1, 1, 0, 1}, 2}) && local.sample(respawn.tick).front().position[2] < 0,
            "Reconciliation replayed pre-spawn commands or blocked fresh input");

    ++respawn.sequence;
    ++respawn.tick;
    respawn.match->phase = MatchPhase::finished;
    respawn.match->scores[1] = respawn.match->scoreLimit;
    respawn.actors[0].participant = Participant{0, 0, 60, 2};
    require(local.accept(respawn) && local.predict({5, {1, 1, 0, 1}}) &&
                local.sample(respawn.tick, 0.5F).front() == respawn.actors[0], "Finished input moved the vehicle");
}

void teammateRespawn()
{
    auto start = matchFrame();
    start.match->phase = MatchPhase::playing;
    auto ally = start.actors.front();
    ally.id = 3;
    start.actors.push_back(ally);
    Presentation driver{1}, spectator{0}, returning{3};
    for (auto* view : {&driver, &spectator, &returning}) {
        require(view->accept(start), "Initial team snapshot rejected");
    }
    const Command command{1, {1, 1, 0, 1}, 1};
    require(driver.predict(command) && returning.predict(command), "Driver prediction failed");
    const auto driving = driver.sample(start.tick).front();

    auto next = start;
    next.sequence += 22;
    next.tick += 66;
    next.match->remainingTicks -= 66;
    ++next.match->scores[1];
    next.actors.back().participant->life = 1;
    next.actors.back().position[0] = 10;
    next.actors.front().participant->health = 50;
    next.actors.front().position[0] = 2;
    require(driver.accept(next) && spectator.accept(next) && returning.accept(next),
            "Lost death snapshots prevented recovery");
    const auto midway = spectator.sample(start.tick + 33);
    require(near(midway.front().position[0], 1) && midway.back() == ally,
            "Only the respawned teammate should skip interpolation");
    require(near(driver.sample(next.tick).front().position[2], driving.position[2]) &&
                driving.position[2] < 0 && returning.sample(next.tick).back() == next.actors.back(),
            "An ally respawn suppressed the driver's input or replayed a previous life");

    ++next.sequence;
    ++next.tick;
    --next.match->remainingTicks;
    auto swapped = next;
    std::swap(swapped.actors.front().participant->life, swapped.actors.back().participant->life);
    auto healed = next;
    healed.actors.front().participant->health = 100;
    auto replaced = next;
    replaced.actors.back().id = 4;
    require(!driver.accept(swapped) && !driver.accept(healed) && !driver.accept(replaced) &&
                driver.pendingCount() == 1 && driver.accept(next), "Invalid life transition changed prediction");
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
    trackedTransitions();
    stationaryWheels();
    steeringOnset();
    framePacing();
    reconciliation();
    largeVehicleCorrection();
    matchTransitions();
    feedbackRecipients();
    matchPlayback();
    teammateRespawn();
    boundsAndMetrics();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
