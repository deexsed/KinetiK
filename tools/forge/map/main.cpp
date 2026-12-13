#include "content_cache.hpp"
#include "map_collision.hpp"
#include "visual_cache.hpp"
#include "../pending_file.hpp"

#include <kinetik/forge/asset_registry.hpp>
#include <kinetik/forge/gltf_mesh.hpp>
#include <kinetik/forge/gltf_visual.hpp>
#include <kinetik/serialization/kpak.hpp>
#include <kinetik/serialization/mesh.hpp>
#include <kinetik/serialization/scene.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

namespace fs = std::filesystem;
using namespace kinetik::serialization;
using kinetik::forge::CachedVisual;
using kinetik::core::uuidString;

constexpr kinetik::forge::CompileRecipe meshRecipe{
    "static-gltf-5+glb", "map-visual-3+ktx-4.4.2", "kmsh-7+kmap-9", "rgba-basis-mips", "windows-x64"};

struct CompiledMesh {
    CachedVisual visual;
    bool reused;
};

CompiledMesh compileMesh(const fs::path& assetRoot, const fs::path& source, const fs::path& cache,
                         kinetik::forge::GltfTextureCache& textures)
{
    const auto input = kinetik::forge::prepareGltfModel(assetRoot, source);
    std::vector<std::span<const std::byte>> inputs;
    inputs.reserve(input.dependencies().size());
    for (const auto& dependency : input.dependencies()) {
        inputs.emplace_back(dependency.bytes);
    }
    const auto key = kinetik::forge::contentCacheKey(meshRecipe, inputs);
    if (auto artifacts = kinetik::forge::loadCachedArtifacts(cache, key)) {
        if (auto visual = kinetik::forge::decodeCachedVisual(std::move(*artifacts))) {
            return {std::move(*visual), true};
        }
    }

    auto model = kinetik::forge::compileGltfVisual(input, textures);
    std::ostringstream stream{std::ios::binary};
    writeMesh(stream, model.mesh);
    const auto text = stream.view();
    const auto meshBytes = std::as_bytes(std::span{text.data(), text.size()});
    const auto entries = kinetik::forge::encodeCachedVisual(meshBytes, model.materials, model.textures);
    kinetik::forge::storeCachedArtifacts(cache, key, entries);
    return {{{meshBytes.begin(), meshBytes.end()}, std::move(model.materials), std::move(model.textures)}, false};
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
    const auto collision = encodeCollisionAsset(scene.id, kinetik::forge::compileCollisionBoxes(*scene.world));
    MapPackage client{};
    client.target = MapTarget::client;
    client.lighting = scene.world->lighting();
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
            client.instances.push_back({id, *asset, *matrix, scene.world->surfaceFinish(entity).value()});
            meshIds.insert(*asset);
        }
    });
    std::ranges::sort(client.entityIds);
    setMapPhysics(client, *scene.world);
    std::ranges::sort(client.instances, {}, &MapInstance::entityId);

    const kinetik::forge::PendingFile output{destination};
    const auto clientDir = output.file() / "windows-client";
    const auto serverDir = output.file() / "linux-server";
    const auto meshDir = clientDir / "meshes";
    const auto textureDir = clientDir / "textures";
    const auto cache = destination.parent_path() / ".forge-cache";
    std::size_t reused = 0;
    fs::create_directories(meshDir);
    fs::create_directories(textureDir);
    fs::create_directories(serverDir);
    std::map<MapTexture, std::uint32_t> textureIds;
    kinetik::forge::GltfTextureCache textures;
    std::set<Revision> writtenTextures;
    auto remaining = maxMapClientResourceBytes;
    const auto consume = [&](std::size_t bytes) {
        if (bytes > remaining) {
            throw std::runtime_error{"Map client resources exceed the package byte budget"};
        }
        remaining -= bytes;
    };
    for (const auto& id : meshIds) {
        const auto* asset = registry.find(kinetik::forge::AssetUuid{id});
        if (!asset) {
            throw std::runtime_error{"Scene references a missing mesh " + uuidString(id)};
        }
        auto model = compileMesh(assetRoot, asset->source, cache, textures);
        reused += model.reused;
        auto& visual = model.visual;
        consume(visual.mesh.size());
        std::vector<std::uint32_t> textureIndices;
        textureIndices.reserve(visual.textures.size());
        for (const auto& texture : visual.textures) {
            const auto digest = mapContentHash(texture.bytes);
            const auto [entry, added] = textureIds.try_emplace({digest, texture.role}, static_cast<std::uint32_t>(textureIds.size()));
            if (added) {
                if (textureIds.size() > maxMapTextures || texture.bytes.size() > maxMeshTextureFileBytes) {
                    throw std::runtime_error{"Map textures exceed the package limit"};
                }
                consume(texture.bytes.size());
                if (writtenTextures.insert(digest).second) {
                    writePackageFile(textureDir / (revisionHex(digest) + ".ktx2"), texture.bytes);
                }
            }
            textureIndices.push_back(entry->second);
        }
        for (auto& material : visual.materials) {
            for (auto& texture : material.textures) {
                if (texture) {
                    texture = textureIndices.at(*texture);
                }
            }
        }
        client.meshes.push_back({id, mapContentHash(visual.mesh), std::move(visual.materials)});
        writePackageFile(meshDir / (uuidString(id) + ".kmesh"), visual.mesh);
    }

    std::vector<std::uint32_t> sortedIndices(textureIds.size());
    client.textures.reserve(textureIds.size());
    for (const auto& [texture, original] : textureIds) {
        sortedIndices[original] = static_cast<std::uint32_t>(client.textures.size());
        client.textures.push_back(texture);
    }
    for (auto& mesh : client.meshes) {
        for (auto& material : mesh.materials) {
            for (auto& texture : material.textures) {
                if (texture) {
                    texture = sortedIndices[*texture];
                }
            }
        }
    }

    MapPackage server{};
    server.target = MapTarget::server;
    server.mapId = scene.id;
    server.entityIds = client.entityIds;
    server.bodies = client.bodies;
    server.physicsMaterials = client.physicsMaterials;
    client.collisionRevision = server.collisionRevision = collision.revision;
    const auto revision = computeMapRevision(client, server);
    client.revision = server.revision = revision;
    writePackageFile(clientDir / "manifest.kmap", encodeMapPackage(client));
    writePackageFile(serverDir / "manifest.kmap", encodeMapPackage(server));
    writePackageFile(clientDir / "collision.kcol", collision.bytes);
    writePackageFile(serverDir / "collision.kcol", collision.bytes);
    writeKpak(clientDir, output.file() / "windows-client.kpak", MapTarget::client, KpakCodec::zstd);
    writeKpak(serverDir, output.file() / "linux-server.kpak", MapTarget::server, KpakCodec::zstd);
    output.publish();
    std::clog << "meshes_rebuilt=" << meshIds.size() - reused << " meshes_reused=" << reused
              << " textures=" << client.textures.size() << " texture_encodes=" << textures.encodes()
              << " texture_cache_hits=" << textures.hits() << '\n';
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
