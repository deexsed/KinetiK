#include "match_hud.hpp"
#include "hud_font.hpp"
#include <kinetik/rendering/overlay_pass.hpp>
#include "network_scene.hpp"
#include "vehicle_camera.hpp"
#include <kinetik/rendering/effects.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {

using namespace kinetik;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void hudLayout()
{
    using enum network::MatchPhase;
    using sandbox::MatchView;
    const MatchView spectatorWin{finished, {999, 1000}, 1000, 3569, std::nullopt};
    const std::array views{
        MatchView{waiting, {0, 0}, 1000, 3600, 0, 100},
        MatchView{playing, {999, 998}, 1000, 3599, 1, 0, 600},
        MatchView{playing, {45, 85}, 120, 1, 0, 1, 0, network::ContactFeedback::segment},
        MatchView{playing, {0, 0}, 1000, 3600, 1, 100, 0, network::ContactFeedback::miss},
        MatchView{playing, {1, 0}, 1000, 3599, 1, 50, 0, network::ContactFeedback::hit},
        MatchView{playing, {999, 998}, 1000, 3599, 1, 100, 0, network::ContactFeedback::segment, false, true, true},
        MatchView{playing, {1, 2}, 5, 59, std::nullopt},
        spectatorWin,
        MatchView{finished, {1, 2}, 5, 0, 0},
        MatchView{finished, {1, 2}, 5, 0, 1},
        MatchView{finished, {2, 2}, 5, 0, 1}};
    for (const auto& view : views) {
        for (const auto [w, h] : {std::pair{64u, 64u}, {183u, 103u}, {184u, 104u}, {320u, 180u},
                                  {368u, 208u}, {960u, 540u}, {961u, 541u}, {1920u, 1080u}, {3840u, 2160u}}) {
            for (const float scale : {1.0f, 1.5f, 2.0f, 2.5f, 4.0f}) {
                const auto hud = sandbox::matchHud(view, w, h, scale);
                require(!hud.empty() && hud.size() % 6 == 0 && hud.size() <= rendering::maxOverlayVertices,
                        "HUD stream exceeds the Vulkan budget or has incomplete quads");
                for (std::size_t i = 0; i < hud.size(); i += 6) {
                    const auto middle = static_cast<float>(h / 2);
                    require(hud[i + 2].position[1] <= middle - 2 || hud[i].position[1] >= middle + 2,
                            "HUD covered the middle of the playfield");
                }
                for (const auto& vertex : hud) {
                    const auto [x, y, z] = vertex.position;
                    require(x >= 0 && x <= w && y >= 0 && y <= h && z == 0 &&
                            x == std::floor(x) && y == std::floor(y), "HUD left its native pixel grid");
                }
            }
        }
    }
    const auto healthWidth = [](unsigned health) {
        const auto hud = sandbox::matchHud({playing, {1, 2}, 10, 63, 1, health}, 960, 540, 1.0f);
        const auto& right = hud.back().position;
        return hud[hud.size() - 5].position[0] - right[0];
    };
    require(healthWidth(100) == 192 && healthWidth(50) == 96, "Health bar disagrees with the displayed HP");
    require(sandbox::matchResult(spectatorWin, true) == "T2 WINS", "Compact spectator label lost the winner");
    const auto checkLine = [](MatchView view, unsigned width, unsigned height, int y, std::string_view line) {
        const auto hud = sandbox::matchHud(view, width, height, 1.0f);
        int left = static_cast<int>(width / 2) - (static_cast<int>(line.size()) * 6 - 1) / 2;
        for (const auto ch : line) {
            for (int row = 0; row < 7; ++row) {
                unsigned pixels{};
                for (std::size_t i = 0; i < hud.size(); i += 6) {
                    if (hud[i].colorLinear[0] < 0.5f) continue;
                    const auto& a = hud[i].position;
                    const auto& b = hud[i + 2].position;
                    if (a[1] > y + row || b[1] <= y + row) continue;
                    for (int col = 0; col < 5; ++col) {
                        if (a[0] <= left + col && b[0] > left + col) pixels |= 16u >> col;
                    }
                }
                require(pixels == sandbox::hudGlyph(ch)[row], "Unexpected compact HUD glyph");
            }
            left += 6;
        }
    };
    checkLine({playing, {1, 0}, 2, 60, 1, 0, 0, network::ContactFeedback::none, true}, 64, 64, 38, "SPAWN WAIT");
    checkLine(spectatorWin, 64, 64, 21, "LIMIT 1000");
    checkLine({playing, {0, 0}, 2, 30, 0, 100, 0, network::ContactFeedback::miss}, 184, 104, 39, "MISS");
    checkLine(spectatorWin, 64, 64, 38, "T2 WINS");
    checkLine(spectatorWin, 64, 64, 52, "SCORE");
    checkLine({finished, {0, 0}, 2, 0, 0}, 183, 103, 91, "TIME UP");
    checkLine({playing, {0, 0}, 2, 30, 0, 100, 0, network::ContactFeedback::miss}, 64, 64, 38, "MISS");
    const MatchView protectedDriver{playing, {0, 0}, 2, 30, 0, 100, 0, network::ContactFeedback::hit, false, true, true};
    checkLine(protectedDriver, 64, 64, 52, "T1 100 S G");
    checkLine(protectedDriver, 64, 64, 38, "HIT");
    checkLine(protectedDriver, 184, 104, 66, "SHIELD / GEAR");
}

