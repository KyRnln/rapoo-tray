#include "../src/zhuaudio_zg4.h"
#include <cassert>

int main() {
    using namespace ZhuAudioZG4;
    // ZG4 receiver captures, including the separate ACK preceding the reading.
    Report status = {0xCE, 9, 0xAA, 0xCC, 0, 2, 0xC0, 0xA0, 2, 1};
    Report ack = {0xCE, 0xEA, 0x80, 0, 5, 0, 0xFF, 1, 1, 0xFC, 0xAA};
    Report battery = {0xCE, 0xEA, 0x80, 0, 8, 0, 0xFF, 1, 4, 7, 100, 0, 0, 0xAA};
    bool online = false, charging = false;
    int percent = 0;
    assert(ParseStatus(status, online) && online);
    assert(!ParseBattery(ack, 1, percent, charging));
    assert(ParseBattery(battery, 1, percent, charging) && percent == 100 && !charging);

    // Synthetic offline, charging, stale and malformed replies.
    status[9] = 0;
    assert(!ParseStatus(status, online) && online); // old CRC
    status[6] = 1;
    status[7] = 0x60;
    assert(ParseStatus(status, online) && !online);
    battery[10] = 0x80 | 42;
    assert(ParseBattery(battery, 1, percent, charging) && percent == 42 && charging);
    assert(!ParseBattery(battery, 2, percent, charging));
    assert(!ParseBattery(BatteryRequest(1), 1, percent, charging));
    for (int invalid : {0, 101, 128, 255}) {
        battery[10] = static_cast<uint8_t>(invalid);
        assert(!ParseBattery(battery, 1, percent, charging));
    }
    battery[10] = 56;
    battery[13] = 0;
    assert(!ParseBattery(battery, 1, percent, charging));
    assert(percent == 42 && charging);
}
