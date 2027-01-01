#pragma once
#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef RAPOO_CORE_EXPORTS
#define RAPOO_API __declspec(dllexport)
#else
#define RAPOO_API __declspec(dllimport)
#endif

#pragma pack(push, 1)
typedef struct {
    wchar_t id[128];
    wchar_t modelName[64];
    wchar_t defaultModelName[64];
    wchar_t brandName[32];
    wchar_t category[16];
    wchar_t connType[16];
    bool isConnected;
    bool isWired;
    bool isCharging;
    bool hasBattery;
    int battery;
    bool hasDpi;
    int dpiLevel;
    int dpiX;
    int dpiY;
    bool hasPolling;
    int pollingHz;
    bool isPinned;

    // Read-only vendor telemetry
    bool hasExtraInfo;
    int dpiStage;
    int lodTenthsMm;
    int sleepMinutes;
    int debounceMs;
    bool motionSync;
    bool angleEnabled;
    bool angleTuneValid;
    int angleTune;
} DeviceStateExport;
#pragma pack(pop)

typedef void (*CoreStateChangeCallback)();
typedef void (*CoreBarClickCallback)();
typedef void (*CoreTrayRightClickCallback)(int x, int y);

RAPOO_API bool RapooCore_Init();
RAPOO_API void RapooCore_Cleanup();

RAPOO_API void RapooCore_SetCallbacks(
    CoreStateChangeCallback onStateChange,
    CoreBarClickCallback onBarClick,
    CoreTrayRightClickCallback onTrayRightClick
);

RAPOO_API int RapooCore_GetDeviceCount();
RAPOO_API bool RapooCore_GetDevice(int index, DeviceStateExport* outState);
// Also return the precise interval for models with sub-minute sleep settings.
RAPOO_API bool RapooCore_GetDeviceWithSleepSeconds(int index, DeviceStateExport* outState, int* sleepSeconds);
RAPOO_API bool RapooCore_GetPrimaryDevice(DeviceStateExport* outState);

// IsZg4 only consults the discovery snapshot. Exchange uses its exact receiver path.
RAPOO_API bool RapooCore_IsZg4(const wchar_t* deviceId);
// Operation: 0 read property, 1 set device, 2 query receiver, 3 set receiver.
// Returns bytes read or 0 for confirmed writes. Errors: -1 unavailable, -2 timeout,
// -3 I/O, -4 invalid request, -5 incomplete or invalid response.
RAPOO_API int RapooCore_Zg4Exchange(const wchar_t* deviceId, int operation, int command,
    const uint8_t* parameters, int count, uint8_t* response, int capacity);
// F2 TURBO+ y2 channel. data is input for writes and in/out for reads.
RAPOO_API bool RapooCore_IsF2TurboPlus(const wchar_t* deviceId);
// Fixed 10-byte in/out buffer. count is the request payload length (or flash read size).
// 0 success, -1 disconnected, -2 timeout, -3 unsupported, -4 invalid request.
RAPOO_API int RapooCore_F2Exchange(const wchar_t* deviceId, int command, int address,
    uint8_t* data, int count);

RAPOO_API void RapooCore_Refresh();
RAPOO_API void RapooCore_SetPinned(const wchar_t* deviceId);
RAPOO_API void RapooCore_SetCustomName(const wchar_t* deviceId, const wchar_t* customName);

// Taskbar Bar Controls
RAPOO_API bool RapooCore_GetBarRect(RECT* outRect);
RAPOO_API void RapooCore_UpdateBar();
RAPOO_API void RapooCore_SetBarEnabled(bool enabled);
RAPOO_API bool RapooCore_IsBarEnabled();
RAPOO_API void RapooCore_SetBarPosition(int pos);
RAPOO_API int RapooCore_GetBarPosition();

RAPOO_API void RapooCore_SetBarDeviceCount(int count);
RAPOO_API int RapooCore_GetBarDeviceCount();

RAPOO_API void RapooCore_SetBarOffsetY(int offset);
RAPOO_API int RapooCore_GetBarOffsetY();
RAPOO_API void RapooCore_SetBarSpacing(int spacing);
RAPOO_API int RapooCore_GetBarSpacing();
RAPOO_API void RapooCore_SetBarShowIcon(bool show);
RAPOO_API bool RapooCore_IsBarShowIcon();
RAPOO_API void RapooCore_SetBarShowPercent(bool show);
RAPOO_API bool RapooCore_IsBarShowPercent();
RAPOO_API void RapooCore_SetBarIconSize(int size);
RAPOO_API int RapooCore_GetBarIconSize();
RAPOO_API void RapooCore_SetBarIconOffsetY(int offset);
RAPOO_API int RapooCore_GetBarIconOffsetY();
RAPOO_API void RapooCore_SetBarFontSize(int size);
RAPOO_API int RapooCore_GetBarFontSize();
RAPOO_API void RapooCore_SetBarIconColorMode(int mode);
RAPOO_API int RapooCore_GetBarIconColorMode();
RAPOO_API void RapooCore_SetBarColorMode(int mode);
RAPOO_API int RapooCore_GetBarColorMode();

RAPOO_API void RapooCore_UpdateTrayTooltip(const wchar_t* tip);

#ifdef __cplusplus
}
#endif
