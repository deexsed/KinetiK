#pragma once

#include <kinetik/network/protocol.hpp>
#include <kinetik/game/lineup.hpp>
#include <kinetik/serialization/map_package.hpp>

#include <map>
#include <optional>
#include <span>
#include <vector>

namespace kinetik::bots {

// One driver per connection. Plan in world XZ metres at the current chassis elevation.
// Rebuild navigation after a confirmed change to the map's destruction state.
class Driver {
public:
    Driver(const serialization::MapPackage& map, const serialization::CollisionAsset& collision,
           network::NetworkId seat, game::Weapon weapon = {});
    void updateNavigation(const auto& destroyed)
    {
        std::erase_if(geometry_, [&](const auto& body) { return body.bounds.segment && destroyed(body.bounds.id); });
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
        network::NetworkId actor{};
    };
    struct StaticBody {
        Obstacle bounds;
        float bottom, top;
        // Lower edge of the upward-facing surface for a driveable incline.
        std::optional<float> rampStart;
    };
    struct Node {
        Point position;
        std::vector<std::size_t> neighbours;
    };

    void selectLevel(const network::Actor& self);
    void readTraffic(const network::Snapshot& frame, const network::Actor& self);
    void rebuild(Point from, Point to);
    [[nodiscard]] static std::optional<float> entry(const Obstacle& rect, Point a, Point b, float margin);
    [[nodiscard]] bool clear(Point a, Point b, std::span<const Obstacle> obstacles) const;
    [[nodiscard]] std::optional<Point> waypoint(Point from, Point to);
    static float distance(Point a, Point b);

    network::NetworkId seat_;
    game::Weapon weapon_;
    float clearance_{};
    std::map<network::NetworkId, serialization::StaticBox> movingShapes_;
    std::vector<StaticBody> geometry_;
    std::vector<Obstacle> obstacles_;
    std::vector<Obstacle> traffic_;
    std::vector<Obstacle> graphTraffic_;
    std::optional<std::uint16_t> life_;
    std::vector<Node> graph_;
    std::optional<Point> graphOrigin_;
    Point graphGoal_{};
    std::uint64_t nextAction_{};
};

} // namespace kinetik::bots
