#include "internal.hpp"
#include "publisher.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <memory>
#include <span>
#include <utility>

namespace kinetik::distribution {
namespace {
using namespace std::literals;

// An exact, case-sensitive inventory for the public client. Manifest strings
// never become path components before matching this list.
constexpr std::array layout{
    "KinetiK.exe"sv, "ca.pem"sv, "service.json"sv,
    "maps/depot/map.json"sv, "maps/depot/vehicle-parts.txt"sv, "maps/depot/windows-client.kpak"sv,
    "maps/terrasses/map.json"sv, "maps/terrasses/vehicle-parts.txt"sv, "maps/terrasses/windows-client.kpak"sv,
    "phase1-client/debug-line.ps.spv"sv, "phase1-client/debug-line.vs.spv"sv,
    "phase1-client/shadow-mask.ps.spv"sv, "phase1-client/shadow-mask.vs.spv"sv,
    "phase1-client/shadow.vs.spv"sv, "phase1-client/tonemap.ps.spv"sv, "phase1-client/tonemap.vs.spv"sv,
    "phase1-client/triangle-albedo.ktx2"sv, "phase1-client/triangle-far.kmat"sv,
    "phase1-client/triangle-lit.ps.spv"sv, "phase1-client/triangle-lit.vs.spv"sv,
    "phase1-client/triangle-near.kmat"sv, "phase1-client/triangle-solid.ps.spv"sv,
    "phase1-client/triangle-solid.vs.spv"sv, "phase1-client/triangle.kmesh"sv
};
constexpr std::array directories{"phase1-client"sv, "maps"sv, "maps/depot"sv, "maps/terrasses"sv};
constexpr auto hex = "0123456789abcdef"sv;

class Sha256 {
public:
    Sha256()
    {
        require(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE, &hash_, nullptr, 0, nullptr, 0, 0) >= 0,
                "Cannot initialize SHA-256");
    }
    ~Sha256() { BCryptDestroyHash(hash_); }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;

    void add(std::string_view data)
    {
        require(data.size() <= UINT32_MAX &&
                    BCryptHashData(hash_, reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                                   static_cast<ULONG>(data.size()), 0) >= 0,
                "SHA-256 input error");
    }
    std::array<unsigned char, 32> finish()
    {
        std::array<unsigned char, 32> result{};
        require(BCryptFinishHash(hash_, result.data(), static_cast<ULONG>(result.size()), 0) >= 0,
                "SHA-256 finalization error");
        return result;
    }
private:
    BCRYPT_HASH_HANDLE hash_{};
};

std::string encode(std::span<const unsigned char> bytes)
{
    std::string result;
    result.reserve(bytes.size() * 2);
    for (auto b : bytes) {
        result += hex[b >> 4];
        result += hex[b & 15];
    }
    return result;
}

void verifySignature(std::string_view body, std::string_view text)
{
    std::array<unsigned char, 384> signature{};
    require(text.size() == signature.size() * 2, "Invalid RSA signature length");
    for (std::size_t i = 0; i < signature.size(); ++i) {
        auto high = hex.find(text[2 * i]);
        auto low = hex.find(text[2 * i + 1]);
        require(high < 16 && low < 16, "Invalid RSA signature encoding");
        signature[i] = static_cast<unsigned char>(16 * high + low);
    }
    CERT_PUBLIC_KEY_INFO* decoded{};
    DWORD size{};
    require(CryptDecodeObjectEx(X509_ASN_ENCODING, X509_PUBLIC_KEY_INFO, publisherKey,
                                sizeof publisherKey, CRYPT_DECODE_ALLOC_FLAG, nullptr, &decoded, &size),
            "Invalid publisher SPKI");
    const std::unique_ptr<CERT_PUBLIC_KEY_INFO, decltype(&LocalFree)> info{decoded, LocalFree};
    BCRYPT_KEY_HANDLE raw{};
    require(CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING, info.get(), 0, nullptr, &raw),
            "Cannot load publisher key");
    const std::unique_ptr<void, decltype(&BCryptDestroyKey)> key{raw, BCryptDestroyKey};
    Sha256 hash;
    hash.add(body);
    auto bytes = hash.finish();
    BCRYPT_PSS_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM, 32};
    require(BCryptVerifySignature(key.get(), &padding, bytes.data(), static_cast<ULONG>(bytes.size()),
                                  signature.data(), static_cast<ULONG>(signature.size()), BCRYPT_PAD_PSS) >= 0,
            "Invalid publisher signature");
}

std::string_view take(std::string_view& text, char delimiter)
{
    const auto length = text.find(delimiter);
    require(length > 0 && length != text.npos, "Invalid manifest field");
    const auto token = text.substr(0, length);
    text.remove_prefix(length + 1);
    return token;
}

std::uint64_t number(std::string_view text)
{
    std::uint64_t n{};
    const auto end = text.data() + text.size();
    const auto [ptr, error] = std::from_chars(text.data(), end, n);
    require(error == std::errc{} && ptr == end && (text.size() == 1 || text.front() != '0'),
            "Invalid decimal release field");
    return n;
}

