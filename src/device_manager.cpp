#include "device_manager.h"
#include "zhuaudio_zg4.h"
#include "vgn_battery.h"
#include "vgn_f2.h"
#include <ctime>
extern "C" {
#include <hidsdi.h>
}
#include <setupapi.h>
#include <devpkey.h>
#include <strsafe.h>
#include "bm_log.h"
#include <cstdio>
#include <algorithm>
#include <vector>
#include <string>
#include <map>
#include <mutex>
#include <cmath>

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")

namespace Device {

static const WCHAR* REG_SUBKEY = L"Software\\rapoo-tray";
static const WCHAR* REG_BAT_SUBKEY = L"Software\\rapoo-tray\\BatteryCache";
static const WCHAR* REG_NAME_SUBKEY = L"Software\\rapoo-tray\\CustomNames";

// Windows PnP Battery Percent Property Key: {104EA319-6EE2-4701-BD47-8DDBF425BBE5}, pid 2
static const DEVPROPKEY PKEY_Win_BatteryPercent = {
    { 0x104EA319, 0x6EE2, 0x4701, { 0xBD, 0x47, 0x8D, 0xDB, 0xF4, 0x25, 0xBB, 0xE5 } }, 2
};

// ContainerId Property Key: {8C7ED206-3F8A-4827-B3AB-AE9E1FAEFC6C}, pid 2
static const DEVPROPKEY PKEY_Win_ContainerId = {
    { 0x8C7ED206, 0x3F8A, 0x4827, { 0xB3, 0xAB, 0xAE, 0x9E, 0x1F, 0xAE, 0xFC, 0x6C } }, 2
};

// FriendlyName Property Key: {A45C254E-DF1C-4EFD-8020-67D146A850E0}, pid 14
static const DEVPROPKEY PKEY_Win_FriendlyName = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14
};

// DeviceDesc Property Key: {A45C254E-DF1C-4EFD-8020-67D146A850E0}, pid 2
static const DEVPROPKEY PKEY_Win_DeviceDesc = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 2
};

// BusReportedDeviceDesc Property Key: {540B947E-8B40-45BC-A8A2-6A0B894CBDA2}, pid 4
static const DEVPROPKEY PKEY_Win_BusReportedDesc = {
    { 0x540B947E, 0x8B40, 0x45BC, { 0xA8, 0xA2, 0x6A, 0x0B, 0x89, 0x4C, 0xBD, 0xA2 } }, 4
};

static CRITICAL_SECTION g_csState;
static INIT_ONCE g_csInitOnce = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK InitCsCallback(PINIT_ONCE, PVOID, PVOID*) {
    InitializeCriticalSection(&g_csState);
    return TRUE;
}

static void EnsureCsInitialized() {
    InitOnceExecuteOnce(&g_csInitOnce, InitCsCallback, NULL, NULL);
}

static std::vector<State> g_devices;
static std::wstring g_pinnedDeviceId;
static std::vector<std::wstring> g_deviceOrder;
static StateCallback g_callback = nullptr;
static HWND g_hNotifyWnd = NULL;

static HANDLE g_hWorkerThread = NULL;
static HANDLE g_hStopEvent = NULL;
static HANDLE g_hDevChangeEvent = NULL;
static HANDLE g_hForceRefreshEvent = NULL;

// ----------------------------------------------------------------------------
// Registry Helpers
// ----------------------------------------------------------------------------

static std::wstring LoadRegistryString(const WCHAR* valName) {
    HKEY hKey;
    WCHAR buf[2048] = {0};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(buf);
        if (RegQueryValueExW(hKey, valName, NULL, &type, (LPBYTE)buf, &size) == ERROR_SUCCESS && type == REG_SZ) {
            RegCloseKey(hKey);
            return std::wstring(buf);
        }
        RegCloseKey(hKey);
    }
    return L"";
}

static void SaveRegistryString(const WCHAR* valName, const WCHAR* val) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        if (val && val[0]) {
            RegSetValueExW(hKey, valName, 0, REG_SZ, (const BYTE*)val, (DWORD)((wcslen(val) + 1) * sizeof(WCHAR)));
        } else {
            RegDeleteValueW(hKey, valName);
        }
        RegCloseKey(hKey);
    }
}

static std::wstring LoadCustomName(const WCHAR* devId) {
    if (!devId || !devId[0]) return L"";
    HKEY hKey;
    WCHAR buf[128] = {0};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_NAME_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(buf);
        if (RegQueryValueExW(hKey, devId, NULL, &type, (LPBYTE)buf, &size) == ERROR_SUCCESS && type == REG_SZ) {
            RegCloseKey(hKey);
            return std::wstring(buf);
        }
        RegCloseKey(hKey);
    }
    return L"";
}

static void SaveCustomName(const WCHAR* devId, const WCHAR* customName) {
    if (!devId || !devId[0]) return;
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_NAME_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        if (customName && customName[0]) {
            RegSetValueExW(hKey, devId, 0, REG_SZ, (const BYTE*)customName, (DWORD)((wcslen(customName) + 1) * sizeof(WCHAR)));
        } else {
            RegDeleteValueW(hKey, devId);
        }
        RegCloseKey(hKey);
    }
}

static std::vector<std::wstring> ParseDeviceOrderString(const std::wstring& raw) {
    std::vector<std::wstring> res;
    size_t start = 0;
    while (start < raw.size()) {
        size_t pos = raw.find(L'|', start);
        std::wstring token = (pos == std::wstring::npos) ? raw.substr(start) : raw.substr(start, pos - start);
        if (!token.empty() && std::find(res.begin(), res.end(), token) == res.end()) {
            res.push_back(token);
        }
        if (pos == std::wstring::npos) break;
        start = pos + 1;
    }
    return res;
}

static void SaveDeviceOrderLocked() {
    std::wstring joined;
    for (size_t i = 0; i < g_deviceOrder.size(); ++i) {
        if (i > 0) joined += L"|";
        joined += g_deviceOrder[i];
    }
    SaveRegistryString(L"DeviceOrder", joined.c_str());
}

static int LoadCachedBattery(const WCHAR* devId, int defVal = 100) {
    if (!devId || !devId[0]) return defVal;
    HKEY hKey;
    DWORD val = (DWORD)defVal;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_BAT_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, devId, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val >= 1 && val <= 100) {
                BMLOG_DEBUG("DEVICE", "电量缓存命中 设备=%ls 电量=%d", devId, (int)val);
                return (int)val;
            }
            BMLOG_WARN("DEVICE", "电量缓存值越界 设备=%ls 原值=%d，改用默认 %d",
                devId, (int)val, defVal);
        } else {
            RegCloseKey(hKey);
        }
    }
    BMLOG_DEBUG("DEVICE", "电量缓存未命中 设备=%ls，使用默认 %d", devId, defVal);
    return defVal;
}

static void SaveCachedBattery(const WCHAR* devId, int battery) {
    if (!devId || !devId[0] || battery < 1 || battery > 100) {
        BMLOG_TRACE("DEVICE", "跳过保存电量缓存 设备=%ls 电量=%d（空 id 或越界）",
            devId ? devId : L"(null)", battery);
        return;
    }
    BMLOG_DEBUG("DEVICE", "保存电量缓存 设备=%ls 电量=%d", devId, battery);
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_BAT_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)battery;
        RegSetValueExW(hKey, devId, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static std::wstring GuidToString(const GUID& g) {
    WCHAR buf[64] = {0};
    StringCchPrintfW(
        buf, ARRAYSIZE(buf),
        L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        g.Data1, g.Data2, g.Data3,
        g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
        g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]
    );
    return buf;
}

// ----------------------------------------------------------------------------
// Rapoo Model Table & Multi-Device Endpoint Discovery
// ----------------------------------------------------------------------------

struct RapooModelEntry {
    const WCHAR* pidKeyword;
    const WCHAR* modelName;
};

static const RapooModelEntry VERIFIED_MODELS[] = {
    // VT0 系列
    { L"144a", L"雷柏 VT0 MAX 大师版" }, { L"464a", L"雷柏 VT0 MAX 大师版" },
    { L"14a1", L"雷柏 VT0 Air MAX" },    { L"46a1", L"雷柏 VT0 Air MAX" },
    { L"1420", L"雷柏 VT0 MAX" },        { L"4620", L"雷柏 VT0 MAX" },
    { L"1410", L"雷柏 VT0" },            { L"4610", L"雷柏 VT0" },

    // VT1 系列
    { L"1b0a", L"雷柏 VT1S MAX V2" },    { L"4b0a", L"雷柏 VT1S MAX V2" },
    { L"146a", L"雷柏 VT1S V2" },        { L"466a", L"雷柏 VT1S V2" },
    { L"1444", L"雷柏 VT1 MAX" },        { L"4644", L"雷柏 VT1 MAX" },
    { L"1a11", L"雷柏 VT1 SE" },         { L"4a11", L"雷柏 VT1 SE" },
    { L"1415", L"雷柏 VT1" },            { L"4615", L"雷柏 VT1" },

    // VT2 系列
    { L"1475", L"雷柏 VT2 MAX 大师版 V2" },  { L"4675", L"雷柏 VT2 MAX 大师版 V2" },
    { L"1b12", L"雷柏 VT2 Air MAX V2" },     { L"4b12", L"雷柏 VT2 Air MAX V2" },
    { L"1b09", L"雷柏 VT2 MAX V2" },         { L"4b09", L"雷柏 VT2 MAX V2" },
    { L"1b21", L"雷柏 VT2 RT 大师版 V2" },   { L"4b21", L"雷柏 VT2 RT 大师版 V2" },
    { L"1b20", L"雷柏 VT2 RT V2" },          { L"4b20", L"雷柏 VT2 RT V2" },
    { L"1472", L"雷柏 VT2 ULTRA V2" },       { L"4672", L"雷柏 VT2 ULTRA V2" },
    { L"1468", L"雷柏 VT2 V2" },             { L"4668", L"雷柏 VT2 V2" },
    { L"1423", L"雷柏 VT2 MAX" },            { L"4623", L"雷柏 VT2 MAX" },
    { L"1422", L"雷柏 VT2" },                { L"4622", L"雷柏 VT2" },
    { L"14a4", L"雷柏 VT2K MAX" },           { L"46a4", L"雷柏 VT2K MAX" },
    { L"1476", L"雷柏 VT2S MAX 大师版 V2" }, { L"4676", L"雷柏 VT2S MAX 大师版 V2" },
    { L"1b13", L"雷柏 VT2S Air MAX V2" },    { L"4b13", L"雷柏 VT2S Air MAX V2" },
    { L"1b04", L"雷柏 VT2S MAX V2" },        { L"4b04", L"雷柏 VT2S MAX V2" },
    { L"145d", L"雷柏 VT2S V2" },            { L"465d", L"雷柏 VT2S V2" },

    // VT3 系列
    { L"146d", L"雷柏 VT3 MAX 大师版 V2" },  { L"466d", L"雷柏 VT3 MAX 大师版 V2" },
    { L"1b0c", L"雷柏 VT3 Air MAX V2" },     { L"4b0c", L"雷柏 VT3 Air MAX V2" },
    { L"1b06", L"雷柏 VT3 MAX V2" },         { L"4b06", L"雷柏 VT3 MAX V2" },
    { L"14a5", L"雷柏 VT3 PRO V2" },         { L"46a5", L"雷柏 VT3 PRO V2" },
    { L"1462", L"雷柏 VT3 V2" },             { L"4662", L"雷柏 VT3 V2" },
    { L"1417", L"雷柏 VT3 MAX" },            { L"4617", L"雷柏 VT3 MAX" },
    { L"1412", L"雷柏 VT3" },                { L"4612", L"雷柏 VT3" },
    { L"146e", L"雷柏 VT3S MAX 大师版 V2" }, { L"466e", L"雷柏 VT3S MAX 大师版 V2" },
    { L"144b", L"雷柏 VT3S MAX 大师版" },    { L"464b", L"雷柏 VT3S MAX 大师版" },
    { L"1b0d", L"雷柏 VT3S Air MAX V2" },    { L"4b0d", L"雷柏 VT3S Air MAX V2" },
    { L"14a2", L"雷柏 VT3S Air MAX" },       { L"46a2", L"雷柏 VT3S Air MAX" },
    { L"1b07", L"雷柏 VT3S MAX V2" },        { L"4b07", L"雷柏 VT3S MAX V2" },
    { L"1421", L"雷柏 VT3S MAX" },           { L"4621", L"雷柏 VT3S MAX" },
    { L"14a6", L"雷柏 VT3S PRO V2" },        { L"46a6", L"雷柏 VT3S PRO V2" },
    { L"1464", L"雷柏 VT3S V2" },            { L"4664", L"雷柏 VT3S V2" },
    { L"1406", L"雷柏 VT3S" },               { L"4606", L"雷柏 VT3S" },
    { L"1411", L"雷柏 VT3S" },               { L"4611", L"雷柏 VT3S" },

    // VT4 / VT6 系列
    { L"1477", L"雷柏 VT4 MAX 大师版 V2" },  { L"4677", L"雷柏 VT4 MAX 大师版 V2" },
    { L"1b14", L"雷柏 VT4 Air MAX V2" },     { L"4b14", L"雷柏 VT4 Air MAX V2" },
    { L"1b03", L"雷柏 VT4 MAX V2" },         { L"4b03", L"雷柏 VT4 MAX V2" },
    { L"145b", L"雷柏 VT4 V2" },             { L"465b", L"雷柏 VT4 V2" },
    { L"1452", L"雷柏 VT6 MAX" },            { L"4652", L"雷柏 VT6 MAX" },
    { L"1451", L"雷柏 VT6" },                { L"4651", L"雷柏 VT6" },

    // VT7 / VT8 系列
    { L"1470", L"雷柏 VT7 MAX 大师版 V2" },  { L"4670", L"雷柏 VT7 MAX 大师版 V2" },
    { L"1b0e", L"雷柏 VT7 Air MAX V2" },     { L"4b0e", L"雷柏 VT7 Air MAX V2" },
    { L"1b05", L"雷柏 VT7 MAX V2" },         { L"4b05", L"雷柏 VT7 MAX V2" },
    { L"14a7", L"雷柏 VT7 PRO V2" },         { L"46a7", L"雷柏 VT7 PRO V2" },
    { L"1a00", L"雷柏 VT7 SE" },             { L"4a00", L"雷柏 VT7 SE" },
    { L"1460", L"雷柏 VT7 V2" },             { L"4660", L"雷柏 VT7 V2" },
    { L"1416", L"雷柏 VT7 MAX" },            { L"4616", L"雷柏 VT7 MAX" },
    { L"1413", L"雷柏 VT7" },                { L"4613", L"雷柏 VT7" },
    { L"1471", L"雷柏 VT7S MAX 大师版 V2" }, { L"4671", L"雷柏 VT7S MAX 大师版 V2" },
    { L"1b0f", L"雷柏 VT7S Air MAX V2" },    { L"4b0f", L"雷柏 VT7S Air MAX V2" },
    { L"1b02", L"雷柏 VT7S MAX V2" },        { L"4b02", L"雷柏 VT7S MAX V2" },
    { L"14a8", L"雷柏 VT7S PRO V2" },        { L"46a8", L"雷柏 VT7S PRO V2" },
    { L"1459", L"雷柏 VT7S V2" },            { L"4659", L"雷柏 VT7S V2" },
    { L"1478", L"雷柏 VT8 MAX 大师版 V2" },  { L"4678", L"雷柏 VT8 MAX 大师版 V2" },
    { L"1b15", L"雷柏 VT8 Air MAX V2" },     { L"4b15", L"雷柏 VT8 Air MAX V2" },
    { L"1b0b", L"雷柏 VT8 MAX V2" },         { L"4b0b", L"雷柏 VT8 MAX V2" },
    { L"146c", L"雷柏 VT8 V2" },             { L"466c", L"雷柏 VT8 V2" },

    // VT9 系列
    { L"1473", L"雷柏 VT9 MAX 大师版 V2" },  { L"4673", L"雷柏 VT9 MAX 大师版 V2" },
    { L"1b10", L"雷柏 VT9 Air MAX V2" },     { L"4b10", L"雷柏 VT9 Air MAX V2" },
    { L"1b08", L"雷柏 VT9 MAX V2" },         { L"4b08", L"雷柏 VT9 MAX V2" },
    { L"14a9", L"雷柏 VT9 PRO V2" },         { L"46a9", L"雷柏 VT9 PRO V2" },
    { L"1466", L"雷柏 VT9 V2" },             { L"4666", L"雷柏 VT9 V2" },
    { L"1418", L"雷柏 VT9 MAX" },            { L"4618", L"雷柏 VT9 MAX" },
    { L"1414", L"雷柏 VT9" },                { L"4614", L"雷柏 VT9" },
    { L"1474", L"雷柏 VT9S MAX 大师版 V2" }, { L"4674", L"雷柏 VT9S MAX 大师版 V2" },
    { L"1b11", L"雷柏 VT9S Air MAX V2" },    { L"4b11", L"雷柏 VT9S Air MAX V2" },
    { L"1b01", L"雷柏 VT9S MAX V2" },        { L"4b01", L"雷柏 VT9S MAX V2" },
    { L"14aa", L"雷柏 VT9S PRO V2" },        { L"46aa", L"雷柏 VT9S PRO V2" },
    { L"1453", L"雷柏 VT9S V2" },            { L"4653", L"雷柏 VT9S V2" },

    // 底座 / 接收器 / 键盘
    { L"4827", L"雷柏 P5 PLUS 幻彩充底座" },
    { L"4825", L"雷柏 P6 PLUS 充底座" },
    { L"1924", L"雷柏 V700DIY-98" },         { L"4824", L"雷柏 V700DIY-98" },
    { L"1905", L"雷柏 V700DIY-98" },         { L"4805", L"雷柏 V700DIY-98" },
    { L"1906", L"雷柏 V700DIY-87" },         { L"4806", L"雷柏 V700DIY-87" },
    { L"1907", L"雷柏 V700DIY-75" },         { L"4807", L"雷柏 V700DIY-75" },
};

