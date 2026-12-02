#include "device_config.h"

#include <commdlg.h>
#include <objbase.h>
#include <algorithm>
#include <cwctype>
#include <map>
#include <string_view>

#include "i18n.h"
#include "device_icons.h"

namespace device_config {
namespace {

const wchar_t kSettingsKey[] = L"Software\\WirelessBattery";
const wchar_t kIdentityKey[] = L"Software\\WirelessBattery\\DeviceProfileIdentity";
const wchar_t kImportedValue[] = L"ImportedDeviceConfig";
const wchar_t kAppliedKey[] = L"Software\\WirelessBattery\\AppliedDeviceConfig";
const wchar_t kHeader[] = L"WirelessBattery Device Settings\t1";
constexpr DWORD kMaxFileSize = 1024 * 1024;
constexpr size_t kMaxProfiles = 2048;
using Values = std::map<std::wstring, std::wstring>;

// Windows 标识和检测名称的大小写变化不影响配置匹配。
bool Equal(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

// 不同电脑的设备名可能带有品牌前缀、空格或连字符。保留厂商与型号编号，兼容旧备份的原始名称。
std::wstring NormalizeModel(const std::wstring& value) {
    size_t separator = value.find(L':');
    if (separator == std::wstring::npos) return value;
    size_t modelStart = value.find(L':', separator + 1);
    if (modelStart == std::wstring::npos) return value;
    auto maker = value.substr(separator + 1, modelStart - separator - 1);
    std::wstring name;
    for (size_t i = modelStart + 1; i < value.size(); ++i) {
        wchar_t c = value[i];
        if (!iswspace(c) && c != L'-' && c != L'_') name += static_cast<wchar_t>(towlower(c));
    }
    const std::pair<const wchar_t*, const wchar_t*> brands[] = {
        { L"apple", L"苹果" }, { L"samsung", L"三星" }, { L"xiaomi", L"小米" },
        { L"redmi", L"红米" }, { L"huawei", L"华为" }, { L"honor", L"荣耀" },
        { L"ps", L"sony" }, { L"dji", L"大疆" },
        { L"vivo", L"" }, { L"iqoo", L"" }, { L"oppo", L"" }, { L"xbox", L"" }
    };
    for (const auto& [key, alias] : brands) {
        if (maker != key) continue;
        for (const wchar_t* prefix : { key, alias }) {
            size_t length = wcslen(prefix);
            while (length && length < name.size() && name.rfind(prefix, 0) == 0) name.erase(0, length);
        }
        break;
    }
    if (maker == L"samsung" && name.rfind(L"galaxybuds", 0) == 0) name.erase(0, 6);
    return value.substr(0, modelStart + 1) + name;
}

// 优先沿用已经包含物理设备标识的旧键。
std::wstring HardwareFromKey(const std::wstring& key) {
    if (key.rfind(L"galaxybuds:", 0) == 0) return L"bluetooth:" + key.substr(11);
    if (key.rfind(L"logi:unit:", 0) == 0) return key;
    return {};
}

// 导出字段内的分隔符和反斜杠经过转义，避免破坏行和列。
std::wstring Escape(std::wstring_view value) {
    std::wstring out;
    for (wchar_t c : value) {
        switch (c) {
            case L'\\': out += L"\\\\"; break;
            case L'\t': out += L"\\t"; break;
            case L'\r': out += L"\\r"; break;
            case L'\n': out += L"\\n"; break;
            default: out += c; break;
        }
    }
    return out;
}

// 解码一整行，遇到未知转义或空字符时拒绝文件。
bool SplitFields(std::wstring_view row, size_t expected, std::vector<std::wstring>& fields) {
    fields.assign(1, L"");
    for (size_t i = 0; i < row.size(); ++i) {
        wchar_t c = row[i];
        if (c == L'\t') {
            if (fields.size() == expected) return false;
            fields.emplace_back();
            continue;
        }
        if (c == L'\\') {
            if (++i == row.size()) return false;
            switch (row[i]) {
                case L'\\': c = L'\\'; break;
                case L't': c = L'\t'; break;
                case L'r': c = L'\r'; break;
                case L'n': c = L'\n'; break;
                default: return false;
            }
        } else if (c < 0x20) {
            return false;
        }
        fields.back() += c;
    }
    return fields.size() == expected;
}

// 备份只携带已个性化的名称和图标，识别信息用于还原时定位设备。
bool ValidProfile(const Profile& p) {
    auto singleLine = [](const std::wstring& text) {
        return std::none_of(text.begin(), text.end(), [](wchar_t c) { return c < 0x20; });
    };
    return !p.device.key.empty() && p.device.key.size() <= 16383 &&
           (!p.name.empty() || !p.icon.empty()) && p.name.size() <= 64 && p.icon.size() <= 64 &&
           singleLine(p.device.key) && singleLine(p.device.hardware) &&
           singleLine(p.name) && singleLine(p.icon) && p.device.model.find(L'\0') == std::wstring::npos;
}

// 文件和待匹配列表共用同一版本的 UTF-8 格式。
std::string Encode(const std::vector<Profile>& profiles) {
    if (profiles.size() > kMaxProfiles) return {};
    std::wstring text = std::wstring(kHeader) + L"\r\n";
    for (const auto& p : profiles) {
        if (!ValidProfile(p)) return {};
        text += Escape(p.device.key) + L"\t" + Escape(p.device.hardware) + L"\t" +
                Escape(p.device.model) + L"\t" + Escape(p.name) + L"\t" + Escape(p.icon) + L"\r\n";
    }
    if (text.size() > kMaxFileSize) return {};
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                                    nullptr, 0, nullptr, nullptr);
    if (bytes <= 0 || bytes > static_cast<int>(kMaxFileSize)) return {};
    std::string encoded(bytes, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
                        encoded.data(), bytes, nullptr, nullptr);
    return encoded;
}

// 校验版本、UTF-8 编码和每项内容。解析失败时保留原来的配置列表。
bool Decode(std::string_view bytes, std::vector<Profile>& profiles) {
    if (bytes.substr(0, 3) == "\xEF\xBB\xBF") bytes.remove_prefix(3);
    if (bytes.empty() || bytes.size() > kMaxFileSize) return false;
    int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0);
    if (!chars) return false;
    std::wstring text(chars, L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), text.data(), chars);
    std::wstring_view remaining(text);
    std::vector<Profile> decoded;
    std::vector<std::wstring> fields;
    bool header = true;
    while (!remaining.empty()) {
        size_t end = remaining.find(L'\n');
        auto row = remaining.substr(0, end);
        remaining.remove_prefix(end == std::wstring_view::npos ? remaining.size() : end + 1);
        if (!row.empty() && row.back() == L'\r') row.remove_suffix(1);
        if (header) {
            if (row != kHeader) return false;
            header = false;
            continue;
        }
        if (decoded.size() >= kMaxProfiles || !SplitFields(row, 5, fields)) return false;
        Profile profile{ { std::move(fields[0]), std::move(fields[1]), std::move(fields[2]) },
                         std::move(fields[3]), std::move(fields[4]) };
        if (!ValidProfile(profile)) return false;
        profile.device.model = NormalizeModel(profile.device.model);
        decoded.push_back(std::move(profile));
    }
    profiles = std::move(decoded);
    return true;
}

