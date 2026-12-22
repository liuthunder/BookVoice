#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

#include "document.h"
#include "image_util.h"
#include "util.h"

namespace bv {

namespace {

struct InlineParser {
    std::vector<InlineRun> runs;

    void Emit(const std::wstring& text, uint8_t flags) {
        if (text.empty()) {
            return;
        }
        if (!runs.empty() && runs.back().flags == flags) {
            runs.back().text += text;
        } else {
            runs.push_back(InlineRun{text, flags});
        }
    }

    static bool IsEscapable(wchar_t c) {
        static const wchar_t* kPunct = L"\\`*_{}[]()#+-.!|>~<\"'";
        return wcschr(kPunct, c) != nullptr;
    }

    static size_t FindClosing(const std::wstring& s, size_t from, const std::wstring& delim) {
        size_t p = s.find(delim, from);
        while (p != std::wstring::npos) {
            if (p > from && !IsSpaceChar(s[p - 1])) {
                return p;
            }
            p = s.find(delim, p + 1);
        }
        return std::wstring::npos;
    }

    void Parse(const std::wstring& s, uint8_t flags) {
        std::wstring literal;
        auto flushLiteral = [&]() {
            if (!literal.empty()) {
                Emit(literal, flags);
                literal.clear();
            }
        };

        size_t i = 0;
        const size_t n = s.size();
        while (i < n) {
            const wchar_t c = s[i];

            if (c == L'\\' && i + 1 < n && IsEscapable(s[i + 1])) {
                literal.push_back(s[i + 1]);
                i += 2;
                continue;
            }

            if (c == L'`') {
                size_t ticks = 1;
                while (i + ticks < n && s[i + ticks] == L'`') {
                    ++ticks;
                }
                const std::wstring delim(ticks, L'`');
                const size_t close = s.find(delim, i + ticks);
                if (close != std::wstring::npos) {
                    flushLiteral();
                    std::wstring code = s.substr(i + ticks, close - (i + ticks));
                    for (auto& ch : code) {
                        if (ch == L'\n') {
                            ch = L' ';
                        }
                    }
                    // 按 CommonMark：首尾各有一个空格且内容非全空格时去掉。
                    if (code.size() >= 2 && code.front() == L' ' && code.back() == L' ' && Trim(code).size() > 0) {
                        code = code.substr(1, code.size() - 2);
                    }
                    Emit(code, static_cast<uint8_t>(flags | kInlineCode));
                    i = close + ticks;
                    continue;
                }
                literal.append(ticks, L'`');
                i += ticks;
                continue;
            }

            if (c == L'!' && i + 1 < n && s[i + 1] == L'[') {
                const size_t closeBracket = s.find(L']', i + 2);
                if (closeBracket != std::wstring::npos && closeBracket + 1 < n && s[closeBracket + 1] == L'(') {
                    const size_t closeParen = s.find(L')', closeBracket + 2);
                    if (closeParen != std::wstring::npos) {
                        const std::wstring alt = Trim(s.substr(i + 2, closeBracket - i - 2));
                        if (!alt.empty()) {
                            // 图片不显示，只保留替代文字提示。
                            literal += L"[图：" + alt + L"]";
                        }
                        i = closeParen + 1;
                        continue;
                    }
                }
            }

            if (c == L'[') {
                size_t depth = 1;
                size_t j = i + 1;
                while (j < n && depth > 0) {
                    if (s[j] == L'\\') {
                        j += 2;
                        continue;
                    }
                    if (s[j] == L'[') {
                        ++depth;
                    } else if (s[j] == L']') {
                        --depth;
                        if (depth == 0) {
                            break;
                        }
                    }
                    ++j;
                }
                if (j < n && j + 1 < n && s[j + 1] == L'(') {
                    size_t pdepth = 1;
                    size_t k = j + 2;
                    while (k < n && pdepth > 0) {
                        if (s[k] == L'(') {
                            ++pdepth;
                        } else if (s[k] == L')') {
                            --pdepth;
                            if (pdepth == 0) {
                                break;
                            }
                        }
                        ++k;
                    }
                    if (pdepth == 0) {
                        flushLiteral();
                        Parse(s.substr(i + 1, j - i - 1), static_cast<uint8_t>(flags | kInlineUnderline));
                        i = k + 1;
                        continue;
                    }
                }
            }

            if (c == L'*' || c == L'_') {
                size_t count = 1;
                while (i + count < n && s[i + count] == c) {
                    ++count;
                }
                const bool prevAlnum = i > 0 && IsAsciiAlnum(s[i - 1]);
                const bool nextSpace = (i + count >= n) || IsSpaceChar(s[i + count]);
                const bool underscoreBlocked = (c == L'_' && prevAlnum);
                if (!underscoreBlocked && !nextSpace && count >= 1 && count <= 3) {
                    const size_t use = std::min<size_t>(count, 2);
                    const std::wstring delim(use, c);
                    size_t close = std::wstring::npos;
                    size_t search = i + count;
                    while (true) {
                        close = FindClosing(s, search, delim);
                        if (close == std::wstring::npos) {
                            break;
                        }
                        if (c == L'_' && close + use < n && IsAsciiAlnum(s[close + use])) {
                            search = close + 1;
                            continue;
                        }
                        break;
                    }
                    if (close != std::wstring::npos) {
                        flushLiteral();
                        uint8_t inner = flags;
                        if (use == 2) {
                            inner |= kInlineBold;
                        } else {
                            inner |= kInlineItalic;
                        }
                        if (count == 3) {
                            inner |= kInlineBold | kInlineItalic;
                        }
                        // 简单处理：只取最外层两个字符作为强调标记。
                        Parse(s.substr(i + use, close - i - use), inner);
                        i = close + use;
                        continue;
                    }
                }
                literal.append(count, c);
                i += count;
                continue;
            }

            if (c == L'~' && i + 1 < n && s[i + 1] == L'~') {
                const size_t close = s.find(L"~~", i + 2);
                if (close != std::wstring::npos && close > i + 2) {
                    flushLiteral();
                    Parse(s.substr(i + 2, close - i - 2), flags);
                    i = close + 2;
                    continue;
                }
            }

            if (c == L'<') {
                const size_t close = s.find(L'>', i + 1);
                if (close != std::wstring::npos && close - i <= 200) {
                    const std::wstring inner = s.substr(i + 1, close - i - 1);
                    const std::wstring lower = ToLower(inner);
                    if (StartsWith(lower, L"http://") || StartsWith(lower, L"https://") || StartsWith(lower, L"mailto:")) {
                        flushLiteral();
                        Emit(inner, static_cast<uint8_t>(flags | kInlineUnderline));
                        i = close + 1;
                        continue;
                    }
                    if (lower == L"br" || lower == L"br/" || lower == L"br /") {
                        literal.push_back(L'\n');
                        i = close + 1;
                        continue;
                    }
                    // 其它内联 HTML 标签直接忽略。
                    if (!inner.empty() && (IsAsciiAlnum(inner[0]) || inner[0] == L'/' || inner[0] == L'!')) {
                        i = close + 1;
                        continue;
                    }
                }
            }

            if (c == L'&') {
                const size_t semi = s.find(L';', i + 1);
                if (semi != std::wstring::npos && semi - i <= 10) {
                    const std::wstring ent = s.substr(i, semi - i + 1);
                    const std::wstring decoded = DecodeEntities(ent);
                    if (decoded != ent) {
                        literal += decoded;
                        i = semi + 1;
                        continue;
                    }
                }
            }

            literal.push_back(c);
            ++i;
        }
        flushLiteral();
    }
};

std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find(L'\n', pos);
        if (nl == std::wstring::npos) {
            lines.push_back(text.substr(pos));
            break;
        }
        lines.push_back(text.substr(pos, nl - pos));
        pos = nl + 1;
    }
    return lines;
}

