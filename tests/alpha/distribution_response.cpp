#include "response.hpp"

#include <algorithm>
#include <chrono>
#include <iostream>

using namespace kinetik::distribution;

int wmain(int argc, wchar_t** argv) try
{
    if (argc != 2) return 1;
    const auto root = fs::path{argv[1]} / (L"Докачка объекта " +
        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(fs::create_directories(root), "Cannot create test directory");
    const auto path = root / "partial";
    const auto transfer = [&](unsigned status, std::wstring_view range, std::uint64_t offset, std::string_view data) {
        const auto start = responseOffset(status, range, offset, 8);
        return writeObject(path, 8, start, [&](std::span<char> block) {
            const auto count = std::min<std::size_t>(2, data.size());
            std::copy_n(data.begin(), count, block.begin());
            data.remove_prefix(count);
            return count;
        });
    };
    const auto reject = [&](unsigned status, std::wstring_view range, std::uint64_t offset, std::string_view data) {
        try {
            transfer(status, range, offset, data);
        } catch (const std::runtime_error&) {
            return;
        }
        throw std::runtime_error{"Invalid transfer accepted"};
    };
    reject(200, {}, 0, "ab");
    require(readSmall(path, 8) == "ab", "Initial prefix lost");
    reject(206, L"bytes 2-7/8", 2, "cde");
    require(readSmall(path, 8) == "abcde", "Short range lost progress");
    reject(206, L"bytes 4-7/8", 5, "efgh");
    reject(206, L"bytes 5-7/9", 5, "fgh");
    reject(206, L"bytes 0-7/8", 0, "abcdefgh");
    reject(416, {}, 5, {});
    require(readSmall(path, 8) == "abcde", "Rejected response changed prefix");
    require(transfer(206, L"bytes 5-7/8", 5, "fgh") && readSmall(path, 8) == "abcdefgh", "Resume failed");
    reject(200, {}, 0, "bad");
    require(!transfer(200, {}, 3, "12345678") && readSmall(path, 8) == "12345678", "Full response counted as resume");
    reject(200, {}, 0, "123456789");
    fs::remove(path);
    fs::remove(root);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
