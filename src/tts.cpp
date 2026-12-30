#include "tts.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cwctype>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

#include <mmsystem.h>
#include <roapi.h>
#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.media.speechsynthesis.h>
#include <windows.storage.streams.h>
#include <robuffer.h>
#include <wrl/wrappers/corewrappers.h>

#include "voice_name.h"

namespace bv {

namespace {

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;

using ABI::Windows::Foundation::AsyncStatus;
using ABI::Windows::Foundation::IAsyncInfo;
using ABI::Windows::Foundation::IAsyncOperation;
using ABI::Windows::Foundation::IAsyncOperationWithProgress;
using ABI::Windows::Foundation::Collections::IVectorView;
using ABI::Windows::Media::SpeechSynthesis::IInstalledVoicesStatic;
using ABI::Windows::Media::SpeechSynthesis::ISpeechSynthesizer;
using ABI::Windows::Media::SpeechSynthesis::ISpeechSynthesizer2;
using ABI::Windows::Media::SpeechSynthesis::ISpeechSynthesizerOptions;
using ABI::Windows::Media::SpeechSynthesis::ISpeechSynthesizerOptions2;
using ABI::Windows::Media::SpeechSynthesis::ISpeechSynthesisStream;
using ABI::Windows::Media::SpeechSynthesis::IVoiceInformation;
using ABI::Windows::Storage::Streams::IBuffer;
using ABI::Windows::Storage::Streams::IBufferFactory;
using ABI::Windows::Storage::Streams::IInputStream;
using ABI::Windows::Storage::Streams::IRandomAccessStream;
using ABI::Windows::Storage::Streams::InputStreamOptions;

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

std::wstring CopyHString(HSTRING s) {
    if (s == nullptr) {
        return {};
    }
    UINT32 len = 0;
    const wchar_t* raw = WindowsGetStringRawBuffer(s, &len);
    if (raw == nullptr || len == 0) {
        return {};
    }
    return std::wstring(raw, len);
}

// 等待 WinRT 异步操作完成（工作线程是 MTA，没有消息泵，只能轮询）。
HRESULT WaitSynthOperation(IAsyncOperation<ABI::Windows::Media::SpeechSynthesis::SpeechSynthesisStream*>* op,
                           ISpeechSynthesisStream** out) {
    ComPtr<IAsyncInfo> info;
    op->QueryInterface(IID_PPV_ARGS(info.GetAddressOf()));
    if (info != nullptr) {
        for (int i = 0; i < 12000; ++i) {
            AsyncStatus status = AsyncStatus::Started;
            info->get_Status(&status);
            if (status != AsyncStatus::Started) {
                break;
            }
            Sleep(5);
        }
    }
    return op->GetResults(out);
}

HRESULT WaitReadOperation(IAsyncOperationWithProgress<IBuffer*, UINT32>* op, IBuffer** out) {
    ComPtr<IAsyncInfo> info;
    op->QueryInterface(IID_PPV_ARGS(info.GetAddressOf()));
    if (info != nullptr) {
        for (int i = 0; i < 12000; ++i) {
            AsyncStatus status = AsyncStatus::Started;
            info->get_Status(&status);
            if (status != AsyncStatus::Started) {
                break;
            }
            Sleep(5);
        }
    }
    return op->GetResults(out);
}

BYTE* BufferBytes(IBuffer* buffer, UINT32* size) {
    *size = 0;
    buffer->get_Length(size);
    ::Windows::Storage::Streams::IBufferByteAccess* access = nullptr;
    buffer->QueryInterface(__uuidof(::Windows::Storage::Streams::IBufferByteAccess),
                           reinterpret_cast<void**>(&access));
    if (access == nullptr) {
        return nullptr;
    }
    BYTE* data = nullptr;
    access->Buffer(&data);
    access->Release();
    return data;
}

// 语速档位（-3..10 共 8 档）换算成“相对正常语速的倍率”。
// 按用户要求整体提速：最慢档就等于以前的正常速度（1.0 倍），极速 3.0 倍。
double SpeedMultiplier(int rate) {
    return std::clamp(1.0 + (static_cast<double>(rate) + 3.0) * (2.0 / 13.0), 1.0, 3.0);
}

// SAPI 的 SetRate(-10..10) 约等于 3^(r/10) 倍速，这里反解出最接近的整数档。
int SapiRateForMultiplier(double mult) {
    if (mult <= 1.0) {
        return 0;
    }
    return std::clamp(static_cast<int>(std::lround(10.0 * std::log(mult) / std::log(3.0))), 0, 10);
}

struct WavView {
    WAVEFORMATEX format{};
    const BYTE* data = nullptr;
    DWORD length = 0;
};

// 解析 RIFF/WAVE：取出 fmt 与 data 两段。
bool ParseWav(const std::vector<BYTE>& bytes, WavView* view) {
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0) {
        return false;
    }
    size_t pos = 12;
    bool haveFormat = false;
    while (pos + 8 <= bytes.size()) {
        const BYTE* chunk = bytes.data() + pos;
        DWORD chunkSize = 0;
        std::memcpy(&chunkSize, chunk + 4, sizeof(chunkSize));
        const size_t body = pos + 8;
        if (std::memcmp(chunk, "fmt ", 4) == 0) {
            const size_t copySize = std::min<size_t>(chunkSize, sizeof(WAVEFORMATEX));
            std::memcpy(&view->format, bytes.data() + body, copySize);
            haveFormat = true;
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            const size_t available = bytes.size() - body;
            view->data = bytes.data() + body;
            view->length = static_cast<DWORD>(std::min<size_t>(chunkSize, available));
            return haveFormat && view->length > 0;
        }
        pos = body + chunkSize + (chunkSize & 1);
    }
    return false;
}

}  // namespace

