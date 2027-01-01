#define RAPOO_CORE_EXPORTS
#include "rapoo_core.h"
#include "device_manager.h"
#include "taskbar_bar.h"
#include "bm_log.h"
#include <windows.h>
#include <cstdio>
#include <shellapi.h>
#include <dbt.h>
#include <strsafe.h>
#include <vector>
#include <string>

extern "C" {
#include <hidsdi.h>
}

static const UINT WM_APP_TRAYMSG = WM_APP + 1;
static const UINT WM_APP_STATE_UPDATE = WM_APP + 2;

static const UINT_PTR TIMER_CORE_HEARTBEAT = 3001;
static const UINT_PTR TIMER_POST_RESTART_1 = 3002;
static const UINT_PTR TIMER_POST_RESTART_2 = 3003;
static const UINT_PTR TIMER_POST_RESTART_3 = 3004;

static HWND g_hCoreWnd = NULL;
static NOTIFYICONDATAW g_nid = {0};
static UINT g_uTaskbarRestartMsg = 0;
static HICON g_hAppIcon = NULL;
static HDEVNOTIFY g_hDevNotify = NULL;

static CoreStateChangeCallback g_pfnStateChange = NULL;
static CoreBarClickCallback g_pfnBarClick = NULL;
static CoreTrayRightClickCallback g_pfnTrayRightClick = NULL;

// 把一份完整设备状态写进日志（全量记录：型号/连接/电量/DPI/回报率等全部字段）
static void LogStateSnapshot(const char* where, const Device::State& st) {
    if (!BmLog::Enabled()) return;
    BmLog::Log(BmLog::Level::Info, "STATE",
        "%s | id=%ls model=%ls brand=%ls category=%ls conn=%ls connected=%d wired=%d charging=%d "
        "hasBattery=%d battery=%d hasDpi=%d dpiLevel=%d dpiX=%d dpiY=%d hasPolling=%d pollingHz=%d "
        "pinned=%d hasExtra=%d dpiStage=%d lodTenths=%d sleepSeconds=%d debounceMs=%d motionSync=%d "
        "angleEnabled=%d angleTuneValid=%d angleTune=%d",
        where ? where : "-",
        st.id, st.modelName, st.brandName, st.category, st.connType,
        (int)st.isConnected, (int)st.isWired, (int)st.isCharging,
        (int)st.hasBattery, (int)st.battery,
        (int)st.hasDpi, (int)st.dpiLevel, (int)st.dpiX, (int)st.dpiY,
        (int)st.hasPolling, (int)st.pollingHz, (int)st.isPinned, (int)st.hasExtraInfo,
        (int)st.dpiStage, (int)st.lodTenthsMm, (int)st.sleepSeconds, (int)st.debounceMs,
        (int)st.motionSync, (int)st.angleEnabled, (int)st.angleTuneValid, (int)st.angleTune);
}

static void CopyStateToExport(const Device::State& in, DeviceStateExport* out) {
    if (!out) return;
    memset(out, 0, sizeof(DeviceStateExport));
    StringCchCopyW(out->id, ARRAYSIZE(out->id), in.id);
    StringCchCopyW(out->modelName, ARRAYSIZE(out->modelName), in.modelName);
    StringCchCopyW(out->defaultModelName, ARRAYSIZE(out->defaultModelName), in.defaultModelName);
    StringCchCopyW(out->brandName, ARRAYSIZE(out->brandName), in.brandName);
    StringCchCopyW(out->category, ARRAYSIZE(out->category), in.category);
    StringCchCopyW(out->connType, ARRAYSIZE(out->connType), in.connType);
    out->isConnected = in.isConnected;
    out->isWired = in.isWired;
    out->isCharging = in.isCharging;
    out->hasBattery = in.hasBattery;
    out->battery = in.battery;
    out->hasDpi = in.hasDpi;
    out->dpiLevel = in.dpiLevel;
    out->dpiX = in.dpiX;
    out->dpiY = in.dpiY;
    out->hasPolling = in.hasPolling;
    out->pollingHz = in.pollingHz;
    out->isPinned = in.isPinned;
    out->hasExtraInfo = in.hasExtraInfo;
    out->dpiStage = in.dpiStage;
    out->lodTenthsMm = in.lodTenthsMm;
    out->sleepMinutes = in.sleepSeconds / 60;
    out->debounceMs = in.debounceMs;
    out->motionSync = in.motionSync;
    out->angleEnabled = in.angleEnabled;
    out->angleTuneValid = in.angleTuneValid;
    out->angleTune = in.angleTune;
}

