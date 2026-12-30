#pragma once

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "document.h"
#include "layout.h"
#include "tts.h"

namespace bv {

constexpr wchar_t kMainWindowClass[] = L"BookVoiceMainWindow";
constexpr wchar_t kAppName[] = L"BookVoice";
constexpr ULONG_PTR kCopyDataOpenFile = 0x42564F50;  // 'BVOP'

// 自动化测试用查询消息：SendMessage 的返回值即查询结果。
enum BvQueryMessage : UINT {
    WM_BV_QUERY_LOADED = WM_APP + 101,         // 1 = 已打开文档
    WM_BV_QUERY_TTS_STATE = WM_APP + 102,      // 0 空闲 / 1 朗读中 / 2 已暂停
    WM_BV_QUERY_CHAPTER = WM_APP + 103,        // 当前章节下标
    WM_BV_QUERY_CHAPTER_COUNT = WM_APP + 104,  // 章节总数
    WM_BV_QUERY_PERCENT = WM_APP + 105,        // 阅读进度 0..100
    WM_BV_QUERY_UTTERANCE = WM_APP + 106,      // 当前朗读句下标，-1 表示无
    WM_BV_QUERY_UTTERANCE_COUNT = WM_APP + 107,
    WM_BV_QUERY_FONT_SIZE = WM_APP + 108,
    WM_BV_QUERY_SIDEBAR = WM_APP + 109,        // 1 = 目录侧栏可见
    WM_BV_QUERY_SCROLL = WM_APP + 110,         // 当前滚动位置（DIP 取整）
    WM_BV_QUERY_HOTKEY_OK = WM_APP + 111,      // bit0 切换热键，bit1 停止热键
    WM_BV_QUERY_MARGIN_X = WM_APP + 112,       // 左右留白设置（DIP）
    WM_BV_QUERY_CONTENT_LEFT = WM_APP + 113,   // 正文列左边缘（相对内容视图，DIP 取整）
    WM_BV_QUERY_IMAGE_COUNT = WM_APP + 114,    // 当前章节图片块数量
    WM_BV_QUERY_IMAGE_LOADED = WM_APP + 115,   // 当前章节可显示（字节与尺寸有效）的图片数
    WM_BV_QUERY_IMAGE_CACHE = WM_APP + 116,    // 已解码并缓存的位图数量
    WM_BV_QUERY_MEDIA_KEY_OK = WM_APP + 117,   // 1 = 媒体播放/暂停键全局钩子已安装
    WM_BV_QUERY_LOADING = WM_APP + 118,        // 1 = PDF 剩余页面仍在后台解析
    WM_BV_QUERY_VOICE_COUNT = WM_APP + 119,    // 可用朗读语音数量
    WM_BV_QUERY_VOICE_INDEX = WM_APP + 120,    // 当前选中语音下标（-1 = 未确定）
};

class MainWindow {
 public:
  explicit MainWindow(HINSTANCE instance);
  ~MainWindow();

  static bool RegisterWindowClass(HINSTANCE instance);
  bool Create(const std::wstring& initialFile);
  HWND hwnd() const { return hwnd_; }

  // 供主程序在单实例转发时调用。
  bool OpenFileExternal(const std::wstring& path);
  void OnCopyData(const COPYDATASTRUCT* cds);

 private:
  enum class TtsState { Idle = 0, Playing = 1, Paused = 2 };

  struct Button {
    int id = 0;
    std::wstring label;
    D2D1_RECT_F rect{};
    bool accent = false;
  };

  struct TocRow {
    int tocIndex = 0;
    float y = 0.0f;
    float height = 34.0f;
  };

  // 连续滚动排版缓存：每章一份排版结果，top 为该章在全文纵向坐标系中的起点。
  struct ChapterSlot {
    std::unique_ptr<ChapterLayout> layout;
    float top = 0.0f;
  };

  static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
  LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

  // --- 初始化与资源 ---
  void CreateGraphicResources();
  void CreateBrushes();
  void CreateUiFormats();
  void EnsureLogoBitmap();
  bool EnsureRenderTarget();
  void DiscardRenderTarget();
  void UpdateDpi(UINT dpi, const RECT* suggested);
  // 按 config_.inkMode 设置文本抗锯齿与 DWrite 渲染参数（墨水屏需要灰度、禁子像素）。
  void ApplyInkRendering();
  // 按 config_.inkMode 调整主题色（纯黑白 + 可见边框）。
  void ApplyInkPalette();