static void ResolveRapooModelName(const WCHAR* targetPid, const WCHAR* usbProductStr, WCHAR* outModel, DWORD maxModelLen) {
    if (!outModel || maxModelLen == 0) return;
    for (const auto& entry : VERIFIED_MODELS) {
        if (targetPid && wcsstr(targetPid, entry.pidKeyword)) {
            StringCchCopyW(outModel, maxModelLen, entry.modelName);
            return;
        }
    }
    if (usbProductStr && usbProductStr[0] && _wcsicmp(usbProductStr, L"Rapoo Gaming Device") != 0) {
        StringCchCopyW(outModel, maxModelLen, usbProductStr);
        return;
    }
    StringCchCopyW(outModel, maxModelLen, L"雷柏无线鼠标");
}

struct RapooEndpointGroup {
    std::wstring id;
    std::wstring pid;
    std::wstring modelName;
    std::wstring pathStatus;
    std::wstring pathControl;
    std::wstring pathFeature;
    USHORT statusInLen = 0;
    USHORT controlOutLen = 0;
    bool isWired = false;

    bool hasTelemetry() const {
        return (statusInLen >= 19 && controlOutLen >= 33);
    }
};

struct ActiveRapooSession {
    RapooEndpointGroup info;
    HANDLE hStatus = INVALID_HANDLE_VALUE;
    HANDLE hControl = INVALID_HANDLE_VALUE;
    HANDLE hFeature = INVALID_HANDLE_VALUE;
    HANDLE hReadEvent = NULL;
    OVERLAPPED ov = {0};
    BYTE readBuf[65] = {0};
    bool readPending = false;
    bool gotFirstPacket = false;
    State state;
};

static bool PingRapooSession(ActiveRapooSession& sess, int& outHz) {
    if (!sess.info.hasTelemetry() || sess.hControl == INVALID_HANDLE_VALUE || sess.hFeature == INVALID_HANDLE_VALUE) {
        BMLOG_TRACE("DEVICE", "跳过 Rapoo 心跳：会话不完整 设备=%ls telemetry=%d control=%p feature=%p",
            sess.state.id, (int)sess.info.hasTelemetry(),
            (void*)sess.hControl, (void*)sess.hFeature);
        return false;
    }
    BMLOG_TRACE("DEVICE", "Rapoo 心跳请求 设备=%ls", sess.state.id);

    BYTE outBuf[33] = {0};
    DWORD pktSize = Rapoo::BuildReadCommand(Rapoo::BANK_SYSTEM, Rapoo::ADDR_POLLING_HZ, 1, outBuf, sizeof(outBuf));

    DWORD written = 0;
    OVERLAPPED ov = {0};
    ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    BOOL wOk = WriteFile(sess.hControl, outBuf, pktSize, &written, &ov);
    if (!wOk && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, 250) == WAIT_OBJECT_0) {
            GetOverlappedResult(sess.hControl, &ov, &written, FALSE);
            wOk = (written == pktSize);
        } else {
            CancelIo(sess.hControl);
            wOk = FALSE;
        }
    }
    CloseHandle(ov.hEvent);
    if (!wOk) return false;

    // On VT_nrf54L dongles, Feature(0x08) returns 0x02 (busy_ack_value) while waiting for RF response
    BYTE readVal = 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        Sleep(18);
        BYTE featBuf[33] = {0};
        featBuf[0] = Rapoo::REPORT_ID_FEATURE;
        BOOL fOk = HidD_GetFeature(sess.hFeature, featBuf, sizeof(featBuf));
        if (!fOk) continue;

        if (Rapoo::ParseFeatureRead(featBuf, sizeof(featBuf), 1, &readVal)) {
            outHz = Rapoo::CodeToPollingHz(readVal);
            BMLOG_DEBUG("DEVICE", "Rapoo 心跳成功 设备=%ls 回报率=%dHz 原始码=%u",
                sess.state.id, outHz, (unsigned)readVal);
            return true;
        }
        bool isBusy = (featBuf[0] == 0x02) || (featBuf[0] == Rapoo::REPORT_ID_FEATURE && featBuf[1] == 0x02);
        if (!isBusy) break;
    }

    BMLOG_DEBUG("DEVICE", "Rapoo 心跳无响应（可能休眠）设备=%ls", sess.state.id);
    return false;
}

static void SendRapooUnlock(HANDLE hControl) {
    if (hControl == INVALID_HANDLE_VALUE) {
        BMLOG_DEBUG("DEVICE", "跳过 Rapoo 解锁：控制句柄无效");
        return;
    }
    BMLOG_DEBUG("DEVICE", "发送 Rapoo 只读解锁握手 (0xA5 0xA3)");
    BYTE buf[33] = {0};
    DWORD written = 0;
    OVERLAPPED uOv = {0};
    uOv.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);

    // 1. Send 0xA5 0xA3 read-only unlock handshake
    DWORD uSize = Rapoo::BuildUnlockPacket(buf, sizeof(buf));
    WriteFile(hControl, buf, uSize, &written, &uOv);
    WaitForSingleObject(uOv.hEvent, 150);

    Sleep(20);

    // 2. Send 0xA7 read_work_mode to trigger immediate 0x07 status input report on VT_nrf54L dongles
    ResetEvent(uOv.hEvent);
    DWORD sSize = Rapoo::BuildRequestStatusPacket(buf, sizeof(buf));
    WriteFile(hControl, buf, sSize, &written, &uOv);
    WaitForSingleObject(uOv.hEvent, 150);

    CloseHandle(uOv.hEvent);
}

// Discover ALL connected Rapoo devices simultaneously (no upper limit)
static std::vector<RapooEndpointGroup> DiscoverAllRapooGroups() {
    std::map<std::wstring, RapooEndpointGroup> groups;

    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);

    HDEVINFO hDevInfo = SetupDiGetClassDevsW(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hDevInfo == INVALID_HANDLE_VALUE) {
        BMLOG_LASTERROR(BmLog::Level::Error, "DEVICE", "SetupDiGetClassDevsW(HID)");
        return {};
    }

    SP_DEVICE_INTERFACE_DATA devData = {0};
    devData.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(hDevInfo, NULL, &hidGuid, i, &devData); ++i) {
        DWORD reqSize = 0;
        SetupDiGetDeviceInterfaceDetailW(hDevInfo, &devData, NULL, 0, &reqSize, NULL);
        if (reqSize == 0) continue;

        PSP_DEVICE_INTERFACE_DETAIL_DATA_W pDetail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(reqSize);
        if (!pDetail) continue;
        pDetail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        SP_DEVINFO_DATA devInfo = {0};
        devInfo.cbSize = sizeof(SP_DEVINFO_DATA);

        if (SetupDiGetDeviceInterfaceDetailW(hDevInfo, &devData, pDetail, reqSize, NULL, &devInfo)) {
            WCHAR lowerPath[MAX_PATH] = {0};
            StringCchCopyW(lowerPath, MAX_PATH, pDetail->DevicePath);
            _wcslwr_s(lowerPath, MAX_PATH);

            if (wcsstr(lowerPath, L"vid_24ae")) {
                WCHAR pidStr[16] = L"pid_0000";
                const WCHAR* pPid = wcsstr(lowerPath, L"pid_");
                if (pPid) {
                    StringCchCopyNW(pidStr, ARRAYSIZE(pidStr), pPid, 8);
                }

                // Group interfaces belonging to the same physical device via ContainerId
                GUID containerGuid = {0};
                DEVPROPTYPE propType = 0;
                std::wstring groupKey = pidStr;
                if (SetupDiGetDevicePropertyW(hDevInfo, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                    groupKey = std::wstring(pidStr) + L"_" + GuidToString(containerGuid);
                }

                auto& grp = groups[groupKey];
                if (grp.id.empty()) {
                    grp.id = L"RAPOO_" + groupKey;
                    grp.pid = pidStr;
                    grp.isWired = (wcsstr(pidStr, L"pid_46") != nullptr ||
                                   wcsstr(pidStr, L"pid_4a") != nullptr ||
                                   wcsstr(pidStr, L"pid_4b") != nullptr);
                }

                HANDLE hProbe = CreateFileW(pDetail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                if (hProbe == INVALID_HANDLE_VALUE) {
                    hProbe = CreateFileW(pDetail->DevicePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                }
                if (hProbe == INVALID_HANDLE_VALUE) {
                    hProbe = CreateFileW(pDetail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                }

                if (hProbe != INVALID_HANDLE_VALUE) {
                    WCHAR prodName[64] = {0};
                    HidD_GetProductString(hProbe, prodName, sizeof(prodName));
                    if (grp.modelName.empty()) {
                        WCHAR resolved[64] = {0};
                        ResolveRapooModelName(pidStr, prodName, resolved, 64);
                        grp.modelName = resolved;
                    }

                    PHIDP_PREPARSED_DATA pData = NULL;
                    if (HidD_GetPreparsedData(hProbe, &pData)) {
                        HIDP_CAPS caps;
                        if (HidP_GetCaps(pData, &caps) == HIDP_STATUS_SUCCESS && caps.UsagePage == 0xFF00) {
                            if (caps.Usage == 0x000E || caps.OutputReportByteLength == 33) {
                                if (caps.OutputReportByteLength >= grp.controlOutLen) {
                                    grp.pathControl = pDetail->DevicePath;
                                    grp.controlOutLen = caps.OutputReportByteLength;
                                }
                            } else if (caps.Usage == 0x000F || (caps.FeatureReportByteLength == 33 && caps.Usage != 0x0010)) {
                                grp.pathFeature = pDetail->DevicePath;
                            } else if (caps.Usage == 0x0002 || (caps.InputReportByteLength >= 19 && wcsstr(lowerPath, L"col09")) || (caps.InputReportByteLength == 19 && caps.Usage != 0x000E)) {
                                if (caps.InputReportByteLength >= grp.statusInLen) {
                                    grp.pathStatus = pDetail->DevicePath;
                                    grp.statusInLen = caps.InputReportByteLength;
                                }
                            }
                        }
                        HidD_FreePreparsedData(pData);
                    }
                    CloseHandle(hProbe);
                }
            }
        }
        free(pDetail);
    }

    SetupDiDestroyDeviceInfoList(hDevInfo);

    std::vector<RapooEndpointGroup> result;
    for (auto& kv : groups) {
        if (!kv.second.pathStatus.empty() && !kv.second.pathControl.empty()) {
            result.push_back(std::move(kv.second));
        }
    }
    return result;
}

// ----------------------------------------------------------------------------
// Multi-Brand External Device Discovery (Bluetooth LE, Logitech HID++,
// Razer, ATK, Standard HID Battery System, and PnP Battery Peripherals)
// ----------------------------------------------------------------------------

static void InferBrandAndCategory(const std::wstring& name, const std::wstring& hwid, State& st) {
    std::wstring lowerName = name;
    for (auto& c : lowerName) c = towlower(c);
    std::wstring lowerHw = hwid;
    for (auto& c : lowerHw) c = towlower(c);

    const bool isZhuAudio = lowerName.find(L"zhuaudio") != std::wstring::npos ||
                            lowerName.find(L"竹林鸟") != std::wstring::npos;

    // Brand detection
    if (isZhuAudio) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"竹林鸟 ZhuAudio");
    } else if (lowerHw.find(L"vid_046d") != std::wstring::npos || lowerName.find(L"logi") != std::wstring::npos || lowerName.find(L"g pro") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"罗技 Logitech");
    } else if (lowerHw.find(L"vid_36f9") != std::wstring::npos || lowerName.find(L"xiberia") != std::wstring::npos || lowerName.find(L"西伯利亚") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"西伯利亚 Xiberia");
    } else if (lowerHw.find(L"vid_1532") != std::wstring::npos || lowerName.find(L"razer") != std::wstring::npos || lowerName.find(L"viper") != std::wstring::npos || lowerName.find(L"deathadder") != std::wstring::npos || lowerName.find(L"orochi") != std::wstring::npos || lowerName.find(L"basilisk") != std::wstring::npos || lowerName.find(L"naga") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"雷蛇 Razer");
    } else if (lowerHw.find(L"vid_32c2") != std::wstring::npos || lowerName.find(L"hyeku") != std::wstring::npos || lowerName.find(L"黑峡谷") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"黑峡谷 Hyeku");
    } else if (lowerHw.find(L"vid_373b") != std::wstring::npos || lowerName.find(L"atk") != std::wstring::npos || lowerName.find(L"vxe") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"ATK / VXE");
    } else if (lowerHw.find(L"vid_391d") != std::wstring::npos || lowerHw.find(L"vid_3837") != std::wstring::npos || lowerHw.find(L"vid_258a") != std::wstring::npos || lowerName.find(L"vgn") != std::wstring::npos || lowerName.find(L"vgnlab") != std::wstring::npos || lowerName.find(L"v-gn") != std::wstring::npos || lowerName.find(L"v game now") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"VGN 游戏外设");
    } else if (lowerHw.find(L"vid_045e") != std::wstring::npos || lowerName.find(L"xbox") != std::wstring::npos || lowerName.find(L"surface") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"微软 Microsoft");
    } else if (lowerHw.find(L"vid_054c") != std::wstring::npos || lowerName.find(L"dualsense") != std::wstring::npos || lowerName.find(L"dualshock") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"索尼 Sony");
    } else if (lowerHw.find(L"vid_05ac") != std::wstring::npos || lowerName.find(L"airpods") != std::wstring::npos || lowerName.find(L"magic") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"苹果 Apple");
    } else if (lowerHw.find(L"vid_3434") != std::wstring::npos || lowerName.find(L"keychron") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"Keychron");
    } else if (lowerName.find(L"pulsar") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"Pulsar");
    } else if (lowerName.find(L"lamzu") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"Lamzu");
    } else if (lowerHw.find(L"bth") != std::wstring::npos) {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"蓝牙无线外设");
    } else {
        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"通用无线外设");
    }

    // Category detection
    if (isZhuAudio) {
        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"headset");
    } else if (lowerName.find(L"mouse") != std::wstring::npos || lowerName.find(L"鼠标") != std::wstring::npos ||
        lowerName.find(L"viper") != std::wstring::npos || lowerName.find(L"superlight") != std::wstring::npos ||
        lowerName.find(L"mx master") != std::wstring::npos || lowerName.find(L"mx anywhere") != std::wstring::npos ||
        lowerName.find(L"orochi") != std::wstring::npos || lowerName.find(L"deathadder") != std::wstring::npos ||
        lowerName.find(L"basilisk") != std::wstring::npos || lowerName.find(L"naga") != std::wstring::npos ||
        lowerName.find(L"dragonfly") != std::wstring::npos || lowerName.find(L"f1 ") != std::wstring::npos ||
        lowerName.find(L"f2 ") != std::wstring::npos || lowerName.find(L"y2 ") != std::wstring::npos ||
        lowerName.find(L"y3 ") != std::wstring::npos || lowerName.find(L"l8 ") != std::wstring::npos) {
        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"mouse");
    } else if (lowerHw.find(L"vid_32c2") != std::wstring::npos || lowerName.find(L"keyboard") != std::wstring::npos || lowerName.find(L"键盘") != std::wstring::npos ||
               lowerName.find(L"keychron") != std::wstring::npos || lowerName.find(L"hyeku") != std::wstring::npos || lowerName.find(L"黑峡谷") != std::wstring::npos ||
               lowerName.find(L"ace") != std::wstring::npos || lowerName.find(L"neon") != std::wstring::npos ||
               lowerName.find(L"n75") != std::wstring::npos || lowerName.find(L"s99") != std::wstring::npos ||
               lowerName.find(L"v-kit") != std::wstring::npos || lowerName.find(L"v board") != std::wstring::npos ||
               lowerName.find(L"v66") != std::wstring::npos || lowerName.find(L"v75") != std::wstring::npos ||
               lowerName.find(L"v87") != std::wstring::npos || lowerName.find(L"v100") != std::wstring::npos) {
        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"keyboard");
    } else if (lowerName.find(L"headset") != std::wstring::npos || lowerName.find(L"headphone") != std::wstring::npos ||
               lowerName.find(L"airpods") != std::wstring::npos || lowerName.find(L"buds") != std::wstring::npos ||
               lowerName.find(L"xiberia") != std::wstring::npos || lowerName.find(L"耳机") != std::wstring::npos) {
        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"headset");
    } else if (lowerName.find(L"controller") != std::wstring::npos || lowerName.find(L"gamepad") != std::wstring::npos ||
               lowerName.find(L"xbox") != std::wstring::npos || lowerName.find(L"dualsense") != std::wstring::npos ||
               lowerName.find(L"手柄") != std::wstring::npos) {
        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"gamepad");
    } else {
        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"device");
    }

    // Connection type - determined by USB VID+PID of the enumerated node.
    // VGN empirical mapping (verified by plugging/unplugging the cable):
    //   VID_391D PID_1036 -> USB cable connection (appears only when cable is plugged in)
    //   VID_391D PID_1A31 -> 2.4G RF receiver (present even when cable is unplugged)
    //   VID_3837          -> wired (Ace 68 Air 2 is a pure-wired keyboard)
    bool isVgnPid1036 = (lowerHw.find(L"pid_1036") != std::wstring::npos);

    if (lowerHw.find(L"bth") != std::wstring::npos || lowerHw.find(L"bluetooth") != std::wstring::npos) {
        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"蓝牙 BLE");
        st.isWired = false;
    } else if (lowerHw.find(L"vid_391d") != std::wstring::npos) {
        if (isVgnPid1036) {
            StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"USB 有线");
            st.isWired = true;
        } else {
            StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G 无线");
            st.isWired = false;
        }
    } else if (lowerHw.find(L"vid_3837") != std::wstring::npos || lowerHw.find(L"vid_258a") != std::wstring::npos) {
        // VID_3837 verified as wired (Ace 68 Air 2 pure-wired keyboard)
        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"USB 有线");
        st.isWired = true;
    } else if (lowerHw.find(L"vid_1532") != std::wstring::npos) {
        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G HyperSpeed");
        st.isWired = false;
    } else if (lowerHw.find(L"vid_32c2") != std::wstring::npos) {
        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G 无线");
        st.isWired = false;
    } else {
        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"无线连接");
        st.isWired = false;
    }
}

