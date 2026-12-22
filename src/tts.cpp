#include "tts.h"

#include <algorithm>
#include <cwctype>

namespace bv {

namespace {

std::wstring TokenLanguage(ISpObjectToken* token) {
    if (token == nullptr) {
        return {};
    }
    ISpDataKey* attrKey = nullptr;
    if (FAILED(token->OpenKey(L"Attributes", &attrKey)) || attrKey == nullptr) {
        return {};
    }
    wchar_t buf[128]{};
    ULONG bytes = sizeof(buf);
    std::wstring lang;
    LPWSTR value = nullptr;
    if (SUCCEEDED(attrKey->GetStringValue(L"Language", &value)) && value != nullptr) {
        lang = value;
        CoTaskMemFree(value);
    }
    (void)buf;
    (void)bytes;
    attrKey->Release();
    return lang;
}

bool IsChineseLang(const std::wstring& lang) {
    const std::wstring lower = [&]() {
        std::wstring s = lang;
        for (auto& c : s) {
            c = static_cast<wchar_t>(towlower(c));
        }
        return s;
    }();
    return lower.find(L"804") != std::wstring::npos || lower.find(L"404") != std::wstring::npos ||
           lower.find(L"1004") != std::wstring::npos || lower.find(L"c04") != std::wstring::npos ||
           lower.find(L"chinese") != std::wstring::npos || lower.find(L"zh") != std::wstring::npos;
}

}  // namespace

TtsEngine::TtsEngine() = default;

TtsEngine::~TtsEngine() {
    Stop();
    voice_.Reset();
    tokens_.clear();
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

    // 枚举系统已安装的语音。
    Microsoft::WRL::ComPtr<ISpObjectTokenCategory> category;
    HRESULT catHr = CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_INPROC_SERVER,
                                     __uuidof(ISpObjectTokenCategory),
                                     reinterpret_cast<void**>(category.GetAddressOf()));
    if (SUCCEEDED(catHr) && category != nullptr) {
        catHr = category->SetId(SPCAT_VOICES, FALSE);
        Microsoft::WRL::ComPtr<IEnumSpObjectTokens> enumTokens;
        if (SUCCEEDED(catHr) && SUCCEEDED(category->EnumTokens(nullptr, nullptr, enumTokens.GetAddressOf()))) {
            while (true) {
                Microsoft::WRL::ComPtr<ISpObjectToken> token;
                ULONG fetched = 0;
                if (enumTokens->Next(1, token.GetAddressOf(), &fetched) != S_OK || fetched == 0 || token == nullptr) {
                    break;
                }
                VoiceInfo info;
                LPOLESTR desc = nullptr;
                if (SUCCEEDED(token->GetStringValue(nullptr, &desc)) && desc != nullptr) {
                    info.name = desc;
                    CoTaskMemFree(desc);
                }
                LPOLESTR id = nullptr;
                if (SUCCEEDED(token->GetId(&id)) && id != nullptr) {
                    info.tokenId = id;
                    CoTaskMemFree(id);
                }
                info.language = TokenLanguage(token.Get());
                if (info.name.empty()) {
                    info.name = L"语音 " + std::to_wstring(voices_.size() + 1);
                }
                voices_.push_back(std::move(info));
                tokens_.push_back(std::move(token));
            }
        }
    }

    if (voices_.empty()) {
        // 没有枚举到列表也继续使用默认语音。
        voice_->SetRate(rate_);
        voice_->SetVolume(100);
        return true;
    }

    // 默认选第一个中文语音，否则第一个。
    int choice = 0;
    for (int i = 0; i < static_cast<int>(voices_.size()); ++i) {
        if (IsChineseLang(voices_[static_cast<size_t>(i)].language)) {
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