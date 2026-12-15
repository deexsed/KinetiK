#include <kinetik/core/log.hpp>
#include <kinetik/core/uuid.hpp>
#include <kinetik/core/version.hpp>
#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/destruction_state.hpp>
#include <kinetik/serialization/map_world.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/serialization/kpak.hpp>
#ifdef KINETIK_NETWORK_RUNTIME
#include "session.hpp"
#include "result_queue.hpp"
#include <kinetik/network/endpoint_argument.hpp>
#endif

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    using namespace kinetik::core;
#ifdef KINETIK_NETWORK_RUNTIME
    if (argc == 3 && std::filesystem::path{argv[1]} == "--pending-result") {
        using namespace kinetik::server;
        const ResultQueue queue{argv[2], ResultQueue::Access::readOnly};
        if (const auto pending = queue.next()) std::cout << encodeResult(*pending) << '\n';
        return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
    }
#endif
    if (!writeLog(*stdout, LogLevel::info, std::format("KinetiK Dedicated Server {}", version()))) {
        return EXIT_FAILURE;
    }
    if (argc != 1) {
        using namespace kinetik::serialization;
        const std::filesystem::path option{argv[1]};
        std::filesystem::path snapshot;
#ifdef KINETIK_NETWORK_RUNTIME
        std::filesystem::path resultDatabase;
        std::filesystem::path lineupFile;
        std::filesystem::path admissionFile;
        std::string endpoint;
        VehicleAssignments vehicles;
        std::optional<MatchRules> mode;
        std::optional<kinetik::game::RespawnShield> shield;
#endif
        if (argc < 3 || argc % 2 == 0 || (argc > 3 && option != "--map")) {
            throw std::invalid_argument{"Expected --map <server directory> or --collision <map.kcol>"};
        }
        for (int i = 3; i < argc; i += 2) {
            const std::filesystem::path flag{argv[i]};
            if (!argv[i + 1][0]) {
                throw std::invalid_argument{"Empty server argument"};
            }
            if (flag == "--destruction" && snapshot.empty()) {
                snapshot = argv[i + 1];
#ifdef KINETIK_NETWORK_RUNTIME
            } else if (flag == "--listen-test" && endpoint.empty()) {
                endpoint = kinetik::network::asciiArgument(argv[i + 1]);
            } else if (flag == "--result-db" && resultDatabase.empty()) {
                resultDatabase = argv[i + 1];
            } else if (flag == "--lineup" && lineupFile.empty()) {
                lineupFile = argv[i + 1];
            } else if (flag == "--admission" && admissionFile.empty()) {
                admissionFile = argv[i + 1];
            } else if (flag == "--tdm" && !mode) {
                mode = MatchRules{kinetik::game::MatchConfig::parse(kinetik::network::asciiArgument(argv[i + 1])), {}};
            } else if (flag == "--respawn-shield" && !shield) {
                shield = kinetik::game::RespawnShield::parse(kinetik::network::asciiArgument(argv[i + 1]));
            } else if (flag == "--tracked" || flag == "--wheeled" ||
                       flag == "--wheeled-6x6" || flag == "--wheeled-8x8") {
                using namespace kinetik::physics;
                const auto id = parseUuid(kinetik::network::asciiArgument(argv[i + 1]));
                auto tuning = vehicleTuning(flag == "--tracked" ? VehicleKind::tracked : VehicleKind::wheeled);
                if (flag == "--wheeled-6x6") {
                    tuning.axles = 3;
                } else if (flag == "--wheeled-8x8") {
                    tuning.axles = 4;
                }
                if (!vehicles.emplace(id, tuning).second) {
                    throw std::invalid_argument{"Duplicate vehicle UUID"};
                }
#endif
            } else {
                throw std::invalid_argument{"Unknown or duplicate server option"};
            }
        }
#ifdef KINETIK_NETWORK_RUNTIME
        if (shield) {
            if (!mode) throw std::invalid_argument{"--respawn-shield requires --tdm"};
            mode->shield = shield;
        }
        if (mode.has_value() == resultDatabase.empty()) {
            throw std::invalid_argument{"Specify --tdm and --result-db <local database path> together"};
        }
        if (!admissionFile.empty() && lineupFile.empty()) {
            throw std::invalid_argument{"--admission requires --lineup"};
        }
        if (!lineupFile.empty() && (!mode || !vehicles.empty() || endpoint.empty())) {
            throw std::invalid_argument{"--lineup requires --tdm and --listen-test and replaces vehicle flags"};
        }
        if (mode && lineupFile.empty() && vehicles.size() < 2) {
            throw std::invalid_argument{"--tdm requires at least two vehicle assignments"};
        }
        if (!vehicles.empty() && endpoint.empty()) {
            throw std::invalid_argument{"Vehicle assignments require --listen-test"};
        }
#endif
        if (option == "--map") {
            const std::filesystem::path path{argv[2]};
            const MapSource package{path, MapTarget::server};
            const auto& map = package.manifest();
#ifdef KINETIK_NETWORK_RUNTIME
            if (!lineupFile.empty()) {
                mode->lineup = kinetik::game::loadLineup(lineupFile, map);
                if (!admissionFile.empty()) {
                    mode->admission = kinetik::game::loadAdmission(admissionFile, map, *mode->lineup);
                }
                for (const auto& [id, profile] : mode->lineup->vehicles) vehicles.emplace(id, profile.tuning);
            }
#endif
            const auto collision = package.collision();
            const auto source = makeMapWorld(map, collision);
            const kinetik::physics::JoltRuntime runtime;
            auto simulation = [&] {
                if (!snapshot.empty()) {
                    const auto state = readDestructionState(snapshot, map);
                    return kinetik::physics::SimulationWorld{runtime, *source, state.tick, state.segments};
                }
                return kinetik::physics::SimulationWorld{runtime, *source};
            }();
            using kinetik::world::MotionType;
            const auto count = [&](MotionType motion) {
                return std::ranges::count(map.bodies, motion, &MapBody::motion);
            };
            std::cout << "map=" << uuidString(map.mapId) << " revision=" << revisionHex(map.revision)
                      << " objects=" << map.entityIds.size() << " static_boxes=" << count(MotionType::staticBody) << '\n';
            std::cout << "collision_boxes=" << collision.boxes.size()
                      << " dynamic_boxes=" << count(MotionType::dynamic)
                      << " kinematic_boxes=" << count(MotionType::kinematic)
                      << " destructible_segments=" << simulation.segments().size()
                      << " physics_materials=" << map.physicsMaterials.size() << '\n';
            std::cout << "simulation_tick=" << simulation.elapsed().count()
                      << " remaining_bodies=" << simulation.bodies().size()
                      << " destroyed_segments=" << map.bodies.size() - simulation.bodies().size() << '\n';
            for (const auto& id : map.entityIds) {
                std::cout << "entity=" << uuidString(id) << '\n';
            }
#ifdef KINETIK_NETWORK_RUNTIME
            if (!endpoint.empty()) {
                serve(endpoint.c_str(), map, collision, simulation, vehicles, std::move(mode), resultDatabase);
            }
#endif
        } else if (option == "--collision") {
            const auto resource = readCollisionAsset(argv[2]);
            std::cout << "map=" << uuidString(resource.mapId) << " revision=" << revisionHex(resource.revision)
                      << " static_boxes=" << resource.boxes.size() << '\n';
        } else {
            throw std::runtime_error{"Unknown server command"};
        }
    }
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    static_cast<void>(kinetik::core::writeLog(*stderr, kinetik::core::LogLevel::error, error.what()));
    return EXIT_FAILURE;
}