// Cache last known Xiberia headset state by container key so transient RF/HID timeouts never drop the device
static std::map<std::wstring, State> g_xiberiaLastState;

// Per-interface probe cache (device path -> product name + feature report length).
// Probing requires opening a HID handle and issuing synchronous IO, which contends with the
// OS input path and causes micro-stutter in games while the mouse is moving fast.
// So we probe each interface only once and reuse the result on every later scan.
struct VgnIfaceInfo {
    std::wstring prod = L"VGN 外设";
    USHORT usagePage = 0;
    USHORT inLen = 0;
    USHORT outLen = 0;
    // Battery lives on the UsagePage 0xFF02 collection, which carries 17-byte in/out reports.
    bool isBatteryIface = false;
    bool isF2TurboPlus = false;
};
static std::map<std::wstring, VgnIfaceInfo> g_vgnIfaceCache;

// The flyout only consults the last discovery snapshot. Never wait for HID on the UI thread.
using F2Paths = std::map<std::wstring, std::wstring, std::less<>>;
static F2Paths g_f2Paths;
static std::mutex g_f2PathsMutex;
static std::mutex g_vgnIoMutex;

static bool IsF2Interface(HANDLE device, const HIDP_CAPS& caps, const WCHAR* product) {
    HIDD_ATTRIBUTES attributes = {};
    attributes.Size = sizeof(attributes);
    return caps.UsagePage == 0xFF02 && caps.Usage == 2 &&
           caps.InputReportByteLength == 17 && caps.OutputReportByteLength == 17 &&
           _wcsicmp(product, L"Dragonfly F2 Turbo+") == 0 &&
           HidD_GetAttributes(device, &attributes) && VgnF2::IsModel(attributes.VendorID, attributes.ProductID);
}

// Battery refresh throttle for VGN. The official client refreshes the battery every 5 seconds;
// that is too aggressive for a tray app that runs 24/7, so use 60 seconds. The cached value is
// served in between, and a plug/unplug event triggers an immediate rescan via PnP.
// The tick is tracked per device: a single global tick meant only the first VGN interface of a
// scan was ever queried, so every other interface and every other device stayed stale for the
// whole interval. It is also only advanced after the IO actually ran, so a failed open is retried
// on the next scan instead of blocking that device for a minute.
static std::map<std::wstring, DWORD> g_vgnLastQueryTick;
static std::map<std::wstring, DWORD> g_vgnInfoTick;
static const DWORD VGN_QUERY_INTERVAL_MS = 60000;

// Drop the throttle so the next scan queries VGN battery immediately (manual refresh).
static void ResetVgnQueryThrottle() {
    g_vgnLastQueryTick.clear();
    g_vgnInfoTick.clear();
    g_vgnIfaceCache.clear();
}

// VGN battery protocol, confirmed against the official V HUB driver (app.asar ->
// dist/renderer/assets/index-*.js: getCrc / Command.BatteryLevel / voltageToLevel).
// The battery is NOT exposed through any Feature Report: the only feature-report collection
// (UsagePage 0xFF04) answers with a constant [06 00 00 64 64 64 DC 88], whose 0x64 bytes are not
// the battery level. The real value lives on the UsagePage 0xFF02 collection, which uses 17-byte
// input/output reports with report ID 0x08:
//   request : [0]=0x08 [1]=cmd [2..15]=0x00 [16]=0x55 - sum([0..15])
//   response: [0]=0x08 [1]=cmd echo [5]=sub-type [6]=raw level [7]=charging (1 = yes)
//             [8..9]=voltage mV (BE) [16]=checksum
// Frame layout (Windows buffer, report id included):
//   [0]=0x08 [1]=cmd [2]=0 [3]=addrHi [4]=addrLo [5]=len [6..15]=payload [16]=checksum
// The official driver always runs the full sequence before asking for the battery
// (JmServe::getOnlineInterval): DeviceOnLine(0x03) -> PCDriverStatus(0x02) -> ReadFlashData(0x08)
// -> BatteryLevel(0x04). The dongle answers 0x03 on its own, but an idle mouse stays silent on
// 0x04 until the driver has really talked to it, so a battery-only query fails silently and the
// tray keeps a stale cached percentage.
// The read has to be armed before the write, otherwise the response can be missed.
static const int VGN_REPORT_LEN = 17;
static const BYTE VGN_REPORT_ID = 0x08;
static const BYTE VGN_CMD_DRIVER_STATUS = 0x02;
static const BYTE VGN_CMD_ONLINE = 0x03;
static const BYTE VGN_CMD_BATTERY = 0x04;
static const BYTE VGN_CMD_READ_FLASH = 0x08;

static bool VgnChecksumValid(const BYTE* buf) {
    BYTE sum = 0;
    for (int i = 0; i < VGN_REPORT_LEN - 1; ++i) sum = (BYTE)(sum + buf[i]);
    return (BYTE)(0x55 - sum) == buf[VGN_REPORT_LEN - 1];
}

static std::map<std::wstring, VgnSmoothState> g_vgnSmooth;

static VgnSmoothState& VgnHistory(const std::wstring& modelKey) {
    auto [entry, inserted] = g_vgnSmooth.try_emplace(modelKey);
    if (inserted) {
        uint64_t record = 0;
        DWORD bytes = sizeof(record);
        const auto name = L"VgnHistory:" + modelKey;
        if (RegGetValueW(HKEY_CURRENT_USER, REG_BAT_SUBKEY, name.c_str(), RRF_RT_REG_QWORD,
                nullptr, &record, &bytes) == ERROR_SUCCESS &&
            RestoreVgnLevel(entry->second, record, std::time(nullptr), GetTickCount())) {
            BMLOG_INFO("VGN", "恢复近期电量 %ls %d%%", modelKey.c_str(), entry->second.display);
        }
    }
    return entry->second;
}

// Build a 17-byte request frame. [3..4] carry the flash address, [5] the length (flash read length
// or payload length) and [6..] an optional value payload, matching the official driver.
static void VgnBuildFrame(BYTE* req, BYTE cmd, BYTE addrHi, BYTE addrLo, BYTE len,
                          const BYTE* payload, int plen) {
    memset(req, 0, VGN_REPORT_LEN);
    req[0] = VGN_REPORT_ID;
    req[1] = cmd;
    req[3] = addrHi;
    req[4] = addrLo;
    req[5] = len;
    if (payload && plen > 0) {
        for (int i = 0; i < plen && (6 + i) < VGN_REPORT_LEN - 1; ++i) req[6 + i] = payload[i];
    }
    BYTE sum = 0;
    for (int i = 0; i < VGN_REPORT_LEN - 1; ++i) sum = (BYTE)(sum + req[i]);
    req[VGN_REPORT_LEN - 1] = (BYTE)(0x55 - sum);
}

// Send one prebuilt frame and wait for the echo of \`cmd\`. Unrelated broadcasts are skipped until
// the echo shows up; the read is always armed before the write.
static bool VgnExchange(HANDLE hDev, const BYTE* req, BYTE cmd, DWORD budgetMs, BYTE* outResp,
                         bool resend = true, bool checkF2Reply = false) {
    // Shortcut and macro records can contain user-entered keystrokes.
    const int address = (req[3] << 8) | req[4];
    const bool hidePayload = (cmd == VgnF2::ReadFlash || cmd == VgnF2::WriteFlash) &&
                             address >= 256 && address < 3072;
    BMLOG_TRACE("VGN", "VGN 交换开始 cmd=0x%02X 预算=%lums 允许重发=%d 请求=%s",
        (unsigned)cmd, (unsigned long)budgetMs, (int)resend,
        hidePayload ? "[key data]" : BmLog::HexString(req, VGN_REPORT_LEN).c_str());

    HANDLE hReadEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE hWriteEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!hReadEvent || !hWriteEvent) {
        BMLOG_LASTERROR(BmLog::Level::Error, "VGN", "CreateEvent(overlapped VGN)");
        if (hReadEvent) CloseHandle(hReadEvent);
        if (hWriteEvent) CloseHandle(hWriteEvent);
        return false;
    }

    // Keep a deeper input queue: the device also broadcasts cmd 0x03 reports, and another process
    // (the official web driver) may be reading the same interface at the same time.
    HidD_SetNumInputBuffers(hDev, 64);

    const DWORD resendMs = 400;
    DWORD start = GetTickCount();
    DWORD lastSend = 0;
    bool sentOnce = false;
    bool readArmed = false;
    bool result = false;

    BYTE resp[VGN_REPORT_LEN + 1] = {0};
    OVERLAPPED ovRead = {};
    ovRead.hEvent = hReadEvent;
    DWORD got = 0;

    while (!result && (GetTickCount() - start) < budgetMs) {
        if (g_hStopEvent && WaitForSingleObject(g_hStopEvent, 0) != WAIT_TIMEOUT) break;
        DWORD now = GetTickCount();

        if (!readArmed) {
            memset(resp, 0, sizeof(resp));
            got = 0;
            ZeroMemory(&ovRead, sizeof(ovRead));
            ovRead.hEvent = hReadEvent;
            ResetEvent(hReadEvent);
            if (!ReadFile(hDev, resp, VGN_REPORT_LEN, &got, &ovRead) &&
                GetLastError() != ERROR_IO_PENDING) {
                DWORD rdErr = GetLastError();
                BMLOG_ERROR("VGN", "VGN 读请求失败 cmd=0x%02X err=%lu", (unsigned)cmd, (unsigned long)rdErr);
                break;
            }
            readArmed = true;
        }

        // Re-send periodically: a competing reader may have consumed the previous response.
        // Flash reads must not be re-sent: a duplicate request makes the mouse drop the answer.
        if (!sentOnce || (resend && (now - lastSend) >= resendMs)) {
            OVERLAPPED ovWrite = {};
            ovWrite.hEvent = hWriteEvent;
            ResetEvent(hWriteEvent);
            DWORD written = 0;
            BOOL writeOk = WriteFile(hDev, req, VGN_REPORT_LEN, &written, &ovWrite);
            if (!writeOk && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(hWriteEvent, 200) == WAIT_OBJECT_0) {
                    writeOk = GetOverlappedResult(hDev, &ovWrite, &written, FALSE);
                } else {
                    CancelIoEx(hDev, &ovWrite);
                    GetOverlappedResult(hDev, &ovWrite, &written, TRUE);
                    writeOk = FALSE;
                }
            }
            if (!writeOk || written != (DWORD)VGN_REPORT_LEN) {
                BMLOG_ERROR("VGN", "VGN 写请求失败 cmd=0x%02X 已写=%lu 期望=%d err=%lu",
                    (unsigned)cmd, (unsigned long)written, VGN_REPORT_LEN,
                    (unsigned long)GetLastError());
                break;
            }
            BMLOG_TRACE("VGN", "VGN 已发送 cmd=0x%02X 第%d次", (unsigned)cmd, sentOnce ? 2 : 1);
            sentOnce = true;
            lastSend = now;
        }

        if (WaitForSingleObject(hReadEvent, 100) != WAIT_OBJECT_0) continue;

        readArmed = false;
        if (!GetOverlappedResult(hDev, &ovRead, &got, FALSE) || got < (DWORD)VGN_REPORT_LEN) {
            continue;
        }

        if (resp[0] != VGN_REPORT_ID || resp[1] != cmd || !VgnChecksumValid(resp)) {
            continue;
        }
        if (checkF2Reply && !VgnF2::Matches(req, resp)) continue;

        memcpy(outResp, resp, VGN_REPORT_LEN);
        result = true;
    }

    if (readArmed) {
        CancelIoEx(hDev, &ovRead);
        DWORD dummy = 0;
        GetOverlappedResult(hDev, &ovRead, &dummy, TRUE); // wait for the abort before closing the event
    }

    CloseHandle(hReadEvent);
    CloseHandle(hWriteEvent);
    if (result) {
        BMLOG_TRACE("VGN", "VGN 交换成功 cmd=0x%02X 响应=%s",
            (unsigned)cmd, hidePayload ? "[key data]" : BmLog::HexString(outResp, VGN_REPORT_LEN).c_str());
    } else {
        BMLOG_WARN("VGN", "VGN 交换超时/失败 cmd=0x%02X 预算=%lums（设备可能休眠或被官方驱动抢占）",
            (unsigned)cmd, (unsigned long)budgetMs);
    }
    return result;
}

bool IsF2TurboPlus(const WCHAR* deviceId) {
    if (!deviceId || !*deviceId) return false;
    std::lock_guard<std::mutex> lock(g_f2PathsMutex);
    auto found = g_f2Paths.find(deviceId);
    return found != g_f2Paths.end() && !found->second.empty();
}

int F2Exchange(const WCHAR* deviceId, int command, int address, uint8_t* data, int count) {
    if (!deviceId || !*deviceId || !data) return -4;
    std::lock_guard<std::mutex> transaction(g_vgnIoMutex);
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(g_f2PathsMutex);
        auto found = g_f2Paths.find(deviceId);
        if (found == g_f2Paths.end() || found->second.empty()) return -1;
        path = found->second;
    }
    if (!g_hStopEvent || WaitForSingleObject(g_hStopEvent, 0) != WAIT_TIMEOUT) return -1;
    const bool wired = path.find(L"pid_1036") != std::wstring::npos;
    if (!VgnF2::ValidRequest(command, address, data, count, wired)) return -4;

    HANDLE device = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (device == INVALID_HANDLE_VALUE) return -1;
    // Validate the actual handle again. A cached interface path can be recycled after hot-plug.
    WCHAR product[64] = {};
    PHIDP_PREPARSED_DATA descriptor = nullptr;
    HIDP_CAPS caps = {};
    bool matches = HidD_GetProductString(device, product, sizeof(product)) &&
        HidD_GetPreparsedData(device, &descriptor) && HidP_GetCaps(descriptor, &caps) == HIDP_STATUS_SUCCESS;
    if (descriptor) HidD_FreePreparsedData(descriptor);
    size_t length = wcslen(product);
    while (length && iswblank(product[length - 1])) product[--length] = L'\0';
    if (!matches || !IsF2Interface(device, caps, product)) {
        CloseHandle(device);
        return -1;
    }

    BYTE request[VGN_REPORT_LEN], reply[VGN_REPORT_LEN];
    // JmServe declares two pairing bytes and places the receiver family (118) after them.
    const int declaredSize = command == VgnF2::BeginPairing ? 2 : count;
    VgnBuildFrame(request, command, address >> 8, address & 255, declaredSize,
                  command == VgnF2::ReadFlash ? nullptr : data, count);
    const DWORD timeout = command == VgnF2::RestoreDefaults ? 1500 : 550;
    bool ok = VgnExchange(device, request, command, timeout, reply, false, true);
    CloseHandle(device);
    if (!ok) return -2;
    if (reply[2] != 0) return -3;
    memcpy(data, reply + 6, 10);
    return 0;
}

