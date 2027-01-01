#include "../src/vgn_f2.h"

#include <cassert>
#include <cstdint>
#include <initializer_list>
#include <iostream>

using namespace VgnF2;

static uint8_t Checksum(std::initializer_list<uint8_t> values) {
    uint8_t sum = 0;
    for (uint8_t value : values) sum = static_cast<uint8_t>(sum + value);
    return static_cast<uint8_t>(0x55 - sum);
}

static void Pair(uint8_t (&data)[2], uint8_t value) {
    data[0] = value;
    data[1] = static_cast<uint8_t>(0x55 - value);
}

static void TestModel() {
    assert(IsModel(0x391D, 0x1036));
    assert(IsModel(0x391D, 0x1A31));
    assert(!IsModel(0x391D, 0x1035));
    assert(!IsModel(0x391D, 0x1A30));
    assert(!IsModel(0x391D, 0x1047));
    assert(!IsModel(0x391D, 0x1A40));
    assert(!IsModel(0x391D, 0x1A4F));
    assert(!IsModel(0x391E, 0x1036));
    assert(!IsModel(0, 0));
}

static void TestReadable() {
    assert(Readable(0, 1));
    assert(Readable(0, 6));
    assert(!Readable(0, 7));
    assert(!Readable(-1, 1));
    assert(!Readable(0, 0));
    assert(!Readable(0, -1));
    assert(!Readable(0, 11));

    assert(Readable(10, 2));
    assert(!Readable(9, 2));
    assert(!Readable(12, 1));
    assert(Readable(44, 4));
    assert(Readable(64, 4));
    assert(!Readable(43, 2));
    assert(!Readable(68, 1));
    assert(Readable(96, 10));
    assert(!Readable(120, 1));
    assert(Readable(169, 10));
    assert(!Readable(168, 2));
    assert(!Readable(179, 1));
    assert(Readable(185, 8));
    assert(!Readable(193, 1));
    assert(Readable(225, 4));
    assert(!Readable(229, 1));
    assert(Readable(256, 10));
    assert(Readable(438, 10));
    assert(!Readable(255, 2));
    assert(!Readable(448, 1));
    assert(Readable(768, 10));
    assert(Readable(3062, 10));
    assert(!Readable(767, 2));
    assert(!Readable(3072, 1));
    assert(Readable(6912, 10));
    assert(Readable(6942, 6));
    assert(!Readable(6911, 2));
    assert(!Readable(6948, 1));
    assert(!Readable(6947, 2));
}

