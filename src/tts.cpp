#include "tts.h"

#include <algorithm>
#include <cwctype>

#include "voice_name.h"

namespace bv {

namespace {

constexpr wchar_t kOneCoreVoices[] = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Speech_OneCore\\Voices";

// 读取语音 token 的 Attributes 下的字符串属性（Language / Gender 等）。
std::wstring TokenAttribute(ISpObjectToken* token, const wchar_t* name) {
    if (token == nullptr) {
        return {};
    }
    ISpDataKey* attrKey = nullptr;
    if (FAILED(token->OpenKey(L"Attributes", &attrKey)) || attrKey == nullptr) {
        return {};
    }
    std::wstring value;
    LPWSTR raw = nullptr;
    if (SUCCEEDED(attrKey->GetStringValue(name, &raw)) && raw != nullptr) {
        value = raw;
        CoTaskMemFree(raw);
    }
    attrKey->Release();
    return value;
}

// 排序：中文男声 → 中文其他 → 其他语言。
int VoiceRank(const VoiceInfo& info) {
    if (VoiceLanguageIsChinese(info.language, info.name)) {
        return _wcsicmp(info.gender.c_str(), L"Male") == 0 ? 0 : 1;
    }
    return 2;
}

}  // namespace

TtsEngine::TtsEngine() = default;

TtsEngine::~TtsEngine() {
    Stop();
    voice_.Reset();
    tokens_.clear();
}

void TtsEngine::CollectVoices(const wchar_t* categoryId, bool oneCore, std::vector<PendingVoice>* out,
                              std::vector<std::wstring>* seenShortNames) {
    Microsoft::WRL::ComPtr<ISpObjectTokenCategory> category;
    const HRESULT catHr = CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_INPROC_SERVER,
                                           __uuidof(ISpObjectTokenCategory),
                                           reinterpret_cast<void**>(category.GetAddressOf()));
    if (FAILED(catHr) || category == nullptr) {
        return;
    }
    if (FAILED(category->SetId(categoryId, FALSE))) {
        return;
    }
    Microsoft::WRL::ComPtr<IEnumSpObjectTokens> enumTokens;
    if (FAILED(category->EnumTokens(nullptr, nullptr, enumTokens.GetAddressOf())) || enumTokens == nullptr) {
        return;
    }
    while (true) {
        Microsoft::WRL::ComPtr<ISpObjectToken> token;
        ULONG fetched = 0;
        if (enumTokens->Next(1, token.GetAddressOf(), &fetched) != S_OK || fetched == 0 || token == nullptr) {
            break;
        }
        PendingVoice pending;
        LPOLESTR desc = nullptr;
        if (SUCCEEDED(token->GetStringValue(nullptr, &desc)) && desc != nullptr) {
            pending.info.name = desc;
            CoTaskMemFree(desc);
        }
        LPOLESTR id = nullptr;
        if (SUCCEEDED(token->GetId(&id)) && id != nullptr) {
            pending.info.tokenId = id;
            CoTaskMemFree(id);
        }
        if (pending.info.name.empty() || pending.info.tokenId.empty()) {
            continue;
        }
        pending.info.language = TokenAttribute(token.Get(), L"Language");
        pending.info.gender = TokenAttribute(token.Get(), L"Gender");
        pending.info.oneCore = oneCore;
        pending.info.label = VoiceLabel(pending.info.name, pending.info.language, pending.info.gender);

        // 同一个声音通常同时存在于 SAPI5 与 OneCore；保留先枚举到的（SAPI5 的 Desktop 版）。
        const std::wstring shortName = VoiceShortName(pending.info.name);
        const bool duplicated =
            std::any_of(seenShortNames->begin(), seenShortNames->end(), [&](const std::wstring& seen) {
                return _wcsicmp(seen.c_str(), shortName.c_str()) == 0;
            });
        if (duplicated) {
            continue;
        }
        // OneCore 语音要先确认能被 SAPI 驱动（SetVoice 成功），否则列出来也读不出声。
        if (oneCore) {
            if (voice_ == nullptr || FAILED(voice_->SetVoice(token.Get()))) {
                continue;
            }
        }
        seenShortNames->push_back(shortName);
        pending.token = token;
        out->push_back(std::move(pending));
    }
}

