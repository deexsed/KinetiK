#include "results/store.hpp"
#include "public_api.hpp"
#include <result_contract.hpp>

#include <httplib.h>
#include <openssl/ssl.h>

#include <charconv>
#include <array>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <syncstream>
#include <stdexcept>
#include <string_view>

namespace {

using namespace kinetik;
int checkRequest(const httplib::Request& request)
{
    if (!request.ssl || !SSL_get0_peer_certificate(request.ssl) || SSL_get_verify_result(request.ssl) != X509_V_OK) {
        return 403;
    }
    if (request.target != results::endpoint || request.method != "POST") return 404;
    if (request.get_header_value_count("Content-Type") != 1 || request.get_header_value("Content-Type") != results::mediaType ||
        request.has_header("Content-Encoding") || request.has_header("Transfer-Encoding")) return 415;
    if (request.get_header_value_count("Content-Length") != 1) return 411;
    const auto size = request.get_header_value("Content-Length");
    std::size_t length{};
    const auto end = size.data() + size.size();
    const auto [next, error] = std::from_chars(size.data(), end, length);
    if (error != std::errc{} || next != end || !length) return 400;
    return length > results::maxPayloadBytes ? 413 : 0;
}

void receiveResult(const httplib::Request& request, httplib::Response& response)
{
    try {
        const auto result = results::parseResult(request.body);
        if (backend::saveResult(result, request.body) == backend::SaveResult::conflict) {
            constexpr char digits[] = "0123456789abcdef";
            std::osyncstream log{std::cerr};
            log << "Match result conflict id=";
            for (const unsigned char byte : result.match_id()) log << digits[byte >> 4] << digits[byte & 15];
            log << '\n';
            response.status = 409;
            return;
        }
        response.set_content(results::makeReceipt(result.match_id(), request.body), results::mediaType);
        response.status = 200;
    } catch (const std::invalid_argument&) {
        response.status = 400;
    } catch (const std::exception&) {
        // Do not expose database diagnostics or echo untrusted fields.
        std::cerr << "Match result storage or receipt failure\n";
        response.status = 503;
    }
}

} // namespace

int main(int argc, char** argv) try
{
    if (argc == 2) {
        const std::string_view mode{argv[1]};
        const auto operation = mode == "--prepare" ? backend::prepareMatch :
            mode == "--allocate" ? backend::allocateMatch : mode == "--instance" ? backend::updateInstance : nullptr;
        if (!operation) throw std::invalid_argument{"Unknown backend operation"};
        std::array<char, 81921> buffer{};
        std::cin.read(buffer.data(),buffer.size());
        if (!std::cin.eof() || std::cin.bad()) throw std::invalid_argument{"Invalid match input size"};
        try {
            std::cout << operation({buffer.data(),static_cast<std::size_t>(std::cin.gcount())}) << std::endl;
            return std::cout ? EXIT_SUCCESS : EXIT_FAILURE;
        } catch (const std::exception&) {
            throw std::runtime_error{"Could not authorize match"};
        }
    }
    if (argc != 6) {
        throw std::invalid_argument{"Usage: kinetik-game-backend <bind-address> <port> <client-ca.pem> <server.pem> <server.key>"};
    }
    const std::string_view number{argv[2]};
    unsigned short port{};
    const auto end = number.data() + number.size();
    const auto [next, error] = std::from_chars(number.data(), end, port);
    if (!*argv[1] || error != std::errc{} || next != end || !port) throw std::invalid_argument{"Invalid bind address or port"};
    std::signal(SIGPIPE, SIG_IGN);
    if (std::string_view{argv[3]} == "--accounts") return backend::serveAccounts(argv[1],port,argv[4],argv[5]);
    httplib::SSLServer service{argv[4], argv[5], argv[3]};
    auto* context = service.ssl_context();
    // OpenSSL requires a session context to resume mutually authenticated TLS.
    constexpr unsigned char sessionContext[] = "kinetik-results-v1";
    if (!service.is_valid() || !context || !SSL_CTX_check_private_key(context) ||
        !SSL_CTX_set_session_id_context(context, sessionContext, sizeof(sessionContext) - 1) ||
        !SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION)) {
        throw std::runtime_error{"Cannot configure backend TLS"};
    }
    SSL_CTX_set_verify(context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, nullptr);
    service.new_task_queue = [] { return new httplib::ThreadPool(4, 32); };
    service.set_read_timeout(3).set_write_timeout(3).set_keep_alive_max_count(1);
    service.set_payload_max_length(results::maxPayloadBytes);
    service.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        const int rejection = checkRequest(req);
        if (!rejection) return httplib::Server::HandlerResponse::Unhandled;
        res.status = rejection;
        return httplib::Server::HandlerResponse::Handled;
    });
    service.Post(results::endpoint, receiveResult);
    if (!service.bind_to_port(argv[1], port)) throw std::runtime_error{"Cannot bind backend HTTPS listener"};
    std::cout << "listening_https=" << port << std::endl;
    return service.listen_after_bind() ? EXIT_SUCCESS : EXIT_FAILURE;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
