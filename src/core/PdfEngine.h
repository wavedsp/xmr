/************************************************************************
 *
 *  xmr - PDF Engine
 *
 *  FILE:      PdfEngine.h
 *
 *  PURPOSE:   Opens PDF files with Poppler, draws their pages into plain
 *             pixels and reads their bookmarks and text. Counterpart of WinMR
 *             src/pdfengine.h, which uses Windows.Data.Pdf and PDFio.
 *
 *             No window dependency, so it is unit tested on its own. A
 *             Document is used by one thread at a time.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace xmr::pdf {

// Why a file could not be opened; each has its own message for the user.
enum class Problem { Unreadable, TooLarge, Password, Damaged, Unsupported };

// The user-facing message is what() (UTF-8), ready for the status line.
class Error : public std::runtime_error {
public:
  Error(Problem problem, const std::string& message) : std::runtime_error(message), problem(problem) {}
  Problem problem;
};

// The fixed text for a password-protected file.
inline constexpr const char* PasswordMessage =
  "This PDF is password protected; password-protected PDFs are not supported yet.";

// Files are read into memory whole, so the size is capped.
inline constexpr uintmax_t MaxPdfBytes = 512ull * 1024 * 1024;

// Page size in points (1/72 inch), with the page's rotation applied.
struct PageSize {
  double width = 0;
  double height = 0;
};

// 32-bit BGRA pixels, top row first, no padding, fully opaque.
struct Bitmap {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> pixels;
};

// One bookmark, in document order; children follow their parent.
struct OutlineItem {
  std::string title;     // UTF-8, never empty
  unsigned level = 1;    // 1 for a top-level bookmark
  int page = -1;         // 0-based target page, -1 when it has none
};

// A place on the page in 1/65535 of its width and height, from its top left
// corner as shown (rotation and crop box applied).
struct TextBox {
  uint16_t left = 0, top = 0, right = 0, bottom = 0;
  bool Empty() const { return right <= left || bottom <= top; }
};

struct PageText {
  std::wstring text;             // words separated by spaces, lines by '\n'
  std::vector<TextBox> boxes;    // one per character, empty for spaces and line ends
  bool scanned = false;          // no text, only pictures, which may show some
};

// Bookmarks beyond these limits are left out.
inline constexpr size_t MaxOutlineItems = 10000;
inline constexpr unsigned MaxOutlineDepth = 32;

class Document {
public:
  virtual ~Document() = default;
  // Collected when the document is opened.
  const std::vector<PageSize>& Pages() const { return pages; }
  // `width` x `height` pixels on a white background; throws on failure.
  virtual Bitmap Render(int page, int width, int height) = 0;
  // The bookmarks, empty when the file has none.
  virtual std::vector<OutlineItem> Outline() = 0;
  // The text of a page; empty when it has none or cannot be read.
  virtual PageText Text(int page) = 0;
protected:
  std::vector<PageSize> pages;
};

// Takes the whole file; throws Error (Password, Damaged, Unsupported).
std::unique_ptr<Document> OpenDocument(std::vector<uint8_t> bytes);

// True for a ".pdf" name (any case).
bool HasPdfExtension(const std::filesystem::path& path);

// True when "%PDF-<digit>" starts a line in the first 1024 bytes.
bool HasPdfSignature(std::string_view head);

// A file to show as PDF: by extension, or by its signature whatever its name.
bool IsPdfFile(const std::filesystem::path& path);

// The whole file; throws Error (Unreadable, TooLarge).
std::vector<uint8_t> ReadPdfFile(const std::filesystem::path& path);

} // namespace xmr::pdf
