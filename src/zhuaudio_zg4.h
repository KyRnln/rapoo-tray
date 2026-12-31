#pragma once

#include <array>
#include <cstdint>
#include <cstring>

namespace ZhuAudioZG4 {

// Windows HID reports include the report ID. Polling only uses the two
// captured requests below. Settings use the explicitly selected channel.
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

enum Operation { ReadProperty = 0, WriteDevice = 1, ReadReceiver = 2, WriteReceiver = 3 };
enum Result { Unavailable = -1, TimedOut = -2, IoError = -3, InvalidArgument = -4, Incomplete = -5 };
constexpr int Pending = 256; // Internal to the reply decoder, never returned through the DLL.
constexpr int MaxParameters = 254; // One byte of the inner length is used by the command.
constexpr int MaxFrame = MaxParameters + 5;
constexpr int FragmentSize = 58;

inline uint16_t Crc16(const uint8_t* data, int length) {
    uint16_t crc = 0;
    for (int i = 0; i < length; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xA001 : 0);
        }
    }
    return crc;
}

inline bool ValidCommand(int operation, int command, const uint8_t* params, int count) {
    if (count < 0 || count > MaxParameters || (count && !params)) return false;
    switch (operation) {
    case ReadProperty:
        if (count) return false;
        switch (command) {
        case 0x04: case 0x05: case 0x06: case 0x07: case 0x1C: case 0x1F:
        case 0x22: case 0x25: case 0x26: case 0x27: case 0x2C: case 0x2D: case 0x2E:
            return true;
        default: return false;
        }
    case WriteDevice:
        switch (command) {
        case 0x01: case 0x02: case 0x03: return count == 0;
        case 0x1C: case 0x2C: return count == 1 && params[0] <= 1;
        case 0x1F: return count == 2;
        case 0x22: return count == 1 && params[0] >= 1 && params[0] <= 16;
        case 0x25: return count >= 3 && (count - 3) % 6 == 0;
        case 0x27: case 0x2D: return count == 1 && params[0] <= 3;
        case 0x2E: return count >= 4 && params[0] <= 5 && (count - 4) % 6 == 0;
        default: return false;
        }
    case ReadReceiver:
        return count == 0 && ((command >= 2 && command <= 7) || command == 9 || command == 0x0A);
    case WriteReceiver:
        if (command == 0xCD) return count == 0;
        return command == 0x0A && count == 6 && params[0] <= 5 && params[1] >= 1 && params[1] <= 10;
    default: return false;
    }
}

struct Request {
    std::array<Report, (MaxFrame + FragmentSize - 1) / FragmentSize> packets = {};
    int size = 0;
};

inline Request BuildRequest(int operation, int command, const uint8_t* params, int count, uint8_t seq) {
    Request out;
    if (!ValidCommand(operation, command, params, count)) return out;
    if (operation == ReadReceiver || operation == WriteReceiver) {
        Report& r = out.packets[out.size++];
        r = {0xCD, static_cast<uint8_t>(7 + count), 0xAA, 0x5A, 0xCC, 0, 0,
             static_cast<uint8_t>(1 + count), static_cast<uint8_t>(command)};
        if (count) std::memcpy(r.data() + 9, params, count);
        uint16_t crc = Crc16(r.data() + 7, count + 2);
        r[5] = static_cast<uint8_t>(crc);
        r[6] = static_cast<uint8_t>(crc >> 8);
        return out;
    }

    uint8_t frame[MaxFrame] = {0xFF, seq};
    int pos = 3;
    if (operation == ReadProperty) frame[pos++] = 0xFE;
    frame[pos++] = static_cast<uint8_t>(command);
    if (count) std::memcpy(frame + pos, params, count);
    pos += count;
    frame[2] = static_cast<uint8_t>(pos - 3);
    frame[pos++] = 0xAA;
    for (int start = 0; start < pos; start += FragmentSize) {
        Report& r = out.packets[out.size];
        r[0] = 0xCD;
        r[1] = 0xEE;
        r[2] = static_cast<uint8_t>(out.size++);
        if (!start) {
            r[4] = static_cast<uint8_t>(pos);
            r[5] = static_cast<uint8_t>(pos >> 8);
        }
        int remaining = pos - start;
        if (remaining <= FragmentSize) r[2] |= 0x80;
        std::memcpy(r.data() + 6, frame + start, remaining < FragmentSize ? remaining : FragmentSize);
    }
    return out;
}

// A read can return an FC acknowledgement before its data. Match both the
// sequence and the property, and copy only fully reassembled, validated data.
class Reply {
public:
    Reply(int operation, int command, uint8_t seq, const uint8_t* params, int count)
        : operation_(operation), command_(command), seq_(seq), params_(params), count_(count) {}

