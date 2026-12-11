#include "content_cache.hpp"
#include "pending_file.hpp"

#include <kinetik/core/hex.hpp>

#include <array>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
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
    std::cout << "Forge cache keys, concurrent publication and damaged-entry recovery passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
