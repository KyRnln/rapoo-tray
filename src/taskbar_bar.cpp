#include "taskbar_bar.h"
#include "bm_log.h"
#include "game_mode.h"
#include <windows.h>
#include <windowsx.h>
#include <gdiplus.h>
#include <dwrite_2.h>
#include <wrl/client.h>
#include <dwmapi.h>
#include <strsafe.h>
#include <commctrl.h>
#include <algorithm>
#include <vector>
#include <string>
#include <memory>
#include <map>
#include <tuple>
#include <cmath>

#pragma comment(lib, "gdiplus.lib")
#pragma comment(lib, "dwrite.lib")

namespace TaskbarBar {

static const WCHAR* REG_SUBKEY = L"Software\\rapoo-tray";
static const WCHAR* VAL_ENABLED = L"ShowTaskbarBar";
static const WCHAR* VAL_POSITION = L"TaskbarBarPosition";
static const WCHAR* VAL_DEVICE_COUNT = L"TaskbarBarDeviceCount";
static const WCHAR* VAL_BAR_OFFSET_Y = L"TaskbarBarOffsetY";
static const WCHAR* VAL_SHOW_ICON = L"TaskbarBarShowIcon";
static const WCHAR* VAL_SHOW_PERCENT = L"TaskbarBarShowPercent";
static const WCHAR* VAL_ICON_SIZE = L"TaskbarBarIconSize";
static const WCHAR* VAL_ICON_COLOR = L"TaskbarBarIconColor";
static const WCHAR* VAL_ICON_ALIGN = L"TaskbarBarIconAlign";
static const WCHAR* VAL_ICON_OFFSET_Y = L"TaskbarBarIconOffsetY";
static const WCHAR* VAL_BAR_SPACING = L"TaskbarIconTextGap";
static const WCHAR* VAL_BAR_COLOR = L"TaskbarBarColor";
static const WCHAR* VAL_FONT_SIZE = L"TaskbarBarFontSize";

static HWND g_hWnd = NULL;
static HWND g_hMainAppWnd = NULL;
static HINSTANCE g_hInst = NULL;
static ULONG_PTR g_gdiplusToken = 0;
static BarClickCallback s_barClickCallback = nullptr;
static BarRightClickCallback s_barRightClickCallback = nullptr;

static bool s_enabled = true;
static int s_position = POS_RIGHT; // 0 = left, 1 = center, 2 = right
static const int kMinBarDeviceCount = 1;
static const int kMaxBarDeviceCount = 5;
static const int kMinBarOffsetY = -16;
static const int kMaxBarOffsetY = 16;
static HWND s_tooltip = nullptr;
static int s_effectiveWidthDip = 64;
static int s_effectiveHeightDip = 32;
static int s_deviceCount = 1;      // Maximum devices shown together (1 ~ 5)
static constexpr int kDefaultBarOffsetY = 2;
static constexpr int kDefaultIconSize = 16;
static constexpr int kDefaultFontSize = 15;
static int s_barOffsetY = kDefaultBarOffsetY;
static int s_barSpacing = 4;
static bool s_showIcon = true;     // Show or hide device category icon (default true)
static bool s_showPercent = true;
static int s_iconSize = kDefaultIconSize;
static int s_iconOffsetY = 0;      // Base 96-DPI vertical offset for category icon (-8 ~ 8, default 0)
static int s_fontSize = kDefaultFontSize;
static int s_iconColorMode = ICON_COLOR_THEME; // 0 = Theme auto (default), 1 = Black, 2 = Accent
static int s_iconAlign = ICON_ALIGN_LEFT;      // 0 = Left (default), 1 = Right
static int s_barColorMode = BAR_COLOR_THEME;   // 0 = Theme auto (default), 1 = Black, 2 = Accent
static bool s_inGameMode = false;
static Device::State s_currentState = {};
static int s_lastDpi = 96;
static int s_lastPosX = -9999;
static int s_lastPosY = -9999;
static int s_lastPillW = 0;
static int s_lastPillH = 0;
static bool s_lastDark = true;

static inline int ScaleDpi(int val, int dpi) {
    return MulDiv(val, dpi, 96);
}

static UINT GetCurrentDpi(HWND hWnd) {
    HMODULE hUser = GetModuleHandleW(L"user32.dll");
    if (hUser) {
        typedef UINT (WINAPI *pfnGetDpiForWindow)(HWND);
        pfnGetDpiForWindow fnGetDpi = (pfnGetDpiForWindow)GetProcAddress(hUser, "GetDpiForWindow");
        if (fnGetDpi && hWnd) {
            UINT d = fnGetDpi(hWnd);
            if (d > 0) return d;
        }
    }
    return 96;
}

static bool IsSystemDarkTheme() {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD val = 1, size = sizeof(DWORD), type = 0;
        if (RegQueryValueExW(hKey, L"SystemUsesLightTheme", NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            return (val == 0);
        }
        if (RegQueryValueExW(hKey, L"AppsUseLightTheme", NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            return (val == 0);
        }
        RegCloseKey(hKey);
    }
    return true;
}

static COLORREF GetSystemAccentColor(bool isDark) {
    HKEY hKey;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Accent", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        BYTE palette[32] = {0};
        DWORD size = sizeof(palette), type = 0;
        if (RegQueryValueExW(hKey, L"AccentPalette", NULL, &type, palette, &size) == ERROR_SUCCESS && size >= 28) {
            RegCloseKey(hKey);
            int idx = isDark ? 2 : 3;
            return RGB(palette[idx * 4 + 0], palette[idx * 4 + 1], palette[idx * 4 + 2]);
        }
        RegCloseKey(hKey);
    }
    DWORD dColor = 0;
    BOOL bOpaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&dColor, &bOpaque))) {
        return RGB((dColor >> 16) & 0xFF, (dColor >> 8) & 0xFF, dColor & 0xFF);
    }
    return isDark ? RGB(96, 205, 255) : RGB(0, 120, 215);
}

// Theme / accent cache. Both values only change when the user switches the system theme or the
// accent color, and those changes already arrive as WM_SETTINGCHANGE / WM_THEMECHANGED /
// WM_DWMCOLORIZATIONCOLORCHANGED, so the registry is read once per change instead of on every
// repaint and every position check.
static bool s_themeCacheValid = false;
static bool s_cachedDark = true;
static COLORREF s_cachedAccent = 0;

static void InvalidateThemeCache() {
    s_themeCacheValid = false;
}

static bool GetCachedDarkTheme() {
    if (!s_themeCacheValid) {
        s_cachedDark = IsSystemDarkTheme();
        s_cachedAccent = GetSystemAccentColor(s_cachedDark);
        s_themeCacheValid = true;
    }
    return s_cachedDark;
}

static COLORREF GetCachedAccentColor() {
    GetCachedDarkTheme();
    return s_cachedAccent;
}

static bool LoadEnabledRegistry() {
    HKEY hKey;
    DWORD val = 1;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_ENABLED, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            return (val != 0);
        }
        RegCloseKey(hKey);
    }
    return true;
}

static void SaveEnabledRegistry(bool enabled) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = enabled ? 1 : 0;
        RegSetValueExW(hKey, VAL_ENABLED, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadPositionRegistry() {
    HKEY hKey;
    DWORD val = POS_RIGHT;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_POSITION, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val <= POS_RIGHT) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return POS_RIGHT;
}

static void SavePositionRegistry(int pos) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)pos;
        RegSetValueExW(hKey, VAL_POSITION, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadDeviceCountRegistry() {
    HKEY hKey;
    DWORD val = 1;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_DEVICE_COUNT, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val < (DWORD)kMinBarDeviceCount) val = kMinBarDeviceCount;
            if (val > (DWORD)kMaxBarDeviceCount) val = kMaxBarDeviceCount;
            return (int)val;
        }
        RegCloseKey(hKey);
    }
    return 1;
}

