/************************************************************************
 *
 *  xmr - Plain Text Books
 *
 *  FILE:      Chapters.cpp
 *
 *  PURPOSE:   See Chapters.h.
 *
 *  Update:    2026.12 Ported from WinMR src/document.cpp
 *
 ************************************************************************/

#include "core/Chapters.h"
#include "core/Text.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <vector>

namespace xmr::core {

bool IsPlainText(const std::filesystem::path& path) {
  auto extension = path.extension().string();
  for (auto& ch : extension) if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
  return extension == ".txt";
}

namespace {

// The longest line, in characters, that can name a chapter.
constexpr size_t MaxChapterLine = 40;

bool LineSpace(wchar_t ch) { return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\x3000' || ch == L'\xa0'; }

std::wstring_view TrimLine(std::wstring_view line) {
  while (!line.empty() && LineSpace(line.front())) line.remove_prefix(1);
  while (!line.empty() && LineSpace(line.back())) line.remove_suffix(1);
  return line;
}

bool Digit(wchar_t ch) { return (ch >= L'0' && ch <= L'9') || (ch >= L'\xff10' && ch <= L'\xff19'); }

bool Numeral(wchar_t ch) {
  return Digit(ch) || std::wstring_view(L"零〇一二三四五六七八九十百千两壹贰叁肆伍陆柒捌玖拾佰").find(ch) != std::wstring_view::npos;
}

// What may follow the number of a chapter or a named section: nothing,
// a space, or punctuation that leads into its title.
bool Boundary(std::wstring_view rest) {
  return rest.empty() || std::wstring_view(L" \t\x3000:：、.．·—–-－(（").find(rest.front()) != std::wstring_view::npos;
}

bool StartsWithAscii(std::wstring_view text, std::wstring_view word, bool anyCase) {
  if (text.size() < word.size()) return false;
  for (size_t i = 0; i < word.size(); ++i) {
    const wchar_t a = text[i], b = word[i];
    if (a == b) continue;
    if (!anyCase || a > 127 || std::towlower(a) != std::towlower(b)) return false;
  }
  return true;
}

// "Chapter" or "CHAPTER", but not "chapter", which starts ordinary text.
bool StartsWithWord(std::wstring_view text, std::wstring_view word) {
  std::wstring upper(word);
  for (auto& ch : upper) ch = static_cast<wchar_t>(std::towupper(ch));
  return StartsWithAscii(text, word, false) || StartsWithAscii(text, upper, false);
}

// The number of an English chapter: 12, XII or Twelve.
bool ChapterNumber(std::wstring_view token) {
  while (!token.empty() && (token.back() == L'.' || token.back() == L':')) token.remove_suffix(1);
  if (token.empty()) return false;
  if (std::all_of(token.begin(), token.end(), [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; })) return true;
  const bool upper = std::all_of(token.begin(), token.end(), [](wchar_t ch) { return std::wstring_view(L"IVXLCDM").find(ch) != std::wstring_view::npos; });
  const bool lower = std::all_of(token.begin(), token.end(), [](wchar_t ch) { return std::wstring_view(L"ivxlcdm").find(ch) != std::wstring_view::npos; });
  if (upper || lower) return true;
  static const wchar_t* const words[] = {L"one", L"two", L"three", L"four", L"five", L"six", L"seven", L"eight",
    L"nine", L"ten", L"eleven", L"twelve", L"thirteen", L"fourteen", L"fifteen", L"sixteen", L"seventeen",
    L"eighteen", L"nineteen", L"twenty", L"thirty", L"forty", L"fifty", L"first", L"second", L"third",
    L"fourth", L"fifth", L"sixth", L"seventh", L"eighth", L"ninth", L"tenth", L"last"};
  for (const auto* word : words) {
    if (token.size() == wcslen(word) && StartsWithAscii(token, word, true)) return true;
  }
  return false;
}

// ChapterRank, and whether the line is English; English chapter words also
// start ordinary sentences, so plain text needs a blank line before them.
unsigned Rank(std::wstring_view line, bool& latin) {
  latin = false;
  line = TrimLine(line);
  if (line.empty() || line.size() > MaxChapterLine) return 0;
  // "1. 第一章 ..." is an entry of a contents list, not the chapter itself.
  size_t digits = 0;
  while (digits < line.size() && Digit(line[digits])) ++digits;
  if (digits && digits < line.size() && std::wstring_view(L".)、．").find(line[digits]) != std::wstring_view::npos) return 0;
  // A sentence that happens to start with "第三章" or "Chapter 3" is text.
  if (std::wstring_view(L"。！？，；!?,;").find(line.back()) != std::wstring_view::npos) return 0;

  const auto numbered = [&](size_t at) {   // numerals at `at`, then a boundary
    size_t end = at;
    while (end < line.size() && Numeral(line[end])) ++end;
    return end > at && Boundary(line.substr(end)) ? end : 0;
  };
  if (line[0] == L'第') {
    size_t end = 1;
    while (end < line.size() && Numeral(line[end])) ++end;
    if (end > 1 && end < line.size() && Boundary(line.substr(end + 1))) {
      const wchar_t unit = line[end];
      if (std::wstring_view(L"部卷篇集册").find(unit) != std::wstring_view::npos) return 1;
      if (unit == L'章' || unit == L'回') return 2;
      if (unit == L'节' || unit == L'節') return 3;
    }
  }
  if (line[0] == L'卷' && numbered(1)) return 1;
  static const wchar_t* const named[] = {L"序言", L"序章", L"自序", L"代序", L"前言", L"引子", L"引言", L"楔子",
    L"导言", L"目录", L"目錄", L"尾声", L"尾聲", L"后记", L"後記", L"跋", L"结束语", L"結束語", L"结语", L"附录",
    L"附錄", L"序"};
  for (const auto* word : named) {
    const std::wstring_view name(word);
    if (!line.starts_with(name)) continue;
    size_t end = name.size();
    while (end < line.size() && Numeral(line[end])) ++end;
    if (Boundary(line.substr(end))) return 2;
  }
  for (const auto* ending : {L"（代序）", L"（代跋）", L"(代序)", L"(代跋)"}) {
    if (line.ends_with(ending)) return 2;
  }

  latin = true;
  for (const auto* word : {L"Chapter", L"Part", L"Book"}) {
    const std::wstring_view name(word);
    if (!StartsWithWord(line, name) || line.size() <= name.size() || line[name.size()] != L' ') continue;
    auto rest = line.substr(name.size() + 1);
    const auto token = rest.substr(0, rest.find(L' '));
    // "Chapter 3." is a chapter; "Chapter 3 was written later." is not.
    if (line.back() == L'.' && token.size() < rest.size()) continue;
    if (ChapterNumber(token)) return name == L"Chapter" ? 2 : 1;
  }
  for (const auto* word : {L"Prologue", L"Epilogue", L"Preface", L"Contents", L"Introduction", L"Foreword",
    L"Afterword", L"Appendix"}) {
    const std::wstring_view name(word);
    if (!StartsWithWord(line, name)) continue;
    auto rest = line.substr(name.size());
    if (rest.empty() || rest == L"." || rest == L":") return 2;
    if (name == L"Appendix" && rest.front() == L' ') return 2;
  }
  latin = false;
  return 0;
}

// The number of a chapter line such as "1.“犯强汉者，虽远必诛！”" or
// "12、梦溪拾英", 0 for other lines. Such a line is a chapter only in a run
// numbered 1, 2, 3 (see AddChapterHeadings). The title follows the number
// at once, so a Markdown list item ("1. text") is never one.
unsigned SequenceNumber(std::wstring_view line) {
  if (line.size() > MaxChapterLine) return 0;
  unsigned number = 0;
  size_t at = 0;
  for (; at < line.size() && at < 3 && Digit(line[at]); ++at)
    number = number * 10 + (line[at] >= L'\xff10' ? line[at] - L'\xff10' : line[at] - L'0');
  if (!at || at + 1 >= line.size() || std::wstring_view(L".．、").find(line[at]) == std::wstring_view::npos) return 0;
  const auto title = line.substr(at + 1);
  if (title.front() < 128 || LineSpace(title.front()) || Digit(title.front())) return 0;
  if (std::wstring_view(L"。，；：").find(title.back()) != std::wstring_view::npos) return 0;
  bool latin = false;
  if (Rank(title, latin)) return 0;   // "1.第一章 ..." is an entry of a contents list
  return number;
}

} // namespace

unsigned ChapterRank(std::string_view line) {
  bool latin = false;
  return Rank(ToWide(line), latin);
}

namespace {

struct ChapterLine {
  size_t start, end;      // bytes, without the line end
  unsigned rank;          // 0 for the title
  std::wstring title;
  unsigned number = 0;    // of a numbered chapter, see SequenceNumber
};

// The chapter lines of plain text, as AddChapterHeadings marks them.
// `markdown` is set, and nothing returned, when the text already has a
// Markdown heading.
std::vector<ChapterLine> FindChapterLines(std::string_view text, bool& markdown) {
  using Line = ChapterLine;
  markdown = false;
  std::vector<Line> found;
  bool fence = false, blankBefore = true, titled = false;
  for (size_t next = 0; next < text.size();) {
    const size_t lineStart = next;
    next = text.find('\n', lineStart);
    if (next == std::string::npos) next = text.size();
    size_t end = next;
    if (end > lineStart && text[end - 1] == '\r') --end;
    ++next;
    const auto line = std::string_view(text).substr(lineStart, end - lineStart);
    size_t indent = 0;
    while (indent < line.size() && indent < 4 && line[indent] == ' ') ++indent;
    const auto body = line.substr(indent);
    if (indent < 4 && (body.starts_with("```") || body.starts_with("~~~"))) fence = !fence;
    if (fence) { blankBefore = false; continue; }
    // A file that already has Markdown headings is left as it is.
    if (indent < 4 && body.starts_with('#')) {
      size_t hashes = 0;
      while (hashes < body.size() && body[hashes] == '#') ++hashes;
      if (hashes <= 6 && (hashes == body.size() || body[hashes] == ' ' || body[hashes] == '\t')) {
        markdown = true;
        return {};
      }
    }
    const bool afterBlank = blankBefore;
    blankBefore = false;
    if (line.size() > MaxChapterLine * 4) { titled = true; continue; }
    const auto wide = ToWide(line);
    const auto trimmed = TrimLine(wide);
    if (trimmed.empty()) { blankBefore = true; continue; }
    if (const unsigned number = afterBlank ? SequenceNumber(trimmed) : 0) {
      found.push_back({lineStart, end, 2, std::wstring(trimmed), number});
      titled = true;
      continue;
    }
    bool latin = false;
    const unsigned rank = Rank(trimmed, latin);
    if (rank && (!latin || afterBlank)) found.push_back({lineStart, end, rank, std::wstring(trimmed)});
    else if (!titled && trimmed.size() <= MaxChapterLine) found.push_back({lineStart, end, 0, std::wstring(trimmed)});
    titled = true;
  }
  // Numbered lines are chapters only in a run of at least three, numbered
  // 1, 2, 3 and so on; a new 1 starts another run, and the longest wins, so
  // a short contents list before the chapters does not count.
  std::vector<size_t> run, best;
  for (size_t i = 0; i < found.size(); ++i) {
    if (!found[i].number) continue;
    if (!run.empty() && found[i].number == found[run.back()].number + 1) run.push_back(i);
    else if (found[i].number == 1) run = {i};
    if (run.size() >= best.size()) best = run;
  }
  for (size_t i = found.size(); i-- > 0;) {
    const bool chapter = best.size() >= 3 && std::find(best.begin(), best.end(), i) != best.end();
    if (found[i].number && !chapter) found.erase(found.begin() + static_cast<std::ptrdiff_t>(i));
  }
  // A contents list written as plain lines names each chapter twice; the
  // chapter itself is the last one.
  std::vector<Line> headings;
  for (size_t i = 0; i < found.size(); ++i) {
    const bool repeated = found[i].rank && std::any_of(found.begin() + static_cast<std::ptrdiff_t>(i) + 1, found.end(),
      [&](const Line& later) { return later.rank && later.title == found[i].title; });
    if (!repeated) headings.push_back(std::move(found[i]));
  }
  return headings;
}

} // namespace

std::string AddChapterHeadings(std::string text) {
  using Line = ChapterLine;
  bool markdown = false;
  auto headings = FindChapterLines(text, markdown);
  const auto chapters = std::count_if(headings.begin(), headings.end(), [](const Line& line) { return line.rank != 0; });
  if (chapters < 2) return text;
  const bool title = !headings.empty() && headings.front().rank == 0;
  bool used[4] = {};
  for (const auto& line : headings) used[line.rank] = true;
  std::string result;
  size_t copied = 0;
  for (const auto& line : headings) {
    unsigned level = 1;
    if (line.rank) {
      level = title ? 2 : 1;
      for (unsigned rank = 1; rank < line.rank; ++rank) level += used[rank] ? 1 : 0;
    }
    result.append(text, copied, line.start - copied);
    result += std::string(level, '#') + " " + FromWide(line.title);
    copied = line.end;
  }
  result.append(text, copied, std::string::npos);
  return result;
}

// ===================== Lines of plain text =======================

// The character at the start of UTF-8 text, 0 for none.
char32_t FirstCharacter(std::string_view text) {
  if (text.empty()) return 0;
  const auto lead = static_cast<unsigned char>(text[0]);
  const size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
  if (length == 1 || text.size() < length) return lead;
  char32_t value = lead & (0x7f >> length);
  for (size_t i = 1; i < length; ++i) value = value << 6 | (static_cast<unsigned char>(text[i]) & 0x3f);
  return value;
}

// Chinese, Japanese and Korean characters, written two columns wide and with
// no spaces between words.
bool Wide(char32_t ch) {
  return (ch >= 0x1100 && ch <= 0x115f) || (ch >= 0x2e80 && ch <= 0xa4cf) || (ch >= 0xac00 && ch <= 0xd7a3) ||
    (ch >= 0xf900 && ch <= 0xfaff) || (ch >= 0xfe30 && ch <= 0xfe4f) || (ch >= 0xff00 && ch <= 0xff60) ||
    (ch >= 0x1f300 && ch <= 0x1faff) || (ch >= 0x20000 && ch <= 0x3ffff);
}

// A line of plain text that starts a paragraph of its own: indented by an
// ideographic space, a tab or two spaces.
bool IndentedLine(std::string_view line) {
  return line.starts_with("\xe3\x80\x80") || line.starts_with('\t') || line.starts_with("  ");
}

// Plain text is hard wrapped when its lines run on to the next at about the
// same width, as Project Gutenberg books do at 70 columns; paragraphs are
// then apart by blank lines. Otherwise each line is a paragraph.
bool HardWrapped(std::string_view text) {
  std::vector<size_t> widths;   // in columns, of each line followed by another line
  size_t previous = 0;          // width of the line before, 0 when blank
  for (size_t start = 0; start < text.size();) {
    auto end = text.find('\n', start);
    if (end == std::string_view::npos) end = text.size();
    auto line = text.substr(start, end - start);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
    size_t width = 0;
    for (size_t at = 0; at < line.size();) {
      const auto lead = static_cast<unsigned char>(line[at]);
      const size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
      width += Wide(FirstCharacter(line.substr(at))) ? 2 : 1;
      at += length;
    }
    auto rest = line;
    while (!rest.empty() && (rest[0] == ' ' || rest[0] == '\t' || rest.starts_with("\xe3\x80\x80")))
      rest.remove_prefix(rest[0] == ' ' || rest[0] == '\t' ? 1 : 3);
    if (rest.empty()) width = 0;    // blank, perhaps with ideographic spaces
    if (previous && width) widths.push_back(previous);
    previous = width;
    start = end + 1;
  }
  if (widths.size() < 8) return false;
  std::sort(widths.begin(), widths.end());
  const size_t limit = widths[widths.size() * 95 / 100];    // the wrap column, give or take a long line
  if (limit > 160) return false;
  const auto full = std::count_if(widths.begin(), widths.end(), [&](size_t width) { return width * 4 >= limit * 3; });
  // Short paragraphs leave many short last lines, but still half the lines
  // or more end right at the wrap column.
  const auto atLimit = std::count_if(widths.begin(), widths.end(), [&](size_t width) { return width + 2 >= limit; });
  return static_cast<size_t>(full) * 4 >= widths.size() * 3 || static_cast<size_t>(atLimit) * 2 >= widths.size();
}

} // namespace xmr::core
