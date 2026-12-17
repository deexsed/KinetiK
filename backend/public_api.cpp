#include "public_api.hpp"

#include "accounts/auth.hpp"
#include "db.hpp"
#include <lineup/validate.hpp>
#include <session_limits.hpp>

#include <kinetik/serialization/strict_json.hpp>
#include <httplib.h>
#include <openssl/ssl.h>

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <unordered_map>

namespace kinetik::backend {
namespace {
using serialization::detail::Json;
using namespace std::string_view_literals;

Json document(std::string_view body)
{
    try {
        return serialization::detail::parseDocument(std::as_bytes(std::span{body}), "account request");
    } catch (const std::runtime_error&) {
        throw std::invalid_argument{"Invalid JSON"};
    }
}

void fields(const Json& body, std::initializer_list<std::string_view> keys)
{
    try {
        serialization::detail::requireFields(body, keys, "request");
    } catch (const std::runtime_error&) {
        throw std::invalid_argument{"Unexpected fields"};
    }
}

const std::string& value(const Json& body, const char* field)
{
    const auto& text = body.at(field).get_ref<const std::string&>();
    if (text.empty() || text.size() > 512 || text.contains('\0')) throw std::invalid_argument{"Invalid field"};
    return text;
}

const std::string& uuid(const Json& body, const char* field)
{
    const auto& id = value(body, field);
    if (id.size() != 36) throw std::invalid_argument{"Invalid UUID"};
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? id[i] != '-' : !"0123456789abcdef"sv.contains(id[i])) throw std::invalid_argument{"Invalid UUID"};
    }
    return id;
}

std::string single(const QueryResult& result)
{
    if (PQntuples(result.get()) != 1 || PQgetisnull(result.get(), 0, 0)) {
        throw std::invalid_argument{"Unavailable record"};
    }
    return PQgetvalue(result.get(), 0, 0);
}

struct Pool {
    std::string map, revision, protocol;
};

Pool pool(const Json& data)
{
    const auto& map = value(data, "map");
    const auto& revision = value(data, "revision");
    const auto& protocol = data.at("protocol");
    if (map.size() > 48 || map.front() < 'a' || map.front() > 'z' ||
        map.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos ||
        revision.size() != 64 || revision.find_first_not_of("0123456789abcdef") != std::string::npos ||
        !protocol.is_number_unsigned() || protocol != kinetik::contracts::protocolVersion) {
        throw std::invalid_argument{"Unsupported matchmaking pool"};
    }
    return {map,revision,protocol.dump()};
}

struct ActiveAssignment {};

std::string issueTicket(PGconn* db, const std::string& account, const Json& body)
{
    if (body.empty()) fields(body, {});
    else fields(body, {"map","revision","protocol"});
    const auto hex = randomSecret();
    const auto id = single(query(db,
        "INSERT INTO economy.tickets(account_id,secret) VALUES($1,decode($2,'hex')) "
        "ON CONFLICT(account_id) DO UPDATE SET secret=excluded.secret,ticket_id=excluded.ticket_id,"
        "expires_at=excluded.expires_at,arena=NULL,revision=NULL,protocol=NULL,queued_at=NULL,heartbeat=NULL "
        "RETURNING ticket_id", {account, hex}));
    if (PQntuples(query(db,"SELECT 1 FROM economy.assignments JOIN economy.instances USING(match_id) "
                           "WHERE account_id=$1 AND expires_at>clock_timestamp()",{account}).get())) {
        throw ActiveAssignment{};
    }
    if (!body.empty()) {
        const auto group = pool(body);
        (void)query(db, "UPDATE economy.tickets SET arena=$2, revision=$3, protocol=$4, "
                        "queued_at=now(),heartbeat=now() WHERE ticket_id=$1 RETURNING ticket_id",
                    {id, group.map, group.revision, group.protocol});
    }
    return Json{{"ticketId",id},{"secret",hex}}.dump();
}