  // --- 布局计算 ---
  void UpdateLayout();
  void BuildButtons();
  void UpdateWelcomeLayout();
  void BuildTocRows();
  void ScrollTocToActive();
  void EnsureLayout();
  void ClearLayouts();
  const ChapterLayout* LayoutAt(int chapter) const;
  float ChapterTop(int chapter) const;
  int ChapterAtGlobalY(float globalY) const;
  void SyncChapterFromScroll();
  void RelayoutPreservingPosition();
  void ClampScroll();
  float MaxScroll() const;
  int TopBlockIndex() const;
  int CurrentPercent() const;
  int ActiveTocIndex() const;
  D2D1_RECT_F ScrollbarThumbRect(bool& visible) const;

  // --- 绘制 ---
  void Paint();
  void PaintTopBar();
  void PaintSidebar();
  void PaintContent();
  void PaintImageBlock(const Block& block, const BlockLayout& bl, const std::wstring& cacheKey, float baseX,
                       float contentW, float top);
  Microsoft::WRL::ComPtr<ID2D1Bitmap> GetImageBitmap(const Block& block, const std::wstring& cacheKey);
  void PaintWelcome();
  void PaintScrollbar();
  void DrawTextInRect(const std::wstring& text, const D2D1_RECT_F& rect, IDWriteTextFormat* format,
                      ID2D1Brush* brush, D2D1_DRAW_TEXT_OPTIONS options = D2D1_DRAW_TEXT_OPTIONS_CLIP);
  void FillRoundRect(const D2D1_RECT_F& rect, float radius, ID2D1Brush* brush);
  void DrawRoundRect(const D2D1_RECT_F& rect, float radius, ID2D1Brush* brush, float strokeWidth = 1.0f);

  // --- 文档与阅读位置 ---
  void ShowOpenDialog();
  void OpenFile(const std::wstring& path);
  void CloseDocument();
  void SaveCurrentPosition();
  void StartPdfBackgroundLoad();
  void OnPdfBatchReady();
  void CancelPdfLoading();
  void SwitchChapter(int chapter, int block, bool stopReading);
  void JumpToToc(int tocIndex);
  void PrevChapter();
  void NextChapter();
  void SetStatus(const std::wstring& message, UINT durationMs = 3500);
  void UpdateWindowTitle();

  // --- 朗读 ---
  bool EnsureTts();
  void ToggleReading();
  void StartReadingFromCurrentPosition();
  void StartReadingFrom(int chapter, int block, int offset);
  void StartUtterance(int index);
  void PollUtterance();
  void PauseReading();
  void ResumeReading();
  void StopReading();
  void StopReadingSilently();
  void FinishReading();
  void ScrollToHighlight();
  void SyncReadingUnderline();
  void SetRate(int rate);
  int AutoVoiceIndex() const;

  // --- 菜单与命令 ---
  void ExecuteCommand(int id);
  void ShowButtonMenu(int buttonId);
  void ShowContextMenu(int clientX, int clientY);
  void ShowAboutDialog();
  void ToggleFullscreen();
  void ToggleSidebar();
  void ChangeFontSize(int delta);
  void ChangeFontFamily(const std::wstring& family);
  void SetMarginX(int margin);
  void TogglePlaybackFromUi();
  void HandleMediaPlayPause();
  void RefreshEink();  // 后台让墨水屏全刷（翻页后自动调用，无界面按钮）

  // --- 输入 ---
  D2D1_POINT_2F ToDip(LPARAM lParam) const;
  int ButtonAt(D2D1_POINT_2F p) const;
  int TocRowAt(D2D1_POINT_2F p) const;
  int WelcomeHit(D2D1_POINT_2F p) const;  // -1 无，0 打开按钮，1+ 最近文件下标
  bool InContent(D2D1_POINT_2F p) const;
  void OnMouseMove(LPARAM lParam);
  void OnLButtonDown(LPARAM lParam);
  void OnLButtonUp(LPARAM lParam);
  void OnLButtonDblClk(LPARAM lParam);
  void OnRButtonUp(LPARAM lParam);
  void OnMouseWheel(WPARAM wParam, LPARAM lParam);
  bool OnKeyDown(WPARAM key);
  void UpdateHover(D2D1_POINT_2F p);

  HINSTANCE instance_ = nullptr;
  HWND hwnd_ = nullptr;
  HICON iconBig_ = nullptr;    // WM_SETICON 设置的窗口大图标（DestroyIcon 释放）
  HICON iconSmall_ = nullptr;  // WM_SETICON 设置的窗口小图标
  Config config_;