void PushTextSegment(std::vector<Block>& blocks, BlockStyle style, const std::wstring& text, int level) {
    if (Trim(text).empty()) {
        return;
    }
    Chapter tmp;
    InlineParser parser;
    parser.Parse(text, 0);
    AddRunsBlock(tmp, style, std::move(parser.runs), level);
    if (!tmp.blocks.empty()) {
        blocks.push_back(std::move(tmp.blocks[0]));
    }
}

// 识别 Markdown 图片语法 ![alt](dest "title")；成功时返回 dest（已去掉尖括号与 title）。
bool TryParseImageSyntax(const std::wstring& s, size_t i, size_t& endPos, std::wstring& alt, std::wstring& dest) {
    const size_t n = s.size();
    if (i + 1 >= n || s[i] != L'!' || s[i + 1] != L'[') {
        return false;
    }
    size_t j = i + 2;
    int depth = 1;
    while (j < n) {
        if (s[j] == L'\\' && j + 1 < n) {
            j += 2;
            continue;
        }
        if (s[j] == L'[') {
            ++depth;
        } else if (s[j] == L']') {
            --depth;
            if (depth == 0) {
                break;
            }
        }
        ++j;
    }
    if (j >= n || j + 1 >= n || s[j + 1] != L'(') {
        return false;
    }
    size_t k = j + 2;
    int pDepth = 1;
    while (k < n) {
        if (s[k] == L'\\' && k + 1 < n) {
            k += 2;
            continue;
        }
        if (s[k] == L'(') {
            ++pDepth;
        } else if (s[k] == L')') {
            --pDepth;
            if (pDepth == 0) {
                break;
            }
        }
        ++k;
    }
    if (k >= n) {
        return false;
    }
    alt = Trim(s.substr(i + 2, j - i - 2));
    const std::wstring inner = Trim(s.substr(j + 2, k - j - 2));
    dest.clear();
    if (!inner.empty() && inner[0] == L'<') {
        const size_t gt = inner.find(L'>');
        if (gt != std::wstring::npos) {
            dest = Trim(inner.substr(1, gt - 1));
        }
    }
    if (dest.empty()) {
        size_t sp = 0;
        while (sp < inner.size() && !IsSpaceChar(inner[sp])) {
            ++sp;
        }
        dest = inner.substr(0, sp);
    }
    if (dest.empty()) {
        return false;
    }
    endPos = k + 1;
    return true;
}

