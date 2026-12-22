#include "document.h"

#include <algorithm>
#include <cwctype>

#include "image_util.h"
#include "util.h"

namespace bv {

namespace {

std::wstring NormalizeNewlines(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == L'\r') {
            if (i + 1 < s.size() && s[i + 1] == L'\n') {
                ++i;
            }
            out.push_back(L'\n');
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

// 清理普通文本块：折叠空白、修剪首尾。
std::wstring CleanPlainText(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    bool prevSpace = true;
    for (wchar_t c : text) {
        if (c == L'\r' || c == L'\t' || c == L' ' || c == 0x3000 || c == 0x00A0) {
            if (!prevSpace) {
                out.push_back(L' ');
                prevSpace = true;
            }
        } else {
            out.push_back(c);
            prevSpace = (c == L'\n');
        }
    }
    return Trim(out);
}

std::wstring CleanCodeText(const std::wstring& text) {
    std::wstring out = NormalizeNewlines(text);
    // 去掉末尾多余空行，保留行内缩进。
    while (!out.empty() && (out.back() == L'\n' || out.back() == L' ' || out.back() == L'\t')) {
        out.pop_back();
    }
    size_t start = 0;
    while (start < out.size() && (out[start] == L'\n')) {
        ++start;
    }
    return out.substr(start);
}

bool IsChapterHeadingLine(const std::wstring& trimmed, std::wstring& title) {
    if (trimmed.empty() || trimmed.size() > 40) {
        return false;
    }
    static const wchar_t* kUnits = L"章节回卷部篇集";
    if (trimmed[0] == L'第') {
        size_t i = 1;
        while (i < trimmed.size() && (wcschr(L"0123456789零一二两三四五六七八九十百千万〇", trimmed[i]) != nullptr)) {
            ++i;
        }
        if (i > 1 && i < trimmed.size() && wcschr(kUnits, trimmed[i]) != nullptr) {
            const size_t after = i + 1;
            if (after == trimmed.size()) {
                title = trimmed;
                return true;
            }
            const wchar_t c = trimmed[after];
            if (IsSpaceChar(c) || c == L'：' || c == L':' || c == L'、' || c == L'·' || c == L'-' || c == L'—') {
                title = trimmed;
                return true;
            }
            // “第一章标题”这种不加空格的写法：整行很短、剩余部分不含任何标点，
// 以免把“第一章的正文。他说……”这类正文误判成章节标题。
            const std::wstring rest = trimmed.substr(after);
            bool restClean = rest.size() <= 14;
            for (wchar_t rc : rest) {
                if (IsSentenceEnd(rc) || rc == L',' || rc == L'.' || rc == L'，' || rc == L'、' || rc == L'：' ||
                    rc == L':' || rc == L'；' || rc == L'“' || rc == L'”' || rc == L'「' || rc == L'」' ||
                    rc == L'『' || rc == L'』') {
                    restClean = false;
                    break;
                }
            }
            if (restClean) {
                title = trimmed;
                return true;
            }
        }
        return false;
    }
    const std::wstring lower = ToLower(trimmed);
    if (StartsWith(lower, L"chapter ") || StartsWith(lower, L"chapter\t")) {
        title = trimmed;
        return true;
    }
    if (StartsWith(lower, L"part ") && trimmed.size() <= 30) {
        title = trimmed;
        return true;
    }
    static const wchar_t* kSpecial[] = {L"序章", L"序言", L"楔子", L"前言", L"引子", L"后记", L"尾声", L"附录"};
    for (const wchar_t* sp : kSpecial) {
        if (trimmed == sp || StartsWith(trimmed, std::wstring(sp) + L" ") || StartsWith(trimmed, std::wstring(sp) + L"：") ||
            StartsWith(trimmed, std::wstring(sp) + L":")) {
            title = trimmed;
            return true;
        }
    }
    return false;
}

std::wstring PercentDecodeWide(const std::wstring& s) {
    const std::string in = WideToUtf8(s);
    std::string out;
    out.reserve(in.size());
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            const int hi = hex(in[i + 1]);
            const int lo = hex(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return Utf8ToWide(out);
}

bool IsAbsoluteOrUrlishPath(const std::wstring& p) {
    if (p.size() >= 2 && ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':') {
        return true;
    }
    return (!p.empty() && (p[0] == L'\\' || p[0] == L'/'));
}

// 解析 Markdown 中的图片块：相对路径相对 md 文件所在目录，读取本地图片字节并获取尺寸。
void ResolveMarkdownImages(Document& doc) {
    const std::wstring docDir = DirectoryOf(doc.path);
    for (auto& ch : doc.chapters) {
        for (auto& block : ch.blocks) {
            if (block.style != BlockStyle::Image) {
                continue;
            }
            std::wstring raw = Trim(block.imageSrc);
            const std::wstring lower = ToLower(raw);
            if (raw.empty()) {
                block.imageKey = L"missing:empty";
                continue;
            }
            if (StartsWith(lower, L"http://") || StartsWith(lower, L"https://") || StartsWith(lower, L"data:")) {
                block.imageKey = L"remote:" + raw;
                continue;
            }
            std::wstring path = raw;
            if (StartsWith(lower, L"file://")) {
                path = raw.substr(7);
                if (path.size() >= 3 && path[0] == L'/' && path[2] == L':') {
                    path.erase(0, 1);
                }
            }
            const size_t hash = path.find_first_of(L"#?");
            if (hash != std::wstring::npos) {
                path = path.substr(0, hash);
            }
            path = Trim(PercentDecodeWide(path));
            for (auto& c : path) {
                if (c == L'/') {
                    c = L'\\';
                }
            }
            if (!IsAbsoluteOrUrlishPath(path) && !docDir.empty()) {
                if (!path.empty() && path[0] == L'\\') {
                    path.erase(0, 1);
                }
                path = docDir + L"\\" + path;
            }
            block.imageSrc = path;
            if (FileExists(path)) {
                WIN32_FILE_ATTRIBUTE_DATA attr{};
                bool sizeOk = true;
                if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr)) {
                    const uint64_t size = (static_cast<uint64_t>(attr.nFileSizeHigh) << 32) | attr.nFileSizeLow;
                    sizeOk = size <= kMaxImageBytes;
                }
                std::vector<uint8_t> bytes;
                if (sizeOk && ReadFileBytes(path, bytes) && SetImageBlockBytes(block, std::move(bytes))) {
                    block.imageKey = L"file:" + ToLower(path);
                    continue;
                }
            }
            block.imageKey = L"missing:" + path;
        }
    }
}

}  // namespace

void AddTextBlock(Chapter& chapter, BlockStyle style, std::wstring text, int level) {
    const std::wstring plain = (style == BlockStyle::Code) ? CleanCodeText(text) : CleanPlainText(text);
    if (plain.empty()) {
        return;
    }
    Block block;
    block.style = style;
    block.plain = plain;
    block.level = level;
    block.runs.push_back(InlineRun{plain, 0});
    chapter.blocks.push_back(std::move(block));
}

void AddRunsBlock(Chapter& chapter, BlockStyle style, std::vector<InlineRun> runs, int level) {
    std::vector<InlineRun> cleaned;
    for (auto& run : runs) {
        if (run.text.empty()) {
            continue;
        }
        if (!cleaned.empty() && cleaned.back().flags == run.flags) {
            cleaned.back().text += run.text;
        } else {
            cleaned.push_back(std::move(run));
        }
    }
    if (style != BlockStyle::Code) {
        // 去掉整体首尾空白。
        while (!cleaned.empty()) {
            cleaned.front().text = TrimLeft(cleaned.front().text);
            if (!cleaned.front().text.empty()) {
                break;
            }
            cleaned.erase(cleaned.begin());
        }
        while (!cleaned.empty()) {
            cleaned.back().text = TrimRight(cleaned.back().text);
            if (!cleaned.back().text.empty()) {
                break;
            }
            cleaned.pop_back();
        }
    }
    std::wstring plain;
    for (const auto& run : cleaned) {
        plain += run.text;
    }
    if (plain.empty()) {
        return;
    }
    Block block;
    block.style = style;
    block.runs = std::move(cleaned);
    block.plain = std::move(plain);
    block.level = level;
    chapter.blocks.push_back(std::move(block));
}

Block& AddImageBlock(Chapter& chapter, std::wstring src, std::wstring alt) {
    Block block;
    block.style = BlockStyle::Image;
    block.imageSrc = std::move(src);
    block.imageAlt = std::move(alt);
    chapter.blocks.push_back(std::move(block));
    return chapter.blocks.back();
}

bool SetImageBlockBytes(Block& block, std::vector<uint8_t> bytes) {
    block.imageBytes.clear();
    block.imageWidth = 0;
    block.imageHeight = 0;
    if (bytes.empty() || bytes.size() > kMaxImageBytes) {
        return false;
    }
    int w = 0;
    int h = 0;
    if (!DecodeImageSize(bytes, w, h)) {
        return false;
    }
    block.imageBytes = std::move(bytes);
    block.imageWidth = w;
    block.imageHeight = h;
    return true;
}

void FinalizeDocument(Document& doc, bool rebuildToc) {
    int cursor = 0;
    for (size_t ci = 0; ci < doc.chapters.size(); ++ci) {
        Chapter& ch = doc.chapters[ci];
        if (ch.title.empty()) {
            ch.title = L"第 " + std::to_wstring(ci + 1) + L" 部分";
        }
        ch.docStart = cursor;
        for (Block& block : ch.blocks) {
            block.docStart = cursor;
            cursor += static_cast<int>(block.plain.size()) + 1;
        }
        // 去掉空章节（没有任何块且不是唯一章节时；PDF 渐进加载的占位章节保留）。
        if (!ch.placeholder && ch.blocks.empty() && doc.chapters.size() > 1) {
            doc.chapters.erase(doc.chapters.begin() + static_cast<long long>(ci));
            --ci;
        }
    }
    doc.totalChars = std::max(cursor, 1);

    if (rebuildToc || doc.toc.empty()) {
        doc.toc.clear();
        for (size_t ci = 0; ci < doc.chapters.size(); ++ci) {
            TocEntry e;
            e.title = doc.chapters[ci].title;
            e.chapter = static_cast<int>(ci);
            e.block = 0;
            e.level = 0;
            doc.toc.push_back(std::move(e));
        }
    } else {
        for (auto& e : doc.toc) {
            if (e.chapter < 0 || e.chapter >= static_cast<int>(doc.chapters.size())) {
                e.chapter = 0;
            }
            const int blockCount = static_cast<int>(doc.chapters[e.chapter].blocks.size());
            if (e.block < 0 || e.block >= blockCount) {
                e.block = 0;
            }
        }
    }
}

void RecountDocumentChars(Document& doc) {
    int cursor = 0;
    for (Chapter& ch : doc.chapters) {
        ch.docStart = cursor;
        if (ch.placeholder) {
            continue;
        }
        for (Block& block : ch.blocks) {
            block.docStart = cursor;
            cursor += static_cast<int>(block.plain.size()) + 1;
        }
    }
    doc.totalChars = std::max(cursor, 1);
}

void SplitOversizedChapters(Document& doc, int softLimit, int hardLimit) {
    std::vector<Chapter> result;
    for (auto& ch : doc.chapters) {
        int total = 0;
        for (const auto& b : ch.blocks) {
            total += static_cast<int>(b.plain.size());
        }
        if (total <= hardLimit || ch.blocks.size() < 2) {
            result.push_back(std::move(ch));
            continue;
        }
        const std::wstring baseTitle = ch.title;
        Chapter cur;
        cur.title = baseTitle;
        int curChars = 0;
        int partIndex = 1;
        for (auto& b : ch.blocks) {
            cur.blocks.push_back(std::move(b));
            curChars += static_cast<int>(cur.blocks.back().plain.size());
            if (curChars >= softLimit) {
                result.push_back(std::move(cur));
                cur = Chapter{};
                ++partIndex;
                cur.title = baseTitle + L"（续 " + std::to_wstring(partIndex) + L"）";
                curChars = 0;
            }
        }
        if (!cur.blocks.empty()) {
            result.push_back(std::move(cur));
        }
    }
    doc.chapters = std::move(result);
}

bool ParseTxtBytes(const std::vector<uint8_t>& bytes, Document& doc, std::wstring& error) {
    (void)error;
    doc.chapters.clear();
    doc.toc.clear();
    doc.format = L"TXT";

    const std::wstring text = NormalizeNewlines(DecodeTextBytes(bytes));

    // 按行切分。
    std::vector<std::wstring> lines;
    lines.reserve(1024);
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

    Chapter current;
    bool hasContent = false;
    std::wstring para;
    bool prevBlank = true;
    bool prevEndedSentence = false;
    bool prevWasHyphen = false;

    auto flushPara = [&]() {
        if (!para.empty()) {
            AddTextBlock(current, BlockStyle::Body, para);
            hasContent = true;
            para.clear();
        }
        prevEndedSentence = false;
        prevWasHyphen = false;
    };

    auto pushChapter = [&]() {
        if (!current.title.empty() || !current.blocks.empty()) {
            doc.chapters.push_back(std::move(current));
            current = Chapter{};
        }
    };

    for (const std::wstring& rawLine : lines) {
        const std::wstring trimmed = Trim(rawLine);
        if (trimmed.empty()) {
            flushPara();
            prevBlank = true;
            continue;
        }

        std::wstring headingTitle;
        if (IsChapterHeadingLine(trimmed, headingTitle)) {
            flushPara();
            if (!current.blocks.empty() || !current.title.empty()) {
                doc.chapters.push_back(std::move(current));
                current = Chapter{};
            }
            current.title = headingTitle;
            prevBlank = true;
            hasContent = true;
            continue;
        }

        const bool indented = !rawLine.empty() && (rawLine[0] == L'\u3000' || rawLine[0] == L'\t' ||
                                                    (rawLine.size() >= 2 && rawLine[0] == L' ' && rawLine[1] == L' '));
        const bool startNew = para.empty() || prevBlank || indented || prevEndedSentence;
        if (startNew) {
            flushPara();
            para = trimmed;
            if (para.size() > 1 && para[0] == L'\u3000') {
                para = TrimLeft(para);
            }
        } else {
            // 英文断词连字符处理。
            const bool joinHyphen = prevWasHyphen && para.size() >= 2 && !trimmed.empty() &&
                                    trimmed[0] >= L'a' && trimmed[0] <= L'z' && IsAsciiAlnum(para[para.size() - 2]);
            if (joinHyphen) {
                para.pop_back();
                para += trimmed;
            } else {
                AppendJoined(para, trimmed);
            }
        }

        const wchar_t last = trimmed.back();
        prevEndedSentence = IsSentenceEnd(last) || last == L'”' || last == L'』' || last == L'」' || last == L'"' ||
                            last == L'）' || last == L')' || last == L'：' || last == L':';
        prevWasHyphen = (last == L'-');
        prevBlank = false;
    }
    flushPara();
    pushChapter();

    if (doc.chapters.empty()) {
        doc.chapters.push_back(Chapter{});
    }
    if (doc.chapters.size() == 1 && doc.chapters[0].title.empty()) {
        doc.chapters[0].title = L"正文";
    }
    for (auto& ch : doc.chapters) {
        if (ch.title.empty()) {
            ch.title = L"开头";
        }
    }
    doc.toc.clear();
    SplitOversizedChapters(doc);
    FinalizeDocument(doc, true);
    return true;
}

bool ParseTxtFile(const std::wstring& path, Document& doc, std::wstring& error) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes, &error)) {
        return false;
    }
    doc.path = path;
    doc.title = StemOf(path);
    return ParseTxtBytes(bytes, doc, error);
}

