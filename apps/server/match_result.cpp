#include "match_result.hpp"
#include <session_limits.hpp>

#include <nlohmann/json.hpp>

#include <charconv>
#include <concepts>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kinetik::server {
namespace {

using Json = nlohmann::json;
constexpr unsigned schemaVersion = 1;
constexpr auto matchMode = "tdm";
constexpr std::size_t minPlayers = 2;
constexpr std::size_t maxPlayers = contracts::maxSeats;
constexpr auto fullHealth = game::Player{}.health;

unsigned deaths(const game::Player& player)
{
    return player.life + (player.health == 0 ? 1u : 0u);
}

bool endedAtScoreLimit(const MatchResult& result)
{
    const auto [first, second] = result.scores;
    return first == result.config.scoreLimit || second == result.config.scoreLimit;
}

void validateResult(const MatchResult& result)
{
    result.config.validate();
    if (result.matchId == core::Uuid{} || result.mapId == core::Uuid{} || result.revision == serialization::Revision{} ||
        result.finishTick == 0 || result.players.size() < minPlayers || result.players.size() > maxPlayers) {
        throw std::runtime_error{"Invalid match result identity or roster size"};
    }
    const auto [first, second] = result.scores;
    const auto limit = result.config.scoreLimit;
    if (result.remaining > result.config.duration || result.finishTick < (result.config.duration - result.remaining).count() ||
        first > limit || second > limit || (first == limit && second == limit) ||
        (endedAtScoreLimit(result) == (result.remaining == core::SimulationTicks::zero()))) {
        throw std::runtime_error{"Invalid final match clock or scores"};
    }

    std::array<unsigned, 2> teamSizes{}, teamKills{}, teamDeaths{};
    std::array<std::uint64_t, 2> teamDamageDealt{}, teamDamageTaken{};
    for (const auto& [seat, player] : result.players) {
        if (seat == 0 || seat > serialization::maxCollisionBoxes || player.team > 1 || player.health > fullHealth ||
            player.life >= limit || player.kills > limit || player.damageDealt < player.kills ||
            player.respawnIn > result.config.respawnDelay ||
            (player.health == 0) != (player.respawnIn != core::SimulationTicks::zero())) {
            throw std::runtime_error{"Invalid player in match result"};
        }
        ++teamSizes[player.team];
        teamKills[player.team] += player.kills;
        teamDeaths[player.team] += deaths(player);
        teamDamageDealt[player.team] += player.damageDealt;
        teamDamageTaken[player.team] += static_cast<unsigned>(player.life) * fullHealth + (fullHealth - player.health);
    }
    if (teamSizes[0] == 0 || teamSizes[1] == 0 || teamKills[0] != first || teamKills[1] != second ||
        teamDeaths[0] != second || teamDeaths[1] != first ||
        teamDamageDealt[0] != teamDamageTaken[1] || teamDamageDealt[1] != teamDamageTaken[0]) {
        throw std::runtime_error{"Match result team totals do not agree"};
    }
}

template <std::unsigned_integral T>
T unsignedField(const Json& value)
{
    if (!value.is_number_unsigned()) {
        throw std::runtime_error{"Invalid unsigned field in match result"};
    }
    const auto number = value.get<std::uint64_t>();
    if (number > std::numeric_limits<T>::max()) {
        throw std::runtime_error{"Unsigned field in match result exceeds its limit"};
    }
    return static_cast<T>(number);
}

core::SimulationTicks ticksField(const Json& value)
{
    return core::SimulationTicks{unsignedField<core::SimulationTicks::rep>(value)};
}

serialization::Revision readRevision(std::string_view text)
{
    serialization::Revision revision{};
    if (text.size() != revision.size() * 2) {
        throw std::runtime_error{"Invalid map revision length in match result"};
    }
    for (auto& byte : revision) {
        unsigned value{};
        const auto* end = text.data() + 2;
        const auto [parsed, error] = std::from_chars(text.data(), end, value, 16);
        if (parsed != end || error != std::errc{}) {
            throw std::runtime_error{"Invalid map revision in match result"};
        }
        byte = static_cast<std::byte>(value);
        text.remove_prefix(2);
    }
    return revision;
}

} // namespace