// WinRT 合成与 waveOut 播放的工作线程状态。
struct TtsEngine::Impl {
    std::thread worker;
    HANDLE taskEvent = nullptr;
    HANDLE readyEvent = nullptr;
    std::mutex mtx;
    std::wstring pendingText;
    std::wstring selectedId;
    bool quitting = false;
    std::atomic<bool> paused{false};
    std::atomic<unsigned long long> sequence{0};
    // 已完成朗读的那一句的序号；与 sequence 比较判断“当前句是否读完”，
    // 避免过时任务结束时把新一句误判成读完。
    std::atomic<unsigned long long> doneSequence{0};
    std::atomic<bool> ready{false};
    int rate = 0;
    ComPtr<ISpeechSynthesizer> synth;
    std::vector<std::pair<std::wstring, ComPtr<IVoiceInformation>>> winrtVoices;

    void ThreadMain();
    bool Synthesize(const std::wstring& voiceId, const std::wstring& text, double speakingRate,
                    std::vector<BYTE>* out);
    void PlayWavBlocking(const std::vector<BYTE>& wav, unsigned long long mySequence) const;
};

// 合成一整句，返回完整 WAV 字节。
bool TtsEngine::Impl::Synthesize(const std::wstring& voiceId, const std::wstring& text, double speakingRate,
                                 std::vector<BYTE>* out) {
    if (synth == nullptr || text.empty()) {
        return false;
    }
    if (!voiceId.empty()) {
        bool matched = false;
        for (const auto& item : winrtVoices) {
            if (_wcsicmp(item.first.c_str(), voiceId.c_str()) == 0 && item.second != nullptr) {
                matched = true;
                if (FAILED(synth->put_Voice(item.second.Get()))) {
                    return false;
                }
                break;
            }
        }
        // 找不到对应语音时宁可报错，也不要悄悄用系统默认音色读。
        if (!matched) {
            return false;
        }
    }
    ComPtr<ISpeechSynthesizer2> synth2;
    synth->QueryInterface(IID_PPV_ARGS(synth2.GetAddressOf()));
    if (synth2 != nullptr) {
        ComPtr<ISpeechSynthesizerOptions> options;
        if (SUCCEEDED(synth2->get_Options(&options)) && options != nullptr) {
            ComPtr<ISpeechSynthesizerOptions2> options2;
            options.As(&options2);
            if (options2 != nullptr) {
                options2->put_SpeakingRate(speakingRate);
            }
        }
    }

    HSTRING htext{};
    if (FAILED(WindowsCreateString(text.c_str(), static_cast<UINT32>(text.size()), &htext))) {
        return false;
    }
    ComPtr<IAsyncOperation<ABI::Windows::Media::SpeechSynthesis::SpeechSynthesisStream*>> op;
    const HRESULT hr = synth->SynthesizeTextToStreamAsync(htext, op.GetAddressOf());
    WindowsDeleteString(htext);
    if (FAILED(hr) || op == nullptr) {
        return false;
    }
    ComPtr<ISpeechSynthesisStream> stream;
    if (FAILED(WaitSynthOperation(op.Get(), stream.GetAddressOf())) || stream == nullptr) {
        return false;
    }
    ComPtr<IRandomAccessStream> ras;
    stream.As(&ras);
    if (ras == nullptr) {
        return false;
    }
    UINT64 total = 0;
    ras->get_Size(&total);
    if (total == 0 || total > (64ull << 20)) {
        return false;
    }
    ComPtr<IInputStream> input;
    ras->GetInputStreamAt(0, input.GetAddressOf());
    if (input == nullptr) {
        return false;
    }

    ComPtr<IBufferFactory> bufferFactory;
    RoGetActivationFactory(HStringReference(RuntimeClass_Windows_Storage_Streams_Buffer).Get(),
                           IID_PPV_ARGS(bufferFactory.GetAddressOf()));
    if (bufferFactory == nullptr) {
        return false;
    }

    out->clear();
    out->reserve(static_cast<size_t>(total));
    UINT64 remaining = total;
    while (remaining > 0) {
        const UINT32 chunk = static_cast<UINT32>(std::min<UINT64>(remaining, 1u << 20));
        ComPtr<IBuffer> buffer;
        if (FAILED(bufferFactory->Create(chunk, buffer.GetAddressOf())) || buffer == nullptr) {
            return false;
        }
        ComPtr<IAsyncOperationWithProgress<IBuffer*, UINT32>> readOp;
        if (FAILED(input->ReadAsync(buffer.Get(), chunk, InputStreamOptions::InputStreamOptions_Partial,
                                     readOp.GetAddressOf())) ||
            readOp == nullptr) {
            return false;
        }
        ComPtr<IBuffer> read;
        if (FAILED(WaitReadOperation(readOp.Get(), read.GetAddressOf())) || read == nullptr) {
            return false;
        }
        UINT32 got = 0;
        BYTE* data = BufferBytes(read.Get(), &got);
        if (data == nullptr || got == 0) {
            break;
        }
        out->insert(out->end(), data, data + got);
        remaining -= got;
    }
    return !out->empty();
}

