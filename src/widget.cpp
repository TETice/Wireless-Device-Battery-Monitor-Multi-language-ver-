#include "widget.h"
#include "device_icons.h"
#include "refresh_intervals.h"

#include "i18n.h"

#include <commctrl.h>
#include <uiautomation.h>
#include <windowsx.h>
#include <algorithm>
#include <climits>
#include <cmath>

namespace {

HWND g_wnd, g_taskbar, g_tip, g_notify, g_rebar;
UINT g_clickMsg;
bool g_light, g_hover;
bool g_background;  // opaque rounded plate behind the text, for transparent / restyled taskbars
bool g_patrioticMode;  // 在电量组件上显示华为标志和水印
bool g_stacked;     // icon above the percentage (menu option, PR #525)
bool g_batteryRing; // 用圆环、设备图标和数字显示电量
int g_ouduoScale = 100;
int g_ringGap = -1;  // 负值沿用本地圆环默认间距
bool g_vertical;    // the primary taskbar is docked left or right: one block per device, stacked (PR #321)
std::vector<WidgetItem> g_items;
std::vector<RECT> g_hitAreas;
std::wstring g_tipText;
RECT g_lastTray{}, g_lastBar{}, g_lastWidgets{};
int g_lastW = -1, g_lastDpi = 0, g_lastLeft = -1;
SIZE g_size{};
HINSTANCE g_inst;

// Copies of the strip on secondary-monitor taskbars (Shell_SecondaryTrayWnd), so the levels stay visible
// while a game runs fullscreen on the main screen. Same drawing, same click and tooltip; each one sits
// left of its taskbar's clock. The primary strip above is unchanged, and with one monitor none exist.
struct Mirror {
    HWND bar = nullptr, wnd = nullptr;
    bool hover = false;
    SIZE size{};
    int dpi = 0;
    int lastLeft = INT_MIN;  // client x it was last placed at; INT_MIN = not placed (hidden)
    std::vector<RECT> hitAreas;
};
std::vector<Mirror> g_mirrors;
// Which taskbars show the strip: "all", "main", or one monitor's id (MonitorId), e.g. only monitor 3.
// With one monitor chosen, the primary strip is hidden; if that monitor is not connected, the primary
// strip is shown instead so the levels never disappear.
std::wstring g_choice = L"all";
bool g_primaryHidden = false;
HWND g_dpiBar;  // while a mirror is painted or placed, Px() uses its taskbar's DPI

const wchar_t* kClass = L"WirelessBatteryWidget";

int Dpi() {
    HWND bar = g_dpiBar ? g_dpiBar : g_taskbar;
    UINT d = bar ? GetDpiForWindow(bar) : 0;
    return d ? (int)d : 96;
}
int Px(int v) { return MulDiv(v, Dpi(), 96); }

// Windows 11 puts the Widgets (weather) button right next to the tray when the taskbar is
// left-aligned (start-aligned on right-to-left Windows). It is XAML, so only UI Automation knows
// where it is. The element is looked up once per taskbar; its rectangle is re-read every few
// seconds because the weather text changes its width.
//
// UI Automation calls go to Explorer and wait for its UI thread, while our widget is a child window
// of the taskbar, so Explorer in turn waits for our UI thread whenever it lays out or sends input to
// the widget. Making those calls from our UI thread deadlocks both: Explorer is reported hung
// ("Cross-process", waiting on WirelessBattery.exe) and restarted, again and again. So the lookup
// runs on its own thread, which owns no windows, and the UI thread only reads the last rectangle.
SRWLOCK g_wbLock = SRWLOCK_INIT;
RECT g_wbRect{};             // last Widgets button rectangle (screen), empty when unknown
HWND g_wbRectBar;            // taskbar g_wbRect was found in (guarded by g_wbLock)
HWND g_wbTaskbar;            // taskbar to search, null while there is no widget (guarded by g_wbLock)
HANDLE g_wbWake;             // auto-reset: wakes the lookup thread early

// Where a Windows 11 secondary taskbar's clock and task buttons are. Its XAML has no child windows for
// them, so the same lookup thread reads them with UI Automation (the clock has AutomationId
// "SystemTrayIcon", task buttons class "Taskbar.TaskListButtonAutomationPeer"; found by PR #107).
struct Span {
    HWND bar = nullptr;
    bool measured = false;   // UI Automation answered for this taskbar
    bool hasClock = false;   // the clock can be turned off on secondary taskbars
    int clockLeft = 0;       // screen x
    bool hasTasks = false;
    int tasksRight = 0;      // right edge of the last task button left of the clock (screen x)
};
std::vector<Span> g_spans;   // guarded by g_wbLock
bool g_fixedLeft;
int g_leftOffset;  // client pixels from the left edge of the primary taskbar
bool g_wbMirrors;            // guarded by g_wbLock: measure secondary taskbars too

IUIAutomationCondition* StringCondition(IUIAutomation* uia, PROPERTYID prop, const wchar_t* value) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(value);
    IUIAutomationCondition* c = nullptr;
    if (v.bstrVal) uia->CreatePropertyCondition(prop, v, &c);
    VariantClear(&v);
    return c;
}

Span MeasureSpan(IUIAutomation* uia, HWND bar) {
    Span s;
    s.bar = bar;
    RECT br{};
    IUIAutomationElement* root = nullptr;
    if (!GetWindowRect(bar, &br) || FAILED(uia->ElementFromHandle(bar, &root)) || !root) return s;
    s.measured = true;
    auto inBar = [&](const RECT& r) { return r.right > r.left && r.left >= br.left && r.right <= br.right; };
    if (IUIAutomationCondition* clock = StringCondition(uia, UIA_AutomationIdPropertyId, L"SystemTrayIcon")) {
        IUIAutomationElementArray* all = nullptr;
        int n = 0;
        if (SUCCEEDED(root->FindAll(TreeScope_Descendants, clock, &all)) && all && SUCCEEDED(all->get_Length(&n)))
            for (int i = 0; i < n; i++) {  // leftmost of the clock area's buttons
                IUIAutomationElement* el = nullptr;
                RECT r{};
                if (SUCCEEDED(all->GetElement(i, &el)) && el && SUCCEEDED(el->get_CurrentBoundingRectangle(&r)) && inBar(r) &&
                    (!s.hasClock || r.left < s.clockLeft)) {
                    s.clockLeft = r.left;
                    s.hasClock = true;
                }
                if (el) el->Release();
            }
        if (all) all->Release();
        clock->Release();
    }
    if (IUIAutomationCondition* task = StringCondition(uia, UIA_ClassNamePropertyId, L"Taskbar.TaskListButtonAutomationPeer")) {
        IUIAutomationElementArray* all = nullptr;
        int n = 0;
        if (SUCCEEDED(root->FindAll(TreeScope_Descendants, task, &all)) && all && SUCCEEDED(all->get_Length(&n)))
            for (int i = 0; i < n; i++) {
                IUIAutomationElement* el = nullptr;
                RECT r{};
                if (SUCCEEDED(all->GetElement(i, &el)) && el && SUCCEEDED(el->get_CurrentBoundingRectangle(&r)) && inBar(r) &&
                    (!s.hasClock || r.right <= s.clockLeft) && (!s.hasTasks || r.right > s.tasksRight)) {
                    s.tasksRight = r.right;
                    s.hasTasks = true;
                }
                if (el) el->Release();
            }
        if (all) all->Release();
        task->Release();
    }
    root->Release();
    return s;
}

bool IsXamlTaskbar(HWND bar) {
    return FindWindowExW(bar, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr) != nullptr;
}

DWORD WINAPI WidgetsButtonThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUIAutomation* uia = nullptr;
    IUIAutomationElement* btn = nullptr;
    HWND btnBar = nullptr;
    for (;;) {
        WaitForSingleObject(g_wbWake, btnBar ? intervals::geometry.value.load() * 1000 : INFINITE);  // no widget (tray-icon mode): sleep until one
        AcquireSRWLockShared(&g_wbLock);
        HWND bar = g_wbTaskbar;
        ReleaseSRWLockShared(&g_wbLock);
        if (btn && bar != btnBar) { btn->Release(); btn = nullptr; }
        btnBar = bar;
        RECT r{};
        if (bar && IsWindow(bar)) {
            if (!uia)
                CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), (void**)&uia);
            if (uia && !btn) {
                IUIAutomationElement* root = nullptr;
                IUIAutomationCondition* cond = nullptr;
                VARIANT id;
                VariantInit(&id);
                id.vt = VT_BSTR;
                id.bstrVal = SysAllocString(L"WidgetsButton");
                if (SUCCEEDED(uia->ElementFromHandle(bar, &root)) && root &&
                    SUCCEEDED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, id, &cond)) && cond)
                    root->FindFirst(TreeScope_Descendants, cond, &btn);
                VariantClear(&id);
                if (cond) cond->Release();
                if (root) root->Release();
            }
            if (btn && FAILED(btn->get_CurrentBoundingRectangle(&r))) {
                btn->Release();  // stale (Widgets turned off, Explorer restarted): look it up again next time
                btn = nullptr;
                r = {};
            }
        }
        AcquireSRWLockShared(&g_wbLock);
        bool mirrors = g_wbMirrors;
        ReleaseSRWLockShared(&g_wbLock);
        std::vector<Span> spans;
        if (bar && mirrors && uia)
            for (HWND t = FindWindowExW(nullptr, nullptr, L"Shell_SecondaryTrayWnd", nullptr); t;
                 t = FindWindowExW(nullptr, t, L"Shell_SecondaryTrayWnd", nullptr))
                if (IsXamlTaskbar(t)) spans.push_back(MeasureSpan(uia, t));  // Windows 10 bars have real child windows
        AcquireSRWLockExclusive(&g_wbLock);
        if (bar && g_wbTaskbar == bar) {  // drop a result for a taskbar we no longer sit on
            g_wbRect = r;
            g_wbRectBar = bar;
        }
        g_spans = std::move(spans);
        ReleaseSRWLockExclusive(&g_wbLock);
    }
}

