/************************************************************************
 *
 *  xmr - PDF Bookmark Titles
 *
 *  FILE:      PdfTitle.cpp
 *
 *  PURPOSE:   See PdfTitle.h.
 *
 *  Update:    2026.12 Ported from WinMR src/pdfoutline.cpp
 *
 ************************************************************************/

#include "core/PdfTitle.h"

#include "core/Text.h"

#include <glib.h>
#include <iconv.h>
#include <zlib.h>

#include <algorithm>
#include <bitset>
#include <climits>

namespace xmr::pdf {
namespace {

// How unlikely a UTF-16 unit is in a Chinese or Japanese title; Implausible
// or more means the text is misread.
constexpr int Implausible = 6;

using UnitSet = std::bitset<0x10000>;

// Adds the characters of a two-byte character set from `first` to `last`.
void AddCharacters(UnitSet& set, const char* charset, unsigned first, unsigned last) {
  const iconv_t converter = iconv_open("UTF-16BE", charset);
  if (converter == reinterpret_cast<iconv_t>(-1)) return;
  for (unsigned code = first; code <= last; ++code) {
    char from[2] = {static_cast<char>(code >> 8), static_cast<char>(code & 0xFF)};
    unsigned char to[8] = {};
    char* in = from;
    char* out = reinterpret_cast<char*>(to);
    size_t inLeft = sizeof from, outLeft = sizeof to;
    iconv(converter, nullptr, nullptr, nullptr, nullptr);
    if (iconv(converter, &in, &inLeft, &out, &outLeft) == 0 && inLeft == 0 && outLeft == sizeof to - 2)
      set.set(static_cast<size_t>(to[0]) << 8 | to[1]);
  }
  iconv_close(converter);
}

// The common Chinese characters: level 1 of GB 2312 and of Big5.
const UnitSet& CommonCharacters() {
  static const UnitSet set = [] {
    UnitSet common;
    AddCharacters(common, "GB2312", 0xB0A1, 0xD7FE);
    AddCharacters(common, "BIG5", 0xA440, 0xC67E);
    return common;
  }();
  return set;
}

int Oddness(char16_t c) {
  if (c == '\t' || c == '\n' || c == '\r' || (c >= 0x20 && c < 0x7F) || (c >= 0xA0 && c < 0x100) ||
      (c >= 0x2010 && c <= 0x2027) || (c >= 0x3000 && c <= 0x301F) || (c >= 0xFF01 && c <= 0xFF5E)) return 0;
  if (c >= 0x3040 && c <= 0x30FF) return 1;
  if (c < 0x4E00 || c > 0x9FFF) return Implausible;
  return CommonCharacters().test(c) ? 0 : 2;
}

constexpr size_t MaxTitleBytes = 4096;
constexpr size_t MaxStreamBytes = 16u << 20;
constexpr size_t MaxInflatedBytes = 256u << 20;

bool KeyCharacter(char32_t c) {
  return c > ' ' && c != 0x7F && c < 0xFFFD && (c < 0xD800 || c > 0xDFFF);
}

// The bytes of a literal string whose text starts at `at`, after the "(".
std::string LiteralString(std::string_view text, size_t at) {
  std::string out;
  for (int depth = 1; at < text.size() && out.size() < MaxTitleBytes; ++at) {
    char c = text[at];
    if (c == '(') ++depth;
    if (c == ')' && --depth == 0) return out;
    if (c == '\\' && ++at < text.size()) {
      c = text[at];
      if (c >= '0' && c <= '7') {
        int code = c - '0';
        for (int i = 0; i < 2 && at + 1 < text.size() && text[at + 1] >= '0' && text[at + 1] <= '7'; ++i) code = code * 8 + (text[++at] - '0');
        c = static_cast<char>(code);
      } else if (c == '\r' || c == '\n') {   // a line break in the source only
        if (c == '\r' && at + 1 < text.size() && text[at + 1] == '\n') ++at;
        continue;
      } else if (c == 'n') c = '\n';
      else if (c == 'r') c = '\r';
      else if (c == 't') c = '\t';
      else if (c == 'b') c = '\b';
      else if (c == 'f') c = '\f';
    }
    out += c;
  }
  return {};
}

// The bytes of a hex string whose digits start at `at`, after the "<".
std::string HexString(std::string_view text, size_t at) {
  std::string out;
  int high = -1;
  for (; at < text.size() && out.size() < MaxTitleBytes; ++at) {
    const char c = text[at];
    if (c == '>') {
      if (high >= 0) out += static_cast<char>(high << 4);
      return out;
    }
    const int digit = g_ascii_xdigit_value(c);
    if (digit < 0) {
      if (g_ascii_isspace(c)) continue;
      break;
    }
    if (high < 0) high = digit;
    else {
      out += static_cast<char>(high << 4 | digit);
      high = -1;
    }
  }
  return {};
}

void AddString(const std::string& bytes, TitleRepairs& repairs) {
  std::u16string key;
  for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
    const auto c = static_cast<char16_t>(static_cast<unsigned char>(bytes[i]) << 8 | static_cast<unsigned char>(bytes[i + 1]));
    if (c == 0) break;
    if (KeyCharacter(c)) key += c;
  }
  if (key.empty()) return;
  std::string title;
  const auto restored = RestoredTitle(bytes);
  if (char* utf8 = g_utf16_to_utf8(reinterpret_cast<const gunichar2*>(restored.data()), static_cast<glong>(restored.size()), nullptr, nullptr, nullptr)) {
    title = utf8;
    g_free(utf8);
  }
  const auto [entry, added] = repairs.try_emplace(std::move(key), title);
  if (!added && entry->second != title) entry->second.clear();
}

void AddStrings(std::string_view text, TitleRepairs& repairs) {
  for (const std::string_view mark : {"(\xFE\xFF", "(\\376\\377"})
    for (auto at = text.find(mark); at != std::string_view::npos; at = text.find(mark, at + 1)) AddString(LiteralString(text, at + 1), repairs);
  for (const std::string_view mark : {"<FEFF", "<feff"})
    for (auto at = text.find(mark); at != std::string_view::npos; at = text.find(mark, at + 1)) AddString(HexString(text, at + 1), repairs);
}

// As much as can be inflated; damaged data just ends early.
std::string Inflate(std::string_view data) {
  z_stream stream{};
  if (inflateInit(&stream) != Z_OK) return {};
  stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
  stream.avail_in = static_cast<uInt>(std::min<size_t>(data.size(), UINT_MAX));
  std::string out;
  char buffer[16384];
  int status = Z_OK;
  while (status == Z_OK && out.size() < MaxStreamBytes) {
    stream.next_out = reinterpret_cast<Bytef*>(buffer);
    stream.avail_out = sizeof buffer;
    status = inflate(&stream, Z_NO_FLUSH);
    out.append(buffer, sizeof buffer - stream.avail_out);
  }
  inflateEnd(&stream);
  return out;
}

} // namespace