void matchHud()
{
    using enum network::MatchPhase;
    network::Snapshot snapshot{};
    sandbox::MatchDisplay display;
    require(!display.update(snapshot, 0), "A snapshot without a match requested a match view");
    snapshot.match = network::Match{waiting, 3600, 5, {0, 0}};
    const auto waitingView = display.update(snapshot, 0).value();
    require(waitingView == sandbox::MatchView{waiting, {0, 0}, 5, 60, std::nullopt} &&
                sandbox::matchResult(waitingView).empty() && sandbox::matchTitle(waitingView) ==
                "KinetiK - TDM | Team 1 0 - 0 Team 2 (limit 5) | 1:00 | Waiting for players",
            "Waiting match title lost the timer, score limit or phase");

    network::Actor ally{2};
    ally.participant = network::Participant{0, 19, 0};
    network::Actor local{5};
    local.participant = network::Participant{1, 74, 0};
    snapshot.actors = {ally, local};
    snapshot.match = network::Match{playing, 3661, 5, {2, 4}};
    const auto active = display.update(snapshot, 5).value();
    require(active == sandbox::MatchView{playing, {2, 4}, 5, 62, 1, 74, 0} &&
                sandbox::matchResult(active).empty() && sandbox::matchTitle(active) ==
                "KinetiK - TDM | Team 1 2 - 4 Team 2 (limit 5) | 1:02 | You: Team 2 | HP 74",
            "Active match title did not display the score, rounded timer or local participant");
    snapshot.match->feedback = network::ContactFeedback::hit;
    const auto hit = display.update(snapshot, 5).value();
    require(hit.feedback == network::ContactFeedback::hit && sandbox::matchTitle(hit).ends_with(" | HIT"),
            "Driver lost authoritative hit confirmation");
    snapshot.match->equipped = true;
    require(sandbox::matchTitle(display.update(snapshot, 5).value()).ends_with(" | GEAR | HIT"),
            "Equipment disappeared during contact feedback");
    snapshot.match->shielded = true;
    require(sandbox::matchTitle(display.update(snapshot, 5).value()).ends_with(" | SHIELD / GEAR | HIT"),
            "Combined effects did not reach the driver");
    snapshot.match->equipped = false;
    require(sandbox::matchTitle(display.update(snapshot, 5).value()).ends_with(" | SHIELD | HIT"),
            "Expired equipment remained visible");
    snapshot.match->shielded = false;
    require(display.update(snapshot, 5) == hit, "Expired shield remained visible");
    snapshot.match->shielded = snapshot.match->equipped = true;
    const auto observer = display.update(snapshot, 0).value();
    require(observer == sandbox::MatchView{playing, {2, 4}, 5, 62, std::nullopt} &&
                display.update(snapshot, 9) == observer && sandbox::matchTitle(observer) ==
                "KinetiK - TDM | Team 1 2 - 4 Team 2 (limit 5) | 1:02",
            "An observer or an absent seat received another participant's health");
    snapshot.actors.back().participant = network::Participant{1, 0, 1};
    snapshot.match->remainingTicks = 1;
    const auto dead = display.update(snapshot, 5).value();
    require(!dead.shielded && !dead.equipped && dead.feedback == network::ContactFeedback::none &&
            dead.seconds == 1 && dead.respawnSeconds == 1 && sandbox::matchTitle(dead) ==
                "KinetiK - TDM | Team 1 2 - 4 Team 2 (limit 5) | 0:01 | You: Team 2 | HP 0 | Respawn in 1s",
            "A pending sub-second timeout was shown as zero or the respawn state was lost");
    snapshot.tick += 3;
    const auto blocked = display.update(snapshot, 5).value();
    require(blocked.waitingForSpawn && !blocked.respawnSeconds &&
                sandbox::matchTitle(blocked).ends_with("HP 0 | Waiting for spawn"),
            "Blocked spawn left a one-second countdown on screen");
    snapshot.tick += 180;
    require(display.update(snapshot, 5) == blocked, "Blocked spawn timer restarted after a snapshot gap");
    snapshot.actors.back().participant = network::Participant{1, 0, 1, 1};
    snapshot.tick += 120;
    require(display.update(snapshot, 5) == dead, "New life inherited a previous spawn delay");
    snapshot.tick += 3;
    require(display.update(snapshot, 5)->waitingForSpawn, "Second blocked spawn was not detected");
    snapshot.actors.back().participant = network::Participant{1, 100, 0, 2};
    snapshot.match->feedback = network::ContactFeedback::none;
    snapshot.match->shielded = snapshot.match->equipped = false;
    snapshot.tick += 3;
    const auto alive = display.update(snapshot, 5).value();
    require(!alive.waitingForSpawn && alive.health == 100 && !alive.respawnSeconds,
            "Spawn wait survived a successful respawn");
    snapshot.actors.back().participant = network::Participant{1, 0, 1, 2};
    snapshot.match = network::Match{finished, 0, 5, {4, 4}};
    const auto tied = display.update(snapshot, 5).value();
    require(tied.respawnSeconds == 0 && sandbox::matchResult(tied) == "DRAW" && sandbox::matchTitle(tied) ==
                "KinetiK - TDM | Team 1 4 - 4 Team 2 (limit 5) | 0:00 | DRAW | You: Team 2 | HP 0",
            "The result omitted a draw or kept the respawn countdown after the match");
    snapshot.match->scores = {5, 4};
    require(sandbox::matchResult(display.update(snapshot, 0).value()) == "TEAM 1 WINS" &&
                sandbox::matchResult(display.update(snapshot, 5).value()) == "DEFEAT",
            "Team 1 win was not displayed for a spectator and a player on the losing team");
    snapshot.match->scores = {4, 5};
    const auto won = display.update(snapshot, 5).value();
    require(sandbox::matchResult(display.update(snapshot, 0).value()) == "TEAM 2 WINS" &&
                sandbox::matchResult(won) == "VICTORY" && sandbox::matchTitle(won).contains(" | VICTORY | "),
            "Team 2 win was not displayed for a spectator and a player on the winning team");
}

