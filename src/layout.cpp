#include "layout.h"

#include <algorithm>
#include <cmath>

#include "util.h"

namespace bv {

namespace {

struct StyleSpec {
    float sizeScale = 1.0f;
    DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
    float before = 0.0f;      // 以 bodySize 为单位
    float after = 0.0f;
    float lineSpacing = 1.62f;
    float indentX = 0.0f;
    float padTop = 0.0f;
    float padBottom = 0.0f;
    float padLeft = 0.0f;
    bool center = false;
    bool monospace = false;
    BlockDecoration decoration = BlockDecoration::None;
};

StyleSpec SpecFor(BlockStyle style) {
    StyleSpec s;
    switch (style) {
        case BlockStyle::H1:
            s.sizeScale = 1.72f;
            s.weight = DWRITE_FONT_WEIGHT_BOLD;
            s.before = 1.15f;
            s.after = 0.85f;
            s.lineSpacing = 1.32f;
            s.center = true;
            break;
        case BlockStyle::H2:
            s.sizeScale = 1.42f;
            s.weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
            s.before = 1.15f;
            s.after = 0.55f;
            s.lineSpacing = 1.36f;
            break;
        case BlockStyle::H3:
            s.sizeScale = 1.2f;
            s.weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
            s.before = 0.92f;
            s.after = 0.4f;
            s.lineSpacing = 1.42f;
            break;
        case BlockStyle::H4:
            s.sizeScale = 1.08f;
            s.weight = DWRITE_FONT_WEIGHT_SEMI_BOLD;
            s.before = 0.72f;
            s.after = 0.32f;
            s.lineSpacing = 1.5f;
            break;
        case BlockStyle::Quote:
            s.sizeScale = 0.97f;
            s.before = 0.35f;
            s.after = 0.75f;
            s.lineSpacing = 1.58f;
            s.indentX = 22.0f;
            s.decoration = BlockDecoration::QuoteBar;
            break;
        case BlockStyle::Code:
            s.sizeScale = 0.86f;
            s.before = 0.5f;
            s.after = 0.85f;
            s.lineSpacing = 1.42f;
            s.indentX = 16.0f;
            s.padTop = 12.0f;
            s.padBottom = 12.0f;
            s.monospace = true;
            s.decoration = BlockDecoration::CodeBox;
            break;
        case BlockStyle::ListItem:
            s.sizeScale = 1.0f;
            s.before = 0.08f;
            s.after = 0.32f;
            s.lineSpacing = 1.55f;
            break;
        case BlockStyle::Rule:
            s.before = 0.9f;
            s.after = 1.1f;
            s.decoration = BlockDecoration::RuleLine;
            break;
        case BlockStyle::Image:
            s.before = 0.62f;
            s.after = 0.85f;
            break;
        default:
            s.before = 0.0f;
            s.after = 0.72f;
            s.lineSpacing = 1.62f;
            break;
    }
    return s;
}

}  // namespace

void ChapterLayout::Clear() {
    blocks_.clear();
    totalHeight_ = 0.0f;
    valid_ = false;
}

bool ChapterLayout::MatchesTheme(const ReaderTheme& theme, float viewWidth) const {
    return valid_ && bodySize_ == theme.bodySize && fontFamily_ == theme.fontFamily && codeFamily_ == theme.codeFamily &&
           std::fabs(marginX_ - theme.marginX) < 0.5f && std::fabs(viewWidth_ - viewWidth) < 0.5f &&
           std::fabs(maxImageH_ - theme.maxImageHeight) < 0.5f;
}

void ChapterLayout::Build(const Chapter& chapter, IDWriteFactory* dwrite, const ReaderTheme& theme, float viewWidth) {
    blocks_.clear();
    bodySize_ = theme.bodySize;
    fontFamily_ = theme.fontFamily;
    codeFamily_ = theme.codeFamily;
    viewWidth_ = viewWidth;
    valid_ = true;
    maxImageH_ = theme.maxImageHeight;

    const float body = theme.bodySize;
    // 正文列 = 视图宽度减去左右留白；留白由主题 marginX 决定（用户可在工具栏“边距”里调整）。
    // 视图过窄时保证正文列至少 220 DIP 并水平居中。
    const float sidePad = std::max(8.0f, theme.marginX);
    marginX_ = sidePad;
    contentWidth_ = std::max(220.0f, viewWidth - sidePad * 2.0f);
    contentLeft_ = std::max(12.0f, (viewWidth - contentWidth_) * 0.5f);
    topPadding_ = 26.0f;
    bottomPadding_ = 56.0f;

    float y = 0.0f;
    blocks_.reserve(chapter.blocks.size());

    for (size_t i = 0; i < chapter.blocks.size(); ++i) {
        const Block& block = chapter.blocks[i];
        const StyleSpec spec = SpecFor(block.style);
        BlockLayout laid;
        laid.decoration = spec.decoration;

        float before = spec.before * body;
        const float after = spec.after * body;
        if (i == 0) {
            before = std::min(before, 6.0f);
        }
        y += before;

        if (block.style == BlockStyle::Rule) {
            laid.y = y;
            laid.height = 1.0f;
            y += laid.height + after;
            blocks_.push_back(std::move(laid));
            continue;
        }

        if (block.style == BlockStyle::Image) {
            laid.y = y;
            laid.isImage = true;
            float dispW = 0.0f;
            float dispH = 0.0f;
            if (!block.imageBytes.empty() && block.imageWidth > 0 && block.imageHeight > 0) {
                const float iw = static_cast<float>(block.imageWidth);
                const float ih = static_cast<float>(block.imageHeight);
                const float maxW = std::max(120.0f, contentWidth_);
                const float maxH = std::max(120.0f, theme.maxImageHeight);
                float scale = std::min(maxW / iw, maxH / ih);
                scale = std::min(scale, 1.5f);  // 小图最多放大到 1.5 倍，避免过度模糊
                dispW = std::max(24.0f, iw * scale);
                dispH = std::max(24.0f, ih * scale);
            } else {
                // 图片缺失或无法解码：留一个占位框显示提示文字。
                dispW = std::min(contentWidth_, 420.0f);
                dispH = 92.0f;
            }
            laid.imageW = dispW;
            laid.imageH = dispH;
            laid.height = dispH;
            y += laid.height + after;
            blocks_.push_back(std::move(laid));
            continue;
        }

        const float fontSize = body * spec.sizeScale;
        const std::wstring& family = spec.monospace ? codeFamily_ : fontFamily_;

        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        HRESULT hr = dwrite->CreateTextFormat(family.c_str(), nullptr, spec.weight, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, fontSize, L"zh-CN", format.GetAddressOf());
        if (FAILED(hr) || format == nullptr) {
            // 字体缺失时退回默认字体。
            dwrite->CreateTextFormat(L"Segoe UI", nullptr, spec.weight, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, fontSize, L"zh-CN", format.GetAddressOf());
        }
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
        // PROPORTIONAL 模式下 baseline 也是相对自然基线的倍数（0 会让首行文字被顶出布局框）。
        format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_PROPORTIONAL, spec.lineSpacing, spec.lineSpacing);
        format->SetTextAlignment(spec.center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

        float indent = spec.indentX;
        if (block.style == BlockStyle::ListItem) {
            indent += static_cast<float>(block.level) * 22.0f;
        }
        const float layoutWidth = std::max(80.0f, contentWidth_ - indent);

        Microsoft::WRL::ComPtr<IDWriteTextLayout> textLayout;
        hr = dwrite->CreateTextLayout(block.plain.c_str(), static_cast<UINT32>(block.plain.size()), format.Get(),
                                      layoutWidth, 200000.0f, textLayout.GetAddressOf());
        if (FAILED(hr) || textLayout == nullptr) {
            laid.y = y;
            laid.height = fontSize * 1.5f;
            y += laid.height + after;
            blocks_.push_back(std::move(laid));
            continue;
        }

        // 应用行内样式。
        UINT32 cursor = 0;
        for (const auto& run : block.runs) {
            const UINT32 len = static_cast<UINT32>(run.text.size());
            if (len == 0) {
                continue;
            }
            DWRITE_TEXT_RANGE range{cursor, len};
            if (run.flags & kInlineBold) {
                textLayout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, range);
            }
            if (run.flags & kInlineItalic) {
                textLayout->SetFontStyle(DWRITE_FONT_STYLE_ITALIC, range);
            }
            if (run.flags & kInlineUnderline) {
                textLayout->SetUnderline(TRUE, range);
            }
            if (run.flags & kInlineCode) {
                textLayout->SetFontFamilyName(codeFamily_.c_str(), range);
                textLayout->SetFontSize(fontSize * 0.92f, range);
            }
            cursor += len;
        }

        DWRITE_TEXT_METRICS metrics{};
        textLayout->GetMetrics(&metrics);
        float textHeight = metrics.height;
        if (!(textHeight > 0.0f)) {
            textHeight = fontSize * 1.5f;
        }

        laid.y = y;
        laid.indentX = indent;
        laid.textOffsetY = spec.padTop;
        laid.height = textHeight + spec.padTop + spec.padBottom;
        laid.textLayout = std::move(textLayout);
        y += laid.height + after;
        blocks_.push_back(std::move(laid));
    }