static void SaveDeviceCountRegistry(int count) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)count;
        RegSetValueExW(hKey, VAL_DEVICE_COUNT, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadBarOffsetYRegistry() {
    HKEY hKey;
    DWORD val = kDefaultBarOffsetY;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_BAR_OFFSET_Y, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            int iv = (int)val;
            if (iv < kMinBarOffsetY) iv = kMinBarOffsetY;
            if (iv > kMaxBarOffsetY) iv = kMaxBarOffsetY;
            return iv;
        }
        RegCloseKey(hKey);
    }
    return kDefaultBarOffsetY;
}

static void SaveBarOffsetYRegistry(int offset) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)offset;
        RegSetValueExW(hKey, VAL_BAR_OFFSET_Y, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static bool LoadDisplayFlag(const WCHAR* name) {
    HKEY hKey;
    DWORD val = 1;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, name, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            return type != REG_DWORD || size != sizeof(DWORD) || val != 0;
        }
        RegCloseKey(hKey);
    }
    return true;
}

static void SaveDisplayFlag(const WCHAR* name, bool show) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = show ? 1 : 0;
        RegSetValueExW(hKey, name, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadIconSizeRegistry() {
    HKEY hKey;
    DWORD val = kDefaultIconSize;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_ICON_SIZE, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val >= 12 && val <= 28) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return kDefaultIconSize;
}

static void SaveIconSizeRegistry(int size) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)size;
        RegSetValueExW(hKey, VAL_ICON_SIZE, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadIconColorRegistry() {
    HKEY hKey;
    DWORD val = ICON_COLOR_THEME; // Default: Follow theme
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_ICON_COLOR, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val <= 2) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return ICON_COLOR_THEME;
}

static void SaveIconColorRegistry(int mode) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)mode;
        RegSetValueExW(hKey, VAL_ICON_COLOR, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadIconAlignRegistry() {
    HKEY hKey;
    DWORD val = ICON_ALIGN_LEFT;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_ICON_ALIGN, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val <= 1) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return ICON_ALIGN_LEFT;
}

static void SaveIconAlignRegistry(int align) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)align;
        RegSetValueExW(hKey, VAL_ICON_ALIGN, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadIconOffsetYRegistry() {
    HKEY hKey;
    DWORD val = 0;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_ICON_OFFSET_Y, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            int iv = (int)val;
            if (iv >= -8 && iv <= 8) return iv;
        }
        RegCloseKey(hKey);
    }
    return 0;
}

static void SaveIconOffsetYRegistry(int offset) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)offset;
        RegSetValueExW(hKey, VAL_ICON_OFFSET_Y, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadBarSpacingRegistry() {
    HKEY hKey;
    DWORD val = 4;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_BAR_SPACING, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val <= 8) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return 4;
}

static void SaveBarSpacingRegistry(int spacing) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)spacing;
        RegSetValueExW(hKey, VAL_BAR_SPACING, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadBarColorRegistry() {
    HKEY hKey;
    DWORD val = BAR_COLOR_THEME; // Default: Follow theme
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_BAR_COLOR, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val <= 2) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return BAR_COLOR_THEME;
}

static void SaveBarColorRegistry(int mode) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)mode;
        RegSetValueExW(hKey, VAL_BAR_COLOR, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD));
        RegCloseKey(hKey);
    }
}

static int LoadFontSizeRegistry() {
    HKEY hKey;
    DWORD val = kDefaultFontSize;
    BMLOG_DEBUG("TASKBAR", "读取字号注册表 %ls", VAL_FONT_SIZE);
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
        DWORD type = 0, size = sizeof(DWORD);
        if (RegQueryValueExW(hKey, VAL_FONT_SIZE, NULL, &type, (LPBYTE)&val, &size) == ERROR_SUCCESS) {
            RegCloseKey(hKey);
            if (val >= 9 && val <= 16) return (int)val;
        }
        RegCloseKey(hKey);
    }
    return kDefaultFontSize;
}

static void SaveFontSizeRegistry(int size) {
    HKEY hKey;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_SUBKEY, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) == ERROR_SUCCESS) {
        DWORD val = (DWORD)size;
        if (!RegSetValueExW(hKey, VAL_FONT_SIZE, 0, REG_DWORD, (const BYTE*)&val, sizeof(DWORD))) {
            BMLOG_INFO("TASKBAR", "已保存字号到注册表 size=%d", size);
        } else {
            BMLOG_LASTERROR(BmLog::Level::Warn, "TASKBAR", "RegSetValueExW(TaskbarBarFontSize)");
        }
        RegCloseKey(hKey);
    } else {
        BMLOG_LASTERROR(BmLog::Level::Warn, "TASKBAR", "RegCreateKeyExW(保存字号)");
    }
}

using Microsoft::WRL::ComPtr;

struct GlyphMask {
    int width = 0;
    int height = 0;
    std::vector<BYTE> alpha;
};

static ComPtr<IDWriteFactory2> s_writeFactory;
static ComPtr<IDWriteFontFace> s_textFace, s_iconFace;
static std::map<std::tuple<bool, bool, std::wstring>, GlyphMask> s_masks;
static int s_maskTextSize = 0, s_maskIconSize = 0;

static bool LoadFace(IDWriteFontCollection* fonts, const WCHAR* name, ComPtr<IDWriteFontFace>& face) {
    UINT32 index = 0;
    BOOL found = FALSE;
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteFont> font;
    return SUCCEEDED(fonts->FindFamilyName(name, &index, &found)) && found &&
        SUCCEEDED(fonts->GetFontFamily(index, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, &font)) && SUCCEEDED(font->CreateFontFace(&face));
}

static bool InitDirectWrite() {
    ComPtr<IDWriteFontCollection> fonts;
    return SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2),
        reinterpret_cast<IUnknown**>(s_writeFactory.ReleaseAndGetAddressOf()))) &&
        SUCCEEDED(s_writeFactory->GetSystemFontCollection(&fonts)) &&
        (LoadFace(fonts.Get(), L"Segoe UI Variable Text", s_textFace) || LoadFace(fonts.Get(), L"Segoe UI", s_textFace)) &&
        (LoadFace(fonts.Get(), L"Segoe Fluent Icons", s_iconFace) || LoadFace(fonts.Get(), L"Segoe MDL2 Assets", s_iconFace));
}

static bool RasterizeLabel(const std::wstring& label, bool icon, GlyphMask& mask) {
    auto face = icon ? s_iconFace.Get() : s_textFace.Get();
    if (!face || label.empty() || label.size() > 4) return false;
    UINT32 codes[4] = {};
    UINT16 glyphs[4] = {};
    std::copy(label.begin(), label.end(), codes);
    const UINT32 count = (UINT32)label.size();
    if (FAILED(face->GetGlyphIndices(codes, count, glyphs)) ||
        std::find(glyphs, glyphs + count, 0) != glyphs + count) return false;
    DWRITE_GLYPH_RUN run = {};
    run.fontFace = face;
    run.fontEmSize = (float)(icon ? s_maskIconSize : s_maskTextSize);
    run.glyphCount = count;
    run.glyphIndices = glyphs;
    ComPtr<IDWriteGlyphRunAnalysis> analysis;
    if (FAILED(s_writeFactory->CreateGlyphRunAnalysis(&run, nullptr, DWRITE_RENDERING_MODE_NATURAL,
        DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_ENABLED, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
        0, 0, &analysis))) return false;
    RECT bounds = {};
    auto texture = DWRITE_TEXTURE_ALIASED_1x1;
    if (FAILED(analysis->GetAlphaTextureBounds(texture, &bounds)) || IsRectEmpty(&bounds)) {
        texture = DWRITE_TEXTURE_CLEARTYPE_3x1;
        if (FAILED(analysis->GetAlphaTextureBounds(texture, &bounds)) || IsRectEmpty(&bounds)) return false;
    }
    mask.width = bounds.right - bounds.left;
    mask.height = bounds.bottom - bounds.top;
    const int channels = texture == DWRITE_TEXTURE_ALIASED_1x1 ? 1 : 3;
    const int area = mask.width * mask.height;
    mask.alpha.resize(area * channels);
    if (FAILED(analysis->CreateAlphaTexture(texture, &bounds, mask.alpha.data(), (UINT32)mask.alpha.size()))) return false;
    if (channels == 3) {
        for (int pixel = 0; pixel < area; ++pixel) mask.alpha[pixel] = mask.alpha[pixel * 3 + 1];
        mask.alpha.resize(area);
    }
    return true;
}