void posedScene()
{
    constexpr core::Uuid decoration{std::byte{1}}, wall{std::byte{2}}, car{std::byte{3}}, box{std::byte{4}};
    constexpr float half = 0.70710678F;
    constexpr std::array<float, 4> identity{0, 0, 0, 1};
    constexpr world::AffineMatrix source{0, 2, 0, 0, 3, 0, 0, 0, 0, 0, 4, 0, 10, 21, 30, 1};
    serialization::MapPackage map{};
    map.entityIds = {decoration, wall, car, box};
    map.instances = {{wall, wall, source}, {car, car, source}};
    map.bodies = {{wall, world::MotionType::staticBody, 1, false, 0, world::DestructibleSegment{}},
                  {car, world::MotionType::kinematic, 1, false, 0}, {box, world::MotionType::dynamic, 1, false, 0}};
    const std::array meshes{rendering::SolidMeshInstance{0, source},
                            rendering::SolidMeshInstance{1, source, world::SurfaceFinish::chalk}};
    const std::array boxes{serialization::StaticBox{wall, {}, {1, 1, 1}, identity},
                           serialization::StaticBox{car, {10, 20, 30}, {2, 3, 4}, {0, 0, half, half}},
                           serialization::StaticBox{box, {0, 3, 0}, {1, 1, 1}, identity}};
    const std::array poses{network::Actor{3, {4, 5, 6}}, network::Actor{4, {0, 1, 0}, {0, 1, 0, 0}}};
    sandbox::NetworkScene scene;
    scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; });
    require(scene.newlyDestroyed.empty() && scene.decalReceivers.empty(),
            "Baseline emitted destruction or used a moving or destructible surface for decals");
    scene.apply(poses);
    constexpr world::AffineMatrix expected{2, 0, 0, 0, 0, -3, 0, 0, 0, 0, 4, 0, 5, 5, 6, 1};
    const auto matches = [&](const auto& matrix) {
        return std::ranges::equal(matrix, expected, [](double a, double b) { return std::abs(a - b) < 1e-9; });
    };
    require(scene.instances.size() == 2 && scene.instances.front().worldFromModel == source &&
                matches(scene.instances.back().worldFromModel), "Pose lost a pivot, rotation, scale or reflection");
    require(scene.boxes[1].center == poses[0].position && scene.boxes[1].rotation == poses[0].rotation &&
                scene.boxes[2].center == poses[1].position && scene.boxes[2].rotation == poses[1].rotation,
            "Collider poses differ from sampled actors");
    scene.apply(poses);
    require(matches(scene.instances.back().worldFromModel), "Repeated presentation accumulated a transform");
    const auto destroyed = [&](const auto& id) { return id == wall; };
    scene.synchronize(map, boxes, meshes, 1, destroyed);
    require(scene.newlyDestroyed == std::vector<std::size_t>{0}, "Missing destruction effect event");
    scene.synchronize(map, boxes, meshes, 1, destroyed);
    require(scene.newlyDestroyed.empty(), "Repeated generation duplicated a destruction effect");
    scene.apply(poses);
    require(scene.visibleBoxes == std::vector<std::size_t>{1, 2} && scene.instances.size() == 1 &&
                scene.instances.front().meshIndex == 1 && scene.instances.front().finish == world::SurfaceFinish::chalk &&
                matches(scene.instances.front().worldFromModel), "Destruction broke collider or GPU mesh bindings");
    sandbox::NetworkScene late;
    late.synchronize(map, boxes, meshes, 1, destroyed);
    require(late.newlyDestroyed.empty(), "Late join replayed a previous destruction effect");
    late.apply(poses);
    require(late.visibleBoxes == scene.visibleBoxes && late.instances.size() == 1 &&
                matches(late.instances.front().worldFromModel), "Late join briefly restored a destroyed segment");
    try {
        scene.apply(std::array{network::Actor{2}, network::Actor{4}});
    } catch (const std::runtime_error&) {
        require(matches(scene.instances.front().worldFromModel), "Rejected snapshot changed the scene");
        return;
    }
    throw std::runtime_error{"Accepted an unbound actor"};
}

void destructionBurst()
{
    constexpr core::Uuid floorId{std::byte{1}}, wall{std::byte{2}};
    constexpr world::AffineMatrix identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    serialization::MapPackage map{};
    map.entityIds = {floorId, wall};
    map.instances = {{floorId, floorId, identity}, {wall, wall, identity}};
    map.bodies = {{floorId, world::MotionType::staticBody, 1, false, 0},
                  {wall, world::MotionType::staticBody, 1, false, 0, world::DestructibleSegment{100, 2}}};
    const std::array boxes{serialization::StaticBox{floorId, {0, -1, 0}, {3, 1, 3}, {0, 0, 0, 1}},
                           serialization::StaticBox{wall, {0, 1, 0}, {1, 1, 0.1f}, {0, 0, 0, 1}}};
    const std::array meshes{rendering::SolidMeshInstance{0, identity}, rendering::SolidMeshInstance{1, identity}};
    sandbox::NetworkScene scene;
    scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; });
    scene.synchronize(map, boxes, meshes, 2, [&](const auto& id) { return id == wall; });
    require(scene.decalReceivers.size() == 1 && scene.decalReceivers.front().id == floorId,
            "Static surface lost or duplicated after skipping a generation");
    rendering::DestructionEffects effects{64, 8, 2};
    const auto now = core::MonotonicClock::now();
    scene.emitEffects(effects, now, map);
    const auto view = rendering::EditorCamera{}.viewProjection(1.0f);
    const auto batch = effects.vertices(now, view);
    require(effects.debrisTriangles() >= 4 && effects.debrisTriangles() <= 12 &&
                batch.size() == 36 + 8 * 6 + effects.debrisTriangles() * 3, "Incorrect segment burst or mark size");
    scene.synchronize(map, boxes, meshes, 3, [&](const auto& id) { return id == wall; });
    require(scene.newlyDestroyed.empty(), "A later generation replayed an old destruction effect");
}

void partAsset()
{
    serialization::Mesh mesh;
    for (unsigned i = 0; i < 8; ++i) {
        mesh.vertices.push_back({{(i & 1) ? 0.5F : -0.5F, (i & 2) ? 0.5F : -0.5F, (i & 4) ? 0.5F : -0.5F}});
    }
    mesh.indices = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                    2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    mesh.primitives.push_back({0, 36});
    require(sandbox::unitPartsMesh(mesh), "Centred unit cube was rejected");
    mesh.indices[5] = 1;
    require(!sandbox::unitPartsMesh(mesh), "Duplicated triangle was accepted as a complete face");
    mesh.indices[5] = 2;
    mesh.vertices[3].position[0] = 1;
    require(!sandbox::unitPartsMesh(mesh), "Arbitrary mesh was accepted as a unit cube");
}

template<class F>
void rejects(F operation)
{
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error{"Accepted an invalid modular vehicle binding"};
}

