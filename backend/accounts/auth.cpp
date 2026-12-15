#include "auth.hpp"
#include "nickname.hpp"

#include <db.hpp>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <array>
#include <stdexcept>

namespace kinetik::backend {
namespace {

using Salt = std::array<unsigned char, 16>;
using Digest = std::array<unsigned char, 32>;

[[noreturn]] void reject()
{
    throw std::invalid_argument{"Invalid account credentials"};
}

std::string hex(const auto& bytes)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(2 * bytes.size());
    for (const auto byte : bytes) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 15]);
    }
    return out;
}

void randomize(auto& bytes)
{
    if (RAND_priv_bytes(bytes.data(), bytes.size()) != 1) {
        throw std::runtime_error{"Account randomness unavailable"};
    }
}

std::string passwordHash(std::string_view password, const Salt& salt)
{
    Digest hash{};
    if (EVP_PBE_scrypt(password.data(), password.size(), salt.data(), salt.size(),
                       131072, 8, 1, 132ULL << 20, hash.data(), hash.size()) != 1) {
        throw std::runtime_error{"Account key derivation failed"};
    }
    return hex(hash);
}

std::string fingerprint(std::string_view token)
{
    if (token.size() != 64 || token.find_first_not_of("0123456789abcdef") != std::string_view::npos) reject();
    Digest hash{};
    if (!SHA256(reinterpret_cast<const unsigned char*>(token.data()), token.size(), hash.data())) {
        throw std::runtime_error{"Account token hashing failed"};
    }
    return hex(hash);
}

std::string issueSession(PGconn* db, const std::string& account)
{
    auto token = randomSecret();
    (void)query(db, "INSERT INTO economy.sessions (account_id, token_hash, expires_at) "
                    "VALUES ($1::uuid, decode($2,'hex'), clock_timestamp() + interval '30 minutes') "
                    "ON CONFLICT (account_id) DO UPDATE SET token_hash=EXCLUDED.token_hash, expires_at=EXCLUDED.expires_at "
                    "RETURNING account_id", {account, fingerprint(token)});
    return token;
}

} // namespace

std::string randomSecret()
{
    Digest secret{};
    randomize(secret);
    auto token = hex(secret);
    OPENSSL_cleanse(secret.data(), secret.size());
    return token;
}

std::string signUp(PGconn* db, std::string_view nickname, std::string_view password)
{
    if (!validNickname(nickname) || !validPassword(password)) reject();
    Salt salt{};
    randomize(salt);
    const auto hash = passwordHash(password, salt);
    const auto created = query(db, "INSERT INTO economy.accounts (nickname) VALUES ($1) "
                                   "ON CONFLICT (nickname) DO NOTHING RETURNING id", {std::string{nickname}});
    if (!PQntuples(created.get())) reject();
    const std::string account{PQgetvalue(created.get(), 0, 0)};
    (void)query(db, "INSERT INTO economy.credentials (account_id, salt, scrypt_hash) "
                    "VALUES ($1::uuid,decode($2,'hex'),decode($3,'hex')) RETURNING account_id", {account, hex(salt), hash});
    return issueSession(db, account);
}

std::string signIn(PGconn* db, std::string_view nickname, std::string_view password)
{
    if (!validNickname(nickname) || !validPassword(password)) reject();
    const auto row = query(db, "SELECT c.account_id, encode(c.salt,'hex'), encode(c.scrypt_hash,'hex') "
                               "FROM economy.credentials c JOIN economy.accounts a ON c.account_id=a.id "
                               "WHERE a.nickname=$1", {std::string{nickname}});
    // Unknown names still incur the full password derivation cost.
    Salt salt{};
    const bool found = PQntuples(row.get()) == 1;
    if (found) {
        std::size_t length{};
        if (OPENSSL_hexstr2buf_ex(salt.data(), salt.size(), &length, PQgetvalue(row.get(), 0, 1), 0) != 1 ||
            length != salt.size()) {
            throw std::runtime_error{"Invalid account salt"};
        }
    }
    const auto hash = passwordHash(password, salt);
    if (!found || PQgetlength(row.get(), 0, 2) != static_cast<int>(hash.size()) ||
        CRYPTO_memcmp(hash.data(), PQgetvalue(row.get(), 0, 2), hash.size()) != 0) reject();
    return issueSession(db, PQgetvalue(row.get(), 0, 0));
}

std::string authenticate(PGconn* db, std::string_view token)
{
    const auto session = query(db, "SELECT account_id FROM economy.sessions "
                                   "WHERE token_hash=decode($1,'hex') AND expires_at>clock_timestamp() FOR SHARE",
                               {fingerprint(token)});
    if (!PQntuples(session.get())) reject();
    return PQgetvalue(session.get(), 0, 0);
}

std::string signOut(PGconn* db, std::string_view token)
{
    const auto revoked = query(db, "DELETE FROM economy.sessions WHERE token_hash=decode($1,'hex') "
                                   "AND expires_at>clock_timestamp() RETURNING account_id",
                               {fingerprint(token)});
    if (!PQntuples(revoked.get())) reject();
    return PQgetvalue(revoked.get(), 0, 0);
}

} // namespace kinetik::backend
