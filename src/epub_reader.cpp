#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "miniz.h"

#include "document.h"
#include "image_util.h"
#include "util.h"

namespace bv {

namespace {

std::string NormalizeZipName(const std::string& raw) {
    std::string s = raw;
    for (auto& c : s) {
        if (c == '\\') {
            c = '/';
        }
    }
    // 去掉开头的 "./" 和 "/"。
    while (StartsWith(Utf8ToWide(s), L"./")) {
        s.erase(0, 2);
    }
    while (!s.empty() && s[0] == '/') {
        s.erase(0, 1);
    }
    return s;
}

int HexVal(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

std::string PercentDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = HexVal(s[i + 1]);
            const int lo = HexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string DirName(const std::string& path) {
    const size_t pos = path.find_last_of('/');
    return pos == std::string::npos ? std::string() : path.substr(0, pos + 1);
}

// 把相对 href 解析为相对 zip 根目录的路径（已去掉 #fragment 与 ?query）。
std::string ResolveHref(const std::string& baseDir, const std::string& href, std::string* fragmentOut) {
    std::string h = href;
    if (fragmentOut != nullptr) {
        fragmentOut->clear();
    }
    const size_t hash = h.find('#');
    if (hash != std::string::npos) {
        if (fragmentOut != nullptr) {
            *fragmentOut = PercentDecode(h.substr(hash + 1));
        }
        h = h.substr(0, hash);
    }
    const size_t query = h.find('?');
    if (query != std::string::npos) {
        h = h.substr(0, query);
    }
    h = PercentDecode(h);
    std::string combined;
    if (!h.empty() && h[0] == '/') {
        combined = h.substr(1);
    } else {
        combined = baseDir + h;
    }
    // 规范化 . 和 ..
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= combined.size()) {
        const size_t slash = combined.find('/', start);
        const std::string seg = combined.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (seg == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(seg);
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    std::string result;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            result.push_back('/');
        }
        result += parts[i];
    }
    return result;
}

struct ZipReader {
    mz_zip_archive zip{};
    bool open = false;
    std::map<std::string, mz_uint> index;
    std::map<std::string, mz_uint> lowerIndex;

    ~ZipReader() { Close(); }

    bool Open(const std::vector<uint8_t>& bytes) {
        if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
            return false;
        }
        open = true;
        const mz_uint count = mz_zip_reader_get_num_files(&zip);
        for (mz_uint i = 0; i < count; ++i) {
            mz_zip_archive_file_stat st{};
            if (!mz_zip_reader_file_stat(&zip, i, &st)) {
                continue;
            }
            std::string name = NormalizeZipName(st.m_filename);
            if (st.m_is_directory || name.empty()) {
                continue;
            }
            index[name] = i;
            lowerIndex[ToLower(Utf8ToWide(name)).empty() ? name : WideToUtf8(ToLower(Utf8ToWide(name)))] = i;
        }
        return true;
    }

    void Close() {
        if (open) {
            mz_zip_reader_end(&zip);
            open = false;
        }
        index.clear();
        lowerIndex.clear();
    }

    bool Read(const std::string& rawPath, std::vector<uint8_t>& out) {
        out.clear();
        auto it = index.find(NormalizeZipName(rawPath));
        if (it == index.end()) {
            const std::string lower = WideToUtf8(ToLower(Utf8ToWide(NormalizeZipName(rawPath))));
            it = lowerIndex.find(lower);
            if (it == lowerIndex.end()) {
                return false;
            }
        }
        mz_zip_archive_file_stat st{};
        if (!mz_zip_reader_file_stat(&zip, it->second, &st)) {
            return false;
        }
        out.resize(static_cast<size_t>(st.m_uncomp_size));
        if (!out.empty() && !mz_zip_reader_extract_to_mem(&zip, it->second, out.data(), out.size(), 0)) {
            out.clear();
            return false;
        }
        return true;
    }

    bool ReadText(const std::string& path, std::wstring& text) {
        std::vector<uint8_t> bytes;
        if (!Read(path, bytes)) {
            return false;
        }
        text = DecodeTextBytes(bytes);
        return true;
    }

    bool Exists(const std::string& path) const {
        return index.find(NormalizeZipName(path)) != index.end();
    }
};

struct XmlAttr {
    std::wstring name;
    std::wstring value;
};

struct RawTag {
    std::wstring name;  // 小写、去命名空间前缀
    bool closing = false;
    bool selfClosing = false;
    std::vector<XmlAttr> attrs;
    size_t start = 0;  // '<' 的位置
    size_t end = 0;    // '>' 之后的位置

