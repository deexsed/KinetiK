#include "content_cache.hpp"
#include "pending_file.hpp"
#include "visual_cache.hpp"

#include <kinetik/core/hex.hpp>
#include <kinetik/serialization/mesh.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace kinetik::forge;

constexpr CompileRecipe recipe{"import-1", "compiler-1", "KMSH-5", "opaque", "windows-x64"};

void require(bool passed, std::string_view message)
{
    if (!passed) {
        throw std::runtime_error{std::string{message}};
    }
}

std::span<const std::byte> asBytes(std::string_view text)
{
    return std::as_bytes(std::span{text.data(), text.size()});
}

ContentCacheKey verifyKeys()
{
    const std::array inputs{asBytes("JSON"), asBytes("buffer"), asBytes("image")};
    const auto key = contentCacheKey(recipe, inputs);
    require(key == contentCacheKey(recipe, inputs), "Identical inputs produced different cache keys");
    for (const auto member : {&CompileRecipe::importerVersion, &CompileRecipe::compilerVersion,
                              &CompileRecipe::runtimeSchemaVersion, &CompileRecipe::settings, &CompileRecipe::target}) {
        auto changedRecipe = recipe;
        changedRecipe.*member = "changed";
        require(key != contentCacheKey(changedRecipe, inputs), "A recipe field did not affect the cache key");
    }
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        auto changedInputs = inputs;
        changedInputs[i] = asBytes("changed");
        require(key != contentCacheKey(recipe, changedInputs), "A source or dependency did not affect the cache key");
    }
    const std::array shifted{asBytes("JSONb"), asBytes("uffer"), inputs[2]};
    require(key != contentCacheKey(recipe, shifted), "Changing input boundaries did not affect the cache key");
    const std::array reordered{inputs[0], inputs[2], inputs[1]};
    require(key != contentCacheKey(recipe, reordered), "Dependency order did not affect the cache key");
    return key;
}

void publishConcurrently(const fs::path& root, const ContentCacheKey& key, const std::vector<CacheArtifact>& artifacts)
{
    std::array<std::future<bool>, 8> writers;
    std::future<bool> reader;
    std::promise<void> release;
    const auto start = release.get_future().share();
    for (auto& writer : writers) {
        writer = std::async(std::launch::async, [&, start] {
            start.get();
            return storeCachedArtifacts(root, key, artifacts);
        });
    }
    reader = std::async(std::launch::async, [&, start] {
        start.get();
        for (int attempt = 0; attempt < 10; ++attempt) {
            if (const auto entry = loadCachedArtifacts(root, key); entry && *entry != artifacts) {
                return false;
            }
        }
        return true;
    });
    release.set_value();
    for (auto& writer : writers) {
        require(writer.get(), "A writer could not publish a cache entry");
    }
    require(reader.get(), "A concurrent reader observed incomplete artifacts");
    require(loadCachedArtifacts(root, key) == artifacts, "Concurrent writers produced an incomplete entry");
}

void verifyCorruption(const fs::path& root, const ContentCacheKey& key, const std::vector<CacheArtifact>& artifacts)
{
    const auto entry = root / (kinetik::core::lowercaseHex(key) + ".kfc");
    const std::array otherInputs{asBytes("different source")};
    const auto otherKey = contentCacheKey(recipe, otherInputs);
    const auto otherEntry = root / (kinetik::core::lowercaseHex(otherKey) + ".kfc");
    fs::copy_file(entry, otherEntry);
    require(!loadCachedArtifacts(root, otherKey), "An entry copied under another key was accepted");

    std::fstream file{entry, std::ios::binary | std::ios::in | std::ios::out};
    file.seekp(-static_cast<std::streamoff>(key.size()) - 1, std::ios::end);
    file.put(static_cast<char>(0x40));
    file.close();
    require(static_cast<bool>(file), "Cannot corrupt cache entry fixture");
    require(!loadCachedArtifacts(root, key), "A corrupted entry was accepted");
    publishConcurrently(root, key, artifacts);
    require(loadCachedArtifacts(root, key) == artifacts, "Rebuilt entry changed the artifact bytes");

    fs::resize_file(entry, fs::file_size(entry) - 1);
    require(!loadCachedArtifacts(root, key), "A truncated entry was accepted");
    require(storeCachedArtifacts(root, key, artifacts), "Cannot rebuild a truncated cache entry");
}