static void ApplyDarkCoverage(GlyphMask& mask) {
    constexpr float coverageExponent = 0.8f;
    for (BYTE& coverage : mask.alpha) {
        if (coverage == 0 || coverage == 255) continue;
        coverage = static_cast<BYTE>(std::lround(255.f * std::pow(coverage / 255.f, coverageExponent)));
    }
}

static const GlyphMask* GetMask(const WCHAR* label, bool icon, bool dark) {
    auto [entry, inserted] = s_masks.try_emplace(std::make_tuple(icon, dark, std::wstring(label)));
    auto& mask = entry->second;
    if (inserted) {
        if (!RasterizeLabel(std::get<2>(entry->first), icon, mask)) {
            mask = {};
            BMLOG_WARN("TASKBAR", "DirectWrite 字形不可用，使用 GDI+ 回退");
        } else {
            if (dark) ApplyDarkCoverage(mask);
            BMLOG_DEBUG("TASKBAR", "DirectWrite 缓存字形 icon=%d dark=%d 尺寸=%dx%d 条目=%zu", (int)icon, (int)dark, mask.width, mask.height, s_masks.size());
        }
    }
    return mask.alpha.empty() ? nullptr : &mask;
}

static Gdiplus::Font* CreateFluentIconFont(float sizePx) {
    Gdiplus::Font* f = new Gdiplus::Font(L"Segoe Fluent Icons", sizePx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    if (f->GetLastStatus() == Gdiplus::Ok) return f;
    delete f;
    f = new Gdiplus::Font(L"Segoe MDL2 Assets", sizePx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    if (f->GetLastStatus() == Gdiplus::Ok) return f;
    delete f;
    return new Gdiplus::Font(L"Microsoft YaHei UI", sizePx, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
}

static Gdiplus::Font* CreateTextFont(float sizePx, Gdiplus::FontStyle style) {
    Gdiplus::Font* f = new Gdiplus::Font(L"Segoe UI Variable Text", sizePx, style, Gdiplus::UnitPixel);
    if (f->GetLastStatus() == Gdiplus::Ok) {
        BMLOG_DEBUG("TASKBAR", "创建文字字体 字体族=Segoe UI Variable Text 尺寸=%.2fpx 样式=%d",
            sizePx, (int)style);
        return f;
    }
    delete f;
    f = new Gdiplus::Font(L"Segoe UI", sizePx, style, Gdiplus::UnitPixel);
    if (f->GetLastStatus() == Gdiplus::Ok) {
        BMLOG_WARN("TASKBAR", "字体族回退到 Segoe UI（Variable Text 不可用）尺寸=%.2fpx 样式=%d",
            sizePx, (int)style);
        return f;
    }
    delete f;
    BMLOG_WARN("TASKBAR", "字体族回退到 Microsoft YaHei UI 尺寸=%.2fpx 样式=%d", sizePx, (int)style);
    return new Gdiplus::Font(L"Microsoft YaHei UI", sizePx, style, Gdiplus::UnitPixel);
}

// Font cache. Building a Gdiplus::Font costs a font-family lookup, and every repaint needs the
// same few sizes, so fonts are created once per (kind, size, style) and reused. The cache owns
// them and Cleanup() releases it before GdiplusShutdown.
static std::map<std::tuple<int, int, int>, std::unique_ptr<Gdiplus::Font>> s_fontCache;

static Gdiplus::Font* GetIconFont(float sizePx) {
    auto key = std::make_tuple(0, (int)lroundf(sizePx * 10.0f), 0);
    auto it = s_fontCache.find(key);
    if (it != s_fontCache.end()) return it->second.get();
    return s_fontCache.emplace(key, std::unique_ptr<Gdiplus::Font>(CreateFluentIconFont(sizePx))).first->second.get();
}

static Gdiplus::Font* GetTextFont(float sizePx, Gdiplus::FontStyle style) {
    auto key = std::make_tuple(1, (int)lroundf(sizePx * 10.0f), (int)style);
    auto it = s_fontCache.find(key);
    if (it != s_fontCache.end()) {
        BMLOG_TRACE("TASKBAR", "字体缓存命中 尺寸=%.2fpx 样式=%d 缓存条目=%zu",
            sizePx, (int)style, s_fontCache.size());
        return it->second.get();
    }
    BMLOG_DEBUG("TASKBAR", "字体缓存未命中，新建 尺寸=%.2fpx 样式=%d", sizePx, (int)style);
    return s_fontCache.emplace(key, std::unique_ptr<Gdiplus::Font>(CreateTextFont(sizePx, style))).first->second.get();
}

// Detect full-screen D3D games or borderless full-screen games, avoiding false positives on shell overlays/task switching
static bool IsFullscreenGameActive() {
    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", NULL);

    // 1. Check Windows Shell User Notification State for full-screen 3D games
    HMODULE hShell = GetModuleHandleW(L"shell32.dll");
    if (!hShell) hShell = LoadLibraryW(L"shell32.dll");
    if (hShell) {
        typedef enum {
            _QUNS_NOT_PRESENT = 1,
            _QUNS_BUSY = 2,
            _QUNS_RUNNING_D3D_FULL_SCREEN = 3,
            _QUNS_PRESENTATION_MODE = 4,
            _QUNS_ACCEPTS_NOTIFICATIONS = 5,
            _QUNS_QUIET_HOURS = 6,
            _QUNS_APP = 7
        } _QUNS;
        typedef HRESULT (WINAPI *pfnSHQueryUserNotificationState)(_QUNS*);
        auto pfn = (pfnSHQueryUserNotificationState)GetProcAddress(hShell, "SHQueryUserNotificationState");
        if (pfn) {
            _QUNS quns = _QUNS_NOT_PRESENT;
            if (SUCCEEDED(pfn(&quns))) {
                if (quns == _QUNS_RUNNING_D3D_FULL_SCREEN) {
                    return true;
                }
            }
        }
    }

    // 2. Fallback: Borderless fullscreen detection
    HWND hFore = GetForegroundWindow();
    if (!hFore || hFore == GetDesktopWindow() || hFore == GetShellWindow() || hFore == g_hWnd || hFore == hTaskbar) {
        return false;
    }

    // Filter out known Windows Shell windows, Start Menu, Alt-Tab switcher, Task View, etc.
    WCHAR className[128] = {0};
    GetClassNameW(hFore, className, ARRAYSIZE(className));
    if (_wcsicmp(className, L"Progman") == 0 ||
        _wcsicmp(className, L"WorkerW") == 0 ||
        _wcsicmp(className, L"Shell_TrayWnd") == 0 ||
        _wcsicmp(className, L"Shell_SecondaryTrayWnd") == 0 ||
        _wcsicmp(className, L"XamlExplorerHostIslandWindow") == 0 ||
        _wcsicmp(className, L"MultitaskingViewFrame") == 0 ||
        _wcsicmp(className, L"Windows.UI.Core.CoreWindow") == 0 ||
        _wcsicmp(className, L"ForegroundStaging") == 0 ||
        _wcsicmp(className, L"TopLevelWindowForOverflowXamlIsland") == 0) {
        return false;
    }

    // Check process name of foreground window: ignore Windows Shell processes
    DWORD pid = 0;
    GetWindowThreadProcessId(hFore, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) {
        return false;
    }

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProc) {
        WCHAR procPath[MAX_PATH] = {0};
        DWORD sz = MAX_PATH;
        if (QueryFullProcessImageNameW(hProc, 0, procPath, &sz)) {
            const WCHAR* pSlash = wcsrchr(procPath, L'\\');
            const WCHAR* exe = pSlash ? (pSlash + 1) : procPath;
            if (_wcsicmp(exe, L"explorer.exe") == 0 ||
                _wcsicmp(exe, L"SearchHost.exe") == 0 ||
                _wcsicmp(exe, L"SearchApp.exe") == 0 ||
                _wcsicmp(exe, L"ShellExperienceHost.exe") == 0 ||
                _wcsicmp(exe, L"StartMenuExperienceHost.exe") == 0 ||
                _wcsicmp(exe, L"LockApp.exe") == 0 ||
                _wcsicmp(exe, L"LogonUI.exe") == 0 ||
                _wcsicmp(exe, L"Taskmgr.exe") == 0) {
                CloseHandle(hProc);
                return false;
            }
        }
        CloseHandle(hProc);
    }

    RECT rcApp = {0};
    if (GetWindowRect(hFore, &rcApp)) {
        HMONITOR hMon = MonitorFromWindow(hFore, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO mi = { sizeof(mi) };
        if (GetMonitorInfoW(hMon, &mi)) {
            if (rcApp.left <= mi.rcMonitor.left &&
                rcApp.top <= mi.rcMonitor.top &&
                rcApp.right >= mi.rcMonitor.right &&
                rcApp.bottom >= mi.rcMonitor.bottom) {
                // If the taskbar itself is still showing on screen, the bar is part of the taskbar and should NOT hide!
                if (hTaskbar && IsWindow(hTaskbar) && IsWindowVisible(hTaskbar)) {
                    RECT rcTb = {0};
                    GetWindowRect(hTaskbar, &rcTb);
                    if ((rcTb.right - rcTb.left) > 0 && (rcTb.bottom - rcTb.top) > 0) {
                        // If taskbar is not completely covered by the foreground window, don't hide
                        if (rcApp.left > rcTb.left || rcApp.top > rcTb.top || rcApp.right < rcTb.right || rcApp.bottom < rcTb.bottom) {
                            return false;
                        }
                    }
                }
                return true;
            }
        }
    }
    return false;
}

static bool CalculateTaskbarPosition(int pillW, int pillH, int dpi, int* outX, int* outY) {
    auto S = [dpi](int v) { return ScaleDpi(v, dpi); };

    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hTaskbar || !IsWindow(hTaskbar)) {
        return false;
    }

    RECT rcTaskbar = {0};
    RECT rcTray = {0};
    RECT rcStart = {0};
    RECT rcTasks = {0};

    GetWindowRect(hTaskbar, &rcTaskbar);

    HWND hTray = FindWindowExW(hTaskbar, NULL, L"TrayNotifyWnd", NULL);
    if (hTray && IsWindow(hTray)) {
        GetWindowRect(hTray, &rcTray);
    }

    HWND hStart = FindWindowExW(hTaskbar, NULL, L"Start", NULL);
    if (hStart && IsWindow(hStart)) {
        GetWindowRect(hStart, &rcStart);
    }

    HWND hRebar = FindWindowExW(hTaskbar, NULL, L"ReBarWindow32", NULL);
    if (hRebar && IsWindow(hRebar)) {
        GetWindowRect(hRebar, &rcTasks);
    } else {
        HWND hTaskSw = FindWindowExW(hTaskbar, NULL, L"MSTaskSwWClass", NULL);
        if (hTaskSw && IsWindow(hTaskSw)) {
            GetWindowRect(hTaskSw, &rcTasks);
        }
    }

    if (rcTaskbar.right <= rcTaskbar.left || rcTaskbar.bottom <= rcTaskbar.top) {
        APPBARDATA abd = { sizeof(APPBARDATA) };
        abd.hWnd = hTaskbar;
        if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd)) {
            rcTaskbar = abd.rc;
        }
    }

    if (rcTaskbar.right <= rcTaskbar.left || rcTaskbar.bottom <= rcTaskbar.top) {
        return false;
    }

    int taskbarW = rcTaskbar.right - rcTaskbar.left;
    int taskbarH = rcTaskbar.bottom - rcTaskbar.top;
    bool isHorizontal = (taskbarW >= taskbarH);

    int posX = 0, posY = 0;

    if (isHorizontal) {
        if (pillH <= taskbarH) {
            posY = rcTaskbar.top + (taskbarH - pillH) / 2;
        } else {
            posY = rcTaskbar.bottom - pillH - S(6);
        }

        // Detect running apps / Start button cluster in the center or left
        int clusterLeft = rcTaskbar.right;
        int clusterRight = rcTaskbar.left;
        bool hasCluster = false;

        if (rcStart.right > rcStart.left) {
            clusterLeft = std::min(clusterLeft, (int)rcStart.left);
            clusterRight = std::max(clusterRight, (int)rcStart.right);
            hasCluster = true;
        }
        if (rcTasks.right > rcTasks.left) {
            clusterLeft = std::min(clusterLeft, (int)rcTasks.left);
            clusterRight = std::max(clusterRight, (int)rcTasks.right);
            hasCluster = true;
        }

        int trayLeft = rcTaskbar.right - S(160);
        if (rcTray.right > rcTray.left && rcTray.left > rcTaskbar.left && rcTray.left < rcTaskbar.right) {
            trayLeft = rcTray.left;
        }

        int leftBoundary = rcTaskbar.left + S(12);
        int rightBoundary = trayLeft - S(6);

        if (s_position == POS_LEFT) {
            // 1. 靠左侧 (Left)
            // In Windows 11 centered icons, the area from leftBoundary to clusterLeft is completely open.
            // If icons are left-aligned (cluster starts near left edge), place immediately after task icons.
            if (hasCluster && clusterLeft < rcTaskbar.left + S(80)) {
                // Left-aligned task icons: place right after the task buttons
                posX = clusterRight + S(8);
            } else {
                // Centered task icons: place on the far left, completely avoiding the center icons
                posX = leftBoundary;
                // Never overlap with the center task cluster
                if (hasCluster && posX + pillW > clusterLeft - S(8)) {
                    posX = clusterLeft - pillW - S(8);
                }
            }
            if (posX < leftBoundary) posX = leftBoundary;
        } else if (s_position == POS_CENTER) {
            // 2. 居中 (Center)
            // If task icons are centered, the screen center is occupied by Start and app icons.
            // In this case, center within the left open region, or within the right open region.
            if (hasCluster && clusterLeft > rcTaskbar.left + S(200)) {
                int leftFreeW = (clusterLeft - S(8)) - leftBoundary;
                if (leftFreeW >= pillW) {
                    posX = leftBoundary + (leftFreeW - pillW) / 2;
                } else {
                    int rightFreeW = rightBoundary - (clusterRight + S(8));
                    posX = clusterRight + S(8) + std::max(0, (rightFreeW - pillW) / 2);
                }
            } else {
                // Left-aligned task icons: dead center of the taskbar is wide open!
                int deadCenter = rcTaskbar.left + (taskbarW - pillW) / 2;
                if (hasCluster && deadCenter < clusterRight + S(8)) {
                    deadCenter = clusterRight + S(8);
                }
                if (deadCenter + pillW > rightBoundary) {
                    deadCenter = rightBoundary - pillW;
                }
                posX = deadCenter;
            }
        } else {
            // 3. 靠右侧 (Right) - Default
            posX = rightBoundary - pillW;
            // Never overlap with center task cluster on the left of it
            if (hasCluster && posX < clusterRight + S(8)) {
                posX = clusterRight + S(8);
            }
        }

        if (posX + pillW > rcTaskbar.right - S(6)) {
            posX = rcTaskbar.right - pillW - S(6);
        }
        if (posX < rcTaskbar.left + S(6)) {
            posX = rcTaskbar.left + S(6);
        }
    } else {
        // Vertical taskbar
        posX = rcTaskbar.left + (taskbarW - pillW) / 2;
        if (s_position == POS_LEFT) {
            posY = rcTaskbar.top + S(8);
        } else if (s_position == POS_CENTER) {
            posY = rcTaskbar.top + (taskbarH - pillH) / 2;
        } else {
            int trayTop = rcTray.top;
            if (trayTop <= rcTaskbar.top || trayTop >= rcTaskbar.bottom) {
                trayTop = rcTaskbar.bottom - S(160);
            }
            posY = trayTop - pillH - S(4);
            if (posY < rcTaskbar.top + S(8)) posY = rcTaskbar.top + S(8);
        }
    }

    // Visual alignment baseline: 2 DIP down. User offset then applies on top (positive = up).
    posY += S(2);
    posY -= S(s_barOffsetY);

    *outX = posX;
    *outY = posY;
    return true;
}


