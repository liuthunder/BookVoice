#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace bv {

enum class BlockStyle : uint8_t {
    Body = 0,
    H1,
    H2,
    H3,
    H4,
    Quote,
    Code,
    ListItem,
    Rule,
    Image,  // 图片块：plain 为空，不参与朗读；图片数据见 imageBytes
};

enum InlineFlag : uint8_t {
    kInlineBold = 1,
    kInlineItalic = 2,
    kInlineCode = 4,
    kInlineUnderline = 8,
};

struct InlineRun {
    std::wstring text;
    uint8_t flags = 0;
};

struct Block {
    BlockStyle style = BlockStyle::Body;
    std::vector<InlineRun> runs;
    std::wstring plain;
    int docStart = 0;  // 在整本书扁平文本中的起始偏移
    int level = 0;     // 列表缩进级别等
    // 图片块专用（BlockStyle::Image）：imageBytes 为已加载的图片字节或 PDF 渲染出的 PNG。
    std::wstring imageSrc;            // 原始/解析后的图片地址
    std::wstring imageAlt;            // 替代文字
    std::wstring imageKey;            // 位图缓存键（文档内唯一）
    std::vector<uint8_t> imageBytes;  // WIC 可解码的图片文件字节
    int imageWidth = 0;               // 像素宽度（解码成功时 > 0）
    int imageHeight = 0;              // 像素高度
};

struct Chapter {
    std::wstring title;
    std::vector<Block> blocks;
    int docStart = 0;
    bool placeholder = false;  // PDF 分批加载时尚未解析的页占位（解析完成后置 false）
};

struct TocEntry {
    std::wstring title;
    int chapter = 0;
    int block = 0;
    int level = 0;
};

struct Document {
    std::wstring path;
    std::wstring title;
    std::wstring author;
    std::wstring format;  // PDF / EPUB / TXT / Markdown
    std::vector<Chapter> chapters;
    std::vector<TocEntry> toc;
    int totalChars = 0;
    bool loading = false;  // 后台仍在继续解析剩余页面

    bool IsOpen() const { return !chapters.empty(); }
};

// 结构块构造与收尾（计算偏移、补全目录）。
void AddTextBlock(Chapter& chapter, BlockStyle style, std::wstring text, int level = 0);
void AddRunsBlock(Chapter& chapter, BlockStyle style, std::vector<InlineRun> runs, int level = 0);
// 追加一个图片块（此时仅记录来源与替代文字，字节由各格式解析器随后填充）。
Block& AddImageBlock(Chapter& chapter, std::wstring src, std::wstring alt = L"");
// 给图片块装载已编码的图片字节（若 WIC 能解码则记录像素尺寸并返回 true）。
bool SetImageBlockBytes(Block& block, std::vector<uint8_t> bytes);
void FinalizeDocument(Document& doc, bool rebuildToc = false);
void SplitOversizedChapters(Document& doc, int softLimit = 8000, int hardLimit = 16000);
// 重新计算各块/章节的 docStart 与 totalChars（跳过占位章节，不删除任何章节）。
void RecountDocumentChars(Document& doc);

// 按扩展名加载电子书。
bool LoadDocumentFile(const std::wstring& path, Document& doc, std::wstring& error);

// 各格式解析入口（单元测试直接调用）。
bool ParseTxtBytes(const std::vector<uint8_t>& bytes, Document& doc, std::wstring& error);
bool ParseTxtFile(const std::wstring& path, Document& doc, std::wstring& error);
bool ParseMarkdownText(const std::wstring& text, Document& doc, std::wstring& error);
bool ParseMarkdownFile(const std::wstring& path, Document& doc, std::wstring& error);
bool ParseEpubFile(const std::wstring& path, Document& doc, std::wstring& error);
bool ParsePdfFile(const std::wstring& path, Document& doc, std::wstring& error);

// PDF 分批解析的一批结果：pageIndices[i] 页解析为 chapters[i]。
struct PdfPageBatch {
    std::vector<int> pageIndices;
    std::vector<Chapter> chapters;
    bool done = false;
    std::wstring error;
};

// 把一批 PDF 页面解析结果填入 doc 对应的占位章节（保留原有页标题）；返回是否有页面被填充。
bool ApplyPdfPageBatch(Document& doc, const PdfPageBatch& batch);

// PDF 渐进加载器：Begin 同步解析前几页（以及可选 focusPage 附近几页）后立即返回，
// 剩余页面由后台线程反复调用 NextBatch 逐批解析；解析页面的 PDFium 调用始终串行。
class PdfProgressiveLoader {
 public:
    PdfProgressiveLoader();
    ~PdfProgressiveLoader();
    PdfProgressiveLoader(const PdfProgressiveLoader&) = delete;
    PdfProgressiveLoader& operator=(const PdfProgressiveLoader&) = delete;

    // 打开 PDF，生成带全部页面占位章节与完整目录的 doc；同步解析前 initialPages 页，
    // 若 focusPage 超出该前缀范围则额外解析 focusPage 附近 initialPages 页。
    bool Begin(const std::wstring& path, int initialPages, int focusPage, Document& doc, bool& hasMore,
               std::wstring& error);

    // 后台线程调用：顺序解析接下来的最多 maxPages 个尚未加载的页面。
    // 返回 false 表示已取消；否则 batch.done 表示全部页面已加载并已关闭 PDF。
    bool NextBatch(int maxPages, PdfPageBatch& batch);

    // 任意线程调用：请求取消后台解析。
    void Cancel();

 private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// 朗读分句。
struct Utterance {
    int chapter = 0;
    int block = 0;
    int start = 0;    // 在所在段落 plain 中的偏移
    int len = 0;
    int docStart = 0;  // 整本书扁平偏移
};
std::vector<Utterance> BuildUtterances(const Document& doc);

// 把一段正文拆成适合 TTS 的短句。
void SplitSentences(const std::wstring& text, std::vector<std::pair<int, int>>& out);

// Markdown / HTML 解析入口，供 EPUB 与测试使用。
struct HtmlAnchor {
    std::wstring name;
    int block = 0;
};
void ParseHtmlToBlocks(const std::wstring& html, Chapter& chapter, std::vector<HtmlAnchor>* anchors = nullptr,
                       std::wstring* htmlTitle = nullptr);
void ParseMarkdownIntoBlocks(const std::wstring& text, std::vector<Block>& blocks);

}  // namespace bv