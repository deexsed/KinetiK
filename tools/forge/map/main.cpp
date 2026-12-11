#include "content_cache.hpp"
#include "map_collision.hpp"
#include "../pending_file.hpp"

#include <kinetik/forge/asset_registry.hpp>
#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/serialization/map_package.hpp>
#include <kinetik/serialization/mesh.hpp>
#include <kinetik/serialization/scene.hpp>

#include <algorithm>
#include <bit>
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
using kinetik::forge::CacheArtifact;
using kinetik::core::uuidString;

constexpr kinetik::forge::CompileRecipe meshRecipe{
    "static-gltf-1", "solid-map-mesh-1", "kmsh-5+linear-rgba32-v1", "opaque-solid", "windows-x64"};
constexpr std::string_view colorsFile = "linear-rgba32.bin";
constexpr std::string_view meshFile = "mesh.kmesh";

static_assert(std::endian::native == std::endian::little);
static_assert(sizeof(std::array<float, 4>) == 16);

struct CompiledMesh {
    std::vector<std::byte> bytes;
    std::vector<std::array<float, 4>> materialColors;
    bool reused;
};

CompiledMesh compileMesh(const fs::path& assetRoot, const fs::path& source, const fs::path& cache)
{
    const auto input = kinetik::forge::prepareGltfModel(assetRoot, source);
    std::vector<std::span<const std::byte>> inputs;
    inputs.reserve(input.dependencies().size());
    for (const auto& dependency : input.dependencies()) {
        inputs.emplace_back(dependency.bytes);
    }
    const auto key = kinetik::forge::contentCacheKey(meshRecipe, inputs);
    if (auto entry = kinetik::forge::loadCachedArtifacts(cache, key);
        entry && entry->size() == 2 && (*entry)[0].name == colorsFile && (*entry)[1].name == meshFile) {
        const auto& colors = (*entry)[0].bytes;
        if (colors.size() % sizeof(std::array<float, 4>) == 0 && !(*entry)[1].bytes.empty()) {
            std::vector<std::array<float, 4>> materialColors(colors.size() / sizeof(std::array<float, 4>));
            std::ranges::copy(colors, std::as_writable_bytes(std::span{materialColors}).begin());
            return {std::move((*entry)[1].bytes), std::move(materialColors), true};
        }
    }

    auto model = input.compileSolid();
    std::ostringstream stream{std::ios::binary};
    writeMesh(stream, model.mesh);
    const auto text = stream.view();
    const auto meshBytes = std::as_bytes(std::span{text.data(), text.size()});
    const auto colorBytes = std::as_bytes(std::span{model.materialColors});
    std::array entries{
        CacheArtifact{std::string{colorsFile}, {colorBytes.begin(), colorBytes.end()}},
        CacheArtifact{std::string{meshFile}, {meshBytes.begin(), meshBytes.end()}}};
    kinetik::forge::storeCachedArtifacts(cache, key, entries);
    return {std::move(entries[1].bytes), std::move(model.materialColors), false};
}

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
    const auto cache = destination.parent_path() / ".forge-cache";
    std::size_t reused = 0;
    fs::create_directories(meshDir);
    fs::create_directories(serverDir);
    for (const auto& id : meshIds) {
        const auto* asset = registry.find(kinetik::forge::AssetUuid{id});
        if (!asset) {
            throw std::runtime_error{"Scene references a missing mesh " + uuidString(id)};
        }
        auto model = compileMesh(assetRoot, asset->source, cache);
        reused += model.reused;
        client.meshes.push_back({id, mapContentHash(model.bytes), std::move(model.materialColors)});
        writePackageFile(meshDir / (uuidString(id) + ".kmesh"), model.bytes);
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
    std::clog << "meshes_rebuilt=" << meshIds.size() - reused << " meshes_reused=" << reused << '\n';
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