  // 文档状态
  Document doc_;
  bool hasDoc_ = false;
  int chapter_ = 0;
  float scrollY_ = 0.0f;  // 全文连续滚动的纵向偏移
  float sidebarScroll_ = 0.0f;
  std::vector<ChapterSlot> chapterLayouts_;
  float docTotalHeight_ = 0.0f;
  float builtViewWidth_ = -1.0f;
  float builtBodySize_ = 0.0f;
  float builtMarginX_ = -1.0f;
  float builtMaxImageH_ = -1.0f;
  std::wstring builtFontFamily_;
  std::wstring builtCodeFamily_;
  bool builtLayoutValid_ = false;
  std::vector<Utterance> utterances_;
  std::vector<TocRow> tocRows_;
  float tocContentHeight_ = 0.0f;
  std::wstring pendingOpenPath_;

  // PDF 后台分批加载
  std::unique_ptr<PdfProgressiveLoader> pdfLoader_;
  std::thread pdfWorker_;
  std::mutex pdfBatchMutex_;
  std::vector<PdfPageBatch> pdfPendingBatches_;
  bool pdfBatchError_ = false;

  // 朗读状态
  TtsEngine tts_;
  bool ttsTried_ = false;
  std::wstring ttsInitError_;
  TtsState ttsState_ = TtsState::Idle;
  int utterIdx_ = -1;
  // 当前已用字体下划线标出的句子范围（-1 表示没有）
  int ulChapter_ = -1;
  int ulBlock_ = -1;
  int ulStart_ = 0;
  int ulLen_ = 0;

  // 绘图资源
  Microsoft::WRL::ComPtr<ID2D1Factory> d2dFactory_;
  Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
  Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> hwndRt_;
  // 当前绘制目标，通常就是 hwndRt_（留作离屏目标的扩展点）。
  Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBg_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushSurface_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushSidebar_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushBorder_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushText_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushMuted_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushAccent_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushAccentHover_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushAccentSoft_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushCodeBg_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushQuoteBar_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushQuoteText_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushWhite_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushHover_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushScrollThumb_;
  Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brushScrollThumbHot_;
  Microsoft::WRL::ComPtr<ID2D1Bitmap> logoBitmap_;  // 欢迎页 logo（设备相关位图，随渲染目标重建）
  std::map<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap>> imageCache_;  // 正文图片位图缓存（随渲染目标/文档重建）

  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtUi_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtUiBold_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtUiCenter_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSmall_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSmallRight_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSmallCenter_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtToc_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtTocBold_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtSidebarHeader_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtWelcomeTitle_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtWelcomeSub_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtWelcomeSection_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtRecentTitle_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtRecentPath_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtRecentPct_;
  Microsoft::WRL::ComPtr<IDWriteTextFormat> fmtHint_;
  Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis_;
  Microsoft::WRL::ComPtr<IDWriteRenderingParams> inkParams_;

  float dpi_ = 96.0f;
  float scale_ = 1.0f;
  int clientPxW_ = 0;
  int clientPxH_ = 0;
  float clientW_ = 0.0f;
  float clientH_ = 0.0f;

  // UI 几何（DIP）
  float topBarH_ = 52.0f;
  float sidebarW_ = 276.0f;
  float contentAreaX_ = 0.0f;
  float contentAreaY_ = 0.0f;
  float contentAreaW_ = 0.0f;
  float contentAreaH_ = 0.0f;
  float contentBottom_ = 0.0f;
  std::vector<Button> buttons_;
  std::vector<std::wstring> buttonLabels_;  // 每个按钮的绘制文本（可随状态变化）
  D2D1_RECT_F welcomeOpenRect_{};
  std::vector<D2D1_RECT_F> recentRects_;
  D2D1_RECT_F welcomeLogoRect_{};

  // 交互
  int hoverButtonId_ = 0;
  int hoverTocRow_ = -1;
  int hoverWelcome_ = -1;
  bool hoverScrollbar_ = false;
  bool draggingScrollbar_ = false;
  bool scrollbarDragActive_ = false;
  float dragOffsetY_ = 0.0f;
  float einkScrollAccum_ = 0.0f;  // 滚轮累计滚动量：满一屏触发一次墨水屏全刷
  bool mouseTracking_ = false;
  int pressedButtonId_ = 0;
  int ctxChapter_ = -1;
  int ctxBlock_ = -1;
  int ctxOffset_ = 0;

  // 全屏
  bool fullscreen_ = false;
  LONG_PTR savedStyle_ = 0;
  RECT savedRect_{};
  RECT normalRect_{};  // 关闭时写回配置的窗口矩形
  bool savedWindowPlacement_ = false;

  bool hotkeyToggleOk_ = false;
  bool hotkeyStopOk_ = false;
  bool mediaKeyHookOk_ = false;
  ULONGLONG lastMediaToggleTick_ = 0;
};

}  // namespace bv