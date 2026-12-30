#pragma once

#include <windows.h>

namespace bv {

// 让 Dasung（大上）墨水屏全屏刷新一次，清掉累积的残影。
//
// 原理：Dasung Paperlike 系列在 HDMI 的 DDC/CI 通道上开了一条私有命令通道，
// 固定使用 VCP code 0x08，数值的高字节是命令类型、低字节是参数。
// 清残影命令类型为 6（CLEAN_MONITOR）：
//   0x0601 = 软刷新，0x0602 = 强刷新，0x0603 = 软 + 强（最彻底，等同机身 C 按钮）。
// 所以这里发送 SetVCPFeature(hMonitor, 0x08, 0x0603)，不需要启动 Dasung 自带的客户端。
//
// 返回成功发出命令的显示器数量；没接 Dasung 屏、或系统/线材不支持 DDC/CI 时返回 0。
int RefreshEinkDisplay();

// 是否检测到 Dasung 墨水屏。
bool HasDasungDisplay();

}  // namespace bv
