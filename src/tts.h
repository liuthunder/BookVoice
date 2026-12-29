#pragma once

#include <windows.h>

#include <sapi.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace bv {

struct VoiceInfo {
    std::wstring name;      // 系统原名，如 “Microsoft Kangkang - Chinese (Simplified, PRC)”
    std::wstring tokenId;   // SAPI token id，用于写配置后下次恢复
    std::wstring language;  // 例如 "804" 或 "409"
    std::wstring gender;    // "Male" / "Female"，可能为空
    std::wstring label;     // 菜单显示名，如“康康（中文 · 男声）”
    bool oneCore = false;   // 来自 Windows OneCore 语音目录
};

// 对 Windows SAPI 5 语音的薄封装：逐句异步朗读，支持暂停/继续/停止。
// 语音列表同时枚举 SAPI5（Speech\Voices）与 OneCore（Speech_OneCore\Voices）
// 两处，OneCore 的中文语音（如康康/瑶瑶）经能力探测确认可被 SAPI 驱动后才列入。
class TtsEngine {
 public:
  TtsEngine();
  ~TtsEngine();

  TtsEngine(const TtsEngine&) = delete;
  TtsEngine& operator=(const TtsEngine&) = delete;

  bool Init(std::wstring* error);
  bool IsReady() const { return voice_ != nullptr; }
  const std::vector<VoiceInfo>& Voices() const { return voices_; }
  int SelectedVoiceIndex() const { return selectedVoice_; }

  bool SelectVoiceByTokenId(const std::wstring& tokenId);
  bool SelectVoiceByIndex(int index);
  void SetRate(int rate);  // -10 ~ 10
  int Rate() const { return rate_; }

  // 异步朗读一段文本，会打断当前正在朗读的内容。
  bool Speak(const std::wstring& text, std::wstring* error = nullptr);
  // 当前这一段是否已经朗读完毕（仅在朗读状态下轮询）。
  bool IsUtteranceDone() const;
  void Pause();
  void Resume();
  void Stop();

 private:
  struct PendingVoice {
    VoiceInfo info;
    Microsoft::WRL::ComPtr<ISpObjectToken> token;
  };

  void CollectVoices(const wchar_t* categoryId, bool oneCore, std::vector<PendingVoice>* out,
                     std::vector<std::wstring>* seenShortNames);
  bool ApplyVoice(int index);

  Microsoft::WRL::ComPtr<ISpVoice> voice_;
  std::vector<VoiceInfo> voices_;
  std::vector<Microsoft::WRL::ComPtr<ISpObjectToken>> tokens_;
  int selectedVoice_ = -1;
  int rate_ = 0;
};

}  // namespace bv