static bool QueryVgnDeviceBattery(HANDLE hDev, const std::wstring& key, const std::wstring& modelKey,
                                  bool f2Receiver, bool& outOnline, int& outBat, bool& outCharging) {
    outOnline = false;
    outBat = 0;
    outCharging = false;

    BYTE req[VGN_REPORT_LEN];
    BYTE frame[VGN_REPORT_LEN];

    // Reproduce the official sequence (JmServe::getOnlineInterval): DeviceOnLine -> PCDriverStatus
    // -> ReadFlashData -> BatteryLevel. The dongle answers 0x03 on its own, but an idle mouse stays
    // silent on 0x04 until the driver has really talked to it, which is what made a battery-only
    // query fail and left the tray showing a stale cached percentage.
    BMLOG_DEBUG("VGN", "VGN 电量查询开始 设备=%ls", key.c_str());

    VgnBuildFrame(req, VGN_CMD_ONLINE, 0, 0, 0, NULL, 0);
    if (!VgnExchange(hDev, req, VGN_CMD_ONLINE, 600, frame)) {
        BMLOG_WARN("VGN", "VGN ONLINE(0x03) 未应答 设备=%ls", key.c_str());
    } else if (f2Receiver && frame[2] == 0 && frame[5] == 1 && frame[6] == 0) {
        // The receiver remains available for pairing while the mouse is off.
        return true;
    }

    BYTE driverOnline = 1;
    VgnBuildFrame(req, VGN_CMD_DRIVER_STATUS, 0, 0, 1, &driverOnline, 1);
    if (!VgnExchange(hDev, req, VGN_CMD_DRIVER_STATUS, 500, frame)) {
        BMLOG_WARN("VGN", "VGN DRIVER_STATUS(0x02) 未应答 设备=%ls", key.c_str());
    }

    VgnBuildFrame(req, VGN_CMD_READ_FLASH, 0, 0, 10, NULL, 0);
    if (!VgnExchange(hDev, req, VGN_CMD_READ_FLASH, 900, frame)) {
        BMLOG_WARN("VGN", "VGN READ_FLASH(0x08) 未应答 设备=%ls", key.c_str());
    }

    VgnBuildFrame(req, VGN_CMD_BATTERY, 0, 0, 0, NULL, 0);
    if (!VgnExchange(hDev, req, VGN_CMD_BATTERY, 1500, frame)) {
        BMLOG_WARN("VGN", "VGN BATTERY(0x04) 无响应，本次电量查询失败 设备=%ls", key.c_str());
        return false;
    }

    // The frame includes the report id: raw level = frame[6], charging = frame[7] == 1 and
    // voltage = frame[8..9] big endian (the driver reads the same fields after stripping id 0x08).
    int rawLevel = (int)frame[6];
    bool charging = (frame[7] == 1);
    int voltage = ((int)frame[8] << 8) + (int)frame[9];

    int bat = (voltage > 0) ? VgnVoltageToLevel(voltage, charging) : rawLevel;
    BMLOG_DEBUG("VGN",
        "VGN 电量原始帧 设备=%ls rawLevel=%d 电压=%dmV 充电=%d 换算电量=%d 帧=%s",
        key.c_str(), rawLevel, voltage, (int)charging, bat,
        BmLog::HexString(frame, VGN_REPORT_LEN).c_str());
    outBat = VgnSmoothLevel(VgnHistory(modelKey), key, rawLevel, voltage, charging, GetTickCount());
    if (outBat < 0) {
        BMLOG_WARN("VGN", "VGN 电量换算越界 设备=%ls 电量=%d，丢弃本次结果", key.c_str(), bat);
        return false;
    }

    const uint64_t record = (static_cast<uint64_t>(std::time(nullptr)) << 8) | outBat;
    const auto name = L"VgnHistory:" + modelKey;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, REG_BAT_SUBKEY, name.c_str(), REG_QWORD,
                        &record, sizeof(record)) != ERROR_SUCCESS) {
        BMLOG_WARN("VGN", "保存近期电量失败 %ls", modelKey.c_str());
    }
    outOnline = true;
    outCharging = charging;
    BMLOG_INFO("VGN", "VGN 电量查询成功 设备=%ls 电量=%d%% 充电=%d 电压=%dmV",
        key.c_str(), outBat, (int)outCharging, voltage);
    return true;
}

// ---------------------------------------------------------------------------------------------
// Read-only vendor telemetry. Only ReadFlashData (cmd 0x08) is ever issued here; nothing is
// written back to the mouse.
// ---------------------------------------------------------------------------------------------
struct VgnInfo {
    bool valid = false;
    int reportRateHz = 0;
    int dpiStage = 0;
    int dpiX = 0;
    int dpiY = 0;
    int lodTenthsMm = 0;
    int sleepSeconds = 0;
    int debounceMs = 0;
    bool motionSync = false;
    bool angleEnabled = false;              // EEPROM addr 175, Angle
    bool angleTuneValid = false;            // EEPROM addr 189 / 191 validity pattern (0x55)
    int angleTune = 0;                      // signed 8-bit angle fine-tune from EEPROM addr 189
};

static std::map<std::wstring, VgnInfo> g_vgnInfoCache;

// EEPROM telemetry only changes when the user reconfigures the mouse, so read it rarely.
static const DWORD VGN_INFO_INTERVAL_MS = 600000;

static bool VgnReadFlashBlock(HANDLE hDev, int addr, BYTE* out10, bool checkF2Reply) {
    BYTE req[VGN_REPORT_LEN];
    BYTE frame[VGN_REPORT_LEN];
    VgnBuildFrame(req, VGN_CMD_READ_FLASH, (BYTE)((addr >> 8) & 0xFF), (BYTE)(addr & 0xFF), 10, NULL, 0);
    if (!VgnExchange(hDev, req, VGN_CMD_READ_FLASH, 1500, frame, false, checkF2Reply) ||
        (checkF2Reply && frame[2] != 0)) {
        BMLOG_DEBUG("VGN", "VGN EEPROM 读取失败 addr=%d", addr);
        return false;
    }
    memcpy(out10, frame + 6, 10);
    BMLOG_TRACE("VGN", "VGN EEPROM 读取成功 addr=%d 数据=%s",
        addr, BmLog::HexString(out10, 10).c_str());
    return true;
}

// 3955 sensor: dpi = (raw + 1) * step, doubled by the two flag bits (official eepromValueToDpi).
static int VgnDpiFromRaw(int raw, int ex) {
    int v = raw + 1;
    if (ex & 1) v *= 2;
    if (ex & 2) v *= 2;
    return v;
}

static bool QueryVgnDeviceInfo(HANDLE hDev, VgnInfo& out, bool isF2TurboPlus) {
    BYTE b0[10] = {0}, b10[10] = {0}, b160[10] = {0}, b170[10] = {0}, b189[10] = {0};
    auto readBlock = [&](int address, BYTE* data) {
        return VgnReadFlashBlock(hDev, address, data, isF2TurboPlus);
    };
    if (!readBlock(0, b0) || !readBlock(10, b10) || !readBlock(160, b160) || !readBlock(170, b170))
        return false;
    // Angle fine-tune lives at 189/191. Treat this block as optional so a transient failure does
    // not hide the other read-only telemetry.
    bool hasAngleTuneBlock = readBlock(189, b189);

    BYTE dpi[40] = {0};
    for (int i = 0; i < 4; ++i) {
        BYTE blk[10] = {0};
        if (!readBlock(6912 + i * 10, blk)) return false;
        memcpy(dpi + i * 10, blk, 10);
    }

    VgnInfo info;
    int rr = b0[0];
    info.reportRateHz = (rr >= 16) ? (rr * 125) : (rr > 0 ? 1000 / rr : 0);

    int stage = b0[4];
    if (stage < 0 || stage > 5) stage = 0;
    info.dpiStage = stage;

    int off = stage * 6;
    int exX = dpi[off + 4] & 3;
    int highX = (dpi[off + 4] & 12) >> 2;
    int rawX = dpi[off] + (dpi[off + 1] << 8) + (highX << 16);
    int exY = (dpi[off + 4] & 48) >> 4;
    int highY = (dpi[off + 4] & 192) >> 6;
    int rawY = dpi[off + 2] + (dpi[off + 3] << 8) + (highY << 16);
    info.dpiX = VgnDpiFromRaw(rawX, exX);
    info.dpiY = VgnDpiFromRaw(rawY, exY);

    int lodIdx = b10[0];
    info.lodTenthsMm = (lodIdx >= 1 && lodIdx <= 11) ? (6 + lodIdx) : 0;
    info.debounceMs = b160[9];
    info.motionSync = (b170[1] == 1);
    // The F2 TURBO+ stores multiples of ten seconds, including 10 s and 30 s.
    info.sleepSeconds = b170[3] * (isF2TurboPlus ? 10 : 60);

    // The "sensor angle" toggle shown by the official driver is AngleTuneState (EEPROM addr 191),
    // not the separate Angle snapping flag at addr 175. AngleTune / AngleTuneState are guarded by
    // (value + next & 0xFF) == 0x55; the tune value itself is a signed byte.
    info.angleEnabled = (b170[5] == 1); // fallback: Angle snapping flag
    if (hasAngleTuneBlock) {
        bool tuneValid = ((b189[0] + b189[1]) & 0xFF) == 0x55 &&
                         ((b189[2] + b189[3]) & 0xFF) == 0x55;
        if (tuneValid) {
            info.angleTuneValid = true;
            info.angleTune = (b189[0] >= 128) ? ((int)b189[0] - 256) : (int)b189[0];
            info.angleEnabled = (b189[2] == 1);
        } else if (b189[2] == 1) {
            info.angleEnabled = true;
        }
    }
    info.valid = true;

    out = info;
    BMLOG_INFO("VGN",
        "VGN 只读参数解析成功 回报率=%dHz DPI档位=%d DPI=%dx%d LOD=%.1fmm 休眠=%ds "
        "去抖=%dms MotionSync=%d 角度=%d 角度微调=%d(有效=%d)",
        info.reportRateHz, info.dpiStage, info.dpiX, info.dpiY,
        info.lodTenthsMm / 10.0, info.sleepSeconds, info.debounceMs,
        (int)info.motionSync, (int)info.angleEnabled, info.angleTune,
        (int)info.angleTuneValid);
    return true;
}

static void ApplyVgnInfo(State& st, const VgnInfo& info) {
    if (!info.valid) {
        BMLOG_TRACE("VGN", "ApplyVgnInfo 跳过：参数无效 设备=%ls", st.id);
        return;
    }
    BMLOG_DEBUG("VGN", "应用 VGN 只读参数 设备=%ls 回报率=%dHz DPI=%dx%d LOD=%.1fmm",
        st.id, info.reportRateHz, info.dpiX, info.dpiY, info.lodTenthsMm / 10.0);
    st.hasExtraInfo = true;
    st.dpiStage = info.dpiStage;
    if (info.dpiX > 0) {
        st.hasDpi = true;
        st.dpiLevel = info.dpiStage + 1;
        st.dpiX = info.dpiX;
        st.dpiY = info.dpiY;
    }
    if (info.reportRateHz > 0) {
        st.hasPolling = true;
        st.pollingHz = info.reportRateHz;
    }
    st.lodTenthsMm = info.lodTenthsMm;
    st.sleepSeconds = info.sleepSeconds;
    st.debounceMs = info.debounceMs;
    st.motionSync = info.motionSync;
    st.angleEnabled = info.angleEnabled;
    st.angleTuneValid = info.angleTuneValid;
    st.angleTune = info.angleTune;
}

// Publish the discovered paths separately so UI queries never wait on HID I/O.
using Zg4Paths = std::map<std::wstring, std::wstring, std::less<>>;
static Zg4Paths g_zg4Paths;
static std::mutex g_zg4PathsMutex;
static std::mutex g_zg4IoMutex;
static BYTE g_zg4Sequence = 0; // Shared by settings and polling under g_zg4IoMutex.

// 3654:5055 is shared with other brands. Recheck the opened handle as well as
// the discovery path; the two FF02 interfaces are unrelated.
static bool IsZg4Receiver(HANDLE device) {
    HIDD_ATTRIBUTES attributes = {};
    attributes.Size = sizeof(attributes);
    if (!HidD_GetAttributes(device, &attributes) || attributes.VendorID != 0x3654 ||
        attributes.ProductID != 0x5055) return false;
    WCHAR product[128] = {};
    if (!HidD_GetProductString(device, product, sizeof(product)) ||
        _wcsicmp(product, L"ZhuAudio ZG4") != 0) return false;

    PHIDP_PREPARSED_DATA data = nullptr;
    if (!HidD_GetPreparsedData(device, &data)) return false;
    HIDP_CAPS caps = {};
    auto hasReport = [&](HIDP_REPORT_TYPE type, BYTE id) {
        HIDP_BUTTON_CAPS button = {};
        USHORT count = 1;
        return HidP_GetButtonCaps(type, &button, &count, data) == HIDP_STATUS_SUCCESS &&
               count == 1 && button.ReportID == id;
    };
    bool matches = HidP_GetCaps(data, &caps) == HIDP_STATUS_SUCCESS &&
                   caps.UsagePage == 0xFF05 && caps.Usage == 1 &&
                   caps.InputReportByteLength == ZhuAudioZG4::StatusRequest.size() &&
                   caps.OutputReportByteLength == ZhuAudioZG4::StatusRequest.size() &&
                   hasReport(HidP_Input, 0xCE) && hasReport(HidP_Output, 0xCD);
    HidD_FreePreparsedData(data);
    return matches;
}

static int ReadZg4Report(HANDLE device, ZhuAudioZG4::Report& report, DWORD timeout) {
    using namespace ZhuAudioZG4;
    OVERLAPPED ov = {};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return IoError;
    int error = IoError;
    DWORD bytes = 0;
    BOOL ok = ReadFile(device, report.data(), report.size(), &bytes, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        HANDLE events[] = {ov.hEvent, g_hStopEvent};
        DWORD wait = WaitForMultipleObjects(2, events, FALSE, timeout);
        if (wait == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(device, &ov, &bytes, FALSE);
        } else {
            if (wait == WAIT_TIMEOUT) error = TimedOut;
            if (wait == WAIT_OBJECT_0 + 1) error = Unavailable;
            CancelIoEx(device, &ov);
            GetOverlappedResult(device, &ov, &bytes, TRUE); // drain before releasing ov
        }
    }
    CloseHandle(ov.hEvent);
    if (!ok) return error;
    return bytes == report.size() ? 0 : Incomplete;
}

static void QueryZg4(HANDLE device, State& st) {
    using namespace ZhuAudioZG4;
    const DWORD start = GetTickCount();
    constexpr DWORD budgetMs = 1200; // both replies together took ~400 ms on the ZG4
    auto exchange = [&](Report request, auto parse) {
        // The receiver accepts CD reports on the USB control pipe.
        if (!HidD_SetOutputReport(device, request.data(), request.size())) return false;
        for (int i = 0; i < 8; ++i) {
            Report reply = {};
            DWORD elapsed = GetTickCount() - start;
            if (elapsed >= budgetMs || ReadZg4Report(device, reply, budgetMs - elapsed) != 0) break;
            if (parse(reply)) return true;
        }
        return false;
    };

    st.hasBattery = false;
    st.battery = 0;
    if (!exchange(StatusRequest, [&](const Report& r) { return ParseStatus(r, st.isConnected); }) ||
        !st.isConnected) return;

    const BYTE seq = ++g_zg4Sequence;
    st.hasBattery = exchange(BatteryRequest(seq), [&](const Report& r) {
        return ParseBattery(r, seq, st.battery, st.isCharging);
    });
    if (st.hasBattery) {
        SaveCachedBattery(st.id, st.battery);
    } else {
        st.battery = LoadCachedBattery(st.id, 0);
        st.hasBattery = st.battery > 0;
        BMLOG_DEBUG("ZG4", "在线但未收到有效电量，缓存可用=%d", (int)st.hasBattery);
    }
}

bool IsZg4(const WCHAR* deviceId) {
    if (!deviceId || !*deviceId) return false;
    std::lock_guard<std::mutex> lock(g_zg4PathsMutex);
    auto match = g_zg4Paths.find(deviceId);
    return match != g_zg4Paths.end() && !match->second.empty();
}

static int ExchangeZg4Reports(HANDLE device, int operation, int command,
    const uint8_t* parameters, int count, uint8_t* response, int capacity) {
    using namespace ZhuAudioZG4;
    const BYTE seq = operation == ReadProperty || operation == WriteDevice ? ++g_zg4Sequence : 0;
    auto request = BuildRequest(operation, command, parameters, count, seq);
    if (!request.size) return InvalidArgument;
    constexpr DWORD budgetMs = 1200;
    const DWORD start = GetTickCount();
    for (int i = 0; i < request.size; ++i) {
        if (WaitForSingleObject(g_hStopEvent, 0) != WAIT_TIMEOUT) return Unavailable;
        auto& report = request.packets[i];
        if (!HidD_SetOutputReport(device, report.data(), report.size())) return IoError;
    }

    Reply decoder(operation, command, seq, parameters, count);
    for (;;) {
        const DWORD elapsed = GetTickCount() - start;
        if (elapsed >= budgetMs) return decoder.OnTimeout();
        Report input = {};
        int result = ReadZg4Report(device, input, budgetMs - elapsed);
        if (result == TimedOut) return decoder.OnTimeout();
        if (result < 0) return result;
        result = decoder.Consume(input, response, capacity);
        if (result != Pending) return result;
    }
}

int Zg4Exchange(const WCHAR* deviceId, int operation, int command,
    const uint8_t* parameters, int count, uint8_t* response, int capacity) {
    using namespace ZhuAudioZG4;
    if (!deviceId || !*deviceId || !ValidCommand(operation, command, parameters, count) ||
        capacity < 0 || (capacity > 0 && !response) ||
        ((operation == ReadProperty || operation == ReadReceiver) && capacity == 0)) return InvalidArgument;

    std::lock_guard<std::mutex> transaction(g_zg4IoMutex);
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(g_zg4PathsMutex);
        auto match = g_zg4Paths.find(deviceId);
        if (match == g_zg4Paths.end() || match->second.empty()) return Unavailable;
        path = match->second;
    }
    if (!g_hStopEvent || WaitForSingleObject(g_hStopEvent, 0) != WAIT_TIMEOUT) return Unavailable;
    HANDLE device = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (device == INVALID_HANDLE_VALUE) return Unavailable;
    int result = Unavailable;
    if (IsZg4Receiver(device)) {
        result = ExchangeZg4Reports(device, operation, command, parameters, count, response, capacity);
        // Some receivers only report RGB on a query. Confirm by reading it once,
        // without repeating an unacknowledged write.
        if (operation == WriteReceiver && command == 0x0A && (result == TimedOut || result == Incomplete)) {
            uint8_t rgb[6] = {};
            int received = ExchangeZg4Reports(device, ReadReceiver, command, nullptr, 0, rgb, sizeof(rgb));
            if (received < 0) result = received;
            else result = received == count && std::memcmp(rgb, parameters, count) == 0 ? 0 : Incomplete;
        }
    }
    CloseHandle(device);
    return result;
}