// Points the lookup thread at `taskbar` (null to idle it), starting the thread on first use.
// The last rectangle is kept for its taskbar, so switching from tray-icon back to taskbar mode on the
// same taskbar steps past the Widgets button straight away instead of after the next lookup.
void WatchWidgetsButton(HWND taskbar) {
    AcquireSRWLockExclusive(&g_wbLock);
    g_wbTaskbar = taskbar;
    ReleaseSRWLockExclusive(&g_wbLock);
    if (!g_wbWake) {
        g_wbWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE t = g_wbWake ? CreateThread(nullptr, 0, WidgetsButtonThread, nullptr, 0, nullptr) : nullptr;
        if (t) CloseHandle(t);
    }
    if (g_wbWake) SetEvent(g_wbWake);
}

// Never blocks: returns what the lookup thread last found on the current taskbar.
RECT WidgetsButtonRect() {
    AcquireSRWLockShared(&g_wbLock);
    RECT r = g_wbRectBar && g_wbRectBar == g_wbTaskbar ? g_wbRect : RECT{};
    ReleaseSRWLockShared(&g_wbLock);
    return r;
}

void ApplyTipTheme() {
    if (!g_tip) return;
    using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    static auto setTheme = ux ? (SetWindowThemeFn)GetProcAddress(ux, "SetWindowTheme") : nullptr;
    if (setTheme) {
        setTheme(g_tip, g_light ? L"Explorer" : L"DarkMode_Explorer", nullptr);
        SendMessageW(g_tip, WM_THEMECHANGED, 0, 0);
    }
}

wchar_t Glyph(DeviceKind k, bool bluetooth) {
    switch (k) {
        case DeviceKind::Speaker: return 0xE7F5;  // Speakers
        case DeviceKind::Microphone: return 0xE720;  // Microphone
        case DeviceKind::Headset:  return 0xE7F6;  // Headphone
        case DeviceKind::Mouse:    return 0xE962;  // Mouse
        case DeviceKind::Keyboard: return 0xE765;  // KeyboardClassic
        case DeviceKind::Gamepad:  return 0xE7FC;  // Game
        case DeviceKind::Phone:    return 0xE8EA;  // CellPhone
        default:                   return bluetooth ? 0xE702 : 0xE772;  // Bluetooth / Devices
    }
}
constexpr wchar_t kBatteryUnknown = 0xE996;  // shown when there is nothing to display

// Creates a font, falling back when the preferred face is not installed (GDI would silently substitute).
HFONT MakeFont(int px, int weight, const wchar_t* face, const wchar_t* fallback, int fallbackPx = 0) {
    for (const wchar_t* f : { face, fallback }) {
        int h_px = (f == fallback && fallbackPx > 0) ? fallbackPx : px;
        HFONT h = CreateFontW(-h_px, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                              CLEARTYPE_QUALITY, DEFAULT_PITCH, f);
        HDC dc = CreateCompatibleDC(nullptr);
        HGDIOBJ o = SelectObject(dc, h);
        wchar_t got[LF_FACESIZE] = {};
        GetTextFaceW(dc, LF_FACESIZE, got);
        SelectObject(dc, o);
        DeleteDC(dc);
        if (!_wcsicmp(got, f) || f == fallback) return h;
        DeleteObject(h);
    }
    return nullptr;
}

// Grayscale coverage mask of a string, cropped to its ink bounds.
using device_icons::Mask;

// Two filled, tapered strokes meet at the bolt's central step.
Mask ChargingBolt() {
    Mask m;
    m.w = Px(8);
    m.h = Px(12);
    m.a.assign(m.w * m.h, 0);
    for (int y = 0; y < m.h; ++y) {
        for (int x = 0; x < m.w; ++x) {
            int coverage = 0;
            for (int sample = 0; sample < 4; ++sample) {
                double t = (y + (sample + 0.5) / 4) / m.h;
                double left = t < 0.5 ? 0.58 - 1.16 * t : 0.46 - 0.64 * (t - 0.5);
                double right = t < 0.5 ? 0.90 - 0.64 * t : 1.0 - 1.72 * (t - 0.5);
                double width = std::min(x + 1.0, right * m.w) - std::max((double)x, left * m.w);
                coverage += (int)(std::max(0.0, width) * 255 + 0.5);
            }
            m.a[y * m.w + x] = (BYTE)(coverage / 4);
        }
    }
    return m;
}

Mask RenderMask(const std::wstring& s, HFONT font, bool darkOnLight) {
    Mask m;
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ of = SelectObject(dc, font);
    SIZE sz;
    GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
    int W = sz.cx + 8, H = sz.cy + 8;
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ ob = SelectObject(dc, bmp);
    memset(bits, darkOnLight ? 0xFF : 0x00, (size_t)W * H * 4);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, darkOnLight ? RGB(0, 0, 0) : RGB(255, 255, 255));
    TextOutW(dc, 4, 4, s.c_str(), (int)s.size());
    GdiFlush();
    auto* p = static_cast<DWORD*>(bits);
    auto cover = [&](DWORD v) -> BYTE {
        int c = (int)((v & 0xFF) + ((v >> 8) & 0xFF) + ((v >> 16) & 0xFF)) / 3;
        return (BYTE)(darkOnLight ? 255 - c : c);
    };
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (cover(p[y * W + x])) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    if (x1 >= 0) {
        m.w = x1 - x0 + 1;
        m.h = y1 - y0 + 1;
        m.a.resize((size_t)m.w * m.h);
        for (int y = 0; y < m.h; y++)
            for (int x = 0; x < m.w; x++) m.a[y * m.w + x] = cover(p[(y0 + y) * W + x0 + x]);
    }
    SelectObject(dc, ob);
    SelectObject(dc, of);
    DeleteObject(bmp);
    DeleteDC(dc);
    return m;
}

struct Rgb { int r, g, b; };

struct Canvas {
    int w, h;
    std::vector<DWORD> px;  // premultiplied BGRA
    Canvas(int w_, int h_) : w(w_), h(h_), px((size_t)w_ * h_, 0) {}
    void Blend(int x, int y, Rgb c, int a) {  // source-over, a = 0..255
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return;
        DWORD d = px[y * w + x];
        int inv = 255 - a;
        int da = d >> 24, dr = (d >> 16) & 255, dg = (d >> 8) & 255, db = d & 255;
        int oa = a + da * inv / 255;
        int orr = c.r * a / 255 + dr * inv / 255;
        int og = c.g * a / 255 + dg * inv / 255;
        int ob = c.b * a / 255 + db * inv / 255;
        px[y * w + x] = ((DWORD)oa << 24) | ((DWORD)orr << 16) | ((DWORD)og << 8) | (DWORD)ob;
    }
    void Draw(const Mask& m, int x, int y, Rgb c, int alpha) {
        for (int j = 0; j < m.h; j++)
            for (int i = 0; i < m.w; i++) Blend(x + i, y + j, c, m.a[j * m.w + i] * alpha / 255);
    }
};

struct BrandBitmap {
    int w = 0, h = 0;
    const BYTE* pixels = nullptr;
};

// 读取内嵌的 32 位位图，保留素材边缘的透明度。
BrandBitmap LoadBrandBitmap(const wchar_t* name) {
    HRSRC resource = FindResourceW(g_inst, name, MAKEINTRESOURCEW(2));  // RT_BITMAP
    HGLOBAL data = resource ? LoadResource(g_inst, resource) : nullptr;
    auto* header = data ? static_cast<const BITMAPINFOHEADER*>(LockResource(data)) : nullptr;
    if (!header || header->biSize != sizeof(BITMAPINFOHEADER) ||
        header->biBitCount != 32 || header->biCompression != BI_RGB ||
        header->biWidth <= 0 || header->biHeight <= 0) return {};
    return { header->biWidth, header->biHeight, reinterpret_cast<const BYTE*>(header + 1) };
}

// 将爱国模式的装饰画限制在可用区域内，保持素材比例。
SIZE FitArtwork(const BrandBitmap& bitmap, int maxW, int maxH) {
    if (!bitmap.w || maxW <= 0 || maxH <= 0) return {};
    int w = std::min(maxW, std::max(1, MulDiv(maxH, bitmap.w, bitmap.h)));
    return { w, std::clamp(MulDiv(w, bitmap.h, bitmap.w), 1, maxH) };
}

