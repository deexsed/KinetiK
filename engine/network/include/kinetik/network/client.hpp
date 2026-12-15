#pragma once

#include <kinetik/network/protocol.hpp>

#include <memory>
#include <string>

namespace kinetik::network {

// Optional game-defined content digest for Hello. Map and destruction
// validation still use the original package revision. Speed is in m/s.
struct SessionContent {
    std::optional<serialization::Revision> revision;
    std::optional<float> maxSpeed;
};

// One local test connection. Call update on the owner thread each frame, with
// normalized controls and a rising edge for interact. The validated map must outlive
// the client. A disconnect, deadline or protocol violation throws runtime_error.
class Client final {
public:
    Client(const serialization::MapPackage& map, const char* endpoint, NetworkId seat, SessionContent content = {});
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    void update(physics::VehicleControl control);
    // Terminal operation after the frame loop. Wait up to 2 s for the server
    // to confirm release explicitly. Before ready(), cancels locally and returns true.
    [[nodiscard]] bool leave();
    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] std::vector<Actor> sample() const;
    // HUD state for sample(). Requires ready(). Borrow until the next update.
    [[nodiscard]] const Snapshot& displaySnapshot() const;
    [[nodiscard]] bool destroyed(const core::Uuid& id) const noexcept;
    [[nodiscard]] std::uint64_t generation() const noexcept;
    // Valid until update. Sequence zero indicates no snapshot has arrived.
    [[nodiscard]] const Snapshot& latest() const noexcept;
    [[nodiscard]] float correctionP95() const; // metres, last 1024 corrections over 1 mm
    [[nodiscard]] std::string diagnostics() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace kinetik::network