// Query Xiberia / Actions (VID_36F9) wireless headset status & battery on UsagePage 0xFF90 (Report ID 0x55)
static bool QueryXiberiaHeadsetStatus(HANDLE hDev, bool& outOnline, int& outBat, bool& outCharging) {
    HidD_SetNumInputBuffers(hDev, 64);

    auto WriteReport64 = [&](const BYTE* pkt) -> bool {
        OVERLAPPED ov = {0};
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        DWORD written = 0;
        BOOL ok = WriteFile(hDev, pkt, 64, &written, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent, 150) == WAIT_OBJECT_0) {
                GetOverlappedResult(hDev, &ov, &written, FALSE);
                ok = (written > 0);
            } else {
                CancelIo(hDev);
                ok = FALSE;
            }
        }
        CloseHandle(ov.hEvent);
        return ok != FALSE;
    };

    auto ReadReport64 = [&](BYTE* outBuf, DWORD timeoutMs) -> bool {
        memset(outBuf, 0, 65);
        OVERLAPPED ov = {0};
        ov.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        DWORD bytesRead = 0;
        BOOL ok = ReadFile(hDev, outBuf, 64, &bytesRead, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(ov.hEvent, timeoutMs) == WAIT_OBJECT_0) {
                GetOverlappedResult(hDev, &ov, &bytesRead, FALSE);
                ok = (bytesRead > 0);
            } else {
                CancelIo(hDev);
                ok = FALSE;
            }
        }
        CloseHandle(ov.hEvent);
        return ok != FALSE && bytesRead > 0;
    };

    auto ParseXiberiaPacket = [&](const BYTE* resp) -> bool {
        if (resp[0] == 0x55 && resp[1] == 0x10 && resp[2] == 0x01) {
            outOnline = (resp[4] != 0);
            int rawBat = resp[7] & 0x7F;
            outCharging = ((resp[7] & 0x80) != 0);
            outBat = (rawBat >= 1 && rawBat <= 100) ? rawBat : 0;
            return true;
        }
        if (resp[0] == 0x55 && resp[1] == 0x10 && resp[2] == 0x09) {
            outOnline = true;
            int rawBat = resp[4] & 0x7F;
            outCharging = ((resp[4] & 0x80) != 0);
            outBat = (rawBat >= 1 && rawBat <= 100) ? rawBat : 0;
            return true;
        }
        return false;
    };

    // Drain any stale queued input packet first
    for (int d = 0; d < 2; ++d) {
        BYTE drainBuf[65] = {0};
        if (!ReadReport64(drainBuf, 5)) break;
    }

    BYTE queryPkt[64] = {0};
    queryPkt[0] = 0x55;
    queryPkt[1] = 0x10;
    queryPkt[2] = 0x01;

    // 1. Try direct status & battery query first (avoids re-handshaking an already initialized dongle)
    if (WriteReport64(queryPkt)) {
        for (int tries = 0; tries < 3; ++tries) {
            BYTE resp[65] = {0};
            if (!ReadReport64(resp, 120)) break;
            if (ParseXiberiaPacket(resp)) return true;
        }
    }

    // 2. If no response, send Actions ActHID_IniDev wakeup frame [0x55, 0x57, 0x00, ...] and retry query
    BYTE initPkt[64] = {0};
    initPkt[0] = 0x55;
    initPkt[1] = 0x57;
    if (!WriteReport64(initPkt)) {
        return false;
    }
    Sleep(25);
    BYTE drainBuf[65] = {0};
    ReadReport64(drainBuf, 10);

    if (!WriteReport64(queryPkt)) {
        return false;
    }
    for (int tries = 0; tries < 4; ++tries) {
        BYTE resp[65] = {0};
        if (!ReadReport64(resp, 180)) break;
        if (ParseXiberiaPacket(resp)) return true;
    }
    return false;
}