std::string dispatch(PGconn* db, const httplib::Request& req, const Json& body)
{
    const auto& path = req.path;
    if (path == "/v1/signup" || path == "/v1/signin") {
        fields(body, {"nickname", "password"});
        const auto login = path == "/v1/signup" ? signUp : signIn;
        auto token = login(db, value(body, "nickname"), value(body, "password"));
        if (path == "/v1/signin") {
            (void)query(db,"DELETE FROM economy.tickets WHERE account_id=$1 RETURNING account_id",
                        {authenticate(db,token)});
        }
        return Json{{"token", token}}.dump();
    }
    const auto header = req.get_header_value("Authorization");
    if (req.get_header_value_count("Authorization") != 1 || !header.starts_with("Bearer ")) {
        throw std::invalid_argument{"Missing session"};
    }
    const auto token = std::string_view{header}.substr(7);
    if (path == "/v1/signout") {
        fields(body, {});
        const auto account = signOut(db, token);
        (void)query(db,"DELETE FROM economy.tickets WHERE account_id=$1 RETURNING account_id",{account});
        return R"({"ok":true})";
    }
    const auto account = authenticate(db, token);
    if (path == "/v1/profile") {
        fields(body, {});
        return single(query(db, "SELECT economy.profile($1)", {account}));
    }
    if (path == "/v1/ticket" || path == "/v1/join") {
        if (path == "/v1/ticket") fields(body, {});
        else fields(body, {"map","revision","protocol"});
        return issueTicket(db, account, body);
    }
    if (path == "/v1/poll" || path == "/v1/cancel") {
        fields(body, {"ticketId"});
        const auto& id = uuid(body,"ticketId");
        if (path == "/v1/poll") return single(query(db,"SELECT economy.poll($1,$2)",{account,id}));
        const auto removed = query(db,"DELETE FROM economy.tickets WHERE account_id=$1 AND ticket_id=$2 "
                                      "RETURNING ticket_id",{account,id});
        return Json{{"ok",PQntuples(removed.get()) == 1}}.dump();
    }
    if (path == "/v1/report") {
        const auto& kind = value(body,"kind");
        if (kind == "crash") fields(body, {"matchId","kind","frames","p95Us","code","seat"});
        else fields(body, {"matchId","kind","frames","p95Us","code"});
        if (kind != "frames" && kind != "crash" && kind != "disconnect") throw std::invalid_argument{"Report type"};
        const auto number = [&](const char* field, std::uint64_t limit) {
            const auto& n = body.at(field);
            if (!n.is_number_unsigned() || n.get<std::uint64_t>() > limit) throw std::invalid_argument{"Report limit"};
            return n.get<std::uint64_t>();
        };
        const auto frames = number("frames",10000000);
        const auto p95 = number("p95Us",60000000);
        const auto code = number("code",4294967295);
        const auto seat = kind == "crash" ? number("seat",contracts::maxSeatId) : 0;
        if ((kind == "crash" && (!seat || frames != 0)) || (frames == 0 && p95 != 0) || (kind != "crash" && code != 0))
            throw std::invalid_argument{"Inconsistent report"};
        return single(query(db,
            "WITH seat AS (SELECT account_id,match_id FROM economy.match_seats WHERE account_id=$1 AND match_id=$2 "
            "AND ($3 <> 'crash' OR seat=$7::integer)), "
            "saved AS (INSERT INTO economy.client_reports(account_id,match_id,kind,frames,p95_us,code) "
            "SELECT account_id,match_id,$3,$4,$5,$6 FROM seat ON CONFLICT DO NOTHING RETURNING 1) "
            "SELECT json_build_object('accepted',EXISTS(SELECT FROM saved),'acknowledged',EXISTS(SELECT FROM seat))",
            {account,uuid(body,"matchId"),kind,std::to_string(frames),std::to_string(p95),std::to_string(code),
             std::to_string(seat)}));
    }
    if (path == "/v1/buy" || path == "/v1/consume") {
        const bool buy = path == "/v1/buy";
        const char* field = buy ? "offer" : "item";
        fields(body, {field,"key"});
        return single(query(db, buy ? "SELECT economy.buy($1,$2,$3)" : "SELECT economy.consume($1,$2,$3)",
                            {account,value(body,field),uuid(body,"key")}));
    }
    const bool equip = path == "/v1/equip";
    const char* field = equip ? "item" : "slot";
    fields(body, {field,"drive","key"});
    return single(query(db, equip ? "SELECT economy.equip($1,$2,$3,$4)" : "SELECT economy.unequip($1,$2,$3,$4)",
                        {account,value(body,field),value(body,"drive"),uuid(body,"key")}));
}

// Fixed per-address windows bound both the expensive password path and
// ordinary requests. Unknown addresses fail closed when the table is full.
class RateLimit {
    using Clock = std::chrono::steady_clock;
    struct Counts { Clock::time_point expires; unsigned requests{}, passwords{}; };
    std::mutex mutex_;
    std::unordered_map<std::string, Counts> counts_;
public:
    bool allow(const httplib::Request& request)
    {
        const std::lock_guard lock{mutex_};
        const auto now = Clock::now();
        auto it = counts_.find(request.remote_addr);
        if (it == counts_.end()) {
            if (counts_.size() >= 4096) {
                std::erase_if(counts_, [now](const auto& entry) { return entry.second.expires <= now; });
                if (counts_.size() >= 4096) return false;
            }
            it = counts_.try_emplace(request.remote_addr).first;
        }
        auto& c = it->second;
        if (c.expires <= now) c = Counts{now + std::chrono::minutes{1}};
        if (c.requests >= 180) return false;
        ++c.requests;
        if (request.path != "/v1/signup" && request.path != "/v1/signin") return true;
        return ++c.passwords <= 12;
    }
};

