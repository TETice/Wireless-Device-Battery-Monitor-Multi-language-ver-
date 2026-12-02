#pragma once

#include <windows.h>
#include <string>
#include <vector>
#include "devices.h"

namespace device_icons {

// 根据驱动上报的厂商和型号选内置图标，未识别的设备继续使用分类图标。
const wchar_t* MatchDevice(const DeviceStatus& device);
// 自定义图标仍存在时优先使用，否则回退到当前内置的型号图标。
const wchar_t* ResolveId(const DeviceStatus& device, const std::wstring& customId);

struct Mask {
    int w = 0, h = 0;
    std::vector<BYTE> a;
};

// 按比例栅格化内置图标的覆盖率。空编号或已移除的编号继续使用系统图标。
Mask Render(const std::wstring& id, int maxW, int maxH);

// 选择当前设备的图标。确认时更新 id，恢复默认时清空，取消时原样返回。
bool Choose(HINSTANCE instance, HWND owner, const std::wstring& deviceName, std::wstring& id);

}
