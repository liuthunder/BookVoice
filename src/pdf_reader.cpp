#include <algorithm>
#include <cmath>
#include <mutex>
#include <string>
#include <vector>

#include "fpdf_doc.h"
#include "fpdf_edit.h"
#include "fpdf_text.h"
#include "fpdfview.h"

#include "document.h"
#include "image_util.h"
#include "util.h"

namespace bv {

namespace {

std::once_flag g_pdfiumOnce;

void EnsurePdfium() {
    std::call_once(g_pdfiumOnce, []() { FPDF_InitLibrary(); });
}

struct PdfChar {
    wchar_t ch = 0;
    double left = 0;
    double right = 0;
    double bottom = 0;
    double top = 0;
    double size = 0;
};

struct PdfLine {
    std::wstring text;
    double left = 0;
    double right = 0;
    double top = 0;
    double bottom = 0;
    double fontSize = 0;
};

void AppendCodePoint(std::wstring& out, unsigned int cp) {
    if (cp <= 0xFFFF) {
        if (cp > 0) {
            out.push_back(static_cast<wchar_t>(cp));
        }
    } else if (cp <= 0x10FFFF) {
        cp -= 0x10000;
        out.push_back(static_cast<wchar_t>(0xD800 + (cp >> 10)));
        out.push_back(static_cast<wchar_t>(0xDC00 + (cp & 0x3FF)));
    }
}

std::wstring ReadPdfMetaText(FPDF_DOCUMENT doc, const char* tag) {
    const unsigned long needed = FPDF_GetMetaText(doc, tag, nullptr, 0);
    if (needed <= 2) {
        return {};
    }
    std::vector<wchar_t> buf(needed / 2 + 2, L'\0');
    FPDF_GetMetaText(doc, tag, buf.data(), buf.size() * 2);
    std::wstring s(buf.data());
    return Trim(s);
}

// 把一页的文字按行提取出来。
void ExtractPageLines(FPDF_TEXTPAGE textPage, std::vector<PdfLine>& lines) {
    lines.clear();
    const int count = FPDFText_CountChars(textPage);
    if (count <= 0) {
        return;
    }

    std::vector<PdfChar> current;
    double curYMid = 0;
    double curLineHeight = 0;
    bool hasLine = false;

    auto flushLine = [&]() {
        // 去掉首尾空白。
        size_t start = 0;
        size_t end = current.size();
        while (start < end && IsSpaceChar(current[start].ch)) {
            ++start;
        }
        while (end > start && IsSpaceChar(current[end - 1].ch)) {
            --end;
        }
        if (end > start) {
            PdfLine line;
            line.text.reserve(end - start);
            double sizeSum = 0;
            line.left = current[start].left;
            line.right = current[start].right;
            line.top = current[start].top;
            line.bottom = current[start].bottom;
            for (size_t i = start; i < end; ++i) {
                line.text.push_back(current[i].ch);
                line.left = std::min(line.left, current[i].left);
                line.right = std::max(line.right, current[i].right);
                line.top = std::max(line.top, current[i].top);
                line.bottom = std::min(line.bottom, current[i].bottom);
                sizeSum += current[i].size;
            }
            line.fontSize = static_cast<double>((end - start) > 0 ? sizeSum / static_cast<double>(end - start) : 10.0);
            // 连续多个空格压缩为一个。
            std::wstring cleaned;
            cleaned.reserve(line.text.size());
            bool prevSpace = false;
            for (wchar_t c : line.text) {
                if (IsSpaceChar(c)) {
                    if (!prevSpace) {
                        cleaned.push_back(L' ');
                    }
                    prevSpace = true;
                } else {
                    cleaned.push_back(c);
                    prevSpace = false;
                }
            }
            line.text = Trim(cleaned);
            if (!line.text.empty()) {
                lines.push_back(std::move(line));
            }
        }
        current.clear();
        hasLine = false;
    };

    for (int i = 0; i < count; ++i) {
        const unsigned int cp = FPDFText_GetUnicode(textPage, i);
        if (cp == 0 || cp == 0xFFFE || cp == 0xFFFF || cp == '\r' || cp == '\n' || cp == '\t') {
            continue;
        }
        if (cp < 0x20) {
            continue;
        }
        double left = 0, right = 0, bottom = 0, top = 0;
        if (!FPDFText_GetCharBox(textPage, i, &left, &right, &bottom, &top)) {
            continue;
        }
        double fs = FPDFText_GetFontSize(textPage, i);
        if (!(fs > 0.5) || fs > 600.0) {
            fs = std::max(top - bottom, 4.0);
        }
        const double yMid = (top + bottom) * 0.5;
        const double lineHeight = std::max(fs, std::fabs(top - bottom));
        if (hasLine && std::fabs(yMid - curYMid) > std::max(2.5, 0.42 * std::max(curLineHeight, lineHeight))) {
            flushLine();
        }
        if (!hasLine) {
            hasLine = true;
            curYMid = yMid;
            curLineHeight = lineHeight;
            current.clear();
        } else {
            curYMid = (curYMid * static_cast<double>(current.size()) + yMid) / static_cast<double>(current.size() + 1);
            curLineHeight = std::max(curLineHeight, lineHeight);
        }
        PdfChar c;
        c.ch = (cp == 0x00A0 || cp == 0x200B) ? L' ' : static_cast<wchar_t>(cp);
        if (cp > 0xFFFF) {
            c.ch = L' ';  // 生僻字/表情用空格占位，避免半个代理对破坏布局
        }
        c.left = left;
        c.right = right;
        c.bottom = bottom;
        c.top = top;
        c.size = fs;
        if (current.empty() && IsSpaceChar(c.ch)) {
            continue;
        }
        current.push_back(c);
    }
    flushLine();
}

constexpr size_t kPdfMaxTotalImageBytes = 80 * 1024 * 1024;
constexpr int kPdfMaxImageCount = 240;
constexpr long long kPdfMaxImagePixels = 12LL * 1000 * 1000;

struct PdfImageItem {
    float top = 0.0f;  // PDF 页面坐标（原点在左下角，y 向上）
    std::vector<uint8_t> png;
    int width = 0;
    int height = 0;
};

// 把 pdfium 位图（Gray/BGR/BGRx/BGRA）转成 BGRA 并用 WIC 编码为 PNG。
bool BitmapToPng(FPDF_BITMAP bmp, std::vector<uint8_t>& out) {
    out.clear();
    if (bmp == nullptr) {
        return false;
    }
    const int w = FPDFBitmap_GetWidth(bmp);
    const int h = FPDFBitmap_GetHeight(bmp);
    const int stride = FPDFBitmap_GetStride(bmp);
    const int fmt = FPDFBitmap_GetFormat(bmp);
    const uint8_t* src = static_cast<const uint8_t*>(FPDFBitmap_GetBuffer(bmp));
    if (src == nullptr || w <= 0 || h <= 0 || stride <= 0 || static_cast<long long>(w) * h > kPdfMaxImagePixels) {
        return false;
    }
    std::vector<uint8_t> bgra(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    for (int y = 0; y < h; ++y) {
        const uint8_t* srow = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
        uint8_t* drow = bgra.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4;
        for (int x = 0; x < w; ++x) {
            uint8_t b = 0, g = 0, r = 0, a = 255;
            if (fmt == FPDFBitmap_BGRA || fmt == FPDFBitmap_BGRA_Premul) {
                b = srow[x * 4 + 0];
                g = srow[x * 4 + 1];
                r = srow[x * 4 + 2];
                a = srow[x * 4 + 3];
                if (fmt == FPDFBitmap_BGRA_Premul && a > 0 && a < 255) {
                    b = static_cast<uint8_t>(std::min(255, b * 255 / a));
                    g = static_cast<uint8_t>(std::min(255, g * 255 / a));
                    r = static_cast<uint8_t>(std::min(255, r * 255 / a));
                }
            } else if (fmt == FPDFBitmap_BGRx || fmt == FPDFBitmap_BGR) {
                b = srow[x * 3 + 0];
                g = srow[x * 3 + 1];
                r = srow[x * 3 + 2];
            } else {
                const uint8_t v = srow[x];
                b = g = r = v;
            }
            drow[x * 4 + 0] = b;
            drow[x * 4 + 1] = g;
            drow[x * 4 + 2] = r;
            drow[x * 4 + 3] = a;
        }
    }
    return EncodeBgraToPng(bgra.data(), w, h, w * 4, out);
}

// 整页渲染为 PNG（用于没有可提取文字的扫描页）。
bool RenderPageToPng(FPDF_PAGE page, float pageW, float pageH, std::vector<uint8_t>& out, int& outW, int& outH) {
    out.clear();
    outW = 0;
    outH = 0;
    if (page == nullptr || pageW <= 1.0f || pageH <= 1.0f) {
        return false;
    }
    float scale = 1.5f;  // 约 108 DPI
    const float longSide = std::max(pageW, pageH);
    if (longSide * scale > 1800.0f) {
        scale = 1800.0f / longSide;
    }
    const int w = std::clamp(static_cast<int>(std::lround(pageW * scale)), 1, 1800);
    const int h = std::clamp(static_cast<int>(std::lround(pageH * scale)), 1, 1800);
    FPDF_BITMAP bmp = FPDFBitmap_Create(w, h, 1);
    if (bmp == nullptr) {
        return false;
    }
    FPDFBitmap_FillRect(bmp, 0, 0, w, h, 0xFFFFFFFF);
    FPDF_RenderPageBitmap(bmp, page, 0, 0, w, h, 0, 0);
    const bool ok = BitmapToPng(bmp, out);
    FPDFBitmap_Destroy(bmp);
    if (ok) {
        outW = w;
        outH = h;
    }
    return ok;
}

// 提取页面中的嵌入位图（过滤小图标与整页背景图），按页面从上到下排序。
void ExtractPageImages(FPDF_DOCUMENT pdf, FPDF_PAGE page, float pageW, float pageH, bool pageHasText,
                       std::vector<PdfImageItem>& out, size_t& totalBytes, int& imageCount) {
    out.clear();
    const int count = FPDFPage_CountObjects(page);
    for (int i = 0; i < count; ++i) {
        if (imageCount >= kPdfMaxImageCount || totalBytes >= kPdfMaxTotalImageBytes) {
            break;
        }
        FPDF_PAGEOBJECT obj = FPDFPage_GetObject(page, i);
        if (obj == nullptr || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_IMAGE) {
            continue;
        }
        float l = 0, b = 0, r = 0, t = 0;
        if (!FPDFPageObj_GetBounds(obj, &l, &b, &r, &t)) {
            continue;
        }
        const float iw = r - l;
        const float ih = t - b;
        if (iw < 30.0f || ih < 30.0f) {
            continue;  // 图标 / 装饰小图
        }
        if (pageHasText && iw > pageW * 0.9f && ih > pageH * 0.9f) {
            continue;  // 有文字页面上的整页背景/水印图
        }
        FPDF_BITMAP bmp = FPDFImageObj_GetRenderedBitmap(pdf, page, obj);
        if (bmp == nullptr) {
            continue;
        }
        const int w = FPDFBitmap_GetWidth(bmp);
        const int h = FPDFBitmap_GetHeight(bmp);
        std::vector<uint8_t> png;
        if (w > 0 && h > 0 && BitmapToPng(bmp, png)) {
            if (totalBytes + png.size() <= kPdfMaxTotalImageBytes) {
                PdfImageItem item;
                item.top = t;
                item.width = w;
                item.height = h;
                item.png = std::move(png);
                totalBytes += item.png.size();
                ++imageCount;
                out.push_back(std::move(item));
            }
        }
        FPDFBitmap_Destroy(bmp);
    }
    std::sort(out.begin(), out.end(), [](const PdfImageItem& a, const PdfImageItem& b) { return a.top > b.top; });
}

void AddPageBlocks(const std::vector<PdfLine>& lines, Chapter& chapter, std::vector<PdfImageItem>& images,
                   const std::wstring& docPath, int pageIndex) {
    if (lines.empty() && images.empty()) {
        AddTextBlock(chapter, BlockStyle::Body, L"（本页没有可提取的文字或图片。）");
        return;
    }

    if (lines.empty()) {
        for (auto& img : images) {
            Chapter tmp;
            Block& blk = AddImageBlock(tmp, docPath, L"");
            blk.imageBytes = std::move(img.png);
            blk.imageWidth = img.width;
            blk.imageHeight = img.height;
            blk.imageKey = L"pdf:" + ToLower(docPath) + L"|p" + std::to_wstring(pageIndex) + L"|i" +
                           std::to_wstring(chapter.blocks.size());
            chapter.blocks.push_back(std::move(tmp.blocks[0]));
        }
        return;
    }

    // 统计正文字号（按字符数加权的中位数）。
    std::vector<std::pair<double, int>> sizes;
    int totalChars = 0;
    for (const auto& l : lines) {
        const int len = static_cast<int>(l.text.size());
        sizes.emplace_back(l.fontSize, len);
        totalChars += len;
    }
    std::sort(sizes.begin(), sizes.end());
    double bodySize = 10.0;
    int acc = 0;
    for (const auto& s : sizes) {
        acc += s.second;
        if (acc * 2 >= totalChars) {
            bodySize = s.first;
            break;
        }
    }
    bodySize = std::clamp(bodySize, 4.0, 200.0);

    // 正文区域左右边界（忽略很短的居中标题行）。
    double blockLeft = 1e9;
    double blockRight = -1e9;
    for (const auto& l : lines) {
        if (l.text.size() >= 8 && l.fontSize >= bodySize * 0.85) {
            blockLeft = std::min(blockLeft, l.left);
            blockRight = std::max(blockRight, l.right);
        }
    }
    if (blockRight <= blockLeft) {
        blockLeft = lines.front().left;
        blockRight = lines.front().right;
        for (const auto& l : lines) {
            blockLeft = std::min(blockLeft, l.left);
            blockRight = std::max(blockRight, l.right);
        }
    }
    const double blockWidth = std::max(blockRight - blockLeft, bodySize);

    std::wstring para;
    PdfLine prev{};
    bool hasPrev = false;
    bool prevHeading = false;

    auto flushPara = [&]() {
        if (!para.empty()) {
            AddTextBlock(chapter, BlockStyle::Body, para);
            para.clear();
        }
    };

    size_t nextImage = 0;
    int imageSeq = 0;
    auto addImageItem = [&](PdfImageItem& img) {
        flushPara();
        Chapter tmp;
        Block& blk = AddImageBlock(tmp, docPath, L"");
        blk.imageBytes = std::move(img.png);
        blk.imageWidth = img.width;
        blk.imageHeight = img.height;
        blk.imageKey = L"pdf:" + ToLower(docPath) + L"|p" + std::to_wstring(pageIndex) + L"|i" +
                       std::to_wstring(imageSeq++);
        chapter.blocks.push_back(std::move(tmp.blocks[0]));
    };

    for (const auto& line : lines) {
        // 按纵向位置把图片插到它下方的第一行文字之前。
        while (nextImage < images.size() && images[nextImage].top > line.top + 0.5f) {
            addImageItem(images[nextImage]);
            ++nextImage;
        }
        const bool isHeading = line.fontSize >= bodySize * 1.28 && line.text.size() <= 80 &&
                               !(line.text.back() == L'。' || line.text.back() == L'，' || line.text.back() == L'；');
        if (isHeading) {
            flushPara();
            AddTextBlock(chapter, line.fontSize >= bodySize * 1.55 ? BlockStyle::H2 : BlockStyle::H3, line.text);
            prev = line;
            hasPrev = true;
            prevHeading = true;
            continue;
        }

        bool joinPrev = false;
        if (hasPrev && !prevHeading && hasPrev) {
            const bool prevFull = prev.right >= blockLeft + blockWidth * 0.82;
            const bool noIndent = line.left <= blockLeft + bodySize * 1.8;
            const double gap = prev.bottom - line.top;  // 正常情况下为正：行间距
            const bool gapOk = gap < bodySize * 1.15;
            joinPrev = prevFull && noIndent && gapOk;
        }

        if (joinPrev) {
            const wchar_t last = para.empty() ? prev.text.back() : para.back();
            const wchar_t first = line.text.front();
            const bool hyphenJoin = !para.empty() && para.back() == L'-' && para.size() >= 2 && first >= L'a' && first <= L'z' &&
                                    IsAsciiAlnum(para[para.size() - 2]);
            if (hyphenJoin) {
                para.pop_back();
                para += line.text;
            } else if (para.empty()) {
                para = line.text;
            } else {
                AppendJoined(para, line.text);
            }
            (void)last;
        } else {
            flushPara();
            para = line.text;
        }
        prev = line;
        hasPrev = true;
        prevHeading = false;
    }
    flushPara();
    while (nextImage < images.size()) {
        addImageItem(images[nextImage]);
        ++nextImage;
    }
}

std::wstring BookmarkTitle(FPDF_BOOKMARK bookmark) {
    const unsigned long needed = FPDFBookmark_GetTitle(bookmark, nullptr, 0);
    if (needed <= 2) {
        return {};
    }
    std::vector<wchar_t> buf(needed / 2 + 2, L'\0');
    FPDFBookmark_GetTitle(bookmark, buf.data(), buf.size() * 2);
    return CollapseSpaces(std::wstring(buf.data()));
}

struct BookmarkCollector {
    FPDF_DOCUMENT doc = nullptr;
    int pageCount = 0;
    std::vector<TocEntry>* toc = nullptr;

    void Walk(FPDF_BOOKMARK first, int level) {
        if (level > 6 || static_cast<int>(toc->size()) >= 3000) {
            return;
        }
        for (FPDF_BOOKMARK bm = first; bm != nullptr && static_cast<int>(toc->size()) < 3000;
             bm = FPDFBookmark_GetNextSibling(doc, bm)) {
            FPDF_DEST dest = FPDFBookmark_GetDest(doc, bm);
            if (dest == nullptr) {
                FPDF_ACTION action = FPDFBookmark_GetAction(bm);
                if (action != nullptr) {
                    dest = FPDFAction_GetDest(doc, action);
                }
            }
            if (dest != nullptr) {
                const int page = FPDFDest_GetDestPageIndex(doc, dest);
                if (page >= 0 && page < pageCount) {
                    TocEntry e;
                    e.title = BookmarkTitle(bm);
                    if (e.title.empty()) {
                        e.title = L"第 " + std::to_wstring(page + 1) + L" 页";
                    }
                    e.chapter = page;
                    e.block = 0;
                    e.level = level;
                    toc->push_back(std::move(e));
                }
            }
            Walk(FPDFBookmark_GetFirstChild(doc, bm), level + 1);
        }
    }
};

std::wstring PdfErrorMessage(unsigned long code) {
    switch (code) {
        case FPDF_ERR_SUCCESS:
            return L"未知错误";
        case FPDF_ERR_UNKNOWN:
            return L"PDFium 遇到未知错误";
        case FPDF_ERR_FILE:
            return L"文件无法打开或已损坏";
        case FPDF_ERR_FORMAT:
            return L"不是有效的 PDF 文件，或文件格式已损坏";
        case FPDF_ERR_PASSWORD:
            return L"PDF 已加密，需要输入密码才能打开";
        case FPDF_ERR_SECURITY:
            return L"PDF 使用了不支持的安全方案";
        case FPDF_ERR_PAGE:
            return L"PDF 页面内容损坏";
        default:
            return L"PDF 读取失败（错误码 " + std::to_wstring(code) + L"）";
    }
}

}  // namespace

bool ParsePdfFile(const std::wstring& path, Document& doc, std::wstring& error) {
    EnsurePdfium();
    doc.chapters.clear();
    doc.toc.clear();

    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path, bytes, &error)) {
        return false;
    }
    if (bytes.empty()) {
        error = L"PDF 文件为空";
        return false;
    }

