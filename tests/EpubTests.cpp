/************************************************************************
 *
 *  xmr - EPUB Unit Test
 *
 *  FILE:      EpubTests.cpp
 *
 *  PURPOSE:   Reads the EPUBs in test/data (made by make_test_epubs.py)
 *             and checks the Markdown, contents, links and pictures they
 *             become, the EPUB 2 (NCX) path with its old-style markup,
 *             and the DRM and damaged messages. Renders the test book to
 *             check a picture is drawn and its place is marked, and the
 *             fonts book to check its CSS fonts become spans.
 *
 *             Run by CTest as epub_reading.
 *
 *  Update:    2026.12 Ported from WinMR test/epub_test.cpp
 *
 ************************************************************************/

#include "core/Epub.h"
#include "core/MdDocument.h"
#include "core/Text.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace xmr::epub;

void Check(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

bool Has(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

bool StartsAt(const Book& book, size_t offset, const std::string& text) {
  return offset != std::string::npos && book.markdown.compare(offset, text.size(), text) == 0;
}

// The anchor the link "[label](<#epub-N>)" leads to.
size_t LinkTarget(const Book& book, const std::string& label) {
  const auto at = book.markdown.find("[" + label + "](<#epub-");
  Check(at != std::string::npos, "missing link " + label);
  const auto index = std::stoul(book.markdown.substr(at + label.size() + 10));
  Check(index < book.anchors.size(), "link index out of range: " + label);
  return book.anchors[index];
}

void CheckBook(const fs::path& data) {
  const auto book = Read(data / "book.epub");
  const auto& md = book.markdown;
  Check(book.title == "The Test Book", "wrong title");

  // The landmarks nav is not the contents; an entry without a link
  // ("Part Two") leads where the next entry does.
  const char* titles[] = {"Chapter One", "Lists and Quotes", "Code", "Part Two", "Chapter Two", "A Table"};
  const unsigned levels[] = {1, 2, 2, 1, 2, 2};
  Check(book.contents.size() == 6, "book.epub should have 6 contents entries");
  for (size_t i = 0; i < 6; ++i)
    Check(book.contents[i].title == titles[i] && book.contents[i].level == levels[i], "wrong contents entry");
  Check(StartsAt(book, book.contents[0].offset, "# Chapter One"), "Chapter One misplaced");
  Check(StartsAt(book, book.contents[2].offset, "## Code"), "Code misplaced");
  Check(book.contents[3].offset == book.contents[4].offset, "Part Two should lead to Chapter Two");
  Check(StartsAt(book, book.contents[5].offset, "## A Table"), "A Table misplaced");

  // Links across files, within a file and to a "two%20part.xhtml" name.
  Check(StartsAt(book, LinkTarget(book, "the table"), "## A Table"), "link to the table");
  Check(StartsAt(book, LinkTarget(book, "the code"), "## Code"), "link to the code");
  Check(StartsAt(book, LinkTarget(book, "the lists"), "## Lists and Quotes"), "link back to the lists");
  Check(Has(md, "[web link](<https://example.com/>)"), "web link lost");

  // Markdown characters in the text stay text; the chapters are kept apart.
  Check(Has(md, "Stars \\* and\\_underscores"), "markdown characters not escaped");
  Check(Has(md, "1984\\. was a year"), "number at a line start not escaped");
  Check(Has(md, "*emphasis*, **strong words**"), "emphasis lost");
  Check(Has(md, "  1) Nested one"), "nested list lost");
  Check(Has(md, "> Another *quoted* line."), "quote lost");
  Check(Has(md, "```\nint main() {\n    return 0;\n}\n```"), "code block lost");
  Check(Has(md, "Inline `x < y` code.\\\nAfter a break."), "inline code or break lost");
  Check(Has(md, "| alpha | 1 \\| 2 |") && Has(md, "| --- | --- |"), "table lost");
  Check(Has(md, "\n---\n"), "chapters not separated");

  // Page-break markers, scripts and styles are dropped, as are remote pictures.
  Check(Has(md, "[the code](<#epub-1>).\n"), "page-break number shown");
  Check(!Has(md, "hidden") && !Has(md, "color"), "script or style text shown");
  Check(!Has(md, "remote.png") && !Has(md, "remote]") && Has(md, "Remote pictures are not fetched."), "remote picture kept");

  // The picture is in the archive and is a PNG.
  Check(book.pictures.size() == 2 && Has(md, "![A blue square](<epub-picture:0>)"), "picture missing");
  // A picture standing for a character keeps its size in em.
  Check(Has(md, "A rare ![](<epub-picture:1> \"em:0.8x0\") glyph."), "character picture size lost");
  const auto png = book.Picture(0);
  Check(png.size() > 8 && png[0] == 0x89 && png[1] == 'P' && png[2] == 'N' && png[3] == 'G', "picture is not a PNG");
  Check(book.Picture(5).empty(), "a picture beyond the list should be empty");

  // Rendered, the picture is drawn and marks its place, and the headings
  // are found where the contents expect them.
  const auto document = xmr::core::RenderMarkdown(md, [](const std::string& target) {
    return target == "epub-picture:0" || target == "epub-picture:1";
  });
  Check(document.pictures.size() == 2 && document.pictures[0].emWidth == 0 && document.pictures[0].emHeight == 0,
    "picture not drawn");
  Check(document.pictures[1].emWidth == 0.8 && document.pictures[1].emHeight == 0, "character picture not sized to the text");
  const auto picture = md.find("![A blue square]");
  Check(std::any_of(document.sources.begin(), document.sources.end(),
    [&](const xmr::core::SourceMark& mark) { return mark.offset > picture && mark.offset < picture + 40; }),
    "picture place not marked");
  // "Part Two" is only a contents entry; the text has five headings.
  Check(document.headings.size() == 5, "wrong rendered heading count");
}

void CheckLegacy(const fs::path& data) {
  const auto book = Read(data / "legacy.epub");
  Check(book.title == "Old Book", "wrong legacy title");
  Check(book.contents.size() == 3, "legacy.epub should have 3 contents entries");
  Check(book.contents[0].title == "Beginning" && book.contents[0].level == 1, "wrong NCX entry");
  Check(book.contents[1].title == "Middle & More" && book.contents[1].level == 2, "NCX entity or level");
  Check(book.contents[2].title == "Ending" && book.contents[2].level == 1, "wrong NCX entry");
  // Chapter1.html is listed as chapter1.html; the windows-1252 text and
  // named entities come out as UTF-8.
  Check(StartsAt(book, book.contents[2].offset, "# Ending"), "file name case not ignored");
  Check(Has(book.markdown, "Caf\xc3\xa9") && Has(book.markdown, "\xe2\x80\x94") && Has(book.markdown, "\xc2\xa9 2001"),
    "encoding or entities wrong");
  Check(Has(book.markdown, "Unknown \\&bogus; entity stays."), "unknown entity lost");
  Check(Has(book.markdown, "a\\\nbreak."), "upper-case BR lost");
}

// Converted books keep chapters out of the table of contents: on contents
// pages of links, or only as styled paragraphs.
void CheckSupplemented(const fs::path& data) {
  const auto book = Read(data / "converted.epub");
  const char* titles[] = {"卷一　晚清", "自序", "第一章　开始", "第二章　继续", "卷二　共和", "第三章　转折",
    "第四章　结局", "后记"};
  const unsigned levels[] = {1, 2, 2, 2, 1, 2, 2, 2};
  Check(book.contents.size() == 8, "converted.epub should have 8 contents entries");
  for (size_t i = 0; i < 8; ++i)
    Check(book.contents[i].title == titles[i] && book.contents[i].level == levels[i], "wrong supplemented entry");
  // The paragraphs they lead to are shown as headings; the volumes' own
  // entries are left as they are.
  Check(StartsAt(book, book.contents[3].offset, "## 第二章　继续\n"), "chapter from a contents page misplaced");
  Check(!StartsAt(book, book.contents[0].offset, "#"), "an entry of the book's own contents changed");
  // A chapter run together into one paragraph is split at the old "　　"
  // indents, even inside emphasis; a single "　" is text.
  Check(Has(book.markdown, "他走了。\n\n她留下。\n\n*天黑*\n\n*了*，一　人。\n"), "run-together paragraphs not split");

  const auto styled = Read(data / "styled.epub");
  Check(styled.contents.size() == 3, "styled.epub should have 3 contents entries");
  Check(styled.contents[0].title == "Part One" && styled.contents[0].level == 1, "wrong styled part");
  Check(styled.contents[1].title == "Chapter 1" && styled.contents[1].level == 2, "wrong styled chapter");
  Check(styled.contents[2].title == "Chapter 2: The Road" && styled.contents[2].level == 2, "wrong styled chapter");
  Check(StartsAt(styled, styled.contents[2].offset, "## Chapter 2: The Road"), "styled chapter misplaced");
  Check(StartsAt(styled, styled.contents[0].offset, "# Part One"), "styled part not a heading");
}

// The book's CSS sets a few things apart in other fonts; its body font,
// rules it cannot match and fonts not installed change nothing.
void CheckFonts(const fs::path& data) {
  const auto book = Read(data / "fonts.epub");
  const auto& faces = book.fonts.faces;
  Check(faces.size() == 2 && faces[0] == "Georgia" && faces[1] == "Courier New", "wrong book fonts");
  std::vector<std::string> georgia, courier, reader;
  for (const auto& run : book.fonts.runs) {
    Check(run.start < run.end && run.end <= book.markdown.size(), "font run out of range");
    const auto text = book.markdown.substr(run.start, run.end - run.start);
    if (run.face == 1) georgia.push_back(text);
    else if (run.face == 2) courier.push_back(text);
    else reader.push_back(text);
  }
  Check((georgia == std::vector<std::string>{"Quoted aside words.", "styled", "Body again.", "\\- not a list"}), "wrong Georgia runs");
  Check((courier == std::vector<std::string>{"aside", "typed"}), "wrong Courier New runs");
  // Inside the Georgia div, the p rule names the body font again.
  Check((reader == std::vector<std::string>{"Body again."}), "wrong runs back in the reader's font");
  Check(Has(book.markdown, "# Title\n"), "heading lost");
  for (size_t i = 1; i < book.fonts.runs.size(); ++i)
    Check(book.fonts.runs[i - 1].start <= book.fonts.runs[i].start, "font runs not sorted");

  // Spans, inner runs apart from outer ones and none in the heading.
  const auto document = xmr::core::RenderMarkdown(book.markdown, {}, &book.fonts);
  const auto text = xmr::core::ToWide(document.text);
  std::vector<std::pair<unsigned, std::string>> spans;
  for (const auto& span : document.spans) {
    if (span.kind == xmr::core::SpanKind::Font)
      spans.emplace_back(span.face, xmr::core::FromWide(text.substr(static_cast<size_t>(span.start), static_cast<size_t>(span.end - span.start))));
  }
  const std::vector<std::pair<unsigned, std::string>> nested{{1, "Quoted "}, {2, "aside"}, {1, " words."}};
  Check(std::search(spans.begin(), spans.end(), nested.begin(), nested.end()) != spans.end(), "nested font runs not written");
  Check(std::count(spans.begin(), spans.end(), std::pair<unsigned, std::string>{2, "typed"}) == 1, "style attribute font not written");
  Check(std::none_of(spans.begin(), spans.end(), [](const auto& span) { return span.second.find("Title") != std::string::npos ||
    span.second == "Plain words."; }), "font in a heading or plain text");
  Check(xmr::core::RenderMarkdown(book.markdown).text == document.text, "fonts changed the text");
}

void CheckFailures(const fs::path& data) {
  const auto message = [](const fs::path& path) {
    try { Read(path); } catch (const std::runtime_error& error) { return std::string(error.what()); }
    return std::string();
  };
  Check(message(data / "drm.epub") == "This EPUB is protected (DRM) and cannot be shown.", "wrong DRM message");
  Check(message(data / "damaged.epub") == "This is not an EPUB book.", "wrong damaged message");
  Check(!message(data / "pages.pdf").empty(), "a PDF read as a book");
  Check(IsEpubFile("x.EPUB") && !IsEpubFile("x.pdf"), "EPUB detection");
}

} // namespace

int main() {
  try {
    const fs::path data = XMR_TEST_DATA;
    CheckBook(data);
    CheckLegacy(data);
    CheckSupplemented(data);
    CheckFonts(data);
    CheckFailures(data);
    std::cout << "EPUB tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "EPUB test failed: " << error.what() << "\n";
    return 1;
  }
}