static std::vector<Device::State> GetBarDisplayDevices() {
    std::vector<Device::State> result;
    std::vector<Device::State> all = Device::GetAllDevices();
    for (const auto& dev : all) {
        if (!dev.hasBattery) continue;
        result.push_back(dev);
        if ((int)result.size() >= s_deviceCount) break;
    }
    // Keep the old placeholder behavior when no battery-capable device exists.
    if (result.empty()) result.push_back(s_currentState);
    return result;
}

static void UpdateDeviceTip(int index, RECT cell, const Device::State& device) {
    if (!s_tooltip) return;
    TOOLINFOW tool = { sizeof(tool) };
    tool.hwnd = g_hWnd;
    tool.uId = index + 1;
    tool.rect = cell;
    SendMessageW(s_tooltip, TTM_NEWTOOLRECTW, 0, (LPARAM)&tool);
    if (IsRectEmpty(&cell)) return;
    WCHAR label[96];
    StringCchCopyW(label, ARRAYSIZE(label), device.modelName[0] ? device.modelName : L"无线设备");
    if (!device.isConnected && device.hasBattery && Device::IsF2TurboPlus(device.id)) {
        WCHAR cached[32];
        StringCchPrintfW(cached, ARRAYSIZE(cached), L" · 鼠标离线，最近电量 %d%%", device.battery);
        StringCchCatW(label, ARRAYSIZE(label), cached);
    } else if (!device.isConnected) StringCchCatW(label, ARRAYSIZE(label), L" · 未连接");
    else if (device.hasBattery) {
        WCHAR value[24];
        StringCchPrintfW(value, ARRAYSIZE(value), L" · %d%%", (int)device.battery);
        StringCchCatW(label, ARRAYSIZE(label), value);
    }
    tool.lpszText = label;
    SendMessageW(s_tooltip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
}

static void RepaintBar() {
    if (!g_hWnd || !IsWindow(g_hWnd) || !s_enabled) {
        BMLOG_TRACE("TASKBAR", "RepaintBar 跳过 hWnd=%p isWindow=%d enabled=%d",
            (void*)g_hWnd, (g_hWnd && IsWindow(g_hWnd)) ? 1 : 0, s_enabled ? 1 : 0);
        return;
    }

    BMLOG_TRACE("TASKBAR", "RepaintBar 开始 设备=%ls 电量=%d 连接=%d 充电=%d",
        s_currentState.modelName, (int)s_currentState.battery,
        (int)s_currentState.isConnected, (int)s_currentState.isCharging);

    if (s_inGameMode) {
        BMLOG_TRACE("TASKBAR", "RepaintBar 跳过：全屏游戏模式中");
        ShowWindow(g_hWnd, SW_HIDE);
        return;
    }

    int dpi = GetCurrentDpi(g_hWnd);
    s_lastDpi = dpi;
    auto S = [dpi](int v) { return ScaleDpi(v, dpi); };

    std::vector<Device::State> displayDevices = GetBarDisplayDevices();
    if (displayDevices.empty()) displayDevices.push_back(s_currentState);
    const int displayCount = (int)displayDevices.size();
    const bool hasCharging = std::any_of(displayDevices.begin(), displayDevices.end(), [](const auto& device) {
        return device.isConnected && device.isCharging;
    });
    const int boltWidthDip = (s_fontSize * 9 + 6) / 13;
    const int itemWidth = 10 + (s_showIcon ? s_iconSize : 0) + (s_showPercent ? 3 * s_fontSize : 0)
        + (s_showIcon && s_showPercent ? s_barSpacing : 0) + (hasCharging ? boltWidthDip + s_barSpacing : 0);
    const int rowHeight = std::max(s_fontSize * 3 / 2, s_showIcon ? s_iconSize + 2 * std::abs(s_iconOffsetY) : 0) + 2;
    s_effectiveWidthDip = itemWidth * displayCount;
    s_effectiveHeightDip = std::max(32, rowHeight);
    int pillW = ScaleDpi(s_effectiveWidthDip, dpi);
    int pillH = S(s_effectiveHeightDip);

    int posX = 0, posY = 0;
    if (!CalculateTaskbarPosition(pillW, pillH, dpi, &posX, &posY)) {
        BMLOG_WARN("TASKBAR", "CalculateTaskbarPosition 失败 dpi=%d 尺寸=%dx%d，本帧放弃绘制",
            dpi, pillW, pillH);
        s_lastPosX = -9999;
        s_lastPosY = -9999;
        return;
    }
    BMLOG_TRACE("TASKBAR", "绘制几何 dpi=%d 位置=(%d,%d) 尺寸=%dx%d 设备数=%d 基础宽度=%d 字号设置=%d",
        dpi, posX, posY, pillW, pillH, displayCount, itemWidth, s_fontSize);

    HDC hdcScreen = GetDC(NULL);
    HDC memDC = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {0};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = pillW;
    bmi.bmiHeader.biHeight = -pillH; // Top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pvBits = NULL;
    HBITMAP hbm = CreateDIBSection(memDC, &bmi, DIB_RGB_COLORS, &pvBits, NULL, 0);
    if (!hbm || !pvBits) {
        BMLOG_LASTERROR(BmLog::Level::Error, "TASKBAR", "CreateDIBSection(任务栏条离屏位图)");
        DeleteDC(memDC);
        ReleaseDC(NULL, hdcScreen);
        return;
    }

    HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, hbm);

    bool isDark = GetCachedDarkTheme();
    COLORREF accentCr = GetCachedAccentColor();
    BYTE aR = GetRValue(accentCr), aG = GetGValue(accentCr), aB = GetBValue(accentCr);

    {
        Gdiplus::Graphics g(memDC);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeDefault);
        g.Clear(Gdiplus::Color(1, 0, 0, 0));
        const auto theme = isDark ? Gdiplus::Color(255, 255, 255, 255) : Gdiplus::Color(255, 28, 33, 40);
        auto foreground = [&](int mode) {
            if (mode == BAR_COLOR_BLACK) return Gdiplus::Color(255, 0, 0, 0);
            return mode == BAR_COLOR_ACCENT ? Gdiplus::Color(255, aR, aG, aB) : theme;
        };
        Gdiplus::StringFormat center(Gdiplus::StringFormat::GenericTypographic());
        center.SetAlignment(Gdiplus::StringAlignmentCenter);
        center.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        if (s_maskTextSize != S(s_fontSize) || s_maskIconSize != S(s_iconSize)) {
            s_masks.clear();
            s_maskTextSize = S(s_fontSize);
            s_maskIconSize = S(s_iconSize);
        }
        auto drawCentered = [&](const WCHAR* label, const GlyphMask* mask, bool icon,
                                float centerX, float centerY, Gdiplus::Color color) {
            if (!mask) {
                auto font = icon ? GetIconFont((float)s_maskIconSize)
                                 : GetTextFont((float)s_maskTextSize, Gdiplus::FontStyleRegular);
                Gdiplus::SolidBrush brush(color);
                g.DrawString(label, -1, font, Gdiplus::PointF(std::round(centerX), std::round(centerY)), &center, &brush);
                return;
            }
            const int originX = (int)std::round(centerX - mask->width / 2.f);
            const int originY = (int)std::round(centerY - mask->height / 2.f);
            g.Flush(Gdiplus::FlushIntentionSync);
            for (int row = std::max(0, -originY); row < std::min(mask->height, pillH - originY); ++row) {
                auto dest = static_cast<UINT32*>(pvBits) + (originY + row) * pillW;
                for (int col = std::max(0, -originX); col < std::min(mask->width, pillW - originX); ++col) {
                    const UINT32 alpha = (mask->alpha[row * mask->width + col] * color.GetA() + 127) / 255;
                    if (!alpha) continue;
                    auto premultiply = [alpha](BYTE channel) { return (channel * alpha + 127) / 255; };
                    dest[originX + col] = (alpha << 24) | (premultiply(color.GetR()) << 16) |
                        (premultiply(color.GetG()) << 8) | premultiply(color.GetB());
                }
            }
        };
        for (int index = displayCount; index < kMaxBarDeviceCount; ++index) {
            UpdateDeviceTip(index, RECT{}, s_currentState);
        }
        for (int index = 0; index < displayCount; ++index) {
            const auto& device = displayDevices[index];
            RECT cell{pillW * index / displayCount, 0, pillW * (index + 1) / displayCount, pillH};
            UpdateDeviceTip(index, cell, device);
            const bool charging = device.isConnected && device.isCharging;
            // Keep the last reading dimmed while the F2 sleeps on its receiver.
            const bool known = device.hasBattery && (device.isConnected || Device::IsF2TurboPlus(device.id));
            const int battery = std::clamp<int>(device.battery, 0, 100);
            auto valueColor = foreground(s_barColorMode);
            auto iconColor = foreground(s_iconColorMode);
            if (!device.isConnected) {
                valueColor = iconColor = Gdiplus::Color(150, theme.GetR(), theme.GetG(), theme.GetB());
            } else if (charging) {
                valueColor = isDark ? Gdiplus::Color(255, 74, 222, 128) : Gdiplus::Color(255, 16, 124, 65);
            } else if (known && battery <= 10) {
                valueColor = isDark ? Gdiplus::Color(255, 255, 112, 112) : Gdiplus::Color(255, 196, 43, 28);
            } else if (known && battery <= 20) {
                valueColor = isDark ? Gdiplus::Color(255, 255, 184, 77) : Gdiplus::Color(255, 166, 79, 0);
            }
            WCHAR glyph[] = L"\uE962";
            if (!wcscmp(device.category, L"keyboard")) glyph[0] = 0xE92C;
            else if (!wcscmp(device.category, L"headset")) glyph[0] = 0xE95B;
            else if (!wcscmp(device.category, L"gamepad")) glyph[0] = 0xE7FC;
            WCHAR percent[8] = L"—";
            if (known) StringCchPrintfW(percent, ARRAYSIZE(percent), L"%d%%", battery);
            const auto textMask = s_showPercent ? GetMask(percent, false, isDark) : nullptr;
            const auto iconMask = s_showIcon ? GetMask(glyph, true, isDark) : nullptr;
            const float textWidth = textMask ? textMask->width : (s_showPercent ? S(3 * s_fontSize) : 0);
            const int iconWidth = s_showIcon ? S(s_iconSize) : 0;
            const int iconGap = s_showIcon && (s_showPercent || charging) ? S(s_barSpacing) : 0;
            const int boltGap = charging && s_showPercent ? S(s_barSpacing) : 0;
            const int boltWidth = charging ? S(boltWidthDip) : 0;
            const float valueWidth = textWidth + boltGap + boltWidth;
            const float left = (cell.left + cell.right - iconWidth - iconGap - valueWidth) / 2.f;
            const float mid = (cell.top + cell.bottom) / 2.f;
            const bool right = s_iconAlign == ICON_ALIGN_RIGHT;
            const float textLeft = right ? left : left + iconWidth + iconGap;
            Gdiplus::SolidBrush valueBrush(valueColor);
            if (s_showIcon) {
                if (!s_showPercent && (charging || (known && battery <= 20))) iconColor = valueColor;
                const float iconLeft = right ? left + valueWidth + iconGap : left;
                drawCentered(glyph, iconMask, true, iconLeft + iconWidth / 2.f, mid + S(s_iconOffsetY), iconColor);
            }
            if (s_showPercent) {
                drawCentered(percent, textMask, false, textLeft + textWidth / 2, mid, valueColor);
            }
            if (charging) {
                const float boltLeft = std::round(textLeft + textWidth + boltGap);
                const float height = (float)S(s_fontSize);
                auto point = [&](float horizontal, float verticalOffset) {
                    return Gdiplus::PointF(boltLeft + horizontal * boltWidth / 9.f,
                        mid + (verticalOffset - 6.5f) * height / 13.f);
                };
                Gdiplus::PointF bolt[] = {point(6, 0), point(0, 7.5f), point(4, 7.5f),
                    point(3, 13), point(9, 5.5f), point(5, 5.5f)};
                g.FillPolygon(&valueBrush, bolt, ARRAYSIZE(bolt));
            }
        }
    }

    POINT ptSrc = { 0, 0 };
    SIZE sizeWnd = { pillW, pillH };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    POINT ptDst = { posX, posY };

    if (!UpdateLayeredWindow(g_hWnd, hdcScreen, &ptDst, &sizeWnd, memDC, &ptSrc, 0, &bf, ULW_ALPHA)) {
        BMLOG_LASTERROR(BmLog::Level::Warn, "TASKBAR", "UpdateLayeredWindow(任务栏条贴图)");
    }

    BMLOG_TRACE("TASKBAR", "RepaintBar 完成 尺寸=%dx%d 主题=%ls 显示设备数=%d 主设备=%ls 电量=%d%% 充电=%d",
        pillW, pillH, isDark ? L"dark" : L"light", displayCount,
        s_currentState.modelName, (int)s_currentState.battery, (int)s_currentState.isCharging);

    s_lastPosX = posX;
    s_lastPosY = posY;
    s_lastPillW = pillW;
    s_lastPillH = pillH;
    s_lastDark = isDark;

    if (!IsWindowVisible(g_hWnd)) {
        ShowWindow(g_hWnd, SW_SHOWNOACTIVATE);
    }

    SelectObject(memDC, oldBmp);
    DeleteObject(hbm);
    DeleteDC(memDC);
    ReleaseDC(NULL, hdcScreen);
}

