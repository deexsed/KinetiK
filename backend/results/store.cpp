#include "store.hpp"
#include <result_contract.hpp>

#include <libpq-fe.h>

#include <array>
#include <cstddef>
#include <memory>
#include <stdexcept>

namespace kinetik::backend {
namespace {

constexpr std::size_t uuidBytes = 16;

using Connection = std::unique_ptr<PGconn, decltype(&PQfinish)>;
using QueryResult = std::unique_ptr<PGresult, decltype(&PQclear)>;

void command(PGconn* db, const char* sql, const char* failure)
{
    const QueryResult result{PQexec(db, sql), PQclear};
    if (!result || PQresultStatus(result.get()) != PGRES_COMMAND_OK) {
        throw std::runtime_error{failure};
    }
}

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

} // namespace

SaveResult saveResult(std::string_view matchId, std::string_view wire)
{
    if (matchId.size() != uuidBytes || wire.empty() || wire.size() > results::maxPayloadBytes) {
        throw std::invalid_argument{"Invalid match result UUID or protobuf size"};
    }

    constexpr const char* keys[]{"connect_timeout", nullptr};
    constexpr const char* values[]{"3", nullptr};
    const Connection db{PQconnectdbParams(keys, values, 0), PQfinish};
    if (!db || PQstatus(db.get()) != CONNECTION_OK) {
        throw std::runtime_error{"Could not connect to the match result database"};
    }
    // Keep server-provided notices and diagnostics out of application logs.
    PQsetNoticeProcessor(db.get(), [](void*, const char*) {}, nullptr);

    command(db.get(), "BEGIN ISOLATION LEVEL READ COMMITTED", "Could not begin match result transaction");
    command(db.get(),
            "SET LOCAL search_path TO pg_catalog; "
            "SET LOCAL statement_timeout TO '2500ms'; "
            "SET LOCAL lock_timeout TO '750ms'; "
            "SET LOCAL synchronous_commit TO on",
            "Could not configure match result transaction");
    const auto inserted = binaryQuery(db.get(),
        "INSERT INTO kinetik_results.match_results (match_id, wire) VALUES ($1::uuid, $2::bytea) "
        "ON CONFLICT (match_id) DO NOTHING RETURNING 1",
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
    }
    // Closing the connection rolls back on error. Return a status only once
    // PostgreSQL confirms that the transaction completed.
    command(db.get(), "COMMIT", "Could not commit match result transaction");
    return status;
}

} // namespace kinetik::backend