// 枚举现有注册表值，让离线或休眠设备也能加入备份。
bool ReadValues(const wchar_t* path, Values& values) {
    HKEY key = nullptr;
    LSTATUS result = RegOpenKeyExW(HKEY_CURRENT_USER, path, 0, KEY_QUERY_VALUE, &key);
    if (result != ERROR_SUCCESS) return result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND;
    DWORD nameSize = 0, dataSize = 0;
    result = RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                             &nameSize, &dataSize, nullptr, nullptr);
    if (result == ERROR_SUCCESS) {
        std::vector<wchar_t> name(nameSize + 1), data(dataSize / sizeof(wchar_t) + 1);
        for (DWORD i = 0; ; ++i) {
            DWORD chars = static_cast<DWORD>(name.size()), bytes = static_cast<DWORD>(data.size() * sizeof(wchar_t)), type = 0;
            result = RegEnumValueW(key, i, name.data(), &chars, nullptr, &type, reinterpret_cast<BYTE*>(data.data()), &bytes);
            if (result != ERROR_SUCCESS) break;
            size_t length = bytes / sizeof(wchar_t);
            if (type != REG_SZ || !chars || !length) continue;
            if (data[length - 1] == L'\0') --length;
            if (length) values.emplace(std::wstring(name.data(), chars), std::wstring(data.data(), length));
        }
    }
    RegCloseKey(key);
    return result == ERROR_NO_MORE_ITEMS;
}

