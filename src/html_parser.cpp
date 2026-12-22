#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "document.h"
#include "util.h"

namespace bv {

namespace {

struct HtmlAttr {
    std::wstring name;
    std::wstring value;
};

struct HtmlTag {
    bool closing = false;
    bool selfClosing = false;
    std::wstring name;  // 小写、去掉命名空间前缀
    std::vector<HtmlAttr> attrs;

    const std::wstring* GetAttr(const wchar_t* key) const {
        for (const auto& a : attrs) {
            if (a.name == key) {
                return &a.value;
            }
        }
        return nullptr;
    }
};

std::wstring ToLowerAscii(const std::wstring& s) {
    std::wstring out = s;
    for (auto& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

bool IsVoidTag(const std::wstring& name) {
    static const wchar_t* kVoid[] = {L"br", L"hr", L"img", L"meta", L"link", L"input", L"col", L"area",
                                     L"base", L"embed", L"source", L"track", L"wbr"};
    for (const wchar_t* v : kVoid) {
        if (name == v) {
            return true;
        }
    }
    return false;
}

int HeadingLevelOf(const std::wstring& name) {
    if (name.size() == 2 && name[0] == L'h' && name[1] >= L'1' && name[1] <= L'6') {
        return name[1] - L'0';
    }
    return 0;
}

bool IsBlockTag(const std::wstring& name) {
    static const wchar_t* kBlocks[] = {
        L"p",       L"div",   L"section",  L"article", L"header",   L"footer",  L"aside",
        L"main",    L"body",  L"h1",       L"h2",      L"h3",       L"h4",      L"h5",
        L"h6",      L"blockquote", L"pre", L"li",      L"ul",       L"ol",      L"dl",
        L"dt",      L"dd",    L"table",    L"tr",      L"td",       L"th",      L"figure",
        L"figcaption", L"hr", L"center",   L"address", L"details",  L"summary", L"fieldset",
        L"form",    L"hgroup", L"caption", L"thead",   L"tbody",    L"tfoot"};
    for (const wchar_t* b : kBlocks) {
        if (name == b) {
            return true;
        }
    }
    return false;
}

// 解析标签字符串（不含首尾 '<' '>'），失败返回 false。
bool ParseTagContent(const std::wstring& inner, HtmlTag& tag) {
    size_t i = 0;
    const size_t n = inner.size();
    while (i < n && IsSpaceChar(inner[i])) {
        ++i;
    }
    if (i < n && inner[i] == L'/') {
        tag.closing = true;
        ++i;
    }
    while (i < n && (inner[i] == L'!' || inner[i] == L'?')) {
        ++i;
    }
    const size_t nameStart = i;
    while (i < n && !IsSpaceChar(inner[i]) && inner[i] != L'/' && inner[i] != L'>') {
        ++i;
    }
    if (i == nameStart) {
        return false;
    }
    std::wstring fullName = ToLowerAscii(inner.substr(nameStart, i - nameStart));
    const size_t colon = fullName.rfind(L':');
    tag.name = (colon == std::wstring::npos) ? fullName : fullName.substr(colon + 1);

    while (i < n) {
        while (i < n && IsSpaceChar(inner[i])) {
            ++i;
        }
        if (i >= n) {
            break;
        }
        if (inner[i] == L'/') {
            tag.selfClosing = true;
            ++i;
            continue;
        }
        const size_t attrStart = i;
        while (i < n && !IsSpaceChar(inner[i]) && inner[i] != L'=' && inner[i] != L'/') {
            ++i;
        }
        if (i == attrStart) {
            ++i;
            continue;
        }
        std::wstring attrName = ToLowerAscii(inner.substr(attrStart, i - attrStart));
        const size_t acolon = attrName.rfind(L':');
        if (acolon != std::wstring::npos) {
            attrName = attrName.substr(acolon + 1);
        }
        while (i < n && IsSpaceChar(inner[i])) {
            ++i;
        }
        std::wstring attrValue;
        if (i < n && inner[i] == L'=') {
            ++i;
            while (i < n && IsSpaceChar(inner[i])) {
                ++i;
            }
            if (i < n && (inner[i] == L'"' || inner[i] == L'\'')) {
                const wchar_t quote = inner[i++];
                const size_t start = i;
                while (i < n && inner[i] != quote) {
                    ++i;
                }
                attrValue = DecodeEntities(inner.substr(start, i - start));
                if (i < n) {
                    ++i;
                }
            } else {
                const size_t start = i;
                while (i < n && !IsSpaceChar(inner[i]) && inner[i] != L'>') {
                    ++i;
                }
                attrValue = DecodeEntities(inner.substr(start, i - start));
            }
        }
        tag.attrs.push_back(HtmlAttr{std::move(attrName), std::move(attrValue)});
    }
    return true;
}

// 找到标签结束的 '>'（跳过引号内的内容）。
size_t FindTagEnd(const std::wstring& html, size_t start) {
    wchar_t quote = 0;
    for (size_t i = start; i < html.size(); ++i) {
        const wchar_t c = html[i];
        if (quote != 0) {
            if (c == quote) {
                quote = 0;
            }
        } else if (c == L'"' || c == L'\'') {
            quote = c;
        } else if (c == L'>') {
            return i;
        }
    }
    return std::wstring::npos;
}

struct HtmlBuilder {
    Chapter& chapter;
    std::vector<HtmlAnchor>* anchors;
    std::wstring* htmlTitle;

    int quoteDepth = 0;
    int listDepth = 0;
    bool inPre = false;
    int headingLevel = 0;
    bool listItemStart = false;
    int svgDepth = 0;  // 跳过 svg 内的路径/文字，但保留其中的 <image> 图片

    std::wstring skipTag;
    int skipDepth = 0;
    bool capturingTitle = false;
    std::wstring titleBuffer;

    std::vector<InlineRun> runs;
    std::vector<std::pair<std::wstring, uint8_t>> inlineStack;
    uint8_t inlineFlags = 0;
    bool hasContent = false;
    bool pendingSpace = false;
    wchar_t lastChar = 0;

    HtmlBuilder(Chapter& ch, std::vector<HtmlAnchor>* a, std::wstring* t)
        : chapter(ch), anchors(a), htmlTitle(t) {}

    BlockStyle CurrentStyle() const {
        if (inPre) {
            return BlockStyle::Code;
        }
        if (headingLevel == 1) {
            return BlockStyle::H1;
        }
        if (headingLevel == 2) {
            return BlockStyle::H2;
        }
        if (headingLevel == 3) {
            return BlockStyle::H3;
        }
        if (headingLevel >= 4) {
            return BlockStyle::H4;
        }
        if (listDepth > 0) {
            return BlockStyle::ListItem;
        }
        if (quoteDepth > 0) {
            return BlockStyle::Quote;
        }
        return BlockStyle::Body;
    }

    void Emit(const std::wstring& text) {
        if (text.empty()) {
            return;
        }
        if (!runs.empty() && runs.back().flags == inlineFlags) {
            runs.back().text += text;
        } else {
            runs.push_back(InlineRun{text, inlineFlags});
        }
    }

    void AppendText(const std::wstring& text) {
        if (text.empty() || svgDepth > 0) {
            return;
        }
        if (inPre) {
            std::wstring normalized;
            normalized.reserve(text.size());
            for (wchar_t c : text) {
                if (c == L'\r') {
                    continue;
                }
                if (c == L'\t') {
                    normalized += L"    ";
                } else {
                    normalized.push_back(c);
                }
            }
            if (!normalized.empty()) {
                Emit(normalized);
                hasContent = true;
                lastChar = normalized.back();
            }
            return;
        }
        std::wstring piece;
        for (wchar_t c : text) {
            if (c == 0xA0) {
                c = L' ';
            }
            if (IsSpaceChar(c)) {
                if (hasContent) {
                    pendingSpace = true;
                }
                continue;
            }
            if (c == 0x200B || c == 0xFEFF) {
                continue;
            }
            if (pendingSpace) {
                pendingSpace = false;
                if (hasContent && lastChar != L' ' && lastChar != L'\n') {
                    const bool leftCjk = IsCjk(lastChar);
                    const bool rightCjk = IsCjk(c);
                    // 中文标点与中文之间不补空格。
                    if (!(leftCjk || rightCjk)) {
                        piece.push_back(L' ');
                    }
                }
            }
            piece.push_back(c);
            lastChar = c;
            hasContent = true;
        }
        if (!piece.empty()) {
            Emit(piece);
        }
    }

    void FlushBlock() {
        bool flushed = false;
        if (!runs.empty() && hasContent) {
            if (CurrentStyle() == BlockStyle::ListItem && listItemStart) {
                runs.insert(runs.begin(), InlineRun{L"•  ", 0});
            }
            if (!inPre) {
                // 去掉每行开头可能遗留的换行/空格。
                for (auto& r : runs) {
                    r.text = TrimLeft(r.text);
                    if (!r.text.empty()) {
                        break;
                    }
                }
            }
            Chapter tmp;
            AddRunsBlock(tmp, CurrentStyle(), runs, std::max(0, listDepth - 1));
            if (!tmp.blocks.empty()) {
                chapter.blocks.push_back(std::move(tmp.blocks[0]));
                flushed = true;
            }
        }
        runs.clear();
        hasContent = false;
        pendingSpace = false;
        lastChar = 0;
        if (flushed) {
            listItemStart = false;
        }
    }

    void RecordAnchor(const std::wstring& name) {
        if (anchors == nullptr || name.empty()) {
            return;
        }
        HtmlAnchor a;
        a.name = name;
        a.block = static_cast<int>(chapter.blocks.size());
        anchors->push_back(std::move(a));
    }

    void EmitImageTag(const HtmlTag& tag) {
        std::wstring src;
        if (const std::wstring* s = tag.GetAttr(L"src")) {
            src = *s;
        } else if (const std::wstring* h = tag.GetAttr(L"href")) {
            src = *h;
        }
        if (Trim(src).empty()) {
            return;
        }
        FlushBlock();
        std::wstring alt;
        if (const std::wstring* a = tag.GetAttr(L"alt")) {
            alt = *a;
        }
        Chapter tmp;
        AddImageBlock(tmp, Trim(src), Trim(alt));
        chapter.blocks.push_back(std::move(tmp.blocks[0]));
    }

    void HandleStartTag(const HtmlTag& tag) {
        const std::wstring& name = tag.name;

        if (!skipTag.empty()) {
            if (name == skipTag && !tag.selfClosing) {
                ++skipDepth;
            } else if (skipTag == L"head" && name == L"title" && !tag.closing) {
                capturingTitle = true;
                titleBuffer.clear();
            }
            return;
        }

        if (name == L"svg") {
            if (!tag.selfClosing) {
                ++svgDepth;
            }
            return;
        }
        if (svgDepth > 0) {
            if (name == L"image" && !tag.closing) {
                EmitImageTag(tag);
            }
            return;
        }
        if (name == L"img" && !tag.closing) {
            EmitImageTag(tag);
            return;
        }

        static const wchar_t* kSkip[] = {L"script", L"style", L"head", L"noscript", L"template", L"nav"};
        for (const wchar_t* s : kSkip) {
            if (name == s) {
                if (!tag.selfClosing) {
                    skipTag = name;
                    skipDepth = 1;
                }
                return;
            }
        }

        const std::wstring* idAttr = tag.GetAttr(L"id");
        if (idAttr != nullptr) {
            RecordAnchor(*idAttr);
        }
        if (name == L"a") {
            const std::wstring* nameAttr = tag.GetAttr(L"name");
            if (nameAttr != nullptr) {
                RecordAnchor(*nameAttr);
            }
        }

        if (IsBlockTag(name)) {
            if (name == L"br") {
                AppendText(L"\n");
                pendingSpace = false;
                return;
            }
            FlushBlock();
            if (name == L"hr") {
                Block rule;
                rule.style = BlockStyle::Rule;
                chapter.blocks.push_back(std::move(rule));
                return;
            }
            const int hl = HeadingLevelOf(name);
            if (hl > 0) {
                headingLevel = hl;
            } else if (name == L"blockquote") {
                ++quoteDepth;
            } else if (name == L"ul" || name == L"ol") {
                ++listDepth;
            } else if (name == L"pre") {
                inPre = true;
            } else if (name == L"li") {
                listItemStart = true;
            }
            return;
        }

        if (name == L"br") {
            if (inPre) {
                Emit(L"\n");
                hasContent = true;
                lastChar = L'\n';
            } else {
                Emit(L"\n");
                hasContent = true;
                lastChar = L'\n';
                pendingSpace = false;
            }
            return;
        }

        // 行内样式标签。
        uint8_t newFlags = inlineFlags;
        if (name == L"b" || name == L"strong") {
            newFlags |= kInlineBold;
        } else if (name == L"i" || name == L"em" || name == L"cite" || name == L"var") {
            newFlags |= kInlineItalic;
        } else if (name == L"code" || name == L"kbd" || name == L"samp" || name == L"tt") {
            newFlags |= kInlineCode;
        } else if (name == L"u" || name == L"a") {
            newFlags |= kInlineUnderline;
        }
        if (!tag.selfClosing) {
            inlineStack.emplace_back(name, newFlags);
            inlineFlags = newFlags;
        } else {
            // 自闭合行内标签不影响后续文本。
        }
    }

    void HandleEndTag(const HtmlTag& tag) {
        const std::wstring& name = tag.name;
        if (svgDepth > 0) {
            if (name == L"svg") {
                --svgDepth;
            }
            return;
        }
        if (!skipTag.empty()) {
            if (skipTag == L"head" && name == L"title" && capturingTitle) {
                capturingTitle = false;
                if (htmlTitle != nullptr && !Trim(titleBuffer).empty()) {
                    *htmlTitle = CollapseSpaces(titleBuffer);
                }
                titleBuffer.clear();
                return;
            }
            if (name == skipTag) {
                --skipDepth;
                if (skipDepth <= 0) {
                    skipTag.clear();
                    skipDepth = 0;
                }
            }
            return;
        }

        if (name == L"br") {
            return;
        }

        if (IsBlockTag(name)) {
            FlushBlock();
            const int hl = HeadingLevelOf(name);
            if (hl > 0 && headingLevel == hl) {
                headingLevel = 0;
            } else if (name == L"blockquote") {
                quoteDepth = std::max(0, quoteDepth - 1);
            } else if (name == L"ul" || name == L"ol") {
                listDepth = std::max(0, listDepth - 1);
            } else if (name == L"pre") {
                inPre = false;
            }
            return;
        }

        for (int i = static_cast<int>(inlineStack.size()) - 1; i >= 0; --i) {
            if (inlineStack[static_cast<size_t>(i)].first == name) {
                inlineFlags = (i > 0) ? inlineStack[static_cast<size_t>(i - 1)].second : 0;
                inlineStack.resize(static_cast<size_t>(i));
                break;
            }
        }
    }

    void Finish() {
        FlushBlock();
    }
};

}  // namespace

void ParseHtmlToBlocks(const std::wstring& html, Chapter& chapter, std::vector<HtmlAnchor>* anchors,
                       std::wstring* htmlTitle) {
    HtmlBuilder builder(chapter, anchors, htmlTitle);
    const size_t n = html.size();
    size_t pos = 0;

    while (pos < n) {
        const size_t lt = html.find(L'<', pos);
        if (lt == std::wstring::npos) {
            if (builder.capturingTitle) {
                builder.titleBuffer += DecodeEntities(html.substr(pos));
            } else if (builder.skipTag.empty()) {
                builder.AppendText(DecodeEntities(html.substr(pos)));
            }
            break;
        }
        if (lt > pos) {
            const std::wstring text = DecodeEntities(html.substr(pos, lt - pos));
            if (builder.capturingTitle) {
                builder.titleBuffer += text;
            } else if (builder.skipTag.empty()) {
                builder.AppendText(text);
            }
        }

        // 注释。
        if (html.compare(lt, 4, L"<!--") == 0) {
            const size_t end = html.find(L"-->", lt + 4);
            pos = (end == std::wstring::npos) ? n : end + 3;
            continue;
        }
        // CDATA。
        if (html.compare(lt, 9, L"<![CDATA[") == 0) {
            const size_t end = html.find(L"]]>", lt + 9);
            const std::wstring raw = html.substr(lt + 9, (end == std::wstring::npos ? n : end) - (lt + 9));
            if (builder.skipTag.empty()) {
                builder.AppendText(raw);
            }
            pos = (end == std::wstring::npos) ? n : end + 3;
            continue;
        }
        // DOCTYPE / 处理指令。
        if (lt + 1 < n && (html[lt + 1] == L'!' || html[lt + 1] == L'?')) {
            const size_t end = html.find(L'>', lt + 2);
            pos = (end == std::wstring::npos) ? n : end + 1;
            continue;
        }

        const size_t gt = FindTagEnd(html, lt + 1);
        if (gt == std::wstring::npos) {
            if (builder.skipTag.empty()) {
                builder.AppendText(L"<");
            }
            pos = lt + 1;
            continue;
        }
        const std::wstring inner = html.substr(lt + 1, gt - lt - 1);
        pos = gt + 1;

        HtmlTag tag;
        if (!ParseTagContent(inner, tag)) {
            continue;
        }
        if (tag.closing) {
            builder.HandleEndTag(tag);
        } else {
            builder.HandleStartTag(tag);
        }
    }
    builder.Finish();
}

}  // namespace bv