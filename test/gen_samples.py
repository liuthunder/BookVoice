# -*- coding: utf-8 -*-
"""生成 BookVoice 回归测试用的样本文件（TXT / Markdown / HTML / EPUB / PDF 源页）。"""
import os
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SAMPLES = os.path.join(ROOT, "samples")
os.makedirs(SAMPLES, exist_ok=True)


def write_text(name, text, encoding="utf-8"):
    path = os.path.join(SAMPLES, name)
    data = text.encode(encoding)
    if encoding == "utf-8":
        data = b"\xef\xbb\xbf" + data
    with open(path, "wb") as f:
        f.write(data)
    return path


def make_txt():
    txt = (
        "楔子\r\n"
        "这是楔子部分，用来测试没有章节标题时的开头内容。\r\n"
        "\r\n"
        "第一章 启程\r\n"
        "　　清晨的阳光照进窗台，林舟合上手里的书，准备出发。\r\n"
        "　　“今天天气不错。”他自言自语道。\r\n"
        "　　他沿着河边走了很久，\r\n"
        "直到看见远处的灯塔。\r\n"
        "\r\n"
        "第二段开始了，这一行前面有空行，所以应当是新的段落。\r\n"
        "\r\n"
        "第二章 灯塔\r\n"
        "　　灯塔下站着一位老人，老人递给他一把钥匙。\r\n"
        "　　“拿着它，你会用得上。”\r\n"
        "\r\n"
        "第三章 尾声\r\n"
        "　　故事到此结束。\r\n"
    )
    write_text("sample.txt", txt, "utf-8")
    write_text("sample_gbk.txt", txt, "gbk")


def make_md():
    md = """# 第一章 听书入门

BookVoice 是一个 **本地电子书朗读阅读器**，支持 *PDF*、EPUB、TXT 和 `Markdown`。
同一段里的换行会被合并。

> 双击正文可以从该处开始朗读。
> 全局快捷键是 Ctrl+Alt+Space。

## 常见操作

- 打开文件：`Ctrl+O`
- 显示或隐藏目录：`Tab`
- 调整字号：`Ctrl` + 鼠标滚轮
  1. 放大
  2. 缩小

```cpp
int main() {
    return 0;
}
```

| 格式 | 说明 |
| --- | --- |
| PDF | 提取文字重排 |
| EPUB | 按章节阅读 |

---

## 第二章 快捷键

| 按键 | 作用 |
| --- | --- |
| `Ctrl+Alt+Space` | 开始、暂停或继续朗读 |
| `Ctrl+Alt+S` | 停止朗读 |

Setext 标题
------------

这是 Setext 标题下面的段落，包含 [链接文字](https://example.com) 与公式 `a^2 + b^2 = c^2`。

### 小结

朗读引擎使用 Windows 自带的 SAPI 语音。
"""
    write_text("sample.md", md, "utf-8")


def make_pdf_html():
    html = """<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<title>BookVoice PDF 测试</title>
<style>
  @page { size: A4; margin: 24mm 20mm; }
  body { font-family: "Microsoft YaHei", "SimSun", sans-serif; font-size: 12pt; line-height: 1.8; }
  h1 { font-size: 20pt; }
  .page { page-break-before: always; }
</style>
</head>
<body>
  <h1>BookVoice PDF 测试文档</h1>
  <p>这是一份用于验证 PDF 文字提取与重排效果的中文段落。第一页包含中文和 English words，以及标点符号：逗号、句号、问号？</p>
  <p>第二段用来检查段落合并逻辑。如果一行写满之后自动换行，下一行应当接在上一行后面而不另起一段，这样重排后阅读体验才自然。我们需要足够长的文字来触发自动换行，所以这里再补充一些内容。</p>
  <ul>
    <li>列表项一：打开 PDF 文件</li>
    <li>列表项二：浏览并朗读</li>
  </ul>
  <div class="page">
    <h1>第二页 章节标题</h1>
    <p>第二页的正文内容。Global hotkey Ctrl+Alt+Space toggles reading, and Ctrl+Alt+S stops it.</p>
    <p>最后一页用于确认多页文档能够按页分章，并且目录里能看到两页。</p>
  </div>
</body>
</html>
"""
    path = os.path.join(SAMPLES, "sample_pdf.html")
    with open(path, "w", encoding="utf-8") as f:
        f.write(html)
    return path


def make_epub():
    path = os.path.join(SAMPLES, "sample.epub")
    container = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>
"""
    opf = """<?xml version="1.0" encoding="utf-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="3.0" unique-identifier="uid">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:identifier id="uid">urn:uuid:bookvoice-test-0001</dc:identifier>
    <dc:title>BookVoice 测试书</dc:title>
    <dc:creator>测试作者</dc:creator>
    <dc:language>zh-CN</dc:language>
  </metadata>
  <manifest>
    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>
    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
    <item id="ch1" href="text/ch1.xhtml" media-type="application/xhtml+xml"/>
    <item id="ch2" href="text/ch2.xhtml" media-type="application/xhtml+xml"/>
    <item id="ch3" href="text/ch3.xhtml" media-type="application/xhtml+xml"/>
  </manifest>
  <spine toc="ncx">
    <itemref idref="ch1"/>
    <itemref idref="ch2"/>
    <itemref idref="ch3"/>
  </spine>
