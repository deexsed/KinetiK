#pragma once

#include <libpq-fe.h>
#include <initializer_list>
#include <memory>
#include <string>

namespace kinetik::backend {
using QueryResult = std::unique_ptr<PGresult, decltype(&PQclear)>;

// Parameters are UTF-8 text. Reject embedded NUL instead of truncating.
// SELECT and RETURNING only. A storage error aborts the caller's transaction.
[[nodiscard]] QueryResult query(PGconn* db, const char* sql, std::initializer_list<std::string> params = {});

// One connection per request. Closing an uncommitted connection rolls it back.
class Transaction {
public:
    Transaction();
    [[nodiscard]] PGconn* get() const noexcept { return db_.get(); }
    void commit();
private:
    std::unique_ptr<PGconn, decltype(&PQfinish)> db_;
};
} // namespace kinetik::backend
