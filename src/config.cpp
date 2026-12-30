#include "config.h"

#include <shlobj.h>

#include <algorithm>
#include <map>

#include "util.h"

namespace bv {

namespace {

constexpr int kMaxPositions = 200;

std::wstring NormalizePathKey(const std::wstring& path) {
    return ToLower(path);
}

int ParseInt(const std::wstring& s, int fallback) {
    if (s.empty()) {
        return fallback;
    }
    wchar_t* end = nullptr;
    const long v = wcstol(s.c_str(), &end, 10);
    if (end == s.c_str()) {
        return fallback;
    }
    return static_cast<int>(v);
}

}  // namespace

std::wstring Config::ConfigDir() {
    wchar_t envBuf[1024]{};
    const DWORD n = GetEnvironmentVariableW(L"BOOKVOICE_CONFIG_DIR", envBuf, ARRAYSIZE(envBuf));
    if (n > 0 && n < ARRAYSIZE(envBuf)) {
        return envBuf;
    }
    // 绿色软件：配置保存在 BookVoice.exe 所在目录，与程序一起拷贝/移动。
    std::wstring exePath(32768, L'\0');
    const DWORD len = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    if (len > 0 && len < exePath.size()) {
        exePath.resize(len);
        const size_t slash = exePath.find_last_of(L"\\/");
        if (slash != std::wstring::npos) {
            return exePath.substr(0, slash);
        }
    }
    return L".";
}

std::wstring Config::ConfigFilePath() {
    return ConfigDir() + L"\\config.ini";
}

void Config::Load() {
    recent.clear();
    positions_.clear();

    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(ConfigFilePath(), bytes)) {
        return;
    }
    const std::wstring text = DecodeTextBytes(bytes);
    std::map<std::wstring, std::map<std::wstring, std::wstring>> sections;
    std::wstring section;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find(L'\n', pos);
        if (nl == std::wstring::npos) {
            nl = text.size();
        }
        std::wstring line = Trim(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == L'#' || line[0] == L';') {
            if (nl >= text.size()) {
                break;
            }
            continue;
        }
        if (line.front() == L'[' && line.back() == L']') {
            section = line.substr(1, line.size() - 2);
        } else {
            const size_t eq = line.find(L'=');
            if (eq != std::wstring::npos) {
                const std::wstring key = Trim(line.substr(0, eq));
                const std::wstring value = Trim(line.substr(eq + 1));
                sections[section][key] = value;
            }
        }
        if (nl >= text.size()) {
            break;
        }
    }

    auto get = [&](const std::wstring& sec, const std::wstring& key, const std::wstring& def) {
        auto sit = sections.find(sec);
        if (sit == sections.end()) {
            return def;
        }
        auto kit = sit->second.find(key);
        return kit == sit->second.end() ? def : kit->second;
    };

    fontSize = std::clamp(ParseInt(get(L"general", L"fontSize", L"20"), 20), 12, 40);
    const std::wstring family = get(L"general", L"fontFamily", L"Microsoft YaHei");
    if (!family.empty()) {
        fontFamily = family;
    }
    voiceTokenId = get(L"general", L"voiceTokenId", L"");
    rate = std::clamp(ParseInt(get(L"general", L"rate", L"0"), 0), -10, 10);
    sidebarVisible = ParseInt(get(L"general", L"sidebar", L"1"), 1) != 0;
    marginX = std::clamp(ParseInt(get(L"general", L"marginX", L"72"), 72), 8, 600);
    einkRefresh = ParseInt(get(L"general", L"einkRefresh", L"1"), 1) != 0;
    inkMode = std::clamp(ParseInt(get(L"general", L"inkMode", L"1"), 1), 0, 2);
    winX = ParseInt(get(L"general", L"winX", L"0"), 0);
    winY = ParseInt(get(L"general", L"winY", L"0"), 0);
    winW = std::clamp(ParseInt(get(L"general", L"winW", L"1180"), 1180), 720, 10000);
    winH = std::clamp(ParseInt(get(L"general", L"winH", L"820"), 820), 480, 10000);
    maximized = ParseInt(get(L"general", L"maximized", L"0"), 0) != 0;

    const int recentCount = ParseInt(get(L"recent", L"count", L"0"), 0);
    for (int i = 0; i < recentCount && i < kMaxRecent; ++i) {
        const std::wstring prefix = std::to_wstring(i) + L".";
        const std::wstring path = get(L"recent", prefix + L"path", L"");
        if (path.empty()) {
            continue;
        }
        RecentEntry e;
        e.path = path;
        e.title = get(L"recent", prefix + L"title", FileNameOf(path));
        e.percent = std::clamp(ParseInt(get(L"recent", prefix + L"percent", L"0"), 0), 0, 100);
        recent.push_back(std::move(e));
    }

    const int posCount = ParseInt(get(L"positions", L"count", L"0"), 0);
    for (int i = 0; i < posCount && i < kMaxPositions; ++i) {
        const std::wstring prefix = std::to_wstring(i) + L".";
        const std::wstring path = get(L"positions", prefix + L"path", L"");
        if (path.empty()) {
            continue;
        }
        SavedPosition p;
        p.chapter = std::max(0, ParseInt(get(L"positions", prefix + L"chapter", L"0"), 0));
        p.block = std::max(0, ParseInt(get(L"positions", prefix + L"block", L"0"), 0));
        p.scroll = ParseInt(get(L"positions", prefix + L"scroll", L"-1"), -1);
        if (p.scroll < 0) {
            p.scroll = -1;
        }
        p.valid = true;
        positions_.emplace_back(path, p);
    }
}

