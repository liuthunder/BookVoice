#pragma once

#include <string>

namespace bv {

// 从系统语音名里取出短名，例如
// "Microsoft Kangkang - Chinese (Simplified, PRC)" -> "Kangkang"
// "Microsoft Huihui Desktop - Chinese (Simplified)" -> "Huihui"
std::wstring VoiceShortName(const std::wstring& systemName);

// 语言属性（十六进制 LCID 字符串，如 "804"、"409"）转中文标签，如“中文”“英文”。
// 未知语言返回空字符串。
std::wstring VoiceLanguageTag(const std::wstring& language);

// 是否中文语音（看语言属性，属性缺失时看语音名里是否含 Chinese/zh）。
bool VoiceLanguageIsChinese(const std::wstring& language, const std::wstring& systemName);

// 性别属性（"Male"/"Female"）转中文标签“男声”“女声”，未知返回空。
std::wstring VoiceGenderTag(const std::wstring& gender);

// 菜单里显示的友好名字，如“康康（中文 · 男声）”。
std::wstring VoiceLabel(const std::wstring& systemName, const std::wstring& language, const std::wstring& gender);

}  // namespace bv