void driveMotion()
{
    using namespace sandbox;
    using enum PartRole;
    constexpr std::array<float, 4> identity{0, 0, 0, 1};
    constexpr core::Uuid body{std::byte{1}}, leftId{std::byte{2}}, rightId{std::byte{3}};
    constexpr auto near = [](double a, double b) { return std::abs(a-b) < 1e-5; };
    const auto layout = network::VehiclePose{physics::VehicleKind::tracked, 0, 0, 0, 0, 0, .2142857f};
    std::array actors{network::Actor{1, {0,.88f,0}, identity, {}, layout}};
    constexpr std::array road{
        serialization::StaticBox{{}, {0,-.1f,0}, {3,.1f,3}, identity},
        serialization::StaticBox{{}, {-.78f,.04f,-1.13f}, {.3f,.04f,.25f}, identity}};
    SupportTravel supports{layout};
    supports.probe(actors.front(), road, std::array<std::size_t,2>{0,1});
    require(near(supports.lift(false,-1.13,0), .07) && near(supports.lift(true,-1.13,0), -.01) &&
            near(supports.lift(false,1.13,0), -.01), "One raised support moved the entire suspension");
    supports.probe(actors.front(), road, std::array<std::size_t,1>{0});
    require(near(supports.lift(false,-1.13,0), 0), "Removed step retained its contact");

    serialization::MapPackage map{};
    map.entityIds = {body, leftId, rightId};
    constexpr world::AffineMatrix unit{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    for (const auto& id : map.entityIds) map.instances.push_back({id, id, unit});
    map.bodies = {{body, world::MotionType::dynamic, 1, false, 0}};
    const std::array boxes{serialization::StaticBox{body, {0,.88f,0}, {1,1,1}, identity}};
    std::vector meshes(3, rendering::SolidMeshInstance{0,unit});
    for (const auto role : {leftSprint, leftCrawler}) {
        const bool heavy = role == leftCrawler;
        const ShoeLoop loop{role,1};
        require(loop.count == (heavy ? 66 : 60), "Drive count disagrees with the asset");
        const std::array parts{PartBinding{1,0,role,0}, PartBinding{2,0,heavy ? rightCrawler : rightSprint,0}};
        for (unsigned i : {1u,2u}) {
            auto& m = meshes[i].worldFromModel;
            m[12] = i==1 ? -.85 : .85;
            m[13] = .036;
            m[14] = -loop.base/2;
        }
        NetworkScene scene;
        scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; }, parts);
        auto& pose = *actors.front().vehicle;
        pose = layout;
        scene.apply(actors);
        const auto count = 1 + 2*loop.count;
        require(scene.instances.size() == count && near(scene.instances[1].worldFromModel[13],.036) &&
                near(scene.instances[2+loop.count/2].worldFromModel[13],.036+2*loop.radius),
                "Track contact surface or upper return misplaced");
        const float step = static_cast<float>(loop.pitch / (.30*4));
        pose.wheelAngle = step;
        pose.rightWheelAngle = -step;
        scene.apply(actors);
        const auto a = scene.instances[1].worldFromModel[14];
        const auto b = scene.instances[2].worldFromModel[14];
        require(near(a,-loop.base/2 + loop.pitch*.25) && near(b,-loop.base/2 + loop.pitch*.75),
                "Differential pivot did not advance the tracks in opposite directions");
        pose = layout;
        scene.apply(actors);
        require(scene.instances.size() == count && near(scene.instances[1].worldFromModel[14],-loop.base/2),
                "Reversing left duplicate links or failed to restore the initial phase");
    }
    WheelRotation spin;
    const network::VehiclePose six{physics::VehicleKind::wheeled,3,1,0,.4f,-.4f};
    WheelRotation leftSpin, rightSpin;
    const auto leftWheel = partMotion({0,0,leftMiddle,.3f},six,leftSpin);
    const auto rightWheel = partMotion({0,0,rightMiddle,.3f},six,rightSpin);
    require(near(leftWheel.rotation[0], -std::sin(.2)) && near(rightWheel.rotation[0], std::sin(.2)) &&
            leftWheel.rotation[1] == 0 && rightWheel.rotation[1] == 0,
            "6x6 centre wheels steered or lost independent travel");
    const network::VehiclePose eight{physics::VehicleKind::wheeled,4,1};
    const auto front = partMotion({0,0,leftFront,.3f},eight,spin);
    const auto second = partMotion({0,0,leftTandem,.3f},eight,spin);
    require(front.rotation[1] < second.rotation[1] && second.rotation[1] < 0 &&
            partMotion({0,0,leftRear,.3f},eight,spin).rotation == identity,
            "8x8 steering did not diminish towards the fixed rear bogie");
}