// Query Logitech HID++ 2.0 receiver/device battery (Feature 0x1004 Unified Battery / 0x1000 Battery Status)
static bool QueryLogitechHidppBattery(HANDLE hDev, BYTE devIdx, int& outBat, bool& outCharging) {
    // Short HID++ 2.0 packet (0x10, 7 bytes) or Long (0x11, 20 bytes)
    // Step 1: Query IRoot (0x0000) function 0 to get feature index of 0x1004 (Unified Battery) or 0x1000 (Battery Unified Level)
    const USHORT features[2] = { 0x1004, 0x1000 };
    for (int f = 0; f < 2; ++f) {
        BYTE req[20] = {0};
        req[0] = 0x11; // Long HID++ report
        req[1] = devIdx;
        req[2] = 0x00; // IRoot
        req[3] = 0x0A; // Function 0 (GetFeature), SW ID = 0x0A
        req[4] = (BYTE)(features[f] >> 8);
        req[5] = (BYTE)(features[f] & 0xFF);

        OVERLAPPED wOv = {0};
        wOv.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        DWORD written = 0;
        BOOL wOk = WriteFile(hDev, req, 20, &written, &wOv);
        if (!wOk && GetLastError() == ERROR_IO_PENDING) {
            wOk = (WaitForSingleObject(wOv.hEvent, 120) == WAIT_OBJECT_0);
        }
        CloseHandle(wOv.hEvent);
        if (!wOk) continue;

        BYTE featIdx = 0;
        for (int tries = 0; tries < 4; ++tries) {
            BYTE resp[21] = {0};
            OVERLAPPED rOv = {0};
            rOv.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
            DWORD bytesRead = 0;
            BOOL rOk = ReadFile(hDev, resp, 20, &bytesRead, &rOv);
            if (!rOk && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(rOv.hEvent, 120) == WAIT_OBJECT_0) {
                    GetOverlappedResult(hDev, &rOv, &bytesRead, FALSE);
                    rOk = TRUE;
                } else {
                    CancelIo(hDev);
                }
            }
            CloseHandle(rOv.hEvent);
            if (!rOk) break;
            if ((resp[0] == 0x10 || resp[0] == 0x11) && resp[1] == devIdx && resp[2] == 0x00 && (resp[3] & 0x0F) == 0x0A) {
                featIdx = resp[4];
                break;
            }
        }

        if (featIdx == 0) continue;

        // Step 2: Call function 1 (GetStatus) for 0x1004 or function 0 (GetBatteryLevelStatus) for 0x1000
        BYTE batReq[20] = {0};
        batReq[0] = 0x11;
        batReq[1] = devIdx;
        batReq[2] = featIdx;
        batReq[3] = (features[f] == 0x1004) ? 0x1A : 0x0A;

        OVERLAPPED bwOv = {0};
        bwOv.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        wOk = WriteFile(hDev, batReq, 20, &written, &bwOv);
        if (!wOk && GetLastError() == ERROR_IO_PENDING) {
            wOk = (WaitForSingleObject(bwOv.hEvent, 120) == WAIT_OBJECT_0);
        }
        CloseHandle(bwOv.hEvent);
        if (!wOk) continue;

        for (int tries = 0; tries < 4; ++tries) {
            BYTE resp[21] = {0};
            OVERLAPPED rOv = {0};
            rOv.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
            DWORD bytesRead = 0;
            BOOL rOk = ReadFile(hDev, resp, 20, &bytesRead, &rOv);
            if (!rOk && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(rOv.hEvent, 120) == WAIT_OBJECT_0) {
                    GetOverlappedResult(hDev, &rOv, &bytesRead, FALSE);
                    rOk = TRUE;
                } else {
                    CancelIo(hDev);
                }
            }
            CloseHandle(rOv.hEvent);
            if (!rOk) break;
            if ((resp[0] == 0x10 || resp[0] == 0x11) && resp[1] == devIdx && resp[2] == featIdx) {
                int pct = (int)resp[4];
                if (pct >= 1 && pct <= 100) {
                    outBat = pct;
                    if (features[f] == 0x1004) {
                        outCharging = (resp[6] == 1); // charging status in 0x1004
                    } else {
                        outCharging = (resp[6] >= 1 && resp[6] <= 3); // charging status in 0x1000
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

// Cache last known Razer device state by container key so RF sleep/timeouts never drop the device
static std::map<std::wstring, BYTE> g_razerTxId;
static std::map<std::wstring, State> g_razerLastState;

// Query Razer 91-byte Feature Report (Razer Synapse / OpenRazer protocol)
static bool QueryRazerReport(HANDLE hDev, BYTE txId, BYTE cmdClass, BYTE cmdId, BYTE dataSize, BYTE arg0, BYTE* outResp, BYTE& outStatus) {
    outStatus = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        BYTE req[91] = {0};
        req[0] = 0x00; // Windows HID Report ID
        req[1] = 0x00; // Status
        req[2] = txId; // Transaction ID
        req[6] = dataSize;
        req[7] = cmdClass;
        req[8] = cmdId;
        req[9] = arg0;
        BYTE crc = 0;
        for (int i = 3; i <= 88; ++i) crc ^= req[i];
        req[89] = crc;

        if (!HidD_SetFeature(hDev, req, 91)) return false;

        for (int poll = 0; poll < 4; ++poll) {
            Sleep(15);
            BYTE resp[91] = {0};
            if (!HidD_GetFeature(hDev, resp, 91)) break;
            if (resp[7] != cmdClass || resp[8] != cmdId) continue;
            outStatus = resp[1];
            if (resp[1] == 0x02) { // Success
                if (outResp) memcpy(outResp, resp, 91);
                return true;
            }
            if (resp[1] == 0x01) continue; // Busy, keep polling
            break;
        }
        if (outStatus == 0x04 || outStatus == 0x05) break;
        Sleep(10);
    }
    return false;
}

static bool QueryRazerDeviceStatus(HANDLE hDev, const std::wstring& key, bool& outOnline, int& outBat, bool& outCharging) {
    BYTE txId = g_razerTxId[key];
    if (txId == 0) txId = 0x1F;
    txId = ((txId + 1) & 0x7F);
    if (txId == 0) txId = 1;
    g_razerTxId[key] = txId;

    outOnline = false;
    outBat = 0;
    outCharging = false;

    // 1. Query battery status (cmdClass = 0x07, cmdId = 0x80, dataSize = 0x02)
    BYTE resp[91] = {0};
    BYTE status = 0;
    if (QueryRazerReport(hDev, txId, 0x07, 0x80, 0x02, 0x00, resp, status)) {
        int raw = (int)resp[10];
        if (raw > 0) {
            outOnline = true;
            outBat = (raw * 100 + 127) / 255;
            if (outBat > 100) outBat = 100;
        }
    }

    // 2. Query charging status (cmdClass = 0x07, cmdId = 0x84, dataSize = 0x02) if online
    if (outOnline) {
        BYTE chgResp[91] = {0};
        BYTE chgStatus = 0;
        if (QueryRazerReport(hDev, txId, 0x07, 0x84, 0x02, 0x00, chgResp, chgStatus)) {
            outCharging = (chgResp[10] != 0);
        }
    }

    return outOnline;
}

static std::wstring VgnModelKey(const State& device) {
    if (!device.defaultModelName[0] || !wcscmp(device.defaultModelName, L"VGN 外设")) return device.id;
    return std::wstring(device.defaultModelName) + L"|" + device.category;
}

static std::vector<State> DiscoverExternalBatteryDevices() {
    std::map<std::wstring, State> extMap;
    Zg4Paths zg4Paths;
    F2Paths f2Paths;
    BMLOG_TRACE("DEVICE", "开始枚举外部电池设备");

    // 1. Scan Windows PnP device nodes for any peripheral reporting PKEY_Win_BatteryPercent
    HDEVINFO hAllDevs = SetupDiGetClassDevsW(NULL, NULL, NULL, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    if (hAllDevs != INVALID_HANDLE_VALUE) {
        SP_DEVINFO_DATA devInfo = {0};
        devInfo.cbSize = sizeof(SP_DEVINFO_DATA);

        for (DWORD i = 0; SetupDiEnumDeviceInfo(hAllDevs, i, &devInfo); ++i) {
            DEVPROPTYPE propType = 0;
            BYTE batPct = 0;
            DWORD reqSize = 0;
            if (!SetupDiGetDevicePropertyW(hAllDevs, &devInfo, &PKEY_Win_BatteryPercent, &propType, &batPct, sizeof(batPct), &reqSize, 0)) {
                continue;
            }
            if (batPct == 0 || batPct > 100) continue;

            WCHAR instId[256] = {0};
            SetupDiGetDeviceInstanceIdW(hAllDevs, &devInfo, instId, ARRAYSIZE(instId), NULL);
            WCHAR lowerInst[256] = {0};
            StringCchCopyW(lowerInst, ARRAYSIZE(lowerInst), instId);
            _wcslwr_s(lowerInst, ARRAYSIZE(lowerInst));

            // Skip Rapoo (handled with full DPI/Polling telemetry in Rapoo session manager)
            // and skip internal laptop ACPI batteries (ACPI\PNP0C0A)
            if (wcsstr(lowerInst, L"vid_24ae") || wcsstr(lowerInst, L"pnp0c0a") || wcsstr(lowerInst, L"acpi\\")) {
                continue;
            }

            GUID containerGuid = {0};
            std::wstring key = instId;
            if (SetupDiGetDevicePropertyW(hAllDevs, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                key = L"EXT_" + GuidToString(containerGuid);
            }

            if (extMap.find(key) != extMap.end()) continue;

            WCHAR nameBuf[128] = {0};
            if (!SetupDiGetDevicePropertyW(hAllDevs, &devInfo, &PKEY_Win_FriendlyName, &propType, (PBYTE)nameBuf, sizeof(nameBuf), NULL, 0) || !nameBuf[0]) {
                if (!SetupDiGetDevicePropertyW(hAllDevs, &devInfo, &PKEY_Win_BusReportedDesc, &propType, (PBYTE)nameBuf, sizeof(nameBuf), NULL, 0) || !nameBuf[0]) {
                    SetupDiGetDevicePropertyW(hAllDevs, &devInfo, &PKEY_Win_DeviceDesc, &propType, (PBYTE)nameBuf, sizeof(nameBuf), NULL, 0);
                }
            }
            if (!nameBuf[0]) {
                StringCchCopyW(nameBuf, ARRAYSIZE(nameBuf), L"无线外设");
            }

            State st = {};
            StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
            StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), nameBuf);
            InferBrandAndCategory(nameBuf, lowerInst, st);
            st.isConnected = true;
            st.isCharging = false;
            st.battery = (int)batPct;
            st.hasDpi = false;
            st.hasPolling = false;
            SaveCachedBattery(st.id, st.battery);

            extMap[key] = st;
        }
        SetupDiDestroyDeviceInfoList(hAllDevs);
    }

    // 2. Scan HID interfaces for Xiberia Headsets (VID_36F9), Logitech HID++ 2.0 (VID_046D) & Standard HID Battery System
    GUID hidGuid;
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO hHidInfo = SetupDiGetClassDevsW(&hidGuid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (hHidInfo != INVALID_HANDLE_VALUE) {
        SP_DEVICE_INTERFACE_DATA ifData = {0};
        ifData.cbSize = sizeof(SP_DEVICE_INTERFACE_DATA);

        for (DWORD i = 0; SetupDiEnumDeviceInterfaces(hHidInfo, NULL, &hidGuid, i, &ifData); ++i) {
            DWORD reqSize = 0;
            SetupDiGetDeviceInterfaceDetailW(hHidInfo, &ifData, NULL, 0, &reqSize, NULL);
            if (reqSize == 0) continue;

            PSP_DEVICE_INTERFACE_DETAIL_DATA_W pDetail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)malloc(reqSize);
            if (!pDetail) continue;
            pDetail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

            SP_DEVINFO_DATA devInfo = {0};
            devInfo.cbSize = sizeof(SP_DEVINFO_DATA);

            if (SetupDiGetDeviceInterfaceDetailW(hHidInfo, &ifData, pDetail, reqSize, NULL, &devInfo)) {
                WCHAR lowerPath[MAX_PATH] = {0};
                StringCchCopyW(lowerPath, MAX_PATH, pDetail->DevicePath);
                _wcslwr_s(lowerPath, MAX_PATH);

                if (wcsstr(lowerPath, L"vid_3654&pid_5055&mi_04&col03#")) {
                    GUID container = {};
                    DEVPROPTYPE type = 0;
                    std::wstring key = lowerPath;
                    if (SetupDiGetDevicePropertyW(hHidInfo, &devInfo, &PKEY_Win_ContainerId, &type,
                                                  (PBYTE)&container, sizeof(container), nullptr, 0)) {
                        key = L"EXT_" + GuidToString(container);
                    }
                    std::lock_guard<std::mutex> transaction(g_zg4IoMutex);
                    if (g_hStopEvent && WaitForSingleObject(g_hStopEvent, 0) == WAIT_TIMEOUT) {
                        HANDLE device = CreateFileW(pDetail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
                        if (device != INVALID_HANDLE_VALUE) {
                            if (IsZg4Receiver(device)) {
                                State st = {};
                                if (SUCCEEDED(StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str()))) {
                                    auto [it, added] = zg4Paths.emplace(key, pDetail->DevicePath);
                                    // Refuse ambiguous IDs rather than selecting the first receiver.
                                    if (!added && it->second != pDetail->DevicePath) it->second.clear();
                                }
                                StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), L"竹林鸟 烛龙 ZG4");
                                InferBrandAndCategory(st.modelName, lowerPath, st);
                                StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G 无线");
                                QueryZg4(device, st);
                                extMap[key] = st;
                            }
                            CloseHandle(device);
                        }
                    }
                }

                // Check Xiberia / Actions wireless headset interface (VID_36F9, UsagePage 0xFF90, Report ID 0x55)
                if (wcsstr(lowerPath, L"vid_36f9")) {
                    GUID containerGuid = {0};
                    DEVPROPTYPE propType = 0;
                    std::wstring key = L"XIBERIA_DEFAULT";
                    if (SetupDiGetDevicePropertyW(hHidInfo, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                        key = L"EXT_" + GuidToString(containerGuid);
                    }

                    if (extMap.find(key) == extMap.end()) {
                        HANDLE hDev = CreateFileW(pDetail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                        bool canReadWrite = (hDev != INVALID_HANDLE_VALUE);
                        if (!canReadWrite) {
                            hDev = CreateFileW(pDetail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                        }
                        if (hDev != INVALID_HANDLE_VALUE) {
                            PHIDP_PREPARSED_DATA pData = NULL;
                            if (HidD_GetPreparsedData(hDev, &pData)) {
                                HIDP_CAPS caps;
                                if (HidP_GetCaps(pData, &caps) == HIDP_STATUS_SUCCESS &&
                                    caps.UsagePage == 0xFF90 &&
                                    caps.InputReportByteLength == 64) {
                                    WCHAR prodName[64] = {0};
                                    if (!HidD_GetProductString(hDev, prodName, sizeof(prodName)) || !prodName[0]) {
                                        StringCchCopyW(prodName, ARRAYSIZE(prodName), L"XIBERIA 无线耳机");
                                    }
                                    size_t len = wcslen(prodName);
                                    while (len > 0 && (prodName[len - 1] == L' ' || prodName[len - 1] == L'\t')) {
                                        prodName[--len] = L'\0';
                                    }

                                    bool online = false;
                                    int bat = 0;
                                    bool charging = false;
                                    if (canReadWrite && QueryXiberiaHeadsetStatus(hDev, online, bat, charging)) {
                                        State st = {};
                                        StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
                                        StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), prodName);
                                        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"西伯利亚 Xiberia");
                                        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"headset");
                                        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G 无线");
                                        st.isConnected = online;
                                        st.isWired = false;
                                        st.isCharging = online && charging;
                                        st.hasBattery = true;
                                        st.battery = (online && bat > 0) ? bat : LoadCachedBattery(st.id, (bat > 0) ? bat : 100);
                                        st.hasDpi = false;
                                        st.hasPolling = false;
                                        if (online && bat > 0) {
                                            SaveCachedBattery(st.id, st.battery);
                                        }
                                        g_xiberiaLastState[key] = st;
                                        extMap[key] = st;
                                    } else {
                                        // USB receiver is physically present, preserve last known state so it never vanishes on transient timeout
                                        auto itCache = g_xiberiaLastState.find(key);
                                        if (itCache != g_xiberiaLastState.end()) {
                                            extMap[key] = itCache->second;
                                        } else {
                                            State st = {};
                                            StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
                                            StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), prodName);
                                            StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"西伯利亚 Xiberia");
                                            StringCchCopyW(st.category, ARRAYSIZE(st.category), L"headset");
                                            StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G 无线");
                                            st.isConnected = false;
                                            st.isWired = false;
                                            st.isCharging = false;
                                            st.hasBattery = true;
                                            st.battery = LoadCachedBattery(st.id, 100);
                                            st.hasDpi = false;
                                            st.hasPolling = false;
                                            g_xiberiaLastState[key] = st;
                                            extMap[key] = st;
                                        }
                                    }
                                }
                                HidD_FreePreparsedData(pData);
                            }
                            CloseHandle(hDev);
                        }
                    }
                }

                // Check Logitech HID++ 2.0 long report interface (VID_046D)
                if (wcsstr(lowerPath, L"vid_046d")) {
                    GUID containerGuid = {0};
                    DEVPROPTYPE propType = 0;
                    std::wstring key = L"LOGI_DEFAULT";
                    if (SetupDiGetDevicePropertyW(hHidInfo, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                        key = L"EXT_" + GuidToString(containerGuid);
                    }

                    if (extMap.find(key) == extMap.end()) {
                        HANDLE hDev = CreateFileW(pDetail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                        if (hDev != INVALID_HANDLE_VALUE) {
                            PHIDP_PREPARSED_DATA pData = NULL;
                            if (HidD_GetPreparsedData(hDev, &pData)) {
                                HIDP_CAPS caps;
                                if (HidP_GetCaps(pData, &caps) == HIDP_STATUS_SUCCESS &&
                                    (caps.UsagePage == 0xFF00 || caps.UsagePage == 0xFF43) &&
                                    caps.OutputReportByteLength == 20) {
                                    int bat = 0;
                                    bool charging = false;
                                    // Try device index 1 (Lightspeed receiver slot 1) or 0xFF (direct wired/wireless)
                                    if (QueryLogitechHidppBattery(hDev, 0x01, bat, charging) ||
                                        QueryLogitechHidppBattery(hDev, 0xFF, bat, charging)) {
                                        WCHAR prodName[64] = {0};
                                        if (!HidD_GetProductString(hDev, prodName, sizeof(prodName)) || !prodName[0]) {
                                            StringCchCopyW(prodName, ARRAYSIZE(prodName), L"Logitech G 无线外设");
                                        }
                                        State st = {};
                                        StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
                                        StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), prodName);
                                        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"罗技 Logitech");
                                        InferBrandAndCategory(prodName, lowerPath, st);
                                        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G Lightspeed");
                                        st.isConnected = true;
                                        st.isCharging = charging;
                                        st.battery = bat;
                                        SaveCachedBattery(st.id, st.battery);
                                        extMap[key] = st;
                                    }
                                }
                                HidD_FreePreparsedData(pData);
                            }
                            CloseHandle(hDev);
                        }
                    }
                }

                // Check Razer 91-byte Feature Report interface (VID_1532)
                if (wcsstr(lowerPath, L"vid_1532")) {
                    GUID containerGuid = {0};
                    DEVPROPTYPE propType = 0;
                    std::wstring key = L"RAZER_DEFAULT";
                    if (SetupDiGetDevicePropertyW(hHidInfo, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                        key = L"EXT_" + GuidToString(containerGuid);
                    }

                    if (extMap.find(key) == extMap.end()) {
                        HANDLE hDev = CreateFileW(pDetail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                        if (hDev != INVALID_HANDLE_VALUE) {
                            PHIDP_PREPARSED_DATA pData = NULL;
                            if (HidD_GetPreparsedData(hDev, &pData)) {
                                HIDP_CAPS caps;
                                if (HidP_GetCaps(pData, &caps) == HIDP_STATUS_SUCCESS &&
                                    caps.FeatureReportByteLength == 91) {
                                    WCHAR rawProd[64] = {0};
                                    HidD_GetProductString(hDev, rawProd, sizeof(rawProd));

                                    WCHAR prodName[64] = {0};
                                    if (_wcsnicmp(rawProd, L"Razer", 5) != 0) {
                                        StringCchPrintfW(prodName, ARRAYSIZE(prodName), L"Razer %s", rawProd[0] ? rawProd : L"无线鼠标");
                                    } else {
                                        StringCchCopyW(prodName, ARRAYSIZE(prodName), rawProd);
                                    }
                                    size_t len = wcslen(prodName);
                                    while (len > 0 && (prodName[len - 1] == L' ' || prodName[len - 1] == L'\t')) {
                                        prodName[--len] = L'\0';
                                    }

                                    bool online = false;
                                    int bat = 0;
                                    bool charging = false;
                                    QueryRazerDeviceStatus(hDev, key, online, bat, charging);

                                    State st = {};
                                    StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
                                    StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), prodName);
                                    InferBrandAndCategory(prodName, lowerPath, st);
                                    st.isConnected = online;
                                    st.isWired = false;
                                    st.isCharging = online && charging;
                                    st.hasBattery = true;
                                    st.battery = (online && bat > 0) ? bat : LoadCachedBattery(st.id, 97);
                                    if (online && bat > 0) {
                                        SaveCachedBattery(st.id, st.battery);
                                    }
                                    st.hasDpi = false;
                                    st.hasPolling = false;

                                    g_razerLastState[key] = st;
                                    extMap[key] = st;
                                }
                                HidD_FreePreparsedData(pData);
                            }
                            CloseHandle(hDev);
                        }
                    }
                }

                // Check Hyeku (黑峡谷) 2.4G wireless keyboard receiver (VID_32C2)
                if (wcsstr(lowerPath, L"vid_32c2")) {
                    GUID containerGuid = {0};
                    DEVPROPTYPE propType = 0;
                    std::wstring key = L"HYEKU_DEFAULT";
                    if (SetupDiGetDevicePropertyW(hHidInfo, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                        key = L"EXT_" + GuidToString(containerGuid);
                    }

                    if (extMap.find(key) == extMap.end()) {
                        State st = {};
                        StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
                        StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), L"黑峡谷 2.4G 无线键盘");
                        StringCchCopyW(st.brandName, ARRAYSIZE(st.brandName), L"黑峡谷 Hyeku");
                        StringCchCopyW(st.category, ARRAYSIZE(st.category), L"keyboard");
                        StringCchCopyW(st.connType, ARRAYSIZE(st.connType), L"2.4G 无线");
                        st.isConnected = true;
                        st.isWired = false;
                        st.isCharging = false;
                        st.hasBattery = false;
                        st.battery = 0;
                        st.hasDpi = false;
                        st.hasPolling = false;

                        extMap[key] = st;
                    }
                }

                // Check VGN Dragonfly-series gaming mouse (VID_391D wired, VID_3837 2.4G, VID_258A also used by some models)
                // Aggregate all VGN interfaces under the same container GUID so we only emit one State per physical device.
                if (wcsstr(lowerPath, L"vid_391d") || wcsstr(lowerPath, L"vid_3837") || wcsstr(lowerPath, L"vid_258a")) {
                    GUID containerGuid = {0};
                    DEVPROPTYPE propType = 0;
                    std::wstring key = L"VGN_DEFAULT";
                    if (SetupDiGetDevicePropertyW(hHidInfo, &devInfo, &PKEY_Win_ContainerId, &propType, (PBYTE)&containerGuid, sizeof(GUID), NULL, 0)) {
                        key = L"EXT_" + GuidToString(containerGuid);
                    }

                    // Interface capability lookup - cached, so no handle is opened on most scans.
                    std::wstring cacheKey = lowerPath;
                    auto itInfo = g_vgnIfaceCache.find(cacheKey);
                    if (itInfo == g_vgnIfaceCache.end()) {
                        BMLOG_DEBUG("VGN", "探测 VGN 接口能力 路径=%ls", pDetail->DevicePath);
                        VgnIfaceInfo info;
                        HANDLE hDev = CreateFileW(pDetail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                        if (hDev != INVALID_HANDLE_VALUE) {
                            WCHAR prodName[64] = {0};
                            HidD_GetProductString(hDev, prodName, sizeof(prodName));
                            size_t len = wcslen(prodName);
                            while (len > 0 && (prodName[len - 1] == L' ' || prodName[len - 1] == L'\t')) prodName[--len] = L'\0';
                            if (prodName[0]) info.prod = prodName;

                            PHIDP_PREPARSED_DATA pData = NULL;
                            if (HidD_GetPreparsedData(hDev, &pData)) {
                                HIDP_CAPS caps = {};
                                if (HidP_GetCaps(pData, &caps) == HIDP_STATUS_SUCCESS) {
                                    info.usagePage = caps.UsagePage;
                                    info.inLen = caps.InputReportByteLength;
                                    info.outLen = caps.OutputReportByteLength;
                                    info.isBatteryIface = (caps.UsagePage == 0xFF02 &&
                                                           caps.InputReportByteLength >= 17 &&
                                                           caps.OutputReportByteLength >= 17);
                                    info.isF2TurboPlus = wcsstr(lowerPath, L"&mi_01&col05") != nullptr &&
                                        IsF2Interface(hDev, caps, prodName);
                                }
                                HidD_FreePreparsedData(pData);
                            }
                            CloseHandle(hDev);
                        } else {
                            BMLOG_LASTERROR(BmLog::Level::Warn, "VGN", "CreateFile(查询 VGN 能力)");
                        }
                        BMLOG_INFO("VGN",
                            "VGN 接口能力 产品名=%ls UsagePage=0x%04X 输入长度=%d 输出长度=%d 支持电量=%d",
                            info.prod.c_str(), (unsigned)info.usagePage, info.inLen, info.outLen,
                            (int)info.isBatteryIface);
                        itInfo = g_vgnIfaceCache.emplace(cacheKey, info).first;
                    }
                    const VgnIfaceInfo& info = itInfo->second;
                    if (info.isF2TurboPlus && key != L"VGN_DEFAULT") {
                        auto [entry, added] = f2Paths.emplace(key, lowerPath);
                        if (!added && entry->second != lowerPath) entry->second.clear();
                    }

                    if (extMap.find(key) == extMap.end()) {
                        State st = {};
                        StringCchCopyW(st.id, ARRAYSIZE(st.id), key.c_str());
                        StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), info.prod.c_str());
                        StringCchCopyW(st.defaultModelName, ARRAYSIZE(st.defaultModelName), info.prod.c_str());
                        InferBrandAndCategory(info.prod, lowerPath, st);
                        st.hasDpi = false;
                        st.hasPolling = false;

                        bool isMouse = (wcscmp(st.category, L"mouse") == 0);
                        // VGN wired mice (Dragonfly F1/F2 etc.) have an internal battery that charges
                        // over the USB cable. Any wired USB connection means the mouse is charging.
                        st.isCharging = isMouse && st.isWired;
                        st.isConnected = true;
                        int cached = isMouse ? LoadCachedBattery(st.id, -1) : -1;
                        st.hasBattery = cached >= 0;
                        st.battery = st.hasBattery ? cached : 0;
                        if (isMouse) {
                            const auto& reading = VgnHistory(VgnModelKey(st));
                            if (reading.recent(GetTickCount())) {
                                st.hasBattery = true;
                                st.battery = reading.display;
                                if (reading.endpoint == key) st.isCharging = reading.charging;
                            }
                        }

                        BMLOG_INFO("VGN",
                            "发现 VGN 设备 键=%ls 名称=%ls 类别=%ls 品牌=%ls 有线=%d 充电=%d 电量=%d%% 路径=%ls",
                            st.id, st.modelName, st.category, st.brandName,
                            (int)st.isWired, (int)st.isCharging, st.battery, lowerPath);
                        extMap[key] = st;
                    }

                    // Re-apply the cached read-only telemetry on every scan so the flyout keeps
                    // showing DPI / report rate / LOD even when no query is due.
                    {
                        auto itVI = g_vgnInfoCache.find(key);
                        if (itVI != g_vgnInfoCache.end()) {
                            BMLOG_TRACE("VGN", "复用 VGN 参数缓存 键=%ls", key.c_str());
                            ApplyVgnInfo(extMap[key], itVI->second);
                        } else {
                            BMLOG_TRACE("VGN", "尚无 VGN 参数缓存 键=%ls", key.c_str());
                        }
                    }

                    // Battery refresh: only on the UsagePage 0xFF02 interface, and at most once
                    // per device per interval. A successful query also overwrites the charging
                    // flag, which is otherwise only guessed from isWired.
                    DWORD& lastQueryTick = g_vgnLastQueryTick[key];
                    bool dueForQuery = (lastQueryTick == 0) ||
                                       ((GetTickCount() - lastQueryTick) >= VGN_QUERY_INTERVAL_MS);
                    if (info.isBatteryIface && dueForQuery) {
                        std::lock_guard<std::mutex> transaction(g_vgnIoMutex);
                        BMLOG_DEBUG("VGN", "VGN 电量查询到期 键=%ls 上次查询tick=%lu", key.c_str(),
                            (unsigned long)lastQueryTick);
                        HANDLE hRw = CreateFileW(pDetail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                                 FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                                 OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                        if (hRw == INVALID_HANDLE_VALUE) {
                            BMLOG_LASTERROR(BmLog::Level::Warn, "VGN", "CreateFile(VGN 电量接口,读写)");
                        }
                        if (hRw != INVALID_HANDLE_VALUE) {
                            State& st = extMap[key];
                            bool online = false;
                            int bat = 0;
                            bool charging = false;
                            bool queried = QueryVgnDeviceBattery(hRw, key, VgnModelKey(st),
                                info.isF2TurboPlus && !st.isWired, online, bat, charging);
                            BMLOG_DEBUG("VGN", "VGN 电量查询返回 键=%ls 成功=%d online=%d 电量=%d 充电=%d",
                                key.c_str(), (int)queried, (int)online, bat, (int)charging);
                            if (queried) {
                                if (online) {
                                    st.hasBattery = true;
                                    st.battery = bat;
                                    SaveCachedBattery(st.id, bat);
                                }
                                // The protocol reports the charging flag, so it wins over the
                                // "wired means charging" guess made when the state was created.
                                st.isCharging = charging;
                                st.isConnected = online;

                                // Read-only EEPROM telemetry (DPI, report rate, LOD ...). Only
                                // attempted while the mouse is awake, i.e. right after a
                                // successful battery query.
                                DWORD& infoTick = g_vgnInfoTick[key];
                                if (online && (infoTick == 0 || (GetTickCount() - infoTick) >= VGN_INFO_INTERVAL_MS)) {
                                    VgnInfo vi;
                                    if (QueryVgnDeviceInfo(hRw, vi, info.isF2TurboPlus)) {
                                        g_vgnInfoCache[key] = vi;
                                        ApplyVgnInfo(st, vi);
                                        infoTick = GetTickCount();
                                    } else {
                                        // The mouse was asleep: retry on the next scan instead of
                                        // waiting the full interval.
                                        BMLOG_WARN("VGN", "VGN 只读参数读取失败，30 秒后重试 键=%ls", key.c_str());
                                        infoTick = GetTickCount() - VGN_INFO_INTERVAL_MS + 30000;
                                    }
                                }
                            }
                            CloseHandle(hRw);
                            // Full interval after a successful read. After a failure the device was
                            // probably asleep or another process consumed the response, so leave
                            // the throttle due and retry on the next scan instead of locking the
                            // device out for 5 minutes.
                            lastQueryTick = queried && online ? GetTickCount() : 0;
                            BMLOG_TRACE("VGN", "VGN 查询节流更新 键=%ls 下次tick=%lu", key.c_str(),
                                (unsigned long)lastQueryTick);
                        }
                    }
                }
            }
            free(pDetail);
        }
        SetupDiDestroyDeviceInfoList(hHidInfo);
    }

    {
        std::lock_guard<std::mutex> transaction(g_zg4IoMutex);
        std::lock_guard<std::mutex> lock(g_zg4PathsMutex);
        if (g_hStopEvent && WaitForSingleObject(g_hStopEvent, 0) == WAIT_TIMEOUT) {
            g_zg4Paths.swap(zg4Paths);
        }
    }
    for (auto entry = g_vgnLastQueryTick.begin(); entry != g_vgnLastQueryTick.end();) {
        if (extMap.find(entry->first) == extMap.end()) entry = g_vgnLastQueryTick.erase(entry);
        else ++entry;
    }

    // Deduplicate VGN entries sharing the same product name + category but different ContainerIds.
    // A VGN mouse exposes two nodes simultaneously when the USB cable is plugged in:
    //   PID_1A31 (2.4G receiver) + PID_1036 (USB cable). We merge them into ONE entry,
    // and the wired (isWired) side wins so the UI shows "USB 有线 + charging".
    std::vector<State> out;
    std::map<std::wstring, int> seenIdx; // key = model+category, value = index in out
    for (auto& kv : extMap) {
        const State& s = kv.second;
        bool isVgn = (wcsstr(s.brandName, L"VGN") != nullptr);
        if (isVgn) {
            std::wstring mergeKey = VgnModelKey(s);
            auto it = seenIdx.find(mergeKey);
            if (it != seenIdx.end()) {
                State& existing = out[it->second];
                State prev = existing;
                auto batteryRank = [](const State& device) {
                    if (!device.hasBattery) return 0;
                    auto tick = g_vgnLastQueryTick.find(device.id);
                    return tick != g_vgnLastQueryTick.end() && tick->second != 0 ? 2 : 1;
                };
                const int incomingRank = batteryRank(s);
                const int previousRank = batteryRank(prev);
                const bool preferWired = s.isWired && !prev.isWired;
                const State& source = (incomingRank > previousRank ||
                    (incomingRank == previousRank && preferWired)) ? s : prev;
                if (preferWired) existing = s;
                existing.hasBattery = source.hasBattery;
                existing.battery = source.battery;
                existing.isCharging = source.isCharging;
                BMLOG_DEBUG("VGN", "合并设备=%ls 电量来源=%ls 电量=%d%% 充电=%d",
                    existing.id, source.id, existing.battery, (int)existing.isCharging);
                if (!existing.hasExtraInfo) {
                    const State& alternate = preferWired ? prev : s;
                    auto info = g_vgnInfoCache.find(alternate.id);
                    if (info != g_vgnInfoCache.end()) ApplyVgnInfo(existing, info->second);
                }
                existing.isConnected = prev.isConnected || s.isConnected;
                continue; // skip adding duplicate
            }
            seenIdx[mergeKey] = (int)out.size();
        }
        out.push_back(std::move(kv.second));
    }
    {
        // Expose only the endpoint that survived the wired/wireless merge.
        std::lock_guard<std::mutex> transaction(g_vgnIoMutex);
        std::lock_guard<std::mutex> lock(g_f2PathsMutex);
        g_f2Paths.clear();
        if (!g_hStopEvent || WaitForSingleObject(g_hStopEvent, 0) != WAIT_TIMEOUT) return out;
        for (const auto& device : out) {
            auto found = f2Paths.find(device.id);
            if (found != f2Paths.end()) g_f2Paths.insert(*found);
        }
    }
    return out;
}

