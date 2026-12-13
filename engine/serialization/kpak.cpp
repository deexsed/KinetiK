#include <kinetik/serialization/kpak.hpp>

#include <kinetik/core/file.hpp>
#include <kinetik/serialization/mesh.hpp>

#include "little_endian.hpp"

#include <lz4.h>
#include <zstd.h>

#include <algorithm>
#include <fstream>
#include <mutex>
#include <stdexcept>

namespace kinetik::serialization {
namespace {

namespace fs = std::filesystem;
using Bytes = std::vector<std::byte>;
using View = std::span<const std::byte>;

constexpr std::uint32_t magic = 0x4b41504b; // KPAK
constexpr std::uint32_t version = 1;
constexpr std::size_t headerSize = 16 + Revision{}.size();
constexpr std::size_t recordSize = 20 + Revision{}.size();
constexpr std::size_t maxChunks = 1 + maxMapEntities + maxMapTextures;
constexpr std::size_t maxFileSize = headerSize + maxMapPackageBytes + recordSize * maxChunks
    + maxCollisionFileBytes + maxMapClientResourceBytes;

struct Chunk {
    std::uint64_t offset;
    std::uint32_t stored;
    std::uint32_t decoded;
    KpakCodec codec;
    Revision digest;
};

void append(Bytes& buffer, std::uint32_t value)
{
    const auto bytes = detail::encodeU32(value);
    buffer.insert(buffer.end(), bytes.begin(), bytes.end());
}

// Only called for fixed-size fields of a fully read header or chunk table.
std::uint32_t take(View& bytes)
{
    const auto value = detail::decodeU32(bytes.first<4>());
    bytes = bytes.subspan(4);
    return value;
}

Bytes readAt(std::ifstream& file, std::uint64_t offset, std::size_t size)
{
    file.clear();
    file.seekg(static_cast<std::streamoff>(offset));
    Bytes bytes(size);
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size))) {
        throw std::runtime_error{"Cannot read complete KPAK range"};
    }
    return bytes;
}

void write(std::ofstream& file, View bytes)
{
    if (!file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        throw std::runtime_error{"Cannot write KPAK data"};
    }
}

Bytes pack(View input, KpakCodec codec)
{
    if (codec == KpakCodec::lz4) {
        const auto size = static_cast<int>(input.size());
        Bytes result(LZ4_compressBound(size));
        const int used = LZ4_compress_default(reinterpret_cast<const char*>(input.data()),
            reinterpret_cast<char*>(result.data()), size, static_cast<int>(result.size()));
        if (used <= 0) {
            throw std::runtime_error{"LZ4 compression failed"};
        }
        result.resize(used);
        return result;
    }
    if (codec == KpakCodec::zstd) {
        Bytes result(ZSTD_compressBound(input.size()));
        const auto used = ZSTD_compress(result.data(), result.size(), input.data(), input.size(), 3);
        if (ZSTD_isError(used)) {
            throw std::runtime_error{"Zstandard compression failed"};
        }
        result.resize(used);
        return result;
    }
    if (codec != KpakCodec::none) {
        throw std::runtime_error{"Unsupported KPAK compression method"};
    }
    return {};
}

Bytes unpack(const Chunk& chunk, Bytes bytes)
{
    if (mapContentHash(bytes) != chunk.digest) {
        throw std::runtime_error{"KPAK stored chunk checksum mismatch"};
    }
    if (chunk.codec == KpakCodec::none) {
        return bytes;
    }
    Bytes decoded(chunk.decoded);
    if (chunk.codec == KpakCodec::lz4) {
        if (LZ4_decompress_safe(reinterpret_cast<const char*>(bytes.data()), reinterpret_cast<char*>(decoded.data()),
                static_cast<int>(chunk.stored), static_cast<int>(chunk.decoded)) != static_cast<int>(chunk.decoded)) {
            throw std::runtime_error{"Invalid LZ4 block"};
        }
    } else if (ZSTD_getFrameContentSize(bytes.data(), bytes.size()) != chunk.decoded ||
               ZSTD_findFrameCompressedSize(bytes.data(), bytes.size()) != bytes.size() ||
               ZSTD_decompress(decoded.data(), decoded.size(), bytes.data(), bytes.size()) != chunk.decoded) {
        throw std::runtime_error{"Invalid Zstandard frame"};
    }
    return decoded;
}

struct Index {
    std::vector<std::size_t> textureChunks;
    std::size_t count;
};

Index indexFor(const MapPackage& map)
{
    Index result{{}, 1 + map.meshes.size()};
    result.textureChunks.reserve(map.textures.size());
    for (std::size_t i = 0; i < map.textures.size(); ++i) {
        if (i == 0 || map.textures[i].contentHash != map.textures[i - 1].contentHash) {
            ++result.count;
        }
        result.textureChunks.push_back(result.count - 1);
    }
    return result;
}