// 阻塞播放一段 WAV；期间响应暂停/继续/停止与“切到下一句”。
void TtsEngine::Impl::PlayWavBlocking(const std::vector<BYTE>& wav, unsigned long long mySequence) const {
    WavView view;
    if (!ParseWav(wav, &view)) {
        return;
    }
    HWAVEOUT device = nullptr;
    if (waveOutOpen(&device, WAVE_MAPPER, &view.format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR ||
        device == nullptr) {
        return;
    }
    WAVEHDR header{};
    header.lpData = const_cast<LPSTR>(reinterpret_cast<const char*>(view.data));
    header.dwBufferLength = view.length;
    if (waveOutPrepareHeader(device, &header, sizeof(header)) != MMSYSERR_NOERROR) {
        waveOutClose(device);
        return;
    }
    waveOutWrite(device, &header, sizeof(header));

    bool pausedNow = false;
    while ((header.dwFlags & WHDR_DONE) == 0) {
        if (sequence.load() != mySequence || quitting) {
            waveOutReset(device);
            break;
        }
        const bool wantPause = paused.load();
        if (wantPause != pausedNow) {
            if (wantPause) {
                waveOutPause(device);
            } else {
                waveOutRestart(device);
            }
            pausedNow = wantPause;
        }
        Sleep(15);
    }
    waveOutReset(device);
    waveOutUnprepareHeader(device, &header, sizeof(header));
    waveOutClose(device);
}

// 工作线程：初始化 WinRT 语音，然后循环合成 + 播放。
void TtsEngine::Impl::ThreadMain() {
    if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) {
        ready = true;
        SetEvent(readyEvent);
        return;
    }
    ComPtr<IInspectable> inspectable;
    if (SUCCEEDED(RoActivateInstance(
            HStringReference(RuntimeClass_Windows_Media_SpeechSynthesis_SpeechSynthesizer).Get(),
            inspectable.GetAddressOf()))) {
        inspectable.As(&synth);
    }
    if (synth != nullptr) {
        ComPtr<IActivationFactory> factory;
        if (SUCCEEDED(RoGetActivationFactory(
                HStringReference(RuntimeClass_Windows_Media_SpeechSynthesis_SpeechSynthesizer).Get(),
                IID_PPV_ARGS(factory.GetAddressOf())))) {
            ComPtr<IInstalledVoicesStatic> installed;
            factory.As(&installed);
            ComPtr<IVectorView<ABI::Windows::Media::SpeechSynthesis::VoiceInformation*>> all;
            if (installed != nullptr && SUCCEEDED(installed->get_AllVoices(&all)) && all != nullptr) {
                UINT32 count = 0;
                all->get_Size(&count);
                for (UINT32 i = 0; i < count; ++i) {
                    ComPtr<IVoiceInformation> voice;
                    if (FAILED(all->GetAt(i, voice.GetAddressOf())) || voice == nullptr) {
                        continue;
                    }
                    HSTRING id{};
                    voice->get_Id(&id);
                    const std::wstring idText = CopyHString(id);
                    if (id != nullptr) {
                        WindowsDeleteString(id);
                    }
                    if (!idText.empty()) {
                        winrtVoices.emplace_back(idText, voice);
                    }
                }
            }
        }
    }
    ready = true;
    SetEvent(readyEvent);

    while (true) {
        WaitForSingleObject(taskEvent, INFINITE);
        if (quitting) {
            break;
        }
        std::wstring text;
        std::wstring voiceId;
        double speakingRate = 1.0;
        {
            std::lock_guard<std::mutex> lock(mtx);
            text = pendingText;
            pendingText.clear();
            voiceId = selectedId;
            speakingRate = SpeedMultiplier(rate);
        }
        if (text.empty()) {
            continue;
        }
        const unsigned long long mySequence = sequence.load();
        std::vector<BYTE> wav;
        if (synth != nullptr && Synthesize(voiceId, text, speakingRate, &wav)) {
            PlayWavBlocking(wav, mySequence);
        }
        doneSequence.store(mySequence);
    }
    winrtVoices.clear();
    synth.Reset();
    RoUninitialize();
}

