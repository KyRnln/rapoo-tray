#pragma once

#include <array>
#include <cstdint>

namespace ZhuAudioZG4 {

// Windows HID reports include the report ID. Only query the receiver link
// and the single battery attribute; no pairing, subscription or EQ changes.
using Report = std::array<uint8_t, 64>;
inline constexpr Report StatusRequest = {0xCD, 0x07, 0xAA, 0x5A, 0xCC, 0x80, 0x51, 0x01, 0x02};

inline Report BatteryRequest(uint8_t seq) {
    return {0xCD, 0xEE, 0x80, 0, 6, 0, 0xFF, seq, 2, 0xFE, 0x07, 0xAA};
}

inline bool ParseStatus(const Report& r, bool& online) {
    // CE 09 AA CC <reserved> 02 <CRC16 LE> 02 <link>
    if (r[0] != 0xCE || r[1] != 9 || r[2] != 0xAA || r[3] != 0xCC ||
        r[5] != 2 || r[8] != 0x02 || r[9] > 1) return false;

    // CRC16 (init 0, polynomial 0xA001) of the only two valid payloads: 02 01 / 02 00.
    if ((r[6] | (r[7] << 8)) != (r[9] ? 0xA0C0 : 0x6001)) return false;
    online = r[9] == 1;
    return true;
}

inline bool ParseBattery(const Report& r, uint8_t seq, int& percent, bool& charging) {
    // A successful FE 07 query returns an FC acknowledgement, then a single
    // 8-byte frame: FF <seq> 04 07 <level> xx xx AA. Never use the ACK as data.
    if (r[0] != 0xCE || r[1] != 0xEA || r[2] != 0x80 || r[3] != 0 ||
        r[4] != 8 || r[5] != 0 || r[6] != 0xFF || r[7] != seq ||
        r[8] != 4 || r[9] != 0x07 || r[13] != 0xAA) return false;
    int level = r[10] & 0x7F;
    if (level < 1 || level > 100) return false;
    percent = level;
    charging = (r[10] & 0x80) != 0;
    return true;
}

} // namespace ZhuAudioZG4
