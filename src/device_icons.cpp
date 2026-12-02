#include "device_icons.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cwctype>
#include <windowsx.h>

#include "i18n.h"

namespace device_icons {
namespace {

enum Brand { Apple, Samsung, Vivo, Xiaomi, Oppo, Huawei, Honor, Xbox, PlayStation, Dji, Generic };
const wchar_t* const kBrands[] = {
    L"Apple", L"Samsung", L"vivo / iQOO", L"Xiaomi / REDMI", L"OPPO", L"HUAWEI",
    L"HONOR", L"Xbox", L"PlayStation", L"DJI", L"Generic"
};

struct Icon {
    Brand brand;
    const wchar_t* id;  // 保存到注册表的编号，不随目录顺序改变。
    const wchar_t* name;
    const char* path;
};

// 以 24×24 为画布自绘产品轮廓。M、L、C、Z 分别表示移动、直线、三次曲线和闭合。
// 耳机使用单只正侧面或一对耳机的典型姿态，避免收纳盒盖住耳塞、耳夹和耳柄等辨识特征。
const Icon kIcons[] = {
    { Apple, L"apple.airpods", L"AirPods",
      "M5 11C2 11 1 8 3 5C5 2 10 3 11 6C12 9 9 10 8 11L8 20C8 22 5 22 5 20Z M4 7L6 6 M17 20L17 13C14 12 13 9 15 7C17 4 22 6 22 9C22 12 20 13 20 14L20 20C20 22 17 22 17 20Z" },
    { Apple, L"apple.airpods-pro", L"AirPods Pro",
      "M6 12C3 12 2 10 3 7C4 4 9 3 12 7C14 10 12 12 10 13L10 19C10 21 7 21 7 19L7 12 M11 6L14 6C17 7 17 10 14 10L13 10 M18 16C17 15 18 12 20 11C23 10 24 14 22 16L22 21L19 22L19 17Z" },
    { Apple, L"apple.airpods-max", L"AirPods Max",
      "M4 15L4 12C4 4 7 2 12 2C17 2 20 4 20 12L20 15 M6 9C9 5 15 5 18 9 M4 13L7 13C9 13 9 15 9 17L9 20C9 22 5 23 3 21L3 15Z M20 13L17 13C15 13 15 15 15 17L15 20C15 22 19 23 21 21L21 15Z" },
    { Samsung, L"samsung.buds-round", L"Galaxy Buds / Buds2",
      "M3 12C2 7 6 4 10 5C14 6 14 11 11 15C9 18 4 17 3 12Z M5 10C6 8 8 7 10 9 M14 14C15 10 20 10 22 13C24 18 20 22 16 20C14 19 13 17 14 14Z" },
    { Samsung, L"samsung.buds-live", L"Galaxy Buds Live",
      "M3 8C3 3 11 2 11 7C11 11 7 9 8 13C9 17 5 18 3 15C2 13 2 10 3 8Z M14 11C15 7 21 7 22 11C23 15 20 15 21 17C23 21 16 23 14 19C13 17 13 14 14 11Z" },
    { Samsung, L"samsung.buds-fe", L"Galaxy Buds FE",
      "M4 9L7 4L10 7C13 7 15 10 14 13C13 17 8 19 4 16C2 14 2 11 4 9Z M5 12L10 10L12 14L7 16Z M15 17L18 12L20 14C24 15 24 20 20 22C16 23 13 21 15 17Z" },
    { Samsung, L"samsung.buds", L"Galaxy Buds3 / Buds4",
      "M6 12C2 12 2 7 5 5C7 3 11 4 12 7C13 10 10 11 9 12L8 21L5 20Z M16 13C13 12 13 8 16 7C19 5 23 7 22 10C22 13 20 13 19 14L19 21L16 20Z" },
    { Samsung, L"samsung.buds-pro", L"Galaxy Buds3 Pro / Buds4 Pro",
      "M6 12C2 12 2 8 5 6C8 4 12 5 13 8C14 10 12 12 9 13L8 22L5 21Z M12 7L15 6L17 8L16 11L13 11 M7 15L6 20 M18 15C17 13 20 11 22 13C24 15 22 17 21 17L21 22L19 22Z" },
    { Vivo, L"vivo.tws", L"vivo TWS",
      "M4 12C2 10 3 7 5 5C8 3 12 4 13 7C14 10 11 12 8 12L8 20L5 21Z M5 7L7 7 M17 14C13 14 13 10 16 8C19 6 22 8 22 11C22 14 20 14 20 16L20 21L17 21Z" },
    { Vivo, L"vivo.tws-pro", L"vivo TWS Pro",
      "M5 12C2 11 2 7 6 5C9 3 13 5 13 9C13 11 11 13 9 14L8 21L5 21Z M12 6L15 5C18 6 17 10 14 10L13 10 M6 14L9 15 M18 15C16 13 18 10 20 10C24 9 24 14 22 16L22 21L19 22Z" },
    { Vivo, L"vivo.tws-e", L"vivo TWS e",
      "M4 12C2 11 2 7 5 5C8 4 11 5 12 8C13 11 10 12 8 13L8 20C8 22 5 22 5 20Z M16 12C14 11 15 8 17 7C20 6 23 8 22 11C22 13 20 14 20 15L20 21L17 21Z" },
    { Vivo, L"vivo.buds-clip", L"vivo Buds Clip",
      "M7 13C2 11 3 6 7 5C11 4 13 7 14 10C15 12 16 13 18 13C22 13 23 18 20 20C17 22 13 19 14 16 M7 13C6 12 6 10 8 9" },
    { Vivo, L"vivo.over-ear", L"vivo Over-ear",
      "M4 15L4 11C4 6 7 3 12 3C17 3 20 6 20 11L20 15 M4 13L7 13L8 21L5 21C3 21 2 19 2 17C2 15 3 13 4 13Z M20 13L17 13L16 21L19 21C21 21 22 19 22 17C22 15 21 13 20 13Z" },
    { Vivo, L"iqoo.tws", L"iQOO TWS",
      "M5 13C2 12 2 8 5 6C9 3 13 5 13 8C13 11 10 12 9 14L8 22L5 21Z M10 7L13 10L16 8L15 5Z M17 16C15 13 18 10 21 11C24 12 22 15 21 17L21 22L18 22Z" },
    { Vivo, L"iqoo.tws-air", L"iQOO TWS Air",
      "M5 11C2 10 3 6 6 4C9 3 13 5 12 8C12 10 10 11 8 12L7 21L4 21Z M6 7L8 7 M16 13C13 12 15 8 18 7C21 6 23 8 22 11L19 14L19 21L16 21Z" },
    { Vivo, L"iqoo.gaming-headset", L"iQOO Gaming Headset",
      "M3 14L3 11C3 5 6 2 12 2C18 2 21 5 21 11L21 14 M4 12L8 13L8 20L3 21L1 18L1 15Z M20 12L16 13L16 20L21 21L23 18L23 15Z M5 21L8 23L12 23" },
    { Xiaomi, L"xiaomi.buds", L"Xiaomi Buds",
      "M4 12C1 10 2 6 5 5C8 3 13 5 12 8C12 10 10 11 9 12L8 21L5 21Z M15 14C13 12 14 9 17 8C21 6 24 9 22 12C21 14 20 14 20 16L20 21L17 22Z" },
    { Xiaomi, L"xiaomi.buds-pro", L"Xiaomi Buds Pro",
      "M5 13C2 12 2 8 5 6C8 4 12 4 13 8C14 11 11 13 9 14L8 21L5 20Z M12 6L16 6L17 9L13 11 M6 15L9 15 M18 16C15 14 17 11 20 11C24 11 24 14 22 16L22 21L19 22Z" },
    { Xiaomi, L"xiaomi.openwear", L"Xiaomi OpenWear Stereo",
      "M5 15C2 14 1 11 3 7C5 3 11 2 15 5C18 7 19 10 18 13 M5 15L5 19C7 22 11 21 12 18C13 15 9 13 5 15Z M18 12C23 12 24 17 21 20C18 22 15 20 16 17Z" },
    { Xiaomi, L"xiaomi.clip", L"Xiaomi Clip",
      "M5 13C1 12 2 8 5 6C8 4 12 5 14 8L17 12 M5 13L10 12 M17 12C22 10 24 14 22 18C20 21 15 21 14 18C13 16 14 13 17 12Z" },
    { Xiaomi, L"redmi.buds", L"REDMI Buds",
      "M5 12C2 11 2 7 5 5C8 4 12 5 12 8C12 10 10 12 8 12L8 22L5 22Z M16 13C14 11 15 8 18 7C21 6 23 8 22 11L20 14L20 22L17 22Z M6 8L8 7" },
    { Xiaomi, L"redmi.buds-pro", L"REDMI Buds Pro",
      "M5 13C2 11 2 7 5 6C8 4 12 5 13 8C14 11 11 12 9 13L9 21L5 21Z M11 6L15 5L17 8L15 11L13 11 M17 16C15 14 17 11 20 11C24 11 24 15 22 16L22 21L19 22Z" },
    { Xiaomi, L"redmi.clip", L"REDMI Clip",
      "M5 13C1 13 2 7 5 5C8 3 12 4 14 8L17 13 M5 13L8 12 M17 13C20 11 23 12 23 16C23 19 20 21 17 20C13 19 14 15 17 13Z" },
    { Xiaomi, L"redmi.over-ear", L"REDMI Over-ear",
      "M3 14L3 11C3 5 7 3 12 3C17 3 21 5 21 11L21 14 M5 12L8 13L9 21L5 22C1 22 1 14 5 12Z M19 12L16 13L15 21L19 22C23 22 23 14 19 12Z M7 7C10 5 14 5 17 7" },
    { Oppo, L"oppo.enco-x", L"OPPO Enco X",
      "M5 12C2 11 2 7 6 5C9 3 13 5 13 8C13 11 10 13 9 13L8 21L5 21Z M12 6L15 6C18 7 17 10 14 10L13 10 M18 15C16 13 18 10 21 10C24 11 23 14 22 16L21 21L18 21Z" },
    { Oppo, L"oppo.enco-air", L"OPPO Enco Air",
      "M5 11C2 10 2 7 5 5C8 3 12 4 12 7C13 10 10 11 8 12L8 22L5 22Z M5 7L7 6 M16 13C14 12 14 9 16 8C19 6 23 7 23 10C23 13 20 13 20 15L20 22L17 22Z" },
    { Oppo, L"oppo.enco-free", L"OPPO Enco Free",
      "M5 12C1 11 2 7 5 6C8 4 12 5 13 8C13 11 10 12 9 13L9 20L6 21Z M14 7L17 7L17 10L13 11 M18 15C15 13 18 10 21 11C24 12 23 15 22 17L22 21L19 22Z" },
    { Oppo, L"oppo.enco-clip", L"OPPO Enco Clip",
      "M6 14C2 14 1 10 3 7C5 4 10 4 13 7L17 12 M6 14C6 12 7 10 9 10 M17 12C20 10 24 12 23 16C22 20 18 21 15 19C13 17 15 14 17 12Z" },
    { Huawei, L"huawei.freebuds", L"HUAWEI FreeBuds",
      "M5 14C1 14 2 9 5 7C8 4 9 3 12 4C15 6 13 10 10 11L9 16C8 20 5 21 4 18Z M17 16C14 16 15 12 17 11C20 8 23 10 23 12C23 15 21 15 20 17L20 20C19 23 16 23 16 20Z" },
    { Huawei, L"huawei.freebuds-pro", L"HUAWEI FreeBuds Pro",
      "M4 13C1 12 2 8 5 6C8 4 12 5 13 8C14 11 11 12 10 13L10 21L5 21L5 13Z M12 6L16 5L17 8L16 11L13 11 M18 16C15 15 16 12 19 11C22 10 24 12 23 14L22 16L22 22L18 22Z" },
    { Huawei, L"huawei.freebuds-se", L"HUAWEI FreeBuds SE",
      "M5 12C2 10 2 7 5 5C8 3 11 5 12 8C13 11 10 12 8 12L8 21L5 21Z M16 13C13 11 14 8 17 7C20 5 23 8 22 11C22 13 20 14 20 15L20 21L17 21Z" },
    { Huawei, L"huawei.freeclip", L"HUAWEI FreeClip",
      "M9 8C9 4 13 3 17 5C20 7 21 10 20 13 M9 8C7 6 4 7 3 10C0 14 4 18 8 16C11 14 11 10 9 8Z M20 13C17 11 14 14 15 18C16 21 21 22 22 18C23 16 22 14 20 13Z" },
    { Huawei, L"huawei.freearc", L"HUAWEI FreeArc",
      "M4 14C1 12 2 8 5 5C8 2 12 3 15 5C18 7 19 9 19 13 M4 14C6 11 11 12 12 15C13 19 10 22 6 21C2 20 2 16 4 14Z M19 13L22 14L22 20L18 21L16 18Z" },
    { Honor, L"honor.earbuds-x", L"HONOR Earbuds X",
      "M4 12C1 11 2 7 5 5C8 3 13 5 12 8C12 11 10 12 8 12L8 21L5 21Z M16 13C13 11 15 8 18 7C21 6 23 8 22 11L20 14L20 21L17 21Z M4 8L6 7" },
    { Honor, L"honor.earbuds-open", L"HONOR Earbuds Open",
      "M3 13C1 11 2 7 5 5C8 3 12 3 15 5C18 7 19 9 19 13 M3 13C6 11 10 13 11 16C12 19 8 21 5 20C2 19 1 16 3 13Z M19 13C23 13 23 17 22 19C20 22 16 21 16 18C16 16 17 14 19 13Z" },
    { Honor, L"honor.earbuds-clip", L"HONOR Earbuds Clip",
      "M7 13C3 14 1 10 4 7C6 4 11 4 14 7C16 9 17 11 17 13 M7 13L10 12 M17 13C20 11 24 13 23 17C22 20 18 22 15 19C13 17 14 14 17 13Z" },
    { Honor, L"honor.win", L"HONOR WIN Headset",
      "M3 14L3 11C3 5 7 2 12 2C17 2 21 5 21 11L21 14 M5 12L9 14L9 20L5 22L2 20L2 15Z M19 12L15 14L15 20L19 22L22 20L22 15Z M6 16L6 19 M18 16L18 19" },
    { Xbox, L"xbox.wireless", L"Xbox Wireless Controller",
      "M3 8C4 4 8 4 12 5C16 4 20 4 21 8L23 17C24 21 21 22 19 19L16 16L8 16L5 19C3 22 0 21 1 17Z M5 9C5 7 8 7 8 9C8 11 5 11 5 9Z M14 13C14 11 17 11 17 13C17 15 14 15 14 13Z M9 12L9 15 M8 13L11 13 M17 9L20 9 M18 8L18 11" },
    { Xbox, L"xbox.elite-2", L"Xbox Elite Series 2",
      "M3 8C4 4 8 4 12 5C16 4 20 4 21 8L23 17C24 21 21 22 19 19L16 16L8 16L5 19C3 22 0 21 1 17Z M5 9C5 7 8 7 8 9C8 11 5 11 5 9Z M14 13C14 11 17 11 17 13C17 15 14 15 14 13Z M8 13L10 11L12 13L10 15Z M17 9L20 9 M18 8L18 11 M3 16L5 17 M19 17L21 16" },
    { PlayStation, L"ps.dualshock-4", L"DualShock 4",
      "M3 8C3 5 6 5 8 6L16 6C18 5 21 5 21 8L23 17C23 21 20 22 18 18L16 16L8 16L6 18C4 22 1 21 1 17Z M9 7L15 7L15 10L9 10Z M5 8L5 12 M3 10L7 10 M17 10L21 10 M19 8L19 12 M8 14C8 12 11 12 11 14C11 16 8 16 8 14Z M13 14C13 12 16 12 16 14C16 16 13 16 13 14Z" },
    { PlayStation, L"ps.dualsense", L"DualSense",
      "M1 18L3 9C4 5 7 4 9 5L15 5C17 4 20 5 21 9L23 18C24 21 22 23 19 21L15 17L9 17L5 21C2 23 0 21 1 18Z M8 6L16 6L15 10L9 10Z M5 9L5 13 M3 11L7 11 M17 11L21 11 M19 9L19 13 M8 14C8 12 11 12 11 14C11 16 8 16 8 14Z M13 14C13 12 16 12 16 14C16 16 13 16 13 14Z" },
    { PlayStation, L"ps.dualsense-edge", L"DualSense Edge",
      "M1 18L3 9C4 5 7 4 9 5L15 5C17 4 20 5 21 9L23 18C24 21 22 23 19 21L15 17L9 17L5 21C2 23 0 21 1 18Z M8 6L16 6L15 10L9 10Z M5 9L5 13 M3 11L7 11 M17 11L21 11 M19 9L19 13 M8 14C8 12 11 12 11 14C11 16 8 16 8 14Z M13 14C13 12 16 12 16 14C16 16 13 16 13 14Z M6 17L8 19 M16 19L18 17" },
    { Dji, L"dji.mic", L"DJI Mic",
      "M7 4L17 4C19 4 20 5 20 7L20 20L4 20L4 7C4 5 5 4 7 4Z M8 7L16 7 M8 9L16 9 M7 17L11 17 M4 13L2 13L2 17L4 17" },
    { Dji, L"dji.mic-2", L"DJI Mic 2",
      "M7 3L17 3C19 3 20 4 20 6L20 19C20 21 19 22 17 22L7 22C5 22 4 21 4 19L4 6C4 4 5 3 7 3Z M5 7L19 7 M8 5L16 5 M14 17L17 17 M20 10L22 10L22 16L20 16" },
    { Dji, L"dji.mic-3", L"DJI Mic 3",
      "M7 5L16 5C20 5 22 8 22 12C22 17 19 20 15 20L8 20C4 20 2 17 2 13C2 8 4 5 7 5Z M5 12C5 8 10 7 12 10C14 13 12 17 8 17C6 17 5 15 5 12Z M16 9L19 9 M16 12L19 12" },
    { Dji, L"dji.mic-mini", L"DJI Mic Mini",
      "M7 5L17 5C20 5 21 7 21 10L21 15C21 18 19 20 16 20L7 20C4 20 3 18 3 15L3 10C3 7 4 5 7 5Z M7 6L7 19 M10 8L16 8 M10 11L14 11 M17 16L18 16" },
    { Dji, L"dji.mic-mini-2", L"DJI Mic Mini 2 / 2S",
      "M7 5L17 5C20 5 22 7 22 10L22 15C22 18 20 20 17 20L7 20C4 20 2 18 2 15L2 10C2 7 4 5 7 5Z M6 8L18 8L18 17L6 17Z M9 11L15 11 M10 14L14 14" },
    { Generic, L"generic.keyboard", L"Keyboard",
      "M2 6L22 6L22 18L2 18Z M5 9L6 9 M9 9L10 9 M14 9L15 9 M18 9L19 9 M5 12L6 12 M9 12L10 12 M14 12L15 12 M18 12L19 12 M7 15L17 15" },
    { Generic, L"generic.mouse", L"Mouse",
      "M5 9C5 5 8 2 12 2C16 2 19 5 19 9L19 15C19 19 16 22 12 22C8 22 5 19 5 15Z M5 10L19 10 M12 5L12 8" },
    { Generic, L"generic.headset", L"Headset",
      "M3 16L3 12C3 6 7 3 12 3C17 3 21 6 21 12L21 16 M3 13L7 13L7 20L4 20C2 20 2 18 2 16Z M21 13L17 13L17 20L20 20C22 20 22 18 22 16Z" },
    { Generic, L"generic.gamepad", L"Gamepad",
      "M3 9C4 6 6 6 9 7L15 7C18 6 20 6 21 9L23 16C24 20 20 21 18 18L15 15L9 15L6 18C4 21 0 20 1 16Z M6 9L6 14 M4 11L9 11 M16 11L20 11" },
    { Generic, L"generic.microphone", L"Microphone",
      "M12 2C15 2 16 4 16 7L16 12C16 15 14 16 12 16C10 16 8 15 8 12L8 7C8 4 9 2 12 2Z M5 11L5 12C5 16 8 19 12 19C16 19 19 16 19 12L19 11 M12 19L12 22 M8 22L16 22" },
};

constexpr int kScale = 4;
constexpr int kSide = 28 * kScale;

// 把单线轮廓画到较大的灰度蒙版，缩小后仍能区分耳柄、摇杆等细节。
Mask Rasterize(const Icon& icon) {
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), kSide, -kSide, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) { DeleteDC(dc); return {}; }
    auto oldBitmap = SelectObject(dc, bitmap);
    auto* pixels = static_cast<DWORD*>(bits);
    std::fill_n(pixels, kSide * kSide, 0);
    LOGBRUSH brush{ BS_SOLID, RGB(255, 255, 255), 0 };
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND, 6, &brush, 0, nullptr);
    auto oldPen = SelectObject(dc, pen);
    const char* p = icon.path;
    auto point = [&]() {
        char* end;
        long x = std::strtol(p, &end, 10);
        long y = std::strtol(end, &end, 10);
        p = end;
        return POINT{ (x + 2) * kScale, (y + 2) * kScale };
    };
    BeginPath(dc);
    while (*p) {
        switch (*p++) {
            case 'M': { POINT xy = point(); MoveToEx(dc, xy.x, xy.y, nullptr); break; }
            case 'L': { POINT xy = point(); LineTo(dc, xy.x, xy.y); break; }
            case 'C': { POINT curve[] = { point(), point(), point() }; PolyBezierTo(dc, curve, 3); break; }
            case 'Z': CloseFigure(dc); break;
        }
    }
    EndPath(dc);
    StrokePath(dc);
    GdiFlush();

    int left = kSide, right = 0, top = kSide, bottom = 0;
    for (int y = 0; y < kSide; ++y)
        for (int x = 0; x < kSide; ++x)
            if (pixels[y * kSide + x] & 0xff) {
                left = std::min(left, x);
                right = std::max(right, x + 1);
                top = std::min(top, y);
                bottom = std::max(bottom, y + 1);
            }
    Mask mask;
    if (right > left && bottom > top) {
        mask.w = right - left;
        mask.h = bottom - top;
        mask.a.reserve(mask.w * mask.h);
        for (int y = top; y < bottom; ++y)
            for (int x = left; x < right; ++x)
                mask.a.push_back(static_cast<BYTE>(pixels[y * kSide + x]));
    }
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return mask;
}