void handle(const httplib::Request& req, httplib::Response& res)
{
    try {
        const auto body = document(req.body);
        Transaction db;
        auto response = dispatch(db.get(),req,body);
        if (response.size() > 256 * 1024) throw std::runtime_error{"Response exceeds limit"};
        db.commit();
        res.set_content(std::move(response),"application/json");
        res.status = 200;
    } catch (const ActiveAssignment&) {
        res.status = 409;
    } catch (const Json::exception&) {
        res.status = 400;
    } catch (const std::invalid_argument&) {
        res.status = 400;
    } catch (const std::exception&) {
        res.status = 503;
    }
}
} // namespace

int serveAccounts(const char* address, unsigned short port, const char* certificate, const char* key)
{
    RateLimit limit;
    httplib::SSLServer service{certificate,key};
    if (!service.is_valid() || !SSL_CTX_check_private_key(service.ssl_context()) ||
        !SSL_CTX_set_min_proto_version(service.ssl_context(), TLS1_2_VERSION)) {
        throw std::runtime_error{"Cannot configure accounts TLS"};
    }
    service.new_task_queue = [] { return new httplib::ThreadPool(4,32); };
    service.set_read_timeout(3).set_write_timeout(3).set_keep_alive_max_count(1);
    service.set_payload_max_length(4096);
    service.set_pre_routing_handler([&](const httplib::Request& req, httplib::Response& res) {
        res.set_header("Cache-Control","no-store");
        if (req.method != "POST" || req.target != req.path) res.status = 404;
        else if (req.get_header_value_count("Content-Type") != 1 ||
                 req.get_header_value("Content-Type") != "application/json" ||
                 req.has_header("Content-Encoding") || req.has_header("Transfer-Encoding")) res.status = 415;
        else if (req.get_header_value_count("Content-Length") != 1) res.status = 411;
        else if (!limit.allow(req)) res.status = 429;
        else return httplib::Server::HandlerResponse::Unhandled;
        return httplib::Server::HandlerResponse::Handled;
    });
    service.set_error_handler([](const httplib::Request&, httplib::Response& res) {
        res.set_content(R"({"ok":false})", "application/json");
    });
    service.Post("/v1/(signup|signin|profile|buy|equip|unequip|consume|ticket|signout|join|poll|cancel|report)",handle);
    if (!service.bind_to_port(address,port)) throw std::runtime_error{"Cannot bind account service"};
    std::cout << "listening_accounts=" << port << std::endl;
    return service.listen_after_bind() ? EXIT_SUCCESS : EXIT_FAILURE;
}

namespace {
Json authorize(Transaction& db, Json& lineup, const Json& players, bool queued)
{
    auto& vehicles = lineup.at("vehicles");
    (void)contracts::validateLineup(lineup);
    if (!players.is_array() || vehicles.size() != players.size()) throw std::invalid_argument{"Invalid roster"};
    const auto id = single(query(db.get(), "SELECT gen_random_uuid()"));
    Json admissions = Json::array();
    for (auto& vehicle : vehicles) {
        const auto& entity = uuid(vehicle,"entity");
        const auto participant = std::ranges::find_if(players, [&](const auto& p) {
            return uuid(p,"entity")==entity;
        });
        if (participant == players.end()) throw std::invalid_argument{"Missing ticket"};
        fields(*participant, {"entity","seat","ticketId"});
        const auto& seat = participant->at("seat");
        if (!seat.is_number_unsigned() || seat == 0 || seat > contracts::maxSeatId) throw std::invalid_argument{"Invalid seat"};
        const auto ticket = query(db.get(),
            "DELETE FROM economy.tickets WHERE ticket_id=$1 AND expires_at>clock_timestamp() "
            "AND (arena IS NOT NULL)=$2 RETURNING account_id,encode(secret,'hex')",
            {uuid(*participant,"ticketId"),queued ? "true" : "false"});
        const auto account = single(ticket);
        (void)query(db.get(),"INSERT INTO economy.match_seats(match_id,seat,account_id) VALUES($1,$2,$3) RETURNING seat",
                    {id,seat.dump(),account});
        const auto skin = single(query(db.get(),"SELECT economy.loadout($1,$2)",{account,value(vehicle,"drive")}));
        // Authored skins are previews. Only owned selections override the free finish.
        vehicle.at("skin") = {{"paint","#A1ACB3"},{"trail","none"}};
        vehicle.at("skin").update(Json::parse(skin));
        admissions.push_back({{"seat",seat},{"entity",entity},{"secret",PQgetvalue(ticket.get(),0,1)}});
    }
    (void)contracts::validateLineup(lineup);
    return {{"lineup",lineup},{"admission",{{"matchId",id},{"players",admissions}}}};
}
} // namespace