std::vector<Chunk> readTable(View bytes, const MapPackage& map, const Index& index,
                             std::uint64_t offset, std::uint64_t fileSize)
{
    if (index.count * recordSize != bytes.size()) {
        throw std::runtime_error{"KPAK chunk count does not match manifest"};
    }
    std::vector<Chunk> chunks;
    chunks.reserve(index.count);
    std::size_t remaining = maxMapClientResourceBytes;
    while (!bytes.empty()) {
        const auto low = take(bytes);
        const auto high = take(bytes);
        Chunk chunk{low | (std::uint64_t{high} << 32), take(bytes), take(bytes), static_cast<KpakCodec>(take(bytes)), {}};
        std::ranges::copy(bytes.first(chunk.digest.size()), chunk.digest.begin());
        bytes = bytes.subspan(chunk.digest.size());
        const bool texture = chunks.size() > map.meshes.size();
        const auto limit = chunks.empty() ? maxCollisionFileBytes :
            std::min(remaining, texture ? maxMeshTextureFileBytes : maxMeshFileBytes);
        if (chunk.offset != offset || chunk.stored == 0 || chunk.stored > fileSize - offset ||
            chunk.decoded > limit || chunk.stored > chunk.decoded ||
            (chunk.codec == KpakCodec::none) != (chunk.stored == chunk.decoded) ||
            (texture && chunk.codec != KpakCodec::none) ||
            (chunk.codec != KpakCodec::none && chunk.codec != KpakCodec::lz4 && chunk.codec != KpakCodec::zstd)) {
            throw std::runtime_error{"Invalid KPAK chunk offset, codec or size"};
        }
        offset += chunk.stored;
        if (!chunks.empty()) {
            remaining -= chunk.decoded;
        }
        chunks.push_back(chunk);
    }
    // Several texture roles may share one stored chunk. The client allocates
    // each role independently, so charge those additional bytes as Forge does.
    for (std::size_t i = 1; i < index.textureChunks.size(); ++i) {
        if (index.textureChunks[i] == index.textureChunks[i - 1]) {
            const auto bytes = chunks[index.textureChunks[i]].decoded;
            if (bytes > remaining) {
                throw std::runtime_error{"KPAK texture roles exceed the decoded byte budget"};
            }
            remaining -= bytes;
        }
    }
    if (offset != fileSize) {
        throw std::runtime_error{"Unexpected trailing KPAK data"};
    }
    return chunks;
}

// All relative paths are derived from fixed names, validated UUIDs or digests.
fs::path resolve(const fs::path& root, const fs::path& name)
{
    const auto file = fs::canonical(root / name);
    const auto relative = file.lexically_relative(root);
    if (relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(file)) {
        throw std::runtime_error{"Invalid map resource path"};
    }
    return file;
}

} // namespace

struct MapSource::Storage {
    fs::path directory;
    std::ifstream file;
    std::mutex mutex;
    MapPackage map;
    Index index;
    std::vector<Chunk> chunks;

    explicit Storage(const fs::path& path)
    {
        if (fs::is_directory(path)) {
            directory = fs::canonical(path);
            map = readMapPackage(resolve(directory, "manifest.kmap"));
            return;
        }
        if (!fs::is_regular_file(path)) {
            throw std::runtime_error{"Expected a compiled map directory or KPAK file"};
        }
        file.open(path, std::ios::binary | std::ios::ate);
        const auto fileSize = static_cast<std::streamoff>(file.tellg());
        if (fileSize < static_cast<std::streamoff>(headerSize) || fileSize > static_cast<std::streamoff>(maxFileSize)) {
            throw std::runtime_error{"Invalid KPAK file size"};
        }
        const auto header = readAt(file, 0, headerSize);
        View fields{header};
        if (take(fields) != magic || take(fields) != version) {
            throw std::runtime_error{"Unsupported KPAK header"};
        }
        const auto manifestSize = take(fields);
        const auto count = take(fields);
        const auto size = manifestSize + recordSize * count;
        if (!manifestSize || manifestSize > maxMapPackageBytes || !count || count > maxChunks ||
            size > static_cast<std::size_t>(fileSize) - headerSize) {
            throw std::runtime_error{"Invalid KPAK metadata size"};
        }
        const auto metadata = readAt(file, headerSize, size);
        if (!std::ranges::equal(fields, mapContentHash(metadata))) {
            throw std::runtime_error{"Invalid KPAK metadata checksum"};
        }
        map = decodeMapPackage(View{metadata}.first(manifestSize));
        index = indexFor(map);
        chunks = readTable(View{metadata}.subspan(manifestSize), map, index, headerSize + size, fileSize);
    }

    Bytes read(std::size_t id, const fs::path& name, std::size_t limit)
    {
        if (!directory.empty()) {
            auto bytes = core::readBoundedFile(resolve(directory, name), 1, limit);
            if (!bytes) {
                throw std::runtime_error{"Cannot read map resource within the byte budget"};
            }
            return std::move(*bytes);
        }
        const auto& chunk = chunks.at(id);
        if (chunk.decoded > limit) {
            throw std::runtime_error{"KPAK resource exceeds the byte budget"};
        }
        Bytes stored;
        {
            std::lock_guard lock{mutex};
            stored = readAt(file, chunk.offset, chunk.stored);
        }
        return unpack(chunk, std::move(stored));
    }
};

