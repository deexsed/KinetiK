#include "result_contract.hpp"

#include <google/protobuf/unknown_field_set.h>

#include <charconv>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace kinetik::results;
using namespace std::string_view_literals;

void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error{message};
    }
}

std::string bytesFromHex(std::string_view hex)
{
    require(hex.size() % 2 == 0, "Odd hex fixture length");
    std::string bytes;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        unsigned byte{};
        const auto* end = hex.data() + i + 2;
        const auto [parsed, error] = std::from_chars(hex.data() + i, end, byte, 16);
        require(parsed == end && error == std::errc{}, "Invalid hex fixture");
        bytes.push_back(static_cast<char>(byte));
    }
    return bytes;
}

std::string canonicalFixture()
{
    return bytesFromHex(
        "0a1001000000000000000000000000000000" // Match UUID
        "121002000000000000000000000000000000" // Map UUID
        "1a200300000000000000000000000000000000000000000000000000000000000000"
        "20642a0608781001183c30773a020100" // Tick, configuration, remaining time and scores
        "42080801186430014064" // Winning participant
        "420808021001283c3801" // Destroyed participant
        "4801500058016001"); // Mode, explicit winner zero, end reason and version
}

std::string serialize(const v1::MatchResult& match)
{
    std::string wire;
    require(match.SerializeToString(&wire), "Could not serialize test result");
    return wire;
}

void reject(std::string_view wire, std::string_view expectedDiagnostic = {})
{
    try {
        static_cast<void>(parseResult(wire));
    } catch (const std::invalid_argument& error) {
        require(std::string_view{error.what()}.contains(expectedDiagnostic), "Unexpected result rejection diagnostic");
        return;
    }
    throw std::runtime_error{"Accepted invalid match result"};
}

void roundtripAndReceipt(const std::string& wire)
{
    const auto match = parseResult(wire);
    require(serialize(match) == wire && match.schema_version() == 1 && match.mode() == v1::MODE_TEAM_DEATHMATCH &&
                match.finish_tick() == 100 && match.config().duration_ticks() == 120 && match.remaining_ticks() == 119 &&
                match.scores(0) == 1 && match.scores(1) == 0 && match.has_winner() && match.winner() == 0 &&
                match.end_reason() == v1::END_REASON_SCORE_LIMIT,
            "Canonical result changed header, clock, scores or outcome");
    const auto& winner = match.participants(0);
    const auto& loser = match.participants(1);
    require(winner.seat() == 1 && winner.team() == 0 && winner.health() == 100 && winner.kills() == 1 &&
                winner.damage_dealt() == 100 && loser.seat() == 2 && loser.team() == 1 && loser.health() == 0 &&
                loser.deaths() == 1 && loser.respawn_ticks() == 60,
            "Canonical result changed participant fields");

    const auto digest = bytesFromHex("b00c1ef47a98da64dc8da08553650f10b8fc31f4680cd7221526a8676c1233eb");
    const auto receiptBytes = makeReceipt(match.match_id(), wire);
    require(receiptBytes.size() <= maxReceiptBytes &&
                receiptBytes == "\x0a\x10" + match.match_id() + "\x12\x20" + digest,
            "Receipt bytes or SHA-256 digest differ from the fixture");
    v1::Receipt receipt;
    require(receipt.ParseFromString(receiptBytes) && receipt.match_id() == match.match_id() &&
                receipt.payload_sha256() == digest,
            "Receipt did not bind the result bytes to the match UUID");

    auto draw = match;
    draw.set_finish_tick(120);
    draw.set_remaining_ticks(0);
    draw.set_scores(0, 0);
    draw.clear_winner();
    draw.set_end_reason(v1::END_REASON_TIME_LIMIT);
    draw.mutable_participants(0)->set_kills(0);
    draw.mutable_participants(0)->set_damage_dealt(0);
    draw.mutable_participants(1)->set_health(100);
    draw.mutable_participants(1)->set_deaths(0);
    draw.mutable_participants(1)->set_respawn_ticks(0);
    const auto drawBytes = serialize(draw);
    const auto parsedDraw = parseResult(drawBytes);
    require(serialize(parsedDraw) == drawBytes && !parsedDraw.has_winner(),
            "Time-limit draw changed or acquired a winner");
}

void invalidStates(const std::string& wire)
{
    const auto valid = parseResult(wire);
    const auto rejectChange = [&](const auto& edit) {
        auto match = valid;
        edit(match);
        reject(serialize(match));
    };
    rejectChange([](auto& match) { match.set_match_id(std::string(16, '\0')); });
    rejectChange([](auto& match) { match.set_revision("invalid"); });
    rejectChange([](auto& match) { match.set_schema_version(2); });
    rejectChange([](auto& match) { match.set_winner(1); });
    rejectChange([](auto& match) { match.clear_winner(); });
    rejectChange([](auto& match) { match.set_end_reason(v1::END_REASON_TIME_LIMIT); });
    rejectChange([](auto& match) { match.set_scores(1, 1); });
    rejectChange([](auto& match) { match.mutable_config()->set_respawn_delay_ticks(59); });
    rejectChange([](auto& match) { match.mutable_participants()->SwapElements(0, 1); });
    rejectChange([](auto& match) { match.mutable_participants(0)->set_seat(2); });
    rejectChange([](auto& match) { match.mutable_participants(1)->set_deaths(0); });
    rejectChange([](auto& match) { match.mutable_participants(1)->set_respawn_ticks(0); });
    rejectChange([](auto& match) { match.mutable_participants(0)->set_kills(0); });
    rejectChange([](auto& match) { match.mutable_participants(0)->set_damage_dealt(99); });
    rejectChange([](auto& match) {
        auto& player = *match.mutable_participants(1);
        player.set_health(100);
        player.set_deaths(0);
        player.set_respawn_ticks(0);
    }); // Both participants are internally valid but their deaths do not add up to the score.
}

void malformed(const std::string& wire)
{
    for (std::size_t size = 0; size < wire.size(); ++size) {
        reject(std::string_view{wire}.substr(0, size));
    }
    reject(wire + '\0');
    reject(std::string(maxPayloadBytes + 1, '\0'), "payload size");

    auto duplicate = wire;
    duplicate.insert(duplicate.size() - 4, "\x50\0"sv);
    reject(duplicate, "Noncanonical");
    auto overlongVarint = wire;
    overlongVarint.replace(overlongVarint.size() - 1, 1, "\x81\0"sv);
    reject(overlongVarint, "Noncanonical");

    reject(wire + "\x68\x01", "Invalid result identity");
    auto match = parseResult(wire);
    auto& config = *match.mutable_config();
    config.GetReflection()->MutableUnknownFields(&config)->AddVarint(4, 1);
    reject(serialize(match), "Invalid final clock");
    match = parseResult(wire);
    auto& player = *match.mutable_participants(0);
    player.GetReflection()->MutableUnknownFields(&player)->AddVarint(9, 1);
    reject(serialize(match), "Invalid participant");

    // Unknown groups are legal Protobuf encodings. Nest twelve of them to exercise the parser's recursion limit.
    reject(wire + std::string(12, '\x6b') + std::string(12, '\x6c'), "Malformed match result payload");
}

} // namespace

int main() try
{
    const auto wire = canonicalFixture();
    roundtripAndReceipt(wire);
    invalidStates(wire);
    malformed(wire);
    std::cout << "Result contract checks passed\n";
    return EXIT_SUCCESS;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