// 旧备份只有本地键时，不拿可能被另一台设备占用的槽位直接套用。
bool MatchesKeyWithoutModel(const std::wstring& key) {
    if (key.rfind(L"xbox:device:", 0) == 0) return true;
    return key.rfind(L"xinput:", 0) != 0 && key.rfind(L"xbox:", 0) != 0 && key.rfind(L"logi:", 0) != 0;
}

}

Identity Identify(const DeviceStatus& device, const std::wstring& settingsKey) {
    Identity id{ settingsKey, device.profileId.empty() ? HardwareFromKey(settingsKey) : device.profileId };
    if (device.name.empty() || Equal(device.name, L"Bluetooth device") || Equal(device.name, L"Logitech wireless device"))
        return id;
    std::wstring model = device.name;
    // XInput 的名字末尾是连接槽位编号，在另一台电脑上可能会改变。
    if (device.key.rfind(L"xinput:", 0) == 0 && model.rfind(L"Xbox controller ", 0) == 0)
        model = L"Xbox controller";
    std::wstring icon = device_icons::MatchDevice(device);
    std::wstring maker = icon.empty() ? std::to_wstring(device.vid) : icon.substr(0, icon.find(L'.'));
    id.model = NormalizeModel(std::to_wstring(static_cast<int>(device.kind)) + L":" + maker + L":" + model);
    return id;
}

void Remember(const Identity& device) {
    if (device.hardware.empty() && device.model.empty()) return;
    std::wstring text = Escape(device.hardware) + L"\t" + Escape(device.model);
    RegSetKeyValueW(HKEY_CURRENT_USER, kIdentityKey, device.key.c_str(), REG_SZ, text.c_str(),
                    static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
}

bool ReadSaved(const wchar_t* namesKey, const wchar_t* iconsKey,
               const std::vector<Identity>& connected, std::vector<Profile>& profiles) {
    Values names, icons, metadata;
    if (!ReadValues(namesKey, names) || !ReadValues(iconsKey, icons) || !ReadValues(kIdentityKey, metadata)) return false;
    std::map<std::wstring, Identity> identities;
    std::vector<std::wstring> fields;
    for (const auto& [key, data] : metadata)
        if (SplitFields(data, 2, fields))
            identities[key] = { key, std::move(fields[0]), NormalizeModel(fields[1]) };
    for (const auto& id : connected) identities[id.key] = id;

    std::map<std::wstring, Profile> saved;
    for (auto& [key, value] : names) saved[key].name = std::move(value);
    for (auto& [key, value] : icons) saved[key].icon = std::move(value);
    profiles.clear();
    for (auto& [key, profile] : saved) {
        auto found = identities.find(key);
        profile.device = found == identities.end() ? Identity{ key, HardwareFromKey(key) } : found->second;
        profiles.push_back(std::move(profile));
    }
    return true;
}

bool LoadImported(std::vector<Profile>& profiles) {
    DWORD bytes = 0;
    LSTATUS result = RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kImportedValue, RRF_RT_REG_BINARY, nullptr, nullptr, &bytes);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) {
        profiles.clear();
        return true;
    }
    if (result != ERROR_SUCCESS || !bytes || bytes > kMaxFileSize) return false;
    std::string data(bytes, '\0');
    return RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, kImportedValue, RRF_RT_REG_BINARY, nullptr, data.data(), &bytes) == ERROR_SUCCESS &&
           Decode(std::string_view(data.data(), bytes), profiles);
}

bool SaveImported(const std::vector<Profile>& profiles) {
    const auto data = Encode(profiles);
    return !data.empty() && RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, kImportedValue, REG_BINARY, data.data(),
                                          static_cast<DWORD>(data.size())) == ERROR_SUCCESS;
}

void Merge(std::vector<Profile>& profiles, const std::vector<Profile>& incoming) {
    for (const auto& profile : incoming) {
        auto current = std::find_if(profiles.begin(), profiles.end(), [&](const Profile& item) {
            const auto& a = item.device;
            const auto& b = profile.device;
            if (!a.hardware.empty() && !b.hardware.empty()) return Equal(a.hardware, b.hardware);
            return Equal(a.key, b.key) && (a.model.empty() || b.model.empty() || Equal(a.model, b.model));
        });
        if (current == profiles.end()) {
            profiles.push_back(profile);
            continue;
        }
        if (!profile.device.hardware.empty()) current->device.hardware = profile.device.hardware;
        if (!profile.device.model.empty()) current->device.model = profile.device.model;
        if (!profile.name.empty()) current->name = profile.name;
        if (!profile.icon.empty()) current->icon = profile.icon;
    }
}

