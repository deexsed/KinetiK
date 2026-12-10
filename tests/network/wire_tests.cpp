#include "wire.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace {

using namespace kinetik::network_test;

void require(bool condition, std::string_view text)
{
    if (!condition) {
        throw std::runtime_error(std::string{text});
    }
}

[[nodiscard]] std::span<const std::byte> payload(const Datagram& packet)
{
    return {packet.bytes.data(), packet.size};
}

void checkInputBytes()
{
    const Input expected{4, 2, {1.0F, -0.5F}};
    const auto wire = encode(expected);
    constexpr std::array golden{
        std::byte{0x4b}, std::byte{0x4e}, std::byte{0x54}, std::byte{0x31}, std::byte{1}, std::byte{5},
        std::byte{4}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{2},
        std::byte{0}, std::byte{0}, std::byte{0x80}, std::byte{0x3f},
        std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0xbf}};
    require(std::ranges::equal(payload(wire), golden), "input encoding differs from the little-endian golden bytes");
    const auto decoded = decode(payload(wire));
    require(decoded && std::holds_alternative<Input>(*decoded), "valid input bin did not decode");
    const auto& input = std::get<Input>(*decoded);
    require(input.first == expected.first && input.count == expected.count && input.throttle == expected.throttle,
            "decoded input differs from sent input");

    for (std::size_t length = 0; length < wire.size; ++length) {
        require(!decode(payload(wire).first(length)), "decoder accepted a truncated input");
    }
    auto invalid = wire;
    invalid.bytes[4] = std::byte{2};
    require(!decode(payload(invalid)), "decoder accepted another protocol version");
    invalid = wire;
    ++invalid.size;
    require(!decode(payload(invalid)), "decoder accepted trailing bytes");
    invalid = wire;
    invalid.bytes[10] = std::byte{255};
    require(!decode(payload(invalid)), "decoder accepted an oversized batch");
    invalid = wire;
    invalid.bytes[5] = std::byte{255};
    require(!decode(payload(invalid)), "decoder accepted an unknown packet kind");
    require(!decode(payload(encode(Input{4, 1, {std::numeric_limits<float>::quiet_NaN()}}))),
            "decoder accepted a NaN");
    require(!decode(payload(encode(Input{maxTick, 2, {1.0F, 1.0F}}))),
            "decoder accepted an out-of-session sequence");
}

void checkStateBytes()
{
    Snapshot valid{14, 48, 15, 0, true,
                   {{0.12F, 0.7F, -2.5F}, {0.0F, 0.0F, 0.0F, 1.0F}, {}, {}}};
    const auto packet = encode(valid);
    const auto decoded = decode(payload(packet));
    require(decoded && std::holds_alternative<Snapshot>(*decoded), "valid snapshot could not be decoded");
    const auto& snapshot = std::get<Snapshot>(*decoded);
    require(snapshot.sequence == 14 && snapshot.tick == 48 && snapshot.processedInput == 15 &&
            snapshot.generation == 0 && snapshot.barrierContact && snapshot.chassis.position == valid.chassis.position,
            "snapshot fields or position were corrupted");
    valid.generation = 1;
    require(!decode(payload(encode(valid))), "decoder accepted barrier contact after the barrier was removed");
    valid.barrierContact = false;
    valid.chassis.rotation = {};
    require(!decode(payload(encode(valid))), "decoder accepted a degenerate quaternion");
    require(!decode(payload(encode(Hello{{}, static_cast<Role>(255)}))), "decoder accepted an unknown session role");
    require(!decode(payload(encode(BarrierObserved{}))), "decoder accepted an observation at tick zero");

    Initial initial{{}, {{}, 1, 240}, {{0.0F, 0.7F, -7.0F}, {0.0F, 0.0F, 0.0F, 1.0F}, {}, {}}};
    initial.revision.front() = std::byte{23};
    initial.world.barrier.back() = std::byte{255};
    const auto state = decode(payload(encode(initial)));
    require(state && std::holds_alternative<Initial>(*state), "valid initial state could not be decoded");
    const auto& read = std::get<Initial>(*state);
    require(read.revision == initial.revision && read.world.barrier == initial.world.barrier &&
            read.world.generation == 1 && read.world.tick == 240, "initial revision or barrier state was corrupted");
}

} // namespace

int main()
{
    try {
        checkInputBytes();
        checkStateBytes();
        std::cout << "wire golden bytes, version checks and bounded decoder passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
