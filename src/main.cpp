// Wireless Battery - tray app showing the battery level of wireless mice, headsets and Bluetooth devices.
#include <windows.h>
#include <shellapi.h>
#include <dbt.h>
#include <initguid.h>
#include <hidclass.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "devices.h"
#include "drivers/dji.h"
#include "refresh_intervals.h"
#include "i18n.h"
#include "labels.h"
#include "report.h"
#include "widget.h"

namespace {

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_RESULTS = WM_APP + 2;
constexpr UINT WM_WIDGET_CLICK = WM_APP + 3;
constexpr UINT_PTR TIMER_DEBOUNCE = 1;
constexpr UINT_PTR TIMER_WIDGET = 2;
constexpr UINT_PTR TIMER_ROTATE = 3;
enum class DeviceDisplay : DWORD { All, Lowest, Rotate };
DeviceDisplay g_deviceDisplay = DeviceDisplay::All;
DWORD g_rotateSeconds = 5;
bool g_rotating = false;
int g_lowestThreshold = -1, g_lowestLimit = -1;
std::wstring g_currentDevice;
intervals::Setting* const kIntervals[] = { &intervals::scan, &intervals::atk, &intervals::layout, &intervals::geometry };
constexpr int LOW_BATTERY = 15;
constexpr UINT PLACEHOLDER_ID = 1;

enum MenuId : UINT {
    ID_REFRESH = 100, ID_AUTOSTART, ID_HIDE_LAST_KNOWN, ID_WIDGET_BACKGROUND, ID_EXIT, ID_MODE_WIDGET, ID_MODE_TRAY, ID_SUPPORT, ID_REPORT,
    ID_STACKED, ID_LEFT_SPACE, ID_LEFT_OFFSET, ID_THEME_CLASSIC, ID_THEME_RING, ID_THEME_COLOR, ID_RING_GAP, ID_SHOW_ALL, ID_SHOW_LOWEST, ID_ROTATE, ID_ROTATE_TIME, ID_PAUSE_FULLSCREEN, ID_INTERVALS, ID_BIND_DJI, ID_LOWEST_THRESHOLD, ID_LOWEST_LIMIT,
    ID_LANG_AUTO = 400, ID_LANG_ADD, ID_LANG_FIRST,  // "Language": ID_LANG_FIRST + 0..63
    ID_RING_SCALE = 260, ID_MONITOR_ALL = 300, ID_MONITOR_MAIN, ID_MONITOR_FIRST,  // "Show the widget on": ID_MONITOR_FIRST + 0..31
    ID_DEVICE_FIRST = 1000
};
enum DeviceCmd : UINT { DEV_TOGGLE, DEV_LEFT, DEV_RIGHT, DEV_THRESHOLD, DEV_ICON = 4, DEV_COLOR = 16, DEV_STRIDE = 32 };

const wchar_t* kAppName = L"Wireless Battery";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValue = L"WirelessBattery";

const wchar_t* kSettingsKey = L"Software\\WirelessBattery";

HINSTANCE g_inst;
HWND g_hwnd;
std::atomic<bool> g_pauseFullscreen{false};
LONG g_manualRefreshPending = 0;
HANDLE g_refreshEvt, g_stopEvt, g_worker;
UINT g_taskbarCreatedMsg;
bool g_lightTaskbar;
bool g_wantWidget = true;      // user's choice: taskbar widget (default) or tray icons
bool g_useWidget = false;      // what is actually shown right now
bool g_hideLastKnown = false;  // hide (last known) / asleep devices from taskbar and tray
std::wstring g_widgetMonitor = L"all";  // which taskbars show the widget: "all", "main" or one monitor id
bool g_widgetBackground = false;  // draw a plate behind the taskbar text (transparent taskbar themes)
enum class TaskbarTheme : DWORD { Classic, Ring, Color };
TaskbarTheme g_theme = TaskbarTheme::Classic;
constexpr DWORD kRingSizes[] = {75, 100, 125, 150};
DWORD g_ringSize = 100;
int g_ringGap = -1;
bool g_leftSpace = false;
DWORD g_leftOffset = 0;
bool g_stacked = false;      // icon above the percentage (menu option)

struct TrayEntry {
    UINT uid = 0;
    DeviceStatus st;
    int lastPct = -1;        // last known percentage, kept while the device sleeps
    ULONGLONG lastSeen = 0;
    bool added = false;
    bool lowWarned = false;
    std::wstring iconSig;    // what the current icon shows, to avoid needless redraws
    HICON icon = nullptr;
};
std::map<std::wstring, TrayEntry> g_entries;
bool g_placeholder = false;
HICON g_placeholderIcon = nullptr;

// ---- helpers ----------------------------------------------------------------------------------

UINT StableId(const std::wstring& key) {
    UINT h = 2166136261u;
    for (wchar_t c : key) { h ^= c; h *= 16777619u; }
    return (h & 0x7FFFFFFF) | 0x100;
}

bool ReadLightTaskbar() {
    DWORD v = 0, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &sz) == ERROR_SUCCESS)
        return v != 0;
    return false;
}

void ApplyMenuTheme(bool light) {
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static auto setMode = ux ? (SetPreferredAppModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135)) : nullptr;
    static auto flush = ux ? (FlushMenuThemesFn)GetProcAddress(ux, MAKEINTRESOURCEA(136)) : nullptr;
    if (setMode) setMode(light ? 3 : 2);
    if (flush) flush();
}

std::wstring ExePath() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    return p;
}

// Devices the user chose to hide (by key), stored as a REG_MULTI_SZ.
std::set<std::wstring> g_hidden;

void LoadHidden() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) g_hidden.insert(p);
}

void SaveHidden() {
    std::wstring multi;
    for (const auto& k : g_hidden) { multi += k; multi.push_back(L'\0'); }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"HiddenDevices", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool IsHidden(const std::wstring& key) { return g_hidden.count(key) != 0; }

// The user's left-to-right order (device keys), stored as a REG_MULTI_SZ. Devices not in it follow
// in the default order (by type, then name).
std::vector<std::wstring> g_order;

void LoadOrder() {
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", RRF_RT_REG_MULTI_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || !size)
        return;
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", RRF_RT_REG_MULTI_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return;
    for (const wchar_t* p = buf.data(); *p; p += wcslen(p) + 1) g_order.push_back(p);
}

void SaveOrder() {
    if (g_order.size() > 64) g_order.resize(64);  // forget long-gone devices
    std::wstring multi;
    for (const auto& k : g_order) { multi += k; multi.push_back(L'\0'); }
    multi.push_back(L'\0');
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceOrder", REG_MULTI_SZ, multi.data(), (DWORD)(multi.size() * sizeof(wchar_t)));
}

bool LoadBoolSetting(const wchar_t* name, bool defaultVal) {
    DWORD v = defaultVal ? 1 : 0, sz = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD, nullptr, &v, &sz);
    return v != 0;
}

void SaveBoolSetting(const wchar_t* name, bool on) {
    DWORD v = on ? 1 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &v, sizeof(v));
}