std::string prepareMatch(std::string_view input)
{
    auto body = document(input);
    fields(body, {"lineup","players"});
    Transaction db;
    auto result = authorize(db,body.at("lineup"),body.at("players"),false).dump();
    db.commit();
    return result;
}

std::string allocateMatch(std::string_view input)
{
    auto config = document(input);
    fields(config, {"endpoint","map","revision","protocol","lineup"});
    const auto group = pool(config);
    auto& lineup = config.at("lineup");
    (void)contracts::validateLineup(lineup);
    const auto& vehicles = lineup.at("vehicles");
    const auto& endpoint = value(config,"endpoint");
    Transaction db;
    (void)query(db.get(),"DELETE FROM economy.instances WHERE expires_at<=clock_timestamp() RETURNING 1");
    // One launcher selects a pool at a time. Heartbeats and cancellation
    // can still lock individual tickets, so skip those until the next poll.
    if (single(query(db.get(),
            "SELECT pg_try_advisory_xact_lock(hashtextextended($1 || ':' || $2 || ':' || $3,0))",
            {group.map,group.revision,group.protocol})) != "t") {
        db.commit();
        return R"({"state":"waiting"})";
    }
    const auto rows = query(db.get(),
        "SELECT ticket_id FROM economy.tickets WHERE arena=$1 AND revision=$2 AND protocol=$3 "
        "AND expires_at>now()+interval '5 seconds' AND heartbeat>now()-interval '15 seconds' "
        "AND NOT EXISTS (SELECT 1 FROM economy.instances WHERE endpoint=$5) "
        "ORDER BY queued_at,ticket_id LIMIT $4 FOR UPDATE SKIP LOCKED",
        {group.map,group.revision,group.protocol,std::to_string(vehicles.size()),endpoint});
    if (static_cast<std::size_t>(PQntuples(rows.get())) != vehicles.size()) {
        db.commit();
        return R"({"state":"waiting"})";
    }
    Json players = Json::array();
    for (int i=0; i<PQntuples(rows.get()); ++i) {
        players.push_back({{"seat",static_cast<unsigned>(i+1)},{"entity",vehicles[i].at("entity")},
                           {"ticketId",PQgetvalue(rows.get(),i,0)}});
    }
    auto allocation = authorize(db,lineup,players,true);
    const auto& id = value(allocation.at("admission"),"matchId");
    const auto instance = query(db.get(),
        "INSERT INTO economy.instances(match_id,endpoint,arena,revision,protocol,lineup) "
        "VALUES($1,$2,$3,$4,$5,$6) ON CONFLICT(endpoint) DO NOTHING RETURNING 1",
        {id,endpoint,group.map,group.revision,group.protocol,lineup.dump()});
    if (!PQntuples(instance.get())) {
        // A different pool claimed this endpoint concurrently. Roll back seats and tickets.
        return R"({"state":"waiting"})";
    }
    for (const auto& player : players) {
        (void)single(query(db.get(),"INSERT INTO economy.assignments(account_id,match_id,ticket_id) "
                                   "SELECT account_id,match_id,$3 FROM economy.match_seats "
                                   "WHERE match_id=$1 AND seat=$2 RETURNING account_id",
                           {id,player.at("seat").dump(),value(player,"ticketId")}));
    }
    auto output = allocation.dump();
    db.commit();
    return output;
}

std::string updateInstance(std::string_view input)
{
    const auto body = document(input);
    fields(body, {"matchId","state"});
    const auto& id = uuid(body,"matchId");
    const auto& state = value(body,"state");
    Transaction db;
    if (state == "ready") {
        (void)single(query(db.get(), "UPDATE economy.instances SET ready=true,expires_at=now()+interval '60 seconds' "
                                    "WHERE match_id=$1 AND expires_at>now() RETURNING 1",{id}));
    } else if (state == "closed") {
        (void)query(db.get(),"DELETE FROM economy.instances WHERE match_id=$1 RETURNING 1",{id});
    } else throw std::invalid_argument{"Unknown instance state"};
    db.commit();
    return R"({"ok":true})";
}
} // namespace kinetik::backend
