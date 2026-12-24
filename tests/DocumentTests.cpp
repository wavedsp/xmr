/************************************************************************
 *
 *  xmr - Renderer Unit Tests
 *
 *  FILE:      tests/DocumentTests.cpp
 *
 *  PURPOSE:   Checks the Markdown model the reader is built on: rendered
 *             text, heading slugs, link targets, entity decoding, file
 *             encodings and URL decoding. Port of WinMR
 *             test/document_test.cpp.
 *
 *             WinMR proves its offsets by loading the RTF into a real
 *             RichEdit control. Here the text itself is the output, so the
 *             same checks compare each recorded code point offset against
 *             the text at that offset; a span off by one character fails.
 *
 *             Run by CTest as markdown_rendering.
 *
 *  Update:    2026.11 Created for xmr, port of WinMR
 *
 ************************************************************************/

#include "core/Highlight.h"
#include "core/Chapters.h"
#include "core/MdDocument.h"

#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace xmr::core;

/*****************************************************************************
 * require
 *
 * Throws on failure so main can report the message and return non-zero;
 * not assert, because the tests must fail the same way in a release build.
 *
 *****************************************************************************/
void require(bool condition, const std::string& message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool Contains(const std::string& text, const std::string& part)
{
    return text.find(part) != std::string::npos;
}

/*****************************************************************************
 * Slice
 *
 * The text between two code point offsets, the way a GtkTextBuffer would
 * hand it back for the same pair of iterators.
 *
 *****************************************************************************/
std::string Slice(const std::string& text, long start, long end)
{
    std::size_t byte = 0;
    long index = 0;
    std::size_t first = std::string::npos;
    while (byte <= text.size()) {
        if (index == start) {
            first = byte;
        }
        if (index == end) {
            return first == std::string::npos ? std::string() : text.substr(first, byte - first);
        }
        if (byte == text.size()) {
            break;
        }
        ++byte;
        while (byte < text.size() && (static_cast<unsigned char>(text[byte]) & 0xc0) == 0x80) {
            ++byte;
        }
        ++index;
    }
    throw std::runtime_error("offset past the end of the text");
}

// ===================== Rendering =====================

void TestFormatting()
{
    const auto document = RenderMarkdown(
        "# Hello **reader** &amp; `code`\n\n"
        "A [link](https://example.com/a?x=1&amp;y=2) and ~~deleted~~ text.\n\n"
        "| Name | Value |\n| --- | ---: |\n| alpha | **42** |\n\n"
        "## After table\n\n"
        "```cpp\nstd::string value = \"{\\\\}\";\n```\n\n"
        "- [x] Done\n- [ ] Next\n\n"
        "## After table\n\n"
        "### \xe4\xb8\xad\xe6\x96\x87 \xf0\x9f\x98\x80\n");
    require(document.headings.size() == 4, "Heading count");
    require(document.headings[0].title == "Hello reader & code", "Inline heading formatting");
    require(document.headings[1].slug == "after-table", "Heading slug");
    require(document.headings[2].slug == "after-table-1", "Duplicate heading slug");
    require(document.headings[3].slug == "\xe4\xb8\xad\xe6\x96\x87-\xf0\x9f\x98\x80", "CJK and emoji slug");
    require(document.links.size() == 1, "Link count");
    require(document.links[0].target == "https://example.com/a?x=1&y=2", "Link entity decoding");
    require(Contains(document.text, "\talpha\t42\n"), "Table row is tab separated");
    require(Contains(document.text, "After table"), "Content after table");
    require(Contains(document.text, "std::string value = \"{\\\\}\";"), "Literal code");
    require(Contains(document.text, "\u2611\tDone") && Contains(document.text, "\u2610\tNext"), "Task list markers");
    require(Contains(document.text, "\xe4\xb8\xad\xe6\x96\x87 \xf0\x9f\x98\x80"), "CJK and astral characters");
    require(document.length == CountCodePoints(document.text), "Length counts code points");
    require(document.tables.size() == 1 && document.tables[0].columns == 2, "Table columns");
    require(document.tables[0].align[1] == Align::Right, "Column alignment");
    require(document.tables[0].rows.size() == 2 && document.tables[0].rows[0].header &&
                !document.tables[0].rows[1].header,
            "Header row");
}

/*****************************************************************************
 * TestOffsets
 *
 * Every heading, link, span and table cell must land exactly on its text,
 * even after tables, inside list items, in nested links and after
 * characters that take several UTF-8 bytes or a surrogate pair elsewhere.
 *
 *****************************************************************************/
void TestOffsets()
{
    const auto placed = RenderMarkdown(
        "Intro \xf0\x9f\x98\x80 caf\xc3\xa9\n\n| A | B |\n| --- | --- |\n| 1 | 2 |\n| 3 | [cell](c.md) |\n\n"
        "## After\n\n- ## Listed\n\n[![pic](p.png)](d.md) and [last](e.md) **bold** *em* ~~del~~ `x`\n\n"
        "```\nline 1\nline 2\n```\n\n---\n");
    const auto& text = placed.text;
    for (const auto& heading : placed.headings) {
        require(Slice(text, heading.position, heading.position + CountCodePoints(heading.title)) == heading.title,
                "Heading position: " + heading.title);
    }
    require(placed.links.size() == 4, "Nested link count");
    for (const auto& link : placed.links) {
        require(Slice(text, link.start, link.end) == link.label, "Link position: " + link.label);
    }
    require(placed.links[1].label == "[Image: pic]" && placed.links[1].target == "d.md", "Link around an image");
    require(placed.links[2].label == "[Image: pic]" && placed.links[2].target == "p.png", "Image label and source");
    const auto spanText = [&](SpanKind kind) {
        for (const auto& span : placed.spans) {
            if (span.kind == kind) {
                return Slice(text, span.start, span.end);
            }
        }
        return std::string("<missing>");
    };
    require(spanText(SpanKind::Strong) == "bold", "Strong span");
    require(spanText(SpanKind::Emphasis) == "em", "Emphasis span");
    require(spanText(SpanKind::Strike) == "del", "Strike span");
    require(spanText(SpanKind::Code) == "x", "Code span");
    require(spanText(SpanKind::CodeBlock) == "line 1\nline 2", "Code block has no trailing newline");
    require(spanText(SpanKind::Rule) == "\u2014\u2014\u2014\u2014\u2014\u2014\u2014\u2014\u2014\u2014", "Rule");
    require(spanText(SpanKind::Paragraph) == "Intro \xf0\x9f\x98\x80 caf\xc3\xa9", "Paragraph span");
    const auto& table = placed.tables.at(0);
    require(Slice(text, table.rows[2].cells[1].start, table.rows[2].cells[1].end) == "cell", "Table cell position");
    require(Slice(text, table.rows[0].start, table.rows[0].end) == "\tA\tB", "Table row position");
    for (const auto& span : placed.spans) {
        if (span.kind == SpanKind::Heading && span.level == 2 && span.listDepth == 1) {
            require(span.marker && Slice(text, span.start, span.end) == "\u2022\tListed", "Heading inside a list item");
        }
    }
}

void TestBlocks()
{
    const auto lists = RenderMarkdown("3. three\n4. four\n   - inner\n\n> quoted\n> > deeper\n\nline one  \nline two\n");
    require(Contains(lists.text, "3.\tthree\n4.\tfour\n\u2022\tinner\n"), "Ordered list keeps its start number");
    require(Contains(lists.text, "line one\u2028line two\n"), "Hard break stays in the paragraph");
    unsigned deepest = 0;
    unsigned nested = 0;
    for (const auto& span : lists.spans) {
        if (span.kind == SpanKind::Paragraph) {
            deepest = std::max(deepest, span.quoteDepth);
            nested = std::max(nested, span.listDepth);
        }
    }
    require(deepest == 2 && nested == 2, "Quote and list depths");
    const auto anchors = RenderMarkdown("# A\n# A-1\n# A\n# A\n");
    require(anchors.headings[0].slug == "a" && anchors.headings[1].slug == "a-1" &&
                anchors.headings[2].slug == "a-2" && anchors.headings[3].slug == "a-3",
            "Unique slugs after a collision");
    require(Slug("Hello, World! (v2.0) foo_bar-baz") == "hello-world-v20-foo_bar-baz", "Slug punctuation");
    require(Slug("\xc3\x89t\xc3\xa9 \xc3\x9c") == "\xc3\xa9t\xc3\xa9-\xc3\xbc", "Slug lower case beyond ASCII");
    const auto light = Colors(Theme::AyuLight);
    require(light[static_cast<int>(Ink::Page)] == Rgb{250, 250, 250}, "Ayu Light page colour");
    require(Colors(Theme::AyuDark)[static_cast<int>(Ink::Heading1)] == Rgb{255, 143, 64}, "Ayu Dark H1 colour");
    const auto hostile = RenderMarkdown("# {\\rtf1 injected}\n\n<script>alert(1)</script>\n");
    require(Contains(hostile.text, "{\\rtf1 injected}"), "Braces shown as text");
    require(Contains(hostile.text, "<script>"), "HTML is displayed, never executed");
    const auto entities = RenderMarkdown("&#x1F600; &copy; &#x110000; &#0;\n");
    require(Contains(entities.text, "\xf0\x9f\x98\x80"), "Numeric entity");
    require(Contains(entities.text, "\u00a9"), "Named entity");
    require(Contains(entities.text, "\ufffd \ufffd"), "Invalid entities");
    bool rejected = false;
    try {
        RenderMarkdown("bad \xff byte");
    } catch (const std::exception&) {
        rejected = true;
    }
    require(rejected, "Invalid UTF-8 refused by the renderer");
    require(RenderMarkdown("").text.empty(), "Empty document");
}

// ===================== Encodings =====================

void TestEncodings()
{
    const auto temporary = std::filesystem::temp_directory_path() /
                           ("xmr-encoding-" + std::to_string(getpid()) + ".md");
    const auto write = [&](const std::string& bytes) {
        std::ofstream output(temporary, std::ios::binary);
        output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    };
    const auto read = [&](Encoding encoding = Encoding::Unknown) { return ReadMarkdown(temporary, encoding); };
    const auto throws = [&](Encoding encoding) {
        try {
            read(encoding);
        } catch (const std::exception&) {
            return true;
        }
        return false;
    };
    try {
        write("\xef\xbb\xbf# UTF-8\n");
        require(read() == "# UTF-8\n", "UTF-8 BOM");
        write(std::string("\xff\xfe#\0 \0", 6) + "\x2d\x4e" + std::string("\x3d\xd8\x00\xde", 4));
        require(read() == "# \xe4\xb8\xad\xf0\x9f\x98\x80", "UTF-16 little endian with a surrogate pair");
        write(std::string("\xfe\xff\0#\0 ", 6) + "\x4e\x2d");
        require(read() == "# \xe4\xb8\xad", "UTF-16 big endian");
        write(std::string("\xff\xfe#\0\x3d", 5));
        require(throws(Encoding::Unknown), "Truncated UTF-16");
        write(std::string("\xff\xfe\x00\xdc", 4));
        require(throws(Encoding::Unknown), "Lone low surrogate");
        write("# caf\xe9\n");
        auto encoding = Encoding::Unknown;
        const auto ansi = ReadMarkdown(temporary, encoding);
        require(ansi == "# caf\xc3\xa9\n" && encoding == Encoding::Ansi, "Windows-1252 fallback");
        write("\x80 \x85 \x93quoted\x94 \x81\x8d\x8f\x90\x9d \x9f \xa0\xff");
        require(read() == "\u20ac \u2026 \u201cquoted\u201d \u0081\u008d\u008f\u0090\u009d \u0178 \u00a0\u00ff",
                "Windows-1252 table, undefined bytes kept as C1 controls");
        write("# caf\xe9");
        require(read() == "# caf\xc3\xa9", "ANSI file ending in a UTF-8 lead byte opens on first load");
        write("# \xe4\xb8\xad\xe6\x96");
        require(throws(Encoding::Utf8), "UTF-8 file cut off mid-character is a partial write, not ANSI");
        write("# \xe4\xb8\xad");
        encoding = Encoding::Unknown;
        ReadMarkdown(temporary, encoding);
        require(encoding == Encoding::Utf8, "UTF-8 detected");
        write("# \xd6\xd0\xce\xc4\r\n\xb5\xda\xd2\xbb\xd5\xc2\xa3\xac\xbf\xaa\xca\xbc\xa1\xa3\r\n");
        encoding = Encoding::Unknown;
        require(ReadMarkdown(temporary, encoding) == "# 中文\r\n第一章，开始。\r\n" && encoding == Encoding::Gb18030,
                "GBK text decodes as GB18030");
        write("\xa3\xa0\xa3\xa0\xd6\xd0\xce\xc4\xa1\xa3\r\n");
        require(read() == "\u3000\u3000中文。\r\n", "GBK A3 A0 indent is a full-width space");
        write("Les caf\xe9s, l'\xe9l\xe8ve et la for\xeat\n");
        encoding = Encoding::Unknown;
        require(ReadMarkdown(temporary, encoding) == "Les caf\xc3\xa9s, l'\xc3\xa9l\xc3\xa8ve et la for\xc3\xaat\n" &&
                    encoding == Encoding::Ansi,
                "Accented Windows-1252 text is not taken for GBK");
        write("");
        require(read().empty(), "Empty file");
        std::filesystem::remove(temporary);
        require(throws(Encoding::Unknown), "Missing file");
    } catch (...) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw;
    }
    require(FromWindows1252("abc") == "abc", "ASCII unchanged");
    require(!IsUtf8("\xc0\xaf") && !IsUtf8("\xed\xa0\x80") && !IsUtf8("\xf4\x90\x80\x80"),
            "Overlong, surrogate and out of range UTF-8 rejected");
    require(IsUtf8(std::string("a\0b", 3)), "Null bytes accepted");
}