static void UpdateTrayTooltipInternal(const Device::State& state) {
    if (!g_hCoreWnd) return;
    WCHAR tip[128] = {0};
    if (!state.isConnected && state.hasBattery && Device::IsF2TurboPlus(state.id)) {
        StringCchPrintfW(tip, ARRAYSIZE(tip), L"%ls · 鼠标离线\n最近电量 %d%%", state.modelName, state.battery);
    } else if (!state.isConnected) {
        StringCchPrintfW(tip, ARRAYSIZE(tip), L"Rapoo 外设电量监控\n状态: 设备未连接");
    } else {
        StringCchPrintfW(tip, ARRAYSIZE(tip), L"%s (%s)\n电量: %d%%%s",
            state.modelName[0] ? state.modelName : L"无线外设",
            state.connType[0] ? state.connType : L"连接",
            state.battery,
            state.isCharging ? L" ⚡充电中" : L"");
    }
    StringCchCopyW(g_nid.szTip, ARRAYSIZE(g_nid.szTip), tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void OnDeviceStateChanged(const Device::State& state, DWORD changeMask) {
    if (BmLog::Enabled()) {
        char what[64];
        ::snprintf(what, sizeof(what), "OnDeviceStateChanged mask=0x%08X", (unsigned)changeMask);
        LogStateSnapshot(what, state);
        if (!g_hCoreWnd) {
            BmLog::Log(BmLog::Level::Warn, "CORE", "状态回调触发时 g_hCoreWnd 为空，无法投递 UI 更新");
        }
    }
    if (g_hCoreWnd) {
        if (!PostMessageW(g_hCoreWnd, WM_APP_STATE_UPDATE, 0, 0)) {
            BMLOG_LASTERROR(BmLog::Level::Warn, "CORE", "PostMessageW(WM_APP_STATE_UPDATE)");
        }
    }
}

static void OnInternalBarClick() {
    if (g_pfnBarClick) {
        g_pfnBarClick();
    }
}

static void OnInternalBarRightClick(int x, int y) {
    if (g_pfnTrayRightClick) {
        g_pfnTrayRightClick(x, y);
    }
}

static LRESULT CALLBACK CoreWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_uTaskbarRestartMsg) {
        BMLOG_SECTION("CORE", "收到 TaskbarCreated：任务栏重建，重注册托盘图标并重建任务栏条");
        if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) {
            BMLOG_LASTERROR(BmLog::Level::Warn, "CORE", "Shell_NotifyIconW(NIM_ADD) 重注册");
        }
        Device::State st = Device::GetCurrentState();
        UpdateTrayTooltipInternal(st);
        TaskbarBar::Recreate();
        BMLOG_INFO("CORE", "TaskbarCreated 处理完成，已排程恢复定时器 (500/1500/3000ms)");
        SetTimer(hWnd, TIMER_POST_RESTART_1, 500, NULL);
        SetTimer(hWnd, TIMER_POST_RESTART_2, 1500, NULL);
        SetTimer(hWnd, TIMER_POST_RESTART_3, 3000, NULL);
        return 0;
    }

    switch (msg) {
        case WM_TIMER: {
            if (wParam == TIMER_CORE_HEARTBEAT) {
                BMLOG_TRACE("CORE", "心跳定时器：检查任务栏条是否仍然可见");
                TaskbarBar::CheckAndEnsureVisible();
                return 0;
            }
            if (wParam == TIMER_POST_RESTART_1 || wParam == TIMER_POST_RESTART_2 || wParam == TIMER_POST_RESTART_3) {
                KillTimer(hWnd, wParam);
                TaskbarBar::Invalidate();
                return 0;
            }
            return 0;
        }

        case WM_APP_TRAYMSG: {
            BMLOG_INFO("CORE", "托盘消息 lParam=0x%04X", (unsigned)lParam);
            if (lParam == WM_LBUTTONUP) {
                // 点击图标不再弹出电量面板 (Clicking tray icon doesn't pop up panel)
            } else if (lParam == WM_RBUTTONUP) {
                POINT pt;
                GetCursorPos(&pt);
                BMLOG_INFO("CORE", "托盘右键请求 x=%d y=%d 回调已注册=%d",
                    (int)pt.x, (int)pt.y, g_pfnTrayRightClick ? 1 : 0);
                if (g_pfnTrayRightClick) {
                    g_pfnTrayRightClick(pt.x, pt.y);
                }
            }
            return 0;
        }

        case WM_APP_STATE_UPDATE: {
            Device::State st = Device::GetCurrentState();
            LogStateSnapshot("WM_APP_STATE_UPDATE->刷新UI", st);
            UpdateTrayTooltipInternal(st);
            TaskbarBar::UpdateState(st);
            if (g_pfnStateChange) {
                BMLOG_DEBUG("CORE", "投递托管层状态回调 g_pfnStateChange");
                g_pfnStateChange();
            } else {
                BMLOG_DEBUG("CORE", "托管层状态回调未注册，跳过 UI 通知");
            }
            return 0;
        }

        case WM_DWMCOLORIZATIONCOLORCHANGED:
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED: {
            BMLOG_INFO("CORE", "外观变更消息 msg=0x%04X，重绘任务栏条", (unsigned)msg);
            TaskbarBar::Invalidate();
            return 0;
        }

        case WM_DEVICECHANGE: {
            if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE || wParam == DBT_DEVNODES_CHANGED) {
                BMLOG_INFO("CORE", "WM_DEVICECHANGE wParam=0x%04X（到达/移除/节点变化），触发重新扫描",
                    (unsigned)wParam);
                Device::NotifyDeviceChange();
            } else {
                BMLOG_TRACE("CORE", "WM_DEVICECHANGE 其他事件 wParam=0x%04X 忽略", (unsigned)wParam);
            }
            return 0;
        }

        case WM_DESTROY: {
            BMLOG_WARN("CORE", "核心消息窗口收到 WM_DESTROY，删除托盘图标");
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            return 0;
        }

        default:
            return DefWindowProcW(hWnd, msg, wParam, lParam);
    }
}

