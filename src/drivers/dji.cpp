#include "dji.h"
#include "dji_protocol.h"

#include <cfgmgr32.h>
#include <newdev.h>
#include <setupapi.h>
#include <winusb.h>
#include <algorithm>
#include <cwchar>

namespace dji {
namespace {
constexpr wchar_t target[] = L"USB\\VID_2CA3&PID_4011&MI_06";

// Match the exact child device. The composite parent and audio sibling are never selected.
struct ReceiverSet {
    HDEVINFO set = SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT);
    SP_DEVINFO_DATA dev{sizeof(dev)};
    DWORD index = 0;
    wchar_t id[MAX_DEVICE_ID_LEN]{};
    ~ReceiverSet() { if (set != INVALID_HANDLE_VALUE) SetupDiDestroyDeviceInfoList(set); }
    bool next() {
        while (set != INVALID_HANDLE_VALUE && SetupDiEnumDeviceInfo(set, index++, &dev)) {
            if (SetupDiGetDeviceInstanceIdW(set, &dev, id, ARRAYSIZE(id), nullptr) &&
                _wcsnicmp(id, target, ARRAYSIZE(target)-1) == 0 && id[ARRAYSIZE(target)-1] == L'\\') return true;
        }
        return false;
    }
    bool missing() {
        ULONG flags = 0, problem = 0;
        return CM_Get_DevNode_Status(&flags, &problem, dev.DevInst, 0) == CR_SUCCESS && problem == CM_PROB_FAILED_INSTALL;
    }
};

DWORD install(ReceiverSet& rx, decltype(&DiInstallDevice) installDevice) {
    SP_DEVINSTALL_PARAMS_W params{sizeof(params)};
    if (!SetupDiGetDeviceInstallParamsW(rx.set, &rx.dev, &params)) return GetLastError();
    wchar_t windows[MAX_PATH]{};
    if (!GetWindowsDirectoryW(windows, MAX_PATH)) return GetLastError();
    if (swprintf(params.DriverPath, MAX_PATH, L"%ls\\INF\\winusb.inf", windows) < 0) return ERROR_BUFFER_OVERFLOW;
    params.Flags |= DI_ENUMSINGLEINF;
    params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (!SetupDiSetDeviceInstallParamsW(rx.set, &rx.dev, &params) ||
        !SetupDiBuildDriverInfoList(rx.set, &rx.dev, SPDIT_CLASSDRIVER)) return GetLastError();
    SP_DRVINFO_DATA_W driver{sizeof(driver)};
    for (DWORD i = 0; SetupDiEnumDriverInfoW(rx.set, &rx.dev, SPDIT_CLASSDRIVER, i, &driver); ++i) {
        DWORD size = 0;
        SetupDiGetDriverInfoDetailW(rx.set, &rx.dev, &driver, nullptr, 0, &size);
        if (size < sizeof(SP_DRVINFO_DETAIL_DATA_W)) continue;
        std::vector<BYTE> bytes(size);
        auto detail = reinterpret_cast<SP_DRVINFO_DETAIL_DATA_W*>(bytes.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDriverInfoDetailW(rx.set, &rx.dev, &driver, detail, size, nullptr) ||
            _wcsicmp(detail->HardwareID, L"USB\\MS_COMP_WINUSB") != 0) continue;
        HKEY key = SetupDiOpenDevRegKey(rx.set, &rx.dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE | KEY_SET_VALUE);
        if (key == INVALID_HANDLE_VALUE) return GetLastError();
        // WinUSB publishes these GUIDs when the device starts. Preserve any existing list.
        DWORD type = 0, len = 0;
        LONG err = RegQueryValueExW(key, L"DeviceInterfaceGUIDs", nullptr, &type, nullptr, &len);
        bool addGuid = err == ERROR_FILE_NOT_FOUND;
        if (addGuid) {
            const wchar_t ids[] = L"{866C4635-49A7-4AFE-BC27-64CB54DE2B90}\0";
            err = RegSetValueExW(key, L"DeviceInterfaceGUIDs", 0, REG_MULTI_SZ,
                                 reinterpret_cast<const BYTE*>(ids), sizeof(ids));
        } else if (err == ERROR_SUCCESS && (type != REG_MULTI_SZ || len <= sizeof(wchar_t))) err = ERROR_INVALID_DATA;
        if (err != ERROR_SUCCESS) { RegCloseKey(key); return err; }
        BOOL reboot = FALSE;
        if (!installDevice(nullptr, rx.set, &rx.dev, &driver, 0, &reboot)) {
            DWORD failure = GetLastError();
            if (addGuid) RegDeleteValueW(key, L"DeviceInterfaceGUIDs");
            RegCloseKey(key);
            return failure;
        }
        RegCloseKey(key);
        return reboot ? ERROR_SUCCESS_REBOOT_REQUIRED : ERROR_SUCCESS;
    }
    return ERROR_NO_MATCH;
}

bool readStatus(const wchar_t* path, const wchar_t* id, PollContext& ctx) {
    HANDLE file = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    WINUSB_INTERFACE_HANDLE usb = nullptr;
    bool got = false;
    std::array<Transmitter, 2> slots{};
    if (WinUsb_Initialize(file, &usb)) {
        USB_INTERFACE_DESCRIPTOR iface{};
        ULONG timeout = 250;
        if (WinUsb_QueryInterfaceSettings(usb, 0, &iface) && iface.bInterfaceNumber == 6 &&
            iface.bInterfaceClass == 0xff && iface.bInterfaceSubClass == 0xf0 &&
            WinUsb_SetPipePolicy(usb, 0x86, PIPE_TRANSFER_TIMEOUT, sizeof(timeout), &timeout)) {
            std::vector<BYTE> pending;
            const ULONGLONG start = GetTickCount64();
            const ULONGLONG until = start + 1500;
            bool caughtUp = false;
            while (!got && GetTickCount64() < until) {
                BYTE packet[512]; ULONG n = 0;
                const ULONGLONG readStart = GetTickCount64();
                if (!WinUsb_ReadPipe(usb, 0x86, packet, sizeof(packet), &n, nullptr)) {
                    if (GetLastError() == ERROR_SEM_TIMEOUT) { caughtUp = true; continue; }
                    break;
                }
                // Already buffered transfers return immediately on open. Wait for live traffic
                // before publishing a status so an old charging flag does not win the refresh.
                if (GetTickCount64() - readStart >= 30) caughtUp = true;
                pending.insert(pending.end(), packet, packet + n);
                size_t i = 0;
                while (pending.size() - i >= 3) {
                    const BYTE* f = pending.data() + i;
                    if (f[0] != 0x55 || f[2] != 4 || f[1] < 14) { ++i; continue; }
                    if (pending.size() - i < f[1]) break;
                    if (caughtUp && DecodeStatus(f, f[1], slots)) got = true;  // keep newest valid status in this transfer
                    i += f[1];
                }
                pending.erase(pending.begin(), pending.begin() + i);
            }
        }
        WinUsb_Free(usb);
    }
    CloseHandle(file);
    for (size_t i = 0; got && i < slots.size(); ++i) {
        if (!slots[i].bars) continue;
        auto unit = std::to_wstring(i + 1);
        DeviceStatus s;
        s.name = L"DJI Mic TX" + unit;
        s.key = std::wstring(L"dji:") + id + L":" + unit;
        s.via = L"2.4 GHz receiver";
        s.kind = DeviceKind::Microphone;
        s.percent = (int)(slots[i].bars * 100 + 3) / 7;  // nearest whole percent of seven bars
        s.detail = std::to_wstring(slots[i].bars) + L"/7";
        s.charging = slots[i].charging;
        ctx.Add(s, 0x2ca3, 0x4011);
    }
    return got;
}
}