void TestUrls()
{
    require(DecodeUrl("my%20notes%2Ecaf%C3%A9.md") == "my notes.caf\u00e9.md", "URL escapes");
    require(DecodeUrl("100%.md") == "100%.md", "Incomplete escape kept");
    require(DecodeUrl("bad%FF.md") == "bad%FF.md", "Invalid UTF-8 escape kept");
    require(DecodeUrl("plain.md") == "plain.md", "Nothing to decode");
}

// ===================== MarkText features =====================

std::string SyntaxText(const Document& document, Ink ink)
{
    for (const auto& span : document.spans) {
        if (span.kind == SpanKind::Syntax && span.ink == ink) {
            return Slice(document.text, span.start, span.end);
        }
    }
    return "<missing>";
}

/*****************************************************************************
 * TestFeatures
 *
 * Front matter, emoji shortcodes, code colouring and pictures, each with
 * its offsets checked against the text.
 *
 *****************************************************************************/
void TestFeatures()
{
    const auto front = RenderMarkdown("---\r\ntitle: Notes\r\ntags: [a]\r\n...\r\n# Body\r\n");
    require(front.headings.size() == 1 && front.headings[0].title == "Body", "Front matter is not a heading");
    require(front.spans.size() > 0 && Contains(front.text, "title: Notes\ntags: [a]\nBody"), "Front matter text");
    require(SyntaxText(front, Ink::Type) == "title", "Front matter keys coloured");
    std::string_view yaml;
    require(FrontMatter("---\nno end\n", yaml) == 0 && FrontMatter("text\n---\n", yaml) == 0, "Not front matter");

    const auto emoji = RenderMarkdown("Ship :rocket: at 10:30:00 a:b:smile: `:smile:` :nope:\n\n# Go :tada:\n");
    require(Contains(emoji.text, "Ship \xf0\x9f\x9a\x80 at 10:30:00 a:b\xf0\x9f\x98\x84 :smile: :nope:"),
            "Emoji shortcodes outside code");
    require(emoji.headings[0].title == "Go \xf0\x9f\x8e\x89", "Emoji in a heading");
    require(emoji.length == CountCodePoints(emoji.text), "Emoji length");

    const auto code = RenderMarkdown("```cpp\nint x = 42; // note\n\nreturn \"s\";\n```\n\n"
                                     "```diff\n+added\n-removed\n```\n\n```unknown\nint plain\n```\n");
    require(Contains(code.text, "int x = 42; // note\n\nreturn \"s\";\n"), "Code keeps its blank line");
    require(SyntaxText(code, Ink::Keyword) == "int", "Keyword");
    require(SyntaxText(code, Ink::Number) == "42", "Number");
    require(SyntaxText(code, Ink::Comment) == "// note", "Comment");
    require(SyntaxText(code, Ink::String) == "\"s\"", "String");
    require(SyntaxText(code, Ink::Heading6) == "-removed", "Removed diff line");
    for (const auto& span : code.spans) {
        require(span.kind != SpanKind::Syntax || Slice(code.text, span.start, span.end) != "int plain",
                "Unknown language stays plain");
    }
    const auto runs = Highlight("PS1", U"Get-ChildItem $env:PATH # c");
    require(runs.size() >= 4 && runs[0].token == Token::Function && runs[0].length == 13, "PowerShell command");

    const auto shown = [](const std::string& target) { return target == "p.png"; };
    const auto pictures = RenderMarkdown("Look ![alt *x* ![in](i.png)](p.png) and ![gone](q.png)\n\n"
                                         "| A |\n| - |\n| ![t](p.png) |\n",
                                         shown);
    require(pictures.pictures.size() == 2, "Picture count");
    const auto& first = pictures.pictures[0];
    require(first.target == "p.png" && first.columns == 0, "Picture target");
    require(Slice(pictures.text, first.position, first.position + 1) == "\ufffc", "Picture placeholder");
    require(Contains(pictures.text, "Look \ufffc and [Image: gone]"), "Alt text hidden, fallback link");
    require(pictures.links[0].target == "p.png" && pictures.links[0].start == first.position &&
                pictures.links[0].end == first.position + 1,
            "Picture is a link");
    require(pictures.pictures[1].columns == 1, "Picture in a table");
    for (const auto& span : pictures.spans) {
        require(span.kind != SpanKind::Link || span.start != first.position, "Picture is not underlined");
    }

    // A place in the reader leads back to its line in the file, front matter
    // and code blocks included, for Edit externally.
    const std::string mapped = "---\ntitle: x\n---\n# Top\r\n\r\nFirst para\n\n```\ncode line\n```\n\n## \xe4\xb8\xad end\n";
    const auto map = RenderMarkdown(mapped);
    const auto placeOf = [&](std::string_view text) {
        const auto at = map.text.find(text);
        require(at != std::string::npos, "Mapped text present");
        const long position = CountCodePoints(std::string_view(map.text).substr(0, at));
        return LocateSource(mapped, SourceOffset(map, mapped, position));
    };
    require(placeOf("title").line == 2 && placeOf("Top").line == 4 && placeOf("First").line == 6 &&
                placeOf("code line").line == 9 && placeOf("\xe4\xb8\xad end").line == 12,
            "Reader position to source line");
    require(placeOf("para").column == 7 && placeOf("end").column == 6, "Reader position to source column");
    const auto place = LocateSource("a\r\nb\n\xe4\xb8\xad\xf0\x9f\x98\x80x", 12);
    require(place.line == 3 && place.column == 3, "Source place counts line ends and code points");
}