// 解析行内内容：文本段按原规则生成文本块，`![alt](dest)` 生成独立的图片块（跳过代码段与转义）。
void PushInlineBlock(std::vector<Block>& blocks, BlockStyle style, const std::wstring& text, int level = 0,
                     bool inlineParse = true) {
    if (!inlineParse) {
        PushTextSegment(blocks, style, text, level);
        return;
    }
    if (Trim(text).empty()) {
        return;
    }
    const size_t n = text.size();
    size_t segStart = 0;
    size_t i = 0;
    auto flushText = [&](size_t end) {
        if (end > segStart) {
            PushTextSegment(blocks, style, text.substr(segStart, end - segStart), level);
        }
    };
    while (i < n) {
        const wchar_t c = text[i];
        if (c == L'\\' && i + 1 < n) {
            i += 2;
            continue;
        }
        if (c == L'`') {
            size_t ticks = 1;
            while (i + ticks < n && text[i + ticks] == L'`') {
                ++ticks;
            }
            const std::wstring delim(ticks, L'`');
            const size_t close = text.find(delim, i + ticks);
            i = (close == std::wstring::npos) ? (i + ticks) : (close + ticks);
            continue;
        }
        if (c == L'!') {
            size_t endPos = 0;
            std::wstring alt;
            std::wstring dest;
            if (TryParseImageSyntax(text, i, endPos, alt, dest)) {
                flushText(i);
                Chapter tmp;
                AddImageBlock(tmp, dest, alt);
                blocks.push_back(std::move(tmp.blocks[0]));
                segStart = endPos;
                i = endPos;
                continue;
            }
        }
        ++i;
    }
    flushText(n);
}

bool IsFenceStart(const std::wstring& trimmed, wchar_t& fenceChar, int& fenceLen) {
    if (trimmed.size() < 3) {
        return false;
    }
    const wchar_t c = trimmed[0];
    if (c != L'`' && c != L'~') {
        return false;
    }
    int n = 0;
    while (n < static_cast<int>(trimmed.size()) && trimmed[n] == c) {
        ++n;
    }
    if (n < 3) {
        return false;
    }
    if (c == L'`' && trimmed.find(L'`', n) != std::wstring::npos) {
        return false;  // 行内代码，不是围栏
    }
    fenceChar = c;
    fenceLen = n;
    return true;
}

bool IsFenceEnd(const std::wstring& trimmed, wchar_t fenceChar, int fenceLen) {
    if (trimmed.empty() || trimmed[0] != fenceChar) {
        return false;
    }
    int n = 0;
    while (n < static_cast<int>(trimmed.size()) && trimmed[n] == fenceChar) {
        ++n;
    }
    return n >= fenceLen && Trim(trimmed.substr(n)).empty();
}

bool IsHorizontalRule(const std::wstring& trimmed) {
    if (trimmed.size() < 3) {
        return false;
    }
    wchar_t marker = 0;
    int count = 0;
    for (wchar_t c : trimmed) {
        if (c == L' ' || c == L'\t') {
            continue;
        }
        if (c == L'-' || c == L'*' || c == L'_') {
            if (marker == 0) {
                marker = c;
            } else if (marker != c) {
                return false;
            }
            ++count;
        } else {
            return false;
        }
    }
    return count >= 3;
}

