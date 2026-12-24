/************************************************************************
 *
 *  xmr - PDF Text Worker
 *
 *  FILE:      PdfTextWorker.h
 *
 *  PURPOSE:   Reads, searches and gathers the text of a PDF on a thread
 *             of its own, so neither the window nor the drawing of pages
 *             waits for it. One page is done at a time: first the pages
 *             the window needs now, then the search, then a copy. The
 *             text of the pages is kept, up to 64 MB. Port of WinMR
 *             src/pdftextworker.h.
 *
 *             `notify` is called on the worker thread when there are
 *             answers to Take(). No window dependency.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#pragma once

#include "core/PdfText.h"

#include <compare>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace xmr::pdf {

class TextWorker {
public:
  static constexpr size_t End = static_cast<size_t>(-1);   // the end of a page's text

  struct Place {
    int page = 0;
    size_t at = 0;
    auto operator<=>(const Place&) const = default;
  };
  struct Query {
    std::wstring text;
    FindOptions options;
    bool backwards = false;
    Place from;                  // the search wraps round to here
  };
  struct Answer {
    enum class Kind { Page, Searching, Found, Missing, Copied };
    Kind kind = Kind::Page;
    int page = 0;                // read, being searched, or with the match
    TextRange range;             // Found
    bool wrapped = false;        // Found past the end (or start) of the file
    bool scans = false;          // Missing: some pages are pictures without text
    std::wstring text;           // Copied
  };

  explicit TextWorker(std::function<void()> notify);
  ~TextWorker();                 // ends the thread
  TextWorker(const TextWorker&) = delete;
  TextWorker& operator=(const TextWorker&) = delete;

  // Forgets the text, and every task, of the document before. The file is
  // opened when its text is first needed.
  void Open(const std::filesystem::path& path, int pageCount);
  void Close();

  // The text of a page if it has been read.
  std::shared_ptr<const PageText> Text(int page);
  // Replaces the pages to read next.
  void Want(std::vector<int> pages);

  // Replaces a search under way. It ends in one Found or Missing answer.
  void Find(Query query);
  void CancelFind();
  // Waits for the search to end; false when it takes longer.
  bool WaitFind(unsigned milliseconds);

  // Gathers the text between two places; ends in one Copied answer.
  void Copy(Place from, Place to);
  void CancelCopy();

  std::vector<Answer> Take();

private:
  struct State;
  std::unique_ptr<State> state;
};

} // namespace xmr::pdf