static void TestWritable() {
    uint8_t pair[2] = {};
    Pair(pair, 1);
    assert(Writable(0, pair, 2));
    Pair(pair, 64);
    assert(Writable(0, pair, 2));
    Pair(pair, 3);
    assert(!Writable(0, pair, 2));
    Pair(pair, 0);
    assert(!Writable(0, pair, 2));

    Pair(pair, 1);
    assert(Writable(2, pair, 2));
    Pair(pair, 6);
    assert(Writable(2, pair, 2));
    Pair(pair, 7);
    assert(!Writable(2, pair, 2));
    Pair(pair, 5);
    assert(Writable(4, pair, 2));
    Pair(pair, 6);
    assert(!Writable(4, pair, 2));
    Pair(pair, 1);
    assert(Writable(10, pair, 2));
    Pair(pair, 11);
    assert(Writable(10, pair, 2));
    Pair(pair, 12);
    assert(!Writable(10, pair, 2));

    for (int address : {169, 171, 175, 177, 191, 225}) {
        Pair(pair, 0);
        assert(Writable(address, pair, 2));
        Pair(pair, 1);
        assert(Writable(address, pair, 2));
    }
    for (int value : {0, 1, 2, 4, 8, 10, 15, 20}) {
        Pair(pair, static_cast<uint8_t>(value));
        assert(Writable(169, pair, 2));
    }
    Pair(pair, 3);
    assert(!Writable(169, pair, 2));
    Pair(pair, 5);
    assert(!Writable(169, pair, 2));

    for (int value : {1, 3, 6, 12, 30, 60, 90}) {
        Pair(pair, static_cast<uint8_t>(value));
        assert(Writable(173, pair, 2));
    }
    Pair(pair, 2);
    assert(!Writable(173, pair, 2));
    Pair(pair, 91);
    assert(!Writable(173, pair, 2));

    for (int value : {0, 2}) {
        Pair(pair, static_cast<uint8_t>(value));
        assert(Writable(185, pair, 2));
    }
    Pair(pair, 1);
    assert(!Writable(185, pair, 2));

    for (int value : {0, 30, 226, 255}) {
        Pair(pair, static_cast<uint8_t>(value));
        assert(Writable(189, pair, 2));
    }
    Pair(pair, 31);
    assert(!Writable(189, pair, 2));
    Pair(pair, 225);
    assert(!Writable(189, pair, 2));

    for (int value : {10, 100}) {
        Pair(pair, static_cast<uint8_t>(value));
        assert(Writable(227, pair, 2));
    }
    Pair(pair, 9);
    assert(!Writable(227, pair, 2));
    Pair(pair, 101);
    assert(!Writable(227, pair, 2));

    uint8_t color[4] = {0x12, 0x34, 0x56, Checksum({0x12, 0x34, 0x56})};
    assert(Writable(44, color, 4));
    assert(Writable(64, color, 4));
    assert(!Writable(45, color, 4));
    color[3] ^= 1;
    assert(!Writable(44, color, 4));
    assert(!Writable(44, color, 3));
    assert(!Writable(44, nullptr, 4));

    uint8_t key[4] = {1, 1, 0, 0x53};
    assert(Writable(96, key, 4));
    assert(Writable(116, key, 4));
    assert(!Writable(97, key, 4));
    assert(!Writable(120, key, 4));
    key[3] ^= 1;
    assert(!Writable(96, key, 4));

    uint8_t dpi[6] = {0x1F, 0x03, 0x1F, 0x03, 0x00, 0};
    dpi[5] = Checksum({dpi[0], dpi[1], dpi[2], dpi[3], dpi[4]});
    assert(Writable(6912, dpi, 6));
    assert(Writable(6942, dpi, 6));
    assert(!Writable(6913, dpi, 6));
    assert(!Writable(6912, dpi, 5));
    dpi[5] ^= 1;
    assert(!Writable(6912, dpi, 6));

    uint8_t block[10] = {};
    assert(Writable(256, block, 10));
    assert(Writable(278, block, 10));
    assert(!Writable(279, block, 10));
    assert(!Writable(256, block, 11));
    assert(Writable(768, block, 10));
    assert(Writable(3062, block, 10));
    assert(!Writable(3063, block, 10));
}