RAPOO_API bool RapooCore_Init() {
    BmLog::Init(L"rapoo-core");   // 全量日志：任何情况下先把日志系统拉起来
    BMLOG_SECTION("CORE", "RapooCore_Init 开始");
    if (g_hCoreWnd) {
        BMLOG_WARN("CORE", "RapooCore_Init 重复调用，直接返回 true");
        return true;
    }

    HINSTANCE hInst = GetModuleHandleW(NULL);
    BMLOG_INFO("CORE", "模块实例 hInst=%p", (void*)hInst);

    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(WNDCLASSEXW);
    wc.lpfnWndProc = CoreWndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"RapooCoreMsgWnd";
    if (!RegisterClassExW(&wc)) {
        DWORD clsErr = GetLastError();
        if (clsErr != ERROR_CLASS_ALREADY_EXISTS) {
            BMLOG_ERROR("CORE", "RegisterClassExW 失败 err=%lu", (unsigned long)clsErr);
        } else {
            BMLOG_DEBUG("CORE", "窗口类已存在，复用");
        }
    }

    g_hCoreWnd = CreateWindowExW(
        0, wc.lpszClassName, L"RapooCore",
        WS_POPUP, 0, 0, 0, 0,
        NULL, NULL, hInst, NULL
    );

    if (!g_hCoreWnd) {
        BMLOG_LASTERROR(BmLog::Level::Error, "CORE", "CreateWindowExW(RapooCoreMsgWnd)");
        return false;
    }
    BMLOG_INFO("CORE", "核心隐藏消息窗口创建成功 hWnd=%p", (void*)g_hCoreWnd);

    g_uTaskbarRestartMsg = RegisterWindowMessageW(L"TaskbarCreated");
    BMLOG_INFO("CORE", "TaskbarCreated 注册消息号=%u", (unsigned)g_uTaskbarRestartMsg);

    // Register PnP Device notifications
    DEV_BROADCAST_DEVICEINTERFACE_W dbFilter = {0};
    dbFilter.dbcc_size = sizeof(dbFilter);
    dbFilter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    HidD_GetHidGuid(&dbFilter.dbcc_classguid);
    g_hDevNotify = RegisterDeviceNotificationW(g_hCoreWnd, &dbFilter, DEVICE_NOTIFY_WINDOW_HANDLE | 0x00000004);
    if (!g_hDevNotify) {
        BMLOG_LASTERROR(BmLog::Level::Warn, "CORE", "RegisterDeviceNotificationW(HID 接口)");
    } else {
        BMLOG_INFO("CORE", "HID 设备变更通知注册成功");
    }

    // Initialize System Tray Icon
    int smIcon = GetSystemMetrics(SM_CXSMICON);
    if (smIcon <= 0) smIcon = 16;
    g_hAppIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, smIcon, smIcon, LR_DEFAULTCOLOR);
    if (!g_hAppIcon) {
        g_hAppIcon = (HICON)LoadImageW(NULL, L"res\\app.ico", IMAGE_ICON, smIcon, smIcon, LR_LOADFROMFILE);
    }
    if (!g_hAppIcon) {
        g_hAppIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
    }

    g_nid.cbSize = sizeof(NOTIFYICONDATAW);
    g_nid.hWnd = g_hCoreWnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAYMSG;
    g_nid.hIcon = g_hAppIcon;
    StringCchCopyW(g_nid.szTip, ARRAYSIZE(g_nid.szTip), L"Rapoo 外设电量监控");
    if (!Shell_NotifyIconW(NIM_ADD, &g_nid)) {
        BMLOG_LASTERROR(BmLog::Level::Warn, "CORE", "Shell_NotifyIconW(NIM_ADD)");
    } else {
        BMLOG_INFO("CORE", "托盘图标已添加 hIcon=%p 尺寸=%dpx", (void*)g_hAppIcon, smIcon);
    }

    // Set Taskbar Bar Click Callbacks
    TaskbarBar::SetClickCallbacks(OnInternalBarClick, OnInternalBarRightClick);

    // Start HID background device manager
    BMLOG_INFO("CORE", "启动 HID 设备管理线程");
    if (!Device::Start(g_hCoreWnd, OnDeviceStateChanged)) {
        BMLOG_ERROR("CORE", "Device::Start 失败：HID 工作线程未能创建");
    }

    // Initialize Taskbar resident bar
    BMLOG_INFO("CORE", "初始化任务栏常驻条");
    TaskbarBar::Init(hInst, g_hCoreWnd);

    // Start background core heartbeat watchdog (1s interval)
    SetTimer(g_hCoreWnd, TIMER_CORE_HEARTBEAT, 1000, NULL);

    BMLOG_INFO("CORE", "RapooCore_Init 完成");
    return true;
}

