#include "map_collision.hpp"
#include "../pending_file.hpp"

#include <kinetik/forge/asset_registry.hpp>
#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/serialization/map_package.hpp>
#include <kinetik/serialization/mesh.hpp>
#include <kinetik/serialization/scene.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

namespace fs = std::filesystem;
using namespace kinetik::serialization;
using kinetik::core::uuidString;

void writePackageFile(const fs::path& path, std::span<const std::byte> bytes)
{
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
    if (!output) {
        throw std::runtime_error{"Cannot write map package output"};
    }
}

Revision compileMap(const fs::path& sourcePath, const fs::path& assetRoot, const fs::path& destination)
{
    if (fs::exists(destination)) {
        throw std::runtime_error{"Choose a new map package output directory"};
    }
    const auto scene = loadScene(sourcePath);
    const auto registry = kinetik::forge::AssetRegistry::scan(assetRoot);
    const auto collision = encodeCollisionAsset(scene.id, kinetik::forge::compileStaticBoxes(*scene.world));
    MapPackage client{};
    client.target = MapTarget::client;
    client.mapId = scene.id;
    std::set<kinetik::core::Uuid> meshIds;
    scene.world->forEach([&](const auto& entity, const auto& id) {
        client.entityIds.push_back(id);
        const auto asset = scene.world->meshAsset(entity).value();
        if (asset) {
            const auto matrix = scene.world->worldMatrix(entity);
            if (!matrix) {
                throw std::runtime_error{"Cannot compile the world transform for entity " + uuidString(id)};
            }
            client.instances.push_back({id, *asset, *matrix});
            meshIds.insert(*asset);
        }
    });
    std::ranges::sort(client.entityIds);
    std::ranges::sort(client.instances, {}, &MapInstance::entityId);

    const kinetik::forge::PendingFile output{destination};
    const auto clientDir = output.file() / "windows-client";
    const auto serverDir = output.file() / "linux-server";
    const auto meshDir = clientDir / "meshes";
    fs::create_directories(meshDir);
    fs::create_directories(serverDir);
    for (const auto& id : meshIds) {
        const auto* asset = registry.find(kinetik::forge::AssetUuid{id});
        if (!asset) {
            throw std::runtime_error{"Scene references a missing mesh " + uuidString(id)};
        }
        auto model = kinetik::forge::importSolidGltfModel(assetRoot, asset->source);
        std::ostringstream stream{std::ios::binary};
        writeMesh(stream, model.mesh);
        const auto text = stream.view();
        const auto bytes = std::as_bytes(std::span{text.data(), text.size()});
        client.meshes.push_back({id, mapContentHash(bytes), std::move(model.materialColors)});
        writePackageFile(meshDir / (uuidString(id) + ".kmesh"), bytes);
    }

    MapPackage server{};
    server.target = MapTarget::server;
    server.mapId = scene.id;
    server.entityIds = client.entityIds;
    server.collisionRevision = collision.revision;
    const auto revision = computeMapRevision(client, server);
    client.revision = server.revision = revision;
    writePackageFile(clientDir / "manifest.kmap", encodeMapPackage(client));
    writePackageFile(serverDir / "manifest.kmap", encodeMapPackage(server));
    writePackageFile(serverDir / "collision.kcol", collision.bytes);
    output.publish();
    return revision;
}

} // namespace

int wmain(int argc, wchar_t** argv) try
{
    if (argc != 4) {
        throw std::runtime_error{"Usage: kinetik-forge-map <scene.json> <asset-root> <output-directory>"};
    }
    const auto revision = compileMap(argv[1], argv[2], argv[3]);
    std::cout << "revision=" << revisionHex(revision) << '\n';
    return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
