#include "util.h"

#include <algorithm>
#include <cwctype>

namespace bv {

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) {
        return {};
    }
    const int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), len, nullptr, nullptr);
    return out;
}

static bool IsSpaceW(wchar_t c) {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == 0x3000 || c == 0x00A0 || c == 0x200B ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0xFEFF;
}

std::wstring TrimLeft(const std::wstring& s) {
    size_t i = 0;
    while (i < s.size() && IsSpaceW(s[i])) {
        ++i;
    }
    return s.substr(i);
}

std::wstring TrimRight(const std::wstring& s) {
    size_t n = s.size();
    while (n > 0 && IsSpaceW(s[n - 1])) {
        --n;
    }
    return s.substr(0, n);
}

std::wstring Trim(const std::wstring& s) {
    return TrimRight(TrimLeft(s));
}

std::wstring ToLower(std::wstring s) {
    for (auto& c : s) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return s;
}

bool StartsWith(const std::wstring& s, const std::wstring& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

bool EndsWith(const std::wstring& s, const std::wstring& suffix) {
    return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix) {
    return EndsWith(ToLower(s), ToLower(suffix));
}

std::wstring FileNameOf(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? path : path.substr(pos + 1);
}

std::wstring StemOf(const std::wstring& path) {
    std::wstring name = FileNameOf(path);
    const size_t pos = name.find_last_of(L'.');
    if (pos != std::wstring::npos && pos > 0) {
        name.resize(pos);
    }
    return name;
}

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

std::wstring ExtensionOfLower(const std::wstring& path) {
    const std::wstring name = FileNameOf(path);
    const size_t pos = name.find_last_of(L'.');
    if (pos == std::wstring::npos) {
        return {};
    }
    return ToLower(name.substr(pos));
}

bool FileExists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool DirectoryExists(const std::wstring& path) {
    const DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, std::wstring* error) {
    out.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        if (error != nullptr) {
            *error = L"无法打开文件（错误码 " + std::to_wstring(GetLastError()) + L"）";
        }
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size)) {
        CloseHandle(file);
        if (error != nullptr) {
            *error = L"无法读取文件大小";
        }
        return false;
    }
    if (size.QuadPart > (1LL << 31)) {
        CloseHandle(file);
        if (error != nullptr) {
            *error = L"文件过大（超过 2 GB）";
        }
        return false;
    }
    out.resize(static_cast<size_t>(size.QuadPart));
    size_t total = 0;
    while (total < out.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(out.size() - total, 1u << 24));
        DWORD read = 0;
        if (!ReadFile(file, out.data() + total, chunk, &read, nullptr)) {
            CloseHandle(file);
            out.clear();
            if (error != nullptr) {
                *error = L"读取文件失败";
            }
            return false;
        }
        if (read == 0) {
            break;
        }
        total += read;
    }
    CloseHandle(file);
    out.resize(total);
    return true;
}

static bool LooksLikeUtf16(const uint8_t* p, size_t n, bool littleEndian) {
    if (n < 4 || (n % 2) != 0) {
        return false;
    }
    size_t zeroCount = 0;
    const size_t pairs = std::min<size_t>(n / 2, 4096);
    for (size_t i = 0; i < pairs; ++i) {
        const uint8_t lo = p[i * 2 + (littleEndian ? 0 : 1)];
        const uint8_t hi = p[i * 2 + (littleEndian ? 1 : 0)];
        if (hi == 0 && lo != 0) {
            ++zeroCount;
        }
    }
    return zeroCount > pairs / 4;
}