RAPOO_API void RapooCore_Cleanup() {
    BMLOG_SECTION("CORE", "RapooCore_Cleanup 开始（进程即将退出）");
    if (!g_hCoreWnd) {
        BMLOG_WARN("CORE", "Cleanup 时 g_hCoreWnd 已为空，可能重复调用");
    }
    if (g_hCoreWnd) {
        KillTimer(g_hCoreWnd, TIMER_CORE_HEARTBEAT);
    }
    if (g_hDevNotify) {
        UnregisterDeviceNotification(g_hDevNotify);
        g_hDevNotify = NULL;
    }
    BMLOG_INFO("CORE", "停止 HID 设备管理线程");
    Device::Stop();
    BMLOG_INFO("CORE", "清理任务栏常驻条");
    TaskbarBar::Cleanup();
    if (g_hCoreWnd) {
        BMLOG_INFO("CORE", "销毁核心消息窗口 hWnd=%p", (void*)g_hCoreWnd);
        DestroyWindow(g_hCoreWnd);
        g_hCoreWnd = NULL;
    }
    if (g_hAppIcon) {
        DestroyIcon(g_hAppIcon);
        g_hAppIcon = NULL;
    }
    BMLOG_INFO("CORE", "RapooCore_Cleanup 完成");
    BmLog::Shutdown(L"RapooCore_Cleanup");
}