// 缩放位图并叠加到透明窗口。传入颜色时，只使用字标的透明度作为水印轮廓。
void DrawBrandBitmap(Canvas& canvas, const BrandBitmap& bitmap,
                     int x, int y, int w, int h, int opacity, const Rgb* tint = nullptr) {
    for (int j = 0; j < h; j++) {
        int top = j * bitmap.h / h, bottom = ((j + 1) * bitmap.h + h - 1) / h;
        for (int i = 0; i < w; i++) {
            int left = i * bitmap.w / w, right = ((i + 1) * bitmap.w + w - 1) / w;
            int alpha = 0, red = 0, green = 0, blue = 0;
            for (int sy = top; sy < bottom; sy++) {
                const BYTE* pixel = bitmap.pixels + ((bitmap.h - 1 - sy) * bitmap.w + left) * 4;
                for (int sx = left; sx < right; sx++, pixel += 4) {
                    int a = pixel[3];
                    alpha += a;
                    red += pixel[2] * a;
                    green += pixel[1] * a;
                    blue += pixel[0] * a;
                }
            }
            if (!alpha) continue;
            Rgb color = tint ? *tint : Rgb{ red / alpha, green / alpha, blue / alpha };
            int samples = (bottom - top) * (right - left);
            canvas.Blend(x + i, y + j, color, alpha * opacity / (255 * samples));
        }
    }
}

// Soft glow around a glyph, like a lit RGB device: the coverage mask padded by r pixels, box-blurred
// twice and brightened so a thin icon outline still gives a visible glow.
Mask Halo(const Mask& m, int r) {
    Mask g;
    g.w = m.w + 2 * r;
    g.h = m.h + 2 * r;
    std::vector<int> a((size_t)g.w * g.h, 0), tmp(a.size(), 0);
    for (int y = 0; y < m.h; y++)
        for (int x = 0; x < m.w; x++) a[(y + r) * g.w + x + r] = m.a[y * m.w + x];
    int n = 2 * r + 1;
    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                int s = 0;
                for (int k = -r; k <= r; k++) if (x + k >= 0 && x + k < g.w) s += a[y * g.w + x + k];
                tmp[y * g.w + x] = s / n;
            }
        for (int y = 0; y < g.h; y++)
            for (int x = 0; x < g.w; x++) {
                int s = 0;
                for (int k = -r; k <= r; k++) if (y + k >= 0 && y + k < g.h) s += tmp[(y + k) * g.w + x];
                a[y * g.w + x] = s / n;
            }
    }
    g.a.resize(a.size());
    for (size_t i = 0; i < a.size(); i++) g.a[i] = (BYTE)std::min(255, a[i] * 3);
    return g;
}

// One drawn piece of the strip. Normal pieces follow each other from left to right. A piece with an
// `anchor` (index of an earlier piece) is a caption: drawn over that piece, `bx`/`by` from its top-left
// corner, and taking no room of its own. Branded devices add a glow behind the glyph and a level bar.
struct Piece {
    Mask m;
    Rgb color;
    int alpha;
    int gapAfter;
    int anchor = -1;
    int bx = 0, by = 0;
    int barPct = -1;  // >= 0: thin level bar under the text (branded devices)
    Rgb barColor{};
    Mask halo;        // glow drawn behind the glyph (branded devices)
    int haloR = 0, haloAlpha = 0;
    int px = INT_MIN, py = 0;  // fixed top-left position (stacked and vertical layouts); INT_MIN = flow left to right
    int device = -1;  // 此画块所属的设备，提示或装饰保持 -1
};

constexpr double kPi = 3.141592653589793;
constexpr double kMinBottomGap = kPi / 9, kMaxBottomGap = 5 * kPi / 18;  // 底部缺口的半角范围。

// 电量沿读数缺口两端之间的圆弧填充，充电时跳过顶部的闪电缺口。
Mask RingMask(int size, int percent, double bottomGap, double topGap, double halfStroke) {
    const double center = (size - 1) / 2.0;
    const double radius = center - halfStroke;
    Mask mask{ size, size, std::vector<BYTE>((size_t)size * size) };
    auto drawArc = [&](double start, double end) {
        const double startX = radius * std::cos(start), startY = radius * std::sin(start);
        const double endX = radius * std::cos(end), endY = radius * std::sin(end);
        auto distanceToArc = [&](double dx, double dy) {
            double angle = std::atan2(dy, dx);
            if (angle < start) angle += 2 * kPi;
            // 超出角度范围时使用最近端点的距离，自然形成圆头。
            if (angle < start || angle > end)
                return std::min(std::hypot(dx - startX, dy - startY), std::hypot(dx - endX, dy - endY));
            return std::abs(std::hypot(dx, dy) - radius);
        };
        constexpr double pixelCorner = 0.71;  // 像素中心到角点的距离
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                double dx = x - center, dy = y - center;
                if (std::abs(std::hypot(dx, dy) - radius) > halfStroke + pixelCorner) continue;
                double distance = distanceToArc(dx, dy);
                if (distance > halfStroke + pixelCorner) continue;
                BYTE coverage = 255;
                // 只沿弧线边缘做 4×4 采样，减少小尺寸圆弧和端点上的锯齿。
                if (distance > halfStroke - pixelCorner) {
                    int covered = 0;
                    for (double oy : { -0.375, -0.125, 0.125, 0.375 })
                        for (double ox : { -0.375, -0.125, 0.125, 0.375 })
                            covered += distanceToArc(dx + ox, dy + oy) <= halfStroke;
                    coverage = (BYTE)(covered * 255 / 16);
                }
                mask.a[y * size + x] = std::max(mask.a[y * size + x], coverage);
            }
    };
    const double start = kPi / 2 + bottomGap;
    const double top = 3 * kPi / 2;
    const double sideSweep = top - topGap - start;
    const double sweep = 2 * sideSweep * percent / 100;
    if (topGap > 0 && sweep > sideSweep) {
        drawArc(start, top - topGap);
        drawArc(top + topGap, top + topGap + sweep - sideSweep);
    } else {
        drawArc(start, start + sweep);
    }
    return mask;
}

// 将多边形轮廓按目标尺寸生成蒙版，用子像素采样保留斜边。
template <size_t N>
Mask PolygonMask(const POINT (&outline)[N], int outlineW, int outlineH, int width, int height) {
    Mask mask{ width, height, std::vector<BYTE>((size_t)width * height) };
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) {
            int covered = 0;
            for (double dy : { 0.25, 0.75 })
                for (double dx : { 0.25, 0.75 }) {
                    double sx = (x + dx) * outlineW / width, sy = (y + dy) * outlineH / height;
                    bool inside = false;
                    for (size_t i = 0, j = N - 1; i < N; j = i++) {
                        const auto& a = outline[i];
                        const auto& b = outline[j];
                        if ((a.y > sy) != (b.y > sy) && sx < a.x + (b.x - a.x) * (sy - a.y) / (b.y - a.y))
                            inside = !inside;
                    }
                    covered += inside;
                }
            mask.a[y * width + x] = (BYTE)(covered * 255 / 4);
        }
    return mask;
}

// 绘制用于 OUDUO 充电状态的实心闪电。
Mask ChargingBoltMask(int height) {
    const POINT outline[] = { {5, 0}, {0, 5}, {3, 5}, {2, 9}, {7, 3}, {4, 3} };
    return PolygonMask(outline, 7, 9, MulDiv(height, 7, 9), height);
}

// 按国旗制法说明排列一颗大星和四颗小星，小星各有一个尖角朝向大星中心。
Mask PatrioticStarsMask(int width, int height) {
    const POINT centers[] = { {30, 40}, {80, 10}, {100, 30}, {100, 60}, {80, 80} };
    Mask stars{ width, height, std::vector<BYTE>((size_t)width * height) };
    for (size_t i = 0; i < ARRAYSIZE(centers); i++) {
        const auto& center = centers[i];
        const auto& large = centers[0];
        double direction = i == 0 ? -kPi / 2 : std::atan2(large.y - center.y, large.x - center.x);
        double radius = i == 0 ? 30.0 : 10.0;
        POINT outline[10];
        for (size_t j = 0; j < ARRAYSIZE(outline); j++) {
            double angle = direction + j * kPi / 5;
            double distance = j % 2 ? radius * 0.382 : radius;
            outline[j] = { std::lround(center.x + std::cos(angle) * distance),
                           std::lround(center.y + std::sin(angle) * distance) };
        }
        Mask star = PolygonMask(outline, 110, 90, width, height);
        for (size_t j = 0; j < star.a.size(); j++) stars.a[j] = std::max(stars.a[j], star.a[j]);
    }
    return stars;
}

// 调整字形的半像素位置，让奇偶宽度不同的图标和数字也共用圆弧的中心线。
Mask AlignRingMask(Mask mask, int ringWidth) {
    if (mask.w == 0 || (ringWidth - mask.w) % 2 == 0) return mask;
    Mask aligned{ mask.w + 1, mask.h, std::vector<BYTE>((size_t)(mask.w + 1) * mask.h) };
    for (int y = 0; y < mask.h; y++) {
        const BYTE* src = mask.a.data() + y * mask.w;
        BYTE* dst = aligned.a.data() + y * aligned.w;
        dst[0] = (BYTE)((src[0] + 1) / 2);
        for (int x = 1; x < mask.w; x++) dst[x] = (BYTE)((src[x - 1] + src[x] + 1) / 2);
        dst[mask.w] = (BYTE)((src[mask.w - 1] + 1) / 2);
    }
    return aligned;
}

