/************************************************************************
 *
 *  xmr - PDF Text
 *
 *  FILE:      PdfText.h
 *
 *  PURPOSE:   Finds and selects in the text of a PDF page. The text and
 *             the place of every character come from PdfEngine. Port of
 *             the second half of WinMR src/pdftext.h; the first half
 *             reads the text, which Poppler does here.
 *
 *             No window dependency, so it is unit tested on its own.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#pragma once

#include "core/PdfEngine.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace xmr::pdf {

// ===== Finding =====

struct TextRange {
  size_t start = 0, end = 0;     // characters of PageText::text
  bool operator==(const TextRange&) const = default;
};

struct FindOptions {
  bool matchCase = false;
  bool wholeWords = false;
};

// Every match, in order, without overlaps. Accents, ligatures, full-width
// letters, line breaks and hyphenation do not get in the way.
std::vector<TextRange> FindInText(std::wstring_view text, std::wstring_view query, FindOptions options = {});

// True when the query has something to look for.
bool CanFind(std::wstring_view query);

// Page text as a dictionary wants it: words divided at the end of a line are
// joined (with `keepHyphens` only the line end goes, as in "well-known"),
// Chinese runs on over line ends and ligatures are taken apart. Each
// character knows the range of `source` it came from.
struct ReadableText {
  std::wstring text;
  std::vector<uint32_t> starts, ends;
  // The character that came from source[at], or the next one; text.size() at the end.
  size_t Find(size_t at) const;
};
ReadableText MakeReadable(std::wstring_view source, bool keepHyphens = false);

// ===== Selecting =====

// Positions are fractions of the page; `aspect` is its height / width.
// True when a character is drawn at the position.
bool IsOnText(const PageText& text, double x, double y);
// The gap between characters nearest to the position, 0 to text.size().
size_t NearestGap(const PageText& text, double x, double y, double aspect);
// The character nearest to the position; text.size() when there is none.
size_t NearestCharacter(const PageText& text, double x, double y, double aspect);
TextRange WordAt(const PageText& text, size_t index);
TextRange LineAt(const PageText& text, size_t index);
// The areas to mark for a range, one per line.
std::vector<TextBox> MarkedAreas(const PageText& text, TextRange range);

} // namespace xmr::pdf