bool NeedsBinding() {
    ReceiverSet rx;
    while (rx.next()) if (rx.missing()) return true;
    return false;
}

DWORD BindReceiver() {
    ReceiverSet rx;
    while (rx.next()) {
        if (!rx.missing()) continue;
        HMODULE module = LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) return GetLastError();
        auto installDevice = reinterpret_cast<decltype(&DiInstallDevice)>(GetProcAddress(module, "DiInstallDevice"));
        DWORD status = installDevice ? install(rx, installDevice) : ERROR_PROC_NOT_FOUND;
        FreeLibrary(module);
        return status;
    }
    return ERROR_NOT_FOUND;
}

void Poll(PollContext& ctx) {
    if (std::none_of(ctx.colls.begin(), ctx.colls.end(), [](const HidColl& c) { return c.vid == 0x2ca3 && c.pid == 0x4011; })) return;
    ReceiverSet rx;
    while (rx.next()) {
        HKEY key = SetupDiOpenDevRegKey(rx.set, &rx.dev, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_QUERY_VALUE);
        if (key == INVALID_HANDLE_VALUE) continue;
        wchar_t ids[1024]{};
        DWORD size = sizeof(ids) - sizeof(wchar_t);
        LONG err = RegGetValueW(key, nullptr, L"DeviceInterfaceGUIDs", RRF_RT_REG_MULTI_SZ, nullptr, ids, &size);
        RegCloseKey(key);
        if (err != ERROR_SUCCESS) continue;
        bool got = false;
        for (wchar_t* p = ids; *p && !got; p += wcslen(p) + 1) {
            GUID guid{}; ULONG len = 0;
            if (FAILED(CLSIDFromString(p, &guid)) ||
                CM_Get_Device_Interface_List_SizeW(&len, &guid, rx.id, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || len < 2) continue;
            std::vector<wchar_t> paths(len + 1);
            if (CM_Get_Device_Interface_ListW(&guid, rx.id, paths.data(), len, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS)
                for (auto path = paths.data(); *path && !got; path += wcslen(path) + 1) got = readStatus(path, rx.id, ctx);
        }
    }
}
}