RAPOO_API void RapooCore_SetCallbacks(
    CoreStateChangeCallback onStateChange,
    CoreBarClickCallback onBarClick,
    CoreTrayRightClickCallback onTrayRightClick
) {
    g_pfnStateChange = onStateChange;
    g_pfnBarClick = onBarClick;
    g_pfnTrayRightClick = onTrayRightClick;
    BMLOG_INFO("CORE", "托管层回调注册: stateChange=%p barClick=%p trayRightClick=%p",
        (void*)onStateChange, (void*)onBarClick, (void*)onTrayRightClick);
}

RAPOO_API int RapooCore_GetDeviceCount() {
    int count = (int)Device::GetAllDevices().size();
    BMLOG_TRACE("CORE", "RapooCore_GetDeviceCount -> %d", count);
    return count;
}

RAPOO_API bool RapooCore_GetDevice(int index, DeviceStateExport* outState) {
    return RapooCore_GetDeviceWithSleepSeconds(index, outState, nullptr);
}

RAPOO_API bool RapooCore_GetDeviceWithSleepSeconds(int index, DeviceStateExport* outState, int* sleepSeconds) {
    std::vector<Device::State> devs = Device::GetAllDevices();
    if (index < 0 || index >= (int)devs.size()) {
        BMLOG_WARN("CORE", "RapooCore_GetDevice 越界 index=%d 设备总数=%d", index, (int)devs.size());
        return false;
    }
    char what[64];
    ::snprintf(what, sizeof(what), "RapooCore_GetDevice[%d]", index);
    LogStateSnapshot(what, devs[index]);
    CopyStateToExport(devs[index], outState);
    if (sleepSeconds) *sleepSeconds = devs[index].sleepSeconds;
    return true;
}

RAPOO_API bool RapooCore_GetPrimaryDevice(DeviceStateExport* outState) {
    Device::State st = Device::GetCurrentState();
    LogStateSnapshot("RapooCore_GetPrimaryDevice", st);
    CopyStateToExport(st, outState);
    return true;
}

RAPOO_API bool RapooCore_IsZg4(const wchar_t* deviceId) {
    return Device::IsZg4(deviceId);
}

RAPOO_API int RapooCore_Zg4Exchange(const wchar_t* deviceId, int operation, int command,
    const uint8_t* parameters, int count, uint8_t* response, int capacity) {
    return Device::Zg4Exchange(deviceId, operation, command, parameters, count, response, capacity);
}

RAPOO_API bool RapooCore_IsF2TurboPlus(const wchar_t* deviceId) {
    return Device::IsF2TurboPlus(deviceId);
}

RAPOO_API int RapooCore_F2Exchange(const wchar_t* deviceId, int command, int address,
    uint8_t* data, int count) {
    return Device::F2Exchange(deviceId, command, address, data, count);
}

RAPOO_API void RapooCore_Refresh() {
    BMLOG_INFO("CORE", "托管层请求强制刷新设备状态");
    Device::ForceRefresh();
    Device::RefreshPollingRate();
}

RAPOO_API void RapooCore_SetPinned(const wchar_t* deviceId) {
    Device::SetPinnedDeviceId(deviceId);
}