bool ParseMarkdownFile(const std::wstring& path, Document& doc, std::wstring& error) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes, &error)) {
        return false;
    }
    doc.path = path;
    doc.title = StemOf(path);
    return ParseMarkdownText(DecodeTextBytes(bytes), doc, error);
}

bool ParseMarkdownText(const std::wstring& text, Document& doc, std::wstring& error) {
    (void)error;
    doc.chapters.clear();
    doc.toc.clear();
    doc.format = L"Markdown";

    std::vector<Block> blocks;
    ParseMarkdownIntoBlocks(text, blocks);

    // 优先按 H1 分章；没有 H1 时按 H2 分章；都没有则整篇一章。
    int splitLevel = 0;
    for (const auto& b : blocks) {
        if (b.style == BlockStyle::H1) {
            splitLevel = 1;
            break;
        }
        if (b.style == BlockStyle::H2) {
            splitLevel = 2;
        }
    }
    BlockStyle splitStyle = splitLevel == 1 ? BlockStyle::H1 : BlockStyle::H2;

    Chapter preamble;
    if (splitLevel != 0) {
        for (auto& b : blocks) {
            if (b.style == splitStyle) {
                Chapter ch;
                ch.title = b.plain;
                ch.blocks.push_back(std::move(b));
                doc.chapters.push_back(std::move(ch));
            } else if (doc.chapters.empty()) {
                preamble.blocks.push_back(std::move(b));
            } else {
                doc.chapters.back().blocks.push_back(std::move(b));
            }
        }
        if (!preamble.blocks.empty()) {
            preamble.title = L"开头";
            doc.chapters.insert(doc.chapters.begin(), std::move(preamble));
        }
    } else {
        Chapter ch;
        ch.title = L"正文";
        ch.blocks = std::move(blocks);
        doc.chapters.push_back(std::move(ch));
    }
    if (doc.chapters.empty()) {
        doc.chapters.push_back(Chapter{L"正文", {}, 0});
    }
    ResolveMarkdownImages(doc);
    SplitOversizedChapters(doc);
    FinalizeDocument(doc, true);
    return true;
}

