#pragma once

#include <kinetik/network/protocol.hpp>
#include <kinetik/game/lineup.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <optional>
#include <vector>

namespace kinetik::bots {

// One driver per connection. All positions are world metres in the XZ plane.
// Rebuild navigation after a confirmed change to the map's destruction state.
class Driver {
public:
    Driver(const serialization::MapPackage& map, const serialization::CollisionAsset& collision,
           network::NetworkId seat, game::Weapon weapon = {});
    void updateNavigation(const auto& destroyed)
    {
        std::erase_if(obstacles_, [&](const auto& box) { return box.segment && destroyed(box.id); });
        graphOrigin_.reset();
    }
    // Consume one validated server snapshot at a time. Returns a single interact edge.
    [[nodiscard]] physics::VehicleControl drive(const network::Snapshot& frame);

private:
    struct Point { float x, z; };
    struct Obstacle {
        Point low, high;
        core::Uuid id;
        bool segment;
    };
    struct Node {
        Point position;
        std::vector<std::size_t> neighbours;
    };

    void rebuild(Point from, Point to);
    [[nodiscard]] static std::optional<float> entry(const Obstacle& rect, Point a, Point b, float margin);
    [[nodiscard]] bool clear(Point a, Point b) const;
    [[nodiscard]] std::optional<Point> waypoint(Point from, Point to);
    static float distance(Point a, Point b);

    network::NetworkId seat_;
    game::Weapon weapon_;
    float clearance_{};
    std::vector<Obstacle> obstacles_;
    std::vector<Node> graph_;
    std::optional<Point> graphOrigin_;
    Point graphGoal_{};
    std::uint64_t nextAction_{};
};

} // namespace kinetik::bots