// ----------------------------------------------------------------------------
// State Synchronization & Primary Tray Device Selection
// ----------------------------------------------------------------------------

static void ApplyNamesAndOrderLocked() {
    for (auto& st : g_devices) {
        if (!st.defaultModelName[0]) {
            StringCchCopyW(st.defaultModelName, ARRAYSIZE(st.defaultModelName), st.modelName);
        }
        std::wstring custom = LoadCustomName(st.id);
        if (!custom.empty()) {
            StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), custom.c_str());
        } else {
            StringCchCopyW(st.modelName, ARRAYSIZE(st.modelName), st.defaultModelName);
        }
    }

    if (!g_deviceOrder.empty()) {
        std::stable_sort(g_devices.begin(), g_devices.end(), [](const State& a, const State& b) {
            auto itA = std::find(g_deviceOrder.begin(), g_deviceOrder.end(), a.id);
            auto itB = std::find(g_deviceOrder.begin(), g_deviceOrder.end(), b.id);
            size_t rankA = (itA != g_deviceOrder.end()) ? (size_t)std::distance(g_deviceOrder.begin(), itA) : 10000;
            size_t rankB = (itB != g_deviceOrder.end()) ? (size_t)std::distance(g_deviceOrder.begin(), itB) : 10000;
            return rankA < rankB;
        });
    }

    // Ensure any newly discovered devices are appended to g_deviceOrder so ordering is stable
    bool orderAppended = false;
    for (const auto& st : g_devices) {
        if (st.id[0] && std::find(g_deviceOrder.begin(), g_deviceOrder.end(), st.id) == g_deviceOrder.end()) {
            g_deviceOrder.push_back(st.id);
            orderAppended = true;
        }
    }
    if (orderAppended) {
        SaveDeviceOrderLocked();
    }

    for (size_t i = 0; i < g_devices.size(); ++i) {
        g_devices[i].isPinned = (i == 0);
    }
}

static State SelectPrimaryLocked() {
    if (g_devices.empty()) {
        BMLOG_DEBUG("DEVICE", "选择主设备：设备列表为空，返回占位状态");
        State emptySt = {};
        StringCchCopyW(emptySt.modelName, ARRAYSIZE(emptySt.modelName), L"未检测到外设");
        StringCchCopyW(emptySt.defaultModelName, ARRAYSIZE(emptySt.defaultModelName), L"未检测到外设");
        StringCchCopyW(emptySt.brandName, ARRAYSIZE(emptySt.brandName), L"多设备监控");
        StringCchCopyW(emptySt.category, ARRAYSIZE(emptySt.category), L"mouse");
        StringCchCopyW(emptySt.connType, ARRAYSIZE(emptySt.connType), L"离线");
        emptySt.isConnected = false;
        return emptySt;
    }

    // The device moved to the top of the list displays its battery in the status bar
    for (const auto& d : g_devices) {
        if (d.hasBattery) {
            BMLOG_DEBUG("DEVICE", "选择主设备：%ls (id=%ls 电量=%d%% 充电=%d 连接=%d 类型=%ls)",
                d.modelName, d.id, d.battery, (int)d.isCharging, (int)d.isConnected, d.connType);
            return d;
        }
    }

    BMLOG_DEBUG("DEVICE", "选择主设备：无带电池设备，回退列表首项 %ls", g_devices[0].modelName);
    return g_devices[0];
}

static void RebuildDeviceList(const std::vector<ActiveRapooSession*>& rapooSessions,
                              const std::vector<State>& externalDevs,
                              DWORD changeMask) {
    State primaryCopy = {};
    EnterCriticalSection(&g_csState);
    g_devices.clear();

    // Default initial discovery order before user sorting: Rapoo battery devices -> External battery devices -> Docks
    for (const auto* s : rapooSessions) {
        if (!s->state.hasBattery) continue;
        g_devices.push_back(s->state);
    }

    for (const auto& st : externalDevs) {
        g_devices.push_back(st);
    }

    for (const auto* s : rapooSessions) {
        if (s->state.hasBattery) continue;
        g_devices.push_back(s->state);
    }

    ApplyNamesAndOrderLocked();
    primaryCopy = SelectPrimaryLocked();
    LeaveCriticalSection(&g_csState);

    BMLOG_INFO("DEVICE",
        "重建设备列表 总数=%d (Rapoo通道=%d 外部设备=%d) changeMask=0x%08X 主设备=%ls 电量=%d%%",
        (int)g_devices.size(), (int)rapooSessions.size(), (int)externalDevs.size(),
        (unsigned)changeMask, primaryCopy.modelName, primaryCopy.battery);
    for (size_t i = 0; i < g_devices.size(); ++i) {
        const State& d = g_devices[i];
        BMLOG_DEBUG("DEVICE",
            "  设备[%d] id=%ls 名称=%ls 品牌=%ls 类别=%ls 连接=%d 有线=%d 充电=%d 电量=%d%% 回报率=%d 置顶=%d",
            (int)i, d.id, d.modelName, d.brandName, d.category,
            (int)d.isConnected, (int)d.isWired, (int)d.isCharging, d.battery, d.pollingHz,
            (int)d.isPinned);
    }

    if (g_callback && changeMask != 0) {
        BMLOG_TRACE("DEVICE", "回调宿主 changeMask=0x%08X", (unsigned)changeMask);
        g_callback(primaryCopy, changeMask);
    }
}

// ----------------------------------------------------------------------------
// Background Multi-Device Worker Thread
// ----------------------------------------------------------------------------

static void CloseRapooSession(ActiveRapooSession* s) {
    if (!s) return;
    if (s->hStatus != INVALID_HANDLE_VALUE) {
        if (s->readPending) CancelIo(s->hStatus);
        CloseHandle(s->hStatus);
    }
    if (s->hControl != INVALID_HANDLE_VALUE) CloseHandle(s->hControl);
    if (s->hFeature != INVALID_HANDLE_VALUE) CloseHandle(s->hFeature);
    if (s->hReadEvent) CloseHandle(s->hReadEvent);
    delete s;
}