std::wstring DecodeTextBytes(const char* data, size_t size) {
    const auto* p = reinterpret_cast<const uint8_t*>(data);
    if (size == 0) {
        return {};
    }

    // 带 BOM 的 UTF-8 / UTF-16 / UTF-32。
    if (size >= 3 && p[0] == 0xEF && p[1] == 0xBB && p[2] == 0xBF) {
        return Utf8ToWide(std::string(data + 3, size - 3));
    }
    if (size >= 2 && p[0] == 0xFF && p[1] == 0xFE) {
        if (size >= 4 && p[2] == 0x00 && p[3] == 0x00) {
            std::wstring out;
            for (size_t i = 4; i + 3 < size; i += 4) {
                uint32_t cp = static_cast<uint32_t>(p[i]) | (static_cast<uint32_t>(p[i + 1]) << 8) |
                              (static_cast<uint32_t>(p[i + 2]) << 16) | (static_cast<uint32_t>(p[i + 3]) << 24);
                if (cp <= 0xFFFF) {
                    out.push_back(static_cast<wchar_t>(cp));
                } else if (cp <= 0x10FFFF) {
                    cp -= 0x10000;
                    out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
                    out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
                }
            }
            return out;
        }
        const size_t units = (size - 2) / 2;
        std::wstring out(units, L'\0');
        if (units > 0) {
            memcpy(out.data(), p + 2, units * 2);
        }
        if (!out.empty() && out[0] == 0xFEFF) {
            out.erase(0, 1);
        }
        return out;
    }
    if (size >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
        const size_t units = (size - 2) / 2;
        std::wstring out(units, L'\0');
        for (size_t i = 0; i < units; ++i) {
            out[i] = static_cast<wchar_t>((static_cast<uint16_t>(p[2 + i * 2]) << 8) | p[2 + i * 2 + 1]);
        }
        return out;
    }

    // 无 BOM 的 UTF-16（只有一侧字节大量为 0 时才判定，避免误伤二进制）。
    if (LooksLikeUtf16(p, size, true)) {
        const size_t units = size / 2;
        std::wstring out(units, L'\0');
        memcpy(out.data(), p, units * 2);
        return out;
    }
    if (LooksLikeUtf16(p, size, false)) {
        const size_t units = size / 2;
        std::wstring out(units, L'\0');
        for (size_t i = 0; i < units; ++i) {
            out[i] = static_cast<wchar_t>((static_cast<uint16_t>(p[i * 2]) << 8) | p[i * 2 + 1]);
        }
        return out;
    }

    // 严格 UTF-8 校验。
    const int utf8Len = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, static_cast<int>(size), nullptr, 0);
    if (utf8Len > 0) {
        std::wstring out(static_cast<size_t>(utf8Len), L'\0');
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, static_cast<int>(size), out.data(), utf8Len);
        return out;
    }

    // 回退：GB18030（兼容 GBK / GB2312）。
    const int gbLen = MultiByteToWideChar(54936, 0, data, static_cast<int>(size), nullptr, 0);
    if (gbLen > 0) {
        std::wstring out(static_cast<size_t>(gbLen), L'\0');
        MultiByteToWideChar(54936, 0, data, static_cast<int>(size), out.data(), gbLen);
        return out;
    }
    const int acpLen = MultiByteToWideChar(CP_ACP, 0, data, static_cast<int>(size), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(acpLen, 0)), L'\0');
    if (acpLen > 0) {
        MultiByteToWideChar(CP_ACP, 0, data, static_cast<int>(size), out.data(), acpLen);
    }
    return out;
}