std::string encodeResult(const MatchResult& result)
{
    validateResult(result);
    const auto [first, second] = result.scores;
    Json players = Json::array();
    for (const auto& [seat, player] : result.players) {
        players.push_back({{"seat", seat}, {"team", player.team}, {"health", player.health}, {"life", player.life},
                           {"respawnTicks", player.respawnIn.count()}, {"kills", player.kills}, {"deaths", deaths(player)},
                           {"damageDealt", player.damageDealt}});
    }
    const auto& config = result.config;
    return Json{{"schemaVersion", schemaVersion}, {"mode", matchMode}, {"matchId", core::uuidString(result.matchId)},
                {"mapId", core::uuidString(result.mapId)}, {"revision", serialization::revisionHex(result.revision)},
                {"finishTick", result.finishTick}, {"remainingTicks", result.remaining.count()}, {"scores", result.scores},
                {"winner", first == second ? Json(nullptr) : Json(first > second ? 0u : 1u)},
                {"endReason", endedAtScoreLimit(result) ? "scoreLimit" : "timeLimit"}, {"players", std::move(players)},
                {"config", {{"durationTicks", config.duration.count()}, {"scoreLimit", config.scoreLimit},
                            {"respawnDelayTicks", config.respawnDelay.count()}}}}.dump();
}

MatchResult decodeResult(std::string_view text)
{
    if (text.empty() || text.size() > maxResultBytes || text.contains('\0')) {
        throw std::runtime_error{"Invalid match result JSON size or NUL byte"};
    }
    const auto depthLimit = [](int depth, Json::parse_event_t, Json&) {
        if (depth > 3) {
            throw std::runtime_error{"Match result JSON exceeds the nesting limit"};
        }
        return true;
    };
    const auto document = Json::parse(text, depthLimit, false);
    if (!document.is_object() || !document.contains("schemaVersion") || !document.contains("mode") ||
        unsignedField<unsigned>(document.at("schemaVersion")) != schemaVersion || document.at("mode") != matchMode) {
        throw std::runtime_error{"Unsupported match result schema or mode"};
    }
    const auto& config = document.at("config");
    const auto& scores = document.at("scores");
    const auto& players = document.at("players");
    if (!config.is_object() || !scores.is_array() || scores.size() != 2 ||
        !players.is_array() || players.size() < minPlayers || players.size() > maxPlayers) {
        throw std::runtime_error{"Invalid match configuration, scores or roster"};
    }
    MatchResult result{
        core::parseUuid(document.at("matchId").get_ref<const std::string&>()),
        core::parseUuid(document.at("mapId").get_ref<const std::string&>()),
        readRevision(document.at("revision").get_ref<const std::string&>()),
        unsignedField<std::uint64_t>(document.at("finishTick")),
        {ticksField(config.at("durationTicks")), unsignedField<std::uint16_t>(config.at("scoreLimit")),
         ticksField(config.at("respawnDelayTicks"))},
        ticksField(document.at("remainingTicks")),
        {unsignedField<std::uint16_t>(scores[0]), unsignedField<std::uint16_t>(scores[1])}, {}};
    for (const auto& row : players) {
        const auto seat = unsignedField<game::SeatId>(row.at("seat"));
        const game::Player player{unsignedField<std::uint8_t>(row.at("team")), unsignedField<std::uint8_t>(row.at("health")),
                                  ticksField(row.at("respawnTicks")), unsignedField<std::uint16_t>(row.at("life")),
                                  unsignedField<std::uint16_t>(row.at("kills")), unsignedField<std::uint32_t>(row.at("damageDealt"))};
        if (!result.players.emplace(seat, player).second) {
            throw std::runtime_error{"Duplicate seat in match result"};
        }
    }
    if (encodeResult(result) != text) {
        throw std::runtime_error{"Noncanonical match result JSON"};
    }
    return result;
}

} // namespace kinetik::server