// 在实际空间内等比缩小，按覆盖率平均采样，供任务栏图标及选择窗口共用。
Mask FitIcon(const Icon& icon, int maxW, int maxH) {
    static std::array<Mask, std::size(kIcons)> masks;
    auto& source = masks[&icon - kIcons];
    if (!source.w) source = Rasterize(icon);
    if (!source.w || maxW <= 0 || maxH <= 0) return {};
    int w = std::min(maxW, std::max(1, MulDiv(maxH, source.w, source.h)));
    int h = std::clamp(MulDiv(w, source.h, source.w), 1, maxH);
    Mask result{ w, h, std::vector<BYTE>(w * h) };
    for (int y = 0; y < h; ++y) {
        int top = y * source.h / h, bottom = ((y + 1) * source.h + h - 1) / h;
        for (int x = 0; x < w; ++x) {
            int left = x * source.w / w, right = ((x + 1) * source.w + w - 1) / w;
            int sum = 0;
            for (int sy = top; sy < bottom; ++sy)
                for (int sx = left; sx < right; ++sx)
                    sum += source.a[sy * source.w + sx];
            result.a[y * w + x] = sum / ((right - left) * (bottom - top));
        }
    }
    return result;
}

enum { IDC_BRAND = 101, IDC_MODELS, IDC_DEVICE, IDC_BRAND_LABEL, IDC_MODEL_LABEL, IDC_DEFAULT };