INT_PTR CALLBACK IntervalDialog(HWND dlg, UINT msg, WPARAM wp, LPARAM) {
    if (msg == WM_INITDIALOG) {
        SetWindowTextW(dlg, T(L"Refresh intervals"));
        SetDlgItemTextW(dlg, IDOK, T(L"OK"));
        SetDlgItemTextW(dlg, IDCANCEL, T(L"Cancel"));
        for (int i = 0; i < (int)ARRAYSIZE(kIntervals); ++i) {
            auto& setting = *kIntervals[i];
            std::wstring label = std::wstring(T(setting.label)) + L"  [1-" + std::to_wstring(setting.maximum) + L"]";
            SetDlgItemTextW(dlg, 200 + i, label.c_str());
            SetDlgItemInt(dlg, 100 + i, setting.value.load(), FALSE);
        }
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        DWORD values[ARRAYSIZE(kIntervals)]{};
        for (int i = 0; i < (int)ARRAYSIZE(kIntervals); ++i) {
            BOOL valid = FALSE;
            values[i] = GetDlgItemInt(dlg, 100 + i, &valid, FALSE);
            if (!valid || values[i] < 1 || values[i] > kIntervals[i]->maximum) {
                MessageBeep(MB_ICONWARNING);
                SetFocus(GetDlgItem(dlg, 100 + i));
                SendDlgItemMessageW(dlg, 100 + i, EM_SETSEL, 0, -1);
                return TRUE;
            }
        }
        for (int i = 0; i < (int)ARRAYSIZE(kIntervals); ++i) {
            kIntervals[i]->value = values[i];
            RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, kIntervals[i]->key, REG_DWORD, &values[i], sizeof(DWORD));
        }
        SetTimer(g_hwnd, TIMER_WIDGET, intervals::layout.value.load() * 1000, nullptr);
        SetEvent(g_refreshEvt);
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

struct NumberOption {
    const wchar_t* title;
    const wchar_t* hint;
    int value, minimum, maximum;
    bool blankAllowed;
};

INT_PTR CALLBACK NumberDialog(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INITDIALOG) {
        auto* opt = reinterpret_cast<NumberOption*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        SetWindowTextW(dlg, T(opt->title));
        SetDlgItemTextW(dlg, 102, T(opt->hint));
        SetDlgItemTextW(dlg, IDOK, T(L"OK"));
        SetDlgItemTextW(dlg, IDCANCEL, T(L"Cancel"));
        if (opt->value >= 0) SetDlgItemInt(dlg, 101, opt->value, FALSE);
        SendDlgItemMessageW(dlg, 101, EM_SETLIMITTEXT, 3, 0);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        auto* opt = reinterpret_cast<NumberOption*>(GetWindowLongPtrW(dlg, DWLP_USER));
        BOOL valid = FALSE;
        int n = (int)GetDlgItemInt(dlg, 101, &valid, FALSE);
        if (opt->blankAllowed && !GetWindowTextLengthW(GetDlgItem(dlg, 101))) n = -1;
        else if (!valid || n < opt->minimum || n > opt->maximum) {
            MessageBeep(MB_ICONWARNING);
            SetFocus(GetDlgItem(dlg, 101));
            return TRUE;
        }
        opt->value = n;
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

bool EditNumber(NumberOption& option) {
    return DialogBoxParamW(g_inst, L"RING_GAP", g_hwnd, NumberDialog, reinterpret_cast<LPARAM>(&option)) == IDOK;
}

void SaveNumber(const wchar_t* key, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, key, REG_DWORD, &value, sizeof(value));
}

INT_PTR CALLBACK OffsetDialog(HWND dlg, UINT msg, WPARAM wp, LPARAM) {
    if (msg == WM_INITDIALOG) {
        SetWindowTextW(dlg, T(L"Horizontal offset (pixels)"));
        SetDlgItemTextW(dlg, IDOK, T(L"OK"));
        SetDlgItemTextW(dlg, IDCANCEL, T(L"Cancel"));
        SetDlgItemInt(dlg, 101, g_leftOffset, FALSE);
        SendDlgItemMessageW(dlg, 101, EM_SETLIMITTEXT, 5, 0);
        return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(wp) == IDOK) {
        BOOL valid = FALSE;
        UINT offset = GetDlgItemInt(dlg, 101, &valid, FALSE);
        if (!valid || offset > 65535) {
            MessageBeep(MB_ICONWARNING);
            return TRUE;
        }
        g_leftOffset = offset;
        RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"LeftOffsetPixels", REG_DWORD, &g_leftOffset, sizeof(g_leftOffset));
        widget::SetLeftPosition(g_leftSpace, (int)g_leftOffset);
        EndDialog(dlg, IDOK);
        return TRUE;
    }
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    return FALSE;
}

bool LoadWidgetMode() { return LoadBoolSetting(L"TaskbarWidget", true); }
void SaveWidgetMode(bool on) { SaveBoolSetting(L"TaskbarWidget", on); }
bool LoadHideLastKnown() { return LoadBoolSetting(L"HideLastKnownDevices", false); }
void SaveHideLastKnown(bool on) { SaveBoolSetting(L"HideLastKnownDevices", on); }
bool LoadWidgetBackground() { return LoadBoolSetting(L"WidgetBackground", false); }
void SaveWidgetBackground(bool on) { SaveBoolSetting(L"WidgetBackground", on); }
std::wstring LoadWidgetMonitor() {
    wchar_t buf[512] = {};
    DWORD size = sizeof(buf) - sizeof(wchar_t);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"WidgetMonitor", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS && buf[0])
        return buf;
    return LoadBoolSetting(L"OtherTaskbars", true) ? L"all" : L"main";  // the earlier on/off toggle
}
void SaveWidgetMonitor(const std::wstring& v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"WidgetMonitor", REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
}
void SetWidgetMonitor(const std::wstring& v) {
    g_widgetMonitor = v;
    SaveWidgetMonitor(v);
    widget::SetMonitorChoice(v);
}
bool LoadStacked() { return LoadBoolSetting(L"StackedLayout", false); }
void SaveStacked(bool on) { SaveBoolSetting(L"StackedLayout", on); }

bool AutostartEnabled() {
    wchar_t buf[MAX_PATH * 2];
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) return false;
    return _wcsicmp(buf, (L"\"" + ExePath() + L"\"").c_str()) == 0;
}

void SetAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        std::wstring v = L"\"" + ExePath() + L"\"";
        RegSetValueExW(k, kRunValue, 0, REG_SZ, (const BYTE*)v.c_str(), (DWORD)((v.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, kRunValue);
    }
    RegCloseKey(k);
}

// ---- icon rendering ---------------------------------------------------------------------------
// Draws the percentage as large digits with a small level bar underneath. GDI text is rendered
// white-on-black into a scratch bitmap and its brightness is used as the alpha channel, which
// gives smooth edges on the transparent icon.

struct Rgb { BYTE r, g, b; };

HICON RenderIcon(const std::wstring& text, int barPct, Rgb textColor, Rgb barColor, bool dim) {
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    UINT dpi = taskbar ? GetDpiForWindow(taskbar) : 0;
    const int S = GetSystemMetricsForDpi(SM_CXSMICON, dpi ? dpi : GetDpiForSystem());
    const int barH = std::max(2, S / 8);
    const int textH = S - barH - 1;

    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    // scratch bitmap for the glyphs
    const int W = S * 3, H = S * 2;
    bi.bmiHeader.biWidth = W;
    bi.bmiHeader.biHeight = -H;
    void* sbits = nullptr;
    HBITMAP scratch = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &sbits, nullptr, 0);
    HGDIOBJ oldBmp = SelectObject(dc, scratch);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    auto* sp = static_cast<DWORD*>(sbits);

    int bx0 = 0, by0 = 0, bx1 = -1, by1 = -1;
    for (int fh = textH * 2; fh >= 6; fh--) {
        HFONT f = CreateFontW(-fh, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HGDIOBJ oldF = SelectObject(dc, f);
        SetTextCharacterExtra(dc, text.size() >= 3 ? -1 : 0);
        memset(sbits, 0, (size_t)W * H * 4);
        TextOutW(dc, 2, 0, text.c_str(), (int)text.size());
        GdiFlush();
        SelectObject(dc, oldF);
        DeleteObject(f);
        bx0 = W; by0 = H; bx1 = -1; by1 = -1;
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++)
                if (sp[y * W + x] & 0xFF) { bx0 = std::min(bx0, x); bx1 = std::max(bx1, x); by0 = std::min(by0, y); by1 = std::max(by1, y); }
        if (bx1 < 0) break;
        if (bx1 - bx0 + 1 <= S && by1 - by0 + 1 <= textH) break;
    }

    // final icon bitmap
    bi.bmiHeader.biWidth = S;
    bi.bmiHeader.biHeight = -S;
    void* ibits = nullptr;
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &ibits, nullptr, 0);
    auto* ip = static_cast<DWORD*>(ibits);
    memset(ip, 0, (size_t)S * S * 4);
    const int alphaScale = dim ? 140 : 255;
    auto put = [&](int x, int y, Rgb c, int a) {
        if (x < 0 || y < 0 || x >= S || y >= S || a <= 0) return;
        a = a * alphaScale / 255;
        ip[y * S + x] = ((DWORD)a << 24) | ((DWORD)c.r << 16) | ((DWORD)c.g << 8) | c.b;  // straight alpha
    };
    if (bx1 >= 0) {
        int gw = bx1 - bx0 + 1, gh = by1 - by0 + 1;
        int ox = (S - gw) / 2, oy = (textH - gh) / 2;
        for (int y = 0; y < gh; y++)
            for (int x = 0; x < gw; x++)
                put(ox + x, oy + y, textColor, sp[(by0 + y) * W + (bx0 + x)] & 0xFF);
    }
    // level bar: faint track + filled part
    int fill = barPct < 0 ? 0 : std::max(barPct > 0 ? 1 : 0, (barPct * S + 50) / 100);
    for (int y = S - barH; y < S; y++)
        for (int x = 0; x < S; x++) {
            if (x < fill) put(x, y, barColor, 255);
            else put(x, y, g_lightTaskbar ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }, 70);
        }

    SelectObject(dc, oldBmp);
    DeleteObject(scratch);
    DeleteDC(dc);

    HBITMAP mask = CreateBitmap(S, S, 1, 1, nullptr);
    {
        HDC mdc = CreateCompatibleDC(nullptr);
        HGDIOBJ o = SelectObject(mdc, mask);
        PatBlt(mdc, 0, 0, S, S, BLACKNESS);
        SelectObject(mdc, o);
        DeleteDC(mdc);
    }
    ICONINFO ii{ TRUE, 0, 0, mask, color };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    return icon;
}

Rgb Foreground() { return g_lightTaskbar ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }; }