bool TtsEngine::Init(std::wstring* error) {
    if (voice_ != nullptr) {
        return true;
    }
    const HRESULT hr = CoCreateInstance(__uuidof(SpVoice), nullptr, CLSCTX_ALL, __uuidof(ISpVoice),
                                        reinterpret_cast<void**>(voice_.GetAddressOf()));
    if (FAILED(hr) || voice_ == nullptr) {
        if (error != nullptr) {
            *error = L"无法创建 Windows 语音引擎（SAPI），错误码 0x" + [](HRESULT h) {
                wchar_t buf[16]{};
                swprintf_s(buf, L"%08X", static_cast<unsigned int>(h));
                return std::wstring(buf);
            }(hr);
        }
        return false;
    }

    std::vector<PendingVoice> pending;
    std::vector<std::wstring> seen;
    CollectVoices(SPCAT_VOICES, false, &pending, &seen);
    CollectVoices(kOneCoreVoices, true, &pending, &seen);

    std::stable_sort(pending.begin(), pending.end(), [](const PendingVoice& a, const PendingVoice& b) {
        const int ra = VoiceRank(a.info);
        const int rb = VoiceRank(b.info);
        if (ra != rb) {
            return ra < rb;
        }
        return _wcsicmp(a.info.label.c_str(), b.info.label.c_str()) < 0;
    });
    voices_.clear();
    tokens_.clear();
    for (auto& item : pending) {
        voices_.push_back(std::move(item.info));
        tokens_.push_back(std::move(item.token));
    }

    if (voices_.empty()) {
        // 没有枚举到列表也继续使用默认语音。
        voice_->SetRate(rate_);
        voice_->SetVolume(100);
        return true;
    }

    // 默认选第一个中文语音（排序后中文男声在最前）。
    int choice = 0;
    for (int i = 0; i < static_cast<int>(voices_.size()); ++i) {
        if (VoiceLanguageIsChinese(voices_[static_cast<size_t>(i)].language, voices_[static_cast<size_t>(i)].name)) {
            choice = i;
            break;
        }
    }
    ApplyVoice(choice);
    return true;
}

bool TtsEngine::ApplyVoice(int index) {
    if (voice_ == nullptr || index < 0 || index >= static_cast<int>(tokens_.size())) {
        return false;
    }
    const HRESULT hr = voice_->SetVoice(tokens_[static_cast<size_t>(index)].Get());
    if (FAILED(hr)) {
        return false;
    }
    selectedVoice_ = index;
    voice_->SetRate(rate_);
    voice_->SetVolume(100);
    return true;
}

bool TtsEngine::SelectVoiceByTokenId(const std::wstring& tokenId) {
    if (tokenId.empty()) {
        return false;
    }
    for (int i = 0; i < static_cast<int>(voices_.size()); ++i) {
        if (_wcsicmp(voices_[static_cast<size_t>(i)].tokenId.c_str(), tokenId.c_str()) == 0) {
            return ApplyVoice(i);
        }
    }
    return false;
}

bool TtsEngine::SelectVoiceByIndex(int index) {
    return ApplyVoice(index);
}

void TtsEngine::SetRate(int rate) {
    rate_ = std::clamp(rate, -10, 10);
    if (voice_ != nullptr) {
        voice_->SetRate(rate_);
    }
}

bool TtsEngine::Speak(const std::wstring& text, std::wstring* error) {
    if (voice_ == nullptr) {
        if (error != nullptr) {
            *error = L"语音引擎尚未初始化";
        }
        return false;
    }
    if (text.empty()) {
        return true;
    }
    const DWORD flags = SPF_ASYNC | SPF_PURGEBEFORESPEAK | SPF_IS_NOT_XML;
    const HRESULT hr = voice_->Speak(text.c_str(), flags, nullptr);
    if (FAILED(hr)) {
        if (error != nullptr) {
            wchar_t buf[96]{};
            swprintf_s(buf, L"朗读失败（HRESULT 0x%08X），请检查系统音频输出设备是否可用。",
                       static_cast<unsigned int>(hr));
            *error = buf;
        }
        return false;
    }
    return true;
}

bool TtsEngine::IsUtteranceDone() const {
    if (voice_ == nullptr) {
        return true;
    }
    SPVOICESTATUS status{};
    if (FAILED(voice_->GetStatus(&status, nullptr))) {
        return true;
    }
    return (status.dwRunningState & SPRS_DONE) != 0;
}

void TtsEngine::Pause() {
    if (voice_ != nullptr) {
        voice_->Pause();
    }
}

void TtsEngine::Resume() {
    if (voice_ != nullptr) {
        voice_->Resume();
    }
}

void TtsEngine::Stop() {
    if (voice_ != nullptr) {
        voice_->Resume();
        voice_->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
    }
}

}  // namespace bv
