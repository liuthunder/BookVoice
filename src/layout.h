#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "document.h"

namespace bv {

struct ReaderTheme {
    float bodySize = 20.0f;
    std::wstring fontFamily = L"Microsoft YaHei";
    std::wstring codeFamily = L"Consolas";
    float marginX = 72.0f;         // 正文左右留白（DIP）：内容列左/右各留出的空白
    float maxImageHeight = 560.0f;  // 图片最大显示高度（DIP），超出按比例缩小
};

enum class BlockDecoration : uint8_t {
    None = 0,
    QuoteBar,
    CodeBox,
    RuleLine,
};

struct BlockLayout {
    float y = 0.0f;             // 相对章节内容顶部
    float height = 0.0f;        // 含内边距
    float indentX = 0.0f;       // 相对内容列左边缘
    float textOffsetY = 0.0f;   // 文本在块内的纵向内边距
    BlockDecoration decoration = BlockDecoration::None;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> textLayout;
    bool isImage = false;
    float imageW = 0.0f;        // 图片显示宽高（DIP）；无法显示的图片用占位框宽高
    float imageH = 0.0f;
};

// 单章排版结果：每个 Block 对应一个 IDWriteTextLayout，按 2D 坐标竖直排列。
class ChapterLayout {
 public:
  void Clear();
  void Build(const Chapter& chapter, IDWriteFactory* dwrite, const ReaderTheme& theme, float viewWidth);

  bool IsValid() const { return valid_; }
  int BlockCount() const { return static_cast<int>(blocks_.size()); }
  float ContentLeft() const { return contentLeft_; }
  float ContentWidth() const { return contentWidth_; }
  float TotalHeight() const { return totalHeight_; }
  float TopPadding() const { return topPadding_; }

  float BlockTop(int index) const;
  float BlockBottom(int index) const;
  const BlockLayout* GetBlock(int index) const;
  // 找到 chapterY 所在的块（落在段间距里时归到上一个块）。
  int BlockAtY(float chapterY) const;
  // 找到 chapterY 之后第一个还没结束的块，用于判断当前阅读到的段落。
  int FirstVisibleBlock(float chapterY) const;

  // 点击命中：viewX/viewY 相对内容视图区左上角（不含量化），scrollY 为当前滚动量。
  bool HitTest(const Chapter& chapter, float viewX, float viewY, float scrollY, int& blockIndex, int& offset) const;

  // 计算块内 [localStart, localStart+localLen) 在章节坐标系下的高亮矩形。
  void RangeRects(int blockIndex, int localStart, int localLen, std::vector<D2D1_RECT_F>& rects) const;

  // 用字体自带的下划线标出块内 [localStart, localStart+localLen)（on=false 清除）。
  void SetUnderline(int blockIndex, int localStart, int localLen, bool on);

  float bodySize() const { return bodySize_; }
  const std::wstring& fontFamily() const { return fontFamily_; }
  bool MatchesTheme(const ReaderTheme& theme, float viewWidth) const;

 private:
  std::vector<BlockLayout> blocks_;
  float contentLeft_ = 0.0f;
  float contentWidth_ = 0.0f;
  float totalHeight_ = 0.0f;
  float topPadding_ = 28.0f;
  float bottomPadding_ = 48.0f;
  float bodySize_ = 20.0f;
  float viewWidth_ = 0.0f;
  float marginX_ = 0.0f;
  float maxImageH_ = 0.0f;
  std::wstring fontFamily_;
  std::wstring codeFamily_;
  bool valid_ = false;
};

}  // namespace bv