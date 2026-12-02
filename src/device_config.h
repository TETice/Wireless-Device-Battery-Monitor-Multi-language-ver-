#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include "devices.h"

namespace device_config {

struct Identity {
    std::wstring key;
    std::wstring hardware;
    std::wstring model;
};

struct Profile {
    Identity device;
    std::wstring name;
    std::wstring icon;
};

// 收集用于跨电脑匹配的硬件标识和原始型号。
Identity Identify(const DeviceStatus& device, const std::wstring& settingsKey);
// 记住已个性化设备的识别信息，设备离线时也可导出。
void Remember(const Identity& device);
// 读取当前用户所有已存的名称和图标并补充可用的匹配信息。
bool ReadSaved(const wchar_t* namesKey, const wchar_t* iconsKey,
               const std::vector<Identity>& connected, std::vector<Profile>& profiles);
// 保存和恢复导入的配置，后续连接的同型号设备也可以匹配。
bool LoadImported(std::vector<Profile>& profiles);
bool SaveImported(const std::vector<Profile>& profiles);
// 合并重复导入的记录，导入的新名称和图标优先。
void Merge(std::vector<Profile>& profiles, const std::vector<Profile>& incoming);
// 为一台设备选择配置。同型号设置一致时可以共享，冲突时优先采用硬件身份匹配的那一份。
Profile Match(const std::vector<Profile>& profiles, const Identity& device);
// 已应用的配置保留标记，设备重连时不覆盖用户后续的手动更改。
Profile LoadApplied(const Identity& device);
bool MarkApplied(const Profile& profile);

// 拿到用户在 Windows 文件对话框选择的备份文件名，取消时返回空。
std::wstring ChooseFile(HWND owner, bool save);
// 读写整份带版本号的备份。导入文件完全校验后才返回配置。
bool ReadFile(const std::wstring& path, std::vector<Profile>& profiles);
bool WriteFile(const std::wstring& path, const std::vector<Profile>& profiles);

}
