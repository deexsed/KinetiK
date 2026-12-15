#include "auth.hpp"
#include "nickname.hpp"
#include <db.hpp>

#include <iostream>
#include <stdexcept>

namespace {

using namespace kinetik::backend;

void require(bool test, const char* message)
{
    if (!test) throw std::runtime_error{message};
}

void mustReject(auto attempt)
{
    try {
        attempt();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error{"Expected an authentication refusal"};
}

void checkPolicy()
{
    for (const auto* name : {"Заря 42", "山風", "नमस्ते", "Élodie", "Γαία", "عمر", "Авто", "AB", "A23456789012345678901234"}) {
        require(validNickname(name), "Rejected a valid Unicode name");
    }
    for (const auto* name : {"", "X", "1234", " Звезда", "Янтарь ", "A  B", "X\nY", "A234567890123456789012345",
                             "One:)", "Xx;)", "xD", "Танк:-D", "A<3", "Имя\U0001F642", "旗\U0001F1E8\U0001F1F3",
                             "A1\uFE0F\u20E3", "A1\u20E3", "A\u200DB", "A\u202EB", "a\u00ADz", "E\u0301lodie",
                             "A\xff", "A\xc0\xaf", "A\xed\xa0\x80", "A\xf4\x90\x80\x80", "A<script>", "A';--"}) {
        require(!validNickname(name), "Accepted a malformed or disallowed name");
    }
    require(!validNickname(std::string_view{"ABC\0DEF", 7}), "Accepted a NUL");
    require(!validNickname("山風山風山風山風山風山風山風山風山風山風山風"), "Accepted more than 64 bytes");
    require(validPassword(std::string(15, 'a')) && validPassword(std::string(128, 'a')) &&
            !validPassword(std::string(14, 'a')) && !validPassword(std::string(129, 'a')) &&
            !validPassword(std::string(20, ' ')) && !validPassword("короткий") &&
            !validPassword("valid UTF-8 password\xff") && !validPassword(std::string(15, '\0')),
            "Invalid password limits");
}

void checkDatabase()
{
    // Keep all records local to this transaction. Its destructor rolls back
    // even if a check fails, so the same test can run repeatedly.
    Transaction transaction;
    auto* db = transaction.get();
    constexpr std::string_view nickname{"Проверка 13"};
    constexpr std::string_view password{"Космический ветер 012345"};
    mustReject([&] { (void)signUp(db, "A\u202EB", password); });
    mustReject([&] { (void)signUp(db, nickname, "short"); });
    const auto first = signUp(db, nickname, password);
    const auto account = authenticate(db, first);
    require(account.size() == 36 && first.size() == 64, "Unexpected account or session format");
    {
        Transaction concurrent;
        mustReject([&] { (void)authenticate(concurrent.get(), first); });
        mustReject([&] { (void)signIn(concurrent.get(), nickname, password); });
    }
    const auto other = authenticate(db, signUp(db, "Вторая проверка 13", password));
    const auto distinct = query(db, "SELECT 1 FROM economy.credentials a, economy.credentials b "
                                    "WHERE a.account_id=$1 AND b.account_id=$2 AND a.salt<>b.salt "
                                    "AND a.scrypt_hash<>b.scrypt_hash", {account, other});
    require(PQntuples(distinct.get()) == 1, "Identical passwords reused a salt or derived key");
    mustReject([&] { (void)signUp(db, nickname, password); });
    mustReject([&] { (void)signIn(db, nickname, "incorrect password"); });
    mustReject([&] { (void)signIn(db, "Неизвестный 13", password); });
    mustReject([&] { (void)authenticate(db, first + "a"); });
    mustReject([&] { (void)authenticate(db, std::string(64, '0')); });
    mustReject([&] { (void)signOut(db, first.substr(0, 63)); });
    require(authenticate(db, first) == account, "Failure revoked a valid session");

    const auto second = signIn(db, nickname, password);
    require(first != second && authenticate(db, second) == account, "Login did not rotate the session");
    mustReject([&] { (void)authenticate(db, first); });
    require(signOut(db, second) == account, "Sign-out revoked the wrong session");
    mustReject([&] { (void)signOut(db, second); });
    mustReject([&] { (void)authenticate(db, second); });
    const auto third = signIn(db, nickname, password);
    const auto expiry = query(db, "UPDATE economy.sessions SET expires_at=clock_timestamp() "
                                  "WHERE account_id=$1 RETURNING account_id", {account});
    require(PQntuples(expiry.get()) == 1, "No active session to expire");
    mustReject([&] { (void)authenticate(db, third); });
    mustReject([&] { (void)signOut(db, third); });
}

} // namespace

int main(int argc, char** argv) try
{
    checkPolicy();
    if (argc == 2 && std::string_view{argv[1]} == "--database") checkDatabase();
    else if (argc != 1) throw std::invalid_argument{"Expected [--database]"};
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
