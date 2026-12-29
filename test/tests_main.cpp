#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "config.h"
#include "document.h"
#include "file_assoc.h"
#include "image_util.h"
#include "util.h"
#include "voice_name.h"

using namespace bv;

namespace {

int g_pass = 0;
int g_fail = 0;

void Check(bool cond, const std::string& what) {
    if (cond) {
        ++g_pass;
        printf("PASS: %s\n", what.c_str());
    } else {
        ++g_fail;
        printf("FAIL: %s\n", what.c_str());
    }
}

std::string N(const std::wstring& w) {
    return WideToUtf8(w);
}

std::wstring JoinBlocks(const Document& doc, size_t chapter = 0) {
    std::wstring out;
    if (chapter >= doc.chapters.size()) {
        return out;
    }
    for (const auto& b : doc.chapters[chapter].blocks) {
        out += b.plain;
        out.push_back(L'|');
    }
    return out;
}

void TestUtil() {
    Check(Utf8ToWide("中文ABC") == L"中文ABC", "utf8 <-> wide roundtrip");
    Check(DecodeEntities(L"a &amp; b &#20013;&#x6587; &lt;x&gt;") == L"a & b 中文 <x>", "decode entities");
    Check(IsCjk(L'中') && !IsCjk(L'A'), "IsCjk");

    // GBK 编码回退。
    const std::wstring src = L"中文测试，包含标点。";
    const int need = WideCharToMultiByte(936, 0, src.c_str(), static_cast<int>(src.size()), nullptr, 0, nullptr, nullptr);
    std::string gbk(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(936, 0, src.c_str(), static_cast<int>(src.size()), gbk.data(), need, nullptr, nullptr);
    Check(DecodeTextBytes(gbk.data(), gbk.size()) == src, "decode GBK fallback");

    // UTF-16LE BOM。
    std::string u16;
    u16.push_back(static_cast<char>(0xFF));
    u16.push_back(static_cast<char>(0xFE));
    for (wchar_t c : src) {
        u16.push_back(static_cast<char>(c & 0xFF));
        u16.push_back(static_cast<char>((c >> 8) & 0xFF));
    }
    Check(DecodeTextBytes(u16.data(), u16.size()) == src, "decode UTF-16LE BOM");
}

void TestTxt() {
    const std::wstring text =
        L"楔子\r\n"
        L"这是第一段，\r\n"
        L"硬换行应当合并。\r\n"
        L"\r\n"
        L"这是第二段，开头有缩进。\r\n"
        L"第一章 初见\r\n"
        L"　　第一章的正文。他说：“你好！”\r\n"
        L"　　“再见。”\r\n"
        L"第二章 再会\r\n"
        L"第二章正文内容。\r\n";
    const std::string utf8 = WideToUtf8(text);
    std::vector<uint8_t> bytes(utf8.begin(), utf8.end());
    Document doc;
    std::wstring err;
    const bool ok = ParseTxtBytes(bytes, doc, err);
    Check(ok, "txt parse ok");
    Check(doc.chapters.size() == 3, "txt chapter count = 3 (actual " + std::to_string(doc.chapters.size()) + ")");
    if (doc.chapters.size() == 3) {
        Check(doc.chapters[0].title == L"楔子", "txt first chapter title: " + N(doc.chapters[0].title));
        const std::wstring ch0 = JoinBlocks(doc, 0);
        Check(ch0.find(L"这是第一段，硬换行应当合并。") != std::wstring::npos, "txt merges hard-wrapped lines: " + N(ch0));
        Check(ch0.find(L"这是第二段，开头有缩进。") != std::wstring::npos, "txt splits indented paragraph");
        Check(doc.chapters[1].title == L"第一章 初见", "txt chapter 2 title");
        Check(doc.chapters[2].title == L"第二章 再会", "txt chapter 3 title");
        Check(doc.chapters[1].blocks.size() == 2, "txt dialogue lines become two paragraphs: " +
              std::to_string(doc.chapters[1].blocks.size()));
    }
    Check(doc.chapters[0].blocks[0].docStart == 0, "txt docStart offset starts at 0");
    Check(doc.totalChars > 30, "txt totalChars computed");

    // 没有章节标题的大文本应被自动拆章。
    std::wstring big;
    for (int i = 0; i < 600; ++i) {
        big += L"这是第" + std::to_wstring(i) + L"段普通的正文内容，用来测试超长文本自动分章。\r\n";
    }
    // 每段加空行，避免合并。
    std::wstring bigSpaced;
    for (int i = 0; i < 600; ++i) {
        bigSpaced += L"这是第" + std::to_wstring(i) + L"段普通的正文内容，用来测试超长文本自动分章。\r\n\r\n";
    }
    const std::string bigUtf8 = WideToUtf8(bigSpaced);
    std::vector<uint8_t> bigBytes(bigUtf8.begin(), bigUtf8.end());
    Document bigDoc;
    ParseTxtBytes(bigBytes, bigDoc, err);
    Check(bigDoc.chapters.size() > 1, "txt oversized text splits into chapters: " + std::to_string(bigDoc.chapters.size()));
    Check(bigDoc.chapters[0].blocks.size() > 10, "txt split keeps blocks");
}

void TestMarkdown() {
    const std::wstring md =
        L"# 第一章 标题\n\n"
        L"这是**加粗**和 *斜体*，还有 `code` 与 [链接](https://example.com)。\n"
        L"同一段换行。\n\n"
        L"> 引用内容\n"
        L"> 第二行\n\n"
        L"- 项目一\n"
        L"- 项目二\n"
        L"  - 子项目\n\n"
        L"1. 有序项\n"
        L"2. 有序项二\n\n"
        L"```cpp\n"
        L"int main() { return 0; }\n"
        L"```\n\n"
        L"| 名称 | 数值 |\n"
        L"| --- | --- |\n"
        L"| 甲 | 1 |\n"
        L"| 乙 | 22 |\n\n"
        L"---\n\n"
        L"# 第二章 续篇\n\n"
        L"## 第二节\n\n"
        L"第二节内容。\n\n"
        L"Setext 标题\n"
        L"------------\n\n"
        L"结束段落。\n";
    Document doc;
    std::wstring err;
    ParseMarkdownText(md, doc, err);
    Check(doc.chapters.size() == 2, "md chapters by H1: " + std::to_string(doc.chapters.size()) + " [" +
          (doc.chapters.size() > 0 ? N(doc.chapters[0].title) : "") + " | " +
          (doc.chapters.size() > 1 ? N(doc.chapters[1].title) : "") + "]");
    if (doc.chapters.size() >= 2) {
        Check(doc.chapters[1].title == L"第二章 续篇", "md second chapter title");
        const std::wstring ch1 = JoinBlocks(doc, 1);
        Check(ch1.find(L"第二节") != std::wstring::npos && ch1.find(L"Setext 标题") != std::wstring::npos &&
                  ch1.find(L"结束段落。") != std::wstring::npos,
              "md H2/Setext headings stay inside H1 chapter");
    }
    if (doc.chapters.size() >= 1) {
        const auto& blocks = doc.chapters[0].blocks;
        bool hasBold = false, hasItalic = false, hasCode = false, hasLink = false, hasQuote = false, hasList = false;
        bool hasCodeBlock = false, hasTable = false, hasRule = false;
        for (const auto& b : blocks) {
            for (const auto& r : b.runs) {
                if (r.flags & kInlineBold) hasBold = true;
                if (r.flags & kInlineItalic) hasItalic = true;
                if (r.flags & kInlineCode) hasCode = true;
                if (r.flags & kInlineUnderline) hasLink = true;
            }
            if (b.style == BlockStyle::Quote) hasQuote = true;
            if (b.style == BlockStyle::ListItem) hasList = true;
            if (b.style == BlockStyle::Code) {
                if (b.plain.find(L"int main") != std::wstring::npos) hasCodeBlock = true;
                if (b.plain.find(L"│") != std::wstring::npos) hasTable = true;
            }
            if (b.style == BlockStyle::Rule) hasRule = true;
        }
        Check(hasBold, "md inline bold");
        Check(hasItalic, "md inline italic");
        Check(hasCode, "md inline code");
        Check(hasLink, "md inline link underline");
        Check(hasQuote, "md blockquote");
        Check(hasList, "md list item");
        Check(hasCodeBlock, "md fenced code block");
        Check(hasTable, "md table as monospace block");
        Check(hasRule, "md horizontal rule");
        const std::wstring ch0 = JoinBlocks(doc, 0);
        Check(ch0.find(L"同一段换行") != std::wstring::npos, "md paragraph continuation merged");
    }
}

void TestHtml() {
    const std::wstring html =
        L"<html><head><title>测试文档</title><style>p{color:red}</style></head><body>"
        L"<h1 id=\"top\">标题一</h1>"
        L"<p>第一段<strong>加粗</strong>和<em>斜体</em>，以及<code>code()</code>。</p>"
        L"<p>中文\n  换行 不 加空格，English words   collapse.</p>"
        L"<blockquote><p>引用段落</p></blockquote>"
        L"<ul><li>条目一</li><li>条目二</li></ul>"
        L"<pre>line1\n  line2</pre>"
        L"<script>var a = 1;</script>"
        L"<p id=\"p2\">带锚点的段落 &amp; 实体。</p>"
        L"</body></html>";
    Chapter ch;
    std::vector<HtmlAnchor> anchors;
    std::wstring title;
    ParseHtmlToBlocks(html, ch, &anchors, &title);
    Check(title == L"测试文档", "html title captured: " + N(title));
    bool h1 = false, strong = false, em = false, code = false, quote = false, list = false, pre = false, scriptSkipped = true;
    for (const auto& b : ch.blocks) {
        if (b.style == BlockStyle::H1 && b.plain == L"标题一") h1 = true;
        if (b.style == BlockStyle::Quote) quote = true;
        if (b.style == BlockStyle::ListItem) list = true;
        if (b.style == BlockStyle::Code) pre = true;
        for (const auto& r : b.runs) {
            if (r.flags & kInlineBold) strong = true;
            if (r.flags & kInlineItalic) em = true;
            if (r.flags & kInlineCode) code = true;
        }
        if (b.plain.find(L"var a") != std::wstring::npos) scriptSkipped = false;
    }
    Check(h1, "html heading");
    Check(strong && em && code, "html inline styles");
    Check(quote, "html blockquote");
    Check(list, "html list items");
    Check(pre, "html pre block");
    Check(scriptSkipped, "html script skipped");
    bool foundP = false, anchorP = false;
    for (const auto& b : ch.blocks) {
        if (b.plain.find(L"中文换行不加空格") != std::wstring::npos) foundP = true;
        if (b.plain.find(L"实体") != std::wstring::npos) {
            anchorP = true;
            Check(b.plain.find(L"段落&实体") != std::wstring::npos, "html entity decoded: " + N(b.plain));
        }
    }
    Check(foundP, "html CJK whitespace collapse without space");
    Check(anchorP, "html anchor paragraph parsed");
    bool hasAnchor = false;
    for (const auto& a : anchors) {
        if (a.name == L"p2") {
            hasAnchor = true;
            Check(a.block >= 0 && a.block < static_cast<int>(ch.blocks.size()) &&
                      ch.blocks[static_cast<size_t>(a.block)].plain.find(L"实体") != std::wstring::npos,
                  "html anchor maps to block");
        }
    }
    Check(hasAnchor, "html anchor recorded");
}

void TestUtterances() {
    const std::wstring md =
        L"# 标题\n\n"
        L"第一句。第二句！Third sentence? 第四句有很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长很长，后面继续。\n\n"
        L"```\ncode should be skipped\n```\n";
    Document doc;
    std::wstring err;
    ParseMarkdownText(md, doc, err);
    auto utts = BuildUtterances(doc);
    Check(utts.size() >= 5, "utterances built: " + std::to_string(utts.size()));
    bool hasCode = false;
    int chapter = 0, block = 0, start = 0, len = 0;
    for (const auto& u : utts) {
        if (u.chapter == chapter && u.block == block && u.start == start && u.len == len) {
            // placeholder
        }
        const std::wstring text = doc.chapters[u.chapter].blocks[u.block].plain.substr(u.start, u.len);
        if (text.find(L"code should") != std::wstring::npos) hasCode = true;
        Check(u.len <= 210, "utterance length bounded (" + std::to_string(u.len) + ")");
        Check(u.docStart == doc.chapters[u.chapter].blocks[u.block].docStart + u.start, "utterance docStart consistent");
        int cjk = 0;
        for (wchar_t c : text) if (IsCjk(c) || IsAsciiAlnum(c)) cjk++;
        if (cjk == 0) Check(false, "utterance has speakable chars");
    }
    Check(!hasCode, "utterances skip code blocks");

    std::vector<std::pair<int, int>> spans;
    SplitSentences(L"你好。“今天天气不错！”他说。", spans);
    Check(spans.size() == 3, "sentence split with closing quote: " + std::to_string(spans.size()));
}

void TestFiles(const std::wstring& samplesDir) {
    // EPUB 样本。
    {
        const std::wstring p = samplesDir + L"\\sample.epub";
        if (FileExists(p)) {
            Document doc;
            std::wstring err;
            const bool ok = ParseEpubFile(p, doc, err);
            Check(ok, "epub parse: " + N(err));
            if (ok) {
                Check(doc.title == L"BookVoice 测试书", "epub metadata title: " + N(doc.title));
                Check(doc.chapters.size() == 3, "epub spine chapter count: " + std::to_string(doc.chapters.size()));
                Check(doc.toc.size() >= 3, "epub toc entries: " + std::to_string(doc.toc.size()));
                if (!doc.toc.empty()) {
                    bool foundNested = false;
                    for (const auto& t : doc.toc) {
                        if (t.level > 0) foundNested = true;
                    }
                    Check(foundNested, "epub toc nested level");
                }
                bool chinese = false, boldSeen = false;
                for (const auto& ch : doc.chapters) {
                    for (const auto& b : ch.blocks) {
                        if (b.plain.find(L"第一章") != std::wstring::npos) chinese = true;
                        for (const auto& r : b.runs) {
                            if (r.flags & kInlineBold) boldSeen = true;
                        }
                    }
                }
                Check(chinese, "epub chinese text parsed");
                Check(boldSeen, "epub inline bold preserved");
            }
        } else {
            printf("SKIP: epub sample not found: %s\n", N(p).c_str());
        }
    }
    // EPUB2（仅 NCX 目录）。
    {
        const std::wstring p = samplesDir + L"\\sample_ncx.epub";
        if (FileExists(p)) {
            Document doc;
            std::wstring err;
            const bool ok = ParseEpubFile(p, doc, err);
            Check(ok, "epub2(ncx) parse: " + N(err));
            if (ok) {
                Check(doc.toc.size() == 4, "epub2 ncx toc entries: " + std::to_string(doc.toc.size()));
                bool nested = false;
                for (const auto& t : doc.toc) {
                    if (t.level > 0 && t.block > 0) nested = true;
                }
                Check(nested, "epub2 ncx nested anchor maps to block");
            }
        }
    }

    // PDF 样本。
    {
        const std::wstring p = samplesDir + L"\\sample.pdf";
        if (FileExists(p)) {
            Document doc;
            std::wstring err;
            const bool ok = ParsePdfFile(p, doc, err);
            Check(ok, "pdf parse: " + N(err));
            if (ok) {
                Check(doc.chapters.size() >= 2, "pdf pages: " + std::to_string(doc.chapters.size()));
                std::wstring all;
                for (const auto& ch : doc.chapters) {
                    for (const auto& b : ch.blocks) {
                        all += b.plain;
                        all.push_back(L'\n');
                    }
                }
                Check(all.find(L"BookVoice PDF") != std::wstring::npos, "pdf extracts English heading");
                Check(all.find(L"中文段落") != std::wstring::npos, "pdf extracts Chinese text");
                Check(!doc.toc.empty(), "pdf toc generated");
            }
        } else {
            printf("SKIP: pdf sample not found: %s\n", N(p).c_str());
        }
    }
}

void TestImages(const std::wstring& samplesDir) {
    // 行内图片语法解析：图片独立成块，前后文本保留。
    {
        const std::wstring md = L"# 图\n\n文字前 ![示例图](demo.png) 文字后。\n\n![独立图](other.png \"标题\")\n";
        Document doc;
        std::wstring err;
        ParseMarkdownText(md, doc, err);
        int images = 0;
        bool before = false, after = false, altOk = false;
        for (const auto& ch : doc.chapters) {
            for (const auto& b : ch.blocks) {
                if (b.style == BlockStyle::Image) {
                    ++images;
                    if (b.imageAlt == L"示例图" && b.imageSrc == L"demo.png") altOk = true;
                }
                if (b.plain.find(L"文字前") != std::wstring::npos) before = true;
                if (b.plain.find(L"文字后") != std::wstring::npos) after = true;
            }
        }
        Check(images == 2, "md image blocks parsed: " + std::to_string(images));
        Check(before && after, "md inline image keeps text before/after");
        Check(altOk, "md image alt/src captured");
    }

    // PNG 编码/尺寸解码往返。
    {
        const int w = 8, h = 4;
        std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
        for (int i = 0; i < w * h; ++i) {
            bgra[i * 4 + 0] = 40;
            bgra[i * 4 + 1] = 120;
            bgra[i * 4 + 2] = 220;
            bgra[i * 4 + 3] = 255;
        }
        std::vector<uint8_t> png;
        Check(EncodeBgraToPng(bgra.data(), w, h, w * 4, png), "image util: encode BGRA to PNG");
        int dw = 0, dh = 0;
        Check(DecodeImageSize(png, dw, dh) && dw == w && dh == h, "image util: decode PNG size");
    }

    // Markdown 文件：本地图片加载、缺失/网络图片占位、不参与朗读。
    {
        const std::wstring p = samplesDir + L"\\sample_images.md";
        if (FileExists(p)) {
            Document doc;
            std::wstring err;
            const bool ok = ParseMarkdownFile(p, doc, err);
            Check(ok, "md images parse: " + N(err));
            if (ok && !doc.chapters.empty()) {
                int totalImages = 0, loadedImages = 0, missingImages = 0;
                bool localOk = false, remoteMissing = false;
                for (const auto& ch : doc.chapters) {
                    for (const auto& b : ch.blocks) {
                        if (b.style != BlockStyle::Image) {
                            continue;
                        }
                        ++totalImages;
                        if (!b.imageBytes.empty() && b.imageWidth > 0 && b.imageHeight > 0) {
                            ++loadedImages;
                            if (b.imageWidth == 640 && b.imageHeight == 360 && b.imageKey.find(L"file:") == 0) {
                                localOk = true;
                            }
                        } else {
                            ++missingImages;
                            if (b.imageSrc.find(L"https://") != std::wstring::npos) {
                                remoteMissing = true;
                            }
                        }
                    }
                }
                Check(totalImages >= 4, "md file image blocks: " + std::to_string(totalImages));
                Check(localOk && loadedImages >= 2, "md local image loaded with 640x360: " + std::to_string(loadedImages));
                Check(missingImages >= 2, "md missing/remote images kept as placeholders: " + std::to_string(missingImages));
                Check(remoteMissing, "md remote image marked missing");
                const auto utts = BuildUtterances(doc);
                bool spokeAlt = false;
                for (const auto& u : utts) {
                    if (u.block >= 0 && u.block < static_cast<int>(doc.chapters[static_cast<size_t>(u.chapter)].blocks.size())) {
                        const auto& b = doc.chapters[static_cast<size_t>(u.chapter)].blocks[static_cast<size_t>(u.block)];
                        if (b.style == BlockStyle::Image) {
                            spokeAlt = true;
                        }
                    }
                }
                Check(!spokeAlt, "images are skipped by TTS utterances");
            }
        } else {
            printf("SKIP: md images sample not found: %s\n", N(p).c_str());
        }
    }

    // EPUB：<img> 与 <svg><image> 内嵌图片。
    {
        const std::wstring p = samplesDir + L"\\sample_images.epub";
        if (FileExists(p)) {
            Document doc;
            std::wstring err;
            const bool ok = ParseEpubFile(p, doc, err);
            Check(ok, "epub images parse: " + N(err));
            if (ok && doc.chapters.size() >= 2) {
                auto firstImage = [&](size_t c) -> const Block* {
                    for (const auto& b : doc.chapters[c].blocks) {
                        if (b.style == BlockStyle::Image) return &b;
                    }
                    return nullptr;
                };
                const Block* img0 = firstImage(0);
                Check(img0 != nullptr && !img0->imageBytes.empty() && img0->imageWidth == 640 && img0->imageHeight == 360,
                      "epub img loaded from zip");
                Check(img0 != nullptr && img0->imageKey.find(L"epub:") == 0, "epub image key");
                const Block* img1 = firstImage(1);
                Check(img1 != nullptr && !img1->imageBytes.empty() && img1->imageWidth == 640,
                      "epub svg <image> loaded from zip");
            }
        } else {
            printf("SKIP: epub images sample not found: %s\n", N(p).c_str());
        }
    }

    // PDF：嵌入图片按位置插入文字之间；无文字页面整页渲染为图片。
    {
        const std::wstring p = samplesDir + L"\\sample_images.pdf";
        if (FileExists(p)) {
            Document doc;
            std::wstring err;
            const bool ok = ParsePdfFile(p, doc, err);
            Check(ok, "pdf images parse: " + N(err));
            if (ok && !doc.chapters.empty()) {
                int imageIdx = -1;
                int beforeIdx = -1;
                int afterIdx = -1;
                const auto& blocks = doc.chapters[0].blocks;
                for (int i = 0; i < static_cast<int>(blocks.size()); ++i) {
                    const auto& b = blocks[static_cast<size_t>(i)];
                    if (b.style == BlockStyle::Image && !b.imageBytes.empty() && b.imageWidth > 0) {
                        imageIdx = i;
                    }
                    if (b.plain.find(L"第一页先有文字") != std::wstring::npos) beforeIdx = i;
                    if (b.plain.find(L"图片下方的说明文字") != std::wstring::npos) afterIdx = i;
                }
                Check(imageIdx >= 0, "pdf embedded image extracted");
                Check(beforeIdx >= 0 && beforeIdx < imageIdx && imageIdx < afterIdx,
                      "pdf image inserted between surrounding text: " + std::to_string(beforeIdx) + "," +
                          std::to_string(imageIdx) + "," + std::to_string(afterIdx));
            }
        } else {
            printf("SKIP: pdf images sample not found: %s\n", N(p).c_str());
        }
        const std::wstring scan = samplesDir + L"\\sample_scan.pdf";
        if (FileExists(scan)) {
            Document doc;
            std::wstring err;
            const bool ok = ParsePdfFile(scan, doc, err);
            Check(ok, "pdf scan parse: " + N(err));
            if (ok && !doc.chapters.empty()) {
                const Block* img = nullptr;
                bool hasHint = false;
                for (const auto& b : doc.chapters[0].blocks) {
                    if (b.style == BlockStyle::Image && !b.imageBytes.empty()) img = &b;
                    if (b.plain.find(L"没有可提取") != std::wstring::npos) hasHint = true;
                }
                Check(img != nullptr && img->imageWidth > 100 && img->imageHeight > 100, "pdf textless page rendered as image");
                Check(!hasHint, "pdf textless page shows image instead of hint text");
            }
        } else {
            printf("SKIP: pdf scan sample not found: %s\n", N(scan).c_str());
        }
    }
}

const RegEntry* FindEntry(const std::vector<RegEntry>& entries, const std::wstring& key, const std::wstring& name) {
    for (const auto& e : entries) {
        if (e.key == key && e.name == name) {
            return &e;
        }
    }
    return nullptr;
}

void TestFileAssoc() {
    const std::wstring exe = L"C:\\Apps\\BookVoice\\BookVoice.exe";
    const auto entries = BuildFileAssociationEntries(exe);
    const RegEntry* cmd = FindEntry(entries, L"Software\\Classes\\BookVoice.Document\\shell\\open\\command", L"");
    Check(cmd != nullptr && cmd->value == L"\"C:\\Apps\\BookVoice\\BookVoice.exe\" \"%1\"",
          "file assoc: progid open command quotes exe and %1");
    const RegEntry* icon = FindEntry(entries, L"Software\\Classes\\BookVoice.Document\\DefaultIcon", L"");
    Check(icon != nullptr && icon->value == L"\"C:\\Apps\\BookVoice\\BookVoice.exe\",0", "file assoc: default icon");
    const RegEntry* appOpen = FindEntry(entries, L"Software\\Classes\\Applications\\BookVoice.exe\\shell\\open\\command", L"");
    Check(appOpen != nullptr && appOpen->value == cmd->value, "file assoc: Applications\\BookVoice.exe open command");
    const RegEntry* reg = FindEntry(entries, L"Software\\RegisteredApplications", L"BookVoice");
    Check(reg != nullptr && reg->value == L"Software\\BookVoice\\Capabilities", "file assoc: RegisteredApplications entry");

    int assocCount = 0;
    bool allProgIds = true;
    bool allOpenWith = true;
    for (const auto& ext : SupportedExtensions()) {
        const RegEntry* fa = FindEntry(entries, L"Software\\BookVoice\\Capabilities\\FileAssociations", ext);
        if (fa != nullptr) {
            ++assocCount;
            if (fa->value != L"BookVoice.Document") {
                allProgIds = false;
            }
        } else {
            allProgIds = false;
        }
        const RegEntry* ow = FindEntry(entries, L"Software\\Classes\\" + ext + L"\\OpenWithProgids", L"BookVoice.Document");
        if (ow == nullptr || !ow->noneValue) {
            allOpenWith = false;
        }
        const RegEntry* st = FindEntry(entries, L"Software\\Classes\\Applications\\BookVoice.exe\\SupportedTypes", ext);
        if (st == nullptr) {
            allOpenWith = false;
        }
    }
    Check(assocCount == 5 && allProgIds, "file assoc: pdf/epub/txt/md/markdown capabilities");
    Check(allOpenWith, "file assoc: OpenWithProgids and SupportedTypes for all formats");
    Check(DefaultAppsSettingsUri() == L"ms-settings:defaultapps?registeredAppUser=BookVoice", "file assoc: settings uri");

    const auto custom = BuildFileAssociationEntries(exe, L"BookVoiceRegTest");
    const RegEntry* customReg = FindEntry(custom, L"BookVoiceRegTest\\RegisteredApplications", L"BookVoice");
    Check(customReg != nullptr && customReg->value == L"BookVoiceRegTest\\BookVoice\\Capabilities",
          "file assoc: custom software root");
}

void TestConfigRecent() {
    Config cfg;
    for (int i = 0; i < 45; ++i) {
        cfg.AddRecent(L"C:\\book\\" + std::to_wstring(i) + L".txt", L"Book " + std::to_wstring(i), i);
    }
    Check(static_cast<int>(cfg.recent.size()) == kMaxRecent,
          "config: recent keeps at most 40 entries");
    Check(static_cast<int>(cfg.recent.size()) == 40 && cfg.recent.front().path == L"C:\\book\\44.txt" &&
              cfg.recent.back().path == L"C:\\book\\5.txt",
          "config: recent keeps newest 40 in order");
    cfg.AddRecent(L"C:\\book\\10.txt", L"Book 10", 55);
    Check(static_cast<int>(cfg.recent.size()) == 40 && cfg.recent.front().path == L"C:\\book\\10.txt" &&
              cfg.recent.front().percent == 55,
          "config: reopening recent moves to front and dedups");
}

void TestVoiceNames() {
    Check(VoiceShortName(L"Microsoft Kangkang - Chinese (Simplified, PRC)") == L"Kangkang",
          "voice: short name strips vendor and locale suffix");
    Check(VoiceShortName(L"Microsoft Huihui Desktop - Chinese (Simplified)") == L"Huihui",
          "voice: short name strips Desktop suffix");
    Check(VoiceShortName(L"Microsoft Zira Desktop - English (United States)") == L"Zira",
          "voice: short name for english voice");
    Check(VoiceShortName(L"Plain Voice") == L"Plain Voice", "voice: short name falls back to full name");

    Check(VoiceLanguageTag(L"804") == L"中文", "voice: 0x804 maps to chinese");
    Check(VoiceLanguageTag(L"409") == L"英文", "voice: 0x409 maps to english");
    Check(VoiceLanguageTag(L"411") == L"日语", "voice: 0x411 maps to japanese");
    Check(VoiceLanguageTag(L"0409") == L"英文", "voice: leading zero lcid maps to english");
    Check(VoiceLanguageTag(L"") == L"", "voice: empty language has no tag");
    Check(VoiceLanguageTag(L"zzz") == L"", "voice: unknown language has no tag");

    Check(VoiceGenderTag(L"Male") == L"男声", "voice: Male maps to male tag");
    Check(VoiceGenderTag(L"female") == L"女声", "voice: Female maps to female tag (case insensitive)");
    Check(VoiceGenderTag(L"") == L"", "voice: empty gender has no tag");

    Check(VoiceLanguageIsChinese(L"804", L""), "voice: 0x804 is chinese");
    Check(!VoiceLanguageIsChinese(L"409", L"Microsoft Zira Desktop - English (United States)"),
          "voice: english voice is not chinese");
    Check(VoiceLanguageIsChinese(L"", L"Microsoft Huihui - Chinese (Simplified)"),
          "voice: chinese detected from name when language missing");

    Check(VoiceLabel(L"Microsoft Kangkang - Chinese (Simplified, PRC)", L"804", L"Male") == L"康康（中文 · 男声）",
          "voice: kangkang label");
    Check(VoiceLabel(L"Microsoft Zira Desktop - English (United States)", L"409", L"Female") == L"Zira（英文 · 女声）",
          "voice: zira label");
    Check(VoiceLabel(L"Some Voice", L"", L"") == L"Some Voice", "voice: label without tags");
    Check(VoiceLabel(L"Microsoft Yaoyao - Chinese (Simplified, PRC)", L"804", L"") == L"瑶瑶（中文）",
          "voice: label with language only");
}

void TestPdfProgressive(const std::wstring& samplesDir) {
    const std::wstring p = samplesDir + L"\\sample.pdf";
    if (FileExists(p)) {
        Document full;
        std::wstring fullErr;
        const bool fullOk = ParsePdfFile(p, full, fullErr);
        PdfProgressiveLoader loader;
        Document doc;
        bool hasMore = false;
        std::wstring err;
        const bool ok = loader.Begin(p, 1, -1, doc, hasMore, err);
        Check(ok, "pdf progressive: begin " + N(err));
        if (ok && fullOk && full.chapters.size() >= 2) {
            Check(doc.chapters.size() == full.chapters.size() && !doc.chapters[0].placeholder &&
                      doc.chapters[1].placeholder,
                  "pdf progressive: first page loaded, rest placeholder");
            Check(hasMore, "pdf progressive: has more pages");
            bool allOk = true;
            bool more = true;
            while (more) {
                PdfPageBatch batch;
                if (!loader.NextBatch(8, batch)) {
                    allOk = false;
                    break;
                }
                ApplyPdfPageBatch(doc, batch);
                more = !batch.done;
            }
            RecountDocumentChars(doc);
            bool same = allOk && !doc.chapters[1].placeholder && doc.chapters.size() == full.chapters.size() &&
                        doc.totalChars == full.totalChars && doc.toc.size() == full.toc.size();
            for (size_t ci = 0; same && ci < full.chapters.size(); ++ci) {
                const Chapter& a = doc.chapters[ci];
                const Chapter& b = full.chapters[ci];
                if (a.title != b.title || a.blocks.size() != b.blocks.size()) {
                    same = false;
                    break;
                }
                for (size_t bi = 0; bi < a.blocks.size(); ++bi) {
                    if (a.blocks[bi].style != b.blocks[bi].style || a.blocks[bi].plain != b.blocks[bi].plain) {
                        same = false;
                        break;
                    }
                }
            }
            Check(same && BuildUtterances(doc).size() == BuildUtterances(full).size(),
                  "pdf progressive: batches match full parse");
        } else {
            printf("SKIP: pdf progressive sample missing or full parse failed\n");
        }
    }

    const std::wstring pi = samplesDir + L"\\sample_images.pdf";
    if (FileExists(pi)) {
        Document full;
        std::wstring fullErr;
        const bool fullOk = ParsePdfFile(pi, full, fullErr);
        PdfProgressiveLoader loader;
        Document doc;
        bool hasMore = true;
        std::wstring err;
        const bool ok = loader.Begin(pi, 1, -1, doc, hasMore, err);
        bool same = ok && fullOk && !hasMore && !doc.loading && doc.chapters.size() == full.chapters.size();
        for (size_t ci = 0; same && ci < full.chapters.size(); ++ci) {
            const Chapter& a = doc.chapters[ci];
            const Chapter& b = full.chapters[ci];
            if (a.placeholder || a.blocks.size() != b.blocks.size()) {
                same = false;
                break;
            }
            for (size_t bi = 0; bi < a.blocks.size(); ++bi) {
                if (a.blocks[bi].style != b.blocks[bi].style || a.blocks[bi].plain != b.blocks[bi].plain ||
                    a.blocks[bi].imageBytes != b.blocks[bi].imageBytes) {
                    same = false;
                    break;
                }
            }
        }
        Check(same, "pdf progressive: single-page images match full parse");
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    std::wstring samplesDir = L"samples";
    if (argc >= 2) {
        samplesDir = argv[1];
    }
    if (argc >= 3) {
        // 诊断模式：BookVoiceTests.exe samples <文件1> [文件2 ...]
        for (int i = 2; i < argc; ++i) {
            const std::wstring path = argv[i];
            const ULONGLONG t0 = GetTickCount64();
            Document doc;
            std::wstring err;
            const bool ok = LoadDocumentFile(path, doc, err);
            const ULONGLONG dt = GetTickCount64() - t0;
            printf("\n[FILE] %s\n", N(path).c_str());
            if (!ok) {
                printf("  LOAD FAILED: %s\n", N(err).c_str());
                continue;
            }
            auto utts = BuildUtterances(doc);
            printf("  format=%s title=%s chapters=%zu toc=%zu chars=%d utterances=%zu time=%llums\n", N(doc.format).c_str(),
                   N(doc.title).c_str(), doc.chapters.size(), doc.toc.size(), doc.totalChars, utts.size(), dt);
            if (!doc.chapters.empty() && !doc.chapters[0].blocks.empty()) {
                std::wstring snippet = doc.chapters[0].blocks[0].plain.substr(0, 60);
                printf("  first block: %s\n", N(snippet).c_str());
            }
            for (size_t k = 0; k < std::min<size_t>(doc.toc.size(), 4); ++k) {
                printf("  toc[%zu] L%d ch%d b%d: %s\n", k, doc.toc[k].level, doc.toc[k].chapter, doc.toc[k].block,
                       N(doc.toc[k].title).c_str());
            }
        }
        return 0;
    }
    TestUtil();
    TestTxt();
    TestMarkdown();
    TestHtml();
    TestUtterances();
    TestFiles(samplesDir);
    TestConfigRecent();
    TestVoiceNames();
    TestPdfProgressive(samplesDir);
    TestImages(samplesDir);
    TestFileAssoc();
    printf("\nPassed: %d, Failed: %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}