#include "result_queue.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using namespace kinetik;
using namespace kinetik::server;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

void rejects(auto&& operation, const char* message)
{
    try {
        operation();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error{message};
}

MatchResult finishedMatch()
{
    const auto config = game::MatchConfig::parse("10,2,1");
    game::TeamDeathmatch match{config, std::array<game::SeatId, 3>{1, 2, 3}};
    match.start();
    require(match.damage(1, 2, 40) && match.damage(3, 2, 100), "Could not record the first kill");
    std::uint64_t finishTick = 17;
    while (match.players().at(2).health == 0 && match.phase() == game::Phase::playing) {
        match.advance([](game::SeatId id) { return id == 2; });
        ++finishTick;
    }
    require(match.players().at(2).life == 1 && match.damage(1, 2, 100) &&
                match.phase() == game::Phase::finished,
            "Could not create a finished match with respawn and individual statistics");
    ++finishTick;
    return {core::Uuid{std::byte{1}}, core::Uuid{std::byte{2}}, serialization::Revision{std::byte{3}},
            finishTick, config, match.remaining(), match.scores(), match.players()};
}

bool sameResult(const MatchResult& actual, const MatchResult& expected)
{
    return actual.matchId == expected.matchId && actual.mapId == expected.mapId &&
        actual.revision == expected.revision && actual.finishTick == expected.finishTick &&
        actual.config.duration == expected.config.duration && actual.config.scoreLimit == expected.config.scoreLimit &&
        actual.config.respawnDelay == expected.config.respawnDelay &&
        actual.remaining == expected.remaining && actual.scores == expected.scores &&
        std::ranges::equal(actual.players, expected.players, [](const auto& a, const auto& b) {
            const auto& first = a.second;
            const auto& second = b.second;
            return a.first == b.first && first.team == second.team && first.health == second.health &&
                first.respawnIn == second.respawnIn && first.life == second.life && first.kills == second.kills &&
                first.damageDealt == second.damageDealt;
        });
}

void expectNext(const ResultQueue& queue, const MatchResult& expected, const char* message)
{
    const auto pending = queue.next();
    require(pending && sameResult(*pending, expected), message);
}

void checkCodec(const MatchResult& result)
{
    const auto encoded = encodeResult(result);
    require(!encoded.empty() && encoded.size() <= maxResultBytes, "Encoded result is outside protocol bounds");
    const auto decoded = decodeResult(encoded);
    require(sameResult(decoded, result), "Codec changed a match result");
    require(encodeResult(decoded) == encoded, "Re-encoding the same result changed the payload");

    for (const std::string_view invalid : {"", "{", "null", "[1,2]", "{\"finishTick\":0}", "[[[[[0]]]]]"}) {
        rejects([&] { static_cast<void>(decodeResult(invalid)); }, "Codec accepted malformed or incomplete input");
    }
    rejects([&] { static_cast<void>(decodeResult(encoded + "garbage")); }, "Codec accepted trailing bytes");
    rejects([&] { static_cast<void>(decodeResult(" " + encoded)); }, "Codec accepted noncanonical JSON");
    rejects([&] { static_cast<void>(decodeResult(encoded + '\0')); }, "Codec accepted an embedded NUL byte");
    auto invalidStats = result;
    ++invalidStats.players.begin()->second.damageDealt;
    rejects([&] { static_cast<void>(encodeResult(invalidStats)); }, "Codec accepted inconsistent damage totals");
    // Valid trailing JSON whitespace would otherwise be ignored by a parser.
    auto oversized = encoded;
    oversized.resize(maxResultBytes + 1, ' ');
    rejects([&] { static_cast<void>(decodeResult(oversized)); }, "Codec accepted an oversized payload");
}

void checkQueue(const fs::path& file, const MatchResult& first)
{
    rejects([&] { ResultQueue missing{file, ResultQueue::Access::readOnly}; },
            "Read-only inspection created a missing database");
    require(!fs::exists(file), "Failed inspection left a database behind");
    auto second = first;
    second.matchId = core::Uuid{std::byte{4}};
    --second.finishTick;
    auto conflict = first;
    ++conflict.finishTick;
    auto invalid = first;
    invalid.matchId = core::Uuid{std::byte{5}};
    invalid.remaining = invalid.config.duration + core::simulationStep;

    {
        ResultQueue writer{file};
        ResultQueue reader{file};
        require(!reader.next() && !reader.acknowledge(first), "Empty queue reported a pending or acknowledged result");
        require(writer.enqueue(first), "New result was not queued");
        expectNext(reader, first, "Open reader could not see the committed result");
        ResultQueue inspector{file, ResultQueue::Access::readOnly};
        expectNext(inspector, first, "Read-only inspection did not recover the committed result");
        rejects([&] { static_cast<void>(inspector.acknowledge(first)); }, "Read-only inspection deleted a result");
        rejects([&] { static_cast<void>(inspector.enqueue(second)); }, "Read-only inspection accepted a write");
        require(!reader.enqueue(first), "Identical retry inserted another result");
        rejects([&] { static_cast<void>(reader.enqueue(conflict)); }, "Conflicting match ID was accepted");
        rejects([&] { static_cast<void>(writer.enqueue(invalid)); }, "Queue accepted an invalid result");
        require(reader.enqueue(second), "Second distinct result was not queued");
        expectNext(writer, first, "Retry or second writer changed the oldest result");
        require(!reader.acknowledge(conflict), "Acknowledgement deleted a result with the same ID but different data");
        expectNext(reader, first, "Failed acknowledgement changed the pending result");
    }
    {
        ResultQueue reopened{file};
        expectNext(reopened, first, "Unacknowledged result was not available for retry after reopening");
        require(!reopened.enqueue(first), "Durable result was duplicated on retry");
        require(reopened.acknowledge(first) && !reopened.acknowledge(first),
                "Exact acknowledgement was missing or applied twice");
        expectNext(reopened, second, "Acknowledgement deleted a different result");
    }
    {
        ResultQueue reopened{file};
        expectNext(reopened, second, "Pending result was lost after reopening");
        require(reopened.acknowledge(second) && !reopened.next(), "Queue did not drain after the final acknowledgement");
    }
    ResultQueue drained{file};
    require(!drained.next() && !drained.acknowledge(second), "Acknowledged result reappeared after reopening");
}

void checkForeignFile(const fs::path& file, const MatchResult& result)
{
    constexpr std::string_view contents = "Existing file that is not an SQLite database\n";
    {
        std::ofstream output{file, std::ios::binary};
        output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
        output.close();
        require(static_cast<bool>(output), "Cannot write foreign-file fixture");
    }
    rejects([&] {
        ResultQueue queue{file};
        static_cast<void>(queue.enqueue(result));
    }, "Queue accepted an existing non-SQLite file");
    std::ifstream input{file, std::ios::binary};
    require(static_cast<bool>(input) &&
                std::string{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}} == contents,
            "Queue replaced or changed an existing non-SQLite file");
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) try
#else
int main(int argc, char** argv) try
#endif
{
    require(argc == 2, "Expected an isolated result queue test workspace");
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto workspace = fs::path{argv[1]} / fs::path{u8"Очередь результатов"} / std::to_string(stamp);
    require(fs::create_directories(workspace), "Cannot create an isolated result queue test directory");
    const auto result = finishedMatch();
    checkCodec(result);
    checkQueue(workspace / fs::path{u8"Результаты матча.sqlite"}, result);
    checkForeignFile(workspace / fs::path{u8"Чужой файл.sqlite"}, result);
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