void boundParts()
{
    using namespace sandbox;
    using enum PartRole;
    constexpr core::Uuid wall{std::byte{1}}, chassis{std::byte{2}}, hub{std::byte{3}}, cap{std::byte{4}};
    constexpr core::Uuid second{std::byte{5}}, frame{std::byte{6}};
    const auto prefix = core::uuidString(hub) + ":" + core::uuidString(chassis) + ":";
    const auto mount = parsePart(prefix + "right-front");
    require(mount.part == hub && mount.chassis == chassis && mount.role == rightFront,
            "Part argument lost a UUID or side");
    rejects([&] { (void)parsePart(prefix + "top:fixed"); });
    rejects([&] { (void)parsePart(prefix + "Left"); });
    rejects([&] { (void)parsePart("1:2:top"); });
    rejects([&] { (void)parsePart(prefix.substr(1) + "fixed"); });
    rejects([&] { (void)parsePart(core::uuidString({}) + prefix.substr(36) + "left"); });

    constexpr float half = 0.70710678F;
    constexpr std::array<float, 4> identity{0, 0, 0, 1};
    constexpr world::AffineMatrix source{0, 2, 0, 0, 3, 0, 0, 0, 0, 0, 4, 0, 9, 21, 30, 1};
    serialization::MapPackage map{};
    map.entityIds = {wall, chassis, hub, cap, second, frame};
    for (const auto& id : map.entityIds) {
        map.instances.push_back({id, id, source});
    }
    map.bodies = {{wall, world::MotionType::staticBody, 1, false, 0}, {chassis, world::MotionType::dynamic, 1, false, 0},
                  {second, world::MotionType::dynamic, 1, false, 0}};
    const std::array boxes{serialization::StaticBox{wall, {}, {1, 1, 1}, identity},
                           serialization::StaticBox{chassis, {10, 20, 30}, {1, 1, 1}, {0, 0, half, half}},
                           serialization::StaticBox{second, {}, {1, 1, 1}, identity}};
    map.meshes.push_back({hub, {}, {}});
    std::array<serialization::Mesh, 1> resources;
    auto& rim = resources.front();
    rim.vertices = {{{1, 0.05F, 0}}, {{0, 0, 0.05F}}, {{0, 0, -0.05F}}, {{0, 1, 1}}};
    rim.indices = {0, 1, 2};
    rejects([&] { (void)rollingRadius({}, source, boxes[1]); });
    const auto invalid = [&](std::initializer_list<PartRequest> list) {
        rejects([&] { (void)resolveParts(map, list, boxes, resources); });
    };
    invalid({{chassis, chassis, fixed}});
    invalid({{chassis, second, top}});
    invalid({{wall, chassis, top}});
    invalid({{hub, wall, fixed}});
    invalid({{hub, cap, top}});
    invalid({{core::Uuid{std::byte{7}}, chassis, fixed}});
    invalid({mount, {hub, second, leftRoller}});
    invalid({mount, {cap, chassis, rightFront}});
    invalid({{hub, chassis, top}, {cap, chassis, top}});
    invalid({{hub, chassis, fanLeft}});
    invalid({{hub, chassis, rightSprint}});
    invalid({{hub, chassis, leftMiddle}});
    invalid({{hub, chassis, leftMiddle}, {cap, chassis, rightMiddle}, {frame, chassis, leftTandem}});
    invalid({{hub, chassis, leftCrawler}, {cap, chassis, rightSprint}});
    invalid({{hub, chassis, hullNear}, {cap, chassis, hullFar}});

    const std::array requests{mount, PartRequest{cap, chassis, top}, PartRequest{frame, chassis, fixed}};
    const auto parts = resolveParts(map, requests, boxes, resources);
    require(std::abs(parts.front().radius - 0.2F) < 1e-6F,
            "Rolling radius included axle width, translation or unreferenced vertices");
    const std::vector meshes(map.instances.size(), rendering::SolidMeshInstance{0, source});
    network::VehiclePose pose{physics::VehicleKind::wheeled, 2};
    pose.suspensionCompression = 0.2142857F;
    std::array actors{network::Actor{2, {4, 5, 6}, identity, {}, pose}, network::Actor{5}};
    NetworkScene scene;
    scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; }, parts);
    scene.apply(actors);
    actors[0].participant = network::Participant{0, 100, 0};
    scene.apply(actors);
    const auto live = vehiclePaint(actors[0].participant);
    require(scene.instances[1].albedoTint == live && scene.instances[3].albedoTint == live &&
                scene.instances[5].albedoTint == live && scene.instances[2].albedoTint == TeamColor{} &&
                scene.instances[0].albedoTint == TeamColor{} && scene.instances[4].albedoTint == TeamColor{},
            "Team paint escaped the authored hull, top or frame");
    {
        using namespace std::chrono_literals;
        game::Lineup lineup;
        auto& skin = lineup.vehicles[chassis].skin;
        skin = {{1.f, 0.f, 0.f}, game::Trail::spark};
        const auto quality = rendering::qualitySettings(rendering::Quality::low);
        const auto view = rendering::EditorCamera{}.viewProjection(1.f);
        const core::MonotonicClock::time_point start{};
        const auto sample = [&](auto time) {
            scene.apply(actors, std::nullopt, &lineup);
            return scene.withTrails({}, actors, time, quality, view);
        };
        require(sample(start).empty(), "Parked chassis emitted sparks");
        const auto paint = scene.instances[1].albedoTint;
        require(paint != live && paint[2] > paint[0] && paint[3] == live[3] &&
                    scene.instances[3].albedoTint == live && scene.instances[5].albedoTint == paint &&
                    scene.instances[2].albedoTint == TeamColor{} && scene.instances[4].albedoTint == TeamColor{},
                "Lineup skin obscured the team, altered a wheel or leaked to another seat");
        actors[0].velocity[2] = -5.f;
        const auto sparks = sample(start);
        require(sparks.size() == 24 && sparks[0].colorLinear[0] > 1.f && sparks[1].colorLinear[3] == 0 &&
                    sparks[0].position != sparks[12].position, "Missing paired spark particles");
        require(sample(start + 10ms).size() == 24, "Trail density depended on render frequency");
        for (unsigned i = 1; i <= 12; ++i) {
            require(sample(start + i * 70ms).size() == std::min(6u, 1 + i) * 24, "Trail history is not bounded");
        }
        const std::vector<rendering::DebugVertex> full(6 * quality.particleLimit);
        require(scene.withTrails(full, actors, start + 850ms, quality, view).data() == full.data(),
                "Cosmetic particles stole the destruction budget");
        actors[0].velocity = {};
        ++actors[0].participant->life;
        require(sample(start + 860ms).empty(), "Missed death snapshot left a trail on the next life");
        skin.trail = game::Trail::dust;
        actors[0].velocity[2] = 4.f;
        const auto dust = sample(start + 900ms);
        require(dust.size() == 48 && dust[0].colorLinear[0] < 1.f && dust[0].position[2] < actors[0].position[2],
                "Dust did not follow a reversing vehicle");
        actors[0].velocity = {};
        require(!sample(start + 1s).empty() && sample(start + 2s).empty(), "Dust lifetime was not respected");
        actors[0].velocity[2] = -4.f;
        require(!sample(start + 2100ms).empty(), "Moving vehicle did not restart its trail");
        actors[0].participant->health = 0;
        require(sample(start + 2110ms).empty() && scene.instances[1].albedoTint == disabledPaint,
                "Disabled vehicle retained cosmetic paint or trail");
        actors[0].participant->health = 100;
        skin.trail = game::Trail::none;
        require(sample(start + 2200ms).empty(), "Trail appeared with cosmetics disabled");
        actors[0].velocity = {};
        actors[0].participant->life = 0;
        scene.apply(actors);
        require(scene.instances[1].albedoTint == live, "Unconfigured session retained the lineup paint");
    }
    actors[0].participant = network::Participant{0, 0, 60};
    actors[1].participant = network::Participant{1, 100, 0};
    rejects([&] { scene.apply(actors); });
    require(scene.instances[1].albedoTint == live, "Invalid participant partially updated the scene");
    actors[1].participant.reset();
    scene.apply(actors);
    for (const auto i : {1, 2, 3, 5}) {
        require(scene.instances[i].albedoTint == disabledPaint, "Disabled component retained team paint");
    }
    actors[0].participant = network::Participant{2, 100, 0};
    rejects([&] { scene.apply(actors); });
    actors[0].participant = network::Participant{0, 100, 0};
    scene.apply(actors);
    require(scene.instances[1].albedoTint == live && scene.instances[2].albedoTint == TeamColor{},
            "Respawn failed to restore the original wheel and team finish");
    actors[0].participant.reset();
    scene.apply(actors);
    require(std::ranges::all_of(scene.instances, [](const auto& part) { return part.albedoTint == TeamColor{}; }),
            "Team paint persisted outside a match");
    const auto rest = scene.instances[2].worldFromModel;
    const auto near = [](double a, double b) { return std::abs(a - b) < 1e-5; };
    require(near(rest[12], 5) && near(rest[13], 6) && near(rest[14], 6) && near(rest[5], -3),
            "Import scale, reflection, pivot or suspension rest pose changed");
    auto& current = *actors[0].vehicle;
    current.steering = 1;
    current.suspensionCompression = 1;
    current.rightWheelAngle = std::numbers::pi_v<float> / 3;
    current.turretYaw = std::numbers::pi_v<float> / 2;
    scene.apply(actors);
    const auto wheel = scene.instances[2].worldFromModel;
    const auto pod = scene.instances[3].worldFromModel;
    require(near(wheel[13], 6.22) && near(wheel[12], 5) && near(wheel[14], 6) && wheel[2] > 0.8 &&
                near(wheel[9], 4), "Front wheel lost steering, suspension or right-side travel");
    require(near(pod[12], 5) && near(pod[13], 6) && near(pod[8], -4) && near(pod[2], 2) &&
                near(scene.instances[5].worldFromModel[0], 2), "Pod rotated the mount or a fixed part");
    constexpr float edge = std::numbers::pi_v<float> - 0.1F;
    current.rightWheelAngle = edge;
    scene.apply(actors);
    require(near(scene.instances[2].worldFromModel[5], 3 * std::sin(0.15)), "Wrong pre-wrap wheel travel");
    current.rightWheelAngle = -edge;
    scene.apply(actors);
    const auto wrapped = scene.instances[2].worldFromModel;
    require(near(wrapped[5], -3 * std::sin(0.15)) && near(wrapped[9], -4 * std::cos(0.15)),
            "Scaled wheel jumped when the source angle wrapped forwards");
    scene.synchronize(map, boxes, meshes, 1, [&](const auto& id) { return id == wall; }, parts);
    scene.apply(actors);
    require(scene.instances[1].worldFromModel == wrapped && scene.instances[2].worldFromModel == pod,
            "Destruction changed the visual part bindings");
    current.rightWheelAngle = edge;
    scene.apply(actors);
    const auto reversed = scene.instances[1].worldFromModel;
    require(near(reversed[5], 3 * std::sin(0.15)), "Scaled wheel jumped when the source angle wrapped backwards");
    current.kind = physics::VehicleKind::tracked;
    current.axles = 0;
    rejects([&] { scene.apply(actors); });
    require(scene.instances[1].worldFromModel == reversed, "Drive mismatch partially changed a vehicle");
    current.rightWheelAngle = std::numbers::pi_v<float> / 4;
    WheelRotation rightSpin, leftSpin, sideSpin;
    const auto roller = partMotion({0, 0, rightRoller, 0.15F}, current, rightSpin);
    const auto side = partMotion({0, 0, right, 0}, current, sideSpin);
    require(near(roller.rotation[0], -half) && near(roller.lift, 0.22) && near(side.lift, 0.22) &&
                side.rotation == identity && partMotion({0, 0, leftRoller, 0.15F}, current, leftSpin).rotation == identity,
            "Track suspension or independent left and right rollers lost synchronization");

    current = pose;
    actors[0].participant = network::Participant{0, 100, 0, 0};
    scene.apply(actors);
    const auto spawnWheel = scene.instances[1].worldFromModel;
    // Complete one revolution at the source. The authored wheel has a
    // different rolling radius, so its accumulated angle is still nonzero.
    for (const float angle : {edge, -edge, 0.0F}) {
        current.rightWheelAngle = angle;
        scene.apply(actors);
    }
    const auto rolledWheel = scene.instances[1].worldFromModel;
    require(rolledWheel != spawnWheel, "Fixture did not accumulate a distinct authored wheel rotation");
    actors[0].participant->health = 75;
    scene.apply(actors);
    require(scene.instances[1].worldFromModel == rolledWheel, "Damage reset wheel history within one life");
    actors[0].participant->health = 100;
    scene.apply(actors);
    // Both snapshots are alive. Only the authoritative life number changes.
    actors[0].participant->life = 1;
    scene.synchronize(map, boxes, meshes, 2, [&](const auto& id) { return id == wall; }, parts);
    scene.apply(actors);
    require(scene.instances[1].worldFromModel == spawnWheel, "Wheel retained travel from an unobserved death");
}

