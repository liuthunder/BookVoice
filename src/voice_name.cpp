#include "voice_name.h"

#include <cwctype>
#include <utility>

namespace bv {

namespace {

const std::pair<const wchar_t*, const wchar_t*> kChineseVoiceNames[] = {
    {L"Kangkang", L"康康"},   {L"Huihui", L"慧慧"},     {L"Yaoyao", L"瑶瑶"},
    {L"Xiaoxiao", L"晓晓"},   {L"Xiaoyi", L"晓伊"},     {L"Yunxi", L"云希"},
    {L"Yunjian", L"云健"},    {L"Xiaomo", L"晓墨"},     {L"Xiaohan", L"晓涵"},
    {L"Xiaoxuan", L"晓萱"},   {L"Hanhan", L"涵涵"},     {L"Xiaorui", L"晓睿"},
    {L"Yunyang", L"云扬"},    {L"Yunye", L"云野"},      {L"Yunxia", L"云夏"},
    {L"Xiaochen", L"晓辰"},   {L"Xiaoyan", L"晓颜"},    {L"Xiaomeng", L"晓梦"},
};

std::wstring Trim(const std::wstring& s) {
    size_t b = 0;
    size_t e = s.size();
    while (b < e && iswspace(s[b]) != 0) {
        ++b;
    }
    while (e > b && iswspace(s[e - 1]) != 0) {
        --e;
    }
    return s.substr(b, e - b);
}

bool EndsWithNoCase(const std::wstring& s, const wchar_t* tail) {
    const size_t n = wcslen(tail);
    if (s.size() < n) {
        return false;
    }
    return _wcsicmp(s.c_str() + s.size() - n, tail) == 0;
}

}  // namespace

std::wstring VoiceShortName(const std::wstring& systemName) {
    std::wstring s = systemName;
    const std::wstring prefix = L"Microsoft ";
    if (s.size() > prefix.size() && _wcsnicmp(s.c_str(), prefix.c_str(), prefix.size()) == 0) {
        s = s.substr(prefix.size());
    }
    const size_t dash = s.find(L" - ");
    if (dash != std::wstring::npos) {
        s = s.substr(0, dash);
    }
    if (EndsWithNoCase(s, L" Desktop")) {
        s = s.substr(0, s.size() - 8);
    }
    return Trim(s);
}

std::wstring VoiceLanguageTag(const std::wstring& language) {
    if (language.empty()) {
        return {};
    }
    wchar_t* end = nullptr;
    const unsigned long lcid = wcstoul(language.c_str(), &end, 16);
    if (end == language.c_str()) {
        return {};
    }
    switch (lcid) {
        case 0x0804:
        case 0x1004:
            return L"中文";
        case 0x0404:
        case 0x0C04:
        case 0x1404:
            return L"中文（繁）";
        case 0x0409:
        case 0x0809:
        case 0x0C09:
        case 0x1009:
        case 0x1409:
            return L"英文";
        case 0x0411:
            return L"日语";
        case 0x0412:
            return L"韩语";
        case 0x0407:
        case 0x0807:
            return L"德语";
        case 0x040C:
        case 0x080C:
            return L"法语";
        case 0x040A:
        case 0x080A:
            return L"西班牙语";
        case 0x0410:
        case 0x0810:
            return L"意大利语";
        case 0x0416:
        case 0x0816:
            return L"葡萄牙语";
        case 0x0419:
            return L"俄语";
        default:
            break;
    }
    // 只按主语言部分（低 10 位）再判一次，兼容 0x04xx 的地区变体。
    const unsigned long primary = lcid & 0x3FF;
    switch (primary) {
        case 0x004:
            return L"中文";
        case 0x009:
            return L"英文";
        case 0x011:
            return L"日语";
        case 0x012:
            return L"韩语";
        case 0x007:
            return L"德语";
        case 0x00C:
            return L"法语";
        case 0x00A:
            return L"西班牙语";
        case 0x010:
            return L"意大利语";
        case 0x016:
            return L"葡萄牙语";
        case 0x019:
            return L"俄语";
        default:
            return {};
    }
}

bool VoiceLanguageIsChinese(const std::wstring& language, const std::wstring& systemName) {
    const std::wstring tag = VoiceLanguageTag(language);
    if (!tag.empty()) {
        return tag.rfind(L"中文", 0) == 0;
    }
    std::wstring lower = systemName;
    for (auto& c : lower) {
        c = static_cast<wchar_t>(towlower(c));
    }
    return lower.find(L"chinese") != std::wstring::npos || lower.find(L"zh-") != std::wstring::npos ||
           lower.find(L"zh_") != std::wstring::npos;
}

std::wstring VoiceGenderTag(const std::wstring& gender) {
    if (_wcsicmp(gender.c_str(), L"Male") == 0) {
        return L"男声";
    }
    if (_wcsicmp(gender.c_str(), L"Female") == 0) {
        return L"女声";
    }
    return {};
}

std::wstring VoiceLabel(const std::wstring& systemName, const std::wstring& language, const std::wstring& gender) {
    const std::wstring shortName = VoiceShortName(systemName);
    std::wstring display = shortName.empty() ? systemName : shortName;
    for (const auto& item : kChineseVoiceNames) {
        if (_wcsicmp(display.c_str(), item.first) == 0) {
            display = item.second;
            break;
        }
    }
    std::wstring tag = VoiceLanguageTag(language);
    if (tag.empty()) {
        tag = VoiceLanguageIsChinese(language, systemName) ? L"中文" : L"";
    }
    const std::wstring genderTag = VoiceGenderTag(gender);
    std::wstring extra;
    if (!tag.empty() && !genderTag.empty()) {
        extra = tag + L" · " + genderTag;
    } else if (!tag.empty()) {
        extra = tag;
    } else if (!genderTag.empty()) {
        extra = genderTag;
    }
    if (extra.empty()) {
        return display;
    }
    return display + L"（" + extra + L"）";
}

}  // namespace bv
