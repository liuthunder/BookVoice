#pragma once

#include <string>
#include <vector>

namespace bv {

// Windows 文件关联（“打开方式”候选 + 默认应用注册信息）。
// 只写入当前用户 HKCU，不修改系统级关联，也不直接改 UserChoice（Windows 10/11 要求用户在设置里确认）。

constexpr wchar_t kAppRegName[] = L"BookVoice";
constexpr wchar_t kProgId[] = L"BookVoice.Document";
constexpr wchar_t kRegisteredAppValue[] = L"Software\\BookVoice\\Capabilities";

struct RegEntry {
    std::wstring key;    // 相对 HKCU 的子键路径
    std::wstring name;   // 值名；空字符串表示默认值 (Default)
    std::wstring value;  // REG_SZ 文本
    bool noneValue = false;  // true 表示写入空 REG_NONE（OpenWithProgids 使用）
};

// 支持注册的文件扩展名（小写带点）。
const std::vector<std::wstring>& SupportedExtensions();

// 生成需要写入的注册表项；softwareRoot 默认为 L"Software"（测试时可传别的根键做校验）。
std::vector<RegEntry> BuildFileAssociationEntries(const std::wstring& exePath,
                                                  const std::wstring& softwareRoot = L"Software");

// 把关联信息写入 HKCU（失败时 error 返回原因）。
bool RegisterFileAssociations(const std::wstring& exePath, std::wstring* error = nullptr);

// Windows“默认应用”设置页 URI（Win11 直达 BookVoice 页面）以及打开它。
std::wstring DefaultAppsSettingsUri();
bool OpenDefaultAppsSettings();

}  // namespace bv