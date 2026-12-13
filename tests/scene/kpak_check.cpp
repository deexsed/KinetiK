#include <kinetik/serialization/kpak.hpp>
#include <kinetik/core/file.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {

using namespace kinetik::serialization;
namespace fs = std::filesystem;
using Bytes = std::vector<std::byte>;

void require(bool success, const char* message)
{
    if (!success) {
        throw std::runtime_error{message};
    }
}

void reject(const auto& operation)
{
    try {
        operation();
    } catch (const std::runtime_error&) {
        return;
    }
    throw std::runtime_error{"KPAK accepted invalid input"};
}

void write(const fs::path& file, std::span<const std::byte> bytes)
{
    std::ofstream output{file, std::ios::binary | std::ios::trunc};
    output.exceptions(std::ios::badbit | std::ios::failbit);
    output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    output.close();
}

std::uint32_t field(const Bytes& bytes, std::size_t offset)
{
    std::uint32_t value = 0;
    for (int i = 0; i < 4; ++i) {
        value |= std::to_integer<std::uint32_t>(bytes.at(offset + i)) << (8 * i);
    }
    return value;
}

void corruptionChecks(const fs::path& file, const Bytes& original, const Bytes& mesh, KpakCodec codec)
{
    const auto table = 48 + field(original, 8);
    const auto meshEntry = table + 52;
    const auto textureEntry = meshEntry + 52;
    const auto data = textureEntry + 52;
    require(field(original, 12) == 3 && field(original, meshEntry + 16) == static_cast<unsigned>(codec) &&
            !field(original, textureEntry + 16), "Wrong chunk count or codec");
    const auto read = [&] {
        const MapSource source{file, MapTarget::client};
        (void)source.collision();
        (void)source.mesh(0, mesh.size());
        (void)source.texture(0, maxMapClientResourceBytes);
    };
    auto bytes = original;
    bytes.back() ^= std::byte{1};
    write(file, bytes);
    {
        const MapSource source{file, MapTarget::client};
        reject([&] { (void)source.texture(0, maxMapClientResourceBytes); });
        require(source.mesh(0, mesh.size()) == mesh, "Corruption in another chunk prevented random access");
    }
    for (const auto length : {0u, 47u, data - 1, static_cast<unsigned>(original.size() - 1)}) {
        write(file, std::span{original}.first(length));
        reject(read);
    }
    bytes = original;
    bytes.push_back(std::byte{});
    write(file, bytes);
    reject(read);

    // Corrupt authenticated fields and repair checksums to reach the bounds
    // and decompression checks, independently of the integrity checks.
    const auto repairTable = [&] {
        const auto hash = mapContentHash(std::span{bytes}.subspan(48, data - 48));
        std::ranges::copy(hash, bytes.begin() + 16);
    };
    for (auto offset : {meshEntry, meshEntry + 4, meshEntry + 8, meshEntry + 12, meshEntry + 16}) {
        bytes = original;
        std::fill_n(bytes.begin() + offset, 4, std::byte{0xff});
        repairTable();
        write(file, bytes);
        reject(read);
    }
    bytes = original;
    const auto packed = std::span{bytes}.subspan(field(bytes, meshEntry), field(bytes, meshEntry + 8));
    std::ranges::fill(packed, std::byte{});
    std::ranges::copy(mapContentHash(packed), bytes.begin() + meshEntry + 20);
    repairTable();
    write(file, bytes);
    reject(read);

    std::mt19937 random{731};
    for (int i = 0; i < 128; ++i) {
        bytes = original;
        const auto position = i < 48 ? i : random() % bytes.size();
        bytes[position] ^= static_cast<std::byte>(1u << (random() % 8));
        write(file, bytes);
        reject(read);
    }
}

