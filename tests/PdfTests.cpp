/************************************************************************
 *
 *  xmr - PDF Unit Test
 *
 *  FILE:      PdfTests.cpp
 *
 *  PURPOSE:   Opens and renders the PDFs in test/data with
 *             Poppler. Checks page counts and sizes, real
 *             pixels, the password and damaged messages, a Unicode file
 *             name and the PDF detection rules. Reads the bookmarks of
 *             bookmarks.pdf. Reads, finds and selects the text of
 *             text.pdf, also through the text worker.
 *
 *             Run by CTest as pdf_reading.
 *
 *  Update:    2026.12 Ported from WinMR test/pdf_test.cpp
 *
 ************************************************************************/

#include "core/PdfTextWorker.h"
#include "core/PdfTitle.h"
#include <zlib.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace xmr::pdf;

void Check(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error(message);
}

bool Near(double a, double b) { return std::abs(a - b) < 0.6; }

// The pixel at (x, y) of a page rendered top row first.
const uint8_t* Pixel(const Bitmap& bitmap, int x, int y) {
  return bitmap.pixels.data() + (static_cast<size_t>(y) * bitmap.width + x) * 4;
}

void CheckDocuments(const fs::path& data) {
  auto document = OpenDocument(ReadPdfFile(data / "pages.pdf"));
  const auto& pages = document->Pages();
  Check(pages.size() == 5, "pages.pdf should have 5 pages");
  const double sizes[5][2] = {{612, 792}, {595, 842}, {792, 612}, {300, 400}, {612, 1008}};
  for (size_t i = 0; i < 5; ++i)
    Check(Near(pages[i].width, sizes[i][0]) && Near(pages[i].height, sizes[i][1]), "wrong page size");

  // Page 4 is 300 x 400 points; at one pixel per point the blue square
  // covers x 36-136 and, counted from the top, y 264-364.
  const auto bitmap = document->Render(3, 300, 400);
  Check(bitmap.width == 300 && bitmap.height == 400 && bitmap.pixels.size() == 300u * 400 * 4, "bad bitmap size");
  const auto* blue = Pixel(bitmap, 86, 314);
  Check(blue[0] > 150 && blue[1] > 70 && blue[1] < 140 && blue[2] < 90, "the blue square is missing");
  const auto* white = Pixel(bitmap, 200, 200);
  Check(white[0] > 240 && white[1] > 240 && white[2] > 240, "the page background is not white");
  Check(blue[3] == 255 && white[3] == 255, "the bitmap is not opaque");

  // A larger render, as at high DPI and zoom.
  const auto large = document->Render(0, 1224, 1584);
  Check(large.width == 1224 && large.height == 1584, "bad large bitmap");

  try {
    OpenDocument(ReadPdfFile(data / "password.pdf"));
    Check(false, "password.pdf opened without a password");
  } catch (const Error& error) {
    Check(error.problem == Problem::Password, "password.pdf not reported as password protected");
    Check(std::string(error.what()) == PasswordMessage, "wrong password message");
  }
  try {
    OpenDocument(ReadPdfFile(data / "damaged.pdf"));
    Check(false, "damaged.pdf opened");
  } catch (const Error& error) {
    Check(error.problem == Problem::Damaged, "damaged.pdf not reported as damaged");
  }
}

struct Expected {
  const char* title;
  unsigned level;
  int page;
};

// The outline of bookmarks.pdf, written by make_test_pdfs.py. The /Next
// link of the last bookmark loops back to the first and must be ignored.
const Expected OUTLINE_EXPECTED[] = {
    {"Introduction", 1, 0},                                                      // explicit destination
    {"Kapitel 1 \xe2\x80\x93 \xc3\x9c" "ber \xe4\xb8\xad\xe6\x96\x87", 1, 1}, // UTF-16 title, GoTo action
    {"Section 1.1", 2, 2},                                                       // name tree, string object
    {"De\xef\xac\x81nition of terms", 2, 3},                                  // PDFDocEncoding, old /Dests
    {"Appendix", 1, 4},                                                          // string object title, page number
    {"2013\u5e74 \u534e\u590f\u8fb9\u7f18\uff1a\u5386\u53f2\u8bb0\u5fc6\u4e0e\u65cf\u7fa4\u8ba4\u540c \u0939\u093f\u0928\u094d\u0926\u0940", 1, 4},  // literal UTF-16
    {"\u7b2c\u4e09\u7ae0\u3000\u6c11\u65cf\u53f2\u7814\u7a76\u7684\u8fb9\u7f18\u7406\u8bba", 1, 4},  // lost the byte 09 of U+4E09
    {"\u4e2d\u56fd\u6ca1\u6709\u8fb9\u754c", 1, 4},                               // lost the byte 09 of U+6709
    {"\u4e2d\u6587\u76ee\u5f55", 1, 4},                                           // odd length, but only a zero at the end
    {"No target", 1, -1},
};

