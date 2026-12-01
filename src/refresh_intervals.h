#pragma once
#include <atomic>

namespace intervals {
struct Setting {
    const wchar_t* key;
    const wchar_t* label;
    unsigned maximum;
    std::atomic<unsigned> value;
};
inline Setting scan{ L"IntervalScan", L"Scan interval (seconds)", 3600, 60 };
inline Setting atk{ L"IntervalAtk", L"ATK receiver query (minutes)", 60, 10 };
inline Setting layout{ L"IntervalLayout", L"Taskbar layout check (seconds)", 60, 1 };
inline Setting geometry{ L"IntervalGeometry", L"Explorer layout lookup (seconds)", 60, 5 };
}