Profile Match(const std::vector<Profile>& profiles, const Identity& device) {
    Profile match{ device };
    const Profile* exact = nullptr;
    bool nameConflict = false, iconConflict = false;
    for (const auto& p : profiles) {
        if (!device.hardware.empty() && Equal(device.hardware, p.device.hardware)) exact = &p;
        if (p.device.hardware.empty() && p.device.model.empty() && MatchesKeyWithoutModel(p.device.key) &&
            Equal(device.key, p.device.key) && !exact) exact = &p;
        if (device.model.empty() || !Equal(device.model, p.device.model)) continue;
        if (!p.name.empty()) {
            nameConflict |= !match.name.empty() && match.name != p.name;
            match.name = p.name;
        }
        if (!p.icon.empty()) {
            iconConflict |= !match.icon.empty() && match.icon != p.icon;
            match.icon = p.icon;
        }
    }
    if (nameConflict) match.name.clear();
    if (iconConflict) match.icon.clear();
    if (exact && !exact->name.empty()) match.name = exact->name;
    if (exact && !exact->icon.empty()) match.icon = exact->icon;
    return match;
}

Profile LoadApplied(const Identity& device) {
    Profile applied{ device };
    wchar_t value[270]{};
    DWORD size = sizeof(value);
    std::vector<std::wstring> fields;
    if (RegGetValueW(HKEY_CURRENT_USER, kAppliedKey, device.key.c_str(), RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS &&
        SplitFields(value, 2, fields)) {
        applied.name = std::move(fields[0]);
        applied.icon = std::move(fields[1]);
    }
    return applied;
}

bool MarkApplied(const Profile& profile) {
    std::wstring value = Escape(profile.name) + L"\t" + Escape(profile.icon);
    return RegSetKeyValueW(HKEY_CURRENT_USER, kAppliedKey, profile.device.key.c_str(), REG_SZ, value.c_str(),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

std::wstring ChooseFile(HWND owner, bool save) {
    wchar_t path[32768] = {};
    if (save) wcscpy_s(path, L"WirelessBattery-device-settings.wbconfig");
    std::wstring filter = T(L"Wireless Battery device configuration");
    constexpr wchar_t pattern[] = L"\0*.wbconfig\0";
    filter.append(pattern, ARRAYSIZE(pattern) - 1);
    OPENFILENAMEW dialog{ sizeof(dialog) };
    dialog.hwndOwner = owner;
    dialog.lpstrFilter = filter.c_str();
    dialog.lpstrFile = path;
    dialog.nMaxFile = ARRAYSIZE(path);
    dialog.lpstrDefExt = L"wbconfig";
    dialog.lpstrTitle = T(save ? L"Export device configuration" : L"Import device configuration");
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY |
                   (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (save ? GetSaveFileNameW(&dialog) : GetOpenFileNameW(&dialog)) ? path : L"";
}

bool ReadFile(const std::wstring& path, std::vector<Profile>& profiles) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    std::string data;
    DWORD count = 0;
    bool ok = GetFileType(file) == FILE_TYPE_DISK && GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart <= kMaxFileSize;
    if (ok) {
        data.resize(static_cast<size_t>(size.QuadPart));
        ok = ::ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &count, nullptr) && count == data.size();
    }
    CloseHandle(file);
    return ok && Decode(data, profiles);
}

bool WriteFile(const std::wstring& path, const std::vector<Profile>& profiles) {
    const auto data = Encode(profiles);
    if (data.empty()) return false;
    GUID id{};
    if (FAILED(CoCreateGuid(&id))) return false;
    wchar_t uuid[40]{};
    StringFromGUID2(id, uuid, ARRAYSIZE(uuid));
    // 先在同一目录写完整，再替换目标文件，写入失败时保留原来的备份。
    std::wstring temp = path + L"." + uuid + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    bool ok = ::WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size() &&
              FlushFileBuffers(file);
    CloseHandle(file);
    if (ok) ok = MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(temp.c_str());
    return ok;
}

}