    totalHeight_ = y + bottomPadding_;
}

float ChapterLayout::BlockTop(int index) const {
    if (index < 0 || index >= static_cast<int>(blocks_.size())) {
        return 0.0f;
    }
    return topPadding_ + blocks_[static_cast<size_t>(index)].y;
}

float ChapterLayout::BlockBottom(int index) const {
    if (index < 0 || index >= static_cast<int>(blocks_.size())) {
        return 0.0f;
    }
    const BlockLayout& b = blocks_[static_cast<size_t>(index)];
    return topPadding_ + b.y + b.height;
}

const BlockLayout* ChapterLayout::GetBlock(int index) const {
    if (index < 0 || index >= static_cast<int>(blocks_.size())) {
        return nullptr;
    }
    return &blocks_[static_cast<size_t>(index)];
}

int ChapterLayout::BlockAtY(float chapterY) const {
    const float y = chapterY - topPadding_;
    if (blocks_.empty() || y < 0.0f) {
        return -1;
    }
    for (int i = static_cast<int>(blocks_.size()) - 1; i >= 0; --i) {
        if (y >= blocks_[static_cast<size_t>(i)].y) {
            return i;
        }
    }
    return -1;
}

int ChapterLayout::FirstVisibleBlock(float chapterY) const {
    const float y = chapterY - topPadding_;
    for (int i = 0; i < static_cast<int>(blocks_.size()); ++i) {
        const BlockLayout& b = blocks_[static_cast<size_t>(i)];
        if (b.y + b.height > y) {
            return i;
        }
    }
    return blocks_.empty() ? -1 : static_cast<int>(blocks_.size()) - 1;
}