int MatchAtxHeading(const std::wstring& trimmed, std::wstring& content) {
    int level = 0;
    while (level < static_cast<int>(trimmed.size()) && trimmed[level] == L'#') {
        ++level;
    }
    if (level < 1 || level > 6) {
        return 0;
    }
    if (level < static_cast<int>(trimmed.size()) && trimmed[level] != L' ' && trimmed[level] != L'\t') {
        return 0;
    }
    std::wstring text = Trim(trimmed.substr(level));
    // 去掉结尾的 # 串。
    while (!text.empty() && text.back() == L'#') {
        text.pop_back();
    }
    content = Trim(text);
    return content.empty() ? 0 : level;
}

bool IsSetextUnderline(const std::wstring& trimmed, int& level) {
    if (trimmed.size() < 2) {
        return false;
    }
    const wchar_t c = trimmed[0];
    if (c != L'=' && c != L'-') {
        return false;
    }
    for (wchar_t ch : trimmed) {
        if (ch != c) {
            return false;
        }
    }
    level = (c == L'=') ? 1 : 2;
    return true;
}

bool MatchListItem(const std::wstring& line, int& indent, std::wstring& marker, std::wstring& content) {
    indent = 0;
    size_t i = 0;
    while (i < line.size() && (line[i] == L' ' || line[i] == L'\t')) {
        indent += (line[i] == L'\t') ? 4 : 1;
        ++i;
    }
    if (i >= line.size()) {
        return false;
    }
    const wchar_t c = line[i];
    if (c == L'-' || c == L'*' || c == L'+') {
        if (i + 1 < line.size() && (line[i + 1] == L' ' || line[i + 1] == L'\t')) {
            marker = std::wstring(1, c);
            content = Trim(line.substr(i + 2));
            return true;
        }
        return false;
    }
    if (c >= L'0' && c <= L'9') {
        size_t j = i;
        while (j < line.size() && line[j] >= L'0' && line[j] <= L'9') {
            ++j;
        }
        if (j < line.size() && (line[j] == L'.' || line[j] == L')') && j + 1 < line.size() &&
            (line[j + 1] == L' ' || line[j + 1] == L'\t')) {
            marker = line.substr(i, j - i + 1);
            content = Trim(line.substr(j + 2));
            return true;
        }
    }
    return false;
}

std::vector<std::wstring> SplitTableCells(const std::wstring& line) {
    std::wstring t = Trim(line);
    if (!t.empty() && t.front() == L'|') {
        t.erase(0, 1);
    }
    if (!t.empty() && t.back() == L'|') {
        t.pop_back();
    }
    std::vector<std::wstring> cells;
    size_t start = 0;
    for (size_t i = 0; i <= t.size(); ++i) {
        if (i == t.size() || t[i] == L'|') {
            cells.push_back(Trim(t.substr(start, i - start)));
            start = i + 1;
        }
    }
    return cells;
}

bool IsTableSeparator(const std::wstring& line) {
    if (line.find(L'|') == std::wstring::npos && line.find(L'-') == std::wstring::npos) {
        return false;
    }
    const auto cells = SplitTableCells(line);
    if (cells.empty()) {
        return false;
    }
    for (const auto& cell : cells) {
        if (cell.size() < 3) {
            return false;
        }
        size_t i = 0;
        if (cell[i] == L':') {
            ++i;
        }
        size_t dashes = 0;
        while (i < cell.size() && cell[i] == L'-') {
            ++i;
            ++dashes;
        }
        if (i < cell.size() && cell[i] == L':') {
            ++i;
        }
        if (i != cell.size() || dashes < 3) {
            return false;
        }
    }
    return true;
}

int DisplayWidth(const std::wstring& s) {
    int w = 0;
    for (wchar_t c : s) {
        w += IsCjk(c) ? 2 : 1;
    }
    return w;
}

std::wstring PadToWidth(const std::wstring& s, int width) {
    const int w = DisplayWidth(s);
    if (w >= width) {
        return s;
    }
    return s + std::wstring(static_cast<size_t>(width - w), L' ');
}