struct DeviceStyle { DWORD icon = 0, color = 0, below = 0; };
std::map<std::wstring, DeviceStyle> g_styles;
const wchar_t* const kIconNames[] = {L"Automatic icon", L"Mouse", L"Keyboard", L"Headphones", L"Gamepad", L"Phone", L"Microphone", L"Speaker"};
const DeviceKind kIconKinds[] = {DeviceKind::Other, DeviceKind::Mouse, DeviceKind::Keyboard, DeviceKind::Headset,
                                 DeviceKind::Gamepad, DeviceKind::Phone, DeviceKind::Microphone, DeviceKind::Speaker};
const wchar_t* const kColorNames[] = {L"Follow theme", L"Monochrome", L"Green", L"Blue", L"Purple", L"Orange", L"Red", L"Yellow"};
const Accent kColors[] = {Accent::None, Accent::None, Accent::Razer, Accent::Logitech, Accent::CoolerMaster,
                          Accent::SteelSeries, Accent::HyperX, Accent::Corsair};
const wchar_t* kStyleKey = L"Software\\WirelessBattery\\DeviceStyles";

DeviceStyle& StyleFor(const std::wstring& key) {
    auto [it, added] = g_styles.try_emplace(key);
    if (added) {
        DWORD threshold = 0, size = sizeof(threshold);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\WirelessBattery\\Thresholds", key.c_str(), RRF_RT_REG_DWORD,
                         nullptr, &threshold, &size) == ERROR_SUCCESS && threshold <= 100) it->second.below = threshold;
        DWORD data = 0;
        size = sizeof(data);
        if (RegGetValueW(HKEY_CURRENT_USER, kStyleKey, key.c_str(), RRF_RT_REG_DWORD, nullptr, &data, &size) == ERROR_SUCCESS) {
            DWORD icon = data & 0xffff, color = data >> 16;
            if (icon < ARRAYSIZE(kIconNames)) it->second.icon = icon;
            if (color < ARRAYSIZE(kColorNames)) it->second.color = color;
        }
    }
    return it->second;
}

bool IsEntryHidden(const TrayEntry& e) {
    DWORD below = StyleFor(e.st.key).below;
    if (below && (e.st.percent < 0 || (DWORD)e.st.percent >= below)) return true;
    return IsHidden(e.st.key) || (g_hideLastKnown && (e.st.asleep || (e.st.percent < 0 && e.lastPct >= 0)));
}

DeviceKind IconKind(const DeviceStatus& s) {
    DWORD index = StyleFor(s.key).icon;
    return index ? kIconKinds[index] : s.kind;
}

Accent AccentFor(const DeviceStatus& s) {
    DWORD index = StyleFor(s.key).color;
    if (index) return kColors[index];
    if (g_theme == TaskbarTheme::Color && g_wantWidget) {
        switch (IconKind(s)) {
            case DeviceKind::Mouse: return Accent::Logitech;
            case DeviceKind::Keyboard: return Accent::Razer;
            case DeviceKind::Headset: return Accent::Jbl;
            case DeviceKind::Gamepad: return Accent::PlayStation;
            case DeviceKind::Phone: return Accent::Galaxy;
            case DeviceKind::Microphone: return Accent::CoolerMaster;
            case DeviceKind::Speaker: return Accent::Corsair;
            default: return Accent::Steam;
        }
    }
    return Accent::None;
}


HICON IconFor(int pct, bool charging, bool dim, Accent accent) {
    Rgb fg = Foreground();
    BrandColor bc = AccentColor(accent, g_lightTaskbar);
    Rgb bar = charging        ? (g_lightTaskbar ? Rgb{ 0, 125, 52 } : Rgb{ 67, 220, 116 })
            : pct <= LOW_BATTERY ? Rgb{ 232, 32, 48 }
            : pct <= 30       ? Rgb{ 255, 150, 0 }
            : accent != Accent::None ? Rgb{ bc.r, bc.g, bc.b }
                              : Rgb{ 30, 190, 90 };
    Rgb text = (!charging && pct >= 0 && pct <= LOW_BATTERY) ? Rgb{ 240, 50, 60 } : fg;
    std::wstring t = pct < 0 ? L"?" : std::to_wstring(pct);
    return RenderIcon(t, pct, text, bar, dim);
}

// ---- tray management --------------------------------------------------------------------------

void CopyTip(wchar_t* dst, size_t cap, const std::wstring& s) {
    wcsncpy(dst, s.c_str(), cap - 1);
    dst[cap - 1] = 0;
}

std::wstring StatusText(const TrayEntry& e) {
    const auto& s = e.st;
    if (!s.connected) return T(L"off / not connected");
    std::wstring t;
    if (!s.levelText.empty() && s.percent >= 0) t = T(s.levelText);
    else if (s.percent >= 0) t = std::to_wstring(s.percent) + L"%";
    else if (e.lastPct >= 0) t = TF(L"{percent}% (last known)", { { L"percent", std::to_wstring(e.lastPct) } });
    else t = T(L"unknown");
    if (!s.detail.empty() && s.percent >= 0) t += L" (" + s.detail + L")";
    if (s.charging) t += std::wstring(L", ") + T(L"charging");
    if (s.asleep) t += std::wstring(L", ") + T(L"asleep");
    return t;
}

void TrayCall(DWORD msg, UINT uid, HICON icon, const std::wstring& tip, const wchar_t* infoTitle = nullptr,
              const std::wstring& info = L"") {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_TRAY;
    nid.hIcon = icon;
    CopyTip(nid.szTip, ARRAYSIZE(nid.szTip), tip);
    if (infoTitle) {
        nid.uFlags |= NIF_INFO;
        CopyTip(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), infoTitle);
        CopyTip(nid.szInfo, ARRAYSIZE(nid.szInfo), info);
        nid.dwInfoFlags = NIIF_WARNING;
    }
    Shell_NotifyIconW(msg, &nid);
    if (msg == NIM_ADD) {
        nid.uVersion = NOTIFYICON_VERSION_4;
        Shell_NotifyIconW(NIM_SETVERSION, &nid);
    }
}

void TrayDelete(UINT uid) {
    NOTIFYICONDATAW nid{ sizeof(nid) };
    nid.hWnd = g_hwnd;
    nid.uID = uid;
    Shell_NotifyIconW(NIM_DELETE, &nid);
}

void UpdatePlaceholder() {
    if (g_useWidget) {
        if (g_placeholder) { TrayDelete(PLACEHOLDER_ID); g_placeholder = false; }
        return;
    }
    bool any = false;
    for (auto& [k, e] : g_entries) any |= e.added;
    if (!any && !g_placeholder) {
        if (!g_placeholderIcon) g_placeholderIcon = RenderIcon(L"-", -1, Foreground(), Foreground(), true);
        TrayCall(NIM_ADD, PLACEHOLDER_ID, g_placeholderIcon, std::wstring(L"Wireless Battery\n") + T(L"No devices with battery info found"));
        g_placeholder = true;
    } else if (any && g_placeholder) {
        TrayDelete(PLACEHOLDER_ID);
        g_placeholder = false;
    }
}

void ApplyEntry(TrayEntry& e) {
    const auto& s = e.st;
    bool visible = s.connected && !g_useWidget && !IsEntryHidden(e);
    if (!visible) {
        if (e.added) { TrayDelete(e.uid); e.added = false; }
        return;
    }
    int shown = s.percent >= 0 ? s.percent : e.lastPct;
    bool dim = s.percent < 0;
    Accent accent = AccentFor(s);
    std::wstring sig = std::to_wstring(shown) + (s.charging ? L"c" : L"") + (dim ? L"d" : L"") + (g_lightTaskbar ? L"l" : L"k") +
                       L"a" + std::to_wstring((int)accent);
    if (sig != e.iconSig || !e.icon) {
        if (e.icon) DestroyIcon(e.icon);
        e.icon = IconFor(shown, s.charging, dim, accent);
        e.iconSig = sig;
    }
    std::wstring tip = s.name + L"\n" + StatusText(e);

    const wchar_t* infoTitle = nullptr;
    std::wstring info;
    if (s.charging || shown > LOW_BATTERY + 10) e.lowWarned = false;
    if (!s.charging && s.percent >= 0 && s.percent <= LOW_BATTERY && !e.lowWarned) {
        e.lowWarned = true;
        infoTitle = T(L"Low battery");
        info = TF(L"{name} is at {percent}%", { { L"name", s.name }, { L"percent", std::to_wstring(s.percent) } });
    }
    TrayCall(e.added ? NIM_MODIFY : NIM_ADD, e.uid, e.icon, tip, infoTitle, info);
    e.added = true;
}

int KindOrder(DeviceKind k) {  // default order: headset first, then mouse, ...
    switch (k) {
        case DeviceKind::Headset:  return 0;
        case DeviceKind::Mouse:    return 1;
        case DeviceKind::Keyboard: return 2;
        case DeviceKind::Gamepad:  return 3;
        case DeviceKind::Phone:    return 4;
        default:                   return 5;
    }
}