void CheckOutline(const std::vector<OutlineItem>& outline, const std::string& name) {
  Check(outline.size() == std::size(OUTLINE_EXPECTED), name + ": wrong number of bookmarks");
  for (size_t i = 0; i < outline.size(); ++i) {
    const auto& want = OUTLINE_EXPECTED[i];
    Check(outline[i].title == want.title, name + ": wrong title of bookmark " + std::to_string(i + 1));
    Check(outline[i].level == want.level, name + ": wrong level of bookmark " + std::to_string(i + 1));
    Check(outline[i].page == want.page, name + ": wrong page of bookmark " + std::to_string(i + 1));
  }
}

void CheckOutlines(const fs::path& data) {
  const auto marked = OpenDocument(ReadPdfFile(data / "bookmarks.pdf"));
  CheckOutline(marked->Outline(), "bookmarks.pdf");
  Check(marked->Pages().size() == 5, "bookmarks.pdf should have 5 pages");
  Check(OpenDocument(ReadPdfFile(data / "pages.pdf"))->Outline().empty(), "pages.pdf has bookmarks");
}

// Titles as they are stored: in a compressed object stream, escaped, in hex,
// and damaged in a way that fits two titles.
void CheckTitleRepairs() {
  const std::string three = "\\376\\377\x7b\x2c\x4e\x7a\xe0";   // U+7B2C U+4E09 U+7AE0 without the 09
  const std::string objects = "1 0 << /Title (" + three + ") >>";
  std::string packed(compressBound(objects.size()), '\0');
  uLongf size = packed.size();
  Check(compress(reinterpret_cast<Bytef*>(packed.data()), &size, reinterpret_cast<const Bytef*>(objects.data()), objects.size()) == Z_OK, "compress");
  packed.resize(size);
  auto repairs = FindTitleRepairs("<< /Type /ObjStm /N 1 >> stream\r\n" + packed + "\nendstream");
  Check(repairs.size() == 1 && repairs.begin()->second == "\u7b2c\u4e09\u7ae0", "title in an object stream");
  Check(repairs.count(TitleKey("\u7b2c\u4e7a")) == 1, "title found by what Poppler reads");

  repairs = FindTitleRepairs("/Title <feff 7B2C 4E7A E0>");
  Check(repairs.size() == 1 && repairs.begin()->second == "\u7b2c\u4e09\u7ae0", "title in hex");

  // Without its last byte this reads the same as an intact title.
  repairs = FindTitleRepairs("<FEFF4E2D56FD67> <FEFF4E2D56FD>");
  Check(repairs.size() == 1 && repairs.begin()->second.empty(), "ambiguous title");
}

std::wstring Part(const PageText& text, TextRange range) { return text.text.substr(range.start, range.end - range.start); }

TextRange Only(const PageText& text, std::wstring_view query, const std::string& what) {
  const auto matches = FindInText(text.text, query);
  Check(matches.size() == 1, what + ": " + std::to_string(matches.size()) + " matches instead of 1");
  return matches.front();
}