// 缩小字形蒙版以适配圈内空间，保留原有的灰度边缘。
Mask ScaleRingMask(Mask mask, int width, int height) {
    if (width == mask.w && height == mask.h) return mask;
    Mask scaled{ width, height, std::vector<BYTE>((size_t)width * height) };
    for (int y = 0; y < height; y++) {
        double sy = (y + 0.5) * mask.h / height - 0.5;
        int top = (int)sy, bottom = std::min(top + 1, mask.h - 1);
        for (int x = 0; x < width; x++) {
            double sx = (x + 0.5) * mask.w / width - 0.5;
            int left = (int)sx, right = std::min(left + 1, mask.w - 1);
            double fx = sx - left, fy = sy - top;
            double upper = mask.a[top * mask.w + left] * (1 - fx) + mask.a[top * mask.w + right] * fx;
            double lower = mask.a[bottom * mask.w + left] * (1 - fx) + mask.a[bottom * mask.w + right] * fx;
            scaled.a[y * width + x] = (BYTE)std::lround(upper * (1 - fy) + lower * fy);
        }
    }
    return scaled;
}

// 设备图标放在圆心，电量读数嵌在底部缺口，充电时在顶部缺口显示闪电。
std::vector<Piece> LayoutRings(int barW, int barH, bool vertical, int size, int& width, int& height) {
    const Rgb fg = g_light ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 };
    const Rgb red = g_light ? Rgb{ 196, 30, 40 } : Rgb{ 255, 90, 90 };
    const Rgb green = g_light ? Rgb{ 0, 130, 65 } : Rgb{ 67, 215, 135 };
    const int padding = Px(8), gap = g_ringGap >= 0 ? Px(g_ringGap) : MulDiv(size, 6, 26);
    const double center = (size - 1) / 2.0, halfStroke = size / 20.0, radius = center - halfStroke;
    const double labelInset = halfStroke + Px(1) / 2.0;
    int labelWidth = (int)std::floor(2 * (radius * std::sin(kMaxBottomGap) - labelInset)) + 1;
    labelWidth -= (size - labelWidth) % 2;
    const int iconSize = size * 5 / 12, padSize = size * 7 / 12;
    const int textSize = std::max(Px(6), MulDiv(size, 7, 26));
    HFONT icons = MakeFont(iconSize, FW_NORMAL, L"Segoe Fluent Icons", L"Segoe MDL2 Assets");
    HFONT pad = MakeFont(padSize, FW_NORMAL, L"Segoe UI Emoji", L"Segoe UI Symbol");
    HFONT text = MakeFont(textSize, FW_SEMIBOLD, L"Segoe UI Variable Text", L"Segoe UI");
    HFONT caption = MakeFont(MulDiv(size, 6, 26), FW_SEMIBOLD, L"Segoe UI Variable Text", L"Segoe UI");
    Mask bolt = ChargingBoltMask(std::max(Px(5), MulDiv(size, 5, 26)));
    const double boltGap = std::asin((bolt.w / 2.0 + halfStroke + Px(1)) / radius);
    const Mask chargingBolt = AlignRingMask(std::move(bolt), size);

    std::vector<Piece> out;
    int offset = padding;
    for (size_t i = 0; i < g_items.size(); i++) {
        const auto& it = g_items[i];
        size_t first = out.size();
        int a = it.dim ? 120 : 255;
        Rgb color = it.charging ? green : it.percent >= 0 && it.percent <= 20 ? red : fg;
        BrandColor brand = AccentColor(it.accent, g_light);
        Rgb iconColor = it.accent == Accent::None ? fg : Rgb{ brand.r, brand.g, brand.b };
        bool hasPercent = it.percent >= 0;
        std::wstring t = !it.text.empty() ? it.text : hasPercent ? std::to_wstring(it.percent) : L"?";
        Mask label = RenderMask(t, text, g_light);
        // 仅在三位数超出最大缺口时压缩读数宽度，完整的文字状态继续显示在圆弧下方。
        if (it.text.empty() && label.w > labelWidth) {
            int labelHeight = label.h;
            label = ScaleRingMask(std::move(label), labelWidth, labelHeight);
        }
        label = AlignRingMask(std::move(label), size);
        bool fitsGap = label.w <= labelWidth;
        // 缺口只比数字略宽，圆弧端点与数字高度的中点对齐。
        double bottomGap = fitsGap ? std::max(kMinBottomGap, std::asin(((label.w - 1) / 2.0 + labelInset) / radius)) : kMaxBottomGap;
        double endY = center + radius * std::cos(bottomGap);
        int labelY = fitsGap ? (int)std::lround(endY - (label.h - 1) / 2.0) : (int)std::ceil(endY + halfStroke + 0.5);
        int slotW = std::max(size, label.w);
        int slotX = vertical ? (barW - slotW) / 2 : offset;
        int x = slotX + (slotW - size) / 2;

        double topGap = it.charging ? boltGap : 0;
        int topY = it.charging ? (int)std::lround(center - radius * std::cos(boltGap) - (chargingBolt.h - 1) / 2.0) : 0;
        int top = std::min(0, topY);
        int blockH = std::max(size, labelY + label.h) - top;
        int y = (vertical ? offset : (barH - blockH) / 2) - top;

        // 充电优先显示绿色。进度为零或充电时暂缺读数，只给轨道着色。
        Piece background{ RingMask(size, 100, bottomGap, topGap, halfStroke), it.percent == 0 || (!hasPercent && it.charging) ? color : fg, a / 4, 0 };
        background.px = x;
        background.py = y;
        out.push_back(std::move(background));
        if (it.percent > 0) {
            Piece fill{ RingMask(size, std::min(it.percent, 100), bottomGap, topGap, halfStroke), color, a, 0 };
            fill.px = x;
            fill.py = y;
            out.push_back(std::move(fill));
        }
        bool gamepad = it.kind == DeviceKind::Gamepad;
        std::wstring symbol = gamepad ? L"\U0001F3AE" : std::wstring(1, Glyph(it.kind, it.bluetooth));
        Mask device = device_icons::Render(it.iconId, padSize, padSize);
        // 已匹配到图标的设备按任务栏主题绘制单色字形。
        if (device.w) iconColor = fg;
        else device = RenderMask(symbol, gamepad ? pad : icons, g_light);
        int contentTop = (it.charging ? topY + chargingBolt.h : (int)std::ceil(2 * halfStroke)) + Px(1);
        // 以圆心为基准，取上下可用空间中的较小值，保证图标缩放后仍居中。
        int deviceRoom = std::max(1, std::min(size - 2 * contentTop, 2 * (labelY - Px(1)) - size));
        double deviceDiagonal = std::hypot(device.w, device.h);
        double innerDiameter = 2 * (radius - halfStroke - 0.5);
        if (device.h > deviceRoom || deviceDiagonal > innerDiameter) {
            double scale = std::min(deviceRoom / (double)device.h, innerDiameter / deviceDiagonal);
            int deviceWidth = std::max(1, (int)std::floor(device.w * scale));
            int deviceHeight = std::max(1, (int)std::floor(device.h * scale));
            device = ScaleRingMask(std::move(device), deviceWidth, deviceHeight);
        }
        Piece icon{ AlignRingMask(std::move(device), size), iconColor, a, 0 };
        icon.px = x + (size - icon.m.w) / 2;
        icon.py = y + (size - icon.m.h) / 2;
        int glyph = (int)out.size();
        out.push_back(std::move(icon));
        if (it.charging) {
            Piece marker{ chargingBolt, fg, a, 0 };
            marker.px = x + (size - marker.m.w) / 2;
            marker.py = y + topY;
            out.push_back(std::move(marker));
        }
        Piece value{ std::move(label), fg, a, 0 };
        value.px = x + (size - value.m.w) / 2;
        value.py = y + labelY;
        out.push_back(std::move(value));
        if (!it.label.empty()) {
            Piece c{ RenderMask(it.label, caption, g_light), fg, a, 0 };
            c.anchor = glyph;
            c.bx = out[glyph].m.w - c.m.w + Px(2);
            c.by = std::min(out[glyph].m.h + Px(1), y + labelY - out[glyph].py - Px(1)) - c.m.h;
            out.push_back(std::move(c));
        }
        for (size_t j = first; j < out.size(); j++) out[j].device = static_cast<int>(i);
        offset += (vertical ? blockH : slotW) + gap;
    }
    DeleteObject(icons);
    DeleteObject(pad);
    DeleteObject(text);
    DeleteObject(caption);
    width = vertical ? barW : offset - gap + padding;
    height = vertical ? offset - gap + padding : barH;
    return out;
}