void CheckAndEnsureVisible();

static LRESULT CALLBACK TaskbarBarWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            BMLOG_TRACE("TASKBAR", "WM_PAINT 到达（内容由分层窗口位图提供，直接返回）");
            PAINTSTRUCT ps;
            BeginPaint(hWnd, &ps);
            EndPaint(hWnd, &ps);
            return 0;
        }


        case WM_SETCURSOR: {
            SetCursor(LoadCursor(NULL, IDC_HAND));
            return TRUE;
        }

        case WM_LBUTTONUP: {
            // Left click: Toggle the Windows 11 Native Notification Card (Flyout)
            BMLOG_INFO("TASKBAR", "任务栏条左键点击 回调已注册=%d", s_barClickCallback ? 1 : 0);
            if (s_barClickCallback) {
                s_barClickCallback();
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            // Right click: Open the acrylic tray context menu
            if (s_barRightClickCallback) {
                POINT pt;
                GetCursorPos(&pt);
                BMLOG_INFO("TASKBAR", "任务栏条右键点击 坐标=(%d,%d)", (int)pt.x, (int)pt.y);
                s_barRightClickCallback(pt.x, pt.y);
            }
            return 0;
        }

        case WM_DWMCOLORIZATIONCOLORCHANGED:
        case WM_SETTINGCHANGE:
        case WM_THEMECHANGED: {
            BMLOG_INFO("TASKBAR", "任务栏条收到外观变更 msg=0x%04X，清缓存并重绘", (unsigned)msg);
            InvalidateThemeCache();
            RepaintBar();
            return 0;
        }

        case WM_DESTROY: {
            BMLOG_INFO("TASKBAR", "任务栏条窗口被销毁 hWnd=%p", (void*)hWnd);
            g_hWnd = NULL;
            return 0;
        }

        default:
            return DefWindowProcW(hWnd, msg, wParam, lParam);
    }
}