void CheckText(const fs::path& data) {
  auto document = OpenDocument(ReadPdfFile(data / "text.pdf"));
  const auto simple = document->Text(0);
  Check(!simple.scanned && simple.boxes.size() == simple.text.size(), "text.pdf page 1 has no text");
  Check(simple.text.starts_with(L"Winter caf\u00e9 of"), "kerning, word gap or accent read wrongly");
  Check(Part(simple, Only(simple, L"WINTER CAFE OFFICE", "case, accent and ligature")).starts_with(L"Winter"), "wrong match");
  Only(simple, L"hyphenated word", "a word divided at a line end");
  Check(FindInText(simple.text, L"winter", {true, false}).empty(), "match case ignored");
  Check(FindInText(simple.text, L"wint", {false, true}).empty() && FindInText(simple.text, L"winter", {false, true}).size() == 1, "whole words ignored");
  Check(!CanFind(L"  ") && CanFind(L"a"), "CanFind");

  // The text starts at x 72, its baseline at y 700, in 20 point letters.
  const auto areas = MarkedAreas(simple, {0, 6});
  Check(areas.size() == 1, "one word is marked in several places");
  const double left = areas[0].left / 65535.0 * 612, right = areas[0].right / 65535.0 * 612;
  const double top = 792 - areas[0].top / 65535.0 * 792, bottom = 792 - areas[0].bottom / 65535.0 * 792;
  Check(std::abs(left - 72) < 2 && right > 115 && right < 135, "the word is marked at the wrong x");
  Check(top > 712 && top < 725 && bottom > 690 && bottom < 701, "the word is marked at the wrong y");
  const double aspect = 792.0 / 612, y = (792 - 705) / 792.0;
  Check(IsOnText(simple, 80 / 612.0, y) && !IsOnText(simple, 0.9, 0.9), "IsOnText");
  Check(NearestGap(simple, 0, y, aspect) == 0, "the gap before the first letter");
  Check(Part(simple, WordAt(simple, NearestCharacter(simple, 100 / 612.0, y, aspect))) == L"Winter", "WordAt");
  Check(Part(simple, LineAt(simple, simple.text.find(L"second"))) == L"second line, hyphen-", "LineAt");

  Check(document->Text(1).text == L"\u4e2d\u6587\u641c\u7d22\u6d4b\u8bd5", "ToUnicode map read wrongly");
  Check(document->Text(2).text == L"\u4e2d\u534e\u5b57\u5178", "GBK text read wrongly");

  // Cropped to 400 x 300 and turned clockwise: the baseline at y 300, a
  // third of the way up, runs down the page a third from its left.
  const auto turned = document->Text(3);
  Check(turned.text == L"Corner", "rotated page read wrongly");
  const auto corner = MarkedAreas(turned, {0, 6});
  Check(corner.size() == 1 && std::abs(corner[0].top / 65535.0 * 400 - 50) < 3 && corner[0].left / 65535.0 * 300 > 90 &&
    corner[0].right / 65535.0 * 300 < 125 && corner[0].bottom - corner[0].top > corner[0].right - corner[0].left, "rotated text is marked in the wrong place");

  Check(document->Text(4).scanned && document->Text(4).text.empty(), "the picture of text is not taken for a scan");
}

void CheckReadable() {
  const std::wstring source = L"a trans-\nlation of\n\ufb01nd caf\u00e9\u2014\u4e2d\n\u6587 well-\nknown";
  const auto joined = MakeReadable(source);
  Check(joined.text == L"a translation of find caf\u00e9\u2014\u4e2d\u6587 wellknown", "readable text");
  Check(MakeReadable(source, true).text.ends_with(L"well-known"), "the hyphen was not kept");
  // Both halves of the divided word lead to it, and it leads back to them.
  const size_t word = joined.text.find(L"translation");
  Check(joined.Find(source.find(L"trans")) == word && joined.Find(source.find(L"lation")) == word + 5, "place in a divided word");
  Check(joined.starts[word] == source.find(L"trans") && joined.ends[word + 10] == source.find(L" of"), "range of a divided word");
  Check(joined.Find(source.find(L'\ufb01')) == joined.text.find(L"find") && joined.Find(source.size()) == joined.text.size(),
    "place of a ligature");
}