RAPOO_API void RapooCore_SetCustomName(const wchar_t* deviceId, const wchar_t* customName) {
    Device::SetDeviceCustomName(deviceId, customName);
}

RAPOO_API bool RapooCore_GetBarRect(RECT* outRect) {
    return TaskbarBar::GetBarRect(outRect);
}

RAPOO_API void RapooCore_UpdateBar() {
    TaskbarBar::Invalidate();
}

RAPOO_API void RapooCore_SetBarEnabled(bool enabled) {
    TaskbarBar::SetEnabled(enabled);
}

RAPOO_API bool RapooCore_IsBarEnabled() {
    return TaskbarBar::IsEnabled();
}

RAPOO_API void RapooCore_SetBarPosition(int pos) {
    TaskbarBar::SetPosition(pos);
}

RAPOO_API int RapooCore_GetBarPosition() {
    return TaskbarBar::GetPosition();
}


RAPOO_API void RapooCore_SetBarDeviceCount(int count) {
    TaskbarBar::SetDeviceCount(count);
}

RAPOO_API int RapooCore_GetBarDeviceCount() {
    return TaskbarBar::GetDeviceCount();
}

RAPOO_API void RapooCore_SetBarOffsetY(int offset) {
    TaskbarBar::SetBarOffsetY(offset);
}

RAPOO_API int RapooCore_GetBarOffsetY() {
    return TaskbarBar::GetBarOffsetY();
}

RAPOO_API void RapooCore_SetBarSpacing(int spacing) {
    TaskbarBar::SetBarSpacing(spacing);
}

RAPOO_API int RapooCore_GetBarSpacing() {
    return TaskbarBar::GetBarSpacing();
}

RAPOO_API void RapooCore_SetBarShowIcon(bool show) {
    TaskbarBar::SetShowIcon(show);
}

RAPOO_API bool RapooCore_IsBarShowIcon() {
    return TaskbarBar::IsShowIcon();
}

RAPOO_API void RapooCore_SetBarShowPercent(bool show) {
    TaskbarBar::SetShowPercent(show);
}

RAPOO_API bool RapooCore_IsBarShowPercent() {
    return TaskbarBar::IsShowPercent();
}

RAPOO_API void RapooCore_SetBarIconSize(int size) {
    TaskbarBar::SetIconSize(size);
}

RAPOO_API int RapooCore_GetBarIconSize() {
    return TaskbarBar::GetIconSize();
}

RAPOO_API void RapooCore_SetBarIconOffsetY(int offset) {
    TaskbarBar::SetIconOffsetY(offset);
}

RAPOO_API int RapooCore_GetBarIconOffsetY() {
    return TaskbarBar::GetIconOffsetY();
}

RAPOO_API void RapooCore_SetBarFontSize(int size) {
    BMLOG_INFO("CORE", "设置任务栏条字号 size=%d", size);
    TaskbarBar::SetFontSize(size);
}

RAPOO_API int RapooCore_GetBarFontSize() {
    return TaskbarBar::GetFontSize();
}

RAPOO_API void RapooCore_SetBarIconColorMode(int mode) {
    TaskbarBar::SetIconColorMode(mode);
}

RAPOO_API int RapooCore_GetBarIconColorMode() {
    return TaskbarBar::GetIconColorMode();
}

RAPOO_API void RapooCore_SetBarColorMode(int mode) {
    TaskbarBar::SetBarColorMode(mode);
}

RAPOO_API int RapooCore_GetBarColorMode() {
    return TaskbarBar::GetBarColorMode();
}

RAPOO_API void RapooCore_UpdateTrayTooltip(const wchar_t* tip) {
    BMLOG_INFO_W("CORE", L"托管层直接刷新托盘提示: %ls", tip ? tip : L"(null)");
    if (!g_hCoreWnd || !tip) return;
    StringCchCopyW(g_nid.szTip, ARRAYSIZE(g_nid.szTip), tip);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