    const std::wstring* Attr(const wchar_t* key) const {
        for (const auto& a : attrs) {
            if (a.name == key) {
                return &a.value;
            }
        }
        return nullptr;
    }
};

size_t FindTagClose(const std::wstring& s, size_t from) {
    wchar_t quote = 0;
    for (size_t i = from; i < s.size(); ++i) {
        const wchar_t c = s[i];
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

bool ParseRawTag(const std::wstring& s, size_t lt, size_t gt, RawTag& tag) {
    const std::wstring inner = s.substr(lt + 1, gt - lt - 1);
    size_t i = 0;
    const size_t n = inner.size();
    while (i < n && IsSpaceChar(inner[i])) {
        ++i;
    }
    if (i < n && inner[i] == L'/') {
        tag.closing = true;
        ++i;
    }
    if (i < n && (inner[i] == L'!' || inner[i] == L'?')) {
        return false;
    }
    const size_t nameStart = i;
    while (i < n && !IsSpaceChar(inner[i]) && inner[i] != L'/' && inner[i] != L'>') {
        ++i;
    }
    if (i == nameStart) {
        return false;
    }
    std::wstring name = inner.substr(nameStart, i - nameStart);
    for (auto& c : name) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    const size_t colon = name.rfind(L':');
    tag.name = colon == std::wstring::npos ? name : name.substr(colon + 1);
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
        const size_t aStart = i;
        while (i < n && !IsSpaceChar(inner[i]) && inner[i] != L'=' && inner[i] != L'/') {
            ++i;
        }
        if (i == aStart) {
            ++i;
            continue;
        }
        std::wstring aName = inner.substr(aStart, i - aStart);
        for (auto& c : aName) {
            if (c >= L'A' && c <= L'Z') {
                c = static_cast<wchar_t>(c - L'A' + L'a');
            }
        }
        const size_t ac = aName.rfind(L':');
        if (ac != std::wstring::npos) {
            aName = aName.substr(ac + 1);
        }
        while (i < n && IsSpaceChar(inner[i])) {
            ++i;
        }
        std::wstring aValue;
        if (i < n && inner[i] == L'=') {
            ++i;
            while (i < n && IsSpaceChar(inner[i])) {
                ++i;
            }
            if (i < n && (inner[i] == L'"' || inner[i] == L'\'')) {
                const wchar_t q = inner[i++];
                const size_t vs = i;
                while (i < n && inner[i] != q) {
                    ++i;
                }
                aValue = DecodeEntities(inner.substr(vs, i - vs));
                if (i < n) {
                    ++i;
                }
            } else {
                const size_t vs = i;
                while (i < n && !IsSpaceChar(inner[i])) {
                    ++i;
                }
                aValue = DecodeEntities(inner.substr(vs, i - vs));
            }
        }
        tag.attrs.push_back(XmlAttr{std::move(aName), std::move(aValue)});
    }
    return true;
}

// 顺序扫描 XML/HTML 中的所有标签。
template <typename Fn>
void ForEachTag(const std::wstring& s, Fn fn) {
    size_t pos = 0;
    while (pos < s.size()) {
        const size_t lt = s.find(L'<', pos);
        if (lt == std::wstring::npos) {
            break;
        }
        if (s.compare(lt, 4, L"<!--") == 0) {
            const size_t e = s.find(L"-->", lt + 4);
            pos = (e == std::wstring::npos) ? s.size() : e + 3;
            continue;
        }
        if (lt + 1 < s.size() && (s[lt + 1] == L'!' || s[lt + 1] == L'?')) {
            const size_t e = s.find(L'>', lt + 2);
            pos = (e == std::wstring::npos) ? s.size() : e + 1;
            continue;
        }
        const size_t gt = FindTagClose(s, lt + 1);
        if (gt == std::wstring::npos) {
            break;
        }
        RawTag tag;
        tag.start = lt;
        tag.end = gt + 1;
        if (ParseRawTag(s, lt, gt, tag)) {
            if (fn(tag)) {
                pos = tag.end;
                break;  // 调用方要求提前结束，把当前位置放在 pos 由调用方处理
            }
        }
        pos = gt + 1;
    }
}

std::wstring TextBetweenTags(const std::wstring& s, size_t from, size_t to) {
    if (to <= from) {
        return {};
    }
    return CollapseSpaces(StripTags(s.substr(from, to - from)));
}

// 在 XML 中找指定局部名元素的文本内容（取第一个）。
std::wstring FindElementText(const std::wstring& xml, const std::wstring& localName) {
    std::wstring result;
    bool found = false;
    size_t contentStart = 0;
    ForEachTag(xml, [&](const RawTag& tag) {
        if (found) {
            if (tag.closing && tag.name == localName) {
                result = CollapseSpaces(StripTags(xml.substr(contentStart, tag.start - contentStart)));
                return true;
            }
            return false;
        }
        if (!tag.closing && tag.name == localName && !tag.selfClosing) {
            found = true;
            contentStart = tag.end;
        }
        return false;
    });
    return result;
}

struct ManifestItem {
    std::string id;
    std::string hrefRaw;
    std::string path;  // 相对 zip 根目录
    std::string mediaType;
    std::wstring properties;
};

struct SpineItem {
    std::string idref;
    bool linear = true;
};

struct RawTocEntry {
    std::wstring title;
    std::string path;
    std::string fragment;
    int level = 0;
};

struct EpubChapterInfo {
    std::string path;
    std::vector<HtmlAnchor> anchors;
};

void ParseNavToc(const std::wstring& html, const std::string& baseDir, std::vector<RawTocEntry>& out) {
    bool inNav = false;
    int navDepth = 0;
    int olDepth = 0;
    bool navIsToc = true;  // 没写 type 的 <nav> 也当作目录
    bool inAnchor = false;
    bool inLiLabel = false;
    std::wstring anchorHref;
    std::wstring anchorText;
    std::wstring pendingLabel;
    std::vector<RawTocEntry> collected;

    size_t pos = 0;
    while (pos < html.size()) {
        const size_t lt = html.find(L'<', pos);
        if (lt == std::wstring::npos) {
            break;
        }
        const size_t gt = FindTagClose(html, lt + 1);
        if (gt == std::wstring::npos) {
            break;
        }
        RawTag tag;
        const bool ok = ParseRawTag(html, lt, gt, tag);

        // 标签之间的文本。
        if (lt > pos) {
            const std::wstring text = DecodeEntities(html.substr(pos, lt - pos));
            if (inAnchor) {
                anchorText += text;
            } else if (inLiLabel) {
                pendingLabel += text;
            }
        }
        pos = gt + 1;
        if (!ok) {
            continue;
        }

        if (!tag.closing && tag.name == L"nav") {
            inNav = true;
            navDepth = 1;
            olDepth = 0;
            navIsToc = true;
            if (const std::wstring* type = tag.Attr(L"type")) {
                navIsToc = (ToLower(*type).find(L"toc") != std::wstring::npos);
            } else if (const std::wstring* role = tag.Attr(L"role")) {
                navIsToc = (ToLower(*role).find(L"doc-toc") != std::wstring::npos);
            }
            continue;
        }
        if (inNav) {
            if (tag.name == L"nav" && tag.closing) {
                --navDepth;
                if (navDepth <= 0) {
                    inNav = false;
                    break;  // 只取第一个 <nav> 目录
                }
                continue;
            }
            if (!navIsToc) {
                continue;
            }
            if (!tag.closing && tag.name == L"ol") {
                ++olDepth;
            } else if (tag.closing && tag.name == L"ol") {
                olDepth = std::max(0, olDepth - 1);
            } else if (!tag.closing && tag.name == L"a") {
                inAnchor = true;
                anchorText.clear();
                anchorHref = tag.Attr(L"href") ? *tag.Attr(L"href") : L"";
            } else if (tag.closing && tag.name == L"a" && inAnchor) {
                inAnchor = false;
                const std::wstring title = CollapseSpaces(anchorText);
                if (!title.empty() && !anchorHref.empty()) {
                    RawTocEntry e;
                    e.title = title;
                    e.level = std::max(0, olDepth - 1);
                    e.path = ResolveHref(baseDir, WideToUtf8(anchorHref), &e.fragment);
                    collected.push_back(std::move(e));
                }
            } else if (!tag.closing && tag.name == L"span") {
                if (const std::wstring* cls = tag.Attr(L"class")) {
                    if (ToLower(*cls).find(L"label") != std::wstring::npos) {
                        inLiLabel = true;
                        pendingLabel.clear();
                    }
                }
            } else if (tag.closing && tag.name == L"span" && inLiLabel) {
                inLiLabel = false;
            }
            continue;
        }
    }

    // 若目录里使用了 <span class="label"> 分组标题、而链接在后面的 <ol> 里，这里简单处理：只保留链接条目。
    for (auto& e : collected) {
        out.push_back(std::move(e));
    }
}

void ParseNcxToc(const std::wstring& xml, const std::string& baseDir, std::vector<RawTocEntry>& out) {
    int navDepth = 0;
    bool inText = false;
    std::wstring textBuf;
    std::wstring lastText;

    size_t pos = 0;
    while (pos < xml.size()) {
        const size_t lt = xml.find(L'<', pos);
        if (lt == std::wstring::npos) {
            break;
        }
        const size_t gt = FindTagClose(xml, lt + 1);
        if (gt == std::wstring::npos) {
            break;
        }
        if (lt > pos && inText) {
            textBuf += DecodeEntities(xml.substr(pos, lt - pos));
        }
        RawTag tag;
        const bool ok = ParseRawTag(xml, lt, gt, tag);
        pos = gt + 1;
        if (!ok) {
            continue;
        }
        if (tag.name == L"navpoint") {
            if (tag.closing) {
                --navDepth;
            } else {
                ++navDepth;
            }
        } else if (!tag.closing && tag.name == L"text" && !tag.selfClosing) {
            inText = true;
            textBuf.clear();
        } else if (tag.closing && tag.name == L"text" && inText) {
            inText = false;
            lastText = CollapseSpaces(textBuf);
        } else if (!tag.closing && tag.name == L"content") {
            const std::wstring* src = tag.Attr(L"src");
            if (src != nullptr && !lastText.empty()) {
                RawTocEntry e;
                e.title = lastText;
                e.level = std::max(0, navDepth - 1);
                e.path = ResolveHref(baseDir, WideToUtf8(*src), &e.fragment);
                out.push_back(std::move(e));
            }
        }
    }
}

std::string JoinPath(const std::string& dir, const std::string& rel) {
    if (dir.empty()) {
        return rel;
    }
    if (rel.empty()) {
        return dir;
    }
    return dir + rel;
}

bool LoadEpubDocument(const std::wstring& path, Document& doc, std::wstring& error) {
    std::vector<uint8_t> fileBytes;
    if (!ReadFileBytes(path, fileBytes, &error)) {
        return false;
    }
    ZipReader zip;
    if (!zip.Open(fileBytes)) {
        error = L"无法解析 EPUB（不是有效的 ZIP 压缩包）";
        return false;
    }

    // 1. container.xml → OPF 路径。
    std::wstring containerXml;
    if (!zip.ReadText("META-INF/container.xml", containerXml)) {
        error = L"EPUB 缺少 META-INF/container.xml";
        return false;
    }
    std::wstring opfPathW;
    ForEachTag(containerXml, [&](const RawTag& tag) {
        if (!tag.closing && tag.name == L"rootfile") {
            if (const std::wstring* fp = tag.Attr(L"full-path")) {
                opfPathW = *fp;
                return true;
            }
        }
        return false;
    });
    if (opfPathW.empty()) {
        error = L"EPUB 的 container.xml 中没有找到 rootfile";
        return false;
    }
    const std::string opfPath = NormalizeZipName(WideToUtf8(opfPathW));
    const std::string opfDir = DirName(opfPath);

    std::wstring opf;
    if (!zip.ReadText(opfPath, opf)) {
        error = L"EPUB 中找不到内容清单文件：" + Utf8ToWide(opfPath);
        return false;
    }

    // 2. metadata。
    doc.title = FindElementText(opf, L"title");
    doc.author = FindElementText(opf, L"creator");

    // 3. manifest / spine。
    std::map<std::string, ManifestItem> manifest;
    std::vector<SpineItem> spine;
    std::string spineTocId;
    {
        bool inManifest = false;
        bool inSpine = false;
        ForEachTag(opf, [&](const RawTag& tag) {
            if (!tag.closing && tag.name == L"manifest") {
                inManifest = true;
            } else if (tag.closing && tag.name == L"manifest") {
                inManifest = false;
            } else if (!tag.closing && tag.name == L"spine") {
                inSpine = true;
                if (const std::wstring* toc = tag.Attr(L"toc")) {
                    spineTocId = WideToUtf8(*toc);
                }
                if (tag.selfClosing) {
                    inSpine = false;
                }
            } else if (tag.closing && tag.name == L"spine") {
                inSpine = false;
            } else if (inManifest && !tag.closing && tag.name == L"item") {
                ManifestItem item;
                if (const std::wstring* id = tag.Attr(L"id")) {
                    item.id = WideToUtf8(*id);
                }
                if (const std::wstring* href = tag.Attr(L"href")) {
                    item.hrefRaw = WideToUtf8(*href);
                    std::string frac;
                    item.path = ResolveHref(opfDir, item.hrefRaw, &frac);
                }
                if (const std::wstring* mt = tag.Attr(L"media-type")) {
                    std::string mediaLower = WideToUtf8(*mt);
                    for (auto& c : mediaLower) {
                        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
                    }
                    item.mediaType = mediaLower;
                }
                if (const std::wstring* props = tag.Attr(L"properties")) {
                    item.properties = ToLower(*props);
                }
                manifest[item.id] = std::move(item);
            } else if (inSpine && !tag.closing && tag.name == L"itemref") {
                SpineItem si;
                if (const std::wstring* idref = tag.Attr(L"idref")) {
                    si.idref = WideToUtf8(*idref);
                }
                if (const std::wstring* linear = tag.Attr(L"linear")) {
                    si.linear = (ToLower(*linear) != L"no");
                }
                spine.push_back(std::move(si));
            }
            return false;
        });
    }
    if (spine.empty()) {
        error = L"EPUB 的 spine 为空，无法读取正文";
        return false;
    }

    // 4. 按 spine 顺序解析每个 XHTML 文档。
    struct ChapterTemp {
        std::string path;
        Chapter chapter;
        std::vector<HtmlAnchor> anchors;
        std::wstring firstHeading;
    };
    std::vector<ChapterTemp> chapters;
    std::map<std::string, int> pathToChapter;  // 小写路径 → 章节下标

    auto LowerAscii = [](std::string s) {
        for (auto& c : s) {
            if (c >= 'A' && c <= 'Z') {
                c = static_cast<char>(c - 'A' + 'a');
            }
        }
        return s;
    };

    for (const SpineItem& si : spine) {
        auto it = manifest.find(si.idref);
        if (it == manifest.end()) {
            continue;
        }
        const ManifestItem& item = it->second;
        const bool isHtml = item.mediaType.find("html") != std::string::npos || item.mediaType.find("xml") != std::string::npos ||
                            EndsWithNoCase(Utf8ToWide(item.path), L".xhtml") || EndsWithNoCase(Utf8ToWide(item.path), L".html") ||
                            EndsWithNoCase(Utf8ToWide(item.path), L".htm");
        const bool isNavDoc = item.properties.find(L"nav") != std::wstring::npos;
        if (!isHtml || isNavDoc) {
            continue;
        }
        if (!si.linear) {
            continue;
        }
        std::wstring xhtml;
        if (!zip.ReadText(item.path, xhtml)) {
            continue;
        }
        ChapterTemp temp;
        temp.path = item.path;
        std::wstring htmlTitle;
        ParseHtmlToBlocks(xhtml, temp.chapter, &temp.anchors, &htmlTitle);

        // 解析本章引用的图片：相对当前 XHTML 所在目录定位到 zip 内条目并读取字节。
        const std::string xhtmlDir = DirName(item.path);
        for (auto& b : temp.chapter.blocks) {
            if (b.style != BlockStyle::Image) {
                continue;
            }
            const std::wstring rawW = Trim(b.imageSrc);
            const std::wstring lower = ToLower(rawW);
            if (rawW.empty() || StartsWith(lower, L"http://") || StartsWith(lower, L"https://") ||
                StartsWith(lower, L"data:")) {
                b.imageKey = L"missing:" + Utf8ToWide(item.path) + L"|" + rawW;
                continue;
            }
            const std::string zipPath = ResolveHref(xhtmlDir, WideToUtf8(rawW), nullptr);
            std::vector<uint8_t> bytes;
            if (zip.Read(zipPath, bytes) && SetImageBlockBytes(b, std::move(bytes))) {
                b.imageSrc = Utf8ToWide(zipPath);
                b.imageKey = L"epub:" + ToLower(path) + L"|" + ToLower(Utf8ToWide(zipPath));
            } else {
                b.imageSrc = Utf8ToWide(zipPath);
                b.imageKey = L"missing:epub:" + Utf8ToWide(item.path) + L"|" + Utf8ToWide(zipPath);
            }
        }

        // 找第一个标题块，供章节命名使用。
        for (const auto& b : temp.chapter.blocks) {
            if (b.style == BlockStyle::H1 || b.style == BlockStyle::H2 || b.style == BlockStyle::H3 || b.style == BlockStyle::H4) {
                temp.firstHeading = b.plain;
                break;
            }
        }
        if (temp.chapter.blocks.empty()) {
            continue;
        }
        pathToChapter[LowerAscii(item.path)] = static_cast<int>(chapters.size());
        chapters.push_back(std::move(temp));
    }
    if (chapters.empty()) {
        error = L"EPUB 中没有可显示的正文内容";
        return false;
    }

    // 5. 目录：EPUB3 nav 优先，其次 EPUB2 NCX。
    std::vector<RawTocEntry> rawToc;
    const ManifestItem* navItem = nullptr;
    for (const auto& kv : manifest) {
        if (kv.second.properties.find(L"nav") != std::wstring::npos) {
            navItem = &kv.second;
            break;
        }
    }
    if (navItem != nullptr) {
        std::wstring navHtml;
        if (zip.ReadText(navItem->path, navHtml)) {
            // ParseNavToc 内部遇到非 nav 内容会提前 break，这里给它完整文档。
            std::vector<RawTocEntry> tmp;
            ParseNavToc(navHtml, DirName(navItem->path), tmp);
            rawToc = std::move(tmp);
        }
    }
    if (rawToc.empty() && !spineTocId.empty()) {
        auto ncxIt = manifest.find(spineTocId);
        if (ncxIt != manifest.end()) {
            std::wstring ncx;
            if (zip.ReadText(ncxIt->second.path, ncx)) {
                ParseNcxToc(ncx, DirName(ncxIt->second.path), rawToc);
            }
        }
    }
    // NCX 兜底：即使 spine 没写 toc 属性，也找 media-type 对应的 item。
    if (rawToc.empty()) {
        for (const auto& kv : manifest) {
            if (kv.second.mediaType.find("dtbncx") != std::string::npos) {
                std::wstring ncx;
                if (zip.ReadText(kv.second.path, ncx)) {
                    ParseNcxToc(ncx, DirName(kv.second.path), rawToc);
                }
                break;
            }
        }
    }

    // 6. 组装 Document。
    doc.chapters.reserve(chapters.size());
    for (auto& c : chapters) {
        doc.chapters.push_back(std::move(c.chapter));
    }
    std::vector<std::wstring> tocTitlesPerChapter(chapters.size());

    for (const auto& rt : rawToc) {
        auto it = pathToChapter.find(LowerAscii(rt.path));
        if (it == pathToChapter.end()) {
            continue;
        }
        TocEntry e;
        e.title = rt.title;
        e.chapter = it->second;
        e.level = rt.level;
        e.block = 0;
        if (!rt.fragment.empty()) {
            const std::wstring frag = Utf8ToWide(rt.fragment);
            for (const auto& a : chapters[static_cast<size_t>(e.chapter)].anchors) {
                if (a.name == frag) {
                    e.block = a.block;
                    break;
                }
            }
        }
        if (tocTitlesPerChapter[static_cast<size_t>(e.chapter)].empty()) {
            tocTitlesPerChapter[static_cast<size_t>(e.chapter)] = e.title;
        }
        doc.toc.push_back(std::move(e));
    }

    for (size_t i = 0; i < doc.chapters.size(); ++i) {
        const size_t ci = i;  // chapters 与 doc.chapters 一一对应
        if (!tocTitlesPerChapter[ci].empty()) {
            doc.chapters[i].title = tocTitlesPerChapter[ci];
        } else if (!chapters[ci].firstHeading.empty()) {
            doc.chapters[i].title = chapters[ci].firstHeading;
        } else {
            doc.chapters[i].title = L"第 " + std::to_wstring(i + 1) + L" 章";
        }
    }
    if (doc.toc.empty()) {
        for (size_t i = 0; i < doc.chapters.size(); ++i) {
            TocEntry e;
            e.title = doc.chapters[i].title;
            e.chapter = static_cast<int>(i);
            e.level = 0;
            doc.toc.push_back(std::move(e));
        }
    }
    if (doc.title.empty()) {
        doc.title = StemOf(path);
    }
    doc.format = L"EPUB";
    doc.path = path;
    FinalizeDocument(doc, false);
    return true;
}

}  // namespace

bool ParseEpubFile(const std::wstring& path, Document& doc, std::wstring& error) {
    doc.chapters.clear();
    doc.toc.clear();
    Document result;
    result.path = path;
    result.title = StemOf(path);
    if (!LoadEpubDocument(path, result, error)) {
        return false;
    }
    if (result.title.empty()) {
        result.title = StemOf(path);
    }
    doc = std::move(result);
    return true;
}

}  // namespace bv