void vehicleScene()
{
    constexpr core::Uuid tracked{std::byte{1}}, wheeled{std::byte{2}}, wall{std::byte{3}};
    constexpr std::array<float, 4> identity{0, 0, 0, 1};
    constexpr world::AffineMatrix source{1.56, 0, 0, 0, 0, 0.52, 0, 0, 0, 0, 3, 0, 0, 0, 0, 1};
    serialization::MapPackage map{};
    map.entityIds = {tracked, wheeled, wall};
    map.instances = {{tracked, tracked, source}, {wheeled, wheeled, source}};
    map.bodies = {{tracked, world::MotionType::dynamic, 2400, false, 0},
                  {wheeled, world::MotionType::dynamic, 1250, false, 0},
                  {wall, world::MotionType::staticBody, 1, false, 0, world::DestructibleSegment{}}};
    const std::array meshes{rendering::SolidMeshInstance{0, source}, rendering::SolidMeshInstance{1, source}};
    const std::array boxes{serialization::StaticBox{tracked, {}, {0.78F, 0.26F, 1.5F}, identity},
                           serialization::StaticBox{wheeled, {}, {0.78F, 0.26F, 1.5F}, identity},
                           serialization::StaticBox{wall, {0, 1, 3}, {2, 2, 0.5F}, identity}};
    std::array actors{network::Actor{1, {}, identity, {}, network::VehiclePose{physics::VehicleKind::tracked, 0}},
                      network::Actor{2, {4, 0, 0}, identity, {}, network::VehiclePose{physics::VehicleKind::wheeled, 2}}};
    sandbox::NetworkScene scene;
    scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; });
    scene.apply(actors);
    require(scene.instances.size() == 2, "Unrequested procedural parts were drawn on authored meshes");
    scene.apply(actors, 2);
    require(scene.instances.size() > 2 && scene.instances[0].meshIndex == 0 && scene.instances[1].meshIndex == 1 &&
                std::ranges::all_of(std::span{scene.instances}.subspan(2), [](const auto& part) {
                    return part.meshIndex == 2;
                }), "The hull was copied instead of the dedicated parts mesh");
    const auto detailedCount = scene.instances.size();
    actors[0].participant = network::Participant{0, 100, 0};
    actors[1].participant = network::Participant{1, 50, 0};
    scene.apply(actors, 2);
    const auto cyan = sandbox::vehiclePaint(actors[0].participant);
    const auto orange = sandbox::vehiclePaint(actors[1].participant);
    const auto hasPaint = [&](const auto& color) {
        return std::ranges::any_of(std::span{scene.instances}.subspan(2),
                                   [&](const auto& part) { return part.albedoTint == color; });
    };
    require(scene.instances.size() == detailedCount && cyan != orange && hasPaint(cyan) && hasPaint(orange) &&
                hasPaint(sandbox::TeamColor{}) && scene.instances[0].albedoTint == cyan &&
                scene.instances[1].albedoTint == orange, "Procedural parts lost team or neutral colors");
    for (auto& actor : actors) actor.participant = network::Participant{actor.participant->team, 0, 60};
    scene.apply(actors, 2);
    require(scene.instances.size() == detailedCount && std::ranges::all_of(scene.instances, [](const auto& part) {
        return part.albedoTint == sandbox::disabledPaint;
    }), "Disabled vehicle left live procedural parts");
    for (auto& actor : actors) actor.participant.reset();
    scene.apply(actors, 0);
    const auto initial = scene.instances;
    require(initial.size() > detailedCount, "Decorative hull panels were applied to the authored model");
    actors[0].vehicle->wheelAngle = 0.3F;
    actors[1].vehicle->rightWheelAngle = -0.4F;
    scene.apply(actors, 0);
    require(scene.instances.size() == initial.size(), "Animating the chassis grew the scene");
    bool leftBelt = false;
    bool rightTyre = false;
    for (std::size_t i = 0; i < initial.size(); ++i) {
        const auto& before = initial[i].worldFromModel;
        const auto& after = scene.instances[i].worldFromModel;
        if (before == after) {
            continue;
        }
        if (before[12] < 2) {
            require(after[12] < 0, "Left track animation moved the right track");
            leftBelt |= std::abs(before[14] - after[14]) > 0.04;
        } else {
            require(after[12] > 4, "Right wheel animation moved a left wheel");
            rightTyre |= before[5] != after[5];
        }
    }
    require(leftBelt && rightTyre, "Replicated wheel angles did not advance the belt and tyre");
    actors[0].vehicle->turretYaw = std::numbers::pi_v<float> / 2;
    actors[1].vehicle->steering = 1;
    actors[1].vehicle->suspensionCompression = 1;
    scene.apply(actors, 0);
    require(std::ranges::any_of(scene.instances, [](const auto& part) {
                const auto& m = part.worldFromModel;
                return m[12] > 0.45 && m[12] < 1 && m[13] > 0.4 && m[8] < 0;
            }), "Positive yaw did not turn the pod to the right");
    require(std::ranges::any_of(scene.instances, [](const auto& part) {
                const auto& m = part.worldFromModel;
                return m[12] > 2 && m[14] < -1 && m[13] > -0.4 && m[2] > 0.05;
            }), "Steering and compression did not move the front axle");

    sandbox::VehicleCamera camera;
    require(camera.update(actors, 1, scene, 1.7F, 1), "Cannot follow the first vehicle");
    const auto blocked = camera.viewProjection(1.7F);
    scene.synchronize(map, boxes, meshes, 1, [&](const auto& id) { return id == wall; });
    scene.apply(actors, 0);
    require(camera.update(actors, 1, scene, 1.7F, 1) && camera.viewProjection(1.7F)[7] > blocked[7],
            "Camera did not lower after the occluder disappeared");
    require(camera.update(actors, 0, scene, 1.7F, 1), "Spectator did not frame both chassis");
    const auto overview = camera.viewProjection(1.7F);
    for (const auto& actor : actors) {
        const auto x = actor.position[0];
        require(std::abs(overview[0] * x + overview[12]) < overview[3] * x + overview[15],
                "Spectator camera lost a vehicle outside the horizontal field of view");
    }
    // Two bots on opposite sides of the pavilion start 28 metres apart along Z.
    sandbox::VehicleCamera spectator;
    actors[0].position = {16, 1, 14};
    actors[1].position = {16, 1, -14};
    for (const float aspect : {1.6F, 0.75F}) {
        require(spectator.update(actors, 0, scene, aspect, 1), "Missing bot overview");
        const auto view = spectator.viewProjection(aspect);
        for (const auto& actor : actors) {
            const auto z = actor.position[2];
            const float w = view[3] * 16 + view[7] + view[11] * z + view[15];
            const float x = (view[0] * 16 + view[4] + view[8] * z + view[12]) / w;
            require(w > 0 && std::abs(x) < 0.95F && x * z < -6,
                    "Bot spawns are clipped or overlap near the middle of the spectator view");
        }
    }
    sandbox::NetworkScene square;
    square.boxes.resize(1);
    auto& pillar = square.boxes.front();
    pillar.center = {16, 4, 0};
    pillar.rotation = {0, 0, 0, 1};
    pillar.halfExtents = {4.5F, 4, 4.5F};
    square.visibleBoxes = {0};
    constexpr float aspect = 1.6F;
    require(spectator.update(actors, 0, square, aspect, 1) && spectator.viewProjection(aspect)[7] < -0.98F,
            "Spectator did not rise over the tower base");
    square.visibleBoxes.clear();
    require(spectator.update(actors, 0, square, aspect, 0.01) && spectator.viewProjection(aspect)[7] < -0.98F,
            "Spectator snapped down when the obstruction cleared");
    require(spectator.update(actors, 0, square, aspect, 1) && spectator.viewProjection(aspect)[7] > -0.8F,
            "Spectator stayed overhead after the obstruction cleared");
    // The centre ray is clear, but the near wall hides the first vehicle.
    pillar.center = {19, 4, 12};
    pillar.halfExtents = {1, 4, 2};
    square.visibleBoxes = {0};
    require(spectator.update(actors, 0, square, aspect, 1) && spectator.viewProjection(aspect)[7] < -0.98F,
            "Spectator ignored an obstruction away from the group centre");
}

