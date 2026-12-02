#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace dji {
struct Transmitter {
    unsigned bars = 0;
    bool charging = false;
};

// DJI v2 status format verified on 2CA3:4011. See docs/dji.md.
inline bool DecodeStatus(const std::uint8_t* frame, std::size_t size, std::array<Transmitter, 2>& out) {
    if ((size != 54 && size != 86 && size != 118) || frame[0] != 0x55 || frame[1] != size ||
        frame[2] != 4 || frame[9] != 0x5b || frame[10] != 3 || frame[11] != 3) return false;
    unsigned crc = 0x3692;
    for (std::size_t i = 0; i < size; ++i) {
        crc ^= frame[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0x8408 : 0);
    }
    if (crc != 0) return false;
    std::array<Transmitter, 2> slots{};
    unsigned seen = 0;
    for (std::size_t off = 52; off + 32 <= size - 2; off += 32) {
        unsigned unit = frame[off + 1], flags = frame[off + 7], gauge = (flags >> 2) & 7;
        if (unit < 1 || unit > 2 || (seen & (1u << (unit - 1)))) return false;
        seen |= 1u << (unit - 1);
        if (gauge) slots[unit - 1] = {8 - gauge, (flags & 2) != 0};
    }
    if ((frame[44] & 3) != seen) return false;
    out = slots;
    return true;
}
}