bool LoadDocumentFile(const std::wstring& path, Document& doc, std::wstring& error) {
    error.clear();
    if (!FileExists(path)) {
        error = L"文件不存在：" + path;
        return false;
    }
    const std::wstring ext = ExtensionOfLower(path);
    Document result;
    result.path = path;
    result.title = StemOf(path);
    bool ok = false;
    if (ext == L".pdf") {
        ok = ParsePdfFile(path, result, error);
    } else if (ext == L".epub") {
        ok = ParseEpubFile(path, result, error);
    } else if (ext == L".md" || ext == L".markdown") {
        ok = ParseMarkdownFile(path, result, error);
    } else if (ext == L".txt" || ext == L".text") {
        ok = ParseTxtFile(path, result, error);
    } else {
        error = L"不支持的文件类型：" + (ext.empty() ? std::wstring(L"（无扩展名）") : ext) +
                L"\n支持 PDF、EPUB、TXT、Markdown（.md）。";
        return false;
    }
    if (!ok) {
        return false;
    }
    if (result.title.empty()) {
        result.title = StemOf(path);
    }
    doc = std::move(result);
    return true;
}

void SplitSentences(const std::wstring& text, std::vector<std::pair<int, int>>& out) {
    const int n = static_cast<int>(text.size());
    constexpr int kMaxLen = 200;
    int segStart = 0;

    auto emit = [&](int start, int end) {
        // 去掉首尾空白。
        while (start < end && IsSpaceChar(text[start])) {
            ++start;
        }
        while (end > start && IsSpaceChar(text[end - 1])) {
            --end;
        }
        if (end <= start) {
            return;
        }
        bool speakable = false;
        for (int i = start; i < end; ++i) {
            const wchar_t c = text[i];
            if (IsCjk(c) || IsAsciiAlnum(c) || (c >= 0x3040 && c <= 0x30FF)) {
                speakable = true;
                break;
            }
        }
        if (!speakable) {
            return;
        }
        out.emplace_back(start, end - start);
    };

    int i = 0;
    while (i < n) {
        const wchar_t c = text[i];
        bool boundary = false;
        int cut = i + 1;
        if (c == L'\n') {
            boundary = true;
            cut = i;
        } else if (IsSentenceEnd(c)) {
            // 连续的句末标点（如 “？！” “……”）合并在一起。
            int j = i + 1;
            while (j < n && (IsSentenceEnd(text[j]) || text[j] == L'.')) {
                ++j;
            }
            // 吸收紧随其后的右引号/右括号。
            while (j < n && (text[j] == L'”' || text[j] == L'’' || text[j] == L'"' || text[j] == L'\'' ||
                             text[j] == L'」' || text[j] == L'』' || text[j] == L'）' || text[j] == L')' ||
                             text[j] == L'】' || text[j] == L'》')) {
                ++j;
            }
            boundary = true;
            cut = j;
            i = j - 1;
        } else if (c == L'.') {
            const wchar_t next = (i + 1 < n) ? text[i + 1] : L'\0';
            const wchar_t prev = (i > 0) ? text[i - 1] : L'\0';
            if (next == 0 || IsSpaceChar(next) || IsCjk(next)) {
                if (!(prev >= L'0' && prev <= L'9' && next >= L'0' && next <= L'9')) {
                    boundary = true;
                    cut = i + 1;
                    while (cut < n && (text[cut] == L'"' || text[cut] == L'\'' || text[cut] == L'”' || text[cut] == L'）')) {
                        ++cut;
                    }
                    i = cut - 1;
                }
            }
        }

        if (!boundary && i - segStart + 1 >= kMaxLen) {
            // 超长句：在最近的逗号/顿号/冒号处断开。
            int back = i;
            const int lower = std::max(segStart + kMaxLen / 2, i - 50);
            while (back > lower) {
                const wchar_t b = text[back];
                if (b == L'，' || b == L',' || b == L'、' || b == L'：' || b == L':' || b == L'；' || b == L';') {
                    break;
                }
                --back;
            }
            cut = (back > lower) ? back + 1 : i + 1;
            boundary = true;
            i = cut - 1;
        }

        if (boundary) {
            emit(segStart, cut);
            segStart = cut;
        }
        ++i;
    }
    if (segStart < n) {
        emit(segStart, n);
    }
}

std::vector<Utterance> BuildUtterances(const Document& doc) {
    std::vector<Utterance> result;
    std::vector<std::pair<int, int>> spans;
    for (int ci = 0; ci < static_cast<int>(doc.chapters.size()); ++ci) {
        const Chapter& ch = doc.chapters[ci];
        for (int bi = 0; bi < static_cast<int>(ch.blocks.size()); ++bi) {
            const Block& block = ch.blocks[bi];
            if (block.style == BlockStyle::Rule || block.style == BlockStyle::Code || block.style == BlockStyle::Image) {
                continue;
            }
            spans.clear();
            SplitSentences(block.plain, spans);
            for (const auto& sp : spans) {
                Utterance u;
                u.chapter = ci;
                u.block = bi;
                u.start = sp.first;
                u.len = sp.second;
                u.docStart = block.docStart + sp.first;
                result.push_back(u);
            }
        }
    }
    return result;
}

}  // namespace bv