void validateVersion(std::string_view text)
{
    require(text.size() <= 64, "Version too long");
    const auto dash = text.find('-');
    auto triplet = text.substr(0, dash);
    number(take(triplet, '.'));
    number(take(triplet, '.'));
    number(triplet);
    if (dash == text.npos) return;
    auto suffix = text.substr(dash + 1);
    require(!suffix.empty() && !suffix.ends_with('.'), "Invalid prerelease");
    while (!suffix.empty()) {
        const auto tag = suffix.contains('.') ? take(suffix, '.') : std::exchange(suffix, {});
        require(tag.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-") == tag.npos,
                "Invalid prerelease");
        if (tag.find_first_not_of("0123456789") == tag.npos) number(tag);
    }
}

DWORD attributes(const fs::path& path)
{
    const auto result = GetFileAttributesW(path.c_str());
    require(result != INVALID_FILE_ATTRIBUTES && !(result & FILE_ATTRIBUTE_REPARSE_POINT),
            "Missing path or reparse point");
    return result;
}
} // namespace

bool validChannel(std::string_view channel)
{
    return channel == "stable" || channel == "beta" || channel == "dev";
}

std::span<const std::string_view> inventory() { return layout; }

void checkDirectory(const fs::path& path)
{
    require((attributes(path) & FILE_ATTRIBUTE_DIRECTORY) != 0, "Expected directory");
}

void checkFile(const fs::path& path)
{
    require(!(attributes(path) & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) &&
                fs::hard_link_count(path) == 1, "Expected regular file without aliases");
}

void checkTree(const fs::path& root)
{
    checkDirectory(root);
    for (const auto& item : fs::recursive_directory_iterator(root)) {
        const auto name = item.path().lexically_relative(root).generic_string();
        if (std::ranges::contains(directories, name)) {
            checkDirectory(item.path());
        } else {
            require(name == manifestName || std::ranges::contains(layout, name), "Unexpected client file");
            checkFile(item.path());
        }
    }
}

std::string readSmall(const fs::path& path, std::size_t limit)
{
    checkFile(path);
    const auto size = fs::file_size(path);
    require(size && size <= limit, "Invalid metadata size");
    std::string data(static_cast<std::size_t>(size), '\0');
    std::ifstream file{path, std::ios::binary};
    require(file.read(data.data(), static_cast<std::streamsize>(size)) && file.peek() == EOF,
            "Incomplete metadata read");
    return data;
}

bool matches(const fs::path& path, const File& file)
{
    if (!fs::exists(path)) return false;
    checkFile(path);
    if (fs::file_size(path) != file.bytes) return false;
    std::ifstream stream{path, std::ios::binary};
    Sha256 hash;
    std::array<char, 65536> block;
    std::uint64_t remaining = file.bytes;
    while (remaining) {
        const auto size = std::min<std::uint64_t>(remaining, block.size());
        if (!stream.read(block.data(), static_cast<std::streamsize>(size))) return false;
        hash.add({block.data(), static_cast<std::size_t>(size)});
        remaining -= size;
    }
    return stream.peek() == EOF && encode(hash.finish()) == file.hash;
}

Release authenticate(std::string_view envelope)
{
    require(envelope.size() <= maxEnvelope, "Oversized release");
    const auto signature = take(envelope, '\n');
    verifySignature(envelope, signature);
    require(take(envelope, '\n') == "KinetiK/1", "Unsupported release format");
    Release result;
    result.channel = take(envelope, '\n');
    require(validChannel(result.channel), "Unknown release channel");
    result.generation = number(take(envelope, '\n'));
    require(result.generation != 0, "Invalid generation");
    result.version = take(envelope, '\n');
    validateVersion(result.version);
    const auto protocol = number(take(envelope, '\n'));
    require(protocol && protocol <= UINT32_MAX, "Invalid protocol");
    result.protocol = static_cast<std::uint32_t>(protocol);
    for (const auto name : layout) {
        auto line = take(envelope, '\n');
        const auto hash = take(line, ' ');
        require(hash.size() == 64 && hash.find_first_not_of(hex) == hash.npos, "Invalid SHA-256");
        const auto size = number(take(line, ' '));
        const auto limit = name.ends_with(".kpak") ? (4ULL << 30) :
                           name.ends_with(".exe") ? (256ULL << 20) : (16ULL << 20);
        require(size && size <= limit && line == name, "Invalid public inventory");
        result.files.push_back({std::string{hash}, size, std::string{name}});
    }
    require(envelope.empty(), "Unexpected release data");
    return result;
}

Release verify(const fs::path& root)
{
    checkTree(root);
    auto release = authenticate(readSmall(root / manifestName, maxEnvelope));
    for (const auto& file : release.files) {
        require(matches(root / file.path, file), "Installed file failed integrity check");
    }
    return release;
}

} // namespace kinetik::distribution