// Three arrangements of the same pieces:
//  * normal: "[icon] 30%  [icon] 93%" in one row (unchanged default)
//  * stacked (menu option, from PR #525): each device's icon above its percentage, to save width;
//    used only when the taskbar is tall enough, otherwise the normal row
//  * vertical (left / right taskbar, from PR #321): one device per row block, stacked top to bottom
// `width` and `height` return the strip's size; in the vertical layout the width is the bar's.
std::vector<Piece> Layout(int barW, int barH, bool vertical, int& width, int& height) {
    if (g_batteryRing && !g_items.empty()) {
        int preferred = MulDiv(Px(26), g_ouduoScale, 100);
        int size = std::min(preferred, (vertical ? barW : barH) - Px(4));
        if (size >= std::min(preferred, Px(20))) return LayoutRings(barW, barH, vertical, size, width, height);
    }
    Rgb fg = g_light ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 };
    Rgb red = g_light ? Rgb{ 196, 30, 40 } : Rgb{ 255, 90, 90 };
    Rgb charge = g_light ? Rgb{ 0, 125, 52 } : Rgb{ 67, 220, 116 };
    HFONT icons = MakeFont(Px(16), FW_NORMAL, L"Segoe Fluent Icons", L"Segoe MDL2 Assets");
    bool compact = g_stacked && !vertical;
    HFONT text = MakeFont(Px(compact ? 12 : 13), FW_NORMAL, L"Segoe UI Variable Text", L"Segoe UI", Px(compact ? 11 : 12));
    HFONT caption = MakeFont(std::max(8, Px(7)), FW_SEMIBOLD, L"Segoe UI Variable Text", L"Segoe UI");  // never under 8 px

    std::vector<Piece> out;
    struct Slot { int icon, label, bolt; };  // indices of one device's pieces
    std::vector<Slot> slots;
    if (g_items.empty()) out.push_back({ RenderMask(std::wstring(1, kBatteryUnknown), icons, g_light), fg, 110, 0 });
    for (size_t i = 0; i < g_items.size(); i++) {
        const auto& it = g_items[i];
        int a = it.dim ? 120 : 255;
        Rgb tc = it.low ? red : fg;
        size_t glyph = out.size();
        slots.push_back({ (int)glyph, (int)glyph + 1, it.charging ? (int)glyph + 2 : -1 });
        bool branded = it.accent != Accent::None;
        BrandColor bc = AccentColor(it.accent, g_light);
        Rgb accent{ bc.r, bc.g, bc.b };
        Mask device = device_icons::Render(it.iconId, Px(16), Px(16));
        bool accentGlyph = !device.w && branded;
        if (!device.w) device = RenderMask(std::wstring(1, Glyph(it.kind, it.bluetooth)), icons, g_light);
        Piece icon{ std::move(device), accentGlyph ? accent : fg, a, Px(5) };
        if (accentGlyph && !it.dim) {
            icon.haloR = Px(3);
            icon.halo = Halo(icon.m, icon.haloR);
            icon.haloAlpha = g_light ? 60 : 140;
        }
        out.push_back(std::move(icon));
        std::wstring t = !it.text.empty() ? it.text : it.percent >= 0 ? std::to_wstring(it.percent) + L"%" : L"?";
        Piece label{ RenderMask(t, text, g_light), tc, a, it.charging ? Px(2) : 0 };
        if (branded && it.percent >= 0) {
            label.barPct = it.percent;
            label.barColor = it.low ? red : accent;
        }
        out.push_back(std::move(label));
        if (it.charging) out.push_back({ ChargingBolt(), charge, a, 0 });
        out.back().gapAfter = i + 1 < g_items.size() ? Px(14) : 0;
        if (!it.label.empty()) {  // tiny caption in the bottom-right corner of the icon
            Piece c{ RenderMask(it.label, caption, g_light), fg, a, 0 };
            c.anchor = (int)glyph;
            c.bx = out[glyph].m.w - c.m.w + Px(3);
            c.by = out[glyph].m.h - c.m.h + Px(3);
            out.push_back(c);
        }
        for (size_t j = glyph; j < out.size(); j++) out[j].device = static_cast<int>(i);
    }
    DeleteObject(icons);
    DeleteObject(text);
    DeleteObject(caption);

    height = barH;
    const int rowGap = Px(compact ? 3 : 2), barRoom = Px(5);  // barRoom: space for a brand level bar under the text
    int iconH = 0, textH = 0;
    for (const Slot& s : slots) {
        iconH = std::max(iconH, out[s.icon].m.h);
        textH = std::max(textH, out[s.label].m.h);
    }
    int underLabel = std::any_of(slots.begin(), slots.end(), [&](const Slot& s) { return out[s.label].barPct >= 0; }) ? barRoom : 0;
    bool stacked = !vertical && g_stacked && !slots.empty() && barH >= iconH + rowGap + textH + underLabel + Px(6);
    if (vertical && !slots.empty()) {
        // One block per device, centred in the bar's width: icon, then the percentage (and bolt) under it.
        width = barW;
        int y = Px(6);
        for (const Slot& s : slots) {
            Piece& ic = out[s.icon];
            Piece& lb = out[s.label];
            int boltW = s.bolt >= 0 ? Px(2) + out[s.bolt].m.w : 0;
            ic.px = (barW - ic.m.w) / 2;
            ic.py = y;
            y += ic.m.h + rowGap;
            lb.px = (barW - lb.m.w - boltW) / 2;
            lb.py = y;
            if (s.bolt >= 0) {
                out[s.bolt].px = lb.px + lb.m.w + Px(2);
                out[s.bolt].py = y + (lb.m.h - out[s.bolt].m.h) / 2;
            }
            y += lb.m.h + (lb.barPct >= 0 ? barRoom : 0) + Px(8);
        }
        height = y;
        return out;
    }
    if (stacked) {
        // Icon on top (bolt to its right), percentage centred under it; the pair centred in the bar's height.
        int top = (barH - (iconH + rowGap + textH + underLabel)) / 2;
        int x = Px(8);
        for (const Slot& s : slots) {
            Piece& ic = out[s.icon];
            Piece& lb = out[s.label];
            int boltW = s.bolt >= 0 ? Px(2) + out[s.bolt].m.w : 0;
            int slotW = std::max(ic.m.w + 2 * boltW, lb.m.w);
            ic.px = x + (slotW - ic.m.w) / 2;
            ic.py = top + (iconH - ic.m.h) / 2;
            if (s.bolt >= 0) {
                out[s.bolt].px = ic.px + ic.m.w + Px(2);
                out[s.bolt].py = top + (iconH - out[s.bolt].m.h) / 2;
            }
            lb.px = x + (slotW - lb.m.w) / 2;
            lb.py = top + iconH + rowGap;
            x += slotW + Px(10);
        }
        width = x - Px(10) + Px(8);
        return out;
    }
    width = Px(8) * 2;
    for (auto& p : out)
        if (p.anchor < 0) width += p.m.w + p.gapAfter;
    return out;
}