// Books in plain text: chapter lines become headings, and each line is a
// paragraph unless the text was wrapped at a fixed width.
void TestPlainText()
{
    // Plain text books get headings from their chapter lines, line for line.
    const auto book = AddChapterHeadings(
      "风雪定陵\r\n\r\n目录\r\n1. 第一章 抉择\r\n2. 第二章 迷雾\r\n\r\n序言\r\n\u3000\u3000正文。\r\n"
      "\u3000第一章 抉择\r\n第一章讲的是定陵。\r\n第二章　迷雾\r\n正文\r\n往事如烟（代跋）\r\n");
    require(book == "# 风雪定陵\r\n\r\n## 目录\r\n1. 第一章 抉择\r\n2. 第二章 迷雾\r\n\r\n## 序言\r\n\u3000\u3000正文。\r\n"
      "## 第一章 抉择\r\n第一章讲的是定陵。\r\n## 第二章　迷雾\r\n正文\r\n## 往事如烟（代跋）\r\n", "Chinese chapter headings");
    const auto parts = RenderMarkdown(AddChapterHeadings(
      "A long first line that is a sentence rather than a title of the book.\n\nPart One\n\nChapter 1\nText.\n"
      "Chapter 2 is mentioned here\n\nCHAPTER II. The Road\n\nChapter 3 was written later.\n"));
    require(parts.headings.size() == 3 && parts.headings[0].title == "Part One" && parts.headings[0].level == 1 &&
      parts.headings[1].title == "Chapter 1" && parts.headings[1].level == 2 &&
      parts.headings[2].title == "CHAPTER II. The Road" && parts.headings[2].level == 2, "English chapter headings");
    for (const auto* unchanged : {"# Notes\n\nChapter 1\n\nChapter 2\n", "Title\n\nChapter 1\n\nText.\n",
      "```\nChapter 1\n\nChapter 2\n```\n", "目录\n\n1. 买菜\n\n2. 做饭\n\n3. 洗碗\n", "书\n\n1.开始\n\n3.结束\n\n4.后来\n"})
      require(AddChapterHeadings(unchanged) == unchanged, "Text kept as it is");
    // Chapters numbered 1, 2, 3 after a blank line; a contents list is not.
    require(AddChapterHeadings("1.汉者　2.豺狼　3.英雄\n1.汉者\n\n1.“犯强汉者，虽远必诛！”\n——副题\n正文。\n\n"
      "2.豺狼当道　安问狐狸\n正文。\n\n3.英雄一跌千古恨\n正文。\n\n5.不在其中\n") ==
      "1.汉者　2.豺狼　3.英雄\n1.汉者\n\n# 1.“犯强汉者，虽远必诛！”\n——副题\n正文。\n\n# 2.豺狼当道　安问狐狸\n正文。\n\n"
      "# 3.英雄一跌千古恨\n正文。\n\n5.不在其中\n", "Numbered Chinese chapters");
    require(IsPlainText("book.TXT") && !IsPlainText("book.md"), "Plain text detection");
    // Plain text keeps a paragraph per line, but joins hard-wrapped lines.
    const auto plain = [&](const std::string& text) {
      return RenderMarkdown(text, {}, nullptr, true).text;
    };
    require(plain("\u3000\u3000第一段。\r\n第二段。\r\n\u3000\u3000第三段。\r\nOne *em\r\nphasis*\r\n").find(
      "\u3000\u3000第一段。\n第二段。\n\u3000\u3000第三段。\nOne em phasis") != std::string::npos,
      "A paragraph per line of plain text, never inside a span");
    std::string wrapped, wrappedChinese;
    for (int i = 0; i < 10; ++i) {
      wrapped += "This line of the book was wrapped at seventy columns by its editor\r\n";
      wrappedChinese += "这一行文字被编辑按照三十个字的宽度折行了以便在终端里阅读方便\r\n";
    }
    wrapped += "  An indented line.\r\n";
    const auto english = plain(wrapped);
    require(english.find("editor This line") != std::string::npos && english.find("editor\n  An indented") ==
      std::string::npos && english.find("editor\nAn indented") != std::string::npos,
      "Hard-wrapped text joined, an indented line apart");
    require(plain(wrappedChinese).find("方便这一行") != std::string::npos, "Wrapped Chinese joined with no space");
    require(RenderMarkdown("One\nTwo\n").text.find("One Two") != std::string::npos,
      "Markdown lines still join");
}

// An EPUB places its contents by Markdown offset.
void TestReaderPosition()
{
    const std::string markdown = "# One\n\nText *here*.\n\n## Two\n";
    const auto document = RenderMarkdown(markdown);
    require(ReaderPosition(document, markdown.find("## Two")) == document.headings[1].position, "Offset to position");
    require(ReaderPosition(document, markdown.size()) == document.length, "Offset past the text");
}

} // namespace

int main()
{
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"formatting", TestFormatting}, {"offsets", TestOffsets}, {"blocks", TestBlocks},
        {"encodings", TestEncodings},   {"urls", TestUrls},       {"features", TestFeatures},
        {"plain text", TestPlainText},  {"reader position", TestReaderPosition},
    };
    int failures = 0;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS: " << name << "\n";
        } catch (const std::exception& error) {
            std::cerr << "FAIL: " << name << ": " << error.what() << "\n";
            ++failures;
        }
    }
    return failures == 0 ? 0 : 1;
}
