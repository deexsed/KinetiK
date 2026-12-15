#include "db.hpp"

#include <stdexcept>
#include <vector>

namespace kinetik::backend {
namespace {
void command(PGconn* db, const char* sql)
{
    const QueryResult result{PQexec(db, sql), PQclear};
    if (!result || PQresultStatus(result.get()) != PGRES_COMMAND_OK) {
        throw std::runtime_error{"Database transaction failed"};
    }
}
} // namespace

QueryResult query(PGconn* db, const char* sql, std::initializer_list<std::string> params)
{
    std::vector<const char*> values;
    values.reserve(params.size());
    for (const auto& value : params) {
        if (value.contains('\0')) throw std::invalid_argument{"Invalid database parameter"};
        values.push_back(value.c_str());
    }
    QueryResult result{PQexecParams(db, sql, static_cast<int>(values.size()), nullptr, values.data(),
                                    nullptr, nullptr, 0), PQclear};
    if (!result || PQresultStatus(result.get()) != PGRES_TUPLES_OK) {
        throw std::runtime_error{"Database query failed"};
    }
    return result;
}

Transaction::Transaction() : db_{PQconnectdb("connect_timeout=3 client_encoding=UTF8"), PQfinish}
{
    if (!db_ || PQstatus(get()) != CONNECTION_OK) throw std::runtime_error{"Database unavailable"};
    PQsetNoticeProcessor(get(), [](void*, const char*) {}, nullptr);
    command(get(), "BEGIN ISOLATION LEVEL READ COMMITTED; SET LOCAL search_path TO pg_catalog; "
                   "SET LOCAL statement_timeout TO '2500ms'; SET LOCAL lock_timeout TO '750ms'; "
                   "SET LOCAL synchronous_commit TO on");
}

void Transaction::commit()
{
    command(get(), "COMMIT");
}
} // namespace kinetik::backend
