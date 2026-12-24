/************************************************************************
 *
 *  xmr - Plain Text Books
 *
 *  FILE:      Chapters.h
 *
 *  PURPOSE:   Gives a .txt book the structure Markdown would: finds its
 *             chapter lines, Chinese or English, and makes them headings,
 *             and tells text wrapped at a fixed width from text with a
 *             paragraph on each line.
 *
 *  Update:    2026.12 Ported from WinMR src/document.h
 *
 ************************************************************************/

#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace xmr::core {

// A .txt file: read as Markdown, but given chapter headings when it has none.
bool IsPlainText(const std::filesystem::path& path);

// How a line names a part of a book: 1 for a part or volume (第一部, 卷二,
// Part 2), 2 for a chapter or a named section such as a preface (第三章,
// 第十回, 序言, 后记, Chapter 3, Epilogue), 3 for a section (第二节), and
// 0 for any other text. Only short lines count, and never an item of a
// numbered list, which is what a contents page in plain text looks like.
unsigned ChapterRank(std::string_view line);

// Turns the chapter lines of a plain text book into Markdown headings, so
// they are listed in the contents sidebar. The first line becomes the title
// when it is short. Text that already has a Markdown heading, or fewer than
// two chapter lines, is returned unchanged. Lines are only prefixed, never
// added or removed, so a line number in the result is one in the file.
std::string AddChapterHeadings(std::string text);

// The character at the start of UTF-8 text, 0 for none.
char32_t FirstCharacter(std::string_view text);

// Chinese, Japanese and Korean characters, two columns wide and written with
// no spaces between words.
bool Wide(char32_t ch);

// Whether a line of plain text is indented, so starts a paragraph.
bool IndentedLine(std::string_view line);

// Whether plain text was wrapped at a fixed width, its paragraphs apart by
// blank lines. Otherwise each line is a paragraph.
bool HardWrapped(std::string_view text);

} // namespace xmr::core