// Draws the strip for one window: the primary one or a mirror on a secondary taskbar.
void PaintStrip(HWND wnd, HWND taskbar, bool hover, SIZE& size, std::vector<RECT>& hitAreas) {
    hitAreas.clear();
    RECT bar{};
    if (!GetClientRect(taskbar, &bar)) return;
    int barW = bar.right - bar.left, barH = bar.bottom - bar.top;
    // 爱国模式按当前任务栏方向摆放图标，副屏横条不会继承主屏的竖向布局。
    bool vertical = g_patrioticMode ? barH > barW : g_vertical;
    int bodyW = 0, bodyH = 0;
    auto pieces = Layout(barW, barH, vertical, bodyW, bodyH);
    if (bodyW <= 0 || bodyH <= 0) return;
    BrandBitmap logo, wordmark, salute;
    if (g_patrioticMode) {
        static const BrandBitmap flower = LoadBrandBitmap(L"HUAWEI_FLOWER");
        static const BrandBitmap text = LoadBrandBitmap(L"HUAWEI_WORDMARK");
        static const BrandBitmap honorGuard = LoadBrandBitmap(L"PATRIOTIC_SALUTE");
        logo = flower;
        wordmark = text;
        salute = honorGuard;
        if (vertical && g_items.empty()) {
            Piece& unknown = pieces.front();
            bodyW = barW;
            bodyH = unknown.m.h + Px(12);
            unknown.px = (bodyW - unknown.m.w) / 2;
            unknown.py = Px(6);
        }
    }
    int logoW = logo.w ? std::clamp((vertical ? barW : barH) - Px(8), 0, Px(22)) : 0;
    int logoH = logoW ? std::max(1, MulDiv(logoW, logo.h, logo.w)) : 0;
    int bodyX = logoW && !vertical ? logoW + Px(6) : 0;
    int bodyY = logoH && vertical ? logoH + Px(6) : 0;
    // 四周留出边距，在设备区域右侧或底部为礼兵单独留位。
    SIZE saluteSize = FitArtwork(salute, (vertical ? bodyW : barW - bodyW - bodyX) - Px(12),
                                 vertical ? Px(32) : std::min(Px(36), barH - Px(8)));
    int W = bodyW + bodyX + (!vertical && saluteSize.cx ? saluteSize.cx + Px(6) : 0);
    int H = bodyH + bodyY + (vertical && saluteSize.cy ? saluteSize.cy + Px(6) : 0);
    int logoX = vertical ? (W - logoW) / 2 : Px(8);
    int logoY = vertical ? Px(6) : (H - logoH) / 2;
    Canvas cv(W, H);

    // Nearly transparent background so the whole strip receives mouse input,
    // plus a rounded hover highlight like the system tray icons have.
    for (auto& p : cv.px) p = 0x01000000;
    auto roundRect = [&](int inset, int r, Rgb c, int a, int endAlpha = -1) {
        int fade = endAlpha < 0 ? 0 : endAlpha - a;
        int span = std::max(1, (vertical ? H : W) - 1);
        for (int y = inset; y < H - inset; y++)
            for (int x = 0; x < W; x++) {
                int dx = x < r ? r - x : (x >= W - r ? x - (W - r - 1) : 0);
                int dy = y < inset + r ? inset + r - y : (y >= H - inset - r ? y - (H - inset - r - 1) : 0);
                if (dx * dx + dy * dy <= r * r) {
                    int alpha = fade ? a + fade * (vertical ? y : x) / span : a;
                    cv.Blend(x, y, c, alpha);
                }
            }
    };
    // Optional plate in the taskbar's own colours: keeps the text readable when a taskbar theme
    // (e.g. Windhawk's Taskbar Styler) makes the bar transparent over the wallpaper.
    Rgb barColor = g_light ? Rgb{ 243, 243, 243 } : Rgb{ 32, 32, 32 };
    if (g_background) roundRect(Px(4), Px(6), barColor, 240);
    // 淡红色从左上角向组件另一端过渡，让读数区域保持轻淡。
    if (g_patrioticMode) roundRect(Px(4), Px(6), Rgb{ 215, 64, 58 }, g_light ? 36 : 49, g_light ? 12 : 18);
    if (hover) roundRect(Px(4), Px(4), g_light ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 }, g_light ? 20 : 26);

    Rgb track = g_light ? Rgb{ 0, 0, 0 } : Rgb{ 255, 255, 255 };
    if (logoW) {
        // 五星与华为图标共用左侧空间，先画放大的底纹，图标随后盖住部分星形。
        int starsX = std::max(Px(2), logoX - Px(6)), starsY = Px(2);
        int starsRight = vertical ? W - Px(2) : bodyX + Px(6);
        int starsBottom = vertical ? bodyY + Px(5) : H - Px(2);
        int starsH = std::min({ Px(30), starsBottom - starsY, MulDiv(starsRight - starsX, 90, 110) });
        Rgb gold = g_light ? Rgb{ 217, 153, 45 } : Rgb{ 250, 194, 86 };
        if (starsH > 0) {
            int starsW = MulDiv(starsH, 110, 90);
            cv.Draw(PatrioticStarsMask(starsW, starsH), starsX, starsY, gold, g_light ? 132 : 152);
        }
    }
    if (wordmark.w) {
        // 字标在电量区域内等比居中，先画水印，再叠加设备图标及读数。
        int markW = std::min(bodyW - Px(12), MulDiv(std::min(Px(24), bodyH - Px(8)), wordmark.w, wordmark.h));
        if (markW > 0) {
            int markH = std::max(1, MulDiv(markW, wordmark.h, wordmark.w));
            DrawBrandBitmap(cv, wordmark, bodyX + (bodyW - markW) / 2, bodyY + (bodyH - markH) / 2,
                            markW, markH, 31, &track);
        }
    }
    if (logoW) {
        DrawBrandBitmap(cv, logo, logoX, logoY, logoW, logoH, 255);
    }
    if (saluteSize.cx) {
        DrawBrandBitmap(cv, salute, W - saluteSize.cx - Px(6), H - saluteSize.cy - Px(4),
                        saluteSize.cx, saluteSize.cy, 240);
    }

    int x = Px(8);
    std::vector<int> xs(pieces.size()), ys(pieces.size());
    hitAreas.resize(g_items.size());
    for (size_t i = 0; i < pieces.size(); i++) {
        const Piece& p = pieces[i];
        if (p.anchor < 0) {
            bool fixed = p.px != INT_MIN;  // stacked / vertical layout: Layout() placed it
            xs[i] = bodyX + (fixed ? p.px : x);
            ys[i] = bodyY + (fixed ? p.py : (bodyH - p.m.h) / 2);
            if (p.haloR) cv.Draw(p.halo, xs[i] - p.haloR, ys[i] - p.haloR, p.color, p.haloAlpha * p.alpha / 255);
            if (p.barPct >= 0) {
                // The bar spans the text's width, like Synapse's battery bar; in the row layout text and bar
                // are centred together.
                int bh = std::max(2, Px(2)), gap = Px(3);
                if (!fixed) ys[i] = bodyY + (bodyH - (p.m.h + gap + bh)) / 2;
                int by = ys[i] + p.m.h + gap;
                int fill = std::max(p.barPct > 0 ? 1 : 0, (p.barPct * p.m.w + 50) / 100);
                for (int yy = by; yy < by + bh; yy++)
                    for (int xx = 0; xx < p.m.w; xx++)
                        cv.Blend(xs[i] + xx, yy, xx < fill ? p.barColor : track, xx < fill ? p.alpha : 45 * p.alpha / 255);
            }
            if (!fixed) x += p.m.w + p.gapAfter;
        } else {  // caption: one-pixel outline in the taskbar's colour so it reads over the icon's lines
            xs[i] = xs[p.anchor] + p.bx;
            ys[i] = ys[p.anchor] + p.by;
            for (int oy = -1; oy <= 1; oy++)
                for (int ox = -1; ox <= 1; ox++)
                    if (ox || oy) cv.Draw(p.m, xs[i] + ox, ys[i] + oy, barColor, 255);
        }
        cv.Draw(p.m, xs[i], ys[i], p.color, p.alpha);
        if (p.device >= 0) {
            RECT bounds{ xs[i], ys[i], xs[i] + p.m.w, ys[i] + p.m.h };
            RECT& hit = hitAreas[p.device];
            UnionRect(&hit, &hit, &bounds);
        }
    }
    // 整个条带已有最低透明度，点击区这里只需要裁剪到窗口内。
    RECT window{ 0, 0, W, H };
    for (RECT& hit : hitAreas) IntersectRect(&hit, &hit, &window);

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), W, -H, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    memcpy(bits, cv.px.data(), (size_t)W * H * 4);
    HGDIOBJ ob = SelectObject(mem, bmp);
    size = { W, H };
    SIZE sz{ W, H };
    POINT src{ 0, 0 };
    BLENDFUNCTION bf{ AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    if (!UpdateLayeredWindow(wnd, screen, nullptr, &sz, mem, &src, 0, &bf, ULW_ALPHA)) hitAreas.clear();
    SelectObject(mem, ob);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

void Paint() {
    if (!g_wnd) return;
    PaintStrip(g_wnd, g_taskbar, g_hover, g_size, g_hitAreas);
    g_lastW = -1;  // force a re-position with the new size
}

void PaintMirror(Mirror& m) {
    g_dpiBar = m.bar;
    m.dpi = Dpi();
    PaintStrip(m.wnd, m.bar, m.hover, m.size, m.hitAreas);
    g_dpiBar = nullptr;
    m.lastLeft = INT_MIN;  // force a re-position with the new size
}

void HideMirror(Mirror& m) {
    if (m.lastLeft != INT_MIN || IsWindowVisible(m.wnd)) ShowWindow(m.wnd, SW_HIDE);
    m.lastLeft = INT_MIN;
}

// Places a mirror left of its taskbar's clock, or hides it when that spot is unknown or taken by task
// buttons: never guess and cover something.
void PositionMirror(Mirror& m) {
    RECT bar{};
    if (!GetWindowRect(m.bar, &bar) || (GetWindowLongW(m.bar, GWL_EXSTYLE) & WS_EX_LAYOUTRTL)) { HideMirror(m); return; }
    g_dpiBar = m.bar;
    if (Dpi() != m.dpi || m.size.cy != bar.bottom - bar.top) PaintMirror(m), g_dpiBar = m.bar;
    int right = 0, minLeft = bar.left;
    bool known = false;
    if (!IsXamlTaskbar(m.bar)) {  // Windows 10: the clock is a real child window (absent when it is turned off)
        HWND clock = FindWindowExW(m.bar, nullptr, L"ClockButton", nullptr);
        RECT cr{};
        right = clock && IsWindowVisible(clock) && GetWindowRect(clock, &cr) ? cr.left : bar.right - Px(8);
        known = true;
    } else {
        AcquireSRWLockShared(&g_wbLock);
        for (const auto& s : g_spans)
            if (s.bar == m.bar && s.measured) {
                right = s.hasClock ? s.clockLeft : bar.right - Px(8);
                if (s.hasTasks) minLeft = s.tasksRight + Px(4);
                known = true;
            }
        ReleaseSRWLockShared(&g_wbLock);
    }
    DWORD offset = 0, sz = sizeof(offset);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\WirelessBattery", L"TaskbarOffset", RRF_RT_REG_DWORD, nullptr, &offset, &sz) ==
        ERROR_SUCCESS)
        right -= Px((int)offset);
    int left = right - m.size.cx - Px(2);
    g_dpiBar = nullptr;
    if (!known || m.size.cx <= 0 || left < minLeft) { HideMirror(m); return; }
    POINT p{ left, bar.top };
    ScreenToClient(m.bar, &p);
    bool covered = GetWindow(m.wnd, GW_HWNDPREV) != nullptr;
    if (!covered && p.x == m.lastLeft) return;
    m.lastLeft = p.x;
    SetWindowPos(m.wnd, HWND_TOP, p.x, 0, m.size.cx, m.size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void AddTool(HWND w) {
    if (!g_tip) return;
    TTTOOLINFOW ti{ sizeof(ti) };
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = g_notify;
    ti.uId = (UINT_PTR)w;
    ti.lpszText = const_cast<wchar_t*>(g_tipText.empty() ? L"Wireless Battery" : g_tipText.c_str());
    SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
}

void DestroyMirror(Mirror& m) {
    if (g_tip) {
        TTTOOLINFOW ti{ sizeof(ti) };
        ti.hwnd = g_notify;
        ti.uId = (UINT_PTR)m.wnd;
        SendMessageW(g_tip, TTM_DELTOOLW, 0, (LPARAM)&ti);
    }
    if (m.wnd && IsWindow(m.wnd)) DestroyWindow(m.wnd);
    m.wnd = nullptr;
}

void SetMeasureMirrors(bool on) {
    AcquireSRWLockExclusive(&g_wbLock);
    bool changed = g_wbMirrors != on;
    g_wbMirrors = on;
    ReleaseSRWLockExclusive(&g_wbLock);
    if (changed && on && g_wbWake) SetEvent(g_wbWake);  // measure the new taskbar now, not in 5 s
}

std::vector<HWND> SecondaryTaskbars() {
    std::vector<HWND> out;
    for (HWND t = FindWindowExW(nullptr, nullptr, L"Shell_SecondaryTrayWnd", nullptr); t;
         t = FindWindowExW(nullptr, t, L"Shell_SecondaryTrayWnd", nullptr)) {
        RECT r{};
        if (IsWindowVisible(t) && GetWindowRect(t, &r) && r.right - r.left > r.bottom - r.top) out.push_back(t);  // horizontal only
    }
    return out;
}

// Keeps one mirror per secondary taskbar: adds them for new monitors, removes them for gone ones.
// Called from Reposition() about once a second; with one monitor it is a single FindWindowEx call.
// A monitor's lasting identity: its device interface name, which survives reboots, Explorer restarts and
// Windows renumbering the displays (falls back to "\\.\DISPLAYn").
std::wstring MonitorId(HWND bar) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    HMONITOR mon = MonitorFromWindow(bar, MONITOR_DEFAULTTONULL);
    if (!mon || !GetMonitorInfoW(mon, &mi)) return L"";
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    if (EnumDisplayDevicesW(mi.szDevice, 0, &dd, EDD_GET_DEVICE_INTERFACE_NAME) && dd.DeviceID[0]) return dd.DeviceID;
    return mi.szDevice;
}

// "Display 3 (right)": the number Windows gives the display and where it sits next to the main one.
std::wstring MonitorLabel(HWND bar) {
    MONITORINFOEXW mi{}, pm{};
    mi.cbSize = pm.cbSize = sizeof(MONITORINFOEXW);
    HMONITOR mon = MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfoW(mon, &mi)) return T(L"Other monitor");
    std::wstring dev = mi.szDevice;
    size_t d = dev.find(L"DISPLAY");
    std::wstring label = d != std::wstring::npos ? TF(L"Display {number}", { { L"number", dev.substr(d + 7) } }) : T(L"Other monitor");
    POINT origin{ 0, 0 };
    if (GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &pm)) {
        int dx = (mi.rcMonitor.left + mi.rcMonitor.right - pm.rcMonitor.left - pm.rcMonitor.right) / 2;
        int dy = (mi.rcMonitor.top + mi.rcMonitor.bottom - pm.rcMonitor.top - pm.rcMonitor.bottom) / 2;
        label += std::wstring(L" (") + T(abs(dx) >= abs(dy) ? (dx < 0 ? L"left" : L"right") : (dy < 0 ? L"above" : L"below")) + L")";
    }
    return label;
}