TtsEngine::TtsEngine() : impl_(std::make_unique<Impl>()) {}

TtsEngine::~TtsEngine() {
    Stop();
    voice_.Reset();
    tokens_.clear();
    if (impl_ != nullptr) {
        if (impl_->worker.joinable()) {
            {
                std::lock_guard<std::mutex> lock(impl_->mtx);
                impl_->quitting = true;
                impl_->pendingText.clear();
            }
            impl_->sequence.fetch_add(1);
            SetEvent(impl_->taskEvent);
            impl_->worker.join();
        }
        if (impl_->taskEvent != nullptr) {
            CloseHandle(impl_->taskEvent);
            impl_->taskEvent = nullptr;
        }
        if (impl_->readyEvent != nullptr) {
            CloseHandle(impl_->readyEvent);
            impl_->readyEvent = nullptr;
        }
    }
}

void TtsEngine::CollectSapiVoices(std::vector<PendingVoice>* out, std::vector<std::wstring>* seenShortNames) {
    ComPtr<ISpObjectTokenCategory> category;
    const HRESULT catHr = CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_INPROC_SERVER,
                                           __uuidof(ISpObjectTokenCategory),
                                           reinterpret_cast<void**>(category.GetAddressOf()));
    if (FAILED(catHr) || category == nullptr) {
        return;
    }
    if (FAILED(category->SetId(SPCAT_VOICES, FALSE))) {
        return;
    }
    ComPtr<IEnumSpObjectTokens> enumTokens;
    if (FAILED(category->EnumTokens(nullptr, nullptr, enumTokens.GetAddressOf())) || enumTokens == nullptr) {
        return;
    }
    while (true) {
        ComPtr<ISpObjectToken> token;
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
        pending.info.oneCore = false;
        pending.info.label = VoiceLabel(pending.info.name, pending.info.language, pending.info.gender);
        seenShortNames->push_back(VoiceShortName(pending.info.name));
        pending.token = token;
        out->push_back(std::move(pending));
    }
}

