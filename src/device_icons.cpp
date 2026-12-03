#include "device_icons.h"

#include <algorithm>
#include <array>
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

constexpr wchar_t kEarbud = 0xF4C0, kHeadphone = 0xE7F6, kHeadset = 0xE95B;
constexpr wchar_t kGamepad = 0xE7FC, kMicrophone = 0xE720;

struct Icon {
    Brand brand;
    const wchar_t* id;  // 保存到注册表的编号，不随目录顺序改变。
    const wchar_t* name;
    wchar_t systemGlyph = kEarbud;  // 没有官方字形时使用同类 Windows 字形。
};

// 官方字形按目录顺序嵌入。产品线编号用于已保存的图标配置。
const Icon kIcons[] = {
    { Apple, L"apple.airpods", L"AirPods" },
    { Apple, L"apple.airpods-pro", L"AirPods Pro" },
    { Apple, L"apple.airpods-max", L"AirPods Max", kHeadphone },
    { Samsung, L"samsung.buds-round", L"Galaxy Buds / Buds2" },
    { Samsung, L"samsung.buds-live", L"Galaxy Buds Live" },
    { Samsung, L"samsung.buds-fe", L"Galaxy Buds FE" },
    { Samsung, L"samsung.buds", L"Galaxy Buds3 / Buds4" },
    { Samsung, L"samsung.buds-pro", L"Galaxy Buds3 Pro / Buds4 Pro" },
    { Vivo, L"vivo.tws", L"vivo TWS" },
    { Vivo, L"vivo.tws-pro", L"vivo TWS Pro" },
    { Vivo, L"vivo.tws-e", L"vivo TWS e" },
    { Vivo, L"vivo.buds-clip", L"vivo Buds Clip" },
    { Vivo, L"vivo.over-ear", L"vivo Over-ear", kHeadphone },
    { Vivo, L"iqoo.tws", L"iQOO TWS" },
    { Vivo, L"iqoo.tws-air", L"iQOO TWS Air" },
    { Vivo, L"iqoo.gaming-headset", L"iQOO Gaming Headset", kHeadset },
    { Xiaomi, L"xiaomi.buds", L"Xiaomi Buds" },
    { Xiaomi, L"xiaomi.buds-pro", L"Xiaomi Buds Pro" },
    { Xiaomi, L"xiaomi.openwear", L"Xiaomi OpenWear Stereo" },
    { Xiaomi, L"xiaomi.clip", L"Xiaomi Clip" },
    { Xiaomi, L"redmi.buds", L"REDMI Buds" },
    { Xiaomi, L"redmi.buds-pro", L"REDMI Buds Pro" },
    { Xiaomi, L"redmi.clip", L"REDMI Clip" },
    { Xiaomi, L"redmi.over-ear", L"REDMI Over-ear", kHeadphone },
    { Oppo, L"oppo.enco-x", L"OPPO Enco X" },
    { Oppo, L"oppo.enco-air", L"OPPO Enco Air" },
    { Oppo, L"oppo.enco-free", L"OPPO Enco Free" },
    { Oppo, L"oppo.enco-clip", L"OPPO Enco Clip" },
    { Huawei, L"huawei.freebuds", L"HUAWEI FreeBuds" },
    { Huawei, L"huawei.freebuds-pro", L"HUAWEI FreeBuds Pro" },
    { Huawei, L"huawei.freebuds-se", L"HUAWEI FreeBuds SE" },
    { Huawei, L"huawei.freeclip", L"HUAWEI FreeClip" },
    { Huawei, L"huawei.freearc", L"HUAWEI FreeArc" },
    { Honor, L"honor.earbuds-x", L"HONOR Earbuds X" },
    { Honor, L"honor.earbuds-open", L"HONOR Earbuds Open" },
    { Honor, L"honor.earbuds-clip", L"HONOR Earbuds Clip" },
    { Honor, L"honor.win", L"HONOR WIN Headset" },
    { Xbox, L"xbox.wireless", L"Xbox Wireless Controller", kGamepad },
    { Xbox, L"xbox.elite-2", L"Xbox Elite Series 2", kGamepad },
    { PlayStation, L"ps.dualshock-4", L"DualShock 4", kGamepad },
    { PlayStation, L"ps.dualsense", L"DualSense", kGamepad },
    { PlayStation, L"ps.dualsense-edge", L"DualSense Edge", kGamepad },
    { Dji, L"dji.mic", L"DJI Mic", kMicrophone },
    { Dji, L"dji.mic-2", L"DJI Mic 2", kMicrophone },
    { Dji, L"dji.mic-3", L"DJI Mic 3", kMicrophone },
    { Dji, L"dji.mic-mini", L"DJI Mic Mini", kMicrophone },
    { Dji, L"dji.mic-mini-2", L"DJI Mic Mini 2 / 2S", kMicrophone },
    { Generic, L"generic.keyboard", L"Keyboard", 0xE765 },
    { Generic, L"generic.mouse", L"Mouse", 0xE962 },
    { Generic, L"generic.headset", L"Headset", kHeadphone },
    { Generic, L"generic.gamepad", L"Gamepad", kGamepad },
    { Generic, L"generic.microphone", L"Microphone", kMicrophone },
};