MapSource::MapSource(const fs::path& path, MapTarget expectedTarget) : storage_{std::make_shared<Storage>(path)}
{
    if (storage_->map.target != expectedTarget) {
        throw std::runtime_error{"Map package target mismatch"};
    }
}

const MapPackage& MapSource::manifest() const noexcept
{
    return storage_->map;
}

CollisionAsset MapSource::collision() const
{
    auto result = decodeCollisionAsset(storage_->read(0, "collision.kcol", maxCollisionFileBytes));
    validateMapCollision(manifest(), result);
    return result;
}

Bytes MapSource::mesh(std::size_t index, std::size_t remaining) const
{
    if (index >= manifest().meshes.size()) {
        throw std::runtime_error{"Invalid map mesh index"};
    }
    const auto& resource = manifest().meshes[index];
    auto bytes = storage_->read(1 + index, fs::path{"meshes"} / (core::uuidString(resource.assetId) + ".kmesh"),
                                std::min(remaining, maxMeshFileBytes));
    if (mapContentHash(bytes) != resource.contentHash) {
        throw std::runtime_error{"Map mesh content hash mismatch for " + core::uuidString(resource.assetId)};
    }
    return bytes;
}

std::future<Bytes> MapSource::meshAsync(std::size_t index, std::size_t remaining) const
{
    return std::async(std::launch::async, &MapSource::mesh, *this, index, remaining);
}

Bytes MapSource::texture(std::size_t index, std::size_t remaining) const
{
    if (index >= manifest().textures.size()) {
        throw std::runtime_error{"Invalid map texture index"};
    }
    const auto& resource = manifest().textures[index];
    const auto id = storage_->directory.empty() ? storage_->index.textureChunks[index] : 0;
    auto bytes = storage_->read(id, fs::path{"textures"} / (revisionHex(resource.contentHash) + ".ktx2"),
                                std::min(remaining, maxMeshTextureFileBytes));
    if (mapContentHash(bytes) != resource.contentHash) {
        throw std::runtime_error{"Map texture content hash mismatch for " + revisionHex(resource.contentHash)};
    }
    return bytes;
}

void writeKpak(const fs::path& directory, const fs::path& staging, MapTarget target, KpakCodec codec)
{
    const MapSource source{directory, target};
    const auto& map = source.manifest();
    auto metadata = encodeMapPackage(map);
    const auto manifestSize = metadata.size();
    const auto index = indexFor(map);
    std::uint64_t offset = headerSize + manifestSize + recordSize * index.count;

    std::ofstream file{staging, std::ios::binary | std::ios::noreplace};
    file.exceptions(std::ios::badbit | std::ios::failbit);
    file.seekp(static_cast<std::streamoff>(offset));
    const auto emitChunk = [&](View raw, KpakCodec method) {
        const auto packed = pack(raw, method);
        const bool usePacked = !packed.empty() && packed.size() < raw.size();
        const auto stored = usePacked ? View{packed} : raw;
        append(metadata, static_cast<std::uint32_t>(offset));
        append(metadata, static_cast<std::uint32_t>(offset >> 32));
        append(metadata, static_cast<std::uint32_t>(stored.size()));
        append(metadata, static_cast<std::uint32_t>(raw.size()));
        append(metadata, static_cast<std::uint32_t>(usePacked ? method : KpakCodec::none));
        const auto digest = mapContentHash(stored);
        metadata.insert(metadata.end(), digest.begin(), digest.end());
        write(file, stored);
        offset += stored.size();
    };
    const auto collision = source.collision();
    emitChunk(encodeCollisionAsset(collision.mapId, collision.boxes).bytes, codec);
    std::size_t remaining = maxMapClientResourceBytes;
    for (std::size_t i = 0; i < map.meshes.size(); ++i) {
        const auto bytes = source.mesh(i, remaining);
        emitChunk(bytes, codec);
        remaining -= bytes.size();
    }
    std::size_t textureSize = 0;
    for (std::size_t i = 0; i < map.textures.size(); ++i) {
        if (i == 0 || index.textureChunks[i] != index.textureChunks[i - 1]) {
            const auto bytes = source.texture(i, remaining);
            emitChunk(bytes, KpakCodec::none);
            textureSize = bytes.size();
        }
        if (textureSize > remaining) {
            throw std::runtime_error{"KPAK texture roles exceed the decoded byte budget"};
        }
        remaining -= textureSize;
    }
    Bytes header;
    append(header, magic);
    append(header, version);
    append(header, static_cast<std::uint32_t>(manifestSize));
    append(header, static_cast<std::uint32_t>(index.count));
    file.seekp(0);
    write(file, header);
    write(file, mapContentHash(metadata));
    write(file, metadata);
    file.close();
}

} // namespace kinetik::serialization