// Hides or shows the strip on the main taskbar (it keeps running, just out of sight).
void SetPrimaryHidden(bool hide) {
    if (hide == g_primaryHidden || !g_wnd) return;
    g_primaryHidden = hide;
    if (hide) {
        ShowWindow(g_wnd, SW_HIDE);
        if (g_rebar && IsWindow(g_rebar)) {  // Windows 10: give the task buttons their full width back
            RECT r;
            GetClientRect(g_taskbar, &r);
            PostMessageW(g_taskbar, WM_SIZE, SIZE_RESTORED, MAKELPARAM(r.right, r.bottom));
        }
    }
    g_lastW = -1;  // re-place (and show) on the next pass
}

void SyncMirrors() {
    std::vector<HWND> all = g_wnd ? SecondaryTaskbars() : std::vector<HWND>{}, bars;
    bool chosenFound = false;
    if (g_choice == L"all") {
        bars = all;
    } else if (g_choice != L"main") {
        for (HWND b : all)
            if (MonitorId(b) == g_choice) {
                bars.push_back(b);
                chosenFound = true;
                break;
            }
    }
    SetPrimaryHidden(chosenFound);
    for (auto it = g_mirrors.begin(); it != g_mirrors.end();) {
        if (std::find(bars.begin(), bars.end(), it->bar) == bars.end() || !IsWindow(it->wnd)) {
            DestroyMirror(*it);
            it = g_mirrors.erase(it);
        } else {
            ++it;
        }
    }
    for (HWND b : bars) {
        if (std::any_of(g_mirrors.begin(), g_mirrors.end(), [b](const Mirror& m) { return m.bar == b; })) continue;
        Mirror m;
        m.bar = b;
        m.wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, kClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1, b, nullptr,
                                g_inst, nullptr);
        if (!m.wnd) continue;
        AddTool(m.wnd);
        g_mirrors.push_back(m);
        PaintMirror(g_mirrors.back());
    }
    SetMeasureMirrors(!g_mirrors.empty());
    for (auto& m : g_mirrors) PositionMirror(m);
}

void PaintAll() {
    Paint();
    for (auto& m : g_mirrors) PaintMirror(m);
}

// Hover highlight for the strip under the mouse: the primary one or a mirror.
void SetHover(HWND h, bool on) {
    if (h == g_wnd) {
        if (g_hover == on) return;
        g_hover = on;
        Paint();
        widget::Reposition();
        return;
    }
    for (auto& m : g_mirrors)
        if (m.wnd == h && m.hover != on) {
            m.hover = on;
            PaintMirror(m);
            PositionMirror(m);
        }
}

// 用点击所在窗口的绘制坐标找到设备，返回键给主菜单，避免设备排序后选错项。
const wchar_t* DeviceAt(HWND wnd, POINT point) {
    auto mirror = std::find_if(g_mirrors.begin(), g_mirrors.end(), [wnd](const Mirror& m) { return m.wnd == wnd; });
    const auto& areas = mirror != g_mirrors.end() ? mirror->hitAreas : g_hitAreas;
    for (size_t i = 0; i < areas.size(); ++i)
        if (PtInRect(&areas[i], point)) return g_items[i].key.c_str();
    return nullptr;
}

LRESULT CALLBACK WidgetProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, h, 0 };
            TrackMouseEvent(&t);
            SetHover(h, true);
            return 0;
        }
        case WM_MOUSELEAVE:
            SetHover(h, false);
            return 0;
        case WM_LBUTTONUP:
            if (const wchar_t* key = DeviceAt(h, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) })) {
                SendMessageW(g_notify, g_clickMsg, 0, reinterpret_cast<LPARAM>(key));
                return 0;
            }
            [[fallthrough]];
        case WM_RBUTTONUP:
            PostMessageW(g_notify, g_clickMsg, 0, 0);
            return 0;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

}  // namespace

namespace widget {

bool Create(HINSTANCE inst, HWND notifyWnd, UINT clickMsg, bool lightTheme) {
    Destroy();
    g_taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!g_taskbar || !FindWindowExW(g_taskbar, nullptr, L"TrayNotifyWnd", nullptr)) { g_taskbar = nullptr; return false; }
    RECT tb;
    GetWindowRect(g_taskbar, &tb);
    g_vertical = tb.bottom - tb.top > tb.right - tb.left;  // left / right taskbar: devices stacked in a column
    // Windows 11's taskbar is a XAML island; on Windows 10 the task buttons live in ReBarWindow32
    // and have to be narrowed so they never slide under the widget.
    g_rebar = FindWindowExW(g_taskbar, nullptr, L"Windows.UI.Composition.DesktopWindowContentBridge", nullptr)
                  ? nullptr
                  : FindWindowExW(g_taskbar, nullptr, L"ReBarWindow32", nullptr);
    g_notify = notifyWnd;
    g_clickMsg = clickMsg;
    g_light = lightTheme;
    g_inst = inst;

    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{ sizeof(wc) };
        wc.lpfnWndProc = WidgetProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = kClass;
        registered = RegisterClassExW(&wc) != 0;
    }
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOACTIVATE, kClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 1, 1,
                            g_taskbar, nullptr, inst, nullptr);
    if (!g_wnd) { g_taskbar = nullptr; return false; }

    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    g_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0,
                            notifyWnd, nullptr, inst, nullptr);
    if (g_tip) {
        ApplyTipTheme();
        TTTOOLINFOW ti{ sizeof(ti) };
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = notifyWnd;
        ti.uId = (UINT_PTR)g_wnd;
        ti.lpszText = const_cast<wchar_t*>(L"Wireless Battery");
        SendMessageW(g_tip, TTM_ADDTOOLW, 0, (LPARAM)&ti);
        SendMessageW(g_tip, TTM_SETMAXTIPWIDTH, 0, 600);
    }
    WatchWidgetsButton(g_taskbar);
    g_lastDpi = Dpi();
    Paint();
    g_lastW = -1;
    Reposition();
    if (!g_primaryHidden) ShowWindow(g_wnd, SW_SHOWNOACTIVATE);  // hidden when only another monitor is chosen
    return true;
}

void Destroy() {
    if (g_rebar && IsWindow(g_rebar) && g_taskbar && IsWindow(g_taskbar)) {
        // Let Explorer lay the task buttons out again over the full width.
        RECT r;
        GetClientRect(g_taskbar, &r);
        PostMessageW(g_taskbar, WM_SIZE, SIZE_RESTORED, MAKELPARAM(r.right, r.bottom));
    }
    g_rebar = nullptr;
    for (auto& m : g_mirrors) DestroyMirror(m);
    g_mirrors.clear();
    SetMeasureMirrors(false);
    g_primaryHidden = false;  // the next Create() decides again
    if (g_wbWake) WatchWidgetsButton(nullptr);
    if (g_tip) { DestroyWindow(g_tip); g_tip = nullptr; }
    if (g_wnd) { DestroyWindow(g_wnd); g_wnd = nullptr; }
    g_taskbar = nullptr;
    g_hover = false;
}