static bool s_classRegistered = false;

static bool EnsureBarWindowCreated() {
    if (g_hWnd && IsWindow(g_hWnd)) {
        return true;
    }

    if (!s_classRegistered) {
        WNDCLASSEXW wc = {0};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = TaskbarBarWndProc;
        wc.hInstance = g_hInst;
        wc.lpszClassName = L"RapooTaskbarBarWindow";
        wc.hCursor = LoadCursor(NULL, IDC_HAND);
        if (!RegisterClassExW(&wc)) {
            DWORD e = GetLastError();
            if (e != ERROR_CLASS_ALREADY_EXISTS) {
                BMLOG_ERROR("TASKBAR", "RegisterClassExW(RapooTaskbarBarWindow) 失败 err=%lu",
                    (unsigned long)e);
            }
        } else {
            BMLOG_DEBUG("TASKBAR", "任务栏条窗口类注册成功");
        }
        s_classRegistered = true;
    }

    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hTaskbar) {
        BMLOG_WARN("TASKBAR", "未找到 Shell_TrayWnd（任务栏不可用），本次创建继续尝试");
    } else {
        BMLOG_DEBUG("TASKBAR", "找到任务栏窗口 hTaskbar=%p", (void*)hTaskbar);
    }

    g_hWnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
        L"RapooTaskbarBarWindow",
        L"RapooTaskbarBar",
        WS_POPUP,
        0, 0, 140, 32,
        hTaskbar, NULL, g_hInst, NULL
    );

    if (!g_hWnd) {
        BMLOG_LASTERROR(BmLog::Level::Error, "TASKBAR", "CreateWindowExW(RapooTaskbarBarWindow)");
        return false;
    }
    BMLOG_INFO("TASKBAR", "任务栏条窗口创建成功 hWnd=%p", (void*)g_hWnd);
    s_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, g_hWnd, nullptr, g_hInst, nullptr);
    if (s_tooltip) {
        TOOLINFOW tool = { sizeof(tool) };
        tool.hwnd = g_hWnd;
        tool.uFlags = TTF_SUBCLASS;
        for (int index = 1; index <= kMaxBarDeviceCount; ++index) {
            tool.uId = index;
            SendMessageW(s_tooltip, TTM_ADDTOOLW, 0, (LPARAM)&tool);
        }
    }

    s_lastPosX = -9999;
    s_lastPosY = -9999;
    s_lastPillW = 0;
    s_lastPillH = 0;

    return true;
}