// Strict full-screen game detection.
// Only two cases count: a Direct3D full-screen app, or a borderless window that covers an
// entire monitor. Deliberately NOT using QUNS_BUSY / QUNS_QUIET_HOURS / QUNS_APP from
// SHQueryUserNotificationState, because "focus assist"/"busy" states would otherwise pause
// monitoring indefinitely even when no game is running.
static bool IsGameFullscreen() {
    HMODULE hShell = GetModuleHandleW(L"shell32.dll");
    if (!hShell) hShell = LoadLibraryW(L"shell32.dll");
    if (hShell) {
        typedef HRESULT (WINAPI *pfnSHQueryUserNotificationState)(int*);
        pfnSHQueryUserNotificationState pfn = (pfnSHQueryUserNotificationState)GetProcAddress(hShell, "SHQueryUserNotificationState");
        if (pfn) {
            int quns = 1;
            if (SUCCEEDED(pfn(&quns)) && quns == 3 /* QUNS_RUNNING_D3D_FULL_SCREEN */) {
                return true;
            }
        }
    }

    HWND hFore = GetForegroundWindow();
    if (!hFore || hFore == GetDesktopWindow() || hFore == GetShellWindow()) return false;

    WCHAR cls[64] = {0};
    GetClassNameW(hFore, cls, ARRAYSIZE(cls));
    if (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0 ||
        _wcsicmp(cls, L"Shell_TrayWnd") == 0 || _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        return false;
    }

    RECT rc = {0};
    if (!GetWindowRect(hFore, &rc)) return false;
    HMONITOR hMon = MonitorFromWindow(hFore, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = { sizeof(mi) };
    if (!GetMonitorInfoW(hMon, &mi)) return false;

    return rc.left <= mi.rcMonitor.left && rc.top <= mi.rcMonitor.top &&
           rc.right >= mi.rcMonitor.right && rc.bottom >= mi.rcMonitor.bottom;
}

static DWORD WINAPI HidWorkerThread(LPVOID) {
    std::vector<ActiveRapooSession*> sessions;
    std::vector<State> extDevices;
    DWORD lastExtScanTick = 0;

    BMLOG_INFO("DEVICE", "HID 工作线程启动 tid=%lu", (unsigned long)GetCurrentThreadId());

    while (WaitForSingleObject(g_hStopEvent, 0) == WAIT_TIMEOUT) {
        // While a full-screen game is running, do not touch any device at all: HID enumeration,
        // Feature Report IO and Rapoo pings all contend with the OS input path and show up as
        // micro-stutter. Only the stop event and device-change events are honoured here, so the
        // app still shuts down promptly and rescans right after the game exits.
        if (IsGameFullscreen()) {
            BMLOG_DEBUG("DEVICE", "检测到全屏游戏，暂停 HID 枚举以免影响输入延迟");
            HANDLE gamingWait[2] = { g_hStopEvent, g_hDevChangeEvent };
            DWORD wr = WaitForMultipleObjects(2, gamingWait, FALSE, 5000);
            if (wr == WAIT_OBJECT_0) break;
            if (wr == WAIT_OBJECT_0 + 1) {
                ResetEvent(g_hDevChangeEvent);
                lastExtScanTick = 0;
                BMLOG_DEBUG("DEVICE", "游戏期间收到设备变更通知，重置外部设备扫描节流");
            }
            continue;
        }

        // 1. Discover all Rapoo endpoint groups and reconcile active sessions
        auto groups = DiscoverAllRapooGroups();
        bool listChanged = false;
        BMLOG_TRACE("DEVICE", "本轮扫描到 Rapoo 端点组 %d 个，当前活动会话 %d 个",
            (int)groups.size(), (int)sessions.size());

        // Remove sessions whose hardware was unplugged
        for (auto it = sessions.begin(); it != sessions.end(); ) {
            bool stillPresent = false;
            for (const auto& g : groups) {
                if (g.id == (*it)->info.id) {
                    stillPresent = true;
                    break;
                }
            }
            if (!stillPresent) {
                BMLOG_INFO("DEVICE", "Rapoo 设备已拔出，关闭会话 %ls", (*it)->state.id);
                CloseRapooSession(*it);
                it = sessions.erase(it);
                listChanged = true;
            } else {
                ++it;
            }
        }

        // Open new sessions for newly arrived Rapoo devices
        for (const auto& g : groups) {
            bool exists = false;
            for (const auto* s : sessions) {
                if (s->info.id == g.id) {
                    exists = true;
                    break;
                }
            }
            if (exists) continue;

            BMLOG_INFO("DEVICE", "发现新 Rapoo 设备，建立会话 id=%ls 型号=%ls 有线=%d",
                g.id.c_str(), g.modelName.c_str(), (int)g.isWired);
            ActiveRapooSession* sess = new ActiveRapooSession();
            sess->info = g;

            StringCchCopyW(sess->state.id, ARRAYSIZE(sess->state.id), g.id.c_str());
            StringCchCopyW(sess->state.modelName, ARRAYSIZE(sess->state.modelName), g.modelName.c_str());
            StringCchCopyW(sess->state.brandName, ARRAYSIZE(sess->state.brandName), L"雷柏 Rapoo");

            if (g.hasTelemetry()) {
                HANDLE hStatus = CreateFileW(g.pathStatus.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                if (hStatus == INVALID_HANDLE_VALUE) {
                    BMLOG_LASTERROR(BmLog::Level::Warn, "DEVICE", "CreateFile(Rapoo 状态接口)");
                    delete sess;
                    continue;
                }
                HidD_SetNumInputBuffers(hStatus, 64);
                sess->hStatus = hStatus;
                sess->hReadEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
                sess->ov.hEvent = sess->hReadEvent;

                if (!g.pathControl.empty()) {
                    sess->hControl = CreateFileW(g.pathControl.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                    if (sess->hControl == INVALID_HANDLE_VALUE) {
                        sess->hControl = CreateFileW(g.pathControl.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
                    }
                }
                if (!g.pathFeature.empty()) {
                    sess->hFeature = CreateFileW(g.pathFeature.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                    if (sess->hFeature == INVALID_HANDLE_VALUE) {
                        sess->hFeature = CreateFileW(g.pathFeature.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                    }
                    if (sess->hFeature == INVALID_HANDLE_VALUE) {
                        sess->hFeature = CreateFileW(g.pathFeature.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
                    }
                }

                StringCchCopyW(sess->state.category, ARRAYSIZE(sess->state.category), L"mouse");
                StringCchCopyW(sess->state.connType, ARRAYSIZE(sess->state.connType), g.isWired ? L"USB 有线" : L"2.4G 无线");
                sess->state.isConnected = true;
                sess->state.isWired = g.isWired;
                sess->state.isCharging = g.isWired;
                sess->state.hasBattery = true;
                sess->state.battery = LoadCachedBattery(g.id.c_str(), 100);
                sess->state.hasDpi = true;
                sess->state.dpiLevel = 1;
                sess->state.dpiX = 800;
                sess->state.dpiY = 800;
                sess->state.hasPolling = true;
                sess->state.pollingHz = 1000;

                // Start overlapped ReadFile on hStatus BEFORE sending unlock/status request
                // so the immediate 0x07 status response is captured without race condition
                ResetEvent(sess->hReadEvent);
                DWORD initBytesRead = 0;
                BOOL rOk = ReadFile(sess->hStatus, sess->readBuf, 19, &initBytesRead, &sess->ov);
                if (rOk) {
                    SetEvent(sess->hReadEvent);
                    sess->readPending = true;
                } else if (GetLastError() == ERROR_IO_PENDING) {
                    sess->readPending = true;
                }

                // Read-only unlock handshake & immediate status report request (0xA7)
                SendRapooUnlock(sess->hControl);

                // Harvest immediate status report if available within 150ms
                if (sess->readPending && WaitForSingleObject(sess->hReadEvent, 150) == WAIT_OBJECT_0) {
                    sess->readPending = false;
                    DWORD bytesRead = 0;
                    if (GetOverlappedResult(sess->hStatus, &sess->ov, &bytesRead, FALSE)) {
                        Rapoo::DeviceStatus devStatus;
                        if (Rapoo::ParseStatusReport(sess->readBuf, bytesRead, devStatus, sess->state.battery)) {
                            sess->gotFirstPacket = true;
                            sess->state.dpiLevel = devStatus.dpiLevel;
                            sess->state.dpiX = devStatus.dpiX;
                            sess->state.dpiY = devStatus.dpiY;
                            sess->state.battery = devStatus.battery;
                            sess->state.isCharging = devStatus.isCharging || sess->state.isWired;
                            if (devStatus.pollingHz > 0) {
                                sess->state.pollingHz = devStatus.pollingHz;
                            }
                            SaveCachedBattery(sess->state.id, devStatus.battery);
                        }
                    }
                }

                int hz = sess->state.pollingHz;
                if (PingRapooSession(*sess, hz)) {
                    sess->state.pollingHz = hz;
                }
            } else {
                // Non-telemetry Rapoo USB device (e.g. Charging Dock / RGB Dock PID_4827)
                StringCchCopyW(sess->state.category, ARRAYSIZE(sess->state.category), L"dock");
                StringCchCopyW(sess->state.connType, ARRAYSIZE(sess->state.connType), L"USB 底座");
                sess->state.isConnected = true;
                sess->state.isWired = true;
                sess->state.isCharging = false;
                sess->state.hasBattery = false;
                sess->state.battery = 0;
                sess->state.hasDpi = false;
                sess->state.hasPolling = false;
            }

            sessions.push_back(sess);
            listChanged = true;
        }

        // 2. Scan external multi-brand / Bluetooth devices periodically or on PnP change
        DWORD nowTick = GetTickCount();
        // Full HID enumeration opens handles on every interface, which contends with the OS
        // input path and shows up as micro-stutter in games, so it stays rare (measured ~15 ms of
        // CPU per pass) and is skipped entirely while a full-screen game is running. Plug/unplug
        // still triggers an immediate rescan through the PnP watcher.
        const DWORD extInterval = 60000;
        if (listChanged || lastExtScanTick == 0 || (nowTick - lastExtScanTick) >= extInterval) {
            auto newExt = DiscoverExternalBatteryDevices();
            bool extDiff = (newExt.size() != extDevices.size());
            if (!extDiff) {
                for (size_t i = 0; i < newExt.size(); ++i) {
                    if (wcscmp(newExt[i].id, extDevices[i].id) != 0 ||
                        newExt[i].isConnected != extDevices[i].isConnected ||
                        newExt[i].isWired != extDevices[i].isWired ||
                        newExt[i].hasBattery != extDevices[i].hasBattery ||
                        newExt[i].isCharging != extDevices[i].isCharging ||
                        newExt[i].battery != extDevices[i].battery ||
                        wcscmp(newExt[i].modelName, extDevices[i].modelName) != 0 ||
                        newExt[i].hasDpi != extDevices[i].hasDpi ||
                        newExt[i].dpiX != extDevices[i].dpiX ||
                        newExt[i].dpiY != extDevices[i].dpiY ||
                        newExt[i].dpiStage != extDevices[i].dpiStage ||
                        newExt[i].hasPolling != extDevices[i].hasPolling ||
                        newExt[i].pollingHz != extDevices[i].pollingHz ||
                        newExt[i].hasExtraInfo != extDevices[i].hasExtraInfo ||
                        newExt[i].lodTenthsMm != extDevices[i].lodTenthsMm ||
                        newExt[i].sleepSeconds != extDevices[i].sleepSeconds ||
                        newExt[i].debounceMs != extDevices[i].debounceMs ||
                        newExt[i].motionSync != extDevices[i].motionSync ||
                        newExt[i].angleEnabled != extDevices[i].angleEnabled ||
                        newExt[i].angleTuneValid != extDevices[i].angleTuneValid ||
                        newExt[i].angleTune != extDevices[i].angleTune) {
                        extDiff = true;
                        break;
                    }
                }
            }
            if (extDiff || listChanged) {
                extDevices = std::move(newExt);
                listChanged = true;
            }
            lastExtScanTick = nowTick;
        }

        if (listChanged) {
            RebuildDeviceList(sessions, extDevices, CHANGE_CONNECTED | CHANGE_BATTERY | CHANGE_LIST);
        }

        // 3. Issue async reads on all active Rapoo sessions with telemetry and wait on events
        std::vector<HANDLE> waitHandles;
        waitHandles.push_back(g_hStopEvent);
        waitHandles.push_back(g_hDevChangeEvent);
        waitHandles.push_back(g_hForceRefreshEvent);

        for (auto* s : sessions) {
            if (!s->info.hasTelemetry()) continue;
            if (!s->readPending && s->hStatus != INVALID_HANDLE_VALUE) {
                ResetEvent(s->hReadEvent);
                DWORD bytesRead = 0;
                BOOL ok = ReadFile(s->hStatus, s->readBuf, 19, &bytesRead, &s->ov);
                if (ok) {
                    SetEvent(s->hReadEvent);
                    s->readPending = true;
                } else if (GetLastError() == ERROR_IO_PENDING) {
                    s->readPending = true;
                }
            }
            if (s->readPending && waitHandles.size() < MAXIMUM_WAIT_OBJECTS) {
                waitHandles.push_back(s->hReadEvent);
            }
        }

        DWORD waitTimeout = sessions.empty() ? 2500 : 3000;
        DWORD waitRes = WaitForMultipleObjects((DWORD)waitHandles.size(), waitHandles.data(), FALSE, waitTimeout);

        if (waitRes == WAIT_OBJECT_0) {
            // Stop requested
            break;
        } else if (waitRes == WAIT_OBJECT_0 + 1) {
            // PnP Device Arrival / Removal debounce
            Sleep(500);
            while (WaitForSingleObject(g_hDevChangeEvent, 0) == WAIT_OBJECT_0) {
                ResetEvent(g_hDevChangeEvent);
                Sleep(100);
            }
            // Changing between the cable and receiver can expose a stale cached DPI stage.
            ResetVgnQueryThrottle();
            lastExtScanTick = 0;
            continue;
        } else if (waitRes == WAIT_OBJECT_0 + 2) {
            // Force refresh requested
            for (auto* s : sessions) {
                if (!s->info.hasTelemetry()) continue;
                int hz = s->state.pollingHz;
                if (PingRapooSession(*s, hz)) {
                    s->state.pollingHz = hz;
                }
                SendRapooUnlock(s->hControl);
            }
            // Manual refresh must not be swallowed by the VGN battery throttle.
            ResetVgnQueryThrottle();
            extDevices = DiscoverExternalBatteryDevices();
            lastExtScanTick = GetTickCount();
            RebuildDeviceList(sessions, extDevices, CHANGE_BATTERY | CHANGE_POLLING | CHANGE_LIST);
            continue;
        } else if (waitRes == WAIT_TIMEOUT) {
            // Ping wireless Rapoo dongles to check sleep/online status
            DWORD mask = 0;
            for (auto* s : sessions) {
                if (s->info.hasTelemetry() && s->gotFirstPacket && !s->state.isWired) {
                    int hz = 0;
                    bool alive = PingRapooSession(*s, hz);
                    BMLOG_DEBUG("DEVICE", "Rapoo 心跳结果 设备=%ls 在线=%d 回报率=%dHz",
                        s->state.id, (int)alive, hz);
                    if (!alive && s->state.isConnected) {
                        s->state.isConnected = false;
                        s->state.isCharging = false;
                        mask |= CHANGE_CONNECTED | CHANGE_BATTERY;
                    } else if (alive && !s->state.isConnected) {
                        s->state.isConnected = true;
                        s->state.pollingHz = hz;
                        mask |= CHANGE_CONNECTED | CHANGE_POLLING;
                    }
                }
            }
            if (mask != 0) {
                RebuildDeviceList(sessions, extDevices, mask);
            }
            continue;
        }

        // Check which Rapoo session(s) completed a status packet read
        DWORD totalMask = 0;
        bool sessionBroken = false;
        for (auto* s : sessions) {
            if (!s->readPending) continue;
            if (WaitForSingleObject(s->hReadEvent, 0) == WAIT_OBJECT_0) {
                s->readPending = false;
                DWORD bytesRead = 0;
                if (!GetOverlappedResult(s->hStatus, &s->ov, &bytesRead, FALSE)) {
                    sessionBroken = true;
                    continue;
                }

                Rapoo::DeviceStatus devStatus;
                if (Rapoo::ParseStatusReport(s->readBuf, bytesRead, devStatus, s->state.battery)) {
                    s->gotFirstPacket = true;
                    if (!s->state.isConnected) {
                        s->state.isConnected = true;
                        totalMask |= CHANGE_CONNECTED;
                    }
                    bool effWired = s->info.isWired || devStatus.isWired;
                    if (effWired != s->state.isWired) {
                        s->state.isWired = effWired;
                        StringCchCopyW(s->state.connType, ARRAYSIZE(s->state.connType), effWired ? L"USB 有线" : L"2.4G 无线");
                        totalMask |= CHANGE_CONNECTED;
                    }
                    if (devStatus.dpiLevel != s->state.dpiLevel || devStatus.dpiX != s->state.dpiX) {
                        s->state.dpiLevel = devStatus.dpiLevel;
                        s->state.dpiX = devStatus.dpiX;
                        s->state.dpiY = devStatus.dpiY;
                        totalMask |= CHANGE_DPI;
                    }
                    if (devStatus.pollingHz > 0 && devStatus.pollingHz != s->state.pollingHz) {
                        s->state.pollingHz = devStatus.pollingHz;
                        totalMask |= CHANGE_POLLING;
                    }
                    bool effCharging = devStatus.isCharging || effWired;
                    BMLOG_DEBUG("DEVICE",
                        "Rapoo 状态包 设备=%ls 电量=%d%% 充电=%d 有线=%d DPI档=%d DPI=%d 回报率=%dHz 字节=%lu",
                        s->state.id, devStatus.battery, (int)effCharging, (int)effWired,
                        devStatus.dpiLevel, devStatus.dpiX, devStatus.pollingHz,
                        (unsigned long)bytesRead);
                    if (devStatus.battery != s->state.battery || effCharging != s->state.isCharging) {
                        s->state.battery = devStatus.battery;
                        s->state.isCharging = effCharging;
                        SaveCachedBattery(s->state.id, devStatus.battery);
                        totalMask |= CHANGE_BATTERY;
                    }
                }
            }
        }

        if (sessionBroken) {
            // Clean up broken session so next loop iteration re-enumerates
            for (auto it = sessions.begin(); it != sessions.end(); ) {
                DWORD dummy = 0;
                if (!(*it)->readPending && !GetOverlappedResult((*it)->hStatus, &(*it)->ov, &dummy, FALSE) && GetLastError() == ERROR_DEVICE_NOT_CONNECTED) {
                    CloseRapooSession(*it);
                    it = sessions.erase(it);
                } else {
                    ++it;
                }
            }
            totalMask |= CHANGE_CONNECTED | CHANGE_LIST;
        }

        if (totalMask != 0) {
            RebuildDeviceList(sessions, extDevices, totalMask);
        }
    }

    for (auto* s : sessions) {
        CloseRapooSession(s);
    }
    sessions.clear();
    BMLOG_INFO("DEVICE", "HID 工作线程退出 tid=%lu", (unsigned long)GetCurrentThreadId());
    return 0;
}

// ----------------------------------------------------------------------------
// Public API
// ----------------------------------------------------------------------------

bool Start(HWND hNotifyWnd, StateCallback callback) {
    EnsureCsInitialized();
    g_hNotifyWnd = hNotifyWnd;
    g_callback = callback;

    g_pinnedDeviceId = LoadRegistryString(L"PinnedDeviceId");
    g_deviceOrder = ParseDeviceOrderString(LoadRegistryString(L"DeviceOrder"));
    if (g_deviceOrder.empty() && !g_pinnedDeviceId.empty()) {
        g_deviceOrder.push_back(g_pinnedDeviceId);
    }

    g_hStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_hDevChangeEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
    g_hForceRefreshEvent = CreateEventW(NULL, FALSE, FALSE, NULL);

    BMLOG_INFO("DEVICE", "Device::Start 通知窗口=%p 置顶设备=%ls 顺序条目=%d",
        (void*)hNotifyWnd, g_pinnedDeviceId.c_str(), (int)g_deviceOrder.size());
    g_hWorkerThread = CreateThread(NULL, 0, HidWorkerThread, NULL, 0, NULL);
    if (!g_hWorkerThread) {
        BMLOG_LASTERROR(BmLog::Level::Error, "DEVICE", "CreateThread(HidWorkerThread)");
    }
    return (g_hWorkerThread != NULL);
}

void Stop() {
    BMLOG_INFO("DEVICE", "Device::Stop 请求停止 HID 线程");
    if (g_hStopEvent) SetEvent(g_hStopEvent);
    if (g_hWorkerThread) {
        DWORD wr = WaitForSingleObject(g_hWorkerThread, 2000);
        if (wr != WAIT_OBJECT_0) {
            BMLOG_WARN("DEVICE", "等待 HID 线程退出超时（%lu），将强制关闭句柄",
                (unsigned long)wr);
        }
        CloseHandle(g_hWorkerThread);
        g_hWorkerThread = NULL;
    }
    {
        std::lock_guard<std::mutex> transaction(g_vgnIoMutex);
        std::lock_guard<std::mutex> lock(g_f2PathsMutex);
        g_f2Paths.clear();
    }
    {
        std::lock_guard<std::mutex> transaction(g_zg4IoMutex);
        std::lock_guard<std::mutex> lock(g_zg4PathsMutex);
        g_zg4Paths.clear();
        if (g_hStopEvent) { CloseHandle(g_hStopEvent); g_hStopEvent = NULL; }
    }
    if (g_hDevChangeEvent) { CloseHandle(g_hDevChangeEvent); g_hDevChangeEvent = NULL; }
    if (g_hForceRefreshEvent) { CloseHandle(g_hForceRefreshEvent); g_hForceRefreshEvent = NULL; }
    BMLOG_INFO("DEVICE", "Device::Stop 完成");
}

void NotifyDeviceChange() {
    BMLOG_DEBUG("DEVICE", "收到系统设备变更通知");
    if (g_hDevChangeEvent) {
        SetEvent(g_hDevChangeEvent);
    } else {
        BMLOG_WARN("DEVICE", "设备变更事件句柄为空，本次通知被丢弃");
    }
}

bool RefreshPollingRate() {
    if (g_hForceRefreshEvent) {
        SetEvent(g_hForceRefreshEvent);
        return true;
    }
    return false;
}

void ForceRefresh() {
    BMLOG_DEBUG("DEVICE", "强制刷新请求");
    if (g_hForceRefreshEvent) {
        SetEvent(g_hForceRefreshEvent);
    } else {
        BMLOG_WARN("DEVICE", "强制刷新事件句柄为空");
    }
}

State GetCurrentState() {
    EnsureCsInitialized();
    EnterCriticalSection(&g_csState);
    State st = SelectPrimaryLocked();
    LeaveCriticalSection(&g_csState);
    BMLOG_TRACE("DEVICE", "GetCurrentState -> %ls id=%ls 电量=%d%% 充电=%d 连接=%d",
        st.modelName, st.id, st.battery, (int)st.isCharging, (int)st.isConnected);
    return st;
}

std::vector<State> GetAllDevices() {
    EnsureCsInitialized();
    EnterCriticalSection(&g_csState);
    std::vector<State> copy = g_devices;
    LeaveCriticalSection(&g_csState);
    BMLOG_TRACE("DEVICE", "GetAllDevices -> %d 台", (int)copy.size());
    return copy;
}

std::wstring GetPinnedDeviceId() {
    EnsureCsInitialized();
    EnterCriticalSection(&g_csState);
    std::wstring id = (!g_devices.empty()) ? g_devices[0].id : g_pinnedDeviceId;
    LeaveCriticalSection(&g_csState);
    return id;
}

void SetPinnedDeviceId(const WCHAR* deviceId) {
    if (!deviceId || !deviceId[0]) return;
    std::vector<std::wstring> newOrder;
    newOrder.push_back(deviceId);
    SetDeviceOrder(newOrder);
}

void SetDeviceOrder(const std::vector<std::wstring>& orderedIds) {
    EnsureCsInitialized();
    State primaryCopy = {};
    EnterCriticalSection(&g_csState);

    std::vector<std::wstring> merged;
    for (const auto& id : orderedIds) {
        if (!id.empty() && std::find(merged.begin(), merged.end(), id) == merged.end()) {
            merged.push_back(id);
        }
    }
    for (const auto& existing : g_deviceOrder) {
        if (!existing.empty() && std::find(merged.begin(), merged.end(), existing) == merged.end()) {
            merged.push_back(existing);
        }
    }
    g_deviceOrder = std::move(merged);
    SaveDeviceOrderLocked();

    ApplyNamesAndOrderLocked();
    primaryCopy = SelectPrimaryLocked();
    LeaveCriticalSection(&g_csState);

    if (g_callback) {
        g_callback(primaryCopy, CHANGE_CONNECTED | CHANGE_BATTERY | CHANGE_LIST);
    }
}

void SetDeviceCustomName(const WCHAR* deviceId, const WCHAR* customName) {
    if (!deviceId || !deviceId[0]) return;
    EnsureCsInitialized();
    State primaryCopy = {};
    EnterCriticalSection(&g_csState);

    SaveCustomName(deviceId, customName);
    ApplyNamesAndOrderLocked();
    primaryCopy = SelectPrimaryLocked();
    LeaveCriticalSection(&g_csState);

    if (g_callback) {
        g_callback(primaryCopy, CHANGE_LIST);
    }
}

} // namespace Device