bool IsShown(const TrayEntry& e) { return e.st.connected && !IsEntryHidden(e); }

// Entries in left-to-right order: the user's order first, then the rest by type and name. Works the
// same for every kind of device (receivers, Bluetooth, controllers, HeadsetControl) as it only uses
// the device key.
std::vector<TrayEntry*> OrderedEntries(bool shownOnly) {
    std::vector<TrayEntry*> list;
    for (auto& [k, e] : g_entries)
        if (!shownOnly || IsShown(e)) list.push_back(&e);
    auto rank = [](const TrayEntry* e) {
        auto it = std::find(g_order.begin(), g_order.end(), e->st.key);
        return it == g_order.end() ? INT_MAX : (int)(it - g_order.begin());
    };
    std::stable_sort(list.begin(), list.end(), [&](const TrayEntry* a, const TrayEntry* b) {
        int ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        int ka = KindOrder(a->st.kind), kb = KindOrder(b->st.kind);
        if (ka != kb) return ka < kb;
        return a->st.name != b->st.name ? a->st.name < b->st.name : a->st.key < b->st.key;  // same name: keep a fixed order
    });
    return list;
}

void UpdateWidget(bool advance = false) {
    if (!g_useWidget) {
        if (g_rotating) KillTimer(g_hwnd, TIMER_ROTATE);
        g_rotating = false;
        return;
    }
    std::vector<TrayEntry*> list = OrderedEntries(true);
    bool rotate = g_deviceDisplay == DeviceDisplay::Rotate && list.size() > 1;
    if (rotate && !g_rotating) g_rotating = SetTimer(g_hwnd, TIMER_ROTATE, g_rotateSeconds * 1000, nullptr) != 0;
    if (!rotate && g_rotating) { KillTimer(g_hwnd, TIMER_ROTATE); g_rotating = false; }
    if (g_deviceDisplay == DeviceDisplay::Lowest) {
        auto level = [](const TrayEntry* e) { return e->st.percent >= 0 ? e->st.percent : e->lastPct; };
        list.erase(std::remove_if(list.begin(), list.end(), [&](auto e) {
            int pct = level(e);
            return pct < 0 || (g_lowestThreshold > 0 && pct >= g_lowestThreshold);
        }), list.end());
        std::stable_sort(list.begin(), list.end(), [&](auto a, auto b) { return level(a) < level(b); });
        size_t limit = g_lowestLimit > 0 ? g_lowestLimit : 1;
        if (list.size() > limit) list.resize(limit);
    } else if (g_deviceDisplay == DeviceDisplay::Rotate && !list.empty()) {
        auto selected = std::find_if(list.begin(), list.end(), [](auto e) { return e->st.key == g_currentDevice; });
        if (selected == list.end() || (advance && ++selected == list.end())) selected = list.begin();
        TrayEntry* entry = *selected;
        g_currentDevice = entry->st.key;
        list.assign(1, entry);
    }
    // Two devices of one kind share an icon: give each a tiny caption so they can be told apart.
    std::vector<LabelInput> labelIn;
    for (auto* e : list) labelIn.push_back({ IconKind(e->st), e->st.name });
    std::vector<std::wstring> labels = ShortLabels(labelIn, 3);
    std::vector<WidgetItem> items;
    std::wstring tip;
    for (auto* e : list) {
        WidgetItem it;
        it.kind = IconKind(e->st);
        it.percent = e->st.percent >= 0 ? e->st.percent : e->lastPct;
        if (e->st.percent >= 0) it.text = T(e->st.levelText);
        it.charging = e->st.charging;
        it.dim = e->st.percent < 0;
        it.low = !it.charging && it.percent >= 0 && it.percent <= LOW_BATTERY;
        it.bluetooth = e->st.via == L"Bluetooth";
        it.label = labels[items.size()];
        it.accent = AccentFor(e->st);
        items.push_back(it);
        if (!tip.empty()) tip += L"\n";
        tip += e->st.name + L": " + StatusText(*e);
    }
    if (tip.empty()) tip = std::wstring(L"Wireless Battery: ") + T(L"No devices with battery info found");
    widget::SetItems(items, tip);
}

void OnResults(std::vector<DeviceStatus>& results, bool complete) {
    std::map<std::wstring, bool> seen;
    for (auto& s : results) {
        auto& e = g_entries[s.key];
        if (!e.uid) e.uid = StableId(s.key);
        e.st = s;
        if (s.percent >= 0) e.lastPct = s.percent;
        e.lastSeen = GetTickCount64();
        seen[s.key] = true;
        ApplyEntry(e);
    }
    for (auto it = g_entries.begin(); complete && it != g_entries.end();) {
        auto& e = it->second;
        // Some receivers drop sleeping devices from the link; keep showing the last value for a while.
        bool inGrace = !seen.count(it->first) && e.st.graceSec > 0 && e.st.connected &&
                       GetTickCount64() - e.lastSeen < (ULONGLONG)e.st.graceSec * 1000;
        if (inGrace) {
            e.st.percent = -1;
            e.st.asleep = true;
            ApplyEntry(e);
        }
        if (!seen.count(it->first) && !inGrace) {
            if (it->second.added) TrayDelete(it->second.uid);
            if (it->second.icon) DestroyIcon(it->second.icon);
            it = g_entries.erase(it);
        } else {
            ++it;
        }
    }
    UpdatePlaceholder();
    UpdateWidget();
}

// Makes the actual display match the chosen mode; falls back to tray icons if the taskbar
// widget cannot be created (e.g. Explorer not ready yet). Called once a second.
void Reconcile() {
    bool alive = g_wantWidget && widget::Alive();
    if (g_wantWidget && !alive) alive = widget::Create(g_inst, g_hwnd, WM_WIDGET_CLICK, g_lightTaskbar);
    if (!g_wantWidget) widget::Destroy();
    bool changed = alive != g_useWidget;
    g_useWidget = alive;
    if (changed) {
        for (auto& [k, e] : g_entries) ApplyEntry(e);
        UpdatePlaceholder();
        UpdateWidget();
    } else if (g_useWidget) {
        widget::Reposition();
    }
}

void SetMode(bool useWidget) {
    g_wantWidget = useWidget;
    SaveWidgetMode(useWidget);
    Reconcile();
}

void SetWidgetBackground(bool on) {
    g_widgetBackground = on;
    SaveWidgetBackground(on);
    widget::SetBackground(on);
}

void SetHideLastKnown(bool on) {
    g_hideLastKnown = on;
    SaveHideLastKnown(on);
    for (auto& [k, e] : g_entries) ApplyEntry(e);
    UpdatePlaceholder();
    UpdateWidget();
}

void ReAddAll() {
    g_placeholder = false;
    for (auto& [k, e] : g_entries) { e.added = false; ApplyEntry(e); }
    UpdatePlaceholder();
}

// Switches the UI language ("" = follow Windows) and redraws everything that shows text.
void SetLanguage(const std::wstring& code);

void RedrawAll() {
    if (g_placeholderIcon) {
        DestroyIcon(g_placeholderIcon);
        g_placeholderIcon = nullptr;
        if (g_placeholder) { TrayDelete(PLACEHOLDER_ID); g_placeholder = false; }
    }
    for (auto& [k, e] : g_entries) { e.iconSig.clear(); ApplyEntry(e); }
    UpdatePlaceholder();
}

void SetLanguage(const std::wstring& code) {
    i18n::SetChoice(code);
    RedrawAll();  // tray tooltips and the placeholder text
    UpdateWidget();
}

void SetStacked(bool on) {
    g_stacked = on;
    SaveStacked(on);
    widget::SetStacked(on);
}

void ToggleHidden(const std::wstring& key) {
    if (!g_hidden.erase(key)) g_hidden.insert(key);
    SaveHidden();
    auto it = g_entries.find(key);
    if (it != g_entries.end()) ApplyEntry(it->second);
    UpdatePlaceholder();
    UpdateWidget();
}

// Swaps a shown device with its neighbour (dir -1 = left, +1 = right) and remembers the new order.
void MoveEntry(const std::wstring& key, int dir) {
    std::vector<TrayEntry*> list = OrderedEntries(true);
    auto pos = std::find_if(list.begin(), list.end(), [&](const TrayEntry* e) { return e->st.key == key; });
    if (pos == list.end()) return;
    ptrdiff_t i = pos - list.begin(), j = i + dir;
    if (j < 0 || j >= (ptrdiff_t)list.size()) return;
    std::swap(list[i], list[j]);
    std::vector<std::wstring> order;
    for (auto* e : list) order.push_back(e->st.key);
    for (auto& k : g_order)  // keep the places of devices that are not shown right now
        if (std::find(order.begin(), order.end(), k) == order.end()) order.push_back(k);
    g_order = order;
    SaveOrder();
    UpdateWidget();
}