</package>
"""
    nav = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<head><title>目录</title></head>
<body>
  <nav epub:type="toc" id="toc">
    <h1>目录</h1>
    <ol>
      <li><a href="text/ch1.xhtml">第一章 启程</a></li>
      <li><a href="text/ch2.xhtml">第二章 测试</a>
        <ol>
          <li><a href="text/ch2.xhtml#sec2">第二节 嵌套锚点</a></li>
        </ol>
      </li>
      <li><a href="text/ch3.xhtml">第三章 结束</a></li>
    </ol>
  </nav>
</body>
</html>
"""
    ncx = """<?xml version="1.0" encoding="utf-8"?>
<ncx xmlns="http://www.daisy.org/z3986/2005/ncx/" version="2005-1">
  <head><meta name="dtb:uid" content="urn:uuid:bookvoice-test-0001"/></head>
  <docTitle><text>BookVoice 测试书</text></docTitle>
  <navMap>
    <navPoint id="n1" playOrder="1"><navLabel><text>第一章 启程</text></navLabel><content src="text/ch1.xhtml"/></navPoint>
    <navPoint id="n2" playOrder="2"><navLabel><text>第二章 测试</text></navLabel><content src="text/ch2.xhtml"/>
      <navPoint id="n2a" playOrder="3"><navLabel><text>第二节 嵌套锚点</text></navLabel><content src="text/ch2.xhtml#sec2"/></navPoint>
    </navPoint>
    <navPoint id="n3" playOrder="4"><navLabel><text>第三章 结束</text></navLabel><content src="text/ch3.xhtml"/></navPoint>
  </navMap>
</ncx>
"""
    ch1 = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml">
<head><title>第一章 启程</title><style>p{margin:0}</style></head>
<body>
  <h1 id="c1">第一章 启程</h1>
  <p>清晨的阳光照进窗台，林舟合上手里的书，准备出发。他带上了 <strong>指南针</strong> 和 <em>地图</em>，还有一台写着 <code>BookVoice</code> 的设备。</p>
  <p>“今天天气不错。”他自言自语道。<br/>他沿着河边走了很久，直到看见远处的灯塔。</p>
  <blockquote><p>灯塔是方向的象征。</p></blockquote>
  <ul><li>第一件事：整理行囊</li><li>第二件事：确认路线</li></ul>
  <pre>line one
  line two</pre>
  <script>document.write("不应出现");</script>
</body>
</html>
"""
    ch2 = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml">
<head><title>第二章 测试</title></head>
<body>
  <h1>第二章 测试</h1>
  <p>这一章用来测试锚点跳转与多级目录。</p>
  <h2 id="sec2">第二节 嵌套锚点</h2>
  <p>点击目录里的“第二节 嵌套锚点”应当直接滚动到这一段。</p>
  <p>English   words   keep   single   spaces, 中文 之间 不 加 空格。</p>
</body>
</html>
"""
    ch3 = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml">
<head><title>第三章 结束</title></head>
<body>
  <h1>第三章 结束</h1>
  <p>故事到此结束，感谢阅读。</p>
</body>
</html>
"""
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", container)
        z.writestr("OEBPS/content.opf", opf)
        z.writestr("OEBPS/nav.xhtml", nav)
        z.writestr("OEBPS/toc.ncx", ncx)
        z.writestr("OEBPS/text/ch1.xhtml", ch1)
        z.writestr("OEBPS/text/ch2.xhtml", ch2)
        z.writestr("OEBPS/text/ch3.xhtml", ch3)

    # 再生成一个只有 NCX、没有 EPUB3 nav 的样本，用于覆盖 EPUB2 目录解析。
    opf2 = opf.replace('    <item id="nav" href="nav.xhtml" media-type="application/xhtml+xml" properties="nav"/>\n', "")
    nav2 = nav.replace('properties="nav"', '')
    path2 = os.path.join(SAMPLES, "sample_ncx.epub")
    with zipfile.ZipFile(path2, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
        z.writestr("META-INF/container.xml", container)
        z.writestr("OEBPS/content.opf", opf2)
        z.writestr("OEBPS/toc.ncx", ncx)
        z.writestr("OEBPS/text/ch1.xhtml", ch1)
        z.writestr("OEBPS/text/ch2.xhtml", ch2)
        z.writestr("OEBPS/text/ch3.xhtml", ch3)


if __name__ == "__main__":
    make_txt()
    make_md()
    make_pdf_html()
    make_epub()
    print("samples generated in", SAMPLES)