void basaltPresentation()
{
    using namespace std::chrono_literals;
    using namespace sandbox;
    using enum PartRole;
    constexpr world::AffineMatrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    constexpr core::Uuid chassis{std::byte{1}};
    serialization::MapPackage map{};
    map.bodies = {{chassis, world::MotionType::dynamic, 1, false, 0}};
    std::vector<rendering::SolidMeshInstance> meshes;
    std::vector<PartRequest> requests;
    for (unsigned char i = 1; i <= 6; ++i) {
        const core::Uuid id{std::byte{i}};
        map.entityIds.push_back(id);
        map.instances.push_back({id, id, identity});
        meshes.push_back({i, identity});
        if (i > 1) requests.push_back({id, chassis, std::array{fanLeft, fanRight, hullNear, hullMid, hullFar}[i-2]});
    }
    const std::array boxes{serialization::StaticBox{chassis, {0,.88f,0}, {1,1,1}, {0,0,0,1}}};
    const auto parts = resolveParts(map, requests, boxes, {});
    NetworkScene scene;
    scene.synchronize(map, boxes, meshes, 0, [](const auto&) { return false; }, parts);
    std::array actors{network::Actor{1, {0,.88f,0}, {0,0,0,1}, {}, network::VehiclePose{}, network::Participant{0,100}}};
    auto& actor = actors[0];
    const auto start = core::MonotonicClock::time_point{1s};
    constexpr auto quality = rendering::qualitySettings(rendering::Quality::medium);
    constexpr std::array<float,16> view{1,0,0,0, 0,1,0,0, 0,0,.1f,0, 0,0,.5f,1};
    const auto frame = [&](auto time, float width) {
        scene.apply(actors);
        return scene.present(actors, start + time, quality, view, width, width);
    };
    const auto first = frame(0ms, 1600);
    require(first.size() == 3 && first.front().surfaceState.value()[0] == 0, "Unexpected startup pose");
    actor.velocity[2] = -10;
    for (int i = 1; i <= 12; ++i) frame(i * 50ms, 1600);
    const auto running = frame(610ms, 1600);
    require(running[0].surfaceState.value()[0] > 1 && std::abs(running[1].worldFromModel[2]) > .01 &&
            std::abs(running[1].worldFromModel[2] + running[2].worldFromModel[2]) < .0001,
            "Missing auxiliary lights or counter-rotation");
    require(running[0].surfaceState.value()[4] > 0, "Missing heat shimmer under load");
    for (auto preset : {HullSurface::dusty, HullSurface::wet}) {
        scene.apply(actors);
        const auto material = scene.present(actors, start + 620ms, quality, view, 1600, 1600, preset);
        require(material[0].surfaceState.value()[3] == (preset == HullSurface::wet ? 1.f : -1.f),
                "Surface preview lost its material state");
    }
    actor.velocity[2] = 0;
    require(frame(660ms, 1600)[0].surfaceState.value()[1] == 1, "Missing brake signal");
    actor.velocity[2] = 3;
    require(frame(710ms, 1600)[0].surfaceState.value()[1] == -1, "Missing reverse signal");
    const auto exhaust = scene.withTrails({}, actors, start + 710ms, quality, view);
    require(!exhaust.empty() && std::ranges::all_of(exhaust, [](const auto& v) { return v.position[2] > 0; }),
            "Expected only rear exhaust and no projected headlights");
    for (const auto [width, mesh] : {std::pair{550.f, 4u}, {260.f, 5u}, {80.f, 6u}}) {
        const auto visible = frame(800ms, width);
        require(visible.size() == 1 && visible[0].meshIndex == mesh, "LOD overlap or stray rotor");
    }
    actor.participant->health = 0;
    const auto wreck = frame(900ms, 1600)[0].surfaceState.value();
    require(wreck[0] == 0 && wreck[2] == 1, "Disabled hull kept its lamps or lost damage");
    require(!scene.withTrails({}, actors, start + 900ms, quality, view).empty(), "Missing wreck effects");
    actor.participant = network::Participant{0,100,0,1};
    const auto fresh = frame(1s, 1600);
    require(fresh.size() == 3 && fresh[0].surfaceState.value()[2] == 0 && fresh[1].worldFromModel[2] == 0,
            "New life retained damage or rotor phase");
}