    FPDF_DOCUMENT pdf = FPDF_LoadMemDocument64(bytes.data(), bytes.size(), nullptr);
    if (pdf == nullptr) {
        error = PdfErrorMessage(FPDF_GetLastError());
        return false;
    }

    const int pageCount = FPDF_GetPageCount(pdf);
    if (pageCount <= 0) {
        FPDF_CloseDocument(pdf);
        error = L"PDF 中没有页面";
        return false;
    }

    Document result;
    result.path = path;
    result.format = L"PDF";
    result.title = ReadPdfMetaText(pdf, "Title");
    if (result.title.empty()) {
        result.title = StemOf(path);
    }
    result.author = ReadPdfMetaText(pdf, "Author");
    result.chapters.reserve(static_cast<size_t>(pageCount));

    std::vector<PdfLine> lines;
    std::vector<PdfImageItem> pageImages;
    size_t pdfImageBytes = 0;
    int pdfImageCount = 0;
    for (int i = 0; i < pageCount; ++i) {
        FPDF_PAGE page = FPDF_LoadPage(pdf, i);
        if (page == nullptr) {
            Chapter ch;
            ch.title = L"第 " + std::to_wstring(i + 1) + L" 页";
            AddTextBlock(ch, BlockStyle::Body, L"（本页无法加载。）");
            result.chapters.push_back(std::move(ch));
            continue;
        }
        Chapter ch;
        ch.title = L"第 " + std::to_wstring(i + 1) + L" 页";
        const float pageW = FPDF_GetPageWidthF(page);
        const float pageH = FPDF_GetPageHeightF(page);
        FPDF_TEXTPAGE textPage = FPDFText_LoadPage(page);
        lines.clear();
        if (textPage != nullptr) {
            ExtractPageLines(textPage, lines);
            FPDFText_ClosePage(textPage);
        }
        if (lines.empty()) {
            // 没有可提取文字：渲染整页为图片（扫描页/纯图片页）。
            std::vector<uint8_t> pagePng;
            int pw = 0;
            int ph = 0;
            if (pdfImageCount < kPdfMaxImageCount && pdfImageBytes < kPdfMaxTotalImageBytes &&
                RenderPageToPng(page, pageW, pageH, pagePng, pw, ph) &&
                pdfImageBytes + pagePng.size() <= kPdfMaxTotalImageBytes) {
                pdfImageBytes += pagePng.size();
                ++pdfImageCount;
                Chapter tmp;
                Block& blk = AddImageBlock(tmp, path, L"");
                blk.imageBytes = std::move(pagePng);
                blk.imageWidth = pw;
                blk.imageHeight = ph;
                blk.imageKey = L"pdf:" + ToLower(path) + L"|p" + std::to_wstring(i) + L"|page";
                ch.blocks.push_back(std::move(tmp.blocks[0]));
            } else {
                AddTextBlock(ch, BlockStyle::Body, L"（本页没有可提取的文字，可能是扫描图片。）");
            }
        } else {
            ExtractPageImages(pdf, page, pageW, pageH, true, pageImages, pdfImageBytes, pdfImageCount);
            AddPageBlocks(lines, ch, pageImages, path, i);
        }
        FPDF_ClosePage(page);
        result.chapters.push_back(std::move(ch));
    }