    int Consume(const Report& r, uint8_t* response, int capacity) {
        if (r[0] != 0xCE) return Pending;
        if (operation_ == ReadReceiver || operation_ == WriteReceiver) {
            return Receiver(r, response, capacity);
        }
        if (r[1] == 0xFF) {
            const int length = 4 + r[3];
            if (length > 63) return Incomplete;
            return DeviceFrames(r.data() + 1, length, response, capacity);
        }
        if (r[1] != 0xEA && r[1] != 0xEE) return Pending;
        int index = r[2] & 0x7F;
        bool last = (r[2] & 0x80) != 0;
        int length = r[4] | (r[5] << 8);
        if (index == 0) {
            // Continuations carry no sequence. A restart could splice two replies.
            if (total_) return Incomplete;
            if (r[6] == 0xFF && r[7] != seq_) return Pending;
            if (length < 5 || length > static_cast<int>(data_.size())) return Incomplete;
            total_ = length;
            used_ = 0;
        } else if (!total_) {
            return Pending; // A delayed continuation from an earlier exchange.
        } else if (length != 0 || index * FragmentSize != used_) {
            return Incomplete;
        }
        int remaining = total_ - used_;
        if (r[3] || last != (remaining <= FragmentSize)) return Incomplete;
        int chunk = last ? remaining : FragmentSize;
        std::memcpy(data_.data() + used_, r.data() + 6, chunk);
        used_ += chunk;
        if (!last) return Pending;
        total_ = 0;
        return DeviceFrames(data_.data(), used_, response, capacity);
    }

    int OnTimeout() const { return total_ ? Incomplete : TimedOut; }

private:
    int operation_;
    int command_;
    uint8_t seq_;
    const uint8_t* params_;
    int count_;
    std::array<uint8_t, MaxFrame + 5> data_ = {}; // Optional five-byte ACK followed by a data frame.
    int total_ = 0;
    int used_ = 0;

    int Finish(const uint8_t* data, int size, uint8_t* response, int capacity) const {
        if (operation_ == WriteDevice || operation_ == WriteReceiver) {
            if (!size || (size == count_ && std::memcmp(data, params_, size) == 0)) return 0;
            return Incomplete;
        }
        if (size < 1 || size > capacity || !response) return Incomplete;
        if (operation_ == ReadProperty) {
            if (command_ == 0x07 && size < 3) return Incomplete;
            if (command_ == 0x1F && size < 4) return Incomplete;
            if (command_ == 0x25 && (size < 3 || (size - 3) % 6)) return Incomplete;
            if (command_ == 0x2E && size < 6) return Incomplete;
        } else {
            if (command_ == 0x02 && (size != 1 || data[0] > 1)) return Incomplete;
            if (command_ == 0x0A && size < 6) return Incomplete;
        }
        if ((command_ == 0x04 && size < 3) || (command_ == 0x05 && size < 6) ||
            (command_ == 0x06 && size < 4)) return Incomplete;
        std::memcpy(response, data, size);
        return size;
    }

    int Receiver(const Report& r, uint8_t* response, int capacity) const {
        // CE [report length] AA CC reserved length CRC16-LE command params...
        const int start = r[1] == 0xAA ? 1 : 2;
        const uint8_t* frame = r.data() + start;
        if (frame[0] != 0xAA || frame[1] != 0xCC || frame[6] != command_) return Pending;
        int length = frame[3];
        if (length < 1 || length > 57) return Incomplete;
        const uint16_t crc = frame[4] | (frame[5] << 8);
        // Z HUB accepts firmware that includes or excludes command in the length.
        for (int n = length; n <= length + 1 && start + 6 + n <= 64; ++n) {
            if (start == 2 && r[1] != 7 + n) continue;
            if (Crc16(frame + 6, n) == crc) return Finish(frame + 7, n - 1, response, capacity);
        }
        return Incomplete;
    }

    int DeviceFrames(const uint8_t* data, int length, uint8_t* response, int capacity) const {
        const uint8_t* match = nullptr;
        int size = 0;
        bool acknowledged = false;
        for (int pos = 0; pos < length;) {
            const uint8_t* frame = data + pos;
            if (length - pos < 5 || frame[0] != 0xFF || !frame[2]) return Incomplete;
            pos += 4 + frame[2];
            if (pos > length || data[pos - 1] != 0xAA) return Incomplete;
            if (frame[1] != seq_) continue;
            if (frame[3] == 0xFC) {
                if (operation_ == WriteDevice && frame[2] == 1) acknowledged = true;
            } else if (frame[3] == command_) {
                match = frame + 4;
                size = frame[2] - 1;
            } else if (operation_ == ReadProperty && frame[3] == 0xFE && frame[2] > 2 && frame[4] == command_) {
                // Some firmware retains the FE prefix on property replies.
                match = frame + 5;
                size = frame[2] - 2;
            }
        }
        if (match) return Finish(match, size, response, capacity);
        return acknowledged ? 0 : Pending;
    }
};

} // namespace ZhuAudioZG4
