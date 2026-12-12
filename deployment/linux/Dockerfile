FROM debian:13.8-slim@sha256:ab3b3c8c5159eebfca4376430132d53c4d425f869c765ecbe47177a030da575d AS base
RUN apt-get update \
    && apt-get install -y --no-install-recommends libstdc++6=14.2.0-19 \
    && rm -rf /var/lib/apt/lists/*

FROM base AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates g++-14=14.2.0-19 cmake git ninja-build \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt CMakePresets.json ./
COPY engine/core engine/core
COPY engine/serialization engine/serialization
COPY engine/world engine/world
COPY engine/physics engine/physics
COPY engine/network engine/network
COPY tests/network tests/network
COPY engine/rendering/CMakeLists.txt engine/rendering/CMakeLists.txt
COPY engine/rendering/include/kinetik/rendering/camera.hpp engine/rendering/include/kinetik/rendering/camera.hpp
COPY engine/rendering/include/kinetik/rendering/editor_camera.hpp engine/rendering/include/kinetik/rendering/editor_camera.hpp
COPY engine/rendering/include/kinetik/rendering/debug_draw.hpp engine/rendering/include/kinetik/rendering/debug_draw.hpp
COPY engine/rendering/include/kinetik/rendering/cosmetic_debris.hpp engine/rendering/include/kinetik/rendering/cosmetic_debris.hpp
COPY engine/rendering/include/kinetik/rendering/surface_material.hpp engine/rendering/include/kinetik/rendering/surface_material.hpp
COPY cmake cmake
COPY tests/assets/mesh_format_check.cpp tests/assets/mesh_format_check.cpp
COPY tests/physics tests/physics
COPY tests/collision tests/collision
COPY tests/vehicle tests/vehicle
COPY tests/world tests/world
COPY tests/scene tests/scene
COPY tests/rendering tests/rendering
COPY apps/server apps/server
RUN cmake --preset linux-server-release \
    && cmake --build --preset linux-server-release \
    && ctest --preset linux-server-release \
    && cmake --install build/linux-server-release --prefix /out
RUN cmake --preset linux-server-sanitize \
    && cmake --build --preset linux-server-sanitize \
    && ctest --preset linux-server-sanitize

FROM base AS runtime
COPY --from=build /out/bin/kinetik-game-server /usr/local/bin/
USER 65534:65534
ENTRYPOINT ["/usr/local/bin/kinetik-game-server"]