std::wstring BuildTableCodeBlock(const std::vector<std::vector<std::wstring>>& rows) {
    size_t cols = 0;
    for (const auto& r : rows) {
        cols = std::max(cols, r.size());
    }
    std::vector<int> widths(cols, 0);
    for (const auto& r : rows) {
        for (size_t c = 0; c < r.size(); ++c) {
            widths[c] = std::max(widths[c], DisplayWidth(r[c]));
        }
    }
    std::wstring out;
    for (size_t ri = 0; ri < rows.size(); ++ri) {
        if (ri > 0) {
            out.push_back(L'\n');
        }
        for (size_t c = 0; c < cols; ++c) {
            if (c > 0) {
                out += L" │ ";
            }
            out += PadToWidth(c < rows[ri].size() ? rows[ri][c] : L"", widths[c]);
        }
        if (ri == 0) {
            out.push_back(L'\n');
            for (size_t c = 0; c < cols; ++c) {
                if (c > 0) {
                    out += L"─┼─";
                }
                for (int k = 0; k < widths[c]; ++k) {
                    out += L"─";
                }
            }
        }
    }
    return out;
}

bool StartsBlockConstruct(const std::wstring& line) {
    const std::wstring t = Trim(line);
    if (t.empty()) {
        return true;
    }
    wchar_t fc = 0;
    int fl = 0;
    if (IsFenceStart(t, fc, fl)) {
        return true;
    }
    std::wstring dummy;
    if (MatchAtxHeading(t, dummy) > 0) {
        return true;
    }
    if (IsHorizontalRule(t)) {
        return true;
    }
    if (!t.empty() && t[0] == L'>') {
        return true;
    }
    int indent = 0;
    if (MatchListItem(line, indent, dummy, dummy)) {
        return true;
    }
    return false;
}

}  // namespace

