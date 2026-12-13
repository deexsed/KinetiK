FROM debian:13.8-slim@sha256:ab3b3c8c5159eebfca4376430132d53c4d425f869c765ecbe47177a030da575d AS base
RUN apt-get update \
    && apt-get install -y --no-install-recommends libstdc++6=14.2.0-19 libprotobuf32t64 libssl3t64 \
    && rm -rf /var/lib/apt/lists/*

# An optional named BuildKit context supplies trusted, unpacked dependency sources.
FROM scratch AS deps

FROM base AS build
RUN apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates g++-14=14.2.0-19 cmake git ninja-build \
        libprotobuf-dev protobuf-compiler libssl-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
# GameNetworkingSockets v1.6.1 annotated tag, commit d534c19aa760df3fb75fd20db13ba1932b8a5463.
ADD --checksum=sha256:2770a0ae650fd6eda150e8d43b683af68424898565f9d674c1a03ecab9d57124 \
    https://codeload.github.com/ValveSoftware/GameNetworkingSockets/tar.gz/61d5da24fc933ab104cc8e5ab2beb133550f9570 \
    /src/temp/gns/source.tar.gz
RUN tar -xzf temp/gns/source.tar.gz -C temp/gns --strip-components=1 \
    && cmake -S temp/gns -B builds/gns -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/opt/gns -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
        -DENABLE_ICE=OFF -DBUILD_SHARED_LIB=OFF -DBUILD_STATIC_LIB=ON \
    && cmake --build builds/gns --parallel 4 \
    && cmake --install builds/gns
# UBSan vptr checks require RTTI on both sides of the transport interface.
RUN cmake -S temp/gns -B builds/gns-sanitize -G Ninja -DCMAKE_BUILD_TYPE=Debug \
        -DCMAKE_INSTALL_PREFIX=/opt/gns-sanitize -DCMAKE_C_COMPILER=gcc-14 -DCMAKE_CXX_COMPILER=g++-14 \
        -DENABLE_ICE=OFF -DBUILD_SHARED_LIB=OFF -DBUILD_STATIC_LIB=ON \
        -DSANITIZE_UNDEFINED=ON -DSANITIZE_ADDRESS=ON \
    && cmake --build builds/gns-sanitize --parallel 4 \
    && cmake --install builds/gns-sanitize
COPY CMakeLists.txt CMakePresets.json ./
COPY engine/core engine/core
COPY engine/serialization engine/serialization
COPY engine/world engine/world
COPY engine/physics engine/physics
COPY engine/network engine/network
COPY game/modes game/modes
COPY tests/network tests/network
COPY engine/rendering/CMakeLists.txt engine/rendering/CMakeLists.txt
COPY engine/rendering/include engine/rendering/include
COPY cmake cmake
COPY tests/assets/mesh_format_check.cpp tests/assets/mesh_format_check.cpp
COPY tests/physics tests/physics
COPY tests/collision tests/collision
COPY tests/vehicle tests/vehicle
COPY tests/world tests/world
COPY tests/scene tests/scene
COPY tests/rendering tests/rendering
COPY apps/server apps/server
RUN --mount=type=bind,from=deps,target=/deps \
    cmake --preset linux-server-release -C cmake/DockerSources.cmake -DKINETIK_NETWORK_RUNTIME=ON -DCMAKE_PREFIX_PATH=/opt/gns \
    && cmake --build --preset linux-server-release --parallel 4 \
    && ctest --preset linux-server-release \
    && cmake --install build/linux-server-release --prefix /out
RUN --mount=type=bind,from=deps,target=/deps \
    cmake --preset linux-server-sanitize -C cmake/DockerSources.cmake -DKINETIK_NETWORK_RUNTIME=ON -DCMAKE_PREFIX_PATH=/opt/gns-sanitize \
    && cmake --build --preset linux-server-sanitize --parallel 4 \
    && ctest --preset linux-server-sanitize

FROM base AS runtime
COPY --from=build /src/temp/gns/LICENSE /usr/share/doc/kinetik-game-server/GameNetworkingSockets.LICENSE
COPY --from=build /out/bin/kinetik-game-server /usr/local/bin/
USER 65534:65534
ENTRYPOINT ["/usr/local/bin/kinetik-game-server"]