// 切换品牌后只列出该品牌的产品线，并保留已确认图标的选中状态。
void FillModels(HWND dialog, int brand, const std::wstring& selected) {
    HWND list = GetDlgItem(dialog, IDC_MODELS);
    ListBox_ResetContent(list);
    for (const auto& icon : kIcons) {
        if (icon.brand != brand) continue;
        int row = ListBox_AddString(list, T(icon.name));
        if (row < 0) continue;
        ListBox_SetItemData(list, row, &icon);
        if (selected == icon.id) ListBox_SetCurSel(list, row);
    }
    EnableWindow(GetDlgItem(dialog, IDOK), ListBox_GetCurSel(list) >= 0);
}

// 绘制缩略图和名称，跟随系统列表的普通及选中颜色。
void DrawModel(const DRAWITEMSTRUCT& item) {
    const RECT& r = item.rcItem;
    bool selected = (item.itemState & ODS_SELECTED) != 0;
    int background = selected ? COLOR_HIGHLIGHT : COLOR_WINDOW;
    COLORREF fg = GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT);
    COLORREF bg = GetSysColor(background);
    FillRect(item.hDC, &r, GetSysColorBrush(background));
    if (item.itemID == static_cast<UINT>(-1) || !item.itemData) return;
    auto& icon = *reinterpret_cast<const Icon*>(item.itemData);
    int height = r.bottom - r.top;
    int side = height - 6;
    auto mask = FitIcon(icon, side, side);
    if (mask.w) {
        std::vector<DWORD> pixels(mask.a.size());
        for (size_t i = 0; i < pixels.size(); ++i) {
            int a = mask.a[i];
            auto blend = [a](int front, int back) { return (front * a + back * (255 - a)) / 255; };
            pixels[i] = (blend(GetRValue(fg), GetRValue(bg)) << 16)
                      | (blend(GetGValue(fg), GetGValue(bg)) << 8)
                      | blend(GetBValue(fg), GetBValue(bg));
        }
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), mask.w, -mask.h, 1, 32, BI_RGB };
        SetDIBitsToDevice(item.hDC, r.left + (height - mask.w) / 2, r.top + (height - mask.h) / 2,
                          mask.w, mask.h, 0, 0, 0, mask.h, pixels.data(), &bi, DIB_RGB_COLORS);
    }
    RECT label = r;
    label.left += height + 4;
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, fg);
    DrawTextW(item.hDC, T(icon.name), -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (item.itemState & ODS_FOCUS) DrawFocusRect(item.hDC, &r);
}

