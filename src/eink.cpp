#include "eink.h"

#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>

#include <string>
#include <vector>

namespace bv {

namespace {

// Dasung 私有命令通道使用的 VCP 代码。
constexpr BYTE kVcpDasungCommand = 0x08;
// 软刷新 + 强刷新同时置位，效果等同显示器机身的 C 按钮（完整清除残影）。
constexpr DWORD kDasungClearGhosting = 0x0603;

// Dasung 的 EDID 厂商码是 DSC，设备实例路径形如 \\?\DISPLAY#DSC0001#...
bool IsDasungDeviceId(const std::wstring& id) {
    return id.find(L"DSC") != std::wstring::npos;
}

bool MonitorIsDasung(HMONITOR mon) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        return false;
    }
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    if (!EnumDisplayDevicesW(mi.szDevice, 0, &dd, 0)) {
        return false;
    }
    return IsDasungDeviceId(dd.DeviceID);
}

int SendClearToDasung(HMONITOR mon) {
    if (!MonitorIsDasung(mon)) {
        return 0;
    }
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0) {
        return 0;
    }
    std::vector<PHYSICAL_MONITOR> physical(count);
    if (!GetPhysicalMonitorsFromHMONITOR(mon, count, physical.data())) {
        return 0;
    }
    int sent = 0;
    for (DWORD i = 0; i < count; ++i) {
        if (SetVCPFeature(physical[i].hPhysicalMonitor, kVcpDasungCommand, kDasungClearGhosting)) {
            ++sent;
        }
    }
    DestroyPhysicalMonitors(count, physical.data());
    return sent;
}

}  // namespace

int RefreshEinkDisplay() {
    int total = 0;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR mon, HDC, LPRECT, LPARAM data) -> BOOL {
            auto* out = reinterpret_cast<int*>(data);
            *out += SendClearToDasung(mon);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&total));
    return total;
}

bool HasDasungDisplay() {
    bool found = false;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR mon, HDC, LPRECT, LPARAM data) -> BOOL {
            auto* out = reinterpret_cast<bool*>(data);
            if (!*out && MonitorIsDasung(mon)) {
                *out = true;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    return found;
}

}  // namespace bv
