#include "../src/device_config.h"
#include "../src/device_icons.h"

#include <cassert>
#include <cstdio>

using namespace device_config;

// 构造用于验证厂商及型号匹配的设备。
DeviceStatus Headset(const wchar_t* name) {
    DeviceStatus device;
    device.kind = DeviceKind::Headset;
    device.name = name;
    return device;
}

int main() {
    auto huawei = Headset(L"HUAWEI FreeBuds Pro 4");
    auto sameModel = Headset(L"FreeBuds Pro-4");
    auto samsung = Headset(L"Galaxy Buds4 Pro");
    auto anotherGeneration = Headset(L"FreeBuds Pro 3");
    auto first = Identify(huawei, L"pc1");
    auto second = Identify(sameModel, L"pc2");
    assert(first.model == second.model);
    assert(first.model != Identify(samsung, L"pc3").model);
    assert(first.model != Identify(anotherGeneration, L"pc4").model);
    assert(Identify(Headset(L"Samsung Buds4 Pro"), L"pc5").model == Identify(samsung, L"pc6").model);
    assert(std::wstring(device_icons::ResolveId(huawei, L"unknown.id")) == L"huawei.freebuds-pro");
    assert(std::wstring(device_icons::ResolveId(huawei, L"generic.headset")) == L"generic.headset");

    wchar_t path[MAX_PATH]{};
    assert(GetTempFileNameW(L"build", L"wbc", 0, path));
    const std::wstring alias = L"\u684c\u9762\u8033\u673a \\ 1";
    // 写出上一版使用的识别信息，验证新版读取时能迁移到规范化的型号。
    first.model = L"2:huawei:HUAWEI FreeBuds Pro 4";
    first.hardware = L"bluetooth:112233445566";
    const Profile original{ first, alias, L"generic.headset" };
    const std::vector<Profile> backup(1, original);
    assert(WriteFile(path, backup));
    std::vector<Profile> profiles;
    assert(ReadFile(path, profiles) && profiles.size() == 1);
    assert(Match(profiles, second).name == alias);
    assert(Match(profiles, second).icon == L"generic.headset");
    assert(Match(profiles, Identify(samsung, L"pc3")).name.empty());
    auto exact = second;
    exact.hardware = first.hardware;
    profiles.push_back({{L"pc3", L"bluetooth:AABBCCDDEEFF", second.model}, L"Different", L"generic.headset"});
    assert(Match(profiles, exact).name == alias);
    assert(Match(profiles, second).name.empty());
    assert(Match(profiles, second).icon == L"generic.headset");

    // 包含多余列的坏备份必须整份拒绝，保留调用方已有的配置。
    HANDLE malformed = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(malformed != INVALID_HANDLE_VALUE);
    const char extraColumn[] = "WirelessBattery Device Settings\t1\r\nkey\t\t\talias\ticon\textra\r\n";
    DWORD written = 0;
    assert(::WriteFile(malformed, extraColumn, sizeof(extraColumn) - 1, &written, nullptr));
    CloseHandle(malformed);
    assert(!ReadFile(path, profiles) && profiles.size() == 2);
    assert(DeleteFileW(path));
    std::puts("Device configuration tests passed (versioned backup, model normalization, conflict handling, icon fallback).");
}