    // 书签目录。
    BookmarkCollector collector;
    collector.doc = pdf;
    collector.pageCount = pageCount;
    collector.toc = &result.toc;
    collector.Walk(FPDFBookmark_GetFirstChild(pdf, nullptr), 0);
    FPDF_CloseDocument(pdf);

    // 用书签标题给页面命名（每页取第一个书签）。
    std::vector<std::wstring> pageTitles(static_cast<size_t>(pageCount));
    for (const auto& e : result.toc) {
        if (e.chapter >= 0 && e.chapter < pageCount && pageTitles[static_cast<size_t>(e.chapter)].empty()) {
            pageTitles[static_cast<size_t>(e.chapter)] = e.title;
        }
    }
    for (int i = 0; i < pageCount; ++i) {
        if (!pageTitles[static_cast<size_t>(i)].empty()) {
            result.chapters[static_cast<size_t>(i)].title = pageTitles[static_cast<size_t>(i)];
        }
    }

    // 没有任何书签时，用每页作为目录项（条目过多时给侧栏滚动使用）。
    if (result.toc.empty()) {
        for (int i = 0; i < pageCount; ++i) {
            TocEntry e;
            e.title = L"第 " + std::to_wstring(i + 1) + L" 页";
            e.chapter = i;
            e.block = 0;
            e.level = 0;
            result.toc.push_back(std::move(e));
        }
    }

    FinalizeDocument(result, false);
    doc = std::move(result);
    return true;
}

}  // namespace bv