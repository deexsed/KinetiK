#include "result_queue.hpp"

#include <sqlite3.h>

#include <stdexcept>
#include <string>
#include <string_view>

namespace kinetik::server {
namespace {

constexpr char schema[] =
    "CREATE TABLE pending(seq INTEGER PRIMARY KEY,match_id TEXT NOT NULL UNIQUE,payload TEXT NOT NULL) STRICT";

[[noreturn]] void fail(int status)
{
    throw std::runtime_error{std::string{"Result queue: "} + sqlite3_errstr(status)};
}

void check(int status)
{
    if (status != SQLITE_OK) fail(status);
}

void execute(sqlite3* db, const char* sql)
{
    check(sqlite3_exec(db, sql, nullptr, nullptr, nullptr));
}

class Statement {
public:
    Statement(sqlite3* db, const char* sql)
    {
        sqlite3_stmt* raw{};
        check(sqlite3_prepare_v2(db, sql, -1, &raw, nullptr));
        statement_.reset(raw);
    }

    void bind(int index, const std::string& value)
    {
        check(sqlite3_bind_text64(statement_.get(), index, value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8));
    }

    bool row()
    {
        const auto result = sqlite3_step(statement_.get());
        if (result == SQLITE_ROW) return true;
        if (result == SQLITE_DONE) return false;
        fail(result);
    }

    std::string_view text(int column) const
    {
        const auto* data = sqlite3_column_text(statement_.get(), column);
        if (!data) throw std::runtime_error{"Missing result queue value"};
        return {reinterpret_cast<const char*>(data), static_cast<std::size_t>(sqlite3_column_bytes(statement_.get(), column))};
    }

private:
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement_{nullptr, sqlite3_finalize};
};

class WriteTransaction {
public:
    explicit WriteTransaction(sqlite3* db) : db_{db} { execute(db_, "BEGIN IMMEDIATE"); }
    WriteTransaction(const WriteTransaction&) = delete;
    WriteTransaction& operator=(const WriteTransaction&) = delete;
    ~WriteTransaction()
    {
        if (db_) sqlite3_exec(db_, "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void commit()
    {
        execute(db_, "COMMIT");
        db_ = nullptr;
    }

private:
    sqlite3* db_;
};

} // namespace

void ResultQueue::Close::operator()(sqlite3* db) const noexcept
{
    sqlite3_close_v2(db);
}

ResultQueue::ResultQueue(const std::filesystem::path& file, Access access)
{
    if (file.empty() || !file.has_filename()) throw std::invalid_argument{"Expected a result database file"};
    const auto path = std::filesystem::absolute(file).u8string();
    if (path.find(char8_t{}) != path.npos) throw std::invalid_argument{"Invalid result database path"};
    sqlite3* raw{};
    auto flags = access == Access::readOnly ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
    if (access == Access::readWrite) flags |= SQLITE_OPEN_CREATE;
    const auto status = sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()), &raw,
        flags | SQLITE_OPEN_NOFOLLOW, nullptr);
    db_.reset(raw);
    check(status);
    if (access != Access::readOnly && sqlite3_db_readonly(raw, "main") != 0) {
        throw std::runtime_error{"Result database is not writable"};
    }
    check(sqlite3_busy_timeout(raw, 3000));
    check(sqlite3_db_config(raw, SQLITE_DBCONFIG_DEFENSIVE, 1, nullptr));
    check(sqlite3_db_config(raw, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr));
    sqlite3_limit(raw, SQLITE_LIMIT_LENGTH, maxResultBytes + 256);
    std::optional<WriteTransaction> transaction;
    if (access != Access::readOnly) execute(raw, "PRAGMA synchronous=EXTRA");
    if (access == Access::readWrite) transaction.emplace(raw);
    Statement tables{raw, "SELECT sql FROM sqlite_schema WHERE sql IS NOT NULL"};
    if (!tables.row()) {
        if (!transaction) throw std::runtime_error{"Missing result queue schema"};
        execute(raw, schema);
    } else if (tables.text(0) != schema || tables.row()) {
        throw std::runtime_error{"Unexpected result queue schema"};
    }
    if (transaction) transaction->commit();
}

bool ResultQueue::enqueue(const MatchResult& result)
{
    const auto payload = encodeResult(result);
    const auto id = core::uuidString(result.matchId);
    WriteTransaction transaction{db_.get()};
    Statement insert{db_.get(), "INSERT INTO pending(match_id,payload) VALUES(?,?) ON CONFLICT(match_id) DO NOTHING"};
    insert.bind(1, id);
    insert.bind(2, payload);
    insert.row();
    const bool added = sqlite3_changes(db_.get()) == 1;
    if (!added) {
        Statement existing{db_.get(), "SELECT payload FROM pending WHERE match_id=?"};
        existing.bind(1, id);
        if (!existing.row() || existing.text(0) != payload) {
            throw std::runtime_error{"Conflicting result for the same match ID"};
        }
    }
    transaction.commit();
    return added;
}

std::optional<MatchResult> ResultQueue::next() const
{
    Statement oldest{db_.get(), "SELECT match_id,payload FROM pending ORDER BY seq LIMIT 1"};
    if (!oldest.row()) return std::nullopt;
    auto result = decodeResult(oldest.text(1));
    if (oldest.text(0) != core::uuidString(result.matchId)) {
        throw std::runtime_error{"Result queue identifier mismatch"};
    }
    return result;
}

bool ResultQueue::acknowledge(const MatchResult& result)
{
    Statement erase{db_.get(), "DELETE FROM pending WHERE match_id=? AND payload=?"};
    erase.bind(1, core::uuidString(result.matchId));
    erase.bind(2, encodeResult(result));
    erase.row();
    return sqlite3_changes(db_.get()) == 1;
}

core::Uuid newMatchId()
{
    core::Uuid id{};
    sqlite3_randomness(static_cast<int>(id.size()), id.data());
    id[6] = (id[6] & std::byte{0x0f}) | std::byte{0x40};
    id[8] = (id[8] & std::byte{0x3f}) | std::byte{0x80};
    return id;
}

} // namespace kinetik::server