void ShowMenu() {
    ApplyMenuTheme(g_lightTaskbar);
    HMENU m = CreatePopupMenu();
    std::vector<std::wstring> keys;  // device index -> device key; menu id ID_DEVICE_FIRST + index * DEV_STRIDE + command
    std::vector<TrayEntry*> all = OrderedEntries(false), shown = OrderedEntries(true);
    if (all.empty()) AppendMenuW(m, MF_STRING | MF_GRAYED, 0, T(L"No devices with battery info found"));

    for (TrayEntry* e : all) {
        const std::wstring& k = e->st.key;
        UINT base = ID_DEVICE_FIRST + (UINT)keys.size() * DEV_STRIDE;
        auto pos = std::find(shown.begin(), shown.end(), e);
        bool canLeft = pos != shown.end() && pos != shown.begin();
        bool canRight = pos != shown.end() && pos + 1 != shown.end();
        HMENU sub = CreatePopupMenu();
        AppendMenuW(sub, MF_STRING | (IsHidden(k) ? 0 : MF_CHECKED), base + DEV_TOGGLE,
                    g_wantWidget ? T(L"Show on the taskbar") : T(L"Show in the tray"));
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_STRING | (canLeft ? 0 : MF_GRAYED), base + DEV_LEFT, g_wantWidget ? T(L"Move left") : T(L"Move up"));
        AppendMenuW(sub, MF_STRING | (canRight ? 0 : MF_GRAYED), base + DEV_RIGHT, g_wantWidget ? T(L"Move right") : T(L"Move down"));
        DWORD below = StyleFor(k).below;
        std::wstring thresholdLabel = T(L"Show below battery level...");
        if (below) thresholdLabel += L" (" + std::to_wstring(below) + L"%)";
        AppendMenuW(sub, MF_STRING, base + DEV_THRESHOLD, thresholdLabel.c_str());
        const auto& style = StyleFor(k);
        HMENU icons = CreatePopupMenu(), colors = CreatePopupMenu();
        for (UINT i = 0; i < ARRAYSIZE(kIconNames); ++i)
            AppendMenuW(icons, MF_STRING, base + DEV_ICON + i, T(kIconNames[i]));
        for (UINT i = 0; i < ARRAYSIZE(kColorNames); ++i)
            AppendMenuW(colors, MF_STRING, base + DEV_COLOR + i, T(kColorNames[i]));
        CheckMenuRadioItem(icons, base + DEV_ICON, base + DEV_ICON + ARRAYSIZE(kIconNames) - 1, base + DEV_ICON + style.icon, MF_BYCOMMAND);
        CheckMenuRadioItem(colors, base + DEV_COLOR, base + DEV_COLOR + ARRAYSIZE(kColorNames) - 1, base + DEV_COLOR + style.color, MF_BYCOMMAND);
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_POPUP | (g_wantWidget ? 0 : MF_GRAYED), (UINT_PTR)icons, T(L"Taskbar icon"));
        AppendMenuW(sub, MF_POPUP, (UINT_PTR)colors, T(L"Accent color"));
        std::wstring line = e->st.name + L":  " + StatusText(*e) + L"   [" + T(e->st.via) + L"]";
        AppendMenuW(m, MF_POPUP | (IsHidden(k) ? 0 : MF_CHECKED), (UINT_PTR)sub, line.c_str());
        keys.push_back(k);
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_REFRESH, T(L"Refresh now"));
    HMENU modes = CreatePopupMenu();
    AppendMenuW(modes, MF_STRING, ID_SHOW_ALL, T(L"All eligible devices"));
    AppendMenuW(modes, MF_STRING, ID_SHOW_LOWEST, T(L"Prioritize the lowest-battery device"));
    AppendMenuW(modes, MF_STRING, ID_ROTATE, T(L"Rotate one device at a time"));
    CheckMenuRadioItem(modes, ID_SHOW_ALL, ID_ROTATE, ID_SHOW_ALL + (UINT)g_deviceDisplay, MF_BYCOMMAND);
    AppendMenuW(modes, MF_SEPARATOR, 0, nullptr);
    if (g_deviceDisplay == DeviceDisplay::Lowest) {
        AppendMenuW(modes, MF_STRING, ID_LOWEST_THRESHOLD, T(L"Battery threshold..."));
        AppendMenuW(modes, MF_STRING, ID_LOWEST_LIMIT, T(L"Maximum devices..."));
    }
    AppendMenuW(modes, MF_STRING, ID_ROTATE_TIME, T(L"Rotation interval..."));
    AppendMenuW(m, MF_POPUP | (g_wantWidget ? 0 : MF_GRAYED), (UINT_PTR)modes, T(L"Device display mode"));
    HMENU display = CreatePopupMenu();
    HMENU themes = CreatePopupMenu();
    AppendMenuW(themes, MF_STRING, ID_THEME_CLASSIC, T(L"Classic"));
    AppendMenuW(themes, MF_STRING, ID_THEME_RING, T(L"OUDUO battery ring"));
    AppendMenuW(themes, MF_STRING, ID_THEME_COLOR, T(L"Color by device type"));
    CheckMenuRadioItem(themes, ID_THEME_CLASSIC, ID_THEME_COLOR, ID_THEME_CLASSIC + (UINT)g_theme, MF_BYCOMMAND);
    if (g_theme != TaskbarTheme::Ring) {
        AppendMenuW(themes, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(themes, MF_STRING | (g_stacked ? MF_CHECKED : 0), ID_STACKED, T(L"Icons above percentages (narrower)"));
    } else {
        AppendMenuW(themes, MF_SEPARATOR, 0, nullptr);
        HMENU sizes = CreatePopupMenu();
        for (UINT i = 0; i < ARRAYSIZE(kRingSizes); ++i)
            AppendMenuW(sizes, MF_STRING | (g_ringSize == kRingSizes[i] ? MF_CHECKED : 0), ID_RING_SCALE + i,
                        (std::to_wstring(kRingSizes[i]) + L"%").c_str());
        AppendMenuW(themes, MF_POPUP, (UINT_PTR)sizes, T(L"Ring size"));
        AppendMenuW(themes, MF_STRING, ID_RING_GAP, T(L"Ring spacing..."));
    }
    AppendMenuW(m, MF_POPUP | (g_wantWidget ? 0 : MF_GRAYED), (UINT_PTR)themes, T(L"Taskbar theme"));
    AppendMenuW(display, MF_STRING | (g_hideLastKnown ? MF_CHECKED : 0), ID_HIDE_LAST_KNOWN, T(L"Hide last known / asleep devices"));
    AppendMenuW(display, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(display, MF_STRING | (g_wantWidget ? MF_CHECKED : 0), ID_MODE_WIDGET, T(L"Show on the taskbar (icon + percentage)"));
    AppendMenuW(display, MF_STRING | (!g_wantWidget ? MF_CHECKED : 0), ID_MODE_TRAY, T(L"Show as tray icons"));
    CheckMenuRadioItem(display, ID_MODE_WIDGET, ID_MODE_TRAY, g_wantWidget ? ID_MODE_WIDGET : ID_MODE_TRAY, MF_BYCOMMAND);
    AppendMenuW(display, MF_STRING | (g_leftSpace ? MF_CHECKED : 0) | (g_wantWidget ? 0 : MF_GRAYED), ID_LEFT_SPACE, T(L"Show on the left of the main taskbar"));
    AppendMenuW(display, MF_STRING | (g_wantWidget && g_leftSpace ? 0 : MF_GRAYED), ID_LEFT_OFFSET, T(L"Horizontal offset (pixels)"));
    UINT bgFlags = MF_STRING | (g_widgetBackground ? MF_CHECKED : 0) | (g_wantWidget ? 0 : MF_GRAYED);
    AppendMenuW(display, bgFlags, ID_WIDGET_BACKGROUND, T(L"Background behind taskbar text (for transparent taskbars)"));
    // With more than one monitor: choose which taskbars show the widget (all, main only, or one monitor).
    auto monitors = widget::OtherMonitors();
    if (monitors.size() > 31) monitors.resize(31);
    if (!monitors.empty()) {
        HMENU sub = CreatePopupMenu();
        UINT f = MF_STRING | (g_wantWidget ? 0 : MF_GRAYED);
        AppendMenuW(sub, f, ID_MONITOR_ALL, T(L"All monitors"));
        AppendMenuW(sub, f, ID_MONITOR_MAIN, T(L"Main monitor only"));
        UINT checked = g_widgetMonitor == L"main" ? ID_MONITOR_MAIN : ID_MONITOR_ALL;
        bool found = g_widgetMonitor == L"all" || g_widgetMonitor == L"main";
        for (UINT i = 0; i < monitors.size(); i++) {
            AppendMenuW(sub, f, ID_MONITOR_FIRST + i, TF(L"{monitor} only", { { L"monitor", monitors[i].label } }).c_str());
            if (monitors[i].id == g_widgetMonitor) { checked = ID_MONITOR_FIRST + i; found = true; }
        }
        if (!found) {  // the chosen monitor is unplugged: the main taskbar shows the widget meanwhile
            AppendMenuW(sub, MF_STRING | MF_GRAYED, ID_MONITOR_FIRST + 31, T(L"Chosen monitor (not connected, shown on main)"));
            checked = ID_MONITOR_FIRST + 31;
        }
        CheckMenuRadioItem(sub, ID_MONITOR_ALL, ID_MONITOR_FIRST + 31, checked, MF_BYCOMMAND);
        AppendMenuW(display, MF_POPUP | (g_wantWidget ? 0 : MF_GRAYED), (UINT_PTR)sub, T(L"Show the widget on"));
    }
    AppendMenuW(m, MF_POPUP, (UINT_PTR)display, T(L"Display settings"));
    HMENU settings = CreatePopupMenu();
    // Language: automatic, every built-in or user-added language (in its own name), and a way to add one.
    i18n::Init();  // picks up language files added since the last time
    auto languages = i18n::Available();
    if (languages.size() > 64) languages.resize(64);
    {
        HMENU sub = CreatePopupMenu();
        AppendMenuW(sub, MF_STRING, ID_LANG_AUTO, T(L"Automatic (Windows language)"));
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        UINT checked = ID_LANG_AUTO;
        for (UINT i = 0; i < languages.size(); i++) {
            AppendMenuW(sub, MF_STRING, ID_LANG_FIRST + i, languages[i].name.c_str());
            if (!i18n::Choice().empty() && _wcsicmp(languages[i].code.c_str(), i18n::Choice().c_str()) == 0) checked = ID_LANG_FIRST + i;
        }
        CheckMenuRadioItem(sub, ID_LANG_AUTO, ID_LANG_FIRST + 63, checked, MF_BYCOMMAND);
        AppendMenuW(sub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(sub, MF_STRING, ID_LANG_ADD, T(L"Add your own language..."));
        AppendMenuW(settings, MF_POPUP, (UINT_PTR)sub, T(L"Language"));
    }
    if (dji::NeedsBinding()) AppendMenuW(settings, MF_STRING, ID_BIND_DJI, T(L"Enable DJI microphone battery readings"));
    AppendMenuW(settings, MF_STRING, ID_INTERVALS, T(L"Refresh intervals"));
    AppendMenuW(settings, MF_STRING | (g_pauseFullscreen ? MF_CHECKED : 0), ID_PAUSE_FULLSCREEN, T(L"Pause automatic refresh in fullscreen"));
    AppendMenuW(settings, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, T(L"Start with Windows"));
    AppendMenuW(m, MF_POPUP, (UINT_PTR)settings, T(L"Preferences"));
    AppendMenuW(m, MF_STRING, ID_REPORT, T(L"Request support for a device..."));
    AppendMenuW(m, MF_STRING, ID_SUPPORT, T(L"Support the project..."));
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ID_EXIT, T(L"Exit"));
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(g_hwnd);
    UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON | (i18n::Rtl() ? TPM_LAYOUTRTL : 0), pt.x, pt.y, 0,
                              g_hwnd, nullptr);
    PostMessageW(g_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
        case ID_BIND_DJI: {
            wchar_t exe[MAX_PATH]{};
            if (GetModuleFileNameW(nullptr, exe, MAX_PATH) && (INT_PTR)ShellExecuteW(g_hwnd, L"runas", exe, L"--bind-dji", nullptr, SW_SHOWNORMAL) <= 32)
                MessageBoxW(g_hwnd, T(L"Driver setup did not start."), L"DJI WinUSB", MB_OK);
            break;
        }
        case ID_INTERVALS:
            DialogBoxW(g_inst, L"REFRESH_INTERVALS", g_hwnd, IntervalDialog);
            break;
        case ID_PAUSE_FULLSCREEN:
            g_pauseFullscreen = !g_pauseFullscreen;
            SaveBoolSetting(L"PauseFullscreen", g_pauseFullscreen);
            SetEvent(g_refreshEvt);
            break;
        case ID_REFRESH:
            InterlockedExchange(&g_manualRefreshPending, 1);
            SetEvent(g_refreshEvt);
            break;
        case ID_AUTOSTART: SetAutostart(!AutostartEnabled()); break;
        case ID_HIDE_LAST_KNOWN: SetHideLastKnown(!g_hideLastKnown); break;
        case ID_WIDGET_BACKGROUND: SetWidgetBackground(!g_widgetBackground); break;
        case ID_MONITOR_ALL: SetWidgetMonitor(L"all"); break;
        case ID_LANG_AUTO: SetLanguage(L""); break;
        case ID_LANG_ADD: i18n::OpenUserFolder(); break;
        case ID_MONITOR_MAIN: SetWidgetMonitor(L"main"); break;
        case ID_SHOW_ALL: case ID_SHOW_LOWEST: case ID_ROTATE:
            g_deviceDisplay = (DeviceDisplay)(cmd - ID_SHOW_ALL);
            SaveNumber(L"DeviceDisplay", (DWORD)g_deviceDisplay);
            UpdateWidget();
            break;
        case ID_LOWEST_THRESHOLD: case ID_LOWEST_LIMIT: {
            bool threshold = cmd == ID_LOWEST_THRESHOLD;
            int& setting = threshold ? g_lowestThreshold : g_lowestLimit;
            NumberOption n{threshold ? L"Battery threshold..." : L"Maximum devices...",
                threshold ? L"Show below (%) 1-100. Leave blank for any level." : L"Maximum devices (1-999). Leave blank for one.",
                setting, 1, threshold ? 100 : 999, true};
            if (EditNumber(n)) {
                setting = n.value;
                SaveNumber(threshold ? L"LowestThreshold" : L"LowestLimit", setting);
                UpdateWidget();
            }
            break;
        }
        case ID_ROTATE_TIME: {
            NumberOption n{L"Rotation interval...", L"Seconds per device (1-300)", (int)g_rotateSeconds, 1, 300, false};
            if (EditNumber(n)) {
                g_rotateSeconds = n.value;
                SaveNumber(L"RotateSeconds", g_rotateSeconds);
                if (g_rotating) SetTimer(g_hwnd, TIMER_ROTATE, g_rotateSeconds * 1000, nullptr);
                UpdateWidget();
            }
            break;
        }
        case ID_RING_GAP: {
            NumberOption n{L"Ring spacing", L"Gap (0-128 DIP). Leave blank for taskbar spacing.", g_ringGap, 0, 128, true};
            if (EditNumber(n)) {
                g_ringGap = n.value;
                SaveNumber(L"RingGap", (DWORD)g_ringGap);
                widget::SetRingLayout(g_ringSize, g_ringGap);
            }
            break;
        }
        case ID_LEFT_OFFSET:
            DialogBoxW(g_inst, L"LEFT_OFFSET", g_hwnd, OffsetDialog);
            break;
        case ID_LEFT_SPACE:
            g_leftSpace = !g_leftSpace;
            SaveBoolSetting(L"LeftTaskbarSpace", g_leftSpace);
            widget::SetLeftPosition(g_leftSpace, (int)g_leftOffset);
            break;
        case ID_THEME_CLASSIC: case ID_THEME_RING: case ID_THEME_COLOR: {
            DWORD value = cmd - ID_THEME_CLASSIC;
            g_theme = (TaskbarTheme)value;
            widget::SetStacked(g_theme != TaskbarTheme::Ring && g_stacked);
            RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarTheme", REG_DWORD, &value, sizeof(value));
            widget::SetRingLayout(g_theme == TaskbarTheme::Ring ? g_ringSize : 0, g_ringGap);
            UpdateWidget();
            break;
        }
        case ID_STACKED: SetStacked(!g_stacked); break;
        case ID_MODE_WIDGET: SetMode(true); break;
        case ID_MODE_TRAY: SetMode(false); break;
        case ID_SUPPORT: ShellExecuteW(nullptr, L"open", L"https://github.com/ssigpoy/Wireless-Device-Battery-Monitor-Multi-language-ver-", nullptr, nullptr, SW_SHOWNORMAL); break;
        case ID_REPORT: report::Show(g_inst, g_hwnd); break;
        case ID_EXIT: DestroyWindow(g_hwnd); break;
        default:
            if (cmd >= ID_RING_SCALE && cmd < ID_RING_SCALE + ARRAYSIZE(kRingSizes)) {
                g_ringSize = kRingSizes[cmd - ID_RING_SCALE];
                RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, L"RingSize", REG_DWORD, &g_ringSize, sizeof(g_ringSize));
                widget::SetRingLayout(g_ringSize, g_ringGap);
            } else if (cmd >= ID_LANG_FIRST && cmd < ID_LANG_FIRST + languages.size()) {
                SetLanguage(languages[cmd - ID_LANG_FIRST].code);
            } else if (cmd >= ID_MONITOR_FIRST && cmd < ID_MONITOR_FIRST + monitors.size()) {
                SetWidgetMonitor(monitors[cmd - ID_MONITOR_FIRST].id);
            } else if (cmd >= ID_DEVICE_FIRST && cmd < ID_DEVICE_FIRST + keys.size() * DEV_STRIDE) {
                std::wstring key = keys[(cmd - ID_DEVICE_FIRST) / DEV_STRIDE];
                UINT action = (cmd - ID_DEVICE_FIRST) % DEV_STRIDE;
                if ((action >= DEV_ICON && action < DEV_ICON + ARRAYSIZE(kIconNames)) ||
                    (action >= DEV_COLOR && action < DEV_COLOR + ARRAYSIZE(kColorNames))) {
                    auto& style = StyleFor(key);
                    if (action >= DEV_COLOR) style.color = action - DEV_COLOR;
                    else style.icon = action - DEV_ICON;
                    DWORD data = style.icon | (style.color << 16);
                    RegSetKeyValueW(HKEY_CURRENT_USER, kStyleKey, key.c_str(), REG_DWORD, &data, sizeof(data));
                    auto entry = g_entries.find(key);
                    if (entry != g_entries.end()) ApplyEntry(entry->second);
                    UpdateWidget();
                    break;
                }
                switch (action) {
                    case DEV_THRESHOLD: {
                        auto& style = StyleFor(key);
                        NumberOption n{L"Show below battery level...", L"Show below (%) 1-100. Leave blank to always show.",
                                       style.below ? (int)style.below : -1, 1, 100, true};
                        if (EditNumber(n)) {
                            style.below = n.value < 0 ? 0 : n.value;
                            RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\WirelessBattery\\Thresholds", key.c_str(),
                                            REG_DWORD, &style.below, sizeof(style.below));
                            auto entry = g_entries.find(key);
                            if (entry != g_entries.end()) ApplyEntry(entry->second);
                            UpdatePlaceholder();
                            UpdateWidget();
                        }
                        break;
                    }
                    case DEV_TOGGLE: ToggleHidden(key); break;
                    case DEV_LEFT:   MoveEntry(key, -1); break;
                    case DEV_RIGHT:  MoveEntry(key, +1); break;
                }
            }
    }
}