void expectRejected(const fs::path& root, const ContentCacheKey& key, std::span<const CacheArtifact> artifacts)
{
    try {
        static_cast<void>(storeCachedArtifacts(root, key, artifacts));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"An invalid cache artifact list was accepted"};
}

void verifyVisualMaterials(const fs::path& root)
{
    using namespace kinetik::serialization;

    const Mesh mesh{
        {{.position = {0, 0, 0}, .normal = {0, 0, 1}},
         {.position = {1, 0, 0}, .normal = {0, 0, 1}},
         {.position = {0, 1, 0}, .normal = {0, 0, 1}}},
        {0, 1, 2},
        {{0, 3, 0}},
    };
    std::ostringstream output{std::ios::binary};
    writeMesh(output, mesh);
    const auto meshBytes = asBytes(output.view());
    std::array materials{MeshMaterial{},
                         MeshMaterial{.alphaMode = AlphaMode::mask, .alphaCutoff = 0.25f, .occlusionStrength = 0.75f},
                         MeshMaterial{.alphaMode = AlphaMode::blend, .occlusionStrength = 1.0f}};
    materials[1].textures[static_cast<std::size_t>(TextureRole::metallicRoughness)] = 0;
    materials[2].textures[static_cast<std::size_t>(TextureRole::occlusion)] = 1;
    // The cache checks the artifact envelope. The texture codec validates the KTX2 payload.
    const auto ktx2Signature = asBytes("\xabKTX 20\xbb\x0d\x0a\x1a\x0a");
    std::vector<std::byte> ktx2(80);
    std::ranges::copy(ktx2Signature, ktx2.begin());
    const std::array textures{MeshTexture{TextureRole::metallicRoughness, ktx2},
                              MeshTexture{TextureRole::occlusion, ktx2}};
    const auto artifacts = encodeCachedVisual(meshBytes, materials, textures);
    const auto key = contentCacheKey(recipe, std::array{meshBytes});
    require(storeCachedArtifacts(root, key, artifacts), "Cannot store visual material cache entry");
    auto cached = loadCachedArtifacts(root, key);
    require(cached.has_value(), "Cannot load visual material cache entry");
    const auto visual = decodeCachedVisual(std::move(*cached));
    require(visual.has_value(), "Cannot decode visual material cache entry");
    require(std::ranges::equal(visual->mesh, meshBytes), "Cached mesh bytes changed");
    require(std::ranges::equal(visual->materials, materials), "Cached materials lost alpha or AO parameters");
    require(std::ranges::equal(visual->textures, textures, [](const auto& actual, const auto& expected) {
                return actual.role == expected.role && actual.bytes == expected.bytes;
            }),
            "Cached textures lost their role or bytes");

    constexpr std::size_t occlusionSlotOffset = 12 + 14 * 4;
    constexpr std::size_t alphaModeOffset = occlusionSlotOffset + 4;
    constexpr std::size_t strengthOffset = alphaModeOffset + 1 + 4;
    constexpr std::size_t materialBytes = strengthOffset + 4 - 12;
    for (const auto version : {std::byte{'1'}, std::byte{'2'}}) {
        auto oldSchema = encodeCachedVisual(meshBytes, std::span{materials}.first(1), {});
        auto& oldMetadata = oldSchema.front().bytes;
        oldMetadata.at(3) = version;
        oldMetadata.resize(version == std::byte{'1'} ? occlusionSlotOffset : strengthOffset);
        if (version == std::byte{'2'}) {
            oldMetadata.erase(oldMetadata.begin() + occlusionSlotOffset, oldMetadata.begin() + alphaModeOffset);
        }
        require(!decodeCachedVisual(std::move(oldSchema)), "Previous visual material cache version was accepted");
        auto oldEmptySchema = encodeCachedVisual(meshBytes, {}, {});
        oldEmptySchema.front().bytes.at(3) = version;
        require(!decodeCachedVisual(std::move(oldEmptySchema)), "Previous empty visual cache version was accepted");
    }

    auto invalidMode = artifacts;
    invalidMode.front().bytes.at(alphaModeOffset) = std::byte{0xff};
    require(!decodeCachedVisual(std::move(invalidMode)), "Unknown cached alpha mode was accepted");
    auto invalidCutoff = artifacts;
    constexpr std::array nanBytes{std::byte{0}, std::byte{0}, std::byte{0xc0}, std::byte{0x7f}};
    std::ranges::copy(nanBytes, invalidCutoff.front().bytes.begin() + alphaModeOffset + 1);
    require(!decodeCachedVisual(std::move(invalidCutoff)), "Non-finite cached alpha cutoff was accepted");
    auto invalidStrength = artifacts;
    std::ranges::copy(nanBytes, invalidStrength.front().bytes.begin() + materialBytes + strengthOffset);
    require(!decodeCachedVisual(std::move(invalidStrength)), "Non-finite cached AO strength was accepted");
    auto unboundOcclusion = artifacts;
    constexpr std::array halfBytes{std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0x3f}};
    std::ranges::copy(halfBytes, unboundOcclusion.front().bytes.begin() + strengthOffset);
    require(!decodeCachedVisual(std::move(unboundOcclusion)), "Cached AO strength without a texture was accepted");
    auto wrongOcclusionRole = artifacts;
    auto& roleBytes = wrongOcclusionRole.front().bytes;
    roleBytes.at(roleBytes.size() - 4) = static_cast<std::byte>(TextureRole::metallicRoughness);
    require(!decodeCachedVisual(std::move(wrongOcclusionRole)), "Cached AO slot accepted a texture with the wrong role");
    auto truncated = artifacts;
    truncated.front().bytes.resize(strengthOffset + 3);
    require(!decodeCachedVisual(std::move(truncated)), "Truncated cached material metadata was accepted");

    for (const auto& invalid : {MeshMaterial{.alphaMode = static_cast<AlphaMode>(0xff)},
                                MeshMaterial{.alphaMode = AlphaMode::mask, .alphaCutoff = -0.25f},
                                MeshMaterial{.alphaMode = AlphaMode::mask,
                                             .alphaCutoff = std::numeric_limits<float>::infinity()},
                                MeshMaterial{.occlusionStrength = -0.5f}, MeshMaterial{.occlusionStrength = 1.5f},
                                MeshMaterial{.occlusionStrength = 0.5f}}) {
        try {
            static_cast<void>(encodeCachedVisual(meshBytes, std::span{&invalid, 1}, {}));
        } catch (const std::invalid_argument&) {
            continue;
        }
        throw std::runtime_error{"Invalid alpha or AO parameters were accepted for caching"};
    }
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2, "Expected a directory for cache fixtures");
    const fs::path directory{argv[1]};
    fs::create_directories(directory);
    const PendingFile fixture{directory / "unpublished"};
    const auto root = fixture.file() / fs::path{u8"Кэш модели 🧪"};
    const auto key = verifyKeys();
    const std::vector<CacheArtifact> artifacts{
        {"empty.data", {}}, {"material.meta", {std::byte{1}, std::byte{2}}},
        {"mesh.kmesh", {std::byte{3}}}, {"texture-0.ktx2", {std::byte{4}, std::byte{5}}},
    };

    require(!loadCachedArtifacts(root, key), "A missing cache entry was accepted");
    publishConcurrently(root, key, artifacts);
    verifyCorruption(root, key, artifacts);
    expectRejected(root, key, {});
    expectRejected(root, key, std::array{CacheArtifact{"../../escape", {}}});
    expectRejected(root, key, std::array{CacheArtifact{"a", {}}, CacheArtifact{"a", {}}});
    expectRejected(root, key, std::array{CacheArtifact{"b", {}}, CacheArtifact{"a", {}}});
    require(loadCachedArtifacts(root, key) == artifacts, "An invalid write changed a published entry");
    verifyVisualMaterials(root);
    std::cout << "Forge cache keys, concurrent publication, damaged-entry recovery and visual materials passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
