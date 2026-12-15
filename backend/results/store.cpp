#include "store.hpp"

#include "db.hpp"

#include <array>
#include <cstddef>
#include <algorithm>
#include <stdexcept>

namespace kinetik::backend {
namespace {

constexpr std::size_t uuidBytes = 16;

QueryResult binaryQuery(PGconn* db, const char* sql, std::string_view id, std::string_view wire = {})
{
    const std::array values{id.data(), wire.data()};
    const std::array lengths{static_cast<int>(id.size()), static_cast<int>(wire.size())};
    constexpr std::array formats{1, 1};
    const auto count = wire.empty() ? 1 : 2;
    QueryResult result{PQexecParams(db, sql, count, nullptr, values.data(), lengths.data(), formats.data(), 1),
                       PQclear};
    if (!result || PQresultStatus(result.get()) != PGRES_TUPLES_OK) {
        throw std::runtime_error{"Could not execute match result persistence query"};
    }
    return result;
}

void award(PGconn* db, const results::v1::MatchResult& match, const std::string& id)
{
    // Lock accounts in a stable order across simultaneous matches.
    const auto roster = query(db, "SELECT seat, account_id FROM economy.match_seats "
                                  "WHERE match_id=$1 ORDER BY account_id", {id});
    const int count = PQntuples(roster.get());
    if (!count) return; // Unassigned test matches never award account rewards.
    if (count != match.participants_size()) throw std::invalid_argument{"Roster size mismatch"};
    for (int index = 0; index < count; ++index) {
        if (match.participants(index).team() != static_cast<unsigned>(index % 2)) {
            throw std::invalid_argument{"Team assignment mismatch"};
        }
    }
    for (int i = 0; i < count; ++i) {
        const auto seat = std::stoul(PQgetvalue(roster.get(),i,0));
        const auto& players = match.participants();
        const auto player = std::find_if(players.begin(), players.end(), [seat](const auto& p) {
            return p.seat() == seat;
        });
        if (player == players.end()) throw std::invalid_argument{"Unexpected seat"};
        const bool won = match.has_winner() && match.winner() == player->team();
        (void)query(db, "SELECT economy.reward($1,$2,$3,$4,$5,$6)",
                    {id, PQgetvalue(roster.get(),i,1), std::to_string(player->kills()),
                     std::to_string(player->deaths()), std::to_string(player->damage_dealt()), won ? "true" : "false"});
    }
}

} // namespace

SaveResult saveResult(const results::v1::MatchResult& match, std::string_view wire)
{
    const auto& matchId = match.match_id();
    if (matchId.size() != uuidBytes || wire.empty() || wire.size() > results::maxPayloadBytes) {
        throw std::invalid_argument{"Invalid match result UUID or protobuf size"};
    }

    Transaction db;
    const auto inserted = binaryQuery(db.get(),
        "INSERT INTO kinetik_results.match_results (match_id, wire) VALUES ($1::uuid, $2::bytea) "
        "ON CONFLICT (match_id) DO NOTHING RETURNING match_id::text",
        matchId, wire);
    auto status = SaveResult::accepted;
    if (PQntuples(inserted.get()) == 0) {
        // The separate statement takes a fresh snapshot after the unique key
        // check has waited for any concurrent insert of the same match ID.
        const auto existing = binaryQuery(db.get(),
            "SELECT wire FROM kinetik_results.match_results WHERE match_id = $1::uuid", matchId);
        if (PQntuples(existing.get()) != 1 || PQgetisnull(existing.get(), 0, 0)) {
            throw std::runtime_error{"The conflicting match result is unavailable"};
        }
        const std::string_view stored{PQgetvalue(existing.get(), 0, 0),
                                      static_cast<std::size_t>(PQgetlength(existing.get(), 0, 0))};
        if (stored != wire) {
            status = SaveResult::conflict;
        }
    } else {
        award(db.get(), match, PQgetvalue(inserted.get(),0,0));
    }
    // Closing the connection rolls back on error. Return a status only once
    // PostgreSQL confirms that the transaction completed.
    db.commit();
    return status;
}

} // namespace kinetik::backend