bool Config::Save() const {
    const std::wstring dir = ConfigDir();
    CreateDirectoryW(dir.c_str(), nullptr);
    // 如果上级目录也不存在（自定义目录），尽量创建。
    const std::wstring parent = DirectoryOf(dir);
    if (!parent.empty()) {
        CreateDirectoryW(parent.c_str(), nullptr);
    }

    std::wstring out;
    out += L"[general]\r\n";
    out += L"fontSize=" + std::to_wstring(fontSize) + L"\r\n";
    out += L"fontFamily=" + fontFamily + L"\r\n";
    out += L"voiceTokenId=" + voiceTokenId + L"\r\n";
    out += L"rate=" + std::to_wstring(rate) + L"\r\n";
    out += L"sidebar=" + std::wstring(sidebarVisible ? L"1" : L"0") + L"\r\n";
    out += L"marginX=" + std::to_wstring(marginX) + L"\r\n";
    out += L"einkRefresh=" + std::wstring(einkRefresh ? L"1" : L"0") + L"\r\n";
    out += L"inkMode=" + std::to_wstring(inkMode) + L"\r\n";
    out += L"winX=" + std::to_wstring(winX) + L"\r\n";
    out += L"winY=" + std::to_wstring(winY) + L"\r\n";
    out += L"winW=" + std::to_wstring(winW) + L"\r\n";
    out += L"winH=" + std::to_wstring(winH) + L"\r\n";
    out += L"maximized=" + std::wstring(maximized ? L"1" : L"0") + L"\r\n";

    out += L"\r\n[recent]\r\n";
    out += L"count=" + std::to_wstring(recent.size()) + L"\r\n";
    for (size_t i = 0; i < recent.size(); ++i) {
        const std::wstring prefix = std::to_wstring(i) + L".";
        out += prefix + L"path=" + recent[i].path + L"\r\n";
        out += prefix + L"title=" + recent[i].title + L"\r\n";
        out += prefix + L"percent=" + std::to_wstring(recent[i].percent) + L"\r\n";
    }

    out += L"\r\n[positions]\r\n";
    out += L"count=" + std::to_wstring(positions_.size()) + L"\r\n";
    for (size_t i = 0; i < positions_.size(); ++i) {
        const std::wstring prefix = std::to_wstring(i) + L".";
        out += prefix + L"path=" + positions_[i].first + L"\r\n";
        out += prefix + L"chapter=" + std::to_wstring(positions_[i].second.chapter) + L"\r\n";
        out += prefix + L"block=" + std::to_wstring(positions_[i].second.block) + L"\r\n";
        if (positions_[i].second.scroll >= 0) {
            out += prefix + L"scroll=" + std::to_wstring(positions_[i].second.scroll) + L"\r\n";
        }
    }

    const std::string utf8 = WideToUtf8(out);
    const std::wstring filePath = ConfigFilePath();
    HANDLE file = CreateFileW(filePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(file);
    return ok && written == utf8.size();
}

void Config::AddRecent(const std::wstring& path, const std::wstring& title, int percent) {
    const std::wstring key = NormalizePathKey(path);
    for (auto it = recent.begin(); it != recent.end();) {
        if (NormalizePathKey(it->path) == key) {
            it = recent.erase(it);
        } else {
            ++it;
        }
    }
    RecentEntry e;
    e.path = path;
    e.title = title.empty() ? StemOf(path) : title;
    e.percent = std::clamp(percent, 0, 100);
    recent.insert(recent.begin(), std::move(e));
    while (static_cast<int>(recent.size()) > kMaxRecent) {
        recent.pop_back();
    }
}

void Config::UpdateRecentPercent(const std::wstring& path, int percent) {
    const std::wstring key = NormalizePathKey(path);
    for (auto& e : recent) {
        if (NormalizePathKey(e.path) == key) {
            e.percent = std::clamp(percent, 0, 100);
            return;
        }
    }
}

SavedPosition Config::GetPosition(const std::wstring& path) const {
    const std::wstring key = NormalizePathKey(path);
    for (const auto& kv : positions_) {
        if (NormalizePathKey(kv.first) == key) {
            return kv.second;
        }
    }
    return {};
}

void Config::SetPosition(const std::wstring& path, int chapter, int block, int scroll) {
    const std::wstring key = NormalizePathKey(path);
    SavedPosition p;
    p.chapter = std::max(0, chapter);
    p.block = std::max(0, block);
    p.scroll = scroll >= 0 ? scroll : -1;
    p.valid = true;
    for (auto it = positions_.begin(); it != positions_.end(); ++it) {
        if (NormalizePathKey(it->first) == key) {
            positions_.erase(it);
            break;
        }
    }
    positions_.insert(positions_.begin(), std::make_pair(path, p));
    while (static_cast<int>(positions_.size()) > kMaxPositions) {
        positions_.pop_back();
    }
}

}  // namespace bv