void vehicleCameraRespawn()
{
    constexpr float aspect = 1.7F;
    constexpr double seconds = 1.0 / 60.0;
    constexpr std::array<float, 4> identity{0, 0, 0, 1};
    constexpr std::array<float, 4> opposite{0, 1, 0, 0};
    std::array actors{
        network::Actor{1, {0, 0, 0}, identity, {}, network::VehiclePose{physics::VehicleKind::tracked, 0},
                       network::Participant{0, 100, 0}},
        network::Actor{2, {-4, 0, 0}, opposite, {}, network::VehiclePose{physics::VehicleKind::wheeled, 2},
                       network::Participant{1, 100, 0}}};
    sandbox::NetworkScene scene;
    scene.boxes.push_back({{}, {0, 1, 3}, {2, 2, 0.5F}, identity});
    scene.visibleBoxes.push_back(0);
    sandbox::VehicleCamera camera;
    const auto expectFreshView = [&](network::NetworkId seat, const char* message) {
        sandbox::VehicleCamera fresh;
        require(camera.update(actors, seat, scene, aspect, seconds) &&
                    fresh.update(actors, seat, scene, aspect, seconds) &&
                    camera.pivot() == fresh.pivot() && camera.viewProjection(aspect) == fresh.viewProjection(aspect),
                message);
    };
    expectFreshView(1, "Could not initialize the local vehicle view");
    const auto blocked = camera.viewProjection(aspect);
    actors[0].participant = network::Participant{0, 0, 60};
    require(camera.update(actors, 1, scene, aspect, seconds) && camera.pivot()[0] == actors[0].position[0] &&
                camera.viewProjection(aspect) == blocked,
            "Vehicle camera followed the rival during the local respawn delay");

    actors[0].participant = network::Participant{0, 100, 0, 1};
    actors[0].position = {20, 0, 0};
    actors[0].rotation = opposite;
    expectFreshView(1, "Camera retained the heading or obstacle clearance of the previous life");
    require(camera.pivot()[0] == 20, "Camera did not snap to the respawned vehicle");

    actors[0].rotation = identity;
    sandbox::VehicleCamera fresh;
    require(fresh.update(actors, 1, scene, aspect, seconds) && camera.update(actors, 1, scene, aspect, seconds) &&
                camera.viewProjection(aspect) != fresh.viewProjection(aspect),
            "Normal heading changes lost camera smoothing");
    actors[0].participant->life = 2;
    expectFreshView(1, "Camera retained the view from a life whose death snapshot was skipped");
    expectFreshView(2, "Changing the followed vehicle retained the previous heading");
    require(camera.update(actors, 0, scene, aspect, seconds), "Could not switch to the spectator overview");
    expectFreshView(1, "Switching from spectator overview retained the old vehicle view");
    require(!camera.update(std::span<const network::Actor>{actors}.subspan(1), 1, scene, aspect, seconds),
            "Camera switched to a rival when its assigned vehicle was missing");
    actors[0].rotation = opposite;
    expectFreshView(1, "Reacquiring the same vehicle retained the missing target's view");
}

} // namespace

int main() try
{
    hudLayout();
    matchHud();
    posedScene();
    destructionBurst();
    partAsset();
    driveMotion();
    boundParts();
    vehicleScene();
    basaltPresentation();
    vehicleCameraRespawn();
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
