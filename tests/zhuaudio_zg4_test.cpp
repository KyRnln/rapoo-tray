#include "../src/zhuaudio_zg4.h"
#include <cassert>

using namespace ZhuAudioZG4;

static void TestReceiver() {
    const uint8_t vector[] = {'1','2','3','4','5','6','7','8','9'};
    assert(Crc16(vector, sizeof(vector)) == 0xBB3D);
    assert(BuildRequest(ReadReceiver, 2, nullptr, 0, 0).packets[0] == StatusRequest);
    const Report identify = {0xCD, 7, 0xAA, 0x5A, 0xCC, 0x81, 0x92, 1, 6};
    assert(BuildRequest(ReadReceiver, 6, nullptr, 0, 0).packets[0] == identify);

    // Captured receiver replies (CRC covers command and data only).
    Report mid = {0xCE, 0x0C, 0xAA, 0xCC, 0, 5, 0x41, 0x32, 6, 0x88, 0x36, 5, 0x10};
    Report fw = {0xCE, 0x0B, 0xAA, 0xCC, 0, 4, 0x40, 0xF7, 4, 0, 0, 0x0B};
    Report dock = {0xCE, 9, 0xAA, 0xCC, 0, 2, 6, 0x50, 9, 0};
    uint8_t buf[8] = {};
    Reply readMid(ReadReceiver, 6, 0, nullptr, 0);
    assert(readMid.Consume(fw, buf, 8) == Pending);
    assert(readMid.Consume(mid, buf, 3) == Incomplete && buf[0] == 0);
    assert(readMid.Consume(mid, buf, 8) == 4);
    assert(buf[0] == 0x88 && buf[1] == 0x36 && buf[2] == 5 && buf[3] == 0x10);
    assert(Reply(ReadReceiver, 4, 0, nullptr, 0).Consume(fw, buf, 8) == 3 && buf[2] == 11);
    assert(Reply(ReadReceiver, 9, 0, nullptr, 0).Consume(dock, buf, 8) == 1 && buf[0] == 0);
    mid[6] ^= 1;
    assert(readMid.Consume(mid, buf, 8) == Incomplete);
    mid[5] = 255;
    assert(readMid.Consume(mid, buf, 8) == Incomplete);

    uint8_t rgb[] = {3, 5, 20, 40, 60, 80};
    auto req = BuildRequest(WriteReceiver, 0x0A, rgb, sizeof(rgb), 0);
    assert(req.size == 1 && req.packets[0][1] == 13 && req.packets[0][7] == 7);
    assert(req.packets[0][8] == 0x0A && std::memcmp(&req.packets[0][9], rgb, 6) == 0);
    assert(Crc16(&req.packets[0][7], 8) == (req.packets[0][5] | req.packets[0][6] << 8));
    Report echo = {0xCE, 14, 0xAA, 0xCC, 0, 7, 0, 0, 0x0A, 3, 5, 20, 40, 60, 80};
    auto crc = Crc16(echo.data() + 8, 7);
    echo[6] = static_cast<uint8_t>(crc);
    echo[7] = static_cast<uint8_t>(crc >> 8);
    Reply write(WriteReceiver, 0x0A, 0, rgb, sizeof(rgb));
    assert(write.Consume(echo, nullptr, 0) == 0);
    rgb[2]++;
    assert(write.Consume(echo, nullptr, 0) == Incomplete);
    assert(Reply(ReadReceiver, 0x0A, 0, nullptr, 0).Consume(echo, buf, 8) == 6);
    assert(buf[2] == 20 && buf[5] == 80);
}