void ParseMarkdownIntoBlocks(const std::wstring& rawText, std::vector<Block>& blocks) {
    blocks.clear();
    // 统一换行。
    std::wstring text;
    text.reserve(rawText.size());
    for (size_t i = 0; i < rawText.size(); ++i) {
        if (rawText[i] == L'\r') {
            if (i + 1 < rawText.size() && rawText[i + 1] == L'\n') {
                ++i;
            }
            text.push_back(L'\n');
        } else {
            text.push_back(rawText[i]);
        }
    }
    const std::vector<std::wstring> lines = SplitLines(text);
    const int lineCount = static_cast<int>(lines.size());

    int i = 0;
    while (i < lineCount) {
        const std::wstring& line = lines[i];
        const std::wstring trimmed = Trim(line);
        if (trimmed.empty()) {
            ++i;
            continue;
        }

        // 1. 围栏代码块。
        wchar_t fenceChar = 0;
        int fenceLen = 0;
        if (IsFenceStart(trimmed, fenceChar, fenceLen)) {
            std::wstring code;
            ++i;
            while (i < lineCount) {
                const std::wstring t = Trim(lines[i]);
                if (IsFenceEnd(t, fenceChar, fenceLen)) {
                    ++i;
                    break;
                }
                if (!code.empty()) {
                    code.push_back(L'\n');
                }
                code += lines[i];
                ++i;
            }
            PushInlineBlock(blocks, BlockStyle::Code, code, 0, false);
            continue;
        }

        // 2. ATX 标题。
        std::wstring headingText;
        const int headingLevel = MatchAtxHeading(trimmed, headingText);
        if (headingLevel > 0) {
            BlockStyle style = BlockStyle::H4;
            if (headingLevel == 1) {
                style = BlockStyle::H1;
            } else if (headingLevel == 2) {
                style = BlockStyle::H2;
            } else if (headingLevel == 3) {
                style = BlockStyle::H3;
            }
            PushInlineBlock(blocks, style, headingText);
            ++i;
            continue;
        }

        // 3. 分隔线（注意：单行 --- 在段落之后是 Setext 标题，由下面的判断先处理）。
        // 4. Setext 标题：当前行是标题文字，下一行是 === 或 ---。
        if (i + 1 < lineCount) {
            int setextLevel = 0;
            const std::wstring nextTrim = Trim(lines[i + 1]);
            if (IsSetextUnderline(nextTrim, setextLevel) && !StartsBlockConstruct(line)) {
                PushInlineBlock(blocks, setextLevel == 1 ? BlockStyle::H1 : BlockStyle::H2, trimmed);
                i += 2;
                continue;
            }
        }

        if (IsHorizontalRule(trimmed)) {
            Block rule;
            rule.style = BlockStyle::Rule;
            blocks.push_back(std::move(rule));
            ++i;
            continue;
        }

        // 5. 引用块。
        if (trimmed[0] == L'>') {
            std::vector<std::wstring> quoteParas;
            std::wstring current;
            auto flushQuote = [&]() {
                if (!Trim(current).empty()) {
                    quoteParas.push_back(Trim(current));
                }
                current.clear();
            };
            while (i < lineCount) {
                std::wstring t = Trim(lines[i]);
                if (t.empty()) {
                    break;
                }
                if (t[0] != L'>') {
                    // 懒延续：只要不是新块，就并入当前引用段落。
                    if (!StartsBlockConstruct(lines[i]) && !current.empty()) {
                        AppendJoined(current, t);
                        ++i;
                        continue;
                    }
                    break;
                }
                t.erase(0, 1);
                if (!t.empty() && t[0] == L' ') {
                    t.erase(0, 1);
                }
                t = Trim(t);
                if (t.empty()) {
                    flushQuote();
                } else {
                    AppendJoined(current, t);
                }
                ++i;
            }
            flushQuote();
            for (const auto& qp : quoteParas) {
                PushInlineBlock(blocks, BlockStyle::Quote, qp);
            }
            continue;
        }

        // 6. 表格。
        if (trimmed.find(L'|') != std::wstring::npos && i + 1 < lineCount && IsTableSeparator(Trim(lines[i + 1]))) {
            std::vector<std::vector<std::wstring>> rows;
            rows.push_back(SplitTableCells(lines[i]));
            i += 2;
            while (i < lineCount) {
                const std::wstring t = Trim(lines[i]);
                if (t.empty() || t.find(L'|') == std::wstring::npos) {
                    break;
                }
                rows.push_back(SplitTableCells(lines[i]));
                ++i;
            }
            PushInlineBlock(blocks, BlockStyle::Code, BuildTableCodeBlock(rows), 0, false);
            continue;
        }

        // 7. 列表。
        int listIndent = 0;
        std::wstring listMarker;
        std::wstring listContent;
        if (MatchListItem(line, listIndent, listMarker, listContent)) {
            std::wstring itemText = listContent;
            int level = std::min(listIndent / 2, 3);
            // 吃掉后续缩进延续行。
            ++i;
            while (i < lineCount) {
                const std::wstring& nextLine = lines[i];
                const std::wstring nextTrim = Trim(nextLine);
                if (nextTrim.empty()) {
                    break;
                }
                int nextIndent = 0;
                std::wstring nm, nc;
                if (MatchListItem(nextLine, nextIndent, nm, nc)) {
                    break;
                }
                if (StartsBlockConstruct(nextLine)) {
                    break;
                }
                // 计算前导空格数。
                int lead = 0;
                for (wchar_t ch : nextLine) {
                    if (ch == L' ') {
                        ++lead;
                    } else if (ch == L'\t') {
                        lead += 4;
                    } else {
                        break;
                    }
                }
                if (lead >= listIndent + 2) {
                    AppendJoined(itemText, nextTrim);
                    ++i;
                } else {
                    break;
                }
            }
            if (StartsWith(itemText, L"[ ] ")) {
                itemText = L"☐ " + itemText.substr(4);
            } else if (StartsWith(itemText, L"[x] ") || StartsWith(itemText, L"[X] ")) {
                itemText = L"☑ " + itemText.substr(4);
            }
            std::wstring prefix;
            if (listMarker == L"-" || listMarker == L"*" || listMarker == L"+") {
                prefix = L"• ";
            } else {
                prefix = listMarker + L" ";
            }
            PushInlineBlock(blocks, BlockStyle::ListItem, prefix + itemText, level);
            continue;
        }

        // 8. 普通段落：合并连续的普通行。
        std::wstring para = trimmed;
        ++i;
        while (i < lineCount) {
            const std::wstring& nextLine = lines[i];
            const std::wstring nextTrim = Trim(nextLine);
            if (nextTrim.empty()) {
                break;
            }
            if (StartsBlockConstruct(nextLine)) {
                break;
            }
            // 下一行是 Setext 下划线时停止，让外层把它当作新标题处理。
            int sl = 0;
            if (IsSetextUnderline(nextTrim, sl)) {
                break;
            }
            if (nextTrim.find(L'|') != std::wstring::npos && i + 1 < lineCount && IsTableSeparator(Trim(lines[i + 1]))) {
                break;
            }
            AppendJoined(para, nextTrim);
            ++i;
        }
        PushInlineBlock(blocks, BlockStyle::Body, para);
    }
}

}  // namespace bv