bool Alive() { return g_wnd && IsWindow(g_wnd) && g_taskbar && IsWindow(g_taskbar); }

void SetItems(const std::vector<WidgetItem>& items, const std::wstring& tooltip) {
    g_items = items;
    if (tooltip != g_tipText && g_tip) {
        g_tipText = tooltip;
        TTTOOLINFOW ti{ sizeof(ti) };
        ti.hwnd = g_notify;
        ti.lpszText = const_cast<wchar_t*>(g_tipText.c_str());
        ti.uId = (UINT_PTR)g_wnd;
        SendMessageW(g_tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
        for (const auto& m : g_mirrors) {
            ti.uId = (UINT_PTR)m.wnd;
            SendMessageW(g_tip, TTM_UPDATETIPTEXTW, 0, (LPARAM)&ti);
        }
    }
    PaintAll();
    Reposition();
}

void SetLightTheme(bool light) {
    g_light = light;
    ApplyTipTheme();
    PaintAll();
}

void SetBackground(bool on) {
    g_background = on;
    PaintAll();
}

// 切换华为标志和水印，重绘各显示器上的组件并按新尺寸重新定位。
void SetPatrioticMode(bool on) {
    g_patrioticMode = on;
    PaintAll();
    if (g_wnd) Reposition();
}

void SetLeftPosition(bool on, int offset) {
    g_fixedLeft = on;
    g_leftOffset = offset;
    if (g_wnd) Reposition();
}

// 设置设备圆环之间的间距，并更新各显示器上组件的位置。
void SetRingGap(int gap) {
    g_ringGap = gap;
    if (!g_batteryRing) return;
    PaintAll();
    if (g_wnd) Reposition();
}

void SetStacked(bool on) {
    g_stacked = on;
    PaintAll();
    if (g_wnd) Reposition();
}

// 切换圆环样式后重绘各显示器上的组件，并按新宽度重新定位。
void SetBatteryRing(bool on) {
    g_batteryRing = on;
    PaintAll();
    if (g_wnd) Reposition();
}

// 保存当前比例到组件状态，按新尺寸重绘和定位各显示器上的组件。
void SetOuduoScale(int percent) {
    g_ouduoScale = percent;
    if (!g_batteryRing) return;
    PaintAll();
    if (g_wnd) Reposition();
}

void SetMonitorChoice(const std::wstring& choice) {
    g_choice = choice.empty() ? L"all" : choice;
    SyncMirrors();  // adds, removes or hides strips right away
    if (g_wnd) Reposition();
}

std::vector<MonitorOption> OtherMonitors() {
    std::vector<MonitorOption> out;
    for (HWND b : SecondaryTaskbars()) out.push_back({ MonitorId(b), MonitorLabel(b) });
    std::sort(out.begin(), out.end(), [](const MonitorOption& a, const MonitorOption& b) { return a.label < b.label; });
    return out;
}

bool Reposition() {
    if (!Alive()) return false;
    SyncMirrors();
    if (g_primaryHidden) return true;  // only another monitor's taskbar shows the strip
    if (Dpi() != g_lastDpi) { g_lastDpi = Dpi(); Paint(); }
    HWND tray = FindWindowExW(g_taskbar, nullptr, L"TrayNotifyWnd", nullptr);
    if (!tray) return true;
    RECT tr, bar;
    GetWindowRect(tray, &tr);
    GetWindowRect(g_taskbar, &bar);
    // The taskbar can be moved between a horizontal and a vertical edge while the app runs.
    bool vertical = bar.bottom - bar.top > bar.right - bar.left;
    if (vertical != g_vertical) {
        g_vertical = vertical;
        Paint();
    }
    if (g_vertical) {
        // Left or right taskbar (PR #321): the column sits just above the notification area, centred in
        // the bar's width.
        RECT client{};
        GetClientRect(g_taskbar, &client);
        POINT anchor{ bar.left, tr.top };
        ScreenToClient(g_taskbar, &anchor);
        int top = anchor.y - g_size.cy - Px(2);
        DWORD offset = 0, osz = sizeof(offset);
        if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\WirelessBattery", L"TaskbarOffset", RRF_RT_REG_DWORD, nullptr, &offset,
                         &osz) == ERROR_SUCCESS)
            top -= Px((int)offset);
        top = std::clamp(top, 0, (int)std::max<LONG>(0, client.bottom - g_size.cy));
        int left = (int)std::max<LONG>(0, (client.right - g_size.cx) / 2);
        // Windows 10: shorten the task-button area when it would reach behind the column.
        if (g_rebar && IsWindow(g_rebar)) {
            RECT rr{};
            GetWindowRect(g_rebar, &rr);
            POINT tl{ rr.left, rr.top };
            ScreenToClient(g_taskbar, &tl);
            if (tl.y < top && tl.y + (rr.bottom - rr.top) > top)
                MoveWindow(g_rebar, tl.x, tl.y, rr.right - rr.left, top - tl.y, TRUE);
        }
        bool covered = GetWindow(g_wnd, GW_HWNDPREV) != nullptr;
        if (!covered && EqualRect(&tr, &g_lastTray) && EqualRect(&bar, &g_lastBar) && g_lastW == g_size.cy && g_lastLeft == top)
            return true;
        g_lastTray = tr;
        g_lastBar = bar;
        g_lastW = g_size.cy;
        g_lastLeft = top;
        SetWindowPos(g_wnd, HWND_TOP, left, top, g_size.cx, g_size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        return true;
    }
    // Right-to-left Windows (Hebrew, Arabic) mirrors the taskbar: client x runs from the screen's right
    // edge, so a window's client-space left edge is its screen-space right edge.
    bool rtl = GetWindowLongW(g_taskbar, GWL_EXSTYLE) & WS_EX_LAYOUTRTL;
    int edge = rtl ? tr.right : tr.left;  // screen x we sit next to
    // Windows 10: News and Interests / Weather sits immediately left of the tray. The window that hosts it
    // depends on the build: ShellFeedsTaskbarViewWindow on some, DynamicContent2 on others (e.g. 19045,
    // where the search highlights button is DynamicContent1). Both are direct children of the taskbar and
    // only a visible one counts. Its rectangle is read on every pass because the weather text changes its
    // width, so the widget follows it.
    if (!rtl)
        for (const wchar_t* cls : { L"ShellFeedsTaskbarViewWindow", L"DynamicContent2" }) {
            HWND feeds = FindWindowExW(g_taskbar, nullptr, cls, nullptr);
            if (!feeds || !IsWindowVisible(feeds)) continue;
            RECT fr;
            GetWindowRect(feeds, &fr);
            if (fr.left < edge && fr.right > fr.left) edge = fr.left;
        }
    // Step past the Widgets button when it sits where we would go.
    RECT wb = WidgetsButtonRect();
    if (wb.right > wb.left && wb.top < bar.bottom && wb.bottom > bar.top &&
        (rtl ? wb.left < edge + g_size.cx + Px(2) && wb.right > edge : wb.right > edge - g_size.cx - Px(2) && wb.left < edge))
        edge = rtl ? wb.right : wb.left;
    POINT p{ edge, bar.top };
    ScreenToClient(g_taskbar, &p);
    int left = p.x - g_size.cx - Px(2);


    // Optional user override in DPI-independent pixels (e.g. for custom padding).
    DWORD customOffset = 0, sz = sizeof(customOffset);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\WirelessBattery", L"TaskbarOffset",
                     RRF_RT_REG_DWORD, nullptr, &customOffset, &sz) == ERROR_SUCCESS) {
        left -= Px((int)customOffset);
    }

    if (g_fixedLeft && !rtl && IsXamlTaskbar(g_taskbar)) {
        RECT client{};
        GetClientRect(g_taskbar, &client);
        left = std::min(g_leftOffset, std::max(0, (int)client.right - (int)g_size.cx));
    }

    // Windows 10: Explorer re-expands the task buttons on its own layout passes; narrow them again.
    if (g_rebar && IsWindow(g_rebar)) {
        RECT rr;
        GetWindowRect(g_rebar, &rr);
        POINT tl{ rtl ? rr.right : rr.left, rr.top };
        ScreenToClient(g_taskbar, &tl);
        if (tl.x + (rr.right - rr.left) > left && left > tl.x)
            MoveWindow(g_rebar, tl.x, tl.y, left - tl.x, rr.bottom - rr.top, TRUE);
    }

    // Keep us above the taskbar's own content (our sibling windows).
    bool covered = GetWindow(g_wnd, GW_HWNDPREV) != nullptr;
    if (!covered && EqualRect(&tr, &g_lastTray) && EqualRect(&bar, &g_lastBar) && EqualRect(&wb, &g_lastWidgets) &&
        g_lastW == g_size.cx && g_lastLeft == left)
        return true;
    g_lastTray = tr;
    g_lastWidgets = wb;
    g_lastBar = bar;
    g_lastW = g_size.cx;
    g_lastLeft = left;
    SetWindowPos(g_wnd, HWND_TOP, left, 0, g_size.cx, g_size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

}  // namespace widget