static void TestDeviceFrames() {
    const uint8_t seq = 0xAD;
    Report ack = {0xCE, 0xEA, 0x80, 0, 5, 0, 0xFF, seq, 1, 0xFC, 0xAA};
    // Captured EQ with ten bands. Band nine straddles the 58-byte split.
    Report first = {0xCE, 0xEA, 0, 0, 0x44, 0, 0xFF, seq, 0x40, 0x25, 3, 0, 0,
        0x1C, 0, 8, 0xB0, 0xFF, 2, 0x42, 0, 7, 0xD7, 0xFF, 4,
        0x8A, 0, 0x14, 0xCA, 0xFF, 2, 0xFA, 0, 0x14, 0x21, 0, 2,
        0x4C, 4, 0x14, 0xE3, 0xFF, 2, 0xB8, 0x0B, 0x32, 0x37, 0, 2,
        0xCC, 0x10, 0x1E, 0xDA, 0xFF, 2, 0xA4, 0x1F, 0x0A, 0x20, 0, 2, 0x98, 0x3A, 7};
    Report second = {0xCE, 0xEA, 0x81, 0, 0, 0, 0x1D, 0, 3, 0x80, 0x3E, 7, 0, 0, 2, 0xAA};
    uint8_t data[254] = {};
    Reply read(ReadProperty, 0x25, seq, nullptr, 0);
    assert(read.Consume(ack, data, 254) == Pending && read.OnTimeout() == TimedOut);
    assert(read.Consume(second, data, 254) == Pending);
    assert(read.Consume(first, data, 254) == Pending && read.OnTimeout() == Incomplete);
    assert(read.Consume(second, data, 254) == 63);
    assert(data[0] == 3 && data[53] == 7 && data[54] == 0x1D && data[62] == 2);
    Reply interrupted(ReadProperty, 0x25, seq, nullptr, 0);
    assert(interrupted.Consume(first, data, 254) == Pending);
    auto stale = first;
    stale[7]++;
    assert(interrupted.Consume(stale, data, 254) == Incomplete);
    auto request = BuildRequest(WriteDevice, 0x25, data, 63, seq);
    assert(request.size == 2);
    first[0] = second[0] = 0xCD;
    first[1] = second[1] = 0xEE;
    assert(request.packets[0] == first && request.packets[1] == second);
    first[0] = second[0] = 0xCE;
    first[1] = second[1] = 0xEA;
    Reply write(WriteDevice, 0x25, seq, data, 63);
    assert(write.Consume(ack, nullptr, 0) == 0);
    ack[7]++;
    assert(write.Consume(ack, nullptr, 0) == Pending);
    assert(read.Consume(first, data, 254) == Pending);
    second[2] = 0x82;
    assert(read.Consume(second, data, 254) == Incomplete);
    first[2] = 0x80;
    assert(read.Consume(first, data, 254) == Incomplete);
    first[5] = 0xFF;
    assert(read.Consume(first, data, 254) == Incomplete);

    // The maximum representable dock EQ needs five fragments. Only the first
    // fragment carries the total length.
    data[0] = 5;
    for (int length : {64, 250}) {
        auto dockEq = BuildRequest(WriteDevice, 0x2E, data, length, 0);
        assert(dockEq.size == (length == 64 ? 2 : 5));
        assert(dockEq.packets[0][4] == length + 5 && dockEq.packets[0][5] == 0);
        Reply echo(WriteDevice, 0x2E, 0, data, length);
        for (int i = 0; i < dockEq.size; ++i) {
            auto fragment = dockEq.packets[i];
            if (i) assert(fragment[4] == 0 && fragment[5] == 0);
            fragment[0] = 0xCE;
            assert(echo.Consume(fragment, nullptr, 0) == (i + 1 == dockEq.size ? 0 : Pending));
        }
    }
    Report slots = {0xCE, 0xEA, 0x80, 0, 11, 0, 0xFF, 0, 7, 0x2E, 1, 2, 3, 4, 5, 6, 0xAA};
    assert(Reply(ReadProperty, 0x2E, 0, nullptr, 0).Consume(slots, data, 254) == 6);
    assert(data[0] == 1 && data[5] == 6);
    Report prefixed = {0xCE, 0xEA, 0x80, 0, 12, 0, 0xFF, 0, 8, 0xFE, 0x2E, 6, 5, 4, 3, 2, 1, 0xAA};
    assert(Reply(ReadProperty, 0x2E, 0, nullptr, 0).Consume(prefixed, data, 254) == 6);
    assert(data[0] == 6 && data[5] == 1);
    assert(Reply(ReadProperty, 0x22, 0, nullptr, 0).Consume(prefixed, data, 254) == Pending);
    assert(Reply(WriteDevice, 0x2E, 0, data, 6).Consume(prefixed, nullptr, 0) == Pending);
    Report reflected = {0xCE, 0xEA, 0x80, 0, 6, 0, 0xFF, 0, 2, 0xFE, 0x2E, 0xAA};
    assert(Reply(ReadProperty, 0x2E, 0, nullptr, 0).Consume(reflected, data, 254) == Pending);
}

