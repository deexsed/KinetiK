#include <kinetik/game/admission.hpp>

#include <kinetik/core/file.hpp>
#include <kinetik/core/hex.hpp>
#include <kinetik/serialization/strict_json.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <stdexcept>
#include <string_view>

namespace kinetik::game {
namespace {
constexpr std::size_t ticketBytes = 32;
constexpr std::size_t hexLength = 2 * ticketBytes;
constexpr std::size_t maxAdmissionBytes = 8192;

serialization::Revision proofFor(const Lineup& lineup, std::string_view secret)
{
    if (secret.size() != hexLength || secret.find_first_not_of('0') == std::string_view::npos) {
        throw std::invalid_argument{"Invalid ticket"};
    }
    std::array<std::byte, serialization::Revision{}.size() + ticketBytes> input{};
    auto out = std::ranges::copy(lineup.sessionRevision, input.begin()).out;
    while (!secret.empty()) {
        const auto high = core::detail::hexDigits.find(secret[0]);
        const auto low = core::detail::hexDigits.find(secret[1]);
        if (high == std::string_view::npos || low == std::string_view::npos) {
            throw std::invalid_argument{"Invalid ticket encoding"};
        }
        *out++ = static_cast<std::byte>((high << 4) | low);
        secret.remove_prefix(2);
    }
    return serialization::mapContentHash(input);
}
} // namespace

serialization::Revision ticketProof(const std::filesystem::path& file, const Lineup& lineup)
{
    const auto bytes = core::readBoundedFile(file, hexLength, hexLength + 1);
    if (!bytes) throw std::invalid_argument{"Cannot read bounded ticket"};
    std::string_view text{reinterpret_cast<const char*>(bytes->data()), bytes->size()};
    if (text.ends_with('\n')) text.remove_suffix(1);
    return proofFor(lineup, text);
}

bool Admission::accepts(std::uint32_t seat, const serialization::Revision& proof) const noexcept
{
    const auto expected = verifiers.find(seat);
    return expected != verifiers.end() && serialization::mapContentHash(proof) == expected->second;
}

Admission loadAdmission(const std::filesystem::path& file,
                        const serialization::MapPackage& map, const Lineup& lineup) try
{
    using namespace serialization::detail;
    const auto bytes = core::readBoundedFile(file, 1, maxAdmissionBytes);
    if (!bytes) throw std::invalid_argument{"Cannot read bounded admission"};
    const auto json = parseDocument(*bytes, "admission");
    requireFields(json, {"matchId", "players"}, "admission");
    const auto& players = json.at("players");
    if (!players.is_array() || players.size() != lineup.vehicles.size()) {
        throw std::invalid_argument{"Expected a ticket for every lineup vehicle"};
    }
    Admission result{core::parseUuid(json.at("matchId").get_ref<const std::string&>()), {}};
    std::set<serialization::Revision> unique;
    for (const auto& player : players) {
        requireFields(player, {"seat", "entity", "secret"}, "admission player");
        const auto& id = player.at("seat");
        if (!id.is_number_unsigned() || id.get<std::uint64_t>() > map.entityIds.size()) {
            throw std::invalid_argument{"Invalid admission seat"};
        }
        const auto seat = id.get<std::uint32_t>();
        const auto entity = core::parseUuid(player.at("entity").get_ref<const std::string&>());
        if (!seat || map.entityIds[seat - 1] != entity || !lineup.vehicles.contains(entity)) {
            throw std::invalid_argument{"Admission does not match lineup and map"};
        }
        const auto proof = proofFor(lineup, player.at("secret").get_ref<const std::string&>());
        const auto verifier = serialization::mapContentHash(proof);
        if (!unique.insert(verifier).second || !result.verifiers.emplace(seat, verifier).second) {
            throw std::invalid_argument{"Duplicate admission seat or ticket"};
        }
    }
    return result;
} catch (const serialization::detail::Json::exception&) {
    throw std::invalid_argument{"Invalid admission field type"};
} catch (const std::runtime_error&) {
    throw std::invalid_argument{"Invalid admission document"};
}

} // namespace kinetik::game