bool Init(HINSTANCE hInstance, HWND hMainWnd) {
    g_hInst = hInstance;
    g_hMainAppWnd = hMainWnd;

    BMLOG_SECTION("TASKBAR", "TaskbarBar::Init 开始");
    Gdiplus::GdiplusStartupInput gpsi;
    if (Gdiplus::GdiplusStartup(&g_gdiplusToken, &gpsi, NULL) != Gdiplus::Ok) {
        BMLOG_ERROR("TASKBAR", "GdiplusStartup 失败，任务栏条无法绘制");
        return false;
    }
    BMLOG_DEBUG("TASKBAR", "GDI+ 初始化成功 token=%p", (void*)(ULONG_PTR)g_gdiplusToken);
    if (!InitDirectWrite()) BMLOG_WARN("TASKBAR", "DirectWrite 初始化不完整，使用备用字体渲染");

    s_enabled = LoadEnabledRegistry();
    s_position = LoadPositionRegistry();
    s_deviceCount = LoadDeviceCountRegistry();
    s_barOffsetY = LoadBarOffsetYRegistry();
    s_barSpacing = LoadBarSpacingRegistry();
    s_showIcon = LoadDisplayFlag(VAL_SHOW_ICON);
    s_showPercent = LoadDisplayFlag(VAL_SHOW_PERCENT);
    if (!s_showIcon && !s_showPercent) s_showIcon = s_showPercent = true;
    s_iconSize = LoadIconSizeRegistry();
    s_iconOffsetY = LoadIconOffsetYRegistry();
    s_fontSize = LoadFontSizeRegistry();
    s_iconColorMode = LoadIconColorRegistry();
    s_iconAlign = LoadIconAlignRegistry();
    s_barColorMode = LoadBarColorRegistry();

    BMLOG_INFO("TASKBAR",
        "设置载入完成: enabled=%d position=%d deviceCount=%d barOffsetY=%d barSpacing=%d showIcon=%d iconSize=%d "
        "iconOffsetY=%d fontSize=%d iconAlign=%d barColorMode=%d",
        (int)s_enabled, s_position, s_deviceCount, s_barOffsetY,
        s_barSpacing, (int)s_showIcon, s_iconSize,
        s_iconOffsetY, s_fontSize, s_iconAlign, s_barColorMode);

    if (!EnsureBarWindowCreated()) {
        BMLOG_ERROR("TASKBAR", "初始化时创建任务栏条窗口失败");
    }

    if (s_enabled) {
        s_currentState = Device::GetCurrentState();
        RepaintBar();
    } else if (g_hWnd && IsWindow(g_hWnd)) {
        BMLOG_INFO("TASKBAR", "任务栏条处于禁用状态，隐藏窗口");
        ShowWindow(g_hWnd, SW_HIDE);
    }

    BMLOG_INFO("TASKBAR", "TaskbarBar::Init 完成");
    return true;
}

void Recreate() {
    BMLOG_SECTION("TASKBAR", "TaskbarBar::Recreate 开始（任务栏重建后恢复常驻条）");
    if (g_hWnd && IsWindow(g_hWnd)) {
        DestroyWindow(g_hWnd);
        g_hWnd = NULL;
    }
    s_lastPosX = -9999;
    s_lastPosY = -9999;
    s_lastPillW = 0;
    s_lastPillH = 0;

    if (EnsureBarWindowCreated() && s_enabled) {
        s_currentState = Device::GetCurrentState();
        RepaintBar();
        BMLOG_INFO("TASKBAR", "TaskbarBar::Recreate 完成 hWnd=%p", (void*)g_hWnd);
    } else {
        BMLOG_WARN("TASKBAR", "TaskbarBar::Recreate 未能恢复：窗口创建失败或功能被禁用");
    }
}

void CheckAndEnsureVisible() {
    if (!s_enabled) return;

    // 1. Ensure bar window handle is valid
    if (!g_hWnd || !IsWindow(g_hWnd)) {
        BMLOG_WARN("TASKBAR", "心跳发现任务栏条窗口失效（hWnd=%p），尝试重建", (void*)g_hWnd);
        if (!EnsureBarWindowCreated()) {
            BMLOG_ERROR("TASKBAR", "心跳重建任务栏条窗口失败");
            return;
        }
    }

    // 2. Fullscreen game check
    bool inGame = IsFullscreenGameActive();
    if (inGame != s_inGameMode) {
        s_inGameMode = inGame;
        BMLOG_INFO("TASKBAR", "全屏游戏状态切换 -> %d", (int)inGame);
        if (s_inGameMode) {
            ShowWindow(g_hWnd, SW_HIDE);
            return;
        } else {
            RepaintBar();
            return;
        }
    }

    if (s_inGameMode) {
        return;
    }

    // 3. Check Taskbar readiness
    HWND hTaskbar = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hTaskbar || !IsWindow(hTaskbar)) {
        BMLOG_TRACE("TASKBAR", "心跳：任务栏窗口暂不可用，等待下次检查");
        return;
    }

    HWND curOwner = (HWND)GetWindowLongPtrW(g_hWnd, GWLP_HWNDPARENT);
    if (curOwner != hTaskbar) {
        BMLOG_INFO("TASKBAR", "任务栏条父窗口变更 old=%p new=%p，重新挂靠",
            (void*)curOwner, (void*)hTaskbar);
        SetWindowLongPtrW(g_hWnd, GWLP_HWNDPARENT, (LONG_PTR)hTaskbar);
    }

    // 4. Check geometry, theme and visibility
    int dpi = GetCurrentDpi(g_hWnd);
    int pillW = ScaleDpi(s_effectiveWidthDip, dpi);
    int pillH = ScaleDpi(s_effectiveHeightDip, dpi);
    int curX = 0, curY = 0;
    if (!CalculateTaskbarPosition(pillW, pillH, dpi, &curX, &curY)) {
        return;
    }

    bool dark = GetCachedDarkTheme();
    bool needRepaint = (curX != s_lastPosX || curY != s_lastPosY ||
                        pillW != s_lastPillW || pillH != s_lastPillH ||
                        dark != s_lastDark || !IsWindowVisible(g_hWnd));

    if (needRepaint) {
        BMLOG_DEBUG("TASKBAR", "心跳检测到几何/主题变化，重绘 位置=(%d,%d) 旧=(%d,%d) 尺寸=%dx%d 旧=%dx%d 主题变化=%d 可见=%d",
            curX, curY, s_lastPosX, s_lastPosY, pillW, pillH, s_lastPillW, s_lastPillH,
            (int)(dark != s_lastDark), (int)IsWindowVisible(g_hWnd));
        RepaintBar();
    }
}