static void TestCommandValidation() {
    for (int id : {4, 5, 6, 7, 0x1C, 0x1F, 0x22, 0x25, 0x26, 0x27, 0x2C, 0x2D, 0x2E}) {
        auto read = BuildRequest(ReadProperty, id, nullptr, 0, 0xFF);
        assert(read.size == 1 && read.packets[0][9] == 0xFE && read.packets[0][10] == id);
    }
    for (int id : {2, 3, 4, 5, 6, 7, 9, 10}) assert(ValidCommand(ReadReceiver, id, nullptr, 0));
    for (int id : {1, 2, 3}) assert(ValidCommand(WriteDevice, id, nullptr, 0));
    assert(ValidCommand(WriteReceiver, 0xCD, nullptr, 0));
    assert(!ValidCommand(ReadReceiver, 0xCD, nullptr, 0));
    assert(!ValidCommand(WriteReceiver, 2, nullptr, 0));
    assert(!ValidCommand(ReadProperty, 2, nullptr, 0));
    assert(!ValidCommand(WriteDevice, 0xFE, nullptr, 0));
    assert(!ValidCommand(WriteDevice, 0x22, nullptr, 1));
    assert(!ValidCommand(9, 0x04, nullptr, 0));
    assert(!ValidCommand(WriteDevice, 0x101, nullptr, 0));
    uint8_t p[256] = {1, 0};
    for (int id : {0x1C, 0x22, 0x27, 0x2C, 0x2D}) assert(ValidCommand(WriteDevice, id, p, 1));
    assert(ValidCommand(WriteDevice, 0x1F, p, 2));
    assert(!ValidCommand(WriteDevice, 0x25, p, -1));
    assert(!ValidCommand(WriteDevice, 0x25, p, 255));
    assert(!ValidCommand(WriteDevice, 0x2E, p, 63));
    assert(!ValidCommand(WriteReceiver, 0x0A, p, 6));
    p[0] = 17;
    p[1] = 1;
    assert(!ValidCommand(WriteReceiver, 0x0A, p, 6));
    assert(!ValidCommand(WriteDevice, 0x22, p, 1));
    assert(!ValidCommand(WriteDevice, 0x2E, p, 64));
    assert(!ValidCommand(WriteDevice, 0x27, p, 1));
}

int main() {
    // ZG4 receiver captures, including the separate ACK preceding the reading.
    Report status = {0xCE, 9, 0xAA, 0xCC, 0, 2, 0xC0, 0xA0, 2, 1};
    Report ack = {0xCE, 0xEA, 0x80, 0, 5, 0, 0xFF, 1, 1, 0xFC, 0xAA};
    Report battery = {0xCE, 0xEA, 0x80, 0, 8, 0, 0xFF, 1, 4, 7, 100, 0, 0, 0xAA};
    bool online = false, charging = false;
    int percent = 0;
    assert(ParseStatus(status, online) && online);
    assert(!ParseBattery(ack, 1, percent, charging));
    assert(ParseBattery(battery, 1, percent, charging) && percent == 100 && !charging);
    assert(BuildRequest(ReadProperty, 7, nullptr, 0, 1).packets[0] == BatteryRequest(1));
    Reply read(ReadProperty, 7, 1, nullptr, 0);
    uint8_t output[3] = {};
    assert(read.Consume(ack, output, 3) == Pending);
    assert(read.Consume(battery, output, 3) == 3 && output[0] == 100);
    Report combined = {0xCE, 0xEA, 0x80, 0, 13, 0, 0xFF, 1, 1, 0xFC, 0xAA,
        0xFF, 1, 4, 7, 51, 0, 0, 0xAA};
    assert(read.Consume(combined, output, 3) == 3 && output[0] == 51);
    combined[4]++;
    combined[15] = 50;
    assert(read.Consume(combined, output, 3) == Incomplete && output[0] == 51);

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
    assert(read.Consume(battery, output, 3) == Incomplete);
    TestCommandValidation();
    TestReceiver();
    TestDeviceFrames();
}
