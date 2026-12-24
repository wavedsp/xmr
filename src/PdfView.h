/************************************************************************
 *
 *  xmr - PDF View
 *
 *  FILE:      PdfView.h
 *
 *  PURPOSE:   Shows a PDF as one column of pages, in the place of the
 *             reader. Port of WinMR src/pdfview.h.
 *
 *             A worker thread owns the document: it opens the file, reads
 *             the bookmarks and renders pages, so the window never waits
 *             for Poppler. Only the pages in view and one either side are
 *             rendered, at the screen's real resolution, and a small
 *             cache keeps the most recent ones.
 *
 *             Text is selected with the mouse, copied and found. A second
 *             worker (core/PdfTextWorker.h) reads it when it is first
 *             needed. What it is busy with, or could not find, shows in a
 *             small notice at the bottom.
 *
 *             `changed` is called whenever State() changes (page, zoom,
 *             load, error).
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#pragma once

#include "core/PdfEngine.h"
#include "core/PdfTextWorker.h"

#include <gtkmm.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace xmr {

struct PdfState {
    enum class Phase { Empty, Loading, Ready, Failed };
    Phase phase = Phase::Empty;
    std::string message;          // why the file could not be shown
    int page = 0;                 // 1-based, the page at the middle of the view
    int pages = 0;
    int zoom = 0;                 // the zoom in effect, percent
    bool fitWidth = true;
    bool rendered = false;        // every page in view is drawn at full quality
    std::uint64_t document = 0;   // changes each time a (re)loaded document is shown
    bool operator==(const PdfState&) const = default;
};

// Reading place: a page (0-based) and how far down it the view's top is.
struct PdfPosition {
    int page = 0;
    double fraction = 0;
};

struct PdfFind {
    // Next: past the selection. Here: from its start, while the query is
    // typed. Edge: from the start of the file (backwards: the end).
    enum class From { Next, Here, Edge };
    std::wstring text;
    bool backwards = false;
    From from = From::Next;
    pdf::FindOptions options;
};

class PdfView {
public:
    static constexpr int MinZoom = 20;
    static constexpr int MaxZoom = 400;
    static constexpr int MaxFitZoom = 200;

    std::function<void()> changed;

    PdfView();
    ~PdfView();
    PdfView(const PdfView&) = delete;
    PdfView& operator=(const PdfView&) = delete;

    Gtk::ScrolledWindow& Widget() { return scroller; }
    // The widget the pages are drawn on, for watching the mouse over them.
    Gtk::Widget& Pages();
    void Focus();

    // Starts loading `path` and shows it at `position` and `zoom` (0 = fit
    // width) when it is ready. With `reload` the same file is read again and
    // the current place and zoom are kept; if the new copy cannot be opened
    // the old one stays on screen.
    void Open(const std::filesystem::path& path, PdfPosition position, int zoom, bool reload);
    // Releases the document and the page bitmaps.
    void Close();
    const std::filesystem::path& Path() const { return path; }

    // Percent from MinZoom to MaxZoom, or 0 for fit width.
    void SetZoom(int percent);
    int Zoom() const { return zoom; }

    const PdfState& State() const { return state; }
    PdfPosition Position() const;
    // The vertical scroll offset in pixels; it changes whenever the view moves.
    int ScrollOffset() const { return scrollY; }

    const std::vector<pdf::OutlineItem>& Outline() const { return outline; }
    // Scrolls the top of `page` (0-based) to the top of the view.
    void GoToPage(int page);

    enum class FindState { Idle, Searching, Found, Missing };

    // Selects the next match and shows it, now or when the search gets to
    // it. It wraps round. With `wait`, returns after that many milliseconds
    // at most if it is still searching.
    FindState Find(PdfFind query, unsigned wait = 0);
    void CancelFind();
    // Puts the selected text on the clipboard, for many pages a moment later.
    void Copy();
    void SelectAll();
    bool HasSelection() const;
    bool CanSelect() const { return documentGeneration != 0; }

    // The text at a point of Pages(), for looking it up. Page -1 when there
    // is none: beside the text, or on a page that is not read yet (`unread`).
    struct TextSpot {
        int page = -1;
        std::size_t at = 0;      // the character in PageText::text
        bool selected = false;   // within the selection
        bool unread = false;
        std::shared_ptr<const pdf::PageText> text;
    };
    TextSpot SpotAt(double x, double y) const;
    // The start of the selection; page -1 without one.
    TextSpot SelectionSpot() const;
    // The selected characters of a page that has been read.
    std::optional<pdf::TextRange> SelectedRange(int page) const;
    // The selected text; none when it is longer than `limit`. Empty when a
    // page of it is still to be read.
    std::optional<std::wstring> SelectedText(std::size_t limit) const;
    // Where a range of a page's text is in Pages(), cut to the view; none
    // when it is out of view.
    std::optional<Gdk::Rectangle> PlaceOf(int page, pdf::TextRange range) const;

    void SetColors(const Gdk::RGBA& background, const Gdk::RGBA& border, const Gdk::RGBA& ink);

private:
    class Canvas;
    struct Shared;
    struct Cached {
        std::uint64_t generation = 0;   // the document it was rendered from
        int width = 0;
        int height = 0;
        std::size_t bytes = 0;
        Glib::RefPtr<Gdk::Texture> texture;   // null for a page that cannot be drawn
    };
    struct Size {
        int width = 0;
        int height = 0;
    };

    // One end of the selection: the character, word or line at a point on a
    // page. `placed` once the page's text is known and start and end are set.
    struct Mark {
        int page = 0;
        double x = 0;
        double y = 0;
        bool placed = false;
        std::size_t start = 0;
        std::size_t end = 0;
    };
    enum class Unit { Character, Word, Line };

    void Clear();
    void Layout();
    void SyncAdjustments();
    void Scrolled();
    void ScrollTo(int x, int y);
    PdfPosition Anchor() const;
    void Restore(PdfPosition position);
    void Pump();
    void Schedule();
    Size Target(int page) const;
    void Draw(const Glib::RefPtr<Gtk::Snapshot>& snapshot);
    bool Key(guint key, Gdk::ModifierType modifiers);
    void Report();
    double DeviceScale() const;
    int FitZoom() const;

    void BuildMouse();
    int PageLeft(int page) const;
    std::pair<int, int> VisiblePages() const;
    Mark PointAt(double x, double y, bool nearest) const;
    void Press(int count, double x, double y, bool extend);
    void Drag(double x, double y);
    bool DragStep();
    void Release();
    void SetTextCursor();
    void ClearSelection();
    void ForgetText();
    bool Place(Mark& mark);
    void PlaceMarks();
    std::optional<pdf::TextRange> Selected(int page) const;
    void WantText();
    void PumpText();
    void Reveal(int page, pdf::TextRange range);
    void Notice(const Glib::ustring& words, bool brief);
    Gdk::Rectangle OnPage(int page, const pdf::TextBox& box) const;
    void DrawSelection(const Glib::RefPtr<Gtk::Snapshot>& snapshot, int page);
    void DrawNotice(const Glib::RefPtr<Gtk::Snapshot>& snapshot);

    Gtk::ScrolledWindow scroller;
    std::unique_ptr<Canvas> canvas;
    std::unique_ptr<Shared> shared;
    Glib::Dispatcher answered;
    sigc::connection settle;
    std::vector<sigc::connection> connections;

    std::filesystem::path path;
    std::uint64_t nextGeneration = 0;
    std::uint64_t openGeneration = 0;       // the latest open asked for
    std::uint64_t documentGeneration = 0;   // the document whose pages are shown
    std::vector<pdf::PageSize> points;
    std::vector<int> tops;
    std::vector<int> widths;
    std::vector<int> heights;
    std::map<int, Cached> cache;
    std::size_t cacheBytes = 0;
    std::vector<pdf::OutlineItem> outline;

    int zoom = 0;                           // as asked for, 0 = fit width
    int viewWidth = 0;
    int viewHeight = 0;
    int contentWidth = 0;
    int contentHeight = 0;
    int scrollX = 0;
    int scrollY = 0;
    double drawnScale = 1;                  // pixels per unit the pages were last asked for at
    bool syncing = false;                   // the scroll bars are being set by the program
    bool drawn = false;
    PdfPosition pending;                    // where to go once the document is there
    PdfState state;
    PdfState reported;
    Gdk::RGBA background{"#0a0e14"};
    Gdk::RGBA border{"#333"};
    Gdk::RGBA ink{"#b3b1ad"};

    Glib::Dispatcher textAnswered;
    std::unique_ptr<pdf::TextWorker> worker;
    std::vector<int> wishes;                // the pages the worker was last asked for
    Mark anchor;                            // where the selection began
    Mark caret;                             // where it goes to
    Unit unit = Unit::Character;
    bool marked = false;                    // there is a selection from anchor to caret
    bool started = false;                   // anchor is set, for Shift+click
    bool pressed = false;                   // the left button is down
    bool emptyTold = true;                  // that the page pressed on has no text
    double pressX = 0;
    double pressY = 0;
    double mouseX = -1;                     // -1 while the mouse is elsewhere
    double mouseY = -1;
    int hoverPage = -1;                     // read for the shape of the mouse pointer
    bool overText = false;
    bool copyWaits = false;                 // for the ends of the selection
    bool copying = false;
    FindState findState = FindState::Idle;
    PdfFind finding;
    bool findWaits = false;                 // for the document to open
    Glib::ustring notice;
    sigc::connection dragTimer;             // scrolls while the mouse is dragged outside
    sigc::connection noticeTimer;
    sigc::connection searchTimer;           // a search this long says that it is under way
};

} // namespace xmr