struct Choice {
    const std::wstring& name;
    std::wstring& id;
};

// 处理产品预览、确认、取消和恢复默认，只有确认或恢复默认才写回选项。
INT_PTR CALLBACK IconDialog(HWND dialog, UINT msg, WPARAM wp, LPARAM lp) {
    auto* choice = reinterpret_cast<Choice*>(GetWindowLongPtrW(dialog, DWLP_USER));
    switch (msg) {
        case WM_INITDIALOG: {
            choice = reinterpret_cast<Choice*>(lp);
            SetWindowLongPtrW(dialog, DWLP_USER, lp);
            SetWindowTextW(dialog, T(L"Change device icon"));
            SetDlgItemTextW(dialog, IDC_DEVICE, choice->name.c_str());
            SetDlgItemTextW(dialog, IDC_BRAND_LABEL, T(L"Brand"));
            SetDlgItemTextW(dialog, IDC_MODEL_LABEL, T(L"Product line"));
            SetDlgItemTextW(dialog, IDC_DEFAULT, T(L"Restore default icon"));
            SetDlgItemTextW(dialog, IDOK, T(L"OK"));
            SetDlgItemTextW(dialog, IDCANCEL, T(L"Cancel"));
            HWND brand = GetDlgItem(dialog, IDC_BRAND);
            for (const wchar_t* name : kBrands) ComboBox_AddString(brand, T(name));
            int initialBrand = Generic;
            for (const auto& icon : kIcons)
                if (choice->id == icon.id) { initialBrand = icon.brand; break; }
            ComboBox_SetCurSel(brand, initialBrand);
            ListBox_SetItemHeight(GetDlgItem(dialog, IDC_MODELS), 0, MulDiv(36, GetDpiForWindow(dialog), 96));
            FillModels(dialog, initialBrand, choice->id);
            return TRUE;
        }
        case WM_DRAWITEM:
            if (wp == IDC_MODELS) {
                DrawModel(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
                return TRUE;
            }
            break;
        case WM_COMMAND: {
            HWND list = GetDlgItem(dialog, IDC_MODELS);
            int row = ListBox_GetCurSel(list);
            switch (LOWORD(wp)) {
                case IDC_BRAND:
                    if (HIWORD(wp) == CBN_SELCHANGE)
                        FillModels(dialog, ComboBox_GetCurSel(GetDlgItem(dialog, IDC_BRAND)), choice->id);
                    return TRUE;
                case IDC_MODELS:
                    if (HIWORD(wp) == LBN_SELCHANGE) EnableWindow(GetDlgItem(dialog, IDOK), row >= 0);
                    if (HIWORD(wp) == LBN_DBLCLK) SendMessageW(dialog, WM_COMMAND, IDOK, 0);
                    return TRUE;
                case IDOK:
                    if (row >= 0) {
                        choice->id = reinterpret_cast<const Icon*>(ListBox_GetItemData(list, row))->id;
                        EndDialog(dialog, IDOK);
                    }
                    return TRUE;
                case IDC_DEFAULT:
                    choice->id.clear();
                    EndDialog(dialog, IDOK);
                    return TRUE;
                case IDCANCEL:
                    EndDialog(dialog, IDCANCEL);
                    return TRUE;
            }
            break;
        }
    }
    return FALSE;
}

}