static void TestValidRequest() {
    uint8_t identify[8] = {};
    uint8_t status[] = {1};
    uint8_t pairing[] = {0, 0, 118};
    uint8_t profile[] = {0};
    uint8_t radio[10] = {};
    uint8_t pair[2] = {1, 0x54};
    uint8_t color[4] = {0x12, 0x34, 0x56, Checksum({0x12, 0x34, 0x56})};

    assert(ValidRequest(Identify, 0, identify, 8, true));
    assert(ValidRequest(DriverStatus, 0, status, 1, true));
    assert(ValidRequest(Online, 0, identify, 0, true));
    assert(ValidRequest(GetProfile, 0, identify, 0, true));
    assert(ValidRequest(MouseVersion, 0, identify, 0, true));
    assert(ValidRequest(RestoreDefaults, 0, identify, 0, true));
    assert(ValidRequest(ReceiverVersion, 0, identify, 0, false));
    assert(ValidRequest(GetRadio, 0, identify, 0, false));
    assert(ValidRequest(PairingStatus, 0, identify, 0, false));
    assert(ValidRequest(BeginPairing, 0, pairing, 3, false));
    assert(ValidRequest(SetProfile, 0, profile, 1, true));
    assert(ValidRequest(SetRadio, 0, radio, 10, false));
    assert(ValidRequest(ReadFlash, 0, identify, 6, true));
    assert(ValidRequest(WriteFlash, 0, pair, 2, true));
    assert(ValidRequest(WriteFlash, 44, color, 4, true));

    assert(!ValidRequest(Identify, 1, identify, 8, true));
    assert(!ValidRequest(Identify, 0, identify, 7, true));
    assert(!ValidRequest(DriverStatus, 0, status, 0, true));
    status[0] = 0;
    assert(!ValidRequest(DriverStatus, 0, status, 1, true));
    assert(!ValidRequest(Online, 0, identify, 1, true));
    assert(!ValidRequest(ReceiverVersion, 0, identify, 0, true));
    assert(!ValidRequest(GetRadio, 0, identify, 0, true));
    assert(!ValidRequest(BeginPairing, 0, pairing, 3, true));
    assert(!ValidRequest(BeginPairing, 0, pairing, 2, false));
    pairing[2] = 117;
    assert(!ValidRequest(BeginPairing, 0, pairing, 3, false));
    pairing[2] = 118;
    pairing[0] = 1;
    assert(!ValidRequest(BeginPairing, 0, pairing, 3, false));
    profile[0] = 4;
    assert(!ValidRequest(SetProfile, 0, profile, 1, true));
    radio[0] = 2;
    assert(!ValidRequest(SetRadio, 0, radio, 10, false));
    radio[0] = 1;
    radio[1] = 1;
    assert(!ValidRequest(SetRadio, 0, radio, 10, false));
    radio[1] = 0;
    assert(!ValidRequest(SetRadio, 0, radio, 10, true));
    assert(!ValidRequest(0xFF, 0, identify, 0, true));
    assert(!ValidRequest(ReadFlash, -1, identify, 1, true));
    assert(!ValidRequest(ReadFlash, 68, identify, 1, true));
    assert(!ValidRequest(ReadFlash, 448, identify, 1, true));
    assert(!ValidRequest(ReadFlash, 3072, identify, 1, true));
    assert(!ValidRequest(ReadFlash, 6912, identify, 11, true));
    assert(!ValidRequest(ReadFlash, 0, nullptr, 6, true));
    assert(!ValidRequest(WriteFlash, 0, nullptr, 2, true));
    assert(!ValidRequest(WriteFlash, 0, pair, 11, true));
    assert(!ValidRequest(WriteFlash, 0, pair, -1, true));
}

static void TestMatches() {
    uint8_t read[17] = {};
    uint8_t response[17] = {};
    read[1] = ReadFlash;
    read[3] = 0x1B;
    read[4] = 0;
    read[5] = 10;
    response[2] = 0;
    response[3] = 0x1B;
    response[4] = 0;
    response[5] = 10;
    assert(Matches(read, response));
    response[4] = 1;
    assert(!Matches(read, response));
    response[4] = 0;
    response[3] = 0x1C;
    assert(!Matches(read, response));
    response[3] = 0x1B;
    response[5] = 9;
    assert(!Matches(read, response));
    response[2] = 1;
    assert(Matches(read, response));
    response[2] = 2;
    assert(!Matches(read, response));
    response[2] = 0;
    response[5] = 11;
    assert(!Matches(read, response));

    uint8_t write[17] = {};
    write[1] = WriteFlash;
    write[3] = 0x1B;
    response[5] = 0;
    response[3] = 0x1B;
    assert(Matches(write, response));
    response[4] = 1;
    assert(!Matches(write, response));
    response[4] = 0;
    response[3] = 0x1C;
    assert(!Matches(write, response));

    uint8_t identify[17] = {};
    identify[1] = Identify;
    response[3] = 0;
    response[5] = 7;
    assert(Matches(identify, response));
    response[5] = 6;
    assert(!Matches(identify, response));

    uint8_t version[17] = {};
    version[1] = MouseVersion;
    response[5] = 2;
    assert(Matches(version, response));
    response[5] = 1;
    assert(!Matches(version, response));
    response[5] = 11;
    assert(!Matches(version, response));

    uint8_t online[17] = {};
    online[1] = Online;
    response[5] = 1;
    assert(Matches(online, response));
    response[5] = 0;
    assert(!Matches(online, response));

    uint8_t other[17] = {};
    other[1] = DriverStatus;
    response[5] = 0;
    assert(Matches(other, response));
}

int main() {
    TestModel();
    TestReadable();
    TestWritable();
    TestValidRequest();
    TestMatches();
    std::cout << "PASS vgn_f2_test\n";
}
