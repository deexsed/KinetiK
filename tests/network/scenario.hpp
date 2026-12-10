#pragma once

#include "course.hpp"

namespace kinetik::network_test {

struct ServerOptions {
    const serialization::CollisionAsset& asset;
    std::size_t barrier;
    const char* endpoint;
};

int runServer(const ServerOptions& options);
int runClient(const ServerOptions& options, Role role);

} // namespace kinetik::network_test
