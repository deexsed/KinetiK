#include "../https/client.hpp"

#include <kinetik/serialization/strict_json.hpp>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace {

using namespace std::string_view_literals;
constexpr std::array authenticated{"profile"sv, "buy"sv, "equip"sv, "unequip"sv,
                                   "consume"sv, "ticket"sv, "signout"sv, "join"sv, "poll"sv, "cancel"sv, "report"sv};
constexpr std::size_t maxRequest = 4096;
constexpr std::size_t maxResponse = 256 * 1024;
constexpr auto mediaType = "application/json";

class TokenFile {
public:
    explicit TokenFile(const char* path)
        : fd_{open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)}
    {
        if (fd_ < 0) throw std::runtime_error{"Cannot open token file"};
    }
    TokenFile(const TokenFile&) = delete;
    TokenFile& operator=(const TokenFile&) = delete;
    ~TokenFile() { close(fd_); }

    [[nodiscard]] std::string token() const
    {
        struct stat info{};
        if (fstat(fd_, &info) || !S_ISREG(info.st_mode) || info.st_uid != geteuid() ||
            (info.st_mode & (S_IRWXG | S_IRWXO)) || info.st_size < 64 || info.st_size > 66) {
            throw std::invalid_argument{"Expected a private token file owned by this user"};
        }
        std::array<char, 67> bytes;
        std::size_t size{};
        while (size < bytes.size()) {
            const auto n = read(fd_, bytes.data() + size, bytes.size() - size);
            if (n == -1 && errno == EINTR) continue;
            if (n < 0) throw std::runtime_error{"Cannot read token"};
            if (n == 0) break;
            size += static_cast<std::size_t>(n);
        }
        std::string result{bytes.data(), size};
        if (result.ends_with("\r\n")) result.resize(size - 2);
        else if (result.ends_with('\n')) result.pop_back();
        return result;
    }

private:
    int fd_;
};

void checkObject(std::string_view body)
{
    const auto doc = kinetik::serialization::detail::parseDocument(std::as_bytes(std::span{body}), "account");
    if (!doc.is_object()) throw std::invalid_argument{"Expected a JSON object"};
}

} // namespace

int main(int argc, char** argv) try
{
    using namespace kinetik::https;
    if (argc != 4 && argc != 5) {
        throw std::invalid_argument{"Usage: kinetik-account-client <https-origin> <ca.pem> <action> [token-file]"};
    }
    const std::string_view action{argv[3]};
    const bool needsToken = std::ranges::contains(authenticated, action);
    if ((!needsToken && action != "signup" && action != "signin") || needsToken != (argc == 5)) {
        throw std::invalid_argument{"Invalid action or token argument"};
    }

    const CurlRuntime runtime;
    const auto path = "/v1/" + std::string{action};
    Client client{argv[1], path.c_str(), argv[2], mediaType, maxResponse, ConnectTimeout::accounts};
    if (needsToken) client.bearer(TokenFile{argv[4]}.token());

    std::array<char, maxRequest + 1> bytes;
    std::cin.read(bytes.data(), bytes.size());
    const auto size = static_cast<std::size_t>(std::cin.gcount());
    if (std::cin.bad() || !std::cin.eof() || !size || size > maxRequest) {
        throw std::invalid_argument{"Expected 1..4096 bytes of JSON on stdin"};
    }
    const std::string_view request{bytes.data(), size};
    checkObject(request);
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + seconds{10};
    for (unsigned attempt = 0; ; ++attempt) {
        const auto& response = client.post(request, ceil<milliseconds>(deadline - steady_clock::now()));
        checkCurl(response.code);
        client.verifyType(mediaType);
        checkObject(response.content());
        // A heartbeat can conflict with a committing allocation. Only poll
        // can be replayed without issuing another ticket or changing state.
        if (action == "poll" && response.status == 503 && attempt < 4 &&
            steady_clock::now() + seconds{1} < deadline) {
            std::this_thread::sleep_for(seconds{1});
            continue;
        }
        // The caller owns stdout; a successful sign-in includes a session secret.
        std::cout << response.content() << std::flush;
        return std::cout && response.status == 200 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
