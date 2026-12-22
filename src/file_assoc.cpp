#include "file_assoc.h"

#include <windows.h>
#include <shellapi.h>

namespace bv {

namespace {

bool SetRegEntry(HKEY root, const RegEntry& e, std::wstring* error) {
    HKEY key = nullptr;
    const LONG open = RegCreateKeyExW(root, e.key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
    if (open != ERROR_SUCCESS) {
        if (error != nullptr) {
            *error = L"无法创建注册表项 HKCU\\" + e.key;
        }
        return false;
    }
    LONG written = ERROR_SUCCESS;
    if (e.noneValue) {
        written = RegSetValueExW(key, e.name.empty() ? nullptr : e.name.c_str(), 0, REG_NONE, nullptr, 0);
    } else {
        const DWORD bytes = static_cast<DWORD>((e.value.size() + 1) * sizeof(wchar_t));
        written = RegSetValueExW(key, e.name.empty() ? nullptr : e.name.c_str(), 0, REG_SZ,
                                 reinterpret_cast<const BYTE*>(e.value.c_str()), bytes);
    }
    RegCloseKey(key);
    if (written != ERROR_SUCCESS) {
        if (error != nullptr) {
            *error = L"无法写入注册表值 HKCU\\" + e.key + (e.name.empty() ? L"" : L"\\" + e.name);
        }
        return false;
    }
    return true;
}

}  // namespace

const std::vector<std::wstring>& SupportedExtensions() {
    static const std::vector<std::wstring> kExts = {L".pdf", L".epub", L".txt", L".md", L".markdown"};
    return kExts;
}

std::vector<RegEntry> BuildFileAssociationEntries(const std::wstring& exePath, const std::wstring& softwareRoot) {
    const std::wstring root = softwareRoot.empty() ? L"Software" : softwareRoot;
    const std::wstring classes = root + L"\\Classes";
    const std::wstring progKey = classes + L"\\" + kProgId;
    const std::wstring appKey = classes + L"\\Applications\\BookVoice.exe";
    const std::wstring capsKey = root + L"\\BookVoice\\Capabilities";
    const std::wstring registeredValue = root + L"\\BookVoice\\Capabilities";
    const std::wstring icon = L"\"" + exePath + L"\",0";
    const std::wstring openCmd = L"\"" + exePath + L"\" \"%1\"";

    std::vector<RegEntry> entries;
    // ProgID：所有支持的格式共用一个 ProgID
    entries.push_back({progKey, L"", L"BookVoice 电子书", false});
    entries.push_back({progKey + L"\\DefaultIcon", L"", icon, false});
    entries.push_back({progKey + L"\\shell\\open\\command", L"", openCmd, false});
    // Applications\BookVoice.exe：让资源管理器“打开方式”里出现 BookVoice
    entries.push_back({appKey, L"FriendlyAppName", L"BookVoice", false});
    entries.push_back({appKey, L"DefaultIcon", icon, false});
    entries.push_back({appKey + L"\\shell\\open\\command", L"", openCmd, false});
    // Capabilities：Windows“默认应用”按注册应用展示
    entries.push_back({capsKey, L"ApplicationName", L"BookVoice", false});
    entries.push_back({capsKey, L"ApplicationDescription", L"本地电子书阅读与朗读工具，支持 PDF / EPUB / TXT / Markdown", false});
    entries.push_back({capsKey, L"ApplicationIcon", icon, false});
    entries.push_back({root + L"\\RegisteredApplications", kAppRegName, registeredValue, false});
    for (const auto& ext : SupportedExtensions()) {
        entries.push_back({capsKey + L"\\FileAssociations", ext, kProgId, false});
        entries.push_back({classes + L"\\" + ext + L"\\OpenWithProgids", kProgId, L"", true});
        entries.push_back({appKey + L"\\SupportedTypes", ext, L"", false});
    }
    return entries;
}

bool RegisterFileAssociations(const std::wstring& exePath, std::wstring* error) {
    if (exePath.empty()) {
        if (error != nullptr) {
            *error = L"可执行文件路径为空";
        }
        return false;
    }
    for (const auto& entry : BuildFileAssociationEntries(exePath)) {
        if (!SetRegEntry(HKEY_CURRENT_USER, entry, error)) {
            return false;
        }
    }
    return true;
}

std::wstring DefaultAppsSettingsUri() {
    return L"ms-settings:defaultapps?registeredAppUser=BookVoice";
}

bool OpenDefaultAppsSettings() {
    const std::wstring uri = DefaultAppsSettingsUri();
    HINSTANCE h = ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(h) <= 32) {
        h = ShellExecuteW(nullptr, L"open", L"ms-settings:defaultapps", nullptr, nullptr, SW_SHOWNORMAL);
    }
    return reinterpret_cast<INT_PTR>(h) > 32;
}

}  // namespace bv