// OneCore 语音：注册表里能枚举到，且 WinRT 语音表里也有同一个 id，才算可用。
void TtsEngine::CollectOneCoreVoices(std::vector<PendingVoice>* out, std::vector<std::wstring>* seenShortNames) {
    ComPtr<ISpObjectTokenCategory> category;
    const HRESULT catHr = CoCreateInstance(__uuidof(SpObjectTokenCategory), nullptr, CLSCTX_INPROC_SERVER,
                                           __uuidof(ISpObjectTokenCategory),
                                           reinterpret_cast<void**>(category.GetAddressOf()));
    if (FAILED(catHr) || category == nullptr) {
        return;
    }
    if (FAILED(category->SetId(kOneCoreVoices, FALSE))) {
        return;
    }
    ComPtr<IEnumSpObjectTokens> enumTokens;
    if (FAILED(category->EnumTokens(nullptr, nullptr, enumTokens.GetAddressOf())) || enumTokens == nullptr) {
        return;
    }
    while (true) {
        ComPtr<ISpObjectToken> token;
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
        bool supported = false;
        for (const auto& item : impl_->winrtVoices) {
            if (_wcsicmp(item.first.c_str(), pending.info.tokenId.c_str()) == 0) {
                supported = true;
                break;
            }
        }
        if (!supported) {
            continue;
        }
        pending.info.language = TokenAttribute(token.Get(), L"Language");
        pending.info.gender = TokenAttribute(token.Get(), L"Gender");
        pending.info.oneCore = true;
        pending.info.label = VoiceLabel(pending.info.name, pending.info.language, pending.info.gender);

        // 同一音色若 SAPI5 里已有（Desktop 版），优先用 SAPI5。
        const std::wstring shortName = VoiceShortName(pending.info.name);
        const bool duplicated =
            std::any_of(seenShortNames->begin(), seenShortNames->end(), [&](const std::wstring& seen) {
                return _wcsicmp(seen.c_str(), shortName.c_str()) == 0;
            });
        if (duplicated) {
            continue;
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

    // 起 WinRT 工作线程并等它就绪（负责 OneCore 语音的合成与播放）。
    impl_->taskEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    impl_->readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (impl_->taskEvent == nullptr || impl_->readyEvent == nullptr) {
        if (error != nullptr) {
            *error = L"无法创建语音线程事件。";
        }
        return false;
    }
    impl_->worker = std::thread(&Impl::ThreadMain, impl_.get());
    WaitForSingleObject(impl_->readyEvent, 5000);

    std::vector<PendingVoice> pending;
    std::vector<std::wstring> seen;
    CollectSapiVoices(&pending, &seen);
    CollectOneCoreVoices(&pending, &seen);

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
        voice_->SetRate(SapiRateForMultiplier(SpeedMultiplier(rate_)));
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
    if (index < 0 || index >= static_cast<int>(voices_.size()) || index >= static_cast<int>(tokens_.size())) {
        return false;
    }
    const VoiceInfo& info = voices_[static_cast<size_t>(index)];
    if (info.oneCore) {
        useWinRt_ = true;
        {
            std::lock_guard<std::mutex> lock(impl_->mtx);
            impl_->selectedId = info.tokenId;
            impl_->rate = rate_;
        }
        selectedVoice_ = index;
        return true;
    }
    if (voice_ == nullptr) {
        return false;
    }
    const HRESULT hr = voice_->SetVoice(tokens_[static_cast<size_t>(index)].Get());
    if (FAILED(hr)) {
        return false;
    }
    useWinRt_ = false;
    selectedVoice_ = index;
    voice_->SetRate(SapiRateForMultiplier(SpeedMultiplier(rate_)));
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
        voice_->SetRate(SapiRateForMultiplier(SpeedMultiplier(rate_)));
    }
    if (impl_ != nullptr) {
        std::lock_guard<std::mutex> lock(impl_->mtx);
        impl_->rate = rate_;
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
    if (useWinRt_ && impl_ != nullptr && impl_->taskEvent != nullptr) {
        {
            std::lock_guard<std::mutex> lock(impl_->mtx);
            impl_->pendingText = text;
        }
        impl_->paused = false;
        impl_->sequence.fetch_add(1);
        SetEvent(impl_->taskEvent);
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
    if (useWinRt_ && impl_ != nullptr) {
        return impl_->doneSequence.load() >= impl_->sequence.load();
    }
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
    if (useWinRt_ && impl_ != nullptr) {
        impl_->paused = true;
        return;
    }
    if (voice_ != nullptr) {
        voice_->Pause();
    }
}

void TtsEngine::Resume() {
    if (useWinRt_ && impl_ != nullptr) {
        impl_->paused = false;
        return;
    }
    if (voice_ != nullptr) {
        voice_->Resume();
    }
}

void TtsEngine::Stop() {
    if (impl_ != nullptr) {
        impl_->paused = false;
        impl_->sequence.fetch_add(1);
    }
    if (useWinRt_ && impl_ != nullptr) {
        return;
    }
    if (voice_ != nullptr) {
        voice_->Resume();
        voice_->Speak(nullptr, SPF_PURGEBEFORESPEAK, nullptr);
    }
}

}  // namespace bv
