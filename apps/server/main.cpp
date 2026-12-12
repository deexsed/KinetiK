#include <kinetik/core/log.hpp>
#include <kinetik/core/uuid.hpp>
#include <kinetik/core/version.hpp>
#include <kinetik/physics/jolt_runtime.hpp>
#include <kinetik/physics/simulation_world.hpp>
#include <kinetik/serialization/destruction_state.hpp>
#include <kinetik/serialization/map_world.hpp>
#include <kinetik/serialization/collision_asset.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc, char** argv) try
{
    using namespace kinetik::core;
    if (!writeLog(*stdout, LogLevel::info, std::format("KinetiK Dedicated Server {}", version()))) {
        return EXIT_FAILURE;
    }
    if (argc != 1) {
        const bool restore = argc == 5 && std::string_view{argv[1]} == "--map" &&
                             std::string_view{argv[3]} == "--destruction";
        if (argc != 3 && !restore) {
            static_cast<void>(writeLog(*stderr, LogLevel::error,
                "Usage: kinetik-game-server [--map <linux-server directory> [--destruction <snapshot.kdst>] | --collision <map.kcol>]"));
            return EXIT_FAILURE;
        }
        using namespace kinetik::serialization;
        const auto option = std::string_view{argv[1]};
        if (option == "--map") {
            const std::filesystem::path path{argv[2]};
            const auto map = readMapPackage(path / "manifest.kmap");
            if (map.target != MapTarget::server) {
                throw std::runtime_error{"Expected a server map package"};
            }
            const auto collision = readMapCollision(path, map);
            const auto source = makeMapWorld(map, collision);
            const kinetik::physics::JoltRuntime runtime;
            const auto simulation = [&] {
                if (restore) {
                    const auto state = readDestructionState(argv[4], map);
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
