#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bv {

std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);

std::wstring Trim(const std::wstring& s);
std::wstring TrimLeft(const std::wstring& s);
std::wstring TrimRight(const std::wstring& s);
std::wstring ToLower(std::wstring s);
bool StartsWith(const std::wstring& s, const std::wstring& prefix);
bool EndsWith(const std::wstring& s, const std::wstring& suffix);
bool EndsWithNoCase(const std::wstring& s, const std::wstring& suffix);

std::wstring FileNameOf(const std::wstring& path);
std::wstring StemOf(const std::wstring& path);
std::wstring DirectoryOf(const std::wstring& path);
std::wstring ExtensionOfLower(const std::wstring& path);

bool FileExists(const std::wstring& path);
bool DirectoryExists(const std::wstring& path);
bool ReadFileBytes(const std::wstring& path, std::vector<uint8_t>& out, std::wstring* error = nullptr);

// 解码纯文本字节流：识别 BOM，严格校验 UTF-8，失败时回退到 GB18030。
std::wstring DecodeTextBytes(const std::vector<uint8_t>& bytes);
std::wstring DecodeTextBytes(const char* data, size_t size);

bool IsCjk(wchar_t c);
bool IsSpaceChar(wchar_t c);
bool IsSentenceEnd(wchar_t c);
bool IsAsciiAlnum(wchar_t c);

// 把文本中的连续空白折叠为单个空格并去掉首尾空白。
std::wstring CollapseSpaces(const std::wstring& s);

// 合并两段文本时决定中间是否补空格：两侧都是拉丁字母/数字时补一个空格，中文之间不补。
void AppendJoined(std::wstring& dst, const std::wstring& piece);

// 解析 HTML/XML 实体（&amp; &lt; &#123; &#x1F600; 等）。
std::wstring DecodeEntities(const std::wstring& s);

// 去掉字符串中的 HTML 标签（用于 Markdown 内嵌 HTML）。
std::wstring StripTags(const std::wstring& s);

std::wstring FormatInt(int value);
std::wstring FormatDouble(double value, int decimals);

}  // namespace bv