// ---- worker thread ----------------------------------------------------------------------------

// `--demo`: one sample device of every brand instead of real ones, for screenshots and for checking the
// brand colors without owning the hardware. Keys, vendor ids and names are mixed on purpose, so every way
// of recognising a brand gets used.
bool g_demo = false;

std::vector<DeviceStatus> DemoDevices() {
    auto make = [](const wchar_t* key, const wchar_t* name, DeviceKind kind, int pct, unsigned short vid, bool charging) {
        DeviceStatus s;
        s.key = key;
        s.name = name;
        s.kind = kind;
        s.percent = pct;
        s.vid = vid;
        s.charging = charging;
        s.via = L"demo";
        return s;
    };
    return {
        make(L"razer:demo", L"Razer DeathAdder V3 Pro", DeviceKind::Mouse, 78, 0x1532, false),
        make(L"demo:logi", L"Logitech G PRO X 2 LIGHTSPEED", DeviceKind::Headset, 64, 0x046D, false),
        make(L"steelseries:demo", L"SteelSeries Arctis Nova 7", DeviceKind::Headset, 55, 0, false),
        make(L"hsc:1b1c:0a6b", L"Corsair HS80 RGB Wireless", DeviceKind::Headset, 81, 0x1B1C, false),
        make(L"hyperx:demo", L"HyperX Cloud III Wireless", DeviceKind::Headset, 47, 0, false),
        make(L"rog:demo", L"ROG Harpe Ace", DeviceKind::Mouse, 90, 0, false),
        make(L"zowie:demo", L"ZOWIE EC2-CW", DeviceKind::Mouse, 66, 0x04A5, false),
        make(L"bt:demo-ps", L"Wireless Controller", DeviceKind::Gamepad, 38, 0x054C, false),
        make(L"xbox:demo", L"Xbox Wireless Controller", DeviceKind::Gamepad, 72, 0x045E, false),
        make(L"bt:demo-buds", L"Galaxy Buds3 Pro", DeviceKind::Headset, 59, 0, false),
        make(L"airpods:demo", L"AirPods Pro", DeviceKind::Headset, 85, 0, false),
        make(L"jabra:demo", L"Jabra Evolve2 65", DeviceKind::Headset, 23, 0x0B0E, false),
        make(L"jbl:demo", L"JBL Quantum 910", DeviceKind::Headset, 70, 0x0ECB, false),
        make(L"coolermaster:demo", L"Cooler Master MM712", DeviceKind::Mouse, 12, 0x2516, false),
        make(L"steam:demo", L"Steam Controller", DeviceKind::Gamepad, 50, 0x28DE, true),
        make(L"bt:demo-plain", L"Bluetooth Headphones", DeviceKind::Headset, 100, 0, false),
    };
}