void CheckTextWorker(const fs::path& data) {
  using Kind = TextWorker::Answer::Kind;
  std::atomic<int> told{0};
  TextWorker worker([&] { ++told; });
  worker.Open(data / "text.pdf", 6);
  const auto find = [&](const wchar_t* query, bool backwards, TextWorker::Place from) {
    worker.Find({query, {}, backwards, from});
    Check(worker.WaitFind(60000), "the search did not end");
    for (auto& answer : worker.Take()) {
      if (answer.kind == Kind::Found || answer.kind == Kind::Missing) return answer;
    }
    throw std::runtime_error("the search ended without an answer");
  };
  auto answer = find(L"corner", false, {0, 0});
  Check(answer.kind == Kind::Found && answer.page == 3 && !answer.wrapped && answer.range == TextRange{0, 6}, "find forwards");
  answer = find(L"winter", false, {0, 3});
  Check(answer.kind == Kind::Found && answer.page == 0 && answer.wrapped, "find round the end back to the same page");
  answer = find(L"corner", true, {1, 0});
  Check(answer.kind == Kind::Found && answer.page == 3 && answer.wrapped, "find backwards round the start");
  answer = find(L"nowhere", false, {2, 1});
  Check(answer.kind == Kind::Missing && answer.scans, "found what is not there, or skipped a scan silently");

  worker.Copy({0, 7}, {2, 1});
  std::wstring copied;
  for (int i = 0; i < 600 && copied.empty(); ++i) {
    for (auto& each : worker.Take()) {
      if (each.kind == Kind::Copied) copied = each.text;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  Check(copied.starts_with(L"caf\u00e9") && copied.ends_with(L"ated word\n\u4e2d\u6587\u641c\u7d22\u6d4b\u8bd5\n\u4e2d"), "copying over several pages");
  worker.Close();
  Check(!worker.Text(0), "text kept after closing");
  Check(told > 0, "the worker never told of its answers");
}

void Run() {
  const fs::path data = fs::path(XMR_TEST_DATA);

  Check(HasPdfExtension("a.PDF") && HasPdfExtension("b.pdf") && !HasPdfExtension("c.md"), "extension check");
  Check(HasPdfSignature("%PDF-1.7\n") && HasPdfSignature("junk\r\n%PDF-1.4") && !HasPdfSignature("# Title"), "signature check");
  Check(!HasPdfSignature("# Notes\n\nFiles starting with `%PDF-` open as PDF.\n") && !HasPdfSignature("%PDF-\n"), "signature mentioned in text accepted");
  Check(!HasPdfSignature(std::string(1100, ' ') + "%PDF-1.4"), "signature beyond 1024 bytes accepted");

  // A Unicode name, and a PDF without the extension, are both found.
  const fs::path folder = fs::temp_directory_path() / "xmr-pdf-test-\u00e9\u4e2d";
  fs::create_directories(folder);
  const fs::path unicode = folder / "\u0420\u0443\u0441\u0441\u043a\u0438\u0439 \u6587\u6863.pdf";
  const fs::path bare = folder / "no-extension";
  fs::copy_file(data / "pages.pdf", unicode, fs::copy_options::overwrite_existing);
  fs::copy_file(data / "pages.pdf", bare, fs::copy_options::overwrite_existing);
  const fs::path marked = folder / "\u0417\u0430\u043a\u043b\u0430\u0434\u043a\u0438 \u4e66\u7b7e.pdf";
  fs::copy_file(data / "bookmarks.pdf", marked, fs::copy_options::overwrite_existing);
  const bool found = IsPdfFile(unicode) && IsPdfFile(bare) && !IsPdfFile(data / "make_test_pdfs.py");
  const auto bytes = ReadPdfFile(unicode);
  const auto unicodeOutline = OpenDocument(ReadPdfFile(marked))->Outline();
  fs::remove_all(folder);
  CheckOutline(unicodeOutline, "Outline from a Unicode path");
  Check(found, "IsPdfFile");
  Check(bytes.size() == fs::file_size(data / "pages.pdf"), "ReadPdfFile on a Unicode path");
  try {
    ReadPdfFile(data / "missing.pdf");
    Check(false, "a missing file was read");
  } catch (const Error& error) {
    Check(error.problem == Problem::Unreadable, "missing file not reported as unreadable");
  }

  CheckDocuments(data);
  CheckOutlines(data);
  CheckTitleRepairs();
  CheckText(data);
  CheckReadable();
  CheckTextWorker(data);
}

} // namespace

int main() {
  int result = 0;
  try {
    Run();
    std::cout << "PDF tests passed\n";
  } catch (const std::exception& error) {
    std::cerr << "FAILED: " << error.what() << "\n";
    result = 1;
  }
  return result;
}