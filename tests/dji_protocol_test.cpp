#include "../src/drivers/dji_protocol.h"
#include <cassert>
#include <vector>

int main() {
    std::array<dji::Transmitter, 2> slots{};
    // Captured from the receiver with both transmitters disconnected.
    const unsigned char empty[] = {
        0x55, 0x36, 0x04, 0x3d, 0x5a, 0x02, 0x00, 0x00, 0x00, 0x5b, 0x03, 0x03,
        0x26, 0x00, 0x03, 0x00, 0x00, 0x00, 0x00, 0x20, 0x28, 0x01, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x3e, 0x00, 0x00, 0x00, 0x0e, 0x5f
    };
    assert(dji::DecodeStatus(empty, sizeof(empty), slots));
    assert(!slots[0].bars && !slots[1].bars);
    std::vector<unsigned char> frame(118);
    frame[0]=0x55; frame[1]=118; frame[2]=4; frame[9]=0x5b; frame[10]=3; frame[11]=3; frame[44]=3;
    frame[53]=2; frame[59]=30;  // TX2 first, one bar, charging
    frame[85]=1; frame[91]=8;   // TX1 second, six bars
    unsigned crc=0x3692;
    for (size_t i=0;i<116;++i) {
        crc ^= frame[i];
        for (int b=0;b<8;++b) crc=(crc>>1)^((crc&1)?0x8408:0);
    }
    frame[116]=crc & 255; frame[117]=crc >> 8;
    assert(dji::DecodeStatus(frame.data(), frame.size(), slots));
    assert(slots[0].bars==6 && !slots[0].charging && slots[1].bars==1 && slots[1].charging);
    frame[59]^=2;
    assert(!dji::DecodeStatus(frame.data(), frame.size(), slots));
    assert(!dji::DecodeStatus(frame.data(), 21, slots));
}