constexpr int kCell = 64, kColumns = 8;

// 裁掉透明边距，读取图标资源的透明度或系统字形的覆盖率。
Mask CropIcon(const DWORD* pixels, int width, int height, int stride, bool atlas) {
    int left = width, right = 0, top = height, bottom = 0;
    auto alpha = [atlas](DWORD pixel) { return atlas ? pixel >> 24 : pixel & 255; };
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if (alpha(pixels[y * stride + x])) {
                left = std::min(left, x);
                right = std::max(right, x + 1);
                top = std::min(top, y);
                bottom = std::max(bottom, y + 1);
            }
    if (right <= left || bottom <= top) return {};
    Mask mask{ right - left, bottom - top };
    mask.a.reserve(mask.w * mask.h);
    for (int y = top; y < bottom; ++y)
        for (int x = left; x < right; ++x)
            mask.a.push_back(static_cast<BYTE>(alpha(pixels[y * stride + x])));
    return mask;
}

// 通用键盘、耳机等使用 Windows 的原生设备字形。
Mask RenderSystemGlyph(wchar_t glyph) {
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    BITMAPINFO bi{};
    bi.bmiHeader = { sizeof(BITMAPINFOHEADER), kCell, -kCell, 1, 32, BI_RGB };
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap) { DeleteDC(dc); return {}; }
    auto oldBitmap = SelectObject(dc, bitmap);
    auto* pixels = static_cast<DWORD*>(bits);
    std::fill_n(pixels, kCell * kCell, 0);
    HFONT font = nullptr;
    HGDIOBJ oldFont = nullptr;
    for (const wchar_t* face : { L"Segoe Fluent Icons", L"Segoe MDL2 Assets" }) {
        font = CreateFontW(-48, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
        oldFont = SelectObject(dc, font);
        wchar_t actual[LF_FACESIZE]{};
        GetTextFaceW(dc, ARRAYSIZE(actual), actual);
        if (_wcsicmp(face, actual) == 0) break;
        SelectObject(dc, oldFont);
        DeleteObject(font);
        font = nullptr;
    }
    if (font) {
        // 旧版 Segoe 字体可能没有耳塞字形，此时使用自带的耳机图标。
        WORD index = 0;
        if (glyph == kEarbud && GetGlyphIndicesW(dc, &glyph, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR &&
            index == 0xffff)
            glyph = kHeadphone;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        TextOutW(dc, 4, 4, &glyph, 1);
        GdiFlush();
        SelectObject(dc, oldFont);
        DeleteObject(font);
    }
    Mask result = CropIcon(pixels, kCell, kCell, kCell, false);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return result;
}

// 读取内嵌的官方字形。对应位置为空时，由选择器和任务栏显示同类系统字形。
Mask ReadOfficialIcon(size_t slot) {
    static const auto* atlas = []() -> const BITMAPINFOHEADER* {
        HMODULE module = GetModuleHandleW(nullptr);
        HRSRC resource = FindResourceW(module, L"DEVICE_ICON_ATLAS", MAKEINTRESOURCEW(2));  // RT_BITMAP
        HGLOBAL data = resource ? LoadResource(module, resource) : nullptr;
        const auto* image = data ? static_cast<const BITMAPINFOHEADER*>(LockResource(data)) : nullptr;
        if (!image || SizeofResource(module, resource) < sizeof(BITMAPINFOHEADER) ||
            image->biSize != sizeof(BITMAPINFOHEADER) || image->biBitCount != 32 ||
            image->biCompression != BI_RGB || image->biWidth != kColumns * kCell ||
            image->biHeight <= 0 || image->biHeight % kCell ||
            sizeof(BITMAPINFOHEADER) + static_cast<size_t>(image->biWidth) * image->biHeight * sizeof(DWORD) >
                SizeofResource(module, resource)) return nullptr;
        return image;
    }();
    int row = static_cast<int>(slot / kColumns) * kCell;
    if (!atlas || row + kCell > atlas->biHeight) return {};
    int column = static_cast<int>(slot % kColumns) * kCell;
    const auto* pixels = reinterpret_cast<const DWORD*>(atlas + 1);
    return CropIcon(pixels + (atlas->biHeight - row - 1) * atlas->biWidth + column,
                    kCell, kCell, -atlas->biWidth, true);
}

// 等比缩放单色字形，保留原始轮廓和抗锯齿覆盖率。
Mask FitIcon(const Icon& icon, int maxW, int maxH) {
    if (maxW <= 0 || maxH <= 0) return {};
    static std::array<Mask, std::size(kIcons)> masks;
    size_t slot = &icon - kIcons;
    auto& source = masks[slot];
    if (!source.w) {
        if (icon.brand != Generic) source = ReadOfficialIcon(slot);
        if (!source.w) source = RenderSystemGlyph(icon.systemGlyph);
    }
    if (!source.w) return {};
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
