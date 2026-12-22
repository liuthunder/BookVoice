#pragma once

#include <windows.h>

#include <sapi.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace bv {

struct VoiceInfo {
    std::wstring name;
    std::wstring tokenId;
    std::wstring language;  // 例如 "804" 或 "409"
};

// 对 Windows SAPI 5 语音的薄封装：逐句异步朗读，支持暂停/继续/停止。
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
  bool ApplyVoice(int index);
  Microsoft::WRL::ComPtr<ISpVoice> voice_;
  std::vector<VoiceInfo> voices_;
  std::vector<Microsoft::WRL::ComPtr<ISpObjectToken>> tokens_;
  int selectedVoice_ = -1;
  int rate_ = 0;
};

}  // namespace bv