std::u16string RestoredTitle(std::string_view bytes) {
  const size_t size = bytes.size();
  if (size < 3 || size % 2 == 0 || bytes.substr(0, 2) != "\xFE\xFF" || bytes.back() == '\0') return {};
  const auto unit = [&](size_t i, bool lost = false) {
    return static_cast<char16_t>(static_cast<unsigned char>(bytes[i]) << 8 | (lost ? 0x09 : static_cast<unsigned char>(bytes[i + 1])));
  };
  // The units before the lost byte are read as they are, those after it one byte earlier.
  int after = 0;
  for (size_t i = 3; i + 1 < size; i += 2) after += Oddness(unit(i));
  int before = 0, best = Implausible;
  size_t place = 0;
  for (size_t i = 2;; i += 2) {
    const char16_t restored = unit(i, true);
    // "Three" is by far the most common of these characters in headings.
    const int oddness = before + Oddness(restored) + after - (restored == 0x4E09 ? 1 : 0);
    if (oddness < best) {
      best = oddness;
      place = i;
    }
    if (i + 1 >= size) break;
    before += Oddness(unit(i));
    after -= Oddness(unit(i + 1));
  }
  std::u16string title;
  if (!place) return title;
  for (size_t i = 2; i < place; i += 2) title += unit(i);
  title += unit(place, true);
  for (size_t i = place + 1; i + 1 < size; i += 2) title += unit(i);
  return title;
}

TitleRepairs FindTitleRepairs(std::string_view file) {
  TitleRepairs repairs;
  AddStrings(file, repairs);
  constexpr std::string_view type = "/ObjStm", keyword = "stream";
  size_t inflated = 0;
  for (auto at = file.find(type); at != std::string_view::npos && inflated < MaxInflatedBytes; at = file.find(type, at + 1)) {
    const auto found = file.substr(at, 4096).find(keyword);
    if (found == std::string_view::npos) continue;
    auto start = at + found + keyword.size();
    if (start < file.size() && file[start] == '\r') ++start;
    if (start < file.size() && file[start] == '\n') ++start;
    const auto objects = Inflate(file.substr(start));
    inflated += objects.size();
    AddStrings(objects, repairs);
  }
  return repairs;
}

std::u16string TitleKey(const char* title) {
  std::u16string key;
  for (const wchar_t c : core::ToWide(title != nullptr ? title : ""))
    if (KeyCharacter(static_cast<char32_t>(c))) key += static_cast<char16_t>(c);
  return key;
}

} // namespace xmr::pdf