bool ForegroundIsFullscreen() {
    HWND wnd = GetForegroundWindow();
    if (!wnd || wnd == GetShellWindow() || IsIconic(wnd)) return false;
    wchar_t cls[64]{};
    GetClassNameW(wnd, cls, ARRAYSIZE(cls));
    if (wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 || wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) return false;
    RECT client{};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetClientRect(wnd, &client) ||
        !GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTONULL), &monitor)) return false;
    POINT origin{0, 0};
    if (!ClientToScreen(wnd, &origin)) return false;
    OffsetRect(&client, origin.x, origin.y);
    const RECT& screen = monitor.rcMonitor;
    return client.left <= screen.left && client.top <= screen.top &&
           client.right >= screen.right && client.bottom >= screen.bottom;
}

// Publish available readings before slower drivers finish. Only the final snapshot removes devices.
void PostEarlyResults(const std::vector<DeviceStatus>& readings) {
    auto* v = new std::vector<DeviceStatus>(readings);
    if (!PostMessageW(g_hwnd, WM_RESULTS, 1, (LPARAM)v)) delete v;
}

DWORD WINAPI Worker(LPVOID) {
    // At sign-in a USB receiver may enumerate before its wireless link is ready.
    constexpr DWORD startupPollDelays[] = { 3000, 7000, 15000 };
    size_t startupPoll = 0;
    HANDLE events[2] = { g_stopEvt, g_refreshEvt };
    for (;;) {
        bool manualRefresh = InterlockedExchange(&g_manualRefreshPending, 0) != 0;
        if (!manualRefresh && g_pauseFullscreen && ForegroundIsFullscreen()) {
            // Skip this scan and wait for the next ordinary refresh.
            if (WaitForMultipleObjects(2, events, FALSE, intervals::scan.value.load() * 1000) == WAIT_OBJECT_0) return 0;
            continue;
        }
        auto* v = new std::vector<DeviceStatus>(g_demo ? DemoDevices() : PollAllDevices(manualRefresh, PostEarlyResults));
        if (!PostMessageW(g_hwnd, WM_RESULTS, 0, (LPARAM)v)) delete v;
        DWORD delay = intervals::scan.value.load() * 1000;
        if (startupPoll < ARRAYSIZE(startupPollDelays)) delay = startupPollDelays[startupPoll++];
        if (WaitForMultipleObjects(2, events, FALSE, delay) == WAIT_OBJECT_0) return 0;
    }
}

void RefreshSoon(UINT ms) { SetTimer(g_hwnd, TIMER_DEBOUNCE, ms, nullptr); }