bool ChapterLayout::HitTest(const Chapter& chapter, float viewX, float viewY, float scrollY, int& blockIndex,
                            int& offset) const {
    blockIndex = -1;
    offset = 0;
    if (blocks_.empty()) {
        return false;
    }
    const float viewContentX = viewX - contentLeft_;
    if (viewContentX < 0.0f || viewContentX > contentWidth_) {
        return false;
    }
    const float chapterY = viewY + scrollY;
    const int idx = BlockAtY(chapterY);
    if (idx < 0 || idx >= static_cast<int>(blocks_.size())) {
        return false;
    }
    blockIndex = idx;
    const BlockLayout& b = blocks_[static_cast<size_t>(idx)];
    if (b.textLayout == nullptr || idx >= static_cast<int>(chapter.blocks.size())) {
        return true;
    }
    const float localX = viewContentX - b.indentX;
    const float localY = chapterY - (topPadding_ + b.y) - b.textOffsetY;
    BOOL isTrailing = FALSE;
    BOOL isInside = FALSE;
    DWRITE_HIT_TEST_METRICS metrics{};
    if (SUCCEEDED(b.textLayout->HitTestPoint(localX, localY, &isTrailing, &isInside, &metrics))) {
        offset = static_cast<int>(metrics.textPosition) + (isTrailing ? static_cast<int>(metrics.length) : 0);
        const int maxLen = static_cast<int>(chapter.blocks[static_cast<size_t>(idx)].plain.size());
        offset = std::clamp(offset, 0, maxLen);
    }
    return true;
}

void ChapterLayout::RangeRects(int blockIndex, int localStart, int localLen, std::vector<D2D1_RECT_F>& rects) const {
    rects.clear();
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size()) || localLen <= 0) {
        return;
    }
    const BlockLayout& b = blocks_[static_cast<size_t>(blockIndex)];
    if (b.textLayout == nullptr) {
        return;
    }
    UINT32 actual = 0;
    b.textLayout->HitTestTextRange(static_cast<UINT32>(std::max(0, localStart)), static_cast<UINT32>(localLen), 0.0f,
                                   0.0f, nullptr, 0, &actual);
    if (actual == 0) {
        return;
    }
    std::vector<DWRITE_HIT_TEST_METRICS> metrics(actual);
    if (FAILED(b.textLayout->HitTestTextRange(static_cast<UINT32>(std::max(0, localStart)),
                                              static_cast<UINT32>(localLen), 0.0f, 0.0f, metrics.data(), actual,
                                              &actual))) {
        return;
    }
    const float baseX = contentLeft_ + b.indentX;
    const float baseY = topPadding_ + b.y + b.textOffsetY;
    rects.reserve(actual);
    for (UINT32 i = 0; i < actual; ++i) {
        const auto& m = metrics[i];
        if (m.width <= 0.0f) {
            continue;
        }
        D2D1_RECT_F r;
        r.left = baseX + m.left;
        r.top = baseY + m.top;
        r.right = r.left + m.width;
        r.bottom = r.top + m.height;
        rects.push_back(r);
    }
}

void ChapterLayout::SetUnderline(int blockIndex, int localStart, int localLen, bool on) {
    if (blockIndex < 0 || blockIndex >= static_cast<int>(blocks_.size()) || localLen <= 0) {
        return;
    }
    BlockLayout& b = blocks_[static_cast<size_t>(blockIndex)];
    if (b.textLayout == nullptr) {
        return;
    }
    DWRITE_TEXT_RANGE range{};
    range.startPosition = static_cast<UINT32>(std::max(0, localStart));
    range.length = static_cast<UINT32>(localLen);
    b.textLayout->SetUnderline(on ? TRUE : FALSE, range);
}

}  // namespace bv