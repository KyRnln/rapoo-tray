#pragma once

#include <cstdint>

namespace VgnF2 {

enum Command : uint8_t {
    Identify = 0x01, DriverStatus = 0x02, Online = 0x03,
    BeginPairing = 0x05, PairingStatus = 0x06,
    WriteFlash = 0x07, ReadFlash = 0x08, RestoreDefaults = 0x09,
    GetProfile = 0x0E, SetProfile = 0x0F, MouseVersion = 0x12,
    SetRadio = 0x16, GetRadio = 0x17, ReceiverVersion = 0x1D
};

inline bool IsModel(unsigned vid, unsigned pid) {
    return vid == 0x391D && (pid == 0x1036 || pid == 0x1A31);
}

// Only expose the ranges used by the six-stage PAW3955 and six physical buttons.
inline bool Readable(int address, int size) {
    if (address < 0 || address > 6947 || size <= 0 || size > 10) return false;
    const int end = address + size;
    return end <= 6 || (address >= 10 && end <= 12) ||
           (address >= 44 && end <= 68) || (address >= 96 && end <= 120) ||
           (address >= 169 && end <= 179) || (address >= 185 && end <= 193) ||
           (address >= 225 && end <= 229) || (address >= 256 && end <= 448) ||
           (address >= 768 && end <= 3072) || (address >= 6912 && end <= 6948);
}

inline bool Writable(int address, const uint8_t* data, int size) {
    if (!data || !Readable(address, size)) return false;
    // Multi-report shortcut and macro records have a checksum over the complete
    // record, checked by F2Bindings. Never allow a chunk to straddle two buttons.
    if (address >= 256 && address < 448) return (address - 256) % 32 + size <= 32;
    if (address >= 768 && address < 3072) return (address - 768) % 384 + size <= 384;

    uint8_t sum = 0;
    for (int i = 0; i < size; ++i) sum += data[i];
    if (sum != 0x55) return false;
    if (address >= 6912 && address < 6948) return size == 6 && (address - 6912) % 6 == 0;
    if ((address >= 44 && address < 68) || (address >= 96 && address < 120))
        return size == 4 && address % 4 == 0;
    if (size != 2) return false;
    int value = data[0];
    switch (address) {
    case 0: return value >= 1 && value <= 64 && (value & (value - 1)) == 0;
    case 2: return value >= 1 && value <= 6;
    case 4: return value < 6;
    case 10: return value >= 1 && value <= 11;
    case 169: return value <= 2 || value == 4 || value == 8 || value == 10 || value == 15 || value == 20;
    case 171: case 175: case 177: case 191: case 225: return value <= 1;
    case 173: return value == 1 || value == 3 || value == 6 || value == 12 || value == 30 || value == 60 || value == 90;
    case 185: return value == 0 || value == 2;
    case 189: return value <= 30 || value >= 226;
    case 227: return value >= 10 && value <= 100;
    default: return false;
    }
}

inline bool ValidRequest(int command, int address, const uint8_t* data, int size, bool wired) {
    if (!data || size < 0 || size > 10) return false;
    if (command == ReadFlash) return Readable(address, size);
    if (command == WriteFlash) return Writable(address, data, size);
    if (address != 0) return false;
    switch (command) {
    case Identify: return size == 8;
    case DriverStatus: return size == 1 && data[0] == 1;
    case Online: case GetProfile: case MouseVersion: case RestoreDefaults: return size == 0;
    case ReceiverVersion: case GetRadio: case PairingStatus: return !wired && size == 0;
    case BeginPairing: return !wired && size == 3 && data[0] == 0 && data[1] == 0 && data[2] == 118;
    case SetProfile: return size == 1 && data[0] < 4;
    case SetRadio:
        if (wired || size != 10 || data[0] > 1) return false;
        for (int i = 1; i < size; ++i) if (data[i]) return false;
        return true;
    default: return false;
    }
}

// Report ID, command and the outer checksum are checked by VgnExchange.
inline bool Matches(const uint8_t* request, const uint8_t* response) {
    if (response[5] > 10) return false;
    if (response[2] != 0) return response[2] == 1;
    switch (request[1]) {
    case ReadFlash:
        return response[3] == request[3] && response[4] == request[4] && response[5] == request[5];
    case WriteFlash: return response[3] == request[3] && response[4] == request[4];
    case Identify: return response[5] >= 7;
    case MouseVersion: case ReceiverVersion: case PairingStatus: return response[5] >= 2;
    case Online: case GetProfile: case GetRadio: return response[5] >= 1;
    default: return true;
    }
}

} // namespace VgnF2