LRESULT CALLBACK WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_taskbarCreatedMsg && msg != 0) {  // Explorer restarted
        widget::Destroy();
        g_useWidget = false;
        ReAddAll();
        Reconcile();
        return 0;
    }
    switch (msg) {
        case WM_RESULTS: {
            auto* v = reinterpret_cast<std::vector<DeviceStatus>*>(lp);
            OnResults(*v, wp == 0);
            delete v;
            return 0;
        }
        case WM_TRAY:
            switch (LOWORD(lp)) {
                case WM_CONTEXTMENU:
                case NIN_SELECT:
                case NIN_KEYSELECT: ShowMenu(); break;
            }
            return 0;
        case WM_WIDGET_CLICK:
            ShowMenu();
            return 0;
        case WM_ENDSESSION:  // sign-out / shutdown / installer restart manager
            if (wp) DestroyWindow(h);
            return 0;
        case WM_DEVICECHANGE:
            if (wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) RefreshSoon(2500);
            return TRUE;
        case WM_POWERBROADCAST:
            if (wp == PBT_APMRESUMEAUTOMATIC) RefreshSoon(5000);
            return TRUE;
        case WM_TIMER:
            if (wp == TIMER_DEBOUNCE) { KillTimer(h, TIMER_DEBOUNCE); SetEvent(g_refreshEvt); }
            if (wp == TIMER_ROTATE && g_rotating) UpdateWidget(true);
            if (wp == TIMER_WIDGET) Reconcile();
            return 0;
        case WM_SETTINGCHANGE:
            if (lp && !lstrcmpW((LPCWSTR)lp, L"ImmersiveColorSet")) {
                bool light = ReadLightTaskbar();
                if (light != g_lightTaskbar) { g_lightTaskbar = light; ApplyMenuTheme(light); RedrawAll(); widget::SetLightTheme(light); }
            }
            return 0;
        case WM_DESTROY:
            KillTimer(h, TIMER_ROTATE);
            KillTimer(h, TIMER_WIDGET);
            widget::Destroy();
            SetEvent(g_stopEvt);
            if (g_worker) WaitForSingleObject(g_worker, 5000);
            for (auto& [k, e] : g_entries) {
                if (e.added) TrayDelete(e.uid);
                if (e.icon) DestroyIcon(e.icon);
            }
            if (g_placeholder) TrayDelete(PLACEHOLDER_ID);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

// `WirelessBattery.exe --list` prints what it finds, `--dump` every HID collection.
int ListToConsole(bool dump) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!out || out == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    auto write = [&](const std::wstring& s) {
        int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
        std::string u(n, 0);
        WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), u.data(), n, nullptr, nullptr);
        DWORD w;
        WriteFile(out, u.data(), (DWORD)u.size(), &w, nullptr);
    };
    if (dump) {
        // Also saved to a file: PowerShell does not wait for this windowed exe, so console output can end up
        // after the prompt or get lost, and a double-click has no console at all.
        std::wstring text = DumpHidCollections();
        wchar_t path[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, path);
        wcscat_s(path, L"WirelessBattery-dump.txt");
        HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::wstring crlf;
            for (wchar_t ch : text) crlf += ch == L'\n' ? std::wstring(L"\r\n") : std::wstring(1, ch);
            int n = WideCharToMultiByte(CP_UTF8, 0, crlf.c_str(), (int)crlf.size(), nullptr, 0, nullptr, nullptr);
            std::string u = "\xEF\xBB\xBF" + std::string(n, 0);  // UTF-8 byte order mark, so Notepad shows it right
            WideCharToMultiByte(CP_UTF8, 0, crlf.c_str(), (int)crlf.size(), u.data() + 3, n, nullptr, nullptr);
            DWORD w;
            WriteFile(f, u.data(), (DWORD)u.size(), &w, nullptr);
            CloseHandle(f);
        }
        if (out && out != INVALID_HANDLE_VALUE) {
            write(text);
            write(std::wstring(L"\nAlso saved to ") + path + L"\n");
        } else {
            ShellExecuteW(nullptr, L"open", path, nullptr, nullptr, SW_SHOWNORMAL);  // no console: show the file
        }
        return 0;
    }
    auto list = PollAllDevices();
    if (list.empty()) write(L"No devices with battery info found.\n");
    for (auto& s : list) {
        Accent accent = BrandOf(s);
        std::wstring line = s.name + L"  [" + s.via + L"]  " +
                            (accent != Accent::None ? L"{" + std::wstring(StyleOf(accent).name) + L"}  " : L"");
        if (!s.connected) line += L"off / not connected";
        else if (s.asleep) line += L"asleep";
        else if (!s.levelText.empty()) line += s.levelText;
        else if (s.percent >= 0) line += std::to_wstring(s.percent) + L"%";
        else line += L"unknown";
        if (!s.detail.empty()) line += L" (" + s.detail + L")";
        if (s.charging) line += L", charging";
        if (s.millivolts) line += L", " + std::to_wstring(s.millivolts) + L" mV";
        write(line + L"   (" + s.key + L")\n");
    }
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmdLine, int) {
    if (cmdLine && wcscmp(cmdLine, L"--bind-dji") == 0) {
        DWORD status = dji::BindReceiver();
        wchar_t text[512]{};
        FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, status, 0, text, ARRAYSIZE(text), nullptr);
        std::wstring message = L"DJI Wireless Mic Rx (MI_06)\n" + std::to_wstring(status) + L"  " + text;
        MessageBoxW(nullptr, message.c_str(), L"DJI WinUSB", MB_OK);
        return (int)status;
    }
    if (cmdLine && wcsstr(cmdLine, L"--list")) return ListToConsole(false);
    if (cmdLine && wcsstr(cmdLine, L"--dump")) return ListToConsole(true);
    if (cmdLine && wcsstr(cmdLine, L"--report")) {  // the "Request support for a device" window on its own
        i18n::Init();
        report::Show(inst, nullptr);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (report::PreTranslate(&msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return 0;
    }
    if (cmdLine && wcsstr(cmdLine, L"--quit")) {  // used by the installer before upgrading/uninstalling
        if (HWND w = FindWindowW(L"WirelessBatteryWnd", nullptr)) {
            PostMessageW(w, WM_CLOSE, 0, 0);
            for (int i = 0; i < 50 && FindWindowW(L"WirelessBatteryWnd", nullptr); i++) Sleep(100);
        }
        return 0;
    }
    g_inst = inst;
    g_demo = cmdLine && wcsstr(cmdLine, L"--demo");

    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\WirelessBatteryTray");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    g_lightTaskbar = ReadLightTaskbar();
    ApplyMenuTheme(g_lightTaskbar);
    g_taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"WirelessBatteryWnd";
    RegisterClassExW(&wc);
    // A hidden top-level window (not message-only) so it receives the TaskbarCreated broadcast.
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, kAppName, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_hwnd) return 1;

    DEV_BROADCAST_DEVICEINTERFACE_W filter{ sizeof(filter) };
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_DEVINTERFACE_HID;
    HDEVNOTIFY notify = RegisterDeviceNotificationW(g_hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

    g_refreshEvt = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_stopEvt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_wantWidget = LoadWidgetMode();
    g_hideLastKnown = LoadHideLastKnown();
    g_widgetBackground = LoadWidgetBackground();
    DWORD offsetSize = sizeof(g_leftOffset);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"LeftOffsetPixels", RRF_RT_REG_DWORD, nullptr, &g_leftOffset, &offsetSize);
    if (g_leftOffset > 65535) g_leftOffset = 0;
    for (auto setting : kIntervals) {
        DWORD value = 0, size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, setting->key, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
            value >= 1 && value <= setting->maximum) setting->value = value;
    }
    g_pauseFullscreen = LoadBoolSetting(L"PauseFullscreen", false);
    g_leftSpace = LoadBoolSetting(L"LeftTaskbarSpace", false);
    widget::SetLeftPosition(g_leftSpace, (int)g_leftOffset);
    DWORD mode = 0, bytes = sizeof(mode);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"DeviceDisplay", RRF_RT_REG_DWORD, nullptr, &mode, &bytes) == ERROR_SUCCESS && mode <= 2)
        g_deviceDisplay = (DeviceDisplay)mode;
    auto readOptionalLimit = [](const wchar_t* key, DWORD maximum) {
        DWORD value = 0, size = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, key, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS &&
            value >= 1 && value <= maximum) return (int)value;
        return -1;
    };
    g_lowestThreshold = readOptionalLimit(L"LowestThreshold", 100);
    g_lowestLimit = readOptionalLimit(L"LowestLimit", 999);
    DWORD seconds = 0;
    bytes = sizeof(seconds);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"RotateSeconds", RRF_RT_REG_DWORD, nullptr, &seconds, &bytes) == ERROR_SUCCESS && seconds >= 1 && seconds <= 300)
        g_rotateSeconds = seconds;
    DWORD theme = 0, size = sizeof(theme);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"TaskbarTheme", RRF_RT_REG_DWORD, nullptr, &theme, &size);
    if (theme <= (DWORD)TaskbarTheme::Color) g_theme = (TaskbarTheme)theme;
    DWORD scale = 0;
    size = sizeof(scale);
    RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"RingSize", RRF_RT_REG_DWORD, nullptr, &scale, &size);
    DWORD gap = 0, gapSize = sizeof(gap);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, L"RingGap", RRF_RT_REG_DWORD, nullptr, &gap, &gapSize) == ERROR_SUCCESS && gap <= 128)
        g_ringGap = (int)gap;
    for (DWORD preset : kRingSizes) if (scale == preset) g_ringSize = preset;
    widget::SetRingLayout(g_theme == TaskbarTheme::Ring ? g_ringSize : 0, g_ringGap);
    g_stacked = LoadStacked();
    widget::SetStacked(g_theme != TaskbarTheme::Ring && g_stacked);
    widget::SetBackground(g_widgetBackground);  // remembered by the widget across re-creation
    i18n::Init();
    g_widgetMonitor = LoadWidgetMonitor();
    widget::SetMonitorChoice(g_widgetMonitor);
    LoadHidden();
    LoadOrder();
    Reconcile();
    UpdatePlaceholder();  // something to click on until the first poll finishes
    SetTimer(g_hwnd, TIMER_WIDGET, intervals::layout.value.load() * 1000, nullptr);
    g_worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (report::PreTranslate(&m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    // drain results posted after shutdown started
    while (PeekMessageW(&m, nullptr, WM_RESULTS, WM_RESULTS, PM_REMOVE)) delete reinterpret_cast<std::vector<DeviceStatus>*>(m.lParam);
    if (notify) UnregisterDeviceNotification(notify);
    if (g_worker) CloseHandle(g_worker);
    ReleaseMutex(mutex);
    return 0;
}