void Cleanup() {
    BMLOG_SECTION("TASKBAR", "TaskbarBar::Cleanup 开始");
    if (g_hWnd && IsWindow(g_hWnd)) {
        DestroyWindow(g_hWnd);
        g_hWnd = NULL;
    }
    BMLOG_DEBUG("TASKBAR", "清空字体缓存，条目数=%zu", s_fontCache.size());
    s_fontCache.clear();
    s_masks.clear();
    s_textFace.Reset();
    s_iconFace.Reset();
    s_writeFactory.Reset();
    if (g_gdiplusToken) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
    }
    BMLOG_INFO("TASKBAR", "TaskbarBar::Cleanup 完成");
}

void UpdateState(const Device::State& state) {
    BMLOG_DEBUG("TASKBAR", "UpdateState 设备=%ls 电量=%d 连接=%d 充电=%d",
        state.modelName, (int)state.battery, (int)state.isConnected, (int)state.isCharging);
    s_currentState = state;
    if (s_enabled && !s_inGameMode) {
        if (!g_hWnd || !IsWindow(g_hWnd)) {
            EnsureBarWindowCreated();
        }
        RepaintBar();
    }
}

void SetEnabled(bool enabled) {
    BMLOG_INFO("TASKBAR", "SetEnabled %d -> %d", (int)s_enabled, (int)enabled);
    s_enabled = enabled;
    SaveEnabledRegistry(enabled);
    if (!g_hWnd || !IsWindow(g_hWnd)) return;

    if (s_enabled && !s_inGameMode) {
        s_currentState = Device::GetCurrentState();
        RepaintBar();
    } else {
        BMLOG_INFO("TASKBAR", "任务栏条禁用，隐藏窗口");
        ShowWindow(g_hWnd, SW_HIDE);
    }
}

bool IsEnabled() {
    return s_enabled;
}

void SetPosition(int pos) {
    if (pos < POS_LEFT || pos > POS_RIGHT) pos = POS_RIGHT;
    s_position = pos;
    SavePositionRegistry(s_position);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetPosition() {
    return s_position;
}


void SetDeviceCount(int count) {
    if (count < kMinBarDeviceCount) count = kMinBarDeviceCount;
    if (count > kMaxBarDeviceCount) count = kMaxBarDeviceCount;
    BMLOG_INFO("TASKBAR", "设置同时显示设备数 count=%d", count);
    s_deviceCount = count;
    SaveDeviceCountRegistry(s_deviceCount);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetDeviceCount() {
    return s_deviceCount;
}

void SetBarOffsetY(int offset) {
    if (offset < kMinBarOffsetY) offset = kMinBarOffsetY;
    if (offset > kMaxBarOffsetY) offset = kMaxBarOffsetY;
    BMLOG_INFO("TASKBAR", "设置常驻电量区上下偏移 offsetY=%d", offset);
    s_barOffsetY = offset;
    SaveBarOffsetYRegistry(s_barOffsetY);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetBarOffsetY() {
    return s_barOffsetY;
}

void SetBarSpacing(int spacing) {
    if (spacing < 0) spacing = 0;
    if (spacing > 8) spacing = 8;
    s_barSpacing = spacing;
    SaveBarSpacingRegistry(s_barSpacing);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetBarSpacing() {
    return s_barSpacing;
}

void SetShowIcon(bool show) {
    BMLOG_INFO("TASKBAR", "SetShowIcon -> %d", (int)show);
    s_showIcon = show;
    SaveDisplayFlag(VAL_SHOW_ICON, show);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

bool IsShowIcon() {
    return s_showIcon;
}

void SetShowPercent(bool show) {
    s_showPercent = show;
    SaveDisplayFlag(VAL_SHOW_PERCENT, show);
    RepaintBar();
}

bool IsShowPercent() {
    return s_showPercent;
}

void SetIconSize(int size) {
    BMLOG_INFO("TASKBAR", "SetIconSize 请求 size=%d 当前=%d", size, s_iconSize);
    if (size < 12) size = 12;
    if (size > 28) size = 28;
    s_iconSize = size;
    SaveIconSizeRegistry(s_iconSize);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetIconSize() {
    return s_iconSize;
}

void SetIconOffsetY(int offset) {
    BMLOG_INFO("TASKBAR", "SetIconOffsetY 请求 offset=%d 当前=%d", offset, s_iconOffsetY);
    if (offset < -8) offset = -8;
    if (offset > 8) offset = 8;
    s_iconOffsetY = offset;
    SaveIconOffsetYRegistry(s_iconOffsetY);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetIconOffsetY() {
    return s_iconOffsetY;
}

void SetFontSize(int size) {
    BMLOG_INFO("TASKBAR", "SetFontSize 请求 size=%d 当前=%d", size, s_fontSize);
    if (size < 9) size = 9;
    if (size > 16) size = 16;
    // 该字号同时作用于顶行的设备名称与电量百分比，二者保持完全一致（无 +1px 增量）
    s_fontSize = size;
    SaveFontSizeRegistry(s_fontSize);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetFontSize() {
    return s_fontSize;
}

void SetIconColorMode(int mode) {
    BMLOG_INFO("TASKBAR", "SetIconColorMode -> %d", mode);
    if (mode < 0 || mode > 2) mode = ICON_COLOR_THEME;
    s_iconColorMode = mode;
    SaveIconColorRegistry(s_iconColorMode);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetIconColorMode() {
    return s_iconColorMode;
}

void SetBarColorMode(int mode) {
    BMLOG_INFO("TASKBAR", "SetBarColorMode -> %d", mode);
    if (mode < 0 || mode > 2) mode = BAR_COLOR_THEME;
    s_barColorMode = mode;
    SaveBarColorRegistry(s_barColorMode);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetBarColorMode() {
    return s_barColorMode;
}

void SetIconAlign(int align) {
    BMLOG_INFO("TASKBAR", "SetIconAlign -> %d", align);
    if (align < 0 || align > 1) align = ICON_ALIGN_LEFT;
    s_iconAlign = align;
    SaveIconAlignRegistry(s_iconAlign);
    if (g_hWnd && IsWindow(g_hWnd) && s_enabled && !s_inGameMode) {
        RepaintBar();
    }
}

int GetIconAlign() {
    return s_iconAlign;
}

bool GetBarRect(RECT* pRect) {
    if (!pRect) return false;
    if (!g_hWnd || !IsWindow(g_hWnd) || !s_enabled) return false;
    return GetWindowRect(g_hWnd, pRect) != FALSE;
}

void Show() {
    if (!s_enabled) {
        SetEnabled(true);
    } else if (g_hWnd && IsWindow(g_hWnd) && !s_inGameMode) {
        RepaintBar();
    }
}

void Hide() {
    if (g_hWnd && IsWindow(g_hWnd)) {
        ShowWindow(g_hWnd, SW_HIDE);
    }
}

void Invalidate() {
    BMLOG_INFO("TASKBAR", "外部请求重绘任务栏条（清主题缓存后强制重绘）");
    InvalidateThemeCache();
    if (s_enabled && !s_inGameMode) {
        if (!g_hWnd || !IsWindow(g_hWnd)) {
            EnsureBarWindowCreated();
        }
        s_lastPosX = -9999;
        s_lastPosY = -9999;
        RepaintBar();
    }
}

HWND GetWindowHandle() {
    return g_hWnd;
}

void SetClickCallbacks(BarClickCallback onClick, BarRightClickCallback onRightClick) {
    BMLOG_INFO("TASKBAR", "注册任务栏条点击回调 onClick=%p onRightClick=%p",
        (void*)onClick, (void*)onRightClick);
    s_barClickCallback = onClick;
    s_barRightClickCallback = onRightClick;
}

} // namespace TaskbarBar
