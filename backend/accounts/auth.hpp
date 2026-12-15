#pragma once

#include <libpq-fe.h>

#include <string>
#include <string_view>

namespace kinetik::backend {

// Fresh 256-bit secret as 64 lowercase hexadecimal digits. Never log the value.
[[nodiscard]] std::string randomSecret();

// All operations borrow a UTF-8 connection in the caller's READ COMMITTED
// transaction. Roll back on any exception. Invalid input or credentials throw
// std::invalid_argument, storage and cryptography failures std::runtime_error.
// Passwords and returned bearer tokens must not be logged.
[[nodiscard]] std::string signUp(PGconn* db, std::string_view nickname, std::string_view password);
[[nodiscard]] std::string signIn(PGconn* db, std::string_view nickname, std::string_view password);

// Returns the verified account UUID. The session is locked against revocation
// until the caller's transaction completes.
[[nodiscard]] std::string authenticate(PGconn* db, std::string_view token);

// Revoke directly without first holding authenticate's shared row lock.
// Returns the account UUID for revoking other grants in this transaction.
[[nodiscard]] std::string signOut(PGconn* db, std::string_view token);

} // namespace kinetik::backend
