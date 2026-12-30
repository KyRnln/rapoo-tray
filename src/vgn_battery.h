#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>

namespace Device {

static const int VGN_VOLTAGE_TABLE[] = {
    3050, 3420, 3480, 3540, 3600, 3660, 3720, 3760, 3800, 3840, 3880,
    3920, 3940, 3960, 3980, 4000, 4020, 4040, 4060, 4080, 4110
};
static const int VGN_VOLTAGE_COUNT = (int)(sizeof(VGN_VOLTAGE_TABLE) / sizeof(VGN_VOLTAGE_TABLE[0]));

static int VgnVoltageToLevel(int voltage, bool charging) {
    const int last = VGN_VOLTAGE_TABLE[VGN_VOLTAGE_COUNT - 1];
    double level = 0.0;

    if (voltage >= last) {
        level = charging ? 99.0 : 100.0;
    } else {
        int index = -1;
        for (int i = 0; i < VGN_VOLTAGE_COUNT; ++i) {
            if (voltage < VGN_VOLTAGE_TABLE[i]) {
                index = i;
                break;
            }
        }
        if (index != -1) {
            if (index == 0) {
                level = 0.0;
            } else {
                double interval = (VGN_VOLTAGE_TABLE[index] - VGN_VOLTAGE_TABLE[index - 1]) / 5.0;
                level = (voltage - VGN_VOLTAGE_TABLE[index - 1]) / interval + (index - 1) * 5.0;
            }
            if (level == 0.0 || level == 15.0) level += 1.0;
        }
    }

    return (int)lround(level);
}

constexpr uint32_t VGN_HISTORY_MS = 30 * 60 * 1000;

struct VgnSmoothState {
    std::wstring endpoint;
    uint32_t lastSample = 0;
    int display = 0;
    bool charging = false;
    bool lowBattery = false;
    int fullCount = 0;
    uint32_t lastFast = 0;
    uint32_t lastSlow = 0;
    int target = 0;

    bool recent(uint32_t now) const {
        return !endpoint.empty() && now - lastSample < VGN_HISTORY_MS;
    }
};

static bool RestoreVgnLevel(VgnSmoothState& state, uint64_t record, uint64_t nowSeconds, uint32_t tick) {
    const uint64_t saved = record >> 8;
    const int level = record & 255;
    if (!saved || saved > nowSeconds || nowSeconds - saved >= VGN_HISTORY_MS / 1000 ||
        level < 1 || level > 100) return false;
    state = {};
    state.endpoint = L"history";
    state.lastSample = tick - static_cast<uint32_t>((nowSeconds - saved) * 1000);
    state.display = level;
    return true;
}

static int VgnInitialLevel(int previous, int target, uint32_t seconds) {
    if (seconds < 60) return previous;
    if (seconds >= VGN_HISTORY_MS / 1000) return target;
    const double upper = std::min(100.0, previous + seconds * 0.028);
    const double lower = std::max(0.0, previous - seconds * 0.014);
    if (target > upper) return (int)std::lround(upper);
    if (target < lower) return (int)std::lround(lower);
    return previous;
}

static int VgnSmoothLevel(VgnSmoothState& state, const std::wstring& endpoint, int rawLevel,
                          int voltage, bool charging, uint32_t nowTick) {
    const int target = voltage > 0 ? VgnVoltageToLevel(voltage, charging) : rawLevel;
    if (target < 1 || target > 100) return -1;
    const bool recent = state.recent(nowTick);
    if (!recent || state.endpoint != endpoint || state.charging != charging) {
        if (!recent) state.display = target;
        else if (state.endpoint == L"history") {
            state.display = VgnInitialLevel(state.display, target, (nowTick - state.lastSample) / 1000);
        }
        state.endpoint = endpoint;
        state.charging = charging;
        state.lastFast = state.lastSlow = nowTick;
        state.fullCount = 0;
        state.lowBattery = false;
    } else {
        const int fastSteps = (nowTick - state.lastFast) / 10000;
        const int slowSteps = (nowTick - state.lastSlow) / 60000;
        state.lastFast += fastSteps * 10000;
        state.lastSlow += slowSteps * 60000;
        if (!charging) {
            state.display -= std::min(fastSteps, std::max(0, state.display - target));
        } else if (state.display >= 85 && state.target >= 95) {
            if (state.display < 99) state.display = std::min(99, state.display + slowSteps);
        } else if (state.target < 100) {
            const int limit = std::min(85, state.target - 10);
            state.display += std::min(fastSteps, std::max(0, limit - state.display));
        }
    }
    state.target = target;
    state.lastSample = nowTick;
    if (charging) {
        state.fullCount = rawLevel == 100 ? std::min(8, state.fullCount + 1) : 0;
        if (state.fullCount == 8) state.display = 100;
    } else {
        if (voltage > 0 && rawLevel <= 100 && std::abs(rawLevel - target) <= 5 &&
            std::min(rawLevel, target) - state.display > 10) {
            state.display = target;
        }
        if (rawLevel == 0) state.display = 0;
        else if (state.display >= 15 && rawLevel <= 15 && !state.lowBattery) {
            state.lowBattery = true;
            state.display = 15;
        }
    }
    return state.display;
}

}
