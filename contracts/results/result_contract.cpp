#include "result_contract.hpp"
#include <session_limits.hpp>

#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/unknown_field_set.h>
#include <openssl/evp.h>

#include <array>
#include <cstdint>
#include <stdexcept>

namespace kinetik::results {
namespace {

constexpr auto schemaVersion = 1u;
constexpr auto uuidBytes = 16u;
constexpr auto revisionBytes = 32u;
constexpr auto maxHealth = 100u;

bool validId(std::string_view id, std::size_t size)
{
    return id.size() == size && id.find_first_not_of('\0') != std::string_view::npos;
}

bool hasUnknownFields(const google::protobuf::Message& message)
{
    return !message.GetReflection()->GetUnknownFields(message).empty();
}

void validateResult(const v1::MatchResult& match)
{
    if (hasUnknownFields(match) || match.schema_version() != schemaVersion || match.mode() != v1::MODE_TEAM_DEATHMATCH ||
        !validId(match.match_id(), uuidBytes) || !validId(match.map_id(), uuidBytes) || !validId(match.revision(), revisionBytes) ||
        match.finish_tick() == 0 || !match.has_config() || match.scores_size() != 2 ||
        match.participants_size() < 2 || match.participants_size() > static_cast<int>(contracts::maxSeats)) {
        throw std::invalid_argument{"Invalid result identity, version or roster"};
    }
    const auto& config = match.config();
    const auto limit = config.score_limit();
    const auto first = match.scores(0);
    const auto second = match.scores(1);
    const auto remaining = match.remaining_ticks();
    const auto scoreLimitReached = first == limit || second == limit;
    if (hasUnknownFields(config) || config.duration_ticks() < 60 || config.duration_ticks() > 216'000 ||
        config.respawn_delay_ticks() < 60 || config.respawn_delay_ticks() > 36'000 || limit == 0 || limit > 1'000 ||
        remaining > config.duration_ticks() || match.finish_tick() < config.duration_ticks() - remaining ||
        first > limit || second > limit || (first == limit && second == limit) || scoreLimitReached == (remaining == 0) ||
        match.end_reason() != (scoreLimitReached ? v1::END_REASON_SCORE_LIMIT : v1::END_REASON_TIME_LIMIT) ||
        (first == second ? match.has_winner() : !match.has_winner() || match.winner() != (first > second ? 0u : 1u))) {
        throw std::invalid_argument{"Invalid final clock, score or outcome"};
    }

    std::array<unsigned, 2> teamSizes{}, teamKills{}, teamDeaths{};
    std::array<std::uint64_t, 2> damageDealt{}, damageTaken{};
    std::uint32_t previousSeat = 0;
    for (const auto& player : match.participants()) {
        const auto team = player.team();
        const auto observedDeaths = player.life() + (player.health() == 0 ? 1u : 0u);
        if (hasUnknownFields(player) || player.seat() <= previousSeat || player.seat() > contracts::maxSeatId || team > 1 ||
            player.health() > maxHealth || player.life() >= limit || player.kills() > limit ||
            player.damage_dealt() < player.kills() || player.respawn_ticks() > config.respawn_delay_ticks() ||
            (player.health() == 0) != (player.respawn_ticks() > 0) || player.deaths() != observedDeaths) {
            throw std::invalid_argument{"Invalid participant in match result"};
        }
        previousSeat = player.seat();
        ++teamSizes[team];
        teamKills[team] += player.kills();
        teamDeaths[team] += observedDeaths;
        damageDealt[team] += player.damage_dealt();
        damageTaken[team] += player.life() * maxHealth + maxHealth - player.health();
    }
    if (teamSizes[0] == 0 || teamSizes[1] == 0 || teamKills[0] != first || teamKills[1] != second ||
        teamDeaths[0] != second || teamDeaths[1] != first ||
        damageDealt[0] != damageTaken[1] || damageDealt[1] != damageTaken[0]) {
        throw std::invalid_argument{"Match result team totals do not agree"};
    }
}

} // namespace

v1::MatchResult parseResult(std::string_view wire)
{
    if (wire.empty() || wire.size() > maxPayloadBytes) {
        throw std::invalid_argument{"Match result payload size is outside the allowed range"};
    }
    google::protobuf::io::CodedInputStream input{
        reinterpret_cast<const std::uint8_t*>(wire.data()), static_cast<int>(wire.size())};
    input.SetTotalBytesLimit(static_cast<int>(maxPayloadBytes));
    input.SetRecursionLimit(4);
    v1::MatchResult result;
    if (!result.ParseFromCodedStream(&input) || !input.ConsumedEntireMessage()) {
        throw std::invalid_argument{"Malformed match result payload"};
    }
    validateResult(result);

    // The schema has no maps or unknown fields, so generated C++ serialization
    // writes all permitted fields in a fixed order.
    std::string canonical;
    if (!result.SerializeToString(&canonical) || canonical != wire) {
        throw std::invalid_argument{"Noncanonical match result payload"};
    }
    return result;
}

std::string makeReceipt(std::string_view matchId, std::string_view wire)
{
    if (!validId(matchId, uuidBytes) || wire.empty() || wire.size() > maxPayloadBytes) {
        throw std::invalid_argument{"Invalid match receipt input"};
    }
    constexpr unsigned sha256Bytes = 32;
    static_assert(2 + uuidBytes + 2 + sha256Bytes <= maxReceiptBytes);
    std::array<unsigned char, sha256Bytes> digest{};
    unsigned digestSize = 0;
    if (EVP_Digest(wire.data(), wire.size(), digest.data(), &digestSize, EVP_sha256(), nullptr) != 1 ||
        digestSize != digest.size()) {
        throw std::runtime_error{"Could not compute match result SHA-256"};
    }
    v1::Receipt receipt;
    receipt.set_match_id(matchId.data(), matchId.size());
    receipt.set_payload_sha256(reinterpret_cast<const char*>(digest.data()), digest.size());
    std::string encoded;
    if (!receipt.SerializeToString(&encoded)) {
        throw std::runtime_error{"Could not serialize the match result receipt"};
    }
    return encoded;
}

} // namespace kinetik::results