void check(const fs::path& directory)
{
    fs::create_directories(directory / "meshes");
    fs::create_directories(directory / "textures");
    constexpr kinetik::core::Uuid mapId{std::byte{1}}, entityId{std::byte{2}}, assetId{std::byte{3}};
    const Bytes mesh(65536, std::byte{42});
    const Bytes texture(300, std::byte{32});
    const auto digest = mapContentHash(texture);
    const auto collision = encodeCollisionAsset(mapId, {});
    MeshMaterial material{};
    material.textures[0] = 0;
    material.textures[3] = 1;
    MapPackage client{MapTarget::client, mapId, {}, {entityId}, collision.revision,
                      {{assetId, mapContentHash(mesh), {material}}},
                      {{entityId, assetId, {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}},
                      {{digest, TextureRole::baseColor}, {digest, TextureRole::emissive}}};
    MapPackage server{MapTarget::server, mapId, {}, {entityId}, collision.revision};
    server.revision = client.revision = computeMapRevision(client, server);
    write(directory / "collision.kcol", collision.bytes);
    write(directory / "manifest.kmap", encodeMapPackage(server));
    const auto serverFile = directory / "linux-server.kpak";
    fs::remove(serverFile);
    writeKpak(directory, serverFile, MapTarget::server, KpakCodec::zstd);
    reject([&] { writeKpak(directory, serverFile, MapTarget::server, KpakCodec::none); });
    {
        const MapSource source{serverFile, MapTarget::server};
        require(source.manifest() == server && source.collision().revision == collision.revision,
                "Server roundtrip failed");
        reject([&] { (void)source.mesh(0, mesh.size()); });
        reject([&] { (void)MapSource{serverFile, MapTarget::client}; });
    }

    write(directory / "manifest.kmap", encodeMapPackage(client));
    write(directory / "meshes" / (kinetik::core::uuidString(assetId) + ".kmesh"), mesh);
    write(directory / "textures" / (revisionHex(digest) + ".ktx2"), texture);
    for (auto codec : {KpakCodec::none, KpakCodec::lz4, KpakCodec::zstd}) {
        const auto file = directory / ("client-" + std::to_string(static_cast<unsigned>(codec)) + ".kpak");
        fs::remove(file);
        writeKpak(directory, file, MapTarget::client, codec);
        reject([&] { (void)MapSource{file, MapTarget::server}; });
        auto pending = MapSource{file, MapTarget::client}.meshAsync(0, mesh.size());
        require(pending.get() == mesh, "Asynchronous read outlived its data");
        {
            const MapSource source{file, MapTarget::client};
            auto concurrent = source.meshAsync(0, mesh.size());
            require(source.texture(1, texture.size()) == texture && source.texture(0, texture.size()) == texture &&
                    source.manifest() == client && concurrent.get() == mesh &&
                    source.collision().revision == collision.revision, "Concurrent KPAK roundtrip failed");
            reject([&] { (void)source.meshAsync(0, mesh.size() - 1).get(); });
            reject([&] { (void)source.texture(0, texture.size() - 1); });
        }
        corruptionChecks(directory / "bad.kpak", kinetik::core::readBoundedFile(file, 1, 100000).value(), mesh, codec);
    }
}

void benchmark(const fs::path& path, MapTarget target)
{
    using namespace std::chrono;
    constexpr int rounds = 20;
    std::size_t loaded = 0;
    const auto start = steady_clock::now();
    for (int n = 0; n < rounds; ++n) {
        const MapSource source{path, target};
        (void)source.collision();
        auto remaining = maxMapClientResourceBytes;
        for (std::size_t i = source.manifest().textures.size(); i != 0; --i) {
            remaining -= source.texture(i - 1, remaining).size();
        }
        for (std::size_t i = source.manifest().meshes.size(); i != 0; --i) {
            remaining -= source.mesh(i - 1, remaining).size();
        }
        loaded += maxMapClientResourceBytes - remaining;
    }
    const auto elapsed = duration<double, std::milli>{steady_clock::now() - start}.count();
    std::cout << "rounds=" << rounds << " visual_bytes_per_load=" << loaded / rounds
              << " mean_load_ms=" << elapsed / rounds << '\n';
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    if (argc == 2) {
        check(fs::path{argv[1]} / fs::path{u8"Проверка архива"});
    } else if (argc == 3 && (fs::path{argv[1]} == "--client" || fs::path{argv[1]} == "--server")) {
        benchmark(argv[2], fs::path{argv[1]} == "--client" ? MapTarget::client : MapTarget::server);
    } else {
        throw std::runtime_error{"Expected test directory or --client|--server <compiled map directory or KPAK>"};
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