std::wstring DecodeTextBytes(const std::vector<uint8_t>& bytes) {
    return DecodeTextBytes(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

bool IsCjk(wchar_t c) {
    const unsigned int u = static_cast<unsigned int>(c);
    return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) || (u >= 0x20000 && u <= 0x2FA1F) ||
           (u >= 0xF900 && u <= 0xFAFF) || (u >= 0x3040 && u <= 0x30FF) || (u >= 0xAC00 && u <= 0xD7AF) ||
           (u >= 0x3000 && u <= 0x303F) || (u >= 0xFF00 && u <= 0xFFEF);
}

bool IsSpaceChar(wchar_t c) {
    return IsSpaceW(c);
}

bool IsSentenceEnd(wchar_t c) {
    switch (c) {
        case L'。':
        case L'！':
        case L'？':
        case L'!':
        case L'?':
        case L'；':
        case L';':
        case L'…':
            return true;
        default:
            return false;
    }
}

bool IsAsciiAlnum(wchar_t c) {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

std::wstring CollapseSpaces(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    bool prevSpace = true;
    for (wchar_t c : s) {
        if (IsSpaceW(c)) {
            if (!prevSpace) {
                out.push_back(L' ');
            }
            prevSpace = true;
        } else {
            out.push_back(c);
            prevSpace = false;
        }
    }
    return TrimRight(out);
}

void AppendJoined(std::wstring& dst, const std::wstring& piece) {
    if (piece.empty()) {
        return;
    }
    if (!dst.empty()) {
        const wchar_t a = dst.back();
        const wchar_t b = piece.front();
        const bool needSpace = (IsAsciiAlnum(a) && IsAsciiAlnum(b)) ||
                               ((a == L',' || a == L'.' || a == L':' || a == L';' || a == L'!' || a == L'?') &&
                                IsAsciiAlnum(b));
        if (needSpace) {
            dst.push_back(L' ');
        }
    }
    dst += piece;
}

std::wstring DecodeEntities(const std::wstring& s) {
    if (s.find(L'&') == std::wstring::npos) {
        return s;
    }
    std::wstring out;
    out.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] != L'&') {
            out.push_back(s[i++]);
            continue;
        }
        const size_t semi = s.find(L';', i + 1);
        if (semi == std::wstring::npos || semi - i > 12) {
            out.push_back(s[i++]);
            continue;
        }
        const std::wstring ent = s.substr(i + 1, semi - i - 1);
        bool handled = true;
        if (ent == L"amp") {
            out.push_back(L'&');
        } else if (ent == L"lt") {
            out.push_back(L'<');
        } else if (ent == L"gt") {
            out.push_back(L'>');
        } else if (ent == L"quot") {
            out.push_back(L'"');
        } else if (ent == L"apos") {
            out.push_back(L'\'');
        } else if (ent == L"nbsp") {
            out.push_back(L' ');
        } else if (ent == L"mdash") {
            out.push_back(0x2014);
        } else if (ent == L"ndash") {
            out.push_back(0x2013);
        } else if (ent == L"hellip") {
            out.push_back(0x2026);
        } else if (ent == L"ldquo") {
            out.push_back(0x201C);
        } else if (ent == L"rdquo") {
            out.push_back(0x201D);
        } else if (ent == L"lsquo") {
            out.push_back(0x2018);
        } else if (ent == L"rsquo") {
            out.push_back(0x2019);
        } else if (ent == L"middot") {
            out.push_back(0x00B7);
        } else if (!ent.empty() && ent[0] == L'#') {
            uint32_t cp = 0;
            bool ok = false;
            if (ent.size() > 2 && (ent[1] == L'x' || ent[1] == L'X')) {
                cp = static_cast<uint32_t>(wcstoul(ent.c_str() + 2, nullptr, 16));
                ok = cp > 0 && cp <= 0x10FFFF;
            } else {
                cp = static_cast<uint32_t>(wcstoul(ent.c_str() + 1, nullptr, 10));
                ok = cp > 0 && cp <= 0x10FFFF;
            }
            if (ok) {
                if (cp <= 0xFFFF) {
                    out.push_back(static_cast<wchar_t>(cp));
                } else {
                    cp -= 0x10000;
                    out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
                    out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
                }
            } else {
                handled = false;
            }
        } else {
            handled = false;
        }
        if (handled) {
            i = semi + 1;
        } else {
            out.push_back(s[i++]);
        }
    }
    return out;
}

std::wstring StripTags(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    bool inTag = false;
    for (wchar_t c : s) {
        if (c == L'<') {
            inTag = true;
        } else if (c == L'>') {
            inTag = false;
        } else if (!inTag) {
            out.push_back(c);
        }
    }
    return DecodeEntities(out);
}

std::wstring FormatInt(int value) {
    return std::to_wstring(value);
}

std::wstring FormatDouble(double value, int decimals) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.*f", decimals, value);
    return buf;
}

}  // namespace bv