const wchar_t* MatchDevice(const DeviceStatus& device) {
    std::wstring model;
    for (wchar_t c : device.name)
        if (!iswspace(c) && c != L'-' && c != L'_') model += static_cast<wchar_t>(towlower(c));
    auto has = [&](const wchar_t* text) { return model.find(text) != std::wstring::npos; };
    auto from = [&](const wchar_t* prefix) { return device.key.rfind(prefix, 0) == 0; };

    if (has(L"airpods") || from(L"airpods:")) {
        if (has(L"airpodsmax") || from(L"airpods:200A:")) return L"apple.airpods-max";
        if (has(L"airpodspro") || from(L"airpods:2014:") || from(L"airpods:2027:")) return L"apple.airpods-pro";
        if (has(L"airpods")) return L"apple.airpods";
    }
    if (has(L"galaxybuds") || from(L"galaxybuds:") ||
        ((has(L"samsung") || device.vid == 0x04E8) && has(L"buds"))) {
        if (has(L"budslive")) return L"samsung.buds-live";
        if (has(L"budsfe")) return L"samsung.buds-fe";
        if (has(L"buds3pro") || has(L"buds4pro")) return L"samsung.buds-pro";
        if (has(L"buds3") || has(L"buds4")) return L"samsung.buds";
        return L"samsung.buds-round";
    }
    if (has(L"iqoo")) {
        if (has(L"twsair")) return L"iqoo.tws-air";
        if (has(L"tws")) return L"iqoo.tws";
        if (has(L"头戴") || has(L"headset") || has(L"headphones")) return L"iqoo.gaming-headset";
    }
    if (has(L"vivo")) {
        if (has(L"budsclip") || has(L"耳夹")) return L"vivo.buds-clip";
        if (has(L"头戴") || has(L"headphones") || has(L"overear")) return L"vivo.over-ear";
        if (has(L"tws")) {
            if (has(L"pro")) return L"vivo.tws-pro";
            if (!model.empty() && model.back() == L'e') return L"vivo.tws-e";
            return L"vivo.tws";
        }
    }
    if (has(L"redmi") || has(L"红米")) {
        if (has(L"clip") || has(L"耳夹")) return L"redmi.clip";
        if (has(L"头戴") || has(L"headphones") || has(L"overear")) return L"redmi.over-ear";
        if (has(L"buds")) return has(L"pro") ? L"redmi.buds-pro" : L"redmi.buds";
    }
    if (has(L"xiaomi") || has(L"小米")) {
        if (has(L"clip") || has(L"耳夹")) return L"xiaomi.clip";
        if (has(L"openwear") || has(L"开放式")) return L"xiaomi.openwear";
        if (has(L"buds")) return has(L"pro") ? L"xiaomi.buds-pro" : L"xiaomi.buds";
    }
    if (has(L"enco")) {
        if (has(L"encoclip")) return L"oppo.enco-clip";
        if (has(L"encoair")) return L"oppo.enco-air";
        if (has(L"encofree")) return L"oppo.enco-free";
        if (has(L"encox")) return L"oppo.enco-x";
    }
    if (has(L"freeclip")) return L"huawei.freeclip";
    if (has(L"freearc")) return L"huawei.freearc";
    if (has(L"freebuds")) {
        if (has(L"pro")) return L"huawei.freebuds-pro";
        if (has(L"freebudsse")) return L"huawei.freebuds-se";
        return L"huawei.freebuds";
    }
    if (has(L"honor") || has(L"荣耀")) {
        if ((has(L"earbuds") || has(L"耳机")) && (has(L"clip") || has(L"耳夹"))) return L"honor.earbuds-clip";
        if ((has(L"earbuds") || has(L"耳机")) && (has(L"open") || has(L"开放式"))) return L"honor.earbuds-open";
        if (has(L"earbudsx")) return L"honor.earbuds-x";
        if (has(L"win") && (has(L"headset") || has(L"耳机"))) return L"honor.win";
    }
    if (device.kind == DeviceKind::Gamepad) {
        if (has(L"dualsenseedge") || from(L"ps:0DF2:")) return L"ps.dualsense-edge";
        if (has(L"dualsense") || from(L"ps:0CE6:")) return L"ps.dualsense";
        if (has(L"dualshock4") || from(L"ps:05C4:") || from(L"ps:09CC:") || from(L"ps:0BA0:")) return L"ps.dualshock-4";
        if (has(L"xbox") || from(L"xinput:") || (from(L"xbox:") && device.vid == 0x045E))
            return has(L"elite") ? L"xbox.elite-2" : L"xbox.wireless";
    }
    if ((has(L"dji") || has(L"大疆")) && has(L"mic")) {
        if (has(L"micmini2")) return L"dji.mic-mini-2";
        if (has(L"micmini")) return L"dji.mic-mini";
        if (has(L"mic3")) return L"dji.mic-3";
        if (has(L"mic2")) return L"dji.mic-2";
        return L"dji.mic";
    }
    return L"";
}

// 查找指定编号对应的内置图标，选择和渲染共用同一份目录。
static const Icon* FindIcon(const std::wstring& id) {
    if (!id.empty())
        for (const auto& icon : kIcons)
            if (id == icon.id) return &icon;
    return nullptr;
}

const wchar_t* ResolveId(const DeviceStatus& device, const std::wstring& customId) {
    if (const auto* icon = FindIcon(customId)) return icon->id;
    return MatchDevice(device);
}

Mask Render(const std::wstring& id, int maxW, int maxH) {
    const auto* icon = FindIcon(id);
    return icon ? FitIcon(*icon, maxW, maxH) : Mask{};
}

bool Choose(HINSTANCE instance, HWND owner, const std::wstring& deviceName, std::wstring& id) {
    Choice choice{ deviceName, id };
    return DialogBoxParamW(instance, L"DEVICE_ICON_PICKER", owner, IconDialog, reinterpret_cast<LPARAM>(&choice)) == IDOK;
}

}
