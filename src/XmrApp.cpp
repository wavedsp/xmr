/************************************************************************
 *
 *  xmr - Markdown, PDF and EPUB Reader for Linux, GTKMM 4 port of WinMR
 *
 *  FILE:      XmrApp.cpp
 *
 *  PURPOSE:   The main window. Tabs for up to twenty files in at most two
 *             rows, a toolbar, an optional find bar, the contents sidebar
 *             and the read-only reader, with a status line at the bottom.
 *             Follows WinMR src/main.cpp feature for feature: open files
 *             are polled and reloaded when they change, links are checked
 *             before anything is opened, and the session (tabs, reading
 *             positions, folded contents, theme, window size) is kept in
 *             a settings file.
 *
 *             WinMR streams RTF into RichEdit. Here the platform-free
 *             renderer in core/MdDocument produces plain text and style
 *             spans, which become GtkTextTags over a GtkTextBuffer. Tables
 *             are laid out with tab stops measured from their cells, and
 *             the grid lines and quote bars are drawn over the text.
 *
 *             PDF files are shown by PdfView in the reader's place, with
 *             their bookmarks as the contents. EPUB books become Markdown
 *             in core/Epub and are read like any other document.
 *
 *             A second launch hands its files to the running window
 *             through GApplication, the counterpart of WinMR's
 *             WM_COPYDATA hand-over.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR from the sources of
 *                     xmdv: PDF, EPUB, translation, document history
 *
 ************************************************************************/

#include "XmrApp.h"

#include "BookPictures.h"
#include "HelpWindow.h"
#include "PdfView.h"
#include "TranslatePopup.h"
#include "core/Chapters.h"
#include "core/Dictionary.h"
#include "core/Epub.h"
#include "core/MdDocument.h"
#include "core/PdfEngine.h"
#include "core/Text.h"
#include "version.h"

#include <gtkmm.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#ifndef XMR_INSTALL_ASSET_DIR
#define XMR_INSTALL_ASSET_DIR "/usr/local/share/xmr/assets"
#endif

namespace xmr {
namespace {

using Clock = std::chrono::steady_clock;

// ===== Constants =====

constexpr const char* kAppId = "org.tianwang.xmr";
constexpr const char* kSettingsGroup = "xmr";

// The tab strip shows every open file, ten to a row in at most two rows, so
// nothing is ever scrolled out of sight. Opening more is refused with a
// warning.
constexpr std::size_t kMaxTabs = 20;
constexpr std::size_t kTabsPerRow = 10;
constexpr int kTabRowHeight = 38;

// The sidebar lists at most this many headings. Each row is a list item
// with its own widgets, so a generated file with a million headings would
// otherwise stall the window.
constexpr std::size_t kMaxContents = 2000;

// Chrome heights in pixels, as WinMR lays them out at 96 dpi.
constexpr int kToolbarHeight = 40;
constexpr int kFindBarHeight = 36;
constexpr int kStatusHeight = 25;
constexpr int kCaptionHeight = 32;

// The text size, WinMR's: percent of the normal size, in steps of 10.
constexpr int kMinTextScale = 50;
constexpr int kMaxTextScale = 250;
constexpr int kScaleStep = 10;
constexpr double kHeadingPoints[] = {22, 19, 17, 15, 14, 13};
constexpr double kBodyPoints = 12;
constexpr double kTablePoints = 11;

// Documents remembered in [History], with their place and folding.
constexpr std::size_t kMaxHistory = 200;

// Hover translation: how long the mouse must rest, and the longest
// selection looked up.
constexpr unsigned kHoverRest = 500;
constexpr std::size_t kMaxTranslated = 200;
constexpr unsigned kInactiveRest = 100;   // longer than X11 moves the focus when a menu closes
constexpr int kMinimumHeight = 420;

constexpr int kDefaultSidebar = 280;
constexpr int kMinimumSidebar = 180;
constexpr int kMaximumSidebar = 600;
constexpr int kMinimumReader = 320;

// Reader insets: 28 pixels at the sides, 18 above and below.
constexpr int kReaderInsetX = 28;
constexpr int kReaderInsetY = 18;

// Heading jumps and search hits leave this much context above the target.
constexpr int kRevealGap = 24;

// Inline pictures, as WinMR: files up to 32 MB, and anything larger than
// 2000 pixels on a side is shrunk once when decoded. U+FFFC holds a
// picture's place in the text.
constexpr std::uintmax_t kMaxPictureBytes = 32U * 1024U * 1024U;
constexpr int kMaxPicturePixels = 2000;
constexpr const char* kObjectCharacter = "\xEF\xBF\xBC";

// ===== Palettes =====

// The window chrome. The document colours come from core::Colors.
struct Chrome {
    core::Theme theme;
    const char* name;
    bool dark;
    core::Rgb background;
    core::Rgb sidebar;
    core::Rgb surface;
    core::Rgb foreground;
    core::Rgb muted;
    core::Rgb accent;
    core::Rgb title;
};

const Chrome kAyuDark{core::Theme::AyuDark, "Ayu Dark", true,
                      {10, 14, 20}, {7, 10, 14}, {19, 23, 33}, {179, 177, 173},
                      {98, 106, 115}, {57, 186, 230}, {255, 143, 64}};
const Chrome kAyuLight{core::Theme::AyuLight, "Ayu Light", false,
                       {250, 250, 250}, {245, 245, 245}, {231, 232, 233}, {87, 95, 102},
                       {134, 140, 145}, {57, 158, 230}, {250, 141, 62}};

// Toolbar buttons in order; widths in pixels as in WinMR.
enum class Command { Open, Find, Edit, Reload, Print, Contents, Theme, Help, About };

struct ToolButton {
    Command command;
    int width;
};

constexpr ToolButton kButtons[] = {
    {Command::Open, 68},     {Command::Find, 68},     {Command::Edit, 123}, {Command::Reload, 68},
    {Command::Print, 68},    {Command::Contents, 94}, {Command::Theme, 94}, {Command::Help, 60},
    {Command::About, 68}};

// ===== Helpers =====

core::Rgb Mix(core::Rgb a, core::Rgb b, int percent)
{
    const auto mix = [percent](int from, int to) {
        return static_cast<std::uint8_t>((from * (100 - percent) + to * percent) / 100);
    };
    return {mix(a.red, b.red), mix(a.green, b.green), mix(a.blue, b.blue)};
}

/*****************************************************************************
 * ToRgba
 *
 * Converts a palette entry to the colour type GTK tags and snapshots take.
 *
 *****************************************************************************/
Gdk::RGBA ToRgba(core::Rgb color, double alpha = 1.0)
{
    Gdk::RGBA result;
    result.set_rgba(color.red / 255.0, color.green / 255.0, color.blue / 255.0, alpha);
    return result;
}

/*****************************************************************************
 * Css
 *
 * Formats a palette entry for the generated style sheet.
 *
 *****************************************************************************/
std::string Css(core::Rgb color, double alpha = 1.0)
{
    std::ostringstream text;
    text << "rgba(" << static_cast<int>(color.red) << ',' << static_cast<int>(color.green) << ','
         << static_cast<int>(color.blue) << ',' << alpha << ')';
    return text.str();
}

/*****************************************************************************
 * DisplayName
 *
 * File names are bytes on Linux. Labels need UTF-8, so names in another
 * encoding are shown with escapes rather than rejected by GTK.
 *
 *****************************************************************************/
std::string DisplayName(const std::filesystem::path& path)
{
    return Glib::filename_display_name(path.string());
}

std::string DisplayBaseName(const std::filesystem::path& path)
{
    return Glib::filename_display_basename(path.string());
}

/*****************************************************************************
 * LowerAscii
 *
 * Link schemes and file extensions are ASCII; a locale-aware lower case
 * could change other bytes of a UTF-8 path.
 *
 *****************************************************************************/
std::string LowerAscii(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
    });
    return text;
}

bool StartsWith(const std::string& text, const char* prefix)
{
    return text.rfind(prefix, 0) == 0;
}

// Picture files the window draws inline, and opens in the default viewer
// when clicked. WinMR's list; formats gdk-pixbuf has no loader for fall
// back to a link when they fail to decode.
bool IsPicture(const std::filesystem::path& path)
{
    static const std::set<std::string> kExtensions = {".png", ".jpg", ".jpeg", ".jpe", ".jfif", ".gif", ".bmp",
                                                      ".dib", ".webp", ".tif", ".tiff", ".ico"};
    return kExtensions.count(LowerAscii(path.extension().string())) != 0;
}

/*****************************************************************************
 * PicturePath
 *
 * The local picture file an image target names, relative to the
 * document's folder, or nothing for a URL or a file that is not a picture.
 * A query or fragment after the name is ignored.
 *
 *****************************************************************************/
std::optional<std::filesystem::path> PicturePath(const std::filesystem::path& folder, const std::string& target)
{
    const auto file = core::DecodeUrl(std::string_view(target).substr(0, target.find_first_of("?#")));
    const auto colon = file.find(':');
    const auto slash = file.find('/');
    // A colon before the first slash means a URL scheme.
    if (file.empty() || (colon != std::string::npos && (slash == std::string::npos || colon < slash))) {
        return std::nullopt;
    }
    const auto path = (folder / file).lexically_normal();
    if (!IsPicture(path)) {
        return std::nullopt;
    }
    return path;
}

// ===== Model types =====

struct Options {
    std::filesystem::path profile;   // --profile <dir>, keeps tests away from the real settings
    std::filesystem::path report;    // --report <file>, where --smoke-test writes its result
    std::vector<std::filesystem::path> paths;
    bool smoke = false;              // --smoke-test, a self-check that leaves settings untouched
};

struct Tab {
    std::filesystem::path path;
    std::string source;              // UTF-8 Markdown of the last good read, for Edit externally
    core::Document document;
    core::Encoding encoding = core::Encoding::Unknown;   // as last read successfully
    // Last good read, or before the first good read, the last failed
    // attempt, so a file that cannot be read is retried only after it
    // changes.
    std::filesystem::file_time_type modified{};
    std::uintmax_t size = 0;
    // Reading position the user wants: the character at the top of the
    // view. WinMR keeps a pixel position; a character survives zoom,
    // theme and width changes.
    long scroll = 0;
    // A reload can show a shorter document that cannot scroll as far as
    // `scroll`, e.g. a file caught while being rewritten. While the reader
    // stays parked at the end the wanted place is kept, so the finished
    // file comes back at the old position.
    bool clamped = false;
    std::set<std::string> collapsed;   // slugs of folded sidebar entries
    bool loaded = false;               // restored tabs load only when first shown
    bool folded = false;               // PDF, EPUB: the first fold to the top level was done
    bool hoverTranslate = false;       // Translate on Hover, each document's own

    // PDF: `document` holds only the bookmarks, as headings whose position
    // is a 0-based page, -1 for none.
    bool pdf = false;
    PdfPosition pdfPosition;
    int pdfZoom = 0;                   // 0 fits the width
    std::uint64_t pdfDocument = 0;     // the PdfState::document the bookmarks are from

    // EPUB: `source` is the book as Markdown, `book` the rest of it.
    bool epub = false;
    std::shared_ptr<const epub::Book> book;
    std::shared_ptr<BookPictures> pictures;
};

// What is remembered of a document after its tab is closed, in [History].
struct DocumentRecord {
    std::filesystem::path path;
    long scroll = 0;
    PdfPosition pdfPosition;
    int pdfZoom = 0;
    bool folded = false;
    std::set<std::string> collapsed;
    bool hoverTranslate = false;
};

// A picture the document shows: its size, and how to get at its pixels.
struct PictureSource {
    int width = 0;
    int height = 0;
    std::function<Glib::RefPtr<Gdk::Texture>()> texture;
    std::function<Glib::RefPtr<Gdk::Pixbuf>()> pixbuf;
};

// Column edges of one laid-out table, in pixels from the table's left
// margin, one more than the column count.
struct TableLayout {
    std::vector<int> edges;
};

// Something drawn over the text: quote bars beside a block (`quote` levels
// deep), or a table grid (`table` is its index in Document::tables).
struct Decoration {
    long start = 0;
    long end = 0;
    int table = -1;
    unsigned quote = 0;
};

/*****************************************************************************
 * HeadingItem
 *
 * One contents entry: the index of its heading in the document, and the
 * entries nested under it. GtkTreeListModel asks for the children when a
 * row is expanded.
 *
 *****************************************************************************/
class HeadingItem : public Glib::Object {
public:
    const std::size_t index;
    Glib::RefPtr<Gio::ListStore<HeadingItem>> children;

    static Glib::RefPtr<HeadingItem> create(std::size_t index)
    {
        return Glib::make_refptr_for_instance<HeadingItem>(new HeadingItem(index));
    }

protected:
    explicit HeadingItem(std::size_t value)
        : index(value)
    {
    }
};

/*****************************************************************************
 * PicturePaintable
 *
 * An inline picture in the reader. It stands in the text buffer for the
 * U+FFFC the renderer put there, and draws its texture, asked for only when
 * it comes into view, at whatever size the window gives it, so zoom and width changes only resize it instead of
 * rebuilding the buffer. A picture whose file vanished before it could be
 * shown keeps its place without drawing anything. The interface is the
 * first base, so glibmm adds it to the new GType before Glib::Object
 * creates the instance.
 *
 *****************************************************************************/
class PicturePaintable : public Gdk::Paintable, public Glib::Object {
public:
    static Glib::RefPtr<PicturePaintable> create(PictureSource source)
    {
        return Glib::make_refptr_for_instance<PicturePaintable>(new PicturePaintable(std::move(source)));
    }

    const PictureSource& source() const { return source_; }
    int width() const { return width_; }

    void resize(int width, int height)
    {
        if (width != width_ || height != height_) {
            width_ = width;
            height_ = height;
            invalidate_size();
        }
    }

protected:
    explicit PicturePaintable(PictureSource source)
        : Glib::ObjectBase(typeid(PicturePaintable))
        , Gdk::Paintable()
        , Glib::Object()
        , source_(std::move(source))
    {
    }

    void snapshot_vfunc(const Glib::RefPtr<Gdk::Snapshot>& snapshot, double width, double height) override
    {
        const auto texture = source_.texture ? source_.texture() : Glib::RefPtr<Gdk::Texture>();
        if (!texture) {
            return;
        }
        const graphene_rect_t bounds = GRAPHENE_RECT_INIT(0.0F, 0.0F, static_cast<float>(width),
                                                          static_cast<float>(height));
        gtk_snapshot_append_texture(GTK_SNAPSHOT(snapshot->gobj()), texture->gobj(), &bounds);
    }

    int get_intrinsic_width_vfunc() const override { return width_; }
    int get_intrinsic_height_vfunc() const override { return height_; }

private:
    PictureSource source_;
    int width_ = 1;
    int height_ = 1;
};

/*****************************************************************************
 * ReaderView
 *
 * The read-only text view. GtkTextView has no table borders or paragraph
 * borders, so the window draws quote bars and table grids itself, after
 * the text, through `overlay`. Width changes are reported so tables can be
 * laid out again for the new width.
 *
 *****************************************************************************/
class ReaderView : public Gtk::TextView {
public:
    std::function<void(const Glib::RefPtr<Gtk::Snapshot>&)> overlay;
    std::function<void(int)> widthChanged;

protected:
    void snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) override
    {
        Gtk::TextView::snapshot_vfunc(snapshot);
        if (overlay) {
            overlay(snapshot);
        }
    }

    void size_allocate_vfunc(int width, int height, int baseline) override
    {
        Gtk::TextView::size_allocate_vfunc(width, height, baseline);
        if (width != lastWidth_ && widthChanged) {
            lastWidth_ = width;
            widthChanged(width);
        }
    }

private:
    int lastWidth_ = -1;
};

/*****************************************************************************
 * TabStrip
 *
 * The tab rows. GtkNotebook scrolls or squeezes tabs on one row, but every
 * open file must stay on screen, ten to a row in at most two rows, all the
 * same width and shrinking to fit, exactly as WinMR paints them. Its
 * minimum width keeps five characters of each name readable, which also
 * sets the window's minimum width.
 *
 *****************************************************************************/
class TabStrip : public Gtk::Widget {
public:
    struct Entry {
        std::string name;
        std::string tooltip;
    };

    std::function<void(int)> selected;
    std::function<void(int)> closed;
    std::function<void(int, int)> moved;     // a tab was dragged over another's place
    // Right click on a tab: called with its index just before its menu opens.
    std::function<void(int)> menuOpened;

    TabStrip()
    {
        add_css_class("tabstrip");
        set_overflow(Gtk::Overflow::HIDDEN);
        empty_.set_text("xmr");
        empty_.add_css_class("empty");
        empty_.set_xalign(0.0F);
        empty_.set_parent(*this);
        menu_.set_has_arrow(false);
        menu_.set_parent(*this);

        // A dragged tab changes places with the tabs it is dragged over.
        auto drag = Gtk::GestureDrag::create();
        drag->set_button(1);
        drag->signal_drag_begin().connect([this](double x, double y) {
            dragged_ = tabAt(x, y);
            dragX_ = x;
            dragY_ = y;
            dragging_ = false;
        });
        drag->signal_drag_update().connect([this](double dx, double dy) {
            dragging_ = dragging_ || std::abs(dx) > 8;
            const int target = dragging_ ? tabAt(dragX_ + dx, dragY_ + dy) : -1;
            if (dragged_ >= 0 && target >= 0 && target != dragged_ && moved) {
                moved(dragged_, target);
                dragged_ = target;
            }
        });
        add_controller(drag);
    }

    ~TabStrip() override
    {
        for (auto& item : items_) {
            item->box.unparent();
        }
        empty_.unparent();
        menu_.unparent();
    }

    TabStrip(const TabStrip&) = delete;
    TabStrip& operator=(const TabStrip&) = delete;

    /*************************************************************************
     * sync
     *
     * Brings the tab widgets in line with the open files. Widgets are reused
     * by position, so switching tabs only changes labels and classes.
     *
     *************************************************************************/
    void sync(const std::vector<Entry>& entries, int active)
    {
        while (items_.size() > entries.size()) {
            items_.back()->box.unparent();
            items_.pop_back();
        }
        while (items_.size() < entries.size()) {
            items_.push_back(createItem());
        }
        for (std::size_t i = 0; i < entries.size(); ++i) {
            auto& item = *items_[i];
            item.label.set_text(entries[i].name);
            item.box.set_tooltip_text(entries[i].tooltip);
            item.label.set_tooltip_text(entries[i].tooltip);
            if (static_cast<int>(i) == active) {
                item.box.add_css_class("active");
            } else {
                item.box.remove_css_class("active");
            }
        }
        empty_.set_visible(entries.empty());
        queue_resize();
    }

    int rows() const { return items_.size() > kTabsPerRow ? 2 : 1; }

    void setMenu(const Glib::RefPtr<Gio::MenuModel>& model) { menu_.set_menu_model(model); }

    /*************************************************************************
     * popupMenu
     *
     * Opens the tab menu of tab `index` at (x, y) within that tab.
     *
     *************************************************************************/
    void popupMenu(int index, double x, double y)
    {
        if (index < 0 || index >= static_cast<int>(items_.size())) {
            return;
        }
        if (menuOpened) {
            menuOpened(index);
        }
        const auto& item = *items_[static_cast<std::size_t>(index)];
        menu_.set_pointing_to(Gdk::Rectangle(item.x + static_cast<int>(x), item.y + static_cast<int>(y), 1, 1));
        menu_.popup();
    }

    bool menuVisible() const { return menu_.get_visible(); }
    void popdownMenu() { menu_.popdown(); }

protected:
    Gtk::SizeRequestMode get_request_mode_vfunc() const override
    {
        return Gtk::SizeRequestMode::CONSTANT_SIZE;
    }

    void measure_vfunc(Gtk::Orientation orientation,
                       int,
                       int& minimum,
                       int& natural,
                       int& minimumBaseline,
                       int& naturalBaseline) const override
    {
        minimumBaseline = -1;
        naturalBaseline = -1;
        if (orientation == Gtk::Orientation::VERTICAL) {
            minimum = natural = kTabRowHeight * rows();
            return;
        }
        const int columns = static_cast<int>(std::min(items_.size(), kTabsPerRow));
        minimum = natural = columns > 0 ? 16 + columns * (minimumTabWidth() + 2) : 0;
    }

    /*************************************************************************
     * size_allocate_vfunc
     *
     * WinMR's geometry: tabs at most 190 wide, 2 apart, from x = 8, each row
     * 38 high with the tab 3 below the row top.
     *
     *************************************************************************/
    void size_allocate_vfunc(int width, int height, int) override
    {
        int minimum = 0;
        int natural = 0;
        int minimumBaseline = 0;
        int naturalBaseline = 0;
        empty_.measure(Gtk::Orientation::HORIZONTAL, -1, minimum, natural, minimumBaseline,
                       naturalBaseline);
        empty_.size_allocate(Gtk::Allocation(14, 0, std::max(natural, std::max(0, width - 28)), height),
                             -1);
        const int count = static_cast<int>(items_.size());
        const int perRow = std::min(count, static_cast<int>(kTabsPerRow));
        if (perRow == 0) {
            return;
        }
        const int tabWidth = std::max(1, std::min(190, (width - 16) / perRow - 2));
        for (int i = 0; i < count; ++i) {
            auto& item = *items_[static_cast<std::size_t>(i)];
            auto& box = item.box;
            box.measure(Gtk::Orientation::HORIZONTAL, -1, minimum, natural, minimumBaseline,
                        naturalBaseline);
            box.measure(Gtk::Orientation::VERTICAL, -1, minimum, natural, minimumBaseline,
                        naturalBaseline);
            item.x = 8 + (i % static_cast<int>(kTabsPerRow)) * (tabWidth + 2);
            item.y = (i / static_cast<int>(kTabsPerRow)) * kTabRowHeight + 3;
            box.size_allocate(Gtk::Allocation(item.x, item.y, tabWidth, kTabRowHeight - 3), -1);
        }
        // A popover's parent places it, also when the window is resized under it.
        if (menu_.get_visible()) {
            menu_.present();
        }
    }

private:
    struct Item {
        Gtk::Box box{Gtk::Orientation::HORIZONTAL};
        Gtk::Label label;
        Gtk::Button close;
        int x = 0;                           // allocated place in the strip
        int y = 0;
    };

    std::vector<std::unique_ptr<Item>> items_;
    Gtk::Label empty_;
    Gtk::PopoverMenu menu_;
    int dragged_ = -1;
    double dragX_ = 0;
    double dragY_ = 0;
    bool dragging_ = false;

    int tabAt(double x, double y) const
    {
        for (std::size_t i = 0; i < items_.size(); ++i) {
            const auto& item = *items_[i];
            if (x >= item.x && x < item.x + item.box.get_width() && y >= item.y && y < item.y + item.box.get_height()) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    /*************************************************************************
     * minimumTabWidth
     *
     * The narrowest tab still shows five characters of the name and the
     * ellipsis, plus the left inset and the close box.
     *
     *************************************************************************/
    int minimumTabWidth() const
    {
        auto layout = const_cast<TabStrip*>(this)->create_pango_layout("abcde...");
        int width = 0;
        int height = 0;
        layout->get_pixel_size(width, height);
        return width + 10 + 27 + 4;
    }

    int indexOf(const Item* item) const
    {
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (items_[i].get() == item) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    std::unique_ptr<Item> createItem()
    {
        auto item = std::make_unique<Item>();
        Item* raw = item.get();
        item->box.add_css_class("tab");
        item->label.set_ellipsize(Pango::EllipsizeMode::END);
        item->label.set_xalign(0.0F);
        item->label.set_hexpand(true);
        item->label.set_margin_start(10);
        item->label.set_width_chars(1);
        item->close.set_label("\u00d7");
        item->close.set_has_frame(false);
        item->close.set_focus_on_click(false);
        item->close.set_can_focus(false);
        item->close.set_size_request(27, -1);
        item->close.set_tooltip_text("Close");
        item->close.signal_clicked().connect([this, raw]() {
            const int index = indexOf(raw);
            if (index >= 0 && closed) {
                closed(index);
            }
        });
        item->box.append(item->label);
        item->box.append(item->close);
        // Left click selects, middle click closes, as in WinMR; right click
        // opens the tab menu.
        auto click = Gtk::GestureClick::create();
        click->set_button(0);
        // A raw pointer: the box owns the gesture, and a RefPtr captured in
        // the gesture's own handler would keep it alive forever.
        Gtk::GestureClick* gesture = click.get();
        click->signal_pressed().connect([this, raw, gesture](int, double, double) {
            const int index = indexOf(raw);
            const unsigned button = gesture->get_current_button();
            if (index < 0) {
                return;
            }
            if (button == 2 && closed) {
                closed(index);
            } else if (button == 1 && selected) {
                selected(index);
            }
        });
        // Menus open on release: a button released over a menu that opened
        // while it was down makes GTK warn about broken active state.
        click->signal_released().connect([this, raw, gesture](int, double x, double y) {
            if (gesture->get_current_button() == 3) {
                popupMenu(indexOf(raw), x, y);
            }
        });
        item->box.add_controller(click);
        item->box.set_parent(*this);
        return item;
    }
};

} // namespace

/*****************************************************************************
 * XmrApp::Impl
 *
 * Owns the GTK application, the window and every open tab. Method names
 * follow WinMR's App class so the two programs can be read side by side.
 *
 *****************************************************************************/
struct XmrApp::Impl {
    // ===== State =====

    Options options;
    std::filesystem::path state;             // settings.ini
    std::vector<std::unique_ptr<Tab>> tabs;  // pointers stay put as tabs come and go
    int active = -1;
    int sidebarWidth = kDefaultSidebar;
    bool tocVisible = true;
    bool findVisible = false;
    const Chrome* colors = &kAyuDark;
    int zoom = 100;                          // the text size in percent, 50 to 250; saved as TextScale
    int shownScale = 100;                    // the slider's value, applied once a drag pauses
    double wheelRemainder = 0;               // part notches of Ctrl+wheel
    bool settingScale = false;               // the slider is being moved by the program
    sigc::connection scaleTimer;
    int windowWidth = 1280;
    int windowHeight = 850;
    bool windowMaximized = false;
    std::vector<DocumentRecord> history;     // most recently used first
    std::filesystem::path assets;            // icons and the dictionary
    std::vector<std::string> refused;        // files not opened because kMaxTabs were open
    int menuTab = -1;                        // the tab last right-clicked, for the tab menu's actions
    std::string status;
    Clock::time_point started = Clock::now();
    double startupMs = 0;                    // launch to first frame
    int smokeResult = 0;

    // The tab whose document is in the buffer, or null for the welcome
    // text or an error message.
    Tab* shownTab = nullptr;
    std::vector<TableLayout> tableLayouts;   // for shownTab's tables
    std::vector<Decoration> decorations;     // for shownTab, by position
    std::vector<Glib::RefPtr<PicturePaintable>> shownPictures;   // one per picture of shownTab

    // Decoded pictures by path, reused while the file is unchanged, so
    // reloads, tab switches and printing do not decode them again.
    struct PictureFile {
        std::filesystem::file_time_type modified{};
        std::uintmax_t size = 0;
        Glib::RefPtr<Gdk::Pixbuf> pixbuf;
        Glib::RefPtr<Gdk::Texture> texture;
    };
    std::map<std::filesystem::path, PictureFile> pictureFiles;
    // The rendered document has not been scrolled to its saved place yet,
    // so the view's position is not the reading position.
    bool restoring = false;
    // A programmatic vertical scroll is in flight. GTK's mark scrolling
    // also aligns the mark horizontally, which shifts a reader made wider
    // by a table sideways by the text margin; while this is set the
    // horizontal position is held at the left edge.
    bool pinLeft = false;

    // Guards against our own tree changes being taken for user clicks,
    // which would otherwise jump the document while the sidebar is rebuilt
    // or synced.
    bool rebuildingTree = false;
    bool synchronizingTree = false;
    bool applyingFold = false;
    bool foldPending = false;
    bool followPending = false;
    bool settingPosition = false;
    std::vector<int> headingParent;          // contents parent of each listed heading, -1 at the top
    std::map<Gtk::ListItem*, sigc::connection> foldConnections;

    // The bookmark last chosen stays selected until the PDF is scrolled: it
    // may share its page with others, or be too near the end to reach the top.
    struct Jump {
        std::size_t heading = 0;
        int scroll = -1;
    } jumped;

    // Translation. The dictionary is read by `dictionaryLoader` the first
    // time it is needed; `loaded` and `loadError` are its result.
    enum class DictionaryState { Idle, Loading, Ready, Missing };
    DictionaryState dictionaryState = DictionaryState::Idle;
    std::unique_ptr<dictionary::Dictionary> words;
    std::unique_ptr<dictionary::Dictionary> loaded;
    std::string loadError;
    std::thread dictionaryLoader;
    Glib::Dispatcher dictionaryLoaded;
    sigc::connection activeConnection;
    sigc::connection translateTimer;         // the mouse rests on the text
    sigc::connection popupTimer;             // watches for the mouse leaving the word
    sigc::connection inactiveTimer;          // the window lost the focus
    double mouseX = -1;                      // in the reader or the PDF
    double mouseY = -1;
    bool mouseInside = false;
    int popupPage = -1;                      // the PDF page the popup is about, -1 for the reader
    Gdk::Rectangle popupPlace;               // where its text was
    long popupStart = 0;                     // the characters the popup is about
    long popupEnd = 0;
    int popupMisses = 0;
    bool popupPinned = false;                // opened from the menu, stays until dismissed

    // ===== Widgets =====

    Glib::RefPtr<Gtk::Application> application;
    std::unique_ptr<Gtk::ApplicationWindow> window;
    std::unique_ptr<Gtk::Box> root;
    std::unique_ptr<TabStrip> tabStrip;
    std::unique_ptr<Gtk::Box> toolbar;
    std::map<Command, std::unique_ptr<Gtk::Button>> buttons;
    std::unique_ptr<Gtk::Box> findBar;
    std::unique_ptr<Gtk::Entry> searchEntry;
    std::unique_ptr<Gtk::Button> previousButton;
    std::unique_ptr<Gtk::Button> nextButton;
    std::unique_ptr<Gtk::Button> hideFindButton;
    std::unique_ptr<Gtk::Paned> paned;
    std::unique_ptr<Gtk::Box> sidebar;
    std::unique_ptr<Gtk::Label> caption;
    std::unique_ptr<Gtk::ScrolledWindow> treeScroller;
    std::unique_ptr<Gtk::ListView> listView;
    std::unique_ptr<Gtk::Stack> stack;       // the reader, or the PDF view
    std::unique_ptr<PdfView> pdfView;
    std::unique_ptr<Gtk::ScrolledWindow> readerScroller;
    std::unique_ptr<ReaderView> reader;
    std::unique_ptr<TranslatePopup> popup;
    std::unique_ptr<Gtk::PopoverMenu> readerMenu;
    std::unique_ptr<Gtk::PopoverMenu> treeMenu;
    Glib::RefPtr<Gio::SimpleAction> translateAction;
    Glib::RefPtr<Gio::SimpleAction> copyAction;
    Glib::RefPtr<Gio::SimpleAction> hoverAction;
    std::unique_ptr<Gtk::Box> statusBar;
    Gtk::Box* scaleControl = nullptr;
    std::unique_ptr<Gtk::Label> statusLabel;
    std::unique_ptr<Gtk::Scale> scaleSlider;
    std::unique_ptr<Gtk::Button> scaleButton;  // the percentage; resets to 100 %
    std::unique_ptr<Gtk::Window> about;
    Glib::RefPtr<Gtk::AlertDialog> alert;
    Glib::RefPtr<Gtk::CssProvider> css;
    Glib::RefPtr<Gtk::TreeListModel> treeModel;
    Glib::RefPtr<Gtk::SingleSelection> treeSelection;

    Glib::RefPtr<Gtk::TextTagTable> tagTable;
    Glib::RefPtr<Gtk::TextBuffer> buffer;
    Glib::RefPtr<Gtk::TextBuffer::Mark> restoreMark;
    Glib::RefPtr<Gtk::TextBuffer::Mark> revealMark;

    // Text tags. Later tags win where they overlap, so they are created in
    // order: body, block, inline. Indent and table tags are made on demand
    // and only set margins and tab stops, which no other tag touches.
    struct Tags {
        Glib::RefPtr<Gtk::TextTag> body;
        Glib::RefPtr<Gtk::TextTag> welcome;
        Glib::RefPtr<Gtk::TextTag> quote;
        Glib::RefPtr<Gtk::TextTag> paragraph;
        std::array<Glib::RefPtr<Gtk::TextTag>, 6> headings;
        Glib::RefPtr<Gtk::TextTag> codeBlock;
        Glib::RefPtr<Gtk::TextTag> codeFirst;
        Glib::RefPtr<Gtk::TextTag> codeLast;
        Glib::RefPtr<Gtk::TextTag> rule;
        Glib::RefPtr<Gtk::TextTag> tableHeader;
        Glib::RefPtr<Gtk::TextTag> afterTable;   // the line below a table: its rows have no paragraph spacing
        Glib::RefPtr<Gtk::TextTag> strong;
        Glib::RefPtr<Gtk::TextTag> emphasis;
        Glib::RefPtr<Gtk::TextTag> strike;
        Glib::RefPtr<Gtk::TextTag> code;
        Glib::RefPtr<Gtk::TextTag> link;
        std::map<core::Ink, Glib::RefPtr<Gtk::TextTag>> syntax;   // code highlighting, by colour
    } tags;

    struct IndentKey {
        unsigned list;
        unsigned quote;
        bool marker;
        bool code;
        bool operator<(const IndentKey& other) const
        {
            return std::tie(list, quote, marker, code) <
                   std::tie(other.list, other.quote, other.marker, other.code);
        }
    };
    std::map<IndentKey, Glib::RefPtr<Gtk::TextTag>> indentTags;
    std::map<std::string, Glib::RefPtr<Gtk::TextTag>> fontTags;   // by font name, for EPUB books
    std::vector<Glib::RefPtr<Gtk::TextTag>> tableTags;   // reused, one per table of the shown document

    sigc::connection refreshTimer;
    sigc::connection reflowTimer;
    sigc::connection saveTimer;
    sigc::connection restoreTimer;
    sigc::connection pinTimer;
    // The reader's scroll bar handlers. Tearing the widgets down moves the
    // scroll bars, so the destructor cuts these before any widget goes.
    std::array<sigc::connection, 2> scrollConnections;
    Glib::RefPtr<Gtk::FileDialog> fileDialog;
    bool pointing = false;                   // the reader shows the hand cursor over a link

    ~Impl()
    {
        for (auto& connection : scrollConnections) {
            connection.disconnect();
        }
        activeConnection.disconnect();       // the window loses the focus while it is torn down
        for (auto* timer : {&translateTimer, &popupTimer, &inactiveTimer, &scaleTimer, &saveTimer, &restoreTimer,
                            &pinTimer, &reflowTimer, &refreshTimer}) {
            timer->disconnect();
        }
        if (pdfView) {
            pdfView->changed = {};
        }
        if (dictionaryLoader.joinable()) {
            dictionaryLoader.join();
        }
        for (auto* menu : {readerMenu.get(), treeMenu.get()}) {
            if (menu != nullptr) {
                menu->unparent();
            }
        }
    }

    // ===== Start-up =====

    /*************************************************************************
     * run
     *
     * Parses the command line, then hands over to GApplication. Files go in
     * as GFiles through the "open" signal: in this process when it is the
     * first copy, otherwise in the copy that already owns the application
     * ID, which then shows them in its own window.
     *
     *************************************************************************/
    int run(int argc, char** argv)
    {
        started = Clock::now();
        bool parsed = false;
        const int parseResult = parseArguments(argc, argv, parsed);
        if (!parsed) {
            return parseResult;
        }
        const bool hasDisplay = std::getenv("DISPLAY") != nullptr ||
                                std::getenv("WAYLAND_DISPLAY") != nullptr ||
                                std::getenv("BROADWAY_DISPLAY") != nullptr;
        if (!hasDisplay) {
            std::cerr << "xmr: unable to open a GTK display (set DISPLAY or WAYLAND_DISPLAY).\n";
            return 1;
        }
        state = ProfilePath();

        // One copy per settings file. A test run with --profile gets its own
        // application ID, so it never hands its files to the copy the user
        // has open. The smoke test always runs on its own.
        std::string id = kAppId;
        if (!options.profile.empty()) {
            std::ostringstream hash;
            hash << std::hex << std::hash<std::string>{}(state.string());
            id += ".p" + hash.str();
        }
        const auto flags = options.smoke
                               ? Gio::Application::Flags::HANDLES_OPEN | Gio::Application::Flags::NON_UNIQUE
                               : Gio::Application::Flags::HANDLES_OPEN;
        application = Gtk::Application::create(id, flags);
        application->signal_activate().connect([this]() { activate(); });
        application->signal_open().connect(
            [this](const Gio::Application::type_vec_files& files, const Glib::ustring&) {
                activate();
                std::vector<std::filesystem::path> paths;
                for (const auto& file : files) {
                    paths.emplace_back(file->get_path());
                }
                openIncoming(paths);
            });

        // GApplication sees only the files, as absolute paths, since the
        // receiving copy may run in another directory.
        std::vector<std::string> arguments{argc > 0 && argv != nullptr && argv[0] != nullptr ? argv[0] : "xmr"};
        if (!options.paths.empty()) {
            arguments.emplace_back("--");
        }
        for (const auto& path : options.paths) {
            arguments.push_back(std::filesystem::absolute(path).string());
        }
        std::vector<char*> applicationArgv;
        for (auto& argument : arguments) {
            applicationArgv.push_back(argument.data());
        }
        applicationArgv.push_back(nullptr);
        const int result = application->run(static_cast<int>(arguments.size()), applicationArgv.data());
        return result != 0 ? result : smokeResult;
    }

    /*************************************************************************
     * parseArguments
     *
     * WinMR's options plus --help and --version. `parsed` is false when the
     * program should exit with the returned code instead of starting.
     *
     *************************************************************************/
    int parseArguments(int argc, char** argv, bool& parsed)
    {
        static const char* usage =
            "Usage: xmr [--profile <dir>] [--smoke-test [--report <file>]] [file ...]\n";
        parsed = false;
        for (int i = 1; i < argc; ++i) {
            const std::string value = argv[i] != nullptr ? argv[i] : "";
            const bool hasNext = i + 1 < argc && argv[i + 1] != nullptr;
            if (value == "--help" || value == "-h") {
                std::cout << usage
                          << "Markdown, PDF and EPUB reader for Linux. Opens each file in a tab of the running window.\n";
                return 0;
            }
            if (value == "--version") {
                std::cout << "xmr " << XMR_VERSION_STRING << '\n';
                return 0;
            }
            if (value == "--profile" && hasNext) {
                options.profile = argv[++i];
            } else if (value == "--report" && hasNext) {
                options.report = argv[++i];
            } else if (value == "--smoke-test") {
                options.smoke = true;
            } else if (value == "--") {
                for (++i; i < argc; ++i) {
                    options.paths.emplace_back(argv[i] != nullptr ? argv[i] : "");
                }
            } else if (!value.empty() && value.front() == '-') {
                std::cerr << "xmr: unknown option '" << value << "'\n" << usage;
                return 1;
            } else {
                options.paths.emplace_back(value);
            }
        }
        parsed = true;
        return 0;
    }

    // ===== Settings file =====

    /*************************************************************************
     * ProfilePath
     *
     * WinMR keeps %USERPROFILE%\.winmr\settings.ini. On Linux the place is
     * $XDG_CONFIG_HOME/xmr, usually ~/.config/xmr. The file is created
     * with the defaults when missing, so it is always there to edit.
     *
     *************************************************************************/
    std::filesystem::path ProfilePath() const
    {
        const auto directory = options.profile.empty()
                                   ? std::filesystem::path(Glib::get_user_config_dir()) / "xmr"
                                   : std::filesystem::absolute(options.profile);
        std::filesystem::create_directories(directory);
        const auto path = directory / "settings.ini";
        CreateDefaultSettings(path);
        return path;
    }

    static void CreateDefaultSettings(const std::filesystem::path& path)
    {
        std::error_code error;
        const auto size = std::filesystem::file_size(path, error);
        if (!error && size > 0) {
            return;
        }
        std::ofstream output(path, std::ios::binary);
        output << "[" << kSettingsGroup << "]\nCount=0\nActive=-1\nSidebarWidth=" << kDefaultSidebar
               << "\nTocVisible=1\nTheme=dark\n";
    }

    Glib::RefPtr<Glib::KeyFile> LoadSettings() const
    {
        auto file = Glib::KeyFile::create();
        try {
            file->load_from_file(state.string());
        } catch (const Glib::Error&) {
            // Unreadable or malformed: every value falls back to its default.
        }
        return file;
    }

    static int ReadNumber(const Glib::RefPtr<Glib::KeyFile>& file, const std::string& key, int fallback,
                          const char* group = kSettingsGroup)
    {
        try {
            return file->get_integer(group, key);
        } catch (const Glib::Error&) {
            return fallback;
        }
    }

    static std::string ReadText(const Glib::RefPtr<Glib::KeyFile>& file, const std::string& key,
                                const char* group = kSettingsGroup)
    {
        try {
            return file->get_string(group, key);
        } catch (const Glib::Error&) {
            return {};
        }
    }

    // ===== History =====

    std::vector<DocumentRecord>::iterator FindRecord(const std::filesystem::path& path)
    {
        return std::find_if(history.begin(), history.end(),
                            [&](const DocumentRecord& record) { return record.path == path; });
    }

    // A new tab goes on where its document was left.
    void Recall(Tab& tab)
    {
        const auto found = FindRecord(tab.path);
        if (found == history.end()) {
            return;
        }
        tab.scroll = found->scroll;
        if (tab.pdf) {
            tab.pdfPosition = found->pdfPosition;
            tab.pdfZoom = found->pdfZoom;
        }
        tab.folded = (tab.pdf || tab.epub) && found->folded;
        tab.collapsed = found->collapsed;
        tab.hoverTranslate = found->hoverTranslate;
    }

    /*************************************************************************
     * Remember
     *
     * Records the tab's place and settings. When `used`, the document
     * becomes the most recently used, the last to be forgotten: opening it,
     * switching to its tab and closing it all count as use. Past
     * kMaxHistory the least recently used are forgotten, though never one
     * that is open in a tab.
     *
     *************************************************************************/
    void Remember(const Tab& tab, bool used = true)
    {
        auto found = FindRecord(tab.path);
        if (found == history.end() || used) {
            if (found != history.end()) {
                history.erase(found);
            }
            found = history.insert(history.begin(), DocumentRecord{});
            found->path = tab.path;
        }
        found->scroll = tab.scroll;
        found->pdfPosition = tab.pdf ? tab.pdfPosition : PdfPosition{};
        found->pdfZoom = tab.pdf ? tab.pdfZoom : 0;
        found->folded = (tab.pdf || tab.epub) && tab.folded;
        found->collapsed = tab.collapsed;
        found->hoverTranslate = tab.hoverTranslate;
        for (std::size_t i = history.size(); i-- > 0 && history.size() > kMaxHistory;) {
            const bool open = std::any_of(tabs.begin(), tabs.end(), [&](const std::unique_ptr<Tab>& other) {
                return other->path == history[i].path;
            });
            if (!open) {
                history.erase(history.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
    }

    void ReadHistory(const Glib::RefPtr<Glib::KeyFile>& file)
    {
        static constexpr const char* kGroup = "History";
        history.clear();
        const int count = std::clamp(ReadNumber(file, "Count", 0, kGroup), 0, static_cast<int>(kMaxHistory));
        for (int i = 0; i < count; ++i) {
            const auto suffix = std::to_string(i);
            DocumentRecord record;
            record.path = ReadText(file, "File" + suffix, kGroup);
            if (record.path.empty() || FindRecord(record.path) != history.end()) {
                continue;
            }
            record.scroll = std::max(0, ReadNumber(file, "Scroll" + suffix, 0, kGroup));
            record.pdfPosition.page = std::max(0, ReadNumber(file, "Page" + suffix, 0, kGroup));
            record.pdfPosition.fraction =
                std::clamp(ReadNumber(file, "PageOffset" + suffix, 0, kGroup), 0, 999) / 1000.0;
            const int percent = ReadNumber(file, "Zoom" + suffix, 0, kGroup);
            record.pdfZoom = percent != 0 ? std::clamp(percent, PdfView::MinZoom, PdfView::MaxZoom) : 0;
            record.folded = ReadNumber(file, "Folded" + suffix, 0, kGroup) != 0;
            record.hoverTranslate = ReadNumber(file, "Hover" + suffix, 0, kGroup) != 0;
            // Slugs never contain a tab.
            std::istringstream collapsed(ReadText(file, "Collapsed" + suffix, kGroup));
            std::string slug;
            while (std::getline(collapsed, slug, '\t')) {
                if (!slug.empty()) {
                    record.collapsed.insert(slug);
                }
            }
            history.push_back(std::move(record));
        }
    }

    void WriteHistory(const Glib::RefPtr<Glib::KeyFile>& file)
    {
        for (const auto& tab : tabs) {
            Remember(*tab, false);
        }
        const auto write = [&](const std::string& key, const std::string& value) {
            file->set_string("History", key, value);
        };
        write("Count", std::to_string(history.size()));
        for (std::size_t i = 0; i < history.size(); ++i) {
            const auto& record = history[i];
            const auto suffix = std::to_string(i);
            write("File" + suffix, record.path.string());
            write("Scroll" + suffix, std::to_string(record.scroll));
            const bool placed = record.pdfPosition.page != 0 || record.pdfPosition.fraction != 0 || record.pdfZoom != 0;
            if (placed) {
                // Page, thousandths of the way down it, and zoom (0 is fit width).
                write("Page" + suffix, std::to_string(record.pdfPosition.page));
                write("PageOffset" + suffix,
                      std::to_string(std::clamp(static_cast<int>(record.pdfPosition.fraction * 1000), 0, 999)));
                write("Zoom" + suffix, std::to_string(record.pdfZoom));
            }
            if (record.folded) {
                write("Folded" + suffix, "1");
            }
            if (!record.collapsed.empty()) {
                std::string collapsed;
                for (const auto& slug : record.collapsed) {
                    collapsed += slug + "\t";
                }
                write("Collapsed" + suffix, collapsed);
            }
            if (record.hoverTranslate) {
                write("Hover" + suffix, "1");
            }
        }
    }

    /*************************************************************************
     * Save
     *
     * Writes the whole session: [xmr] lists the open tabs, and where each
     * document is, open or closed, is in [History]. A smoke test opens and resizes things on
     * purpose; it must not leave that behind as the user's session.
     *
     *************************************************************************/
    void Save()
    {
        if (options.smoke) {
            return;
        }
        CaptureScroll();
        CaptureWindowSize();
        auto file = Glib::KeyFile::create();
        const auto write = [&](const std::string& key, const std::string& value) {
            file->set_string(kSettingsGroup, key, value);
        };
        write("Count", std::to_string(tabs.size()));
        write("Active", std::to_string(active));
        write("SidebarWidth", std::to_string(sidebarWidth));
        write("TocVisible", tocVisible ? "1" : "0");
        write("Theme", colors->dark ? "dark" : "light");
        write("TextScale", std::to_string(zoom));
        for (std::size_t i = 0; i < tabs.size(); ++i) {
            write("File" + std::to_string(i), tabs[i]->path.string());
        }
        // The normal size, so a maximised window comes back to its old size
        // when it is restored down.
        write("Width", std::to_string(windowWidth));
        write("Height", std::to_string(windowHeight));
        write("Maximized", windowMaximized ? "1" : "0");
        WriteHistory(file);
        try {
            file->save_to_file(state.string());
        } catch (const Glib::Error& error) {
            SetStatus("Cannot save settings: " + std::string(error.what()));
        }
    }

    /*************************************************************************
     * Restore
     *
     * Files that have been moved or deleted since the last session are
     * dropped quietly. Tabs are only listed here; each loads when first
     * shown.
     *
     *************************************************************************/
    void Restore()
    {
        const auto file = LoadSettings();
        sidebarWidth = std::clamp(ReadNumber(file, "SidebarWidth", kDefaultSidebar), kMinimumSidebar,
                                  kMaximumSidebar);
        tocVisible = ReadNumber(file, "TocVisible", 1) != 0;
        colors = ReadText(file, "Theme") == "light" ? &kAyuLight : &kAyuDark;
        zoom = options.smoke ? 100 : SnapScale(ReadNumber(file, "TextScale", 100));
        shownScale = zoom;
        windowWidth = std::clamp(ReadNumber(file, "Width", 1280), 640, 5000);
        windowHeight = std::clamp(ReadNumber(file, "Height", 850), kMinimumHeight, 4000);
        windowMaximized = !options.smoke && ReadNumber(file, "Maximized", 0) != 0;
        if (options.smoke) {
            return;
        }
        ReadHistory(file);
        // Up to 100 entries are read, as WinMR once allowed 100 tabs; files
        // beyond kMaxTabs are reported.
        const int count = std::clamp(ReadNumber(file, "Count", 0), 0, 100);
        const int savedActive = ReadNumber(file, "Active", 0);
        int restoredActive = 0;
        for (int i = 0; i < count; ++i) {
            const auto suffix = std::to_string(i);
            // Indices shift as missing files are dropped. If the active file
            // is itself gone, the next surviving tab takes its place.
            if (i == savedActive) {
                restoredActive = static_cast<int>(tabs.size());
            }
            const std::filesystem::path path = ReadText(file, "File" + suffix);
            std::error_code error;
            const bool exists = !path.empty() && std::filesystem::is_regular_file(path, error);
            if (!exists) {
                continue;
            }
            if (tabs.size() >= kMaxTabs) {
                refused.push_back(path.string());
                continue;
            }
            tabs.push_back(MakeTab(path));
        }
        if (!tabs.empty()) {
            active = std::clamp(restoredActive, 0, static_cast<int>(tabs.size()) - 1);
        }
    }

    void CaptureWindowSize()
    {
        if (!window) {
            return;
        }
        windowMaximized = window->is_maximized();
        if (windowMaximized) {
            return;
        }
        const int width = window->get_width();
        const int height = window->get_height();
        if (width > 0 && height > 0) {
            windowWidth = width;
            windowHeight = height;
        }
    }

    // Coalesces the saves of a sidebar drag into one write when it settles.
    void SaveSoon()
    {
        saveTimer.disconnect();
        saveTimer = Glib::signal_timeout().connect(
            [this]() {
                Save();
                return false;
            },
            400);
    }

    // ===== Window =====

    /*************************************************************************
     * activate
     *
     * Builds the window the first time; later activations, such as a
     * second launch without files, only bring it to the front.
     *
     *************************************************************************/
    void activate()
    {
        if (window) {
            window->present();
            return;
        }
        Restore();
        InstallIcon();
        BuildWindow();
        ApplyTheme();
        if (Current() != nullptr) {
            LoadCurrent();
        } else {
            Welcome();
        }
        window->present();
        // Files are checked once a second. A timer avoids a watch per file
        // and also notices files that come back after a failed read, exactly
        // as WinMR's poll does.
        refreshTimer = Glib::signal_timeout().connect_seconds(
            [this]() {
                CheckFiles();
                return true;
            },
            1);
        window->add_tick_callback([this](const Glib::RefPtr<Gdk::FrameClock>&) {
            startupMs = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            return false;
        });
        if (options.smoke) {
            Glib::signal_timeout().connect_once([this]() { Smoke(); }, 450);
        }
        // Restored files over the limit are reported once the window is up.
        Glib::signal_idle().connect_once([this]() { WarnRefused(); });
    }

    /*************************************************************************
     * InstallIcon
     *
     * The icon is WinMR's artwork. A build run from its own directory finds
     * it next to the executable; an installed one in the shared data
     * directory, besides the copy in the hicolor theme.
     *
     *************************************************************************/
    void InstallIcon()
    {
        try {
            const auto executable = std::filesystem::read_symlink("/proc/self/exe");
            assets = executable.parent_path() / "assets";
        } catch (const std::filesystem::filesystem_error&) {
            assets.clear();
        }
        std::error_code error;
        const bool local = !assets.empty() && std::filesystem::is_directory(assets / "icons", error);
        if (!local) {
            assets = XMR_INSTALL_ASSET_DIR;
        }
        auto theme = Gtk::IconTheme::get_for_display(Gdk::Display::get_default());
        theme->add_search_path((assets / "icons").string());
        Gtk::Window::set_default_icon_name(kAppId);
    }

    /*************************************************************************
     * BuildWindow
     *
     * Tab rows, toolbar, find bar, then the sidebar and reader side by side
     * in a paned, with the status line at the bottom: WinMR's layout.
     *
     *************************************************************************/
    void BuildWindow()
    {
        window = std::make_unique<Gtk::ApplicationWindow>();
        application->add_window(*window);
        window->set_title("xmr");
        window->set_icon_name(kAppId);
        window->set_default_size(windowWidth, windowHeight);
        if (windowMaximized) {
            window->maximize();
        }
        window->signal_close_request().connect(
            [this]() {
                Save();
                return false;
            },
            false);

        root = std::make_unique<Gtk::Box>(Gtk::Orientation::VERTICAL);
        root->add_css_class("root");
        // With the toolbar's fixed button widths and the tab strip's minimum,
        // this keeps every button and five characters of every tab visible.
        root->set_size_request(-1, kMinimumHeight);
        window->set_child(*root);

        tabStrip = std::make_unique<TabStrip>();
        tabStrip->selected = [this](int index) { SwitchTab(index); };
        tabStrip->closed = [this](int index) { CloseTab(index); };
        tabStrip->moved = [this](int from, int to) { MoveTab(from, to); };
        BuildTabMenu();
        root->append(*tabStrip);

        BuildToolbar();
        BuildFindBar();

        paned = std::make_unique<Gtk::Paned>(Gtk::Orientation::HORIZONTAL);
        paned->set_vexpand(true);
        paned->set_wide_handle(false);
        paned->set_shrink_start_child(false);
        paned->set_resize_start_child(false);
        paned->set_shrink_end_child(false);
        paned->set_resize_end_child(true);
        root->append(*paned);

        BuildSidebar();
        BuildReader();
        paned->set_start_child(*sidebar);
        paned->set_end_child(*stack);
        paned->set_position(sidebarWidth);
        paned->property_position().signal_changed().connect([this]() { SidebarMoved(); });
        sidebar->set_visible(tocVisible);

        BuildStatusBar();
        BuildMenus();

        // A click anywhere closes the translation, as does leaving the window.
        auto press = Gtk::GestureClick::create();
        press->set_button(0);
        press->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        press->signal_pressed().connect([this](int, double, double) { HidePopup(); });
        window->add_controller(press);
        // On X11 a closing menu takes the focus from the window for an
        // instant, which must not close the translation the menu just opened.
        activeConnection = window->property_is_active().signal_changed().connect([this]() {
            inactiveTimer.disconnect();
            if (!window->is_active()) {
                inactiveTimer = Glib::signal_timeout().connect(
                    [this]() {
                        HidePopup();
                        return false;
                    },
                    kInactiveRest);
            }
        });

        // Shortcuts are caught before the focused widget sees them, so they
        // work from the reader, the sidebar and the search box alike.
        auto keys = Gtk::EventControllerKey::create();
        keys->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        keys->signal_key_pressed().connect(
            [this](guint key, guint, Gdk::ModifierType state) { return Key(key, state); }, false);
        window->add_controller(keys);

        // Ctrl+wheel anywhere sets the text size, as in WinMR. Touchpads
        // scroll in fractions of a notch, which add up.
        auto wheel = Gtk::EventControllerScroll::create();
        wheel->set_flags(Gtk::EventControllerScroll::Flags::VERTICAL);
        wheel->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        wheel->signal_scroll().connect(
            [this, wheel = wheel.get()](double, double dy) {
                const auto state = wheel->get_current_event_state();
                if ((state & Gdk::ModifierType::CONTROL_MASK) != Gdk::ModifierType::CONTROL_MASK) {
                    return false;
                }
                WheelScale(dy);
                return true;
            },
            false);
        window->add_controller(wheel);

        auto drop = Gtk::DropTarget::create(GDK_TYPE_FILE_LIST, Gdk::DragAction::COPY);
        drop->signal_drop().connect(
            [this](const Glib::ValueBase& value, double, double) {
                Dropped(value);
                return true;
            },
            false);
        window->add_controller(drop);
    }

    /*************************************************************************
     * BuildStatusBar
     *
     * WinMR's split status line: the status text on the left, the text
     * size control on the right - a small "A", the slider, a large "A" and
     * the percentage, which goes back to 100 %. The slider shows its value
     * at once and applies it when the drag pauses.
     *
     *************************************************************************/
    void BuildStatusBar()
    {
        statusBar = std::make_unique<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 0);
        statusBar->add_css_class("statusbar");
        statusBar->set_size_request(-1, kStatusHeight);

        statusLabel = std::make_unique<Gtk::Label>();
        statusLabel->add_css_class("status");
        statusLabel->set_xalign(0.0F);
        statusLabel->set_hexpand(true);
        statusLabel->set_ellipsize(Pango::EllipsizeMode::END);
        statusBar->append(*statusLabel);

        auto* control = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 0);
        control->set_margin_start(16);
        control->set_margin_end(12);
        scaleControl = control;
        const auto letter = [this, control](const char* style, int step) {
            auto* button = Gtk::make_managed<Gtk::Button>("A");
            button->add_css_class("scale");
            button->add_css_class(style);
            button->set_focus_on_click(false);
            button->set_valign(Gtk::Align::CENTER);
            button->signal_clicked().connect([this, step]() { SetTextScale(shownScale + step); });
            control->append(*button);
        };
        letter("small", -kScaleStep);

        scaleSlider = std::make_unique<Gtk::Scale>(Gtk::Orientation::HORIZONTAL);
        scaleSlider->set_increments(kScaleStep, kScaleStep);
        scaleSlider->set_round_digits(0);
        scaleSlider->set_draw_value(false);
        scaleSlider->set_focus_on_click(false);
        scaleSlider->set_size_request(120, -1);
        scaleSlider->set_margin_start(8);
        scaleSlider->set_margin_end(8);
        scaleSlider->set_valign(Gtk::Align::CENTER);
        scaleSlider->add_mark(100, Gtk::PositionType::BOTTOM, "");
        scaleSlider->set_value(shownScale);
        scaleSlider->signal_value_changed().connect([this]() { DragScale(); });
        control->append(*scaleSlider);

        letter("large", kScaleStep);
        scaleButton = std::make_unique<Gtk::Button>();
        scaleButton->add_css_class("scale");
        scaleButton->add_css_class("percent");
        scaleButton->set_focus_on_click(false);
        scaleButton->set_valign(Gtk::Align::CENTER);
        scaleButton->set_size_request(42, -1);
        scaleButton->set_margin_start(6);
        scaleButton->signal_clicked().connect([this]() { ResetScale(); });
        control->append(*scaleButton);
        statusBar->append(*control);
        root->append(*statusBar);
        SetScaleRange();
    }

    void BuildToolbar()
    {
        toolbar = std::make_unique<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 7);
        toolbar->add_css_class("toolbar");
        toolbar->set_size_request(-1, kToolbarHeight);
        toolbar->set_margin_start(0);
        for (const auto& item : kButtons) {
            auto button = std::make_unique<Gtk::Button>();
            button->add_css_class("tool");
            button->set_size_request(item.width, 30);
            button->set_valign(Gtk::Align::CENTER);
            button->set_focus_on_click(false);
            const Command command = item.command;
            button->signal_clicked().connect([this, command]() { Run(command); });
            gtk_widget_set_cursor_from_name(GTK_WIDGET(button->gobj()), "pointer");
            toolbar->append(*button);
            buttons[command] = std::move(button);
        }
        buttons[Command::Open]->set_tooltip_text("Open Markdown, PDF or EPUB files (Ctrl+O)");
        buttons[Command::Find]->set_tooltip_text("Find in document (Ctrl+F)");
        buttons[Command::Edit]->set_tooltip_text("Open in the default editor (Ctrl+E)");
        buttons[Command::Reload]->set_tooltip_text("Reload from disk (F5)");
        buttons[Command::Print]->set_tooltip_text("Print or save as PDF (Ctrl+P)");
        buttons[Command::Contents]->set_tooltip_text("Show or hide contents (Ctrl+B)");
        buttons[Command::Theme]->set_tooltip_text("Switch theme (Ctrl+T)");
        buttons[Command::Help]->set_tooltip_text("Help Topics (F1)");
        buttons[Command::About]->set_tooltip_text("About xmr");
        buttons[Command::Open]->set_margin_start(10);
        buttons[Command::About]->set_margin_end(10);
        UpdateButtons();
        root->append(*toolbar);
    }

    void UpdateButtons()
    {
        buttons[Command::Open]->set_label("Open");
        buttons[Command::Find]->set_label("Find");
        buttons[Command::Edit]->set_label("Edit externally");
        buttons[Command::Reload]->set_label("Reload");
        buttons[Command::Print]->set_label("Print");
        buttons[Command::Contents]->set_label("Contents");
        buttons[Command::Theme]->set_label(colors->name);
        buttons[Command::Help]->set_label("Help");
        buttons[Command::About]->set_label("About");
        if (tocVisible && Available(Command::Contents)) {
            buttons[Command::Contents]->add_css_class("on");
        } else {
            buttons[Command::Contents]->remove_css_class("on");
        }
    }

    void BuildFindBar()
    {
        findBar = std::make_unique<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 5);
        findBar->add_css_class("findbar");
        findBar->set_size_request(-1, kFindBarHeight);
        searchEntry = std::make_unique<Gtk::Entry>();
        searchEntry->set_placeholder_text("Find in document");
        searchEntry->set_hexpand(true);
        searchEntry->set_valign(Gtk::Align::CENTER);
        searchEntry->set_margin_start(10);
        // Each keystroke searches again from the top, as in WinMR.
        searchEntry->signal_changed().connect([this]() { Find(false, true); });
        findBar->append(*searchEntry);
        const auto makeButton = [&](std::unique_ptr<Gtk::Button>& button, const char* label, int width) {
            button = std::make_unique<Gtk::Button>(label);
            button->add_css_class("tool");
            button->set_size_request(width, 30);
            button->set_valign(Gtk::Align::CENTER);
            button->set_focus_on_click(false);
            findBar->append(*button);
        };
        makeButton(previousButton, "Previous", 85);
        makeButton(nextButton, "Next", 60);
        makeButton(hideFindButton, "Close", 52);
        hideFindButton->set_margin_end(8);
        previousButton->signal_clicked().connect([this]() { Find(true); });
        nextButton->signal_clicked().connect([this]() { Find(false); });
        hideFindButton->signal_clicked().connect([this]() { HideFind(); });
        findBar->set_visible(false);
        root->append(*findBar);
    }

    void BuildSidebar()
    {
        sidebar = std::make_unique<Gtk::Box>(Gtk::Orientation::VERTICAL);
        sidebar->add_css_class("sidebar");
        caption = std::make_unique<Gtk::Label>("CONTENTS");
        caption->add_css_class("caption");
        caption->set_xalign(0.0F);
        caption->set_size_request(-1, kCaptionHeight);
        sidebar->append(*caption);

        auto factory = Gtk::SignalListItemFactory::create();
        factory->signal_setup().connect([](const Glib::RefPtr<Gtk::ListItem>& item) {
            auto* expander = Gtk::make_managed<Gtk::TreeExpander>();
            auto* label = Gtk::make_managed<Gtk::Label>();
            label->set_xalign(0.0F);
            label->set_ellipsize(Pango::EllipsizeMode::END);
            expander->set_child(*label);
            item->set_child(*expander);
        });
        factory->signal_bind().connect([this](const Glib::RefPtr<Gtk::ListItem>& item) { BindRow(item); });
        factory->signal_unbind().connect([this](const Glib::RefPtr<Gtk::ListItem>& item) {
            const auto found = foldConnections.find(item.get());
            if (found != foldConnections.end()) {
                found->second.disconnect();
                foldConnections.erase(found);
            }
        });

        treeSelection = Gtk::SingleSelection::create();
        treeSelection->set_autoselect(false);
        treeSelection->set_can_unselect(true);
        treeSelection->signal_selection_changed().connect([this](guint, guint) { TreeSelected(); });
        listView = std::make_unique<Gtk::ListView>(treeSelection, factory);
        listView->add_css_class("contents");
        listView->set_single_click_activate(false);
        listView->signal_activate().connect([this](guint position) { ActivateRow(position); });
        auto menuClick = Gtk::GestureClick::create();
        menuClick->set_button(3);
        menuClick->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        menuClick->signal_pressed().connect([raw = menuClick.get()](int, double, double) {
            raw->set_state(Gtk::EventSequenceState::CLAIMED);
        });
        menuClick->signal_released().connect([this](int, double x, double y) { TreeMenu(x, y); });
        listView->add_controller(menuClick);

        treeScroller = std::make_unique<Gtk::ScrolledWindow>();
        treeScroller->set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::AUTOMATIC);
        treeScroller->set_vexpand(true);
        treeScroller->set_child(*listView);
        sidebar->append(*treeScroller);
        sidebar->set_size_request(kMinimumSidebar, -1);
    }

    void BuildReader()
    {
        tagTable = Gtk::TextTagTable::create();
        CreateTags();
        buffer = Gtk::TextBuffer::create(tagTable);
        reader = std::make_unique<ReaderView>();
        reader->set_buffer(buffer);
        reader->add_css_class("reader");
        reader->set_editable(false);
        // A caret, as WinMR's read-only RichEdit shows: a click marks the
        // place that Edit externally opens the editor at.
        reader->set_cursor_visible(true);
        reader->set_wrap_mode(Gtk::WrapMode::WORD_CHAR);
        reader->set_top_margin(kReaderInsetY);
        reader->set_bottom_margin(kReaderInsetY);
        reader->set_left_margin(kReaderInsetX);
        reader->set_right_margin(kReaderInsetX);
        reader->overlay = [this](const Glib::RefPtr<Gtk::Snapshot>& snapshot) { DrawDecorations(snapshot); };
        reader->widthChanged = [this](int) { ReflowSoon(); };
        restoreMark = buffer->create_mark("restore", buffer->begin(), true);
        revealMark = buffer->create_mark("reveal", buffer->begin(), true);

        // Links open on release, and only when no text was selected, so a
        // drag that starts on a link still selects.
        auto click = Gtk::GestureClick::create();
        click->set_button(1);
        click->signal_released().connect([this](int, double x, double y) { Clicked(x, y); });
        reader->add_controller(click);
        auto motion = Gtk::EventControllerMotion::create();
        motion->signal_enter().connect([this](double, double) { mouseInside = true; });
        motion->signal_motion().connect([this, raw = motion.get()](double x, double y) {
            Hover(x, y);
            RestSoon(x, y, raw->get_current_event_state());
        });
        motion->signal_leave().connect([this]() {
            mouseInside = false;
            translateTimer.disconnect();
        });
        reader->add_controller(motion);
        // Before GtkTextView's own menu, which offers editing.
        auto menuClick = Gtk::GestureClick::create();
        menuClick->set_button(3);
        menuClick->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
        menuClick->signal_pressed().connect([raw = menuClick.get()](int, double, double) {
            raw->set_state(Gtk::EventSequenceState::CLAIMED);
        });
        menuClick->signal_released().connect(
            [this](int, double x, double y) { ReaderMenu(CharAt(x, y), x, y); });
        reader->add_controller(menuClick);

        readerScroller = std::make_unique<Gtk::ScrolledWindow>();
        readerScroller->set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::AUTOMATIC);
        readerScroller->set_child(*reader);
        readerScroller->set_size_request(kMinimumReader, -1);
        readerScroller->set_hexpand(true);
        scrollConnections = {
            readerScroller->get_vadjustment()->signal_value_changed().connect([this]() { Scrolled(); }),
            readerScroller->get_hadjustment()->signal_value_changed().connect([this]() { HoldLeft(); })};

        pdfView = std::make_unique<PdfView>();
        pdfView->changed = [this]() { PdfChanged(); };
        auto pdfMotion = Gtk::EventControllerMotion::create();
        pdfMotion->signal_enter().connect([this](double, double) { mouseInside = true; });
        pdfMotion->signal_motion().connect([this, raw = pdfMotion.get()](double x, double y) {
            RestSoon(x, y, raw->get_current_event_state());
        });
        pdfMotion->signal_leave().connect([this]() {
            mouseInside = false;
            translateTimer.disconnect();
        });
        pdfView->Pages().add_controller(pdfMotion);
        auto pdfClick = Gtk::GestureClick::create();
        pdfClick->set_button(3);
        pdfClick->signal_released().connect([this](int, double x, double y) { PdfMenu(pdfView->SpotAt(x, y), x, y); });
        pdfView->Pages().add_controller(pdfClick);
        stack = std::make_unique<Gtk::Stack>();
        stack->set_size_request(kMinimumReader, -1);
        stack->set_hexpand(true);
        stack->add(*readerScroller);
        stack->add(pdfView->Widget());
        stack->set_visible_child(*readerScroller);
    }

    /*************************************************************************
     * SidebarMoved
     *
     * Keeps the divider inside WinMR's limits and remembers the width. The
     * paned reports positions while it hides the sidebar too, which are not
     * the user's choice.
     *
     *************************************************************************/
    void SidebarMoved()
    {
        if (settingPosition || !sidebar->get_visible()) {
            return;
        }
        const int position = paned->get_position();
        const int clamped = std::clamp(position, kMinimumSidebar, kMaximumSidebar);
        if (clamped != position) {
            settingPosition = true;
            paned->set_position(clamped);
            settingPosition = false;
        }
        if (clamped != sidebarWidth) {
            sidebarWidth = clamped;
            SaveSoon();
        }
    }

    void ResizeSidebar(int width)
    {
        sidebarWidth = std::clamp(width, kMinimumSidebar, kMaximumSidebar);
        settingPosition = true;
        paned->set_position(sidebarWidth);
        settingPosition = false;
    }

    // ===== Theme =====

    /*************************************************************************
     * ApplyTheme
     *
     * Restyles the chrome through a generated style sheet and recolours the
     * text tags in place, so a theme switch keeps the document, selection
     * and scroll position.
     *
     *************************************************************************/
    void ApplyTheme()
    {
        const auto& c = *colors;
        std::ostringstream sheet;
        sheet << "window, .root { background-color: " << Css(c.background) << "; color: " << Css(c.foreground)
              << "; }\n"
              << ".tabstrip { background-color: " << Css(c.sidebar) << "; }\n"
              << ".tabstrip .empty { color: " << Css(c.muted) << "; }\n"
              << ".tab { background-color: " << Css(c.sidebar) << "; color: " << Css(c.muted)
              << "; border-bottom: 2px solid transparent; }\n"
              << ".tab.active { background-color: " << Css(c.surface) << "; color: " << Css(c.foreground)
              << "; border-bottom: 2px solid " << Css(c.accent) << "; }\n"
              << ".tab button { color: " << Css(c.muted) << "; background: none; min-width: 0; min-height: 0;"
              << " padding: 0; border-radius: 0; box-shadow: none; }\n"
              << ".tab:not(.active):hover { background-color: " << Css(c.surface, 0.7) << "; color: "
              << Css(c.foreground) << "; }\n"
              << ".tab button:hover { color: " << Css(c.title) << "; }\n"
              << ".toolbar, .findbar { background-color: " << Css(c.background) << "; }\n"
              << "button.tool { background-image: none; background-color: " << Css(c.surface)
              << "; color: " << Css(c.foreground) << "; border: none; border-radius: 3px; box-shadow: none;"
              << " padding: 0 6px; min-height: 0; text-shadow: none; }\n"
              << "button.tool:hover { background-color: " << Css(c.surface) << "; color: " << Css(c.accent)
              << "; }\n"
              << "button.tool.on { color: " << Css(c.accent) << "; }\n"
              << "button.tool:disabled, button.tool:disabled label { color: " << Css(c.muted) << "; }\n"
              << ".findbar entry { background-color: " << Css(c.surface) << "; color: " << Css(c.foreground)
              << "; border: none; box-shadow: none; min-height: 26px; }\n"
              << ".sidebar, .sidebar scrolledwindow, listview.contents { background-color: " << Css(c.sidebar)
              << "; color: " << Css(c.foreground) << "; }\n"
              << ".caption { color: " << Css(c.muted) << "; font-size: 9pt; font-weight: bold;"
              << " padding-left: 14px; }\n"
              << "listview.contents row { padding: " << Scaled(2) << "px " << Scaled(6) << "px; font-size: " << zoom
              << "%; }\n"
              << "listview.contents treeexpander indent, listview.contents treeexpander expander"
              << " { -gtk-icon-size: " << Scaled(16) << "px; }\n"
              << "listview.contents row:selected { background-color: " << Css(c.surface) << "; color: "
              << Css(c.accent) << "; }\n"
              << "listview.contents row:hover { background-color: " << Css(c.surface, 0.6) << "; }\n"
              << "paned > separator { background-color: " << Css(c.surface) << "; min-width: 1px; }\n"
              << "textview.reader, textview.reader text { background-color: " << Css(c.background)
              << "; color: " << Css(core::Colors(c.theme)[static_cast<std::size_t>(core::Ink::Body)])
              << "; }\n"
              << "textview.reader text selection { background-color: " << Css(c.accent, 0.35) << "; }\n"
              << ".statusbar { background-color: " << Css(c.sidebar) << "; }\n"
              << ".status { color: " << Css(c.muted) << "; font-size: 9pt; padding-left: 12px; }\n"
              << "button.scale { background: none; border: none; box-shadow: none; min-width: 0;"
              << " min-height: 0; padding: 0 2px; color: " << Css(c.muted) << "; }\n"
              << "button.scale:hover { color: " << Css(c.accent) << "; }\n"
              << "button.scale.small { font-size: 8pt; }\n"
              << "button.scale.large { font-size: 12pt; }\n"
              << "button.scale.percent { font-size: 9pt; }\n"
              << ".statusbar scale { padding: 0; min-height: 14px; }\n"
              << ".statusbar scale trough { background-color: " << Css(c.surface)
              << "; border: none; min-height: 4px; border-radius: 2px; }\n"
              << ".statusbar scale highlight { background-color: " << Css(c.accent)
              << "; border: none; border-radius: 2px; margin: 0; }\n"
              << ".statusbar scale slider { background-color: " << Css(c.foreground)
              << "; border: none; box-shadow: none; min-width: 6px; min-height: 14px; margin: -5px 0;"
              << " border-radius: 1px; }\n"
              << ".statusbar scale slider:active { background-color: " << Css(c.accent) << "; }\n"
              << ".statusbar scale marks indicator { background-color: " << Css(c.muted)
              << "; min-height: 3px; min-width: 1px; }\n"
              << "popover.translation { background: none; }\n"
              << "popover.translation > contents { background-color: " << Css(c.surface) << "; color: "
              << Css(c.foreground) << "; border: 1px solid " << Css(Mix(c.surface, c.accent, 45))
              << "; border-radius: 3px; padding: 8px 10px; min-width: 120px; }\n"
              << "popover.translation .headword { color: " << Css(c.title) << "; font-size: 22px; }\n"
              << "popover.translation .pinyin { color: " << Css(c.accent) << "; font-size: 14px; }\n"
              << "popover.translation .senses { font-size: 14px; }\n"
              << "popover.translation .note { color: " << Css(c.muted) << "; font-size: 12px; margin-top: 4px; }\n"
              << "popover.translation separator { background-color: " << Css(Mix(c.surface, c.accent, 45))
              << "; min-height: 1px; }\n"
              << ".about { background-color: " << Css(c.background) << "; color: " << Css(c.foreground)
              << "; }\n"
              << ".about .title { color: " << Css(c.title) << "; font-size: 16pt; font-weight: bold; }\n"
              << ".about .muted { color: " << Css(c.muted) << "; }\n";
        if (!css) {
            css = Gtk::CssProvider::create();
            Gtk::StyleContext::add_provider_for_display(Gdk::Display::get_default(), css,
                                                        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        }
        css->load_from_data(sheet.str());
        auto settings = Gtk::Settings::get_default();
        if (settings) {
            settings->property_gtk_application_prefer_dark_theme() = c.dark;
        }
        StyleTags();
        if (buttons.count(Command::Theme) != 0) {
            UpdateButtons();
        }
        if (reader) {
            reader->queue_draw();
        }
        if (pdfView) {
            pdfView->SetColors(ToRgba(c.background), ToRgba(Mix(c.background, c.foreground, 25)), ToRgba(c.foreground));
        }
    }

    void ToggleTheme()
    {
        colors = colors->dark ? &kAyuLight : &kAyuDark;
        ApplyTheme();
        // The welcome text names the theme in its status line.
        if (Current() == nullptr) {
            Welcome();
        }
        Save();
    }

    // ===== Text tags =====

    int Scaled(double pixels) const { return static_cast<int>(std::lround(pixels * zoom / 100.0)); }
    double ScaledPoints(double points) const { return points * zoom / 100.0; }

    Gdk::RGBA Ink(core::Ink ink) const
    {
        return ToRgba(core::Colors(colors->theme)[static_cast<std::size_t>(ink)]);
    }

    Glib::RefPtr<Gtk::TextTag> AddTag()
    {
        auto tag = Gtk::TextTag::create();
        tagTable->add(tag);
        return tag;
    }

    void CreateTags()
    {
        tags.body = AddTag();
        tags.welcome = AddTag();
        tags.quote = AddTag();
        tags.paragraph = AddTag();
        for (auto& heading : tags.headings) {
            heading = AddTag();
        }
        tags.codeBlock = AddTag();
        tags.codeFirst = AddTag();
        tags.codeLast = AddTag();
        tags.rule = AddTag();
        tags.tableHeader = AddTag();
        tags.afterTable = AddTag();
        tags.strong = AddTag();
        tags.emphasis = AddTag();
        tags.strike = AddTag();
        tags.code = AddTag();
        tags.link = AddTag();
        for (const auto ink : {core::Ink::Keyword, core::Ink::String, core::Ink::Comment, core::Ink::Number,
                               core::Ink::Function, core::Ink::Type, core::Ink::Heading6}) {
            tags.syntax[ink] = AddTag();
        }
    }

    /*************************************************************************
     * StyleTags
     *
     * Sets every tag's colours and sizes for the theme and zoom. MarkText's
     * sizes, as WinMR's renderer writes them into the RTF.
     *
     *************************************************************************/
    void StyleTags()
    {
        using core::Ink;
        static constexpr core::Ink kHeadingInk[] = {Ink::Heading1, Ink::Link,     Ink::Heading3,
                                                    Ink::Heading4, Ink::Heading5, Ink::Heading6};
        tags.body->property_family() = "Sans";
        tags.body->property_size_points() = ScaledPoints(kBodyPoints);
        tags.body->property_foreground_rgba() = this->Ink(Ink::Body);
        tags.body->property_pixels_inside_wrap() = Scaled(3);
        tags.welcome->property_size_points() = ScaledPoints(13);
        tags.quote->property_foreground_rgba() = this->Ink(Ink::Quote);
        tags.paragraph->property_pixels_below_lines() = Scaled(10);
        for (std::size_t i = 0; i < tags.headings.size(); ++i) {
            auto& tag = tags.headings[i];
            tag->property_weight() = Pango::Weight::BOLD;
            tag->property_size_points() = ScaledPoints(kHeadingPoints[i]);
            tag->property_foreground_rgba() = this->Ink(kHeadingInk[i]);
            tag->property_pixels_above_lines() = Scaled(17);
            tag->property_pixels_below_lines() = Scaled(11);
        }
        tags.codeBlock->property_family() = "Monospace";
        tags.codeBlock->property_size_points() = ScaledPoints(11);
        tags.codeBlock->property_foreground_rgba() = this->Ink(Ink::CodeText);
        tags.codeBlock->property_paragraph_background_rgba() = this->Ink(Ink::CodeFill);
        tags.codeBlock->property_right_margin() = kReaderInsetX + Scaled(12);
        tags.codeBlock->property_pixels_inside_wrap() = 0;
        tags.codeFirst->property_pixels_above_lines() = Scaled(7);
        tags.codeLast->property_pixels_below_lines() = Scaled(11);
        tags.rule->property_foreground_rgba() = this->Ink(Ink::Rule);
        tags.rule->property_pixels_below_lines() = Scaled(10);
        tags.tableHeader->property_weight() = Pango::Weight::BOLD;
        tags.tableHeader->property_foreground_rgba() = this->Ink(Ink::Strong);
        tags.afterTable->property_pixels_above_lines() = Scaled(10);
        tags.strong->property_weight() = Pango::Weight::BOLD;
        tags.strong->property_foreground_rgba() = this->Ink(Ink::Strong);
        tags.emphasis->property_style() = Pango::Style::ITALIC;
        tags.emphasis->property_foreground_rgba() = this->Ink(Ink::Emphasis);
        tags.strike->property_strikethrough() = true;
        tags.code->property_family() = "Monospace";
        tags.code->property_size_points() = ScaledPoints(11);
        tags.code->property_foreground_rgba() = this->Ink(Ink::CodeText);
        tags.code->property_background_rgba() = this->Ink(Ink::CodeFill);
        tags.link->property_underline() = Pango::Underline::SINGLE;
        tags.link->property_foreground_rgba() = this->Ink(Ink::Link);
        for (auto& [ink, tag] : tags.syntax) {
            tag->property_foreground_rgba() = this->Ink(ink);
        }
        for (auto& [key, tag] : indentTags) {
            StyleIndent(key, tag);
        }
    }

    /*************************************************************************
     * StyleIndent
     *
     * Margins for nested blocks. A tag's left margin replaces the view's, so
     * the reader inset is part of it. A list item hangs its marker before
     * the text: the first line starts that much further left, and the tab
     * after the marker lines the text up with the wrapped lines below.
     * WinMR hangs 16 pixels, where RichEdit moves a wider marker on to the
     * next default tab; Pango would butt "10." against the text, so the
     * hang here fits a two-digit number.
     *
     *************************************************************************/
    void StyleIndent(const IndentKey& key, const Glib::RefPtr<Gtk::TextTag>& tag) const
    {
        const int base = Scaled(key.list * 21.0 + key.quote * 19.0 + (key.code ? 12.0 : 0.0));
        const int hang = Scaled(26);
        if (key.marker) {
            Pango::TabArray tabs(1, true);
            tabs.set_tab(0, Pango::TabAlign::LEFT, hang);
            tag->property_left_margin() = kReaderInsetX + std::max(base, hang) - hang;
            tag->property_indent() = -hang;
            tag->property_tabs() = tabs;
        } else {
            tag->property_left_margin() = kReaderInsetX + base;
            tag->property_indent() = 0;
        }
    }

    Glib::RefPtr<Gtk::TextTag> IndentTag(unsigned list, unsigned quote, bool marker, bool code)
    {
        const IndentKey key{list, quote, marker, code};
        const auto found = indentTags.find(key);
        if (found != indentTags.end()) {
            return found->second;
        }
        auto tag = AddTag();
        StyleIndent(key, tag);
        indentTags.emplace(key, tag);
        return tag;
    }

    static int SnapScale(int percent)
    {
        const int snapped = (percent + kScaleStep / 2) / kScaleStep * kScaleStep;
        return std::clamp(snapped, kMinTextScale, kMaxTextScale);
    }

    // The control zooms a PDF from 20 % to 400 % instead.
    int SnapShown(int percent) const
    {
        return PdfShown() ? std::clamp((percent + kScaleStep / 2) / kScaleStep * kScaleStep, PdfView::MinZoom,
                                       PdfView::MaxZoom)
                          : SnapScale(percent);
    }

    // The percentage, or Ctrl+0: normal text size, or a PDF at the window's width.
    void ResetScale()
    {
        if (!PdfShown()) {
            SetTextScale(100);
            return;
        }
        scaleTimer.disconnect();
        shownTab->pdfZoom = 0;
        pdfView->SetZoom(0);
        PdfChanged();
        SaveSoon();
    }

    // Sets the control up for the text size or for a PDF's zoom.
    void SetScaleRange()
    {
        const bool pdf = PdfShown();
        settingScale = true;
        scaleSlider->set_range(pdf ? PdfView::MinZoom : kMinTextScale, pdf ? PdfView::MaxZoom : kMaxTextScale);
        settingScale = false;
        scaleControl->set_tooltip_text(
            pdf ? "Zoom of the PDF pages\nCtrl+Plus / Ctrl+Minus or Ctrl+wheel; click the percentage to fit the width"
                : "Text size of the document and contents\n"
                  "Ctrl+Plus / Ctrl+Minus or Ctrl+wheel; click the percentage for 100%");
        SyncScaleControl();
    }

    /*************************************************************************
     * SetTextScale
     *
     * Restyles the document and the contents at a new text size. The text
     * tags are resized in place, so the reading position (a character) and
     * the selection stay; other tabs keep character positions too.
     *
     *************************************************************************/
    void SetTextScale(int percent)
    {
        scaleTimer.disconnect();
        HidePopup();
        if (PdfShown()) {
            shownScale = SnapShown(percent);
            SyncScaleControl();
            pdfView->SetZoom(shownScale);
            shownTab->pdfZoom = shownScale;
            SaveSoon();
            return;
        }
        const int next = SnapScale(percent);
        shownScale = next;
        SyncScaleControl();
        if (next == zoom) {
            return;
        }
        CaptureScroll();
        zoom = next;
        ApplyTheme();
        SizePictures();
        LayoutTables();
        if (shownTab != nullptr) {
            RestoreScroll(*shownTab);
        }
        Save();
    }

    // The slider moved: its percentage follows at once, the text when the
    // drag pauses for 150 ms.
    void DragScale()
    {
        if (settingScale) {
            return;
        }
        shownScale = SnapShown(static_cast<int>(std::lround(scaleSlider->get_value())));
        if (scaleButton) {
            scaleButton->set_label(std::to_string(shownScale) + "%");
        }
        scaleTimer.disconnect();
        scaleTimer = Glib::signal_timeout().connect(
            [this]() {
                SetTextScale(shownScale);
                return false;
            },
            150);
    }

    void WheelScale(double dy)
    {
        wheelRemainder += dy;
        const int notches = static_cast<int>(wheelRemainder);
        if (notches == 0) {
            return;
        }
        wheelRemainder -= notches;
        // Wheel up, a negative dy, makes the text larger.
        SetTextScale(shownScale - notches * kScaleStep);
    }

    void SyncScaleControl()
    {
        if (!scaleSlider) {
            return;
        }
        settingScale = true;
        scaleSlider->set_value(shownScale);
        settingScale = false;
        scaleButton->set_label(std::to_string(shownScale) + "%");
    }

    // ===== Tabs =====

    Tab* Current() const
    {
        if (active < 0 || active >= static_cast<int>(tabs.size())) {
            return nullptr;
        }
        return tabs[static_cast<std::size_t>(active)].get();
    }

    void SyncTabRows()
    {
        std::vector<TabStrip::Entry> entries;
        entries.reserve(tabs.size());
        for (const auto& tab : tabs) {
            entries.push_back({DisplayBaseName(tab->path), DisplayName(tab->path)});
        }
        tabStrip->sync(entries, active);
        SyncCommands();
    }

    bool PdfShown() const { return shownTab != nullptr && shownTab->pdf; }

    // Whether a command applies to the current document: a PDF cannot be
    // edited or printed here, and a book is no file an editor could open.
    bool Available(Command command) const
    {
        const auto* tab = Current();
        const bool pdf = tab != nullptr && tab->pdf;
        switch (command) {
        case Command::Edit: return tab != nullptr && !pdf && !tab->epub;
        case Command::Reload: return tab != nullptr;
        case Command::Print: return tab != nullptr && !pdf;
        case Command::Contents: return !pdf || !tab->document.headings.empty();
        default: return true;
        }
    }

    // Mutes the commands that do not apply, and hides the contents while
    // there is nothing for them.
    void SyncCommands()
    {
        for (const Command command :
             {Command::Edit, Command::Reload, Command::Print, Command::Contents}) {
            buttons[command]->set_sensitive(Available(command));
        }
        findBar->set_visible(findVisible);
        const bool contents = tocVisible && Available(Command::Contents);
        if (sidebar->get_visible() != contents) {
            settingPosition = true;
            sidebar->set_visible(contents);
            if (contents) {
                paned->set_position(sidebarWidth);
            }
            settingPosition = false;
        }
        UpdateButtons();
    }

    std::unique_ptr<Tab> MakeTab(const std::filesystem::path& path)
    {
        auto tab = std::make_unique<Tab>();
        tab->path = path;
        tab->pdf = pdf::IsPdfFile(path);
        tab->epub = !tab->pdf && epub::IsEpubFile(path);
        Recall(*tab);
        return tab;
    }

    /*************************************************************************
     * AddPath
     *
     * Opens a file in a new tab, or selects its tab when it is already
     * open. Paths are compared after resolving links and dots, so the same
     * file never gets a second tab. With kMaxTabs open the file goes to
     * `refused` instead; the caller reports the batch with WarnRefused.
     *
     *************************************************************************/
    void AddPath(const std::filesystem::path& input)
    {
        std::error_code error;
        const auto absolute = std::filesystem::absolute(input, error);
        const auto path = error ? input : std::filesystem::weakly_canonical(absolute, error);
        const bool isFile = !error && std::filesystem::is_regular_file(path, error);
        if (!isFile) {
            SetStatus("File not found: " + DisplayName(input));
            return;
        }
        const auto found = std::find_if(tabs.begin(), tabs.end(),
                                        [&](const std::unique_ptr<Tab>& tab) { return tab->path == path; });
        if (found != tabs.end()) {
            active = static_cast<int>(found - tabs.begin());
            Remember(**found);
        } else if (tabs.size() >= kMaxTabs) {
            refused.push_back(path.string());
        } else {
            tabs.push_back(MakeTab(path));
            active = static_cast<int>(tabs.size()) - 1;
            Remember(*tabs.back());
        }
    }

    void OpenPath(const std::filesystem::path& path)
    {
        CaptureScroll();
        AddPath(path);
        LoadCurrent();
        Save();
        WarnRefused();
    }

    /*************************************************************************
     * openIncoming
     *
     * Files from the command line, a second launch or a drop. The warning
     * for files over the limit comes up in front of the window, which may
     * be behind another program when a second launch hands files over.
     *
     *************************************************************************/
    void openIncoming(const std::vector<std::filesystem::path>& paths)
    {
        if (paths.empty()) {
            return;
        }
        CaptureScroll();
        for (const auto& path : paths) {
            AddPath(path);
        }
        if (Current() != nullptr) {
            LoadCurrent();
        } else {
            Welcome();
        }
        Save();
        WarnRefused();
    }

    void Dropped(const Glib::ValueBase& value)
    {
        if (!G_VALUE_HOLDS(value.gobj(), GDK_TYPE_FILE_LIST)) {
            return;
        }
        auto* list = static_cast<GdkFileList*>(g_value_get_boxed(value.gobj()));
        std::vector<std::filesystem::path> paths;
        GSList* files = list != nullptr ? gdk_file_list_get_files(list) : nullptr;
        for (GSList* node = files; node != nullptr; node = node->next) {
            char* path = g_file_get_path(static_cast<GFile*>(node->data));
            if (path != nullptr) {
                paths.emplace_back(path);
                g_free(path);
            }
        }
        g_slist_free(files);
        openIncoming(paths);
    }

    /*************************************************************************
     * WarnRefused
     *
     * One message for everything a batch could not open. The smoke test
     * runs unattended, so it only notes the count in the status line.
     *
     *************************************************************************/
    void WarnRefused()
    {
        if (refused.empty()) {
            return;
        }
        std::string detail = "Close a tab, then open again:\n\n";
        for (std::size_t i = 0; i < refused.size() && i < 10; ++i) {
            detail += DisplayBaseName(refused[i]) + "\n";
        }
        if (refused.size() > 10) {
            detail += "... and " + std::to_string(refused.size() - 10) + " more\n";
        }
        SetStatus(std::to_string(refused.size()) + " file(s) not opened: tab limit reached");
        refused.clear();
        if (options.smoke || !window) {
            return;
        }
        window->present();
        alert = Gtk::AlertDialog::create("xmr can keep up to " + std::to_string(kMaxTabs) + " files open.");
        alert->set_detail(detail);
        alert->set_modal(true);
        alert->show(*window);
    }

    void SwitchTab(int index)
    {
        if (tabs.empty() || index < 0 || index >= static_cast<int>(tabs.size())) {
            return;
        }
        CaptureScroll();
        active = index;
        Remember(*tabs[static_cast<std::size_t>(index)]);
        LoadCurrent();
        Save();
    }

    void MoveTab(int from, int to)
    {
        const int count = static_cast<int>(tabs.size());
        if (from < 0 || to < 0 || from >= count || to >= count || from == to) {
            return;
        }
        const auto* current = Current();
        auto tab = std::move(tabs[static_cast<std::size_t>(from)]);
        tabs.erase(tabs.begin() + from);
        tabs.insert(tabs.begin() + to, std::move(tab));
        const auto found = std::find_if(tabs.begin(), tabs.end(),
                                        [&](const std::unique_ptr<Tab>& other) { return other.get() == current; });
        active = found == tabs.end() ? -1 : static_cast<int>(found - tabs.begin());
        SyncTabRows();
        SaveSoon();
    }

    void CloseTab(int index)
    {
        if (index < 0 || index >= static_cast<int>(tabs.size())) {
            return;
        }
        CaptureScroll();
        Remember(*tabs[static_cast<std::size_t>(index)]);
        if (shownTab == tabs[static_cast<std::size_t>(index)].get()) {
            shownTab = nullptr;
        }
        tabs.erase(tabs.begin() + index);
        if (index < active) {
            --active;
        }
        active = tabs.empty() ? -1 : std::clamp(active, 0, static_cast<int>(tabs.size()) - 1);
        if (Current() != nullptr) {
            LoadCurrent();
        } else {
            Welcome();
        }
        Save();
    }

    void SetStatus(const std::string& text)
    {
        status = text;
        if (statusLabel) {
            statusLabel->set_text(status);
        }
    }

    // ===== Tab menu =====

    /*************************************************************************
     * BuildTabMenu
     *
     * The menu of a right-clicked tab, as WinMR's: copy the file name or
     * the full path, show the file in the file manager, reload or close it.
     * The actions work on `menuTab`.
     *
     *************************************************************************/
    void BuildTabMenu()
    {
        auto actions = Gio::SimpleActionGroup::create();
        actions->add_action("copy-name", [this]() {
            if (const Tab* tab = MenuTab()) {
                CopyText(DisplayBaseName(tab->path));
            }
        });
        actions->add_action("copy-path", [this]() {
            if (const Tab* tab = MenuTab()) {
                CopyText(DisplayName(tab->path));
            }
        });
        actions->add_action("reveal", [this]() {
            if (const Tab* tab = MenuTab()) {
                ShowInFolder(tab->path);
            }
        });
        actions->add_action("reload", [this]() {
            if (MenuTab() == nullptr) {
                return;
            }
            if (menuTab != active) {
                SwitchTab(menuTab);
            }
            Run(Command::Reload);
        });
        actions->add_action("close", [this]() {
            if (MenuTab() != nullptr) {
                CloseTab(menuTab);
            }
        });
        window->insert_action_group("tab", actions);

        auto copy = Gio::Menu::create();
        copy->append("Copy File _Name", "tab.copy-name");
        copy->append("Copy Full _Path", "tab.copy-path");
        copy->append("Show in _Folder", "tab.reveal");
        auto file = Gio::Menu::create();
        file->append("_Reload", "tab.reload");
        file->append("_Close", "tab.close");
        auto menu = Gio::Menu::create();
        menu->append_section(copy);
        menu->append_section(file);
        tabStrip->setMenu(menu);
        tabStrip->menuOpened = [this](int index) { menuTab = index; };
    }

    Tab* MenuTab()
    {
        return menuTab >= 0 && menuTab < static_cast<int>(tabs.size()) ? tabs[static_cast<std::size_t>(menuTab)].get()
                                                                       : nullptr;
    }

    void CopyText(const std::string& text)
    {
        window->get_clipboard()->set_text(text);
        SetStatus("Copied: " + text);
    }

    // The file manager opens the folder with the file selected, through the
    // FileManager1 D-Bus interface or the OpenURI portal under Flatpak.
    void ShowInFolder(const std::filesystem::path& path)
    {
        auto launcher = Gtk::FileLauncher::create(Gio::File::create_for_path(path.string()));
        launcher->open_containing_folder(*window, [this, launcher, path](const Glib::RefPtr<Gio::AsyncResult>& result) {
            try {
                launcher->open_containing_folder_finish(result);
            } catch (const Glib::Error& error) {
                SetStatus("Cannot show " + DisplayName(path) + ": " + error.what());
            }
        });
    }

    // ===== Loading =====

    struct Stamp {
        std::filesystem::file_time_type modified{};
        std::uintmax_t size = 0;
    };

    static Stamp Probe(const std::filesystem::path& path, std::error_code& error)
    {
        Stamp stamp;
        stamp.modified = std::filesystem::last_write_time(path, error);
        if (!error) {
            stamp.size = std::filesystem::file_size(path, error);
        }
        return stamp;
    }

    /*************************************************************************
     * CheckFiles
     *
     * Only the visible tab is checked; hidden tabs are checked when shown. A
     * tab that has never loaded is retried once its time or size moves on
     * from the failed attempt.
     *
     *************************************************************************/
    void CheckFiles()
    {
        auto* tab = Current();
        if (tab == nullptr) {
            return;
        }
        std::error_code error;
        const auto stamp = Probe(tab->path, error);
        const bool changed = !error && (stamp.modified != tab->modified || stamp.size != tab->size);
        if (changed) {
            CaptureScroll();
            LoadCurrent(tab->loaded);
        }
    }

    /*************************************************************************
     * LoadCurrent
     *
     * Shows the current tab, reading the file only when it is new or has
     * changed on disk. A file caught half written by another program fails
     * to read; the last good copy stays on screen and the next poll picks
     * up the finished one.
     *
     *************************************************************************/
    void LoadCurrent(bool reload = false)
    {
        auto* tab = Current();
        if (tab == nullptr) {
            return;
        }
        HidePopup();
        SyncTabRows();
        window->set_title(DisplayBaseName(tab->path) + " - xmr");
        if (tab->pdf) {
            ShowPdf(*tab, reload);
            return;
        }
        LeavePdf();
        try {
            if (tab->loaded && !reload) {
                std::error_code error;
                const auto stamp = Probe(tab->path, error);
                reload = !error && (stamp.modified != tab->modified || stamp.size != tab->size);
            }
            const bool read = reload || !tab->loaded;
            if (read) {
                // Stamped before reading, so a write during the read is
                // noticed by the next check.
                const auto modified = std::filesystem::last_write_time(tab->path);
                const auto size = std::filesystem::file_size(tab->path);
                if (!tab->loaded) {
                    tab->modified = modified;
                    tab->size = size;
                }
                auto encoding = tab->encoding;
                const bool plain = core::IsPlainText(tab->path);
                std::string source;
                std::shared_ptr<const epub::Book> book;
                std::shared_ptr<BookPictures> pictures;
                if (tab->epub) {
                    auto opened = std::make_shared<epub::Book>(epub::Read(tab->path));
                    source = std::move(opened->markdown);
                    opened->markdown.clear();
                    book = std::move(opened);
                    pictures = std::make_shared<BookPictures>(book);
                } else {
                    source = core::ReadMarkdown(tab->path, encoding);
                    if (plain) {
                        source = core::AddChapterHeadings(std::move(source));
                    }
                }
                std::error_code error;
                const auto after = Probe(tab->path, error);
                if (error || after.modified != modified || after.size != size) {
                    throw std::runtime_error("The file changed while it was being read.");
                }
                const auto folder = tab->path.parent_path();
                auto document = core::RenderMarkdown(
                    source,
                    [&](const std::string& target) { return FindPicture(folder, pictures, target).width > 0; },
                    book ? &book->fonts : nullptr, plain);
                if (book) {
                    ApplyContents(document, *book);
                }
                tab->document = std::move(document);
                tab->source = std::move(source);
                tab->book = std::move(book);
                tab->pictures = std::move(pictures);
                tab->encoding = encoding;
                tab->modified = modified;
                tab->size = size;
                tab->loaded = true;
                if (tab->epub) {
                    FoldFirst(*tab);
                }
            }
            if (read || shownTab != tab) {
                ShowDocument(*tab);
            }
            std::string text = DisplayName(tab->path) + "  |  ";
            if (tab->book && !tab->book->title.empty()) {
                text += tab->book->title + "  |  ";
            }
            text += std::to_string(tab->document.headings.size()) +
                    (tab->book && !tab->book->contents.empty() ? " contents entries" : " headings");
            if (tab->document.headings.size() > kMaxContents) {
                text += " (contents lists the first " + std::to_string(kMaxContents) + ")";
            }
            SetStatus(text);
        } catch (const std::exception& error) {
            const std::string text = std::string(error.what()) + " " + DisplayName(tab->path);
            if (tab->loaded) {
                if (shownTab != tab) {
                    ShowDocument(*tab);
                }
            } else {
                ShowMessage(text);
            }
            SetStatus(text);
        }
    }

    /*************************************************************************
     * FindPicture
     *
     * The picture an image target names: one in the book, or a local file.
     * Width 0 when it cannot be shown.
     *
     *************************************************************************/
    PictureSource FindPicture(const std::filesystem::path& folder, const std::shared_ptr<BookPictures>& book,
                              const std::string& target)
    {
        PictureSource source;
        if (book) {
            const auto index = book->Find(target);
            const auto size = index ? book->SizeOf(*index) : std::nullopt;
            if (size) {
                source.width = size->width;
                source.height = size->height;
                source.texture = [book, at = *index]() { return book->Texture(at); };
                source.pixbuf = [book, at = *index]() { return book->Pixbuf(at); };
            }
            return source;
        }
        const auto path = PicturePath(folder, target);
        if (const auto* file = path ? LoadPicture(*path) : nullptr) {
            source.width = file->pixbuf->get_width();
            source.height = file->pixbuf->get_height();
            source.texture = [texture = file->texture]() { return texture; };
            source.pixbuf = [pixbuf = file->pixbuf]() { return pixbuf; };
        }
        return source;
    }

    // The slug of the next entry at `level` in a contents tree: its path of
    // sibling numbers ("2.1.3"), so folding is remembered by place.
    static std::string NumberSlug(std::vector<unsigned>& numbers, unsigned level)
    {
        numbers.resize(std::max(1U, level), 0);
        ++numbers.back();
        std::string slug;
        for (const auto number : numbers) {
            slug += (slug.empty() ? "" : ".") + std::to_string(number);
        }
        return slug;
    }

    // A book with a table of contents lists it in the sidebar instead of
    // the headings of its text.
    static void ApplyContents(core::Document& document, const epub::Book& book)
    {
        if (book.contents.empty()) {
            return;
        }
        document.headings.clear();
        std::vector<unsigned> numbers;
        for (const auto& entry : book.contents) {
            document.headings.push_back({entry.title, NumberSlug(numbers, entry.level), entry.level,
                                         core::ReaderPosition(document, entry.offset)});
        }
    }

    // The slugs of the entries that have entries under them.
    static std::set<std::string> ParentSlugs(const std::vector<core::Heading>& headings)
    {
        std::set<std::string> slugs;
        for (std::size_t i = 0; i + 1 < headings.size(); ++i) {
            if (headings[i + 1].level > headings[i].level) {
                slugs.insert(headings[i].slug);
            }
        }
        return slugs;
    }

    // Books and PDFs have long contents, folded to the top level at first.
    static void FoldFirst(Tab& tab)
    {
        if (!tab.folded && !tab.document.headings.empty()) {
            tab.collapsed = ParentSlugs(tab.document.headings);
            tab.folded = true;
        }
    }

    // ===== PDF =====

    /*************************************************************************
     * ShowPdf
     *
     * Shows a PDF tab in the page view. Reading and rendering happen on the
     * view's worker thread; the status line follows through PdfChanged. The
     * file is opened again when it is new to the view, when asked to reload,
     * or when it has changed on disk, keeping the page in view.
     *
     *************************************************************************/
    void ShowPdf(Tab& tab, bool reload)
    {
        std::error_code error;
        const auto stamp = Probe(tab.path, error);
        if (!error) {
            reload = reload || (tab.loaded && (stamp.modified != tab.modified || stamp.size != tab.size));
            tab.modified = stamp.modified;
            tab.size = stamp.size;
        }
        tab.loaded = true;
        if (shownTab != &tab) {
            ClearReader();
            shownTab = &tab;
        }
        jumped = {};
        scaleTimer.disconnect();
        SetScaleRange();
        stack->set_visible_child(pdfView->Widget());
        const bool fresh = pdfView->Path() != tab.path;
        if (fresh) {
            // The bookmarks from the last load stay until the view has read
            // the file again.
            tab.pdfDocument = 0;
        }
        RebuildTree();
        if (fresh || reload) {
            pdfView->Open(tab.path, tab.pdfPosition, tab.pdfZoom, !fresh);
        }
        if (fresh && !SearchFocused()) {
            pdfView->Focus();
        }
        PdfChanged();
    }

    // Back to the reader. The page view keeps nothing for the PDF tab, which
    // opens its file again when it is next shown.
    void LeavePdf()
    {
        if (pdfView->Path().empty()) {
            return;
        }
        pdfView->Close();
        if (PdfShown()) {
            shownTab = nullptr;
        }
        stack->set_visible_child(*readerScroller);
        scaleTimer.disconnect();
        shownScale = zoom;
        SetScaleRange();
    }

    // The page view's page, zoom or document changed.
    void PdfChanged()
    {
        auto* tab = shownTab;
        if (!PdfShown() || pdfView->Path() != tab->path) {
            return;
        }
        const auto& state = pdfView->State();
        switch (state.phase) {
        case PdfState::Phase::Ready: {
            if (state.document != tab->pdfDocument) {
                LoadBookmarks(*tab);
            }
            if (!scaleTimer.connected()) {
                shownScale = state.zoom;
                SyncScaleControl();
            }
            SetStatus("Page " + std::to_string(state.page) + " of " + std::to_string(state.pages) + "  |  " +
                      std::to_string(state.zoom) + "%" + (state.fitWidth ? " (fit width)" : "") + "  |  " +
                      DisplayName(tab->path));
            FollowSoon();
            break;
        }
        case PdfState::Phase::Failed:
            SetStatus("Cannot open PDF: " + state.message);
            break;
        default:
            SetStatus("Opening " + DisplayName(tab->path) + "\u2026");
            break;
        }
    }

    // Takes the page view's bookmarks into the tab as headings.
    void LoadBookmarks(Tab& tab)
    {
        tab.pdfDocument = pdfView->State().document;
        std::vector<core::Heading> headings;
        std::vector<unsigned> numbers;
        for (const auto& item : pdfView->Outline()) {
            headings.push_back({item.title, NumberSlug(numbers, item.level), item.level, item.page});
        }
        tab.document.headings = std::move(headings);
        FoldFirst(tab);
        jumped = {};
        RebuildTree();
        SyncCommands();
    }

    // ===== Messages =====

    void ClearReader()
    {
        restoring = false;
        restoreTimer.disconnect();
        decorations.clear();
        tableLayouts.clear();
        shownPictures.clear();
        buffer->set_text("");
    }

    void ShowMessage(const std::string& text)
    {
        LeavePdf();
        HidePopup();
        shownTab = nullptr;
        restoring = false;
        decorations.clear();
        tableLayouts.clear();
        shownPictures.clear();
        buffer->set_text(text);
        buffer->apply_tag(tags.body, buffer->begin(), buffer->end());
        ClearTree();
    }

    /*************************************************************************
     * Welcome
     *
     * The text shown with no file open, WinMR's with the Linux settings
     * path.
     *
     *************************************************************************/
    void Welcome()
    {
        SyncTabRows();
        window->set_title("xmr");
        auto where = state.string();
        const std::string home = Glib::get_home_dir();
        if (!home.empty() && StartsWith(where, (home + "/").c_str())) {
            where = "~" + where.substr(home.size());
        }
        ShowMessage("xmr\n\nMarkdown, PDF and EPUB Reader for Linux\n\n"
                    "Open Markdown, PDF and EPUB files with Ctrl+O, or drop files into this window.\n\n"
                    "Ctrl+F  Find     Ctrl+Tab  Switch tabs     Ctrl+W  Close tab\n"
                    "Ctrl+B  Toggle contents     Ctrl+E  Edit externally\n"
                    "Ctrl+P  Print or save as PDF\n"
                    "Ctrl+T  Switch between Ayu Dark and Ayu Light\n"
                    "F1  Help     Alt+X  Exit\n"
                    "Ctrl+Plus / Minus  Text size     Ctrl+0  Normal size\n\n"
                    "Your tabs and reading positions are saved in " +
                    DisplayName(where) + ".");
        buffer->apply_tag(tags.welcome, buffer->begin(), buffer->end());
        SetStatus("Read-only  |  " + std::string(colors->name) + "  |  Ctrl+O to open");
    }

    // ===== Document display =====

    Gtk::TextIter At(long offset) const
    {
        const long length = shownTab != nullptr ? shownTab->document.length : buffer->get_char_count();
        return buffer->get_iter_at_offset(static_cast<int>(std::clamp(offset, 0L, length)));
    }

    /*************************************************************************
     * ShowDocument
     *
     * Puts a rendered document in the buffer and styles it. Block spans
     * cover their closing newline too, since paragraph properties such as
     * margins and spacing are read from the whole line.
     *
     *************************************************************************/
    void ShowDocument(Tab& tab)
    {
        shownTab = &tab;
        const auto& document = tab.document;
        decorations.clear();
        buffer->set_text(document.text);
        buffer->apply_tag(tags.body, buffer->begin(), buffer->end());
        for (const auto& span : document.spans) {
            const auto start = At(span.start);
            const auto end = At(span.end);
            const auto blockEnd = At(span.end + 1);
            switch (span.kind) {
            case core::SpanKind::Paragraph:
                buffer->apply_tag(tags.paragraph, start, blockEnd);
                break;
            case core::SpanKind::Heading:
                buffer->apply_tag(tags.headings[std::clamp(span.level, 1U, 6U) - 1], start, blockEnd);
                break;
            case core::SpanKind::CodeBlock: {
                buffer->apply_tag(tags.codeBlock, start, blockEnd);
                buffer->apply_tag(tags.codeFirst, start, At(span.start + 1));
                auto last = end;
                last.set_line_offset(0);
                auto lastNext = last;
                lastNext.forward_char();
                buffer->apply_tag(tags.codeLast, last, lastNext);
                break;
            }
            case core::SpanKind::Rule:
                buffer->apply_tag(tags.rule, start, blockEnd);
                break;
            case core::SpanKind::Strong:
                buffer->apply_tag(tags.strong, start, end);
                break;
            case core::SpanKind::Emphasis:
                buffer->apply_tag(tags.emphasis, start, end);
                break;
            case core::SpanKind::Strike:
                buffer->apply_tag(tags.strike, start, end);
                break;
            case core::SpanKind::Code:
                buffer->apply_tag(tags.code, start, end);
                break;
            case core::SpanKind::Link:
                buffer->apply_tag(tags.link, start, end);
                break;
            case core::SpanKind::Font:
                if (tab.book && span.face > 0 && span.face <= tab.book->fonts.faces.size()) {
                    buffer->apply_tag(FontTag(tab.book->fonts.faces[span.face - 1]), start, end);
                }
                break;
            case core::SpanKind::Syntax: {
                const auto found = tags.syntax.find(span.ink);
                if (found != tags.syntax.end()) {
                    buffer->apply_tag(found->second, start, end);
                }
                break;
            }
            }
            const bool block = span.kind == core::SpanKind::Paragraph || span.kind == core::SpanKind::Heading ||
                               span.kind == core::SpanKind::CodeBlock || span.kind == core::SpanKind::Rule;
            if (!block) {
                continue;
            }
            const bool code = span.kind == core::SpanKind::CodeBlock;
            const bool indented = span.listDepth > 0 || span.quoteDepth > 0 || span.marker || code;
            if (indented) {
                buffer->apply_tag(IndentTag(span.listDepth, span.quoteDepth, span.marker, code), start, blockEnd);
            }
            if (span.quoteDepth > 0) {
                buffer->apply_tag(tags.quote, start, blockEnd);
                AddQuoteBar(span.start, span.end, span.quoteDepth);
            }
        }
        for (std::size_t i = 0; i < document.tables.size(); ++i) {
            const auto& table = document.tables[i];
            while (tableTags.size() <= i) {
                tableTags.push_back(AddTag());
            }
            buffer->apply_tag(tableTags[i], At(table.start), At(table.end));
            for (const auto& row : table.rows) {
                if (row.header) {
                    buffer->apply_tag(tags.tableHeader, At(row.start), At(row.end));
                }
            }
            if (table.quoteDepth > 0) {
                buffer->apply_tag(tags.quote, At(table.start), At(table.end));
                AddQuoteBar(table.start, table.end - 1, table.quoteDepth);
            }
            if (table.end < document.length) {
                buffer->apply_tag(tags.afterTable, At(table.end), At(table.end + 1));
            }
            decorations.push_back({table.start, table.end - 1, static_cast<int>(i), 0});
        }
        std::sort(decorations.begin(), decorations.end(),
                  [](const Decoration& a, const Decoration& b) { return a.start < b.start; });
        ShowPictures(tab);
        LayoutTables();
        RebuildTree();
        RestoreScroll(tab);
        reader->queue_draw();
    }

    Glib::RefPtr<Gtk::TextTag> FontTag(const std::string& face)
    {
        auto& tag = fontTags[face];
        if (!tag) {
            tag = AddTag();
            tag->property_family() = face;
        }
        return tag;
    }

    // Consecutive blocks of one quote share a single bar, so it runs on
    // through the space between paragraphs.
    void AddQuoteBar(long start, long end, unsigned depth)
    {
        for (auto it = decorations.rbegin(); it != decorations.rend(); ++it) {
            if (it->table >= 0) {
                continue;
            }
            const bool adjacent = it->quote == depth && start <= it->end + 2 && end >= it->end;
            if (adjacent) {
                it->end = end;
                return;
            }
            break;
        }
        decorations.push_back({start, end, -1, depth});
    }

    // ===== Pictures =====

    /*************************************************************************
     * LoadPicture
     *
     * The decoded picture at `path`, from the cache while the file is
     * unchanged. Null when the file is missing, too large or not a picture
     * gdk-pixbuf can decode.
     *
     *************************************************************************/
    const PictureFile* LoadPicture(const std::filesystem::path& path)
    {
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            return nullptr;
        }
        const auto size = std::filesystem::file_size(path, error);
        const auto modified = error ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(path, error);
        if (error || size == 0 || size > kMaxPictureBytes) {
            return nullptr;
        }
        const auto found = pictureFiles.find(path);
        if (found != pictureFiles.end() && found->second.modified == modified && found->second.size == size) {
            return &found->second;
        }
        PictureFile file{modified, size, {}, {}};
        try {
            file.pixbuf = Gdk::Pixbuf::create_from_file(path.string());
            if (auto turned = file.pixbuf->apply_embedded_orientation()) {
                file.pixbuf = turned;
            }
            const int longest = std::max(file.pixbuf->get_width(), file.pixbuf->get_height());
            if (longest > kMaxPicturePixels) {
                const double scale = static_cast<double>(kMaxPicturePixels) / longest;
                file.pixbuf = file.pixbuf->scale_simple(
                    std::max(1, static_cast<int>(std::lround(file.pixbuf->get_width() * scale))),
                    std::max(1, static_cast<int>(std::lround(file.pixbuf->get_height() * scale))),
                    Gdk::InterpType::BILINEAR);
            }
            file.texture = Gdk::Texture::create_for_pixbuf(file.pixbuf);
        } catch (const Glib::Error&) {
            pictureFiles.erase(path);
            return nullptr;
        }
        if (!file.pixbuf || !file.texture) {
            pictureFiles.erase(path);
            return nullptr;
        }
        // A rough bound on memory: a long session drops the lot and decodes
        // what it still shows again.
        if (pictureFiles.size() >= 200 && found == pictureFiles.end()) {
            pictureFiles.clear();
        }
        auto& entry = pictureFiles[path];
        entry = std::move(file);
        return &entry;
    }

    /*************************************************************************
     * ShowPictures
     *
     * Swaps each picture's U+FFFC in the buffer for its paintable. The
     * buffer gives new text no tags, so the character's tags (block, link,
     * indent) are put back on the picture.
     *
     *************************************************************************/
    void ShowPictures(const Tab& tab)
    {
        shownPictures.clear();
        const auto folder = tab.path.parent_path();
        for (const auto& picture : tab.document.pictures) {
            auto paintable = PicturePaintable::create(FindPicture(folder, tab.pictures, picture.target));
            shownPictures.push_back(paintable);
            auto at = At(picture.position);
            if (at.get_char() != 0xFFFC) {
                continue;
            }
            const auto applied = at.get_tags();
            auto next = at;
            next.forward_char();
            at = buffer->erase(at, next);
            buffer->insert_paintable(at, paintable);
            const auto start = At(picture.position);
            const auto end = At(picture.position + 1);
            for (const auto& tag : applied) {
                buffer->apply_tag(tag, start, end);
            }
        }
        SizePictures();
    }

    // A picture's size in points at 100 %. One pixel is 3/4 point.
    static std::pair<double, double> PicturePoints(const core::Picture& picture, const PictureSource& source)
    {
        double width = source.width * 0.75;
        double height = source.height * 0.75;
        const double em = picture.heading > 0 ? kHeadingPoints[std::clamp(picture.heading, 1U, 6U) - 1]
                                              : (picture.columns > 0 ? kTablePoints : kBodyPoints);
        const double ratio = width / height;
        if (picture.emWidth > 0) {
            width = picture.emWidth * em;
            height = picture.emHeight > 0 ? picture.emHeight * em : width / ratio;
        } else if (picture.emHeight > 0) {
            height = picture.emHeight * em;
            width = height * ratio;
        }
        return {width, height};
    }

    /*************************************************************************
     * SizePictures
     *
     * Pictures at their own size scaled by the zoom, as WinMR, or for the
     * pictures a book uses as characters, in proportion to the text; shrunk to
     * the room they have: the reader's text width less the block's indent,
     * or a share of it in a table.
     *
     *************************************************************************/
    void SizePictures()
    {
        if (shownTab == nullptr) {
            return;
        }
        const auto& pictures = shownTab->document.pictures;
        const int view = readerScroller ? readerScroller->get_width() : 0;
        for (std::size_t i = 0; i < shownPictures.size() && i < pictures.size(); ++i) {
            const auto& paintable = shownPictures[i];
            const auto& source = paintable->source();
            if (source.width <= 0) {
                continue;
            }
            const auto& picture = pictures[i];
            auto [width, height] = PicturePoints(picture, source);
            width *= zoom / 75.0;
            height *= zoom / 75.0;
            if (view > 0) {
                int room = view - 2 * kReaderInsetX - Scaled(picture.listDepth * 21.0 + picture.quoteDepth * 19.0);
                if (picture.columns > 0) {
                    room = room / static_cast<int>(picture.columns) - Scaled(16);
                }
                room = std::max(room, 16);
                if (width > room) {
                    height = height * room / width;
                    width = room;
                }
            }
            paintable->resize(std::max(1, static_cast<int>(std::lround(width))),
                              std::max(1, static_cast<int>(std::lround(height))));
        }
    }

    /*************************************************************************
     * LayoutTables
     *
     * Columns are as wide as their widest cell plus padding. A text view
     * cannot wrap inside a cell, and a shrunk column lets its text run past
     * the next tab stop, so a table wider than the reader stays one line
     * per row and the reader scrolls sideways instead. Each cell is placed
     * by the tab stop before it, aligned as the Markdown asks.
     *
     *************************************************************************/
    void LayoutTables()
    {
        tableLayouts.clear();
        if (shownTab == nullptr) {
            return;
        }
        const auto& document = shownTab->document;
        const int pad = Scaled(8);
        auto layout = reader->create_pango_layout("");
        for (std::size_t i = 0; i < document.tables.size(); ++i) {
            const auto& table = document.tables[i];
            const int margin = Scaled(table.listDepth * 21.0 + table.quoteDepth * 19.0);
            std::vector<const core::Span*> cellStyles;
            for (const auto& span : document.spans) {
                const bool styled = span.kind == core::SpanKind::Code || span.kind == core::SpanKind::Strong
                                    || span.kind == core::SpanKind::Emphasis || span.kind == core::SpanKind::Font;
                if (styled && span.start >= table.start && span.end <= table.end) {
                    cellStyles.push_back(&span);
                }
            }
            std::vector<int> widths(table.columns, 2 * pad);
            for (const auto& row : table.rows) {
                Pango::FontDescription font("Sans");
                font.set_size(static_cast<int>(ScaledPoints(11) * PANGO_SCALE));
                font.set_weight(row.header ? Pango::Weight::BOLD : Pango::Weight::NORMAL);
                layout->set_font_description(font);
                for (std::size_t c = 0; c < row.cells.size() && c < widths.size(); ++c) {
                    const auto& cell = row.cells[c];
                    // The slice keeps a picture's character, so offsets
                    // stay those of the buffer; a zero width space of the
                    // same length measures nothing in its place, and the
                    // picture's own width is added.
                    std::string text = buffer->get_slice(At(cell.start), At(cell.end));
                    int pictures = 0;
                    for (std::size_t at = text.find(kObjectCharacter); at != std::string::npos;
                         at = text.find(kObjectCharacter, at)) {
                        text.replace(at, 3, "\u200B");
                    }
                    for (std::size_t p = 0; p < document.pictures.size() && p < shownPictures.size(); ++p) {
                        const long position = document.pictures[p].position;
                        if (position >= cell.start && position < cell.end) {
                            pictures += shownPictures[p]->width();
                        }
                    }
                    layout->set_text(text);
                    auto attributes = CellAttributes(text, cell, cellStyles);
                    layout->set_attributes(attributes);
                    int width = 0;
                    int height = 0;
                    layout->get_pixel_size(width, height);
                    widths[c] = std::max(widths[c], width + pictures + 2 * pad);
                }
            }
            TableLayout result;
            result.edges.push_back(0);
            for (const int width : widths) {
                result.edges.push_back(result.edges.back() + width);
            }
            Pango::TabArray stops(static_cast<int>(std::max(1U, table.columns)), true);
            for (unsigned c = 0; c < table.columns; ++c) {
                const auto align = c < table.align.size() ? table.align[c] : core::Align::Default;
                const int left = result.edges[c];
                const int right = result.edges[c + 1];
                if (align == core::Align::Center) {
                    stops.set_tab(static_cast<int>(c), Pango::TabAlign::CENTER, (left + right) / 2);
                } else if (align == core::Align::Right) {
                    stops.set_tab(static_cast<int>(c), Pango::TabAlign::RIGHT, right - pad);
                } else {
                    stops.set_tab(static_cast<int>(c), Pango::TabAlign::LEFT, left + pad);
                }
            }
            auto& tag = tableTags[i];
            tag->property_size_points() = ScaledPoints(11);
            tag->property_left_margin() = kReaderInsetX + margin;
            tag->property_indent() = 0;
            tag->property_pixels_above_lines() = Scaled(5);
            tag->property_pixels_below_lines() = Scaled(5);
            tag->property_tabs() = stops;
            tag->property_wrap_mode() = Gtk::WrapMode::NONE;
            tableLayouts.push_back(std::move(result));
        }
    }

    /*************************************************************************
     * CellAttributes
     *
     * The inline code, strong and emphasis styles inside one cell, so the
     * cell is measured in the fonts it is drawn in: a monospace code span
     * is much wider than the same text in the body font.
     *
     *************************************************************************/
    Pango::AttrList CellAttributes(const std::string& text,
                                   const core::TableCell& cell,
                                   const std::vector<const core::Span*>& spans) const
    {
        Pango::AttrList attributes;
        const auto byteAt = [&text, &cell](long offset) {
            const long chars = std::clamp(offset - cell.start, 0L, cell.end - cell.start);
            return static_cast<unsigned>(g_utf8_offset_to_pointer(text.c_str(), chars) - text.c_str());
        };
        for (const auto* span : spans) {
            if (span->end <= cell.start || span->start >= cell.end) {
                continue;
            }
            const unsigned first = byteAt(span->start);
            const unsigned last = byteAt(span->end);
            const auto add = [&](Pango::Attribute attribute) {
                attribute.set_start_index(first);
                attribute.set_end_index(last);
                attributes.insert(attribute);
            };
            if (span->kind == core::SpanKind::Code) {
                add(Pango::Attribute::create_attr_family("Monospace"));
                add(Pango::Attribute::create_attr_size(static_cast<int>(ScaledPoints(11) * PANGO_SCALE)));
            } else if (span->kind == core::SpanKind::Strong) {
                add(Pango::Attribute::create_attr_weight(Pango::Weight::BOLD));
            } else if (span->kind == core::SpanKind::Font) {
                if (shownTab->book && span->face > 0 && span->face <= shownTab->book->fonts.faces.size()) {
                    add(Pango::Attribute::create_attr_family(shownTab->book->fonts.faces[span->face - 1]));
                }
            } else {
                add(Pango::Attribute::create_attr_style(Pango::Style::ITALIC));
            }
        }
        return attributes;
    }

    void ReflowSoon()
    {
        reflowTimer.disconnect();
        reflowTimer = Glib::signal_timeout().connect(
            [this]() {
                Reflow();
                return false;
            },
            150);
    }

    void Reflow()
    {
        const bool hasLayout = shownTab != nullptr &&
                               (!shownTab->document.tables.empty() || !shownTab->document.pictures.empty());
        if (!hasLayout) {
            return;
        }
        CaptureScroll();
        SizePictures();
        LayoutTables();
        RestoreScroll(*shownTab);
    }

    /*************************************************************************
     * DrawDecorations
     *
     * Quote bars and table grids, drawn after the text in the Rule colour.
     * Only decorations overlapping the visible lines are measured.
     *
     *************************************************************************/
    void DrawDecorations(const Glib::RefPtr<Gtk::Snapshot>& snapshot)
    {
        if (shownTab == nullptr || decorations.empty()) {
            return;
        }
        Gdk::Rectangle visible;
        reader->get_visible_rect(visible);
        Gtk::TextIter top;
        Gtk::TextIter bottom;
        reader->get_iter_at_location(top, visible.get_x(), visible.get_y());
        reader->get_iter_at_location(bottom, visible.get_x(), visible.get_y() + visible.get_height());
        const long first = top.get_offset();
        const long last = bottom.get_offset();
        const auto rule = Ink(core::Ink::Rule);
        const auto toWidget = [this](int bufferX, int bufferY, int& x, int& y) {
            reader->buffer_to_window_coords(Gtk::TextWindowType::WIDGET, bufferX, bufferY, x, y);
        };
        const auto lineSpan = [this](long offset, int& y, int& height) {
            reader->get_line_yrange(At(offset), y, height);
        };
        for (const auto& decoration : decorations) {
            if (decoration.end < first || decoration.start > last) {
                continue;
            }
            if (decoration.table < 0) {
                int y1 = 0;
                int h1 = 0;
                int y2 = 0;
                int h2 = 0;
                lineSpan(decoration.start, y1, h1);
                lineSpan(decoration.end, y2, h2);
                for (unsigned level = 1; level <= decoration.quote; ++level) {
                    int x = 0;
                    int y = 0;
                    toWidget(kReaderInsetX + Scaled(level * 19.0 - 13.0), y1, x, y);
                    snapshot->append_color(rule, Gdk::Rectangle(x, y, std::max(2, Scaled(3)), y2 + h2 - y1));
                }
                continue;
            }
            const auto index = static_cast<std::size_t>(decoration.table);
            if (index >= tableLayouts.size() || index >= shownTab->document.tables.size()) {
                continue;
            }
            const auto& table = shownTab->document.tables[index];
            const auto& edges = tableLayouts[index].edges;
            if (table.rows.empty() || edges.size() < 2) {
                continue;
            }
            Gdk::Rectangle origin;
            reader->get_iter_location(At(table.rows.front().start), origin);
            std::vector<int> lines;
            int y = 0;
            int height = 0;
            for (const auto& row : table.rows) {
                lineSpan(row.start, y, height);
                lines.push_back(y);
            }
            lines.push_back(y + height);
            int left = 0;
            int topY = 0;
            toWidget(origin.get_x(), lines.front(), left, topY);
            const int width = edges.back();
            const int tableHeight = lines.back() - lines.front();
            for (const int line : lines) {
                snapshot->append_color(rule, Gdk::Rectangle(left, topY + line - lines.front(), width + 1, 1));
            }
            for (const int edge : edges) {
                snapshot->append_color(rule, Gdk::Rectangle(left + edge, topY, 1, tableHeight));
            }
        }
    }

    // ===== Scroll position =====

    long TopOffset() const
    {
        Gdk::Rectangle visible;
        reader->get_visible_rect(visible);
        Gtk::TextIter top;
        reader->get_iter_at_location(top, visible.get_x(), visible.get_y());
        return top.get_offset();
    }

    bool AtBottom() const
    {
        const auto adjustment = readerScroller->get_vadjustment();
        return adjustment->get_value() >= adjustment->get_upper() - adjustment->get_page_size() - 1;
    }

    /*************************************************************************
     * CaptureScroll
     *
     * Remembers the shown tab's reading position. Skipped while a restore
     * is still settling, when the view's position is not the reader's.
     *
     *************************************************************************/
    void CaptureScroll()
    {
        if (shownTab == nullptr || restoring) {
            return;
        }
        if (shownTab->pdf) {
            if (pdfView->Path() == shownTab->path && pdfView->State().phase == PdfState::Phase::Ready) {
                shownTab->pdfPosition = pdfView->Position();
                shownTab->pdfZoom = pdfView->Zoom();
            }
            return;
        }
        const long top = TopOffset();
        if (shownTab->clamped && AtBottom() && top < shownTab->scroll) {
            return;
        }
        shownTab->clamped = false;
        shownTab->scroll = top;
    }

    /*************************************************************************
     * RestoreScroll
     *
     * Scrolls to the tab's saved character. GTK lays long buffers out in
     * the background, so the scroll is queued on a mark and finishes when
     * the layout reaches it; until it settles, the position is not taken
     * as the user's.
     *
     *************************************************************************/
    void RestoreScroll(Tab& tab)
    {
        restoreTimer.disconnect();
        if (tab.scroll <= 0) {
            restoring = false;
            readerScroller->get_vadjustment()->set_value(0);
            return;
        }
        buffer->move_mark(restoreMark, At(tab.scroll));
        PinLeft();
        reader->scroll_to(restoreMark, 0, 0, 0);
        restoring = true;
        SettleSoon();
    }

    void SettleSoon()
    {
        restoreTimer.disconnect();
        restoreTimer = Glib::signal_timeout().connect(
            [this]() {
                FinishRestore();
                return false;
            },
            300);
    }

    // A document that became shorter cannot reach the saved place. The
    // place is kept while the view stays parked at the end.
    void FinishRestore()
    {
        restoring = false;
        if (shownTab == nullptr) {
            return;
        }
        const long top = TopOffset();
        shownTab->clamped = top < shownTab->scroll && AtBottom();
    }

    void Scrolled()
    {
        HidePopup();
        if (restoring) {
            PinLeft();
            SettleSoon();
        }
        FollowSoon();
    }

    void FollowSoon()
    {
        if (followPending) {
            return;
        }
        followPending = true;
        Glib::signal_idle().connect_once([this]() {
            followPending = false;
            FollowScroll();
        });
    }

    /*************************************************************************
     * Reveal
     *
     * Scrolls `offset` to just below the top of the reader, with a little
     * context above it, whichever widget has the focus.
     *
     *************************************************************************/
    void Reveal(long offset)
    {
        restoring = false;
        restoreTimer.disconnect();
        buffer->move_mark(revealMark, At(offset));
        Gdk::Rectangle visible;
        reader->get_visible_rect(visible);
        const double height = std::max(1, visible.get_height());
        PinLeft();
        reader->scroll_to(revealMark, 0, 0, std::clamp(kRevealGap / height, 0.0, 0.45));
    }

    /*************************************************************************
     * PinLeft
     *
     * Holds the reader at its left edge until a programmatic scroll has
     * settled. Mark scrolls finish in a later layout pass, so the hold
     * outlasts the call by a short timer, renewed while a restore settles.
     *
     *************************************************************************/
    void PinLeft()
    {
        pinLeft = true;
        readerScroller->get_hadjustment()->set_value(0);
        pinTimer.disconnect();
        pinTimer = Glib::signal_timeout().connect(
            [this]() {
                pinLeft = false;
                return false;
            },
            500);
    }

    void HoldLeft()
    {
        const auto adjustment = readerScroller->get_hadjustment();
        const bool shifted = pinLeft && adjustment->get_value() != 0;
        if (shifted) {
            adjustment->set_value(0);
        }
    }

    // ===== Contents sidebar =====

    void ClearTree()
    {
        rebuildingTree = true;
        treeSelection->set_model({});
        treeModel.reset();
        headingParent.clear();
        rebuildingTree = false;
    }

    /*************************************************************************
     * RebuildTree
     *
     * Nests the headings by level with a parent stack; a skipped level (H1
     * then H3) simply nests one deeper. Sections folded last time are
     * folded again by slug.
     *
     *************************************************************************/
    void RebuildTree()
    {
        rebuildingTree = true;
        const auto& headings = shownTab->document.headings;
        const auto shown = std::min(headings.size(), kMaxContents);
        auto top = Gio::ListStore<HeadingItem>::create();
        std::vector<Glib::RefPtr<HeadingItem>> items;
        std::vector<std::pair<unsigned, std::size_t>> parents;
        headingParent.assign(shown, -1);
        for (std::size_t i = 0; i < shown; ++i) {
            while (!parents.empty() && parents.back().first >= headings[i].level) {
                parents.pop_back();
            }
            auto item = HeadingItem::create(i);
            if (parents.empty()) {
                top->append(item);
            } else {
                auto& parent = items[parents.back().second];
                if (!parent->children) {
                    parent->children = Gio::ListStore<HeadingItem>::create();
                }
                parent->children->append(item);
                headingParent[i] = static_cast<int>(parents.back().second);
            }
            items.push_back(item);
            parents.emplace_back(headings[i].level, i);
        }
        treeModel = Gtk::TreeListModel::create(
            top,
            [](const Glib::RefPtr<Glib::ObjectBase>& object) -> Glib::RefPtr<Gio::ListModel> {
                auto item = std::dynamic_pointer_cast<HeadingItem>(object);
                if (item && item->children) {
                    return item->children;
                }
                return {};
            },
            false, true);
        // Expanding a section expands everything under it again, so folds
        // inside it are put back once the rows are in.
        treeModel->signal_items_changed().connect([this](guint, guint, guint added) {
            if (added > 0) {
                FoldSoon();
            }
        });
        treeSelection->set_model(treeModel);
        ApplyCollapsed();
        treeSelection->set_selected(GTK_INVALID_LIST_POSITION);
        rebuildingTree = false;
    }

    Glib::RefPtr<HeadingItem> ItemAt(guint position) const
    {
        auto row = treeModel ? treeModel->get_row(position) : Glib::RefPtr<Gtk::TreeListRow>();
        if (!row) {
            return {};
        }
        return std::dynamic_pointer_cast<HeadingItem>(row->get_item());
    }

    void ApplyCollapsed()
    {
        if (!treeModel || shownTab == nullptr) {
            return;
        }
        const auto& headings = shownTab->document.headings;
        applyingFold = true;
        for (guint i = 0; i < treeModel->get_n_items(); ++i) {
            auto row = treeModel->get_row(i);
            auto item = ItemAt(i);
            const bool fold = row && item && item->index < headings.size() && row->get_expanded() &&
                              shownTab->collapsed.count(headings[item->index].slug) != 0;
            if (fold) {
                row->set_expanded(false);
            }
        }
        applyingFold = false;
    }

    void FoldSoon()
    {
        if (foldPending) {
            return;
        }
        foldPending = true;
        Glib::signal_idle().connect_once([this]() {
            foldPending = false;
            ApplyCollapsed();
        });
    }

    void BindRow(const Glib::RefPtr<Gtk::ListItem>& listItem)
    {
        auto row = std::dynamic_pointer_cast<Gtk::TreeListRow>(listItem->get_item());
        auto* expander = dynamic_cast<Gtk::TreeExpander*>(listItem->get_child());
        auto* label = expander != nullptr ? dynamic_cast<Gtk::Label*>(expander->get_child()) : nullptr;
        auto item = row ? std::dynamic_pointer_cast<HeadingItem>(row->get_item()) : Glib::RefPtr<HeadingItem>();
        const bool usable = item && label != nullptr && shownTab != nullptr &&
                            item->index < shownTab->document.headings.size();
        if (!usable) {
            return;
        }
        expander->set_list_row(row);
        const auto& title = shownTab->document.headings[item->index].title;
        label->set_text(title);
        label->set_tooltip_text(title);
        // The row is owned by the model and outlives this binding; the
        // connection is dropped at unbind.
        Gtk::TreeListRow* raw = row.get();
        const std::size_t index = item->index;
        auto& connection = foldConnections[listItem.get()];
        connection.disconnect();
        connection = row->property_expanded().signal_changed().connect([this, raw, index]() { Folded(raw, index); });
    }

    void Folded(Gtk::TreeListRow* row, std::size_t index)
    {
        const bool recordable = !applyingFold && !rebuildingTree && shownTab != nullptr &&
                                index < shownTab->document.headings.size();
        if (!recordable) {
            return;
        }
        const auto& slug = shownTab->document.headings[index].slug;
        if (row->get_expanded()) {
            shownTab->collapsed.erase(slug);
        } else {
            shownTab->collapsed.insert(slug);
        }
        SaveSoon();
    }

    void TreeSelected()
    {
        if (rebuildingTree || synchronizingTree) {
            return;
        }
        const auto item = ItemAt(treeSelection->get_selected());
        if (item) {
            JumpToHeading(item->index);
        }
    }

    void ActivateRow(guint position)
    {
        const auto item = ItemAt(position);
        if (item) {
            JumpToHeading(item->index);
        }
    }

    void JumpToHeading(std::size_t index)
    {
        if (shownTab == nullptr || index >= shownTab->document.headings.size()) {
            return;
        }
        const long position = shownTab->document.headings[index].position;
        if (shownTab->pdf) {
            if (position >= 0) {
                pdfView->GoToPage(static_cast<int>(position));
            }
            jumped = {index, pdfView->ScrollOffset()};
            pdfView->Focus();
            return;
        }
        reader->grab_focus();
        buffer->place_cursor(At(position));
        Reveal(position);
    }

    /*************************************************************************
     * FollowScroll
     *
     * Highlights the heading of the section at the top of the reader. If
     * that heading is inside a folded branch, its nearest visible ancestor
     * is selected instead. In a PDF it is the bookmark aiming nearest before
     * or at the page in the middle of the view; of several on that page, the
     * last (usually the deepest).
     *
     *************************************************************************/
    void FollowScroll()
    {
        if (shownTab == nullptr || !treeModel || headingParent.empty()) {
            return;
        }
        const auto& headings = shownTab->document.headings;
        if (shownTab->pdf) {
            if (jumped.scroll == pdfView->ScrollOffset() && jumped.heading < headingParent.size()) {
                SelectHeading(static_cast<int>(jumped.heading));
                return;
            }
            jumped = {};
            const long page = pdfView->State().page - 1;
            int nearest = -1;
            long best = 0;
            for (std::size_t i = 0; i < headingParent.size(); ++i) {
                const long target = headings[i].position;
                if (target >= best && target <= page) {
                    best = target;
                    nearest = static_cast<int>(i);
                }
            }
            SelectHeading(nearest);
            return;
        }
        Gdk::Rectangle visible;
        reader->get_visible_rect(visible);
        Gtk::TextIter at;
        reader->get_iter_at_location(at, visible.get_x(), visible.get_y() + 25);
        const long position = at.get_offset();
        int current = 0;
        for (std::size_t i = 0; i < headingParent.size(); ++i) {
            if (headings[i].position > position) {
                break;
            }
            current = static_cast<int>(i);
        }
        SelectHeading(current);
    }

    // Selects a heading's row, or its nearest visible ancestor's, without
    // jumping to it; -1 selects nothing.
    void SelectHeading(int current)
    {
        if (current < 0) {
            synchronizingTree = true;
            treeSelection->set_selected(GTK_INVALID_LIST_POSITION);
            synchronizingTree = false;
            return;
        }
        std::map<std::size_t, guint> rows;
        for (guint i = 0; i < treeModel->get_n_items(); ++i) {
            const auto item = ItemAt(i);
            if (item) {
                rows.emplace(item->index, i);
            }
        }
        for (int candidate = current; candidate >= 0; candidate = headingParent[static_cast<std::size_t>(candidate)]) {
            const auto found = rows.find(static_cast<std::size_t>(candidate));
            if (found == rows.end()) {
                continue;
            }
            if (treeSelection->get_selected() != found->second) {
                synchronizingTree = true;
                treeSelection->set_selected(found->second);
                synchronizingTree = false;
#if GTK_CHECK_VERSION(4, 12, 0)
                gtk_list_view_scroll_to(listView->gobj(), found->second, GTK_LIST_SCROLL_NONE, nullptr);
#endif
            }
            return;
        }
    }

    // Expand All and Collapse All. Collapsing leaves the top level, with the
    // section in view selected.
    void FoldAll(bool collapse)
    {
        if (shownTab == nullptr || shownTab->document.headings.empty()) {
            return;
        }
        shownTab->collapsed = collapse ? ParentSlugs(shownTab->document.headings) : std::set<std::string>{};
        shownTab->folded = shownTab->pdf || shownTab->epub;
        RebuildTree();
        FollowScroll();
        SaveSoon();
    }

    void TreeMenu(double x, double y)
    {
        if (shownTab == nullptr || shownTab->document.headings.empty()) {
            return;
        }
        PopupAt(*treeMenu, *listView, x, y);
    }

    // ===== Menus =====

    // A translation, and the text it is for: characters of the reader, or of
    // a page of the PDF.
    struct FoundTranslation {
        dictionary::Translation translation;
        int page = -1;                       // 0-based in a PDF, -1 in the reader
        long start = 0;
        long end = 0;
        std::wstring source;                 // the words translated
        std::string note;
    };
    FoundTranslation menuTranslation;        // what the open menu's Translate shows

    /*************************************************************************
     * BuildMenus
     *
     * The menus of the text and of the contents, and the translation. All
     * three belong to the root box, which places its popovers itself; a
     * GtkTextView does not.
     *
     *************************************************************************/
    void BuildMenus()
    {
        popup = std::make_unique<TranslatePopup>(*root);
        dictionaryLoaded.connect([this]() { FinishDictionary(); });

        auto actions = Gio::SimpleActionGroup::create();
        translateAction = actions->add_action("translate", [this]() { ShowTranslation(menuTranslation, true); });
        copyAction = actions->add_action("copy", [this]() {
            if (PdfShown()) {
                pdfView->Copy();
            } else {
                buffer->copy_clipboard(window->get_clipboard());
            }
        });
        actions->add_action("select-all", [this]() {
            if (PdfShown()) {
                pdfView->SelectAll();
            } else {
                buffer->select_range(buffer->begin(), buffer->end());
            }
        });
        actions->add_action("find", [this]() {
            // Once the closing menu has given the focus back.
            Glib::signal_idle().connect_once([this]() { ShowFind(); });
        });
        hoverAction = actions->add_action_bool("hover", [this]() { ToggleHover(); }, false);
        window->insert_action_group("reader", actions);
        auto tree = Gio::SimpleActionGroup::create();
        tree->add_action("expand", [this]() { FoldAll(false); });
        tree->add_action("collapse", [this]() { FoldAll(true); });
        window->insert_action_group("contents", tree);

        auto model = Gio::Menu::create();
        model->append("_Expand All", "contents.expand");
        model->append("_Collapse All", "contents.collapse");
        MakeMenu(treeMenu, model, *listView);
    }

    // A menu that gives the focus back to `owner`. A changed menu is made
    // anew: a GtkPopoverMenu given another model keeps its old size.
    void MakeMenu(std::unique_ptr<Gtk::PopoverMenu>& menu, const Glib::RefPtr<Gio::Menu>& model, Gtk::Widget& owner)
    {
        if (menu) {
            menu->unparent();
        }
        menu = std::make_unique<Gtk::PopoverMenu>(model);
        menu->set_has_arrow(false);
        menu->set_halign(Gtk::Align::START);
        menu->set_parent(*root);
        menu->signal_closed().connect([&owner]() { owner.grab_focus(); });
    }

    // A place in `widget` as one in the root box.
    Gdk::Rectangle InRoot(Gtk::Widget& widget, const Gdk::Rectangle& area) const
    {
        const graphene_point_t from = GRAPHENE_POINT_INIT(static_cast<float>(area.get_x()),
                                                          static_cast<float>(area.get_y()));
        graphene_point_t to = from;
        if (!gtk_widget_compute_point(widget.gobj(), GTK_WIDGET(root->gobj()), &from, &to)) {
            return area;
        }
        return {static_cast<int>(std::lround(to.x)), static_cast<int>(std::lround(to.y)), area.get_width(),
                area.get_height()};
    }

    void PopupAt(Gtk::PopoverMenu& menu, Gtk::Widget& widget, double x, double y)
    {
        menu.set_pointing_to(InRoot(widget, Gdk::Rectangle(static_cast<int>(x), static_cast<int>(y), 1, 1)));
        menu.popup();
    }

    /*************************************************************************
     * DocumentMenu
     *
     * The menu of the reader and of a PDF: Translate, Copy, Select All, for
     * a PDF Find, and the hover switch, at (x, y) in `owner`.
     *
     *************************************************************************/
    void DocumentMenu(FoundTranslation found, bool selection, Gtk::Widget& owner, double x, double y)
    {
        menuTranslation = std::move(found);
        const auto& translation = menuTranslation.translation;
        std::string label = "_Translate";
        if (!words) {
            label += " (no dictionary)";
        } else if (!translation.words.empty()) {
            auto shown = translation.chinese ? translation.query : menuTranslation.source;
            std::replace_if(shown.begin(), shown.end(), [](wchar_t c) { return c < L' '; }, L' ');
            if (shown.size() > 24) {
                shown = shown.substr(0, 23) + L"\u2026";
            }
            std::wstring escaped;
            for (const auto c : shown) {
                escaped += c == L'_' ? std::wstring(L"__") : std::wstring(1, c);
            }
            label += " \u201c" + core::FromWide(escaped) + "\u201d";
        }
        translateAction->set_enabled(!translation.words.empty());
        copyAction->set_enabled(selection);
        hoverAction->set_enabled(words && shownTab != nullptr);
        hoverAction->change_state(HoverTranslate());

        auto translate = Gio::Menu::create();
        translate->append(label, "reader.translate");
        auto edit = Gio::Menu::create();
        const auto withKey = [&edit](const char* text, const char* action, const char* key) {
            auto item = Gio::MenuItem::create(text, action);
            item->set_attribute_value("accel", Glib::Variant<Glib::ustring>::create(key));
            edit->append_item(item);
        };
        withKey("_Copy", "reader.copy", "<Control>c");
        withKey("Select _All", "reader.select-all", "<Control>a");
        if (PdfShown()) {
            withKey("_Find\u2026", "reader.find", "<Control>f");
        }
        auto hover = Gio::Menu::create();
        hover->append("Translate on _Hover", "reader.hover");
        auto model = Gio::Menu::create();
        model->append_section(translate);
        model->append_section(edit);
        model->append_section(hover);
        MakeMenu(readerMenu, model, owner);
        PopupAt(*readerMenu, owner, x, y);
    }

    // Right-click on the text, with `index` the character there.
    void ReaderMenu(long index, double x, double y)
    {
        HidePopup();
        reader->grab_focus();
        WaitDictionary();
        DocumentMenu(shownTab != nullptr ? TranslateIndex(index, false) : FoundTranslation{},
                     buffer->get_has_selection(), *reader, x, y);
    }

    void PdfMenu(const PdfView::TextSpot& spot, double x, double y)
    {
        HidePopup();
        if (!pdfView->CanSelect()) {
            return;
        }
        pdfView->Focus();
        WaitDictionary();
        DocumentMenu(TranslateSpot(spot, false), pdfView->HasSelection(), pdfView->Pages(), x, y);
    }

    // From the keyboard: at the selection, or in the corner without one in view.
    void PdfMenuAtSelection()
    {
        const auto spot = pdfView->SelectionSpot();
        const auto range = pdfView->SelectedRange(spot.page);
        const auto place = range ? pdfView->PlaceOf(spot.page, *range) : std::nullopt;
        PdfMenu(spot, place ? place->get_x() : 20, place ? place->get_y() + place->get_height() : 20);
    }

    // From the keyboard: at the selection, or the caret.
    void ReaderMenuAtCaret()
    {
        Gtk::TextIter start;
        Gtk::TextIter end;
        buffer->get_selection_bounds(start, end);
        const auto place = RangeRect(start.get_offset(), start.get_offset() + 1);
        ReaderMenu(start.get_offset(), place.get_x(), place.get_y() + place.get_height());
    }

    // ===== Translation =====

    /*************************************************************************
     * StartDictionary
     *
     * CC-CEDICT is read the first time it is needed, on a worker thread so
     * the reader never waits for it. Without the file in the assets folder
     * translation is simply not offered.
     *
     *************************************************************************/
    void StartDictionary()
    {
        if (dictionaryState != DictionaryState::Idle) {
            return;
        }
        const auto path = assets / "dictionary" / dictionary::FileName;
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error)) {
            dictionaryState = DictionaryState::Missing;
            return;
        }
        dictionaryState = DictionaryState::Loading;
        dictionaryLoader = std::thread([this, path]() {
            try {
                loaded = dictionary::Dictionary::Load(path);
            } catch (const std::exception& failure) {
                loadError = failure.what();
            }
            dictionaryLoaded.emit();
        });
    }

    void FinishDictionary()
    {
        if (!dictionaryLoader.joinable()) {
            return;
        }
        dictionaryLoader.join();
        if (loaded) {
            words = std::move(loaded);
            dictionaryState = DictionaryState::Ready;
        } else {
            dictionaryState = DictionaryState::Missing;
            SetStatus("The dictionary could not be read: " + loadError);
        }
    }

    // For the menu, which needs the answer now.
    void WaitDictionary()
    {
        StartDictionary();
        FinishDictionary();
    }

    void HidePopup()
    {
        translateTimer.disconnect();
        popupTimer.disconnect();
        popupPinned = false;
        if (popup) {
            popup->Hide();
        }
    }

    // Slices keep a picture's place as one character, so positions match.
    std::wstring ReaderRange(long start, long end) const
    {
        return core::ToWide(std::string(buffer->get_slice(At(start), At(end))));
    }

    // The character under (x, y) of the reader, -1 beside the text.
    long CharAt(double x, double y) const
    {
        int bufferX = 0;
        int bufferY = 0;
        reader->window_to_buffer_coords(Gtk::TextWindowType::WIDGET, static_cast<int>(x), static_cast<int>(y),
                                        bufferX, bufferY);
        Gtk::TextIter at;
        return reader->get_iter_at_location(at, bufferX, bufferY) ? at.get_offset() : -1;
    }

    // The box of characters [start, end) in the reader: their own on one
    // line, the width of the reader when they span lines.
    Gdk::Rectangle RangeRect(long start, long end) const
    {
        Gdk::Rectangle first;
        Gdk::Rectangle last;
        reader->get_iter_location(At(start), first);
        reader->get_iter_location(At(std::max(start, end - 1)), last);
        int x = 0;
        int y = 0;
        reader->buffer_to_window_coords(Gtk::TextWindowType::WIDGET, first.get_x(), first.get_y(), x, y);
        const int height = last.get_y() + last.get_height() - first.get_y();
        const bool oneLine = last.get_y() < first.get_y() + first.get_height();
        if (oneLine) {
            return {x, y, std::max(1, last.get_x() + last.get_width() - first.get_x()), height};
        }
        return {kReaderInsetX, y, std::max(1, reader->get_width() - 2 * kReaderInsetX), height};
    }

    FoundTranslation TranslateSelection(const std::wstring& text) const
    {
        FoundTranslation result;
        result.translation = dictionary::TranslateText(*words, text, 12);
        result.source = text;
        if (result.translation.words.empty()) {
            result.note = "Not found in the dictionary.";
        }
        return result;
    }

    /*************************************************************************
     * TranslateWord
     *
     * The word at `position` of `text`. A hover translates an English word
     * by itself, but Chinese only when it is selected: Chinese has no
     * spaces, so the word under the mouse is a guess, while a selection says
     * what is meant. Empty `words` for nothing; start and end count from
     * `text`.
     *
     *************************************************************************/
    FoundTranslation TranslateWord(const std::wstring& text, std::size_t position, bool hover) const
    {
        FoundTranslation result;
        if (position >= text.size()) {
            return result;
        }
        const auto target = dictionary::WordAt(text, position);
        if (target.length == 0 || (hover && target.chinese)) {
            return result;
        }
        result.translation = dictionary::TranslateAt(*words, text, position, hover ? 4 : 8);
        if (result.translation.words.empty()) {
            return result;
        }
        result.start = static_cast<long>(result.translation.start);
        result.end = result.start + static_cast<long>(result.translation.length);
        result.source = text.substr(result.translation.start, result.translation.length);
        if (!result.translation.chinese) {
            const auto word = core::FromWide(result.source);
            const auto query = core::FromWide(result.translation.query);
            if (core::FoldCase(word) != core::FoldCase(query)) {
                result.note = word + " \u2192 " + query;
            }
        }
        return result;
    }

    // The translation of the selection or the word at `index` of the reader.
    FoundTranslation TranslateIndex(long index, bool hover) const
    {
        FoundTranslation result;
        if (!words || index < 0) {
            return result;
        }
        Gtk::TextIter selectionStart;
        Gtk::TextIter selectionEnd;
        buffer->get_selection_bounds(selectionStart, selectionEnd);
        const long selected = selectionStart.get_offset();
        const long selectedEnd = selectionEnd.get_offset();
        if (index >= selected && index < selectedEnd) {
            if (static_cast<std::size_t>(selectedEnd - selected) > kMaxTranslated) {
                result.note = "The selection is too long to translate.";
            } else {
                result = TranslateSelection(ReaderRange(selected, selectedEnd));
            }
            result.start = selected;
            result.end = selectedEnd;
            return result;
        }
        constexpr long kAround = 64;
        const long from = std::max(0L, index - kAround);
        result = TranslateWord(ReaderRange(from, index + kAround), static_cast<std::size_t>(index - from), hover);
        result.start += from;
        result.end += from;
        return result;
    }

    // The same for a place in the PDF.
    FoundTranslation TranslateSpot(const PdfView::TextSpot& spot, bool hover) const
    {
        FoundTranslation result;
        if (!words || spot.page < 0 || !spot.text) {
            return result;
        }
        if (spot.selected) {
            const auto range = pdfView->SelectedRange(spot.page);
            const auto text = pdfView->SelectedText(kMaxTranslated);
            if (!range || (text && text->empty())) {
                return result;
            }
            if (!text) {
                result.note = "The selection is too long to translate.";
            } else {
                result = TranslateSelection(pdf::MakeReadable(*text).text);
                if (result.translation.words.empty()) {
                    auto hyphened = TranslateSelection(pdf::MakeReadable(*text, true).text);
                    if (!hyphened.translation.words.empty()) {
                        result = std::move(hyphened);
                    }
                }
            }
            result.start = static_cast<long>(range->start);
            result.end = static_cast<long>(range->end);
        } else {
            constexpr std::size_t kAround = 100;
            const auto from = spot.at > kAround ? spot.at - kAround : 0;
            const auto around = std::wstring_view(spot.text->text).substr(from, spot.at - from + kAround);
            // "trans-/lation" is one word, "well-/known" keeps its hyphen.
            for (const bool keepHyphens : {false, true}) {
                const auto readable = pdf::MakeReadable(around, keepHyphens);
                result = TranslateWord(readable.text, readable.Find(spot.at - from), hover);
                if (!result.translation.words.empty()) {
                    result.start = static_cast<long>(from + readable.starts[static_cast<std::size_t>(result.start)]);
                    result.end = static_cast<long>(from + readable.ends[static_cast<std::size_t>(result.end) - 1]);
                    break;
                }
            }
        }
        result.page = spot.page;
        return result;
    }

    Gtk::Widget& PopupOwner() const { return popupPage >= 0 ? pdfView->Pages() : *reader; }

    // Where the popup's text is now; none when a PDF's is out of view.
    std::optional<Gdk::Rectangle> PopupPlace() const
    {
        if (popupPage < 0) {
            return RangeRect(popupStart, popupEnd);
        }
        return pdfView->PlaceOf(popupPage,
                                {static_cast<std::size_t>(popupStart), static_cast<std::size_t>(popupEnd)});
    }

    void ShowTranslation(const FoundTranslation& found, bool pinned)
    {
        if (found.translation.words.empty() && found.note.empty()) {
            return;
        }
        HidePopup();
        popupPage = found.page;
        popupStart = found.start;
        popupEnd = std::max(found.end, found.start + 1);
        const auto place = PopupPlace();
        if (!place) {
            return;
        }
        popupPlace = *place;
        popupPinned = pinned;
        popupMisses = 0;
        popup->Show(found.translation, found.note, InRoot(PopupOwner(), popupPlace));
        if (!pinned || popupPage >= 0) {
            popupTimer = Glib::signal_timeout().connect([this]() { return WatchPopup(); }, 100);
        }
    }

    bool HoverTranslate() const { return shownTab != nullptr && shownTab->hoverTranslate; }

    void ToggleHover()
    {
        if (shownTab == nullptr) {
            return;
        }
        shownTab->hoverTranslate = !shownTab->hoverTranslate;
        hoverAction->change_state(shownTab->hoverTranslate);
        Save();
    }

    // The mouse moved over the text: a translation follows if it rests.
    void RestSoon(double x, double y, Gdk::ModifierType state)
    {
        if (x == mouseX && y == mouseY) {
            return;                          // repeated when the text under the mouse is laid out again
        }
        mouseInside = true;
        mouseX = x;
        mouseY = y;
        translateTimer.disconnect();
        const auto kButtons123 = Gdk::ModifierType::BUTTON1_MASK | Gdk::ModifierType::BUTTON2_MASK |
                                 Gdk::ModifierType::BUTTON3_MASK;
        if (!HoverTranslate() || (state & kButtons123) != Gdk::ModifierType{}) {
            return;
        }
        StartDictionary();
        if (dictionaryState != DictionaryState::Missing) {
            translateTimer = Glib::signal_timeout().connect([this]() { return Rested(); }, kHoverRest);
        }
    }

    // The mouse has rested on the text. Returns whether to ask again, which
    // it does while the dictionary or the page of the PDF is still being read.
    bool Rested()
    {
        if (dictionaryState == DictionaryState::Loading) {
            return true;
        }
        const bool ready = HoverTranslate() && words && mouseInside && window->is_active() &&
                           !(readerMenu && readerMenu->get_visible());
        if (!ready) {
            return false;
        }
        const auto shown = [this](int page, long index) {
            return popup->Visible() && page == popupPage && index >= popupStart && index < popupEnd;
        };
        if (PdfShown()) {
            const auto spot = pdfView->SpotAt(mouseX, mouseY);
            if (spot.page >= 0 && !shown(spot.page, static_cast<long>(spot.at))) {
                ShowTranslation(TranslateSpot(spot, true), false);
            }
            return spot.unread;
        }
        const long index = CharAt(mouseX, mouseY);
        if (index >= 0 && !shown(-1, index)) {
            ShowTranslation(TranslateIndex(index, true), false);
        }
        return false;
    }

    // A hover translation closes once the mouse has left its word for three
    // ticks, so crossing a gap between letters is fine. Over a PDF any
    // translation closes when its text moves: a search, a bookmark, the zoom
    // or a reload.
    bool WatchPopup()
    {
        if (!popup->Visible() || (popupPinned && popupPage < 0)) {
            return false;
        }
        const auto place = PopupPlace();
        if (!place || (popupPage >= 0 && !gdk_rectangle_equal(place->gobj(), popupPlace.gobj()))) {
            HidePopup();
            return false;
        }
        if (popupPinned) {
            return true;
        }
        constexpr int kSlack = 4;
        const auto& word = *place;
        const bool over = mouseInside && mouseX >= word.get_x() - kSlack &&
                          mouseX < word.get_x() + word.get_width() + kSlack && mouseY >= word.get_y() - kSlack &&
                          mouseY < word.get_y() + word.get_height() + kSlack;
        popupMisses = over ? 0 : popupMisses + 1;
        if (popupMisses >= 3) {
            HidePopup();
            return false;
        }
        return true;
    }

    // ===== Find =====

    void FocusDocument()
    {
        if (PdfShown()) {
            pdfView->Focus();
        } else {
            reader->grab_focus();
        }
    }

    bool SearchFocused() const
    {
        auto* focus = window->get_focus();
        return focus != nullptr && (focus == searchEntry.get() || focus->is_ancestor(*searchEntry));
    }

    void ShowFind()
    {
        findVisible = true;
        findBar->set_visible(true);
        searchEntry->grab_focus();
        searchEntry->select_region(0, -1);
    }

    void HideFind()
    {
        findVisible = false;
        findBar->set_visible(false);
        pdfView->CancelFind();
        FocusDocument();
    }

    /*************************************************************************
     * Find
     *
     * Searches from the current selection and wraps round once,
     * ignoring case as WinMR does. `restart` searches from the top, used
     * while the query is still being typed. A PDF is searched on its own
     * thread, from the place it is at, and says itself what it found.
     *
     *************************************************************************/
    void Find(bool backwards, bool restart = false)
    {
        HidePopup();
        const Glib::ustring query = searchEntry->get_text();
        if (PdfShown()) {
            pdfView->Find({core::ToWide(query.raw()), backwards,
                           restart ? PdfFind::From::Here : PdfFind::From::Next, {}});
            return;
        }
        if (query.empty()) {
            return;
        }
        Gtk::TextIter selectionStart;
        Gtk::TextIter selectionEnd;
        buffer->get_selection_bounds(selectionStart, selectionEnd);
        const auto flags = Gtk::TextSearchFlags::CASE_INSENSITIVE;
        Gtk::TextIter from = restart ? buffer->begin() : (backwards ? selectionStart : selectionEnd);
        Gtk::TextIter matchStart;
        Gtk::TextIter matchEnd;
        bool found = backwards ? from.backward_search(query, flags, matchStart, matchEnd)
                               : from.forward_search(query, flags, matchStart, matchEnd);
        if (!found && !restart) {
            from = backwards ? buffer->end() : buffer->begin();
            found = backwards ? from.backward_search(query, flags, matchStart, matchEnd)
                              : from.forward_search(query, flags, matchStart, matchEnd);
        }
        if (found) {
            buffer->select_range(matchStart, matchEnd);
            Reveal(matchStart.get_offset());
            SetStatus("Found: " + query);
        } else {
            SetStatus("No match: " + query);
        }
    }

    // ===== Links =====

    // The outermost link at `offset`; links are stored outer before inner.
    const core::Link* LinkAt(long offset) const
    {
        if (shownTab == nullptr) {
            return nullptr;
        }
        for (const auto& link : shownTab->document.links) {
            if (link.start <= offset && offset < link.end) {
                return &link;
            }
        }
        return nullptr;
    }

    const core::Link* LinkUnder(double x, double y) const
    {
        int bufferX = 0;
        int bufferY = 0;
        reader->window_to_buffer_coords(Gtk::TextWindowType::WIDGET, static_cast<int>(x), static_cast<int>(y),
                                        bufferX, bufferY);
        Gtk::TextIter at;
        const bool overText = reader->get_iter_at_location(at, bufferX, bufferY);
        return overText ? LinkAt(at.get_offset()) : nullptr;
    }

    // Links open on release, and only when no text was selected, so a drag
    // that starts on a link still selects.
    void Clicked(double x, double y)
    {
        if (buffer->get_has_selection()) {
            return;
        }
        const auto* link = LinkUnder(x, y);
        if (link == nullptr) {
            return;
        }
        // Copied: opening a file replaces the document that owns the link.
        const std::string target = link->target;
        OpenLink(target);
    }

    void Hover(double x, double y)
    {
        const auto* link = LinkUnder(x, y);
        // A book's own pictures lead nowhere.
        const bool overLink = link != nullptr && !link->target.starts_with(epub::PicturePrefix);
        if (overLink != pointing) {
            pointing = overLink;
            gtk_widget_set_cursor_from_name(GTK_WIDGET(reader->gobj()), overLink ? "pointer" : "text");
        }
    }

    /*************************************************************************
     * OpenLink
     *
     * A document can come from anywhere, so a link is never handed to the
     * desktop blindly. Only web and mail links go out to the browser.
     * Anything else must be a path relative to the document (or absolute):
     * Markdown, PDF and EPUB open in a tab, a picture opens in the default viewer, and
     * everything else, executables and other URL schemes included, is
     * ignored.
     *
     *************************************************************************/
    void OpenLink(const std::string& target)
    {
        const auto* tab = Current();
        if (tab == nullptr || tab != shownTab || target.empty()) {
            return;
        }
        if (target[0] == '#') {
            const auto slug = core::DecodeUrl(std::string_view(target).substr(1));
            if (JumpToAnchor(slug)) {
                return;
            }
            const auto& headings = tab->document.headings;
            for (std::size_t i = 0; i < headings.size(); ++i) {
                if (headings[i].slug == slug) {
                    JumpToHeading(i);
                    return;
                }
            }
            return;
        }
        const auto lower = LowerAscii(target);
        const bool web = StartsWith(lower, "https://") || StartsWith(lower, "http://") || StartsWith(lower, "mailto:");
        if (web) {
            LaunchUri(target);
            return;
        }
        const auto fragment = target.find('#');
        const auto file = core::DecodeUrl(std::string_view(target).substr(0, fragment));
        const auto colon = file.find(':');
        const auto slash = file.find('/');
        // A colon before the first slash means a URL scheme.
        if (file.empty() || (colon != std::string::npos && (slash == std::string::npos || colon < slash))) {
            return;
        }
        const auto path = (tab->path.parent_path() / file).lexically_normal();
        const auto extension = LowerAscii(path.extension().string());
        static const std::set<std::string> kDocuments = {".md", ".markdown", ".mdown", ".txt", ".pdf", ".epub"};
        if (kDocuments.count(extension) != 0) {
            CaptureScroll();
            AddPath(path);
            // Refused at the tab limit: the fragment belongs to the other
            // file, so it must not jump within this one.
            const bool opened = refused.empty();
            LoadCurrent();
            Save();
            WarnRefused();
            if (opened && fragment != std::string::npos) {
                OpenLink(target.substr(fragment));
            }
        } else if (IsPicture(path)) {
            LaunchUri(Glib::filename_to_uri(path.string()));
        }
    }

    // Follows a link within a book ("#epub-N") to where its target is shown.
    bool JumpToAnchor(const std::string& slug)
    {
        if (shownTab == nullptr || !shownTab->book || !slug.starts_with(epub::LinkPrefix)) {
            return false;
        }
        const auto& anchors = shownTab->book->anchors;
        std::size_t index = 0;
        const char* last = slug.data() + slug.size();
        const auto [end, error] = std::from_chars(slug.data() + epub::LinkPrefix.size(), last, index);
        if (error != std::errc() || end != last || index >= anchors.size() || anchors[index] == std::string::npos) {
            return false;
        }
        const long position = core::ReaderPosition(shownTab->document, anchors[index]);
        reader->grab_focus();
        buffer->place_cursor(At(position));
        Reveal(position);
        return true;
    }

    void LaunchUri(const std::string& uri)
    {
        try {
            Gio::AppInfo::launch_default_for_uri(uri);
        } catch (const Glib::Error& error) {
            SetStatus("Cannot open " + uri + ": " + error.what());
        }
    }

    // ===== Printing =====

    // One line of the document text, laid out on its own for paper, with
    // what is drawn around it.
    struct PrintBlock {
        struct Image {
            int index = 0;                    // byte of its U+FFFC in the layout's text
            PictureSource source;
            double width = 0;
            double height = 0;
        };
        Glib::RefPtr<Pango::Layout> layout;
        double x = 0;                         // from the left margin
        double above = 0;
        double below = 0;
        bool code = false;                    // drawn on the code fill
        unsigned quote = 0;                   // quote bars at the left
        std::vector<double> edges;            // a table row: column edges from `x`
        std::vector<Image> images;
    };

    // One laid-out line of a block, placed on a page.
    struct PrintLine {
        std::size_t block = 0;
        int line = 0;
        int page = 0;
        double top = 0;
        double height = 0;
        double baseline = 0;                  // from `top`
        double x = 0;                         // the line's offset in its layout
        double padTop = 0;                    // spacing above and below drawn with the block's fill
        double padBottom = 0;
    };

    struct PrintJob {
        std::string name;
        core::Document document;
        std::filesystem::path folder;
        std::vector<std::string> faces;       // the book's fonts
        std::shared_ptr<BookPictures> pictures;
        std::vector<PrintBlock> blocks;
        std::vector<PrintLine> lines;
        int pages = 1;
    };

    /*************************************************************************
     * Print
     *
     * Prints the current document through the GTK print dialog, which can
     * also save a PDF. As in WinMR the paper always gets Ayu Light at
     * normal size, whatever the screen shows, with the file name and page
     * number at the foot of each page. With `exportTo` set the PDF is
     * written there without a dialog, which the smoke test uses.
     *
     *************************************************************************/
    bool Print(const std::filesystem::path& exportTo = {})
    {
        auto* tab = Current();
        if (tab == nullptr || !tab->loaded || tab->pdf) {
            return false;
        }
        HidePopup();
        auto job = std::make_shared<PrintJob>();
        job->name = DisplayBaseName(tab->path);
        job->document = tab->document;
        job->folder = tab->path.parent_path();
        job->pictures = tab->pictures;
        if (tab->book) {
            job->faces = tab->book->fonts.faces;
        }
        auto operation = Gtk::PrintOperation::create();
        operation->set_job_name(job->name);
        operation->set_unit(Gtk::Unit::POINTS);
        operation->set_embed_page_setup(true);
        auto setup = Gtk::PageSetup::create();
        setup->set_top_margin(54, Gtk::Unit::POINTS);
        setup->set_bottom_margin(36, Gtk::Unit::POINTS);
        setup->set_left_margin(54, Gtk::Unit::POINTS);
        setup->set_right_margin(54, Gtk::Unit::POINTS);
        operation->set_default_page_setup(setup);
        auto* raw = operation.get();
        operation->signal_begin_print().connect([this, job, raw](const Glib::RefPtr<Gtk::PrintContext>& context) {
            LayoutPrint(*job, context);
            raw->set_n_pages(job->pages);
        });
        operation->signal_draw_page().connect([this, job](const Glib::RefPtr<Gtk::PrintContext>& context, int page) {
            DrawPrintPage(*job, context, page);
        });
        try {
            Gtk::PrintOperation::Result result;
            if (exportTo.empty()) {
                result = operation->run(Gtk::PrintOperation::Action::PRINT_DIALOG, *window);
            } else {
                operation->set_export_filename(exportTo.string());
                result = operation->run(Gtk::PrintOperation::Action::EXPORT, *window);
            }
            if (result == Gtk::PrintOperation::Result::ERROR) {
                SetStatus("Printing failed.");
                return false;
            }
            if (result == Gtk::PrintOperation::Result::APPLY) {
                SetStatus("Printed " + job->name + ", " + std::to_string(job->pages) +
                          (job->pages == 1 ? " page" : " pages"));
                return true;
            }
        } catch (const Glib::Error& error) {
            SetStatus(std::string("Printing failed: ") + error.what());
        }
        return false;
    }

    static Pango::Attribute PrintColor(core::Ink ink, bool background = false)
    {
        const auto color = core::Colors(core::Theme::AyuLight)[static_cast<std::size_t>(ink)];
        const auto red = static_cast<guint16>(color.red * 257);
        const auto green = static_cast<guint16>(color.green * 257);
        const auto blue = static_cast<guint16>(color.blue * 257);
        return background ? Pango::Attribute::create_attr_background(red, green, blue)
                          : Pango::Attribute::create_attr_foreground(red, green, blue);
    }

    static void SetSource(const Cairo::RefPtr<Cairo::Context>& cairo, core::Ink ink)
    {
        const auto color = core::Colors(core::Theme::AyuLight)[static_cast<std::size_t>(ink)];
        cairo->set_source_rgb(color.red / 255.0, color.green / 255.0, color.blue / 255.0);
    }

    /*************************************************************************
     * LayoutPrint
     *
     * Lays the document out for the paper in points: each line of the text
     * is a Pango layout styled from the document's spans, sized as on screen
     * at 100 % (a screen pixel is 3/4 point), then its lines are placed on
     * pages. Pictures keep their room through shape attributes and are drawn
     * over it.
     *
     *************************************************************************/
    void LayoutPrint(PrintJob& job, const Glib::RefPtr<Gtk::PrintContext>& context)
    {
        constexpr double kPixel = 0.75;
        constexpr double kFooterRoom = 20;
        static constexpr core::Ink kHeadingInk[] = {core::Ink::Heading1, core::Ink::Link,     core::Ink::Heading3,
                                                    core::Ink::Heading4, core::Ink::Heading5, core::Ink::Heading6};
        const double pageWidth = context->get_width();
        const double pageHeight = std::max(72.0, context->get_height() - kFooterRoom);
        const auto& document = job.document;
        const auto& text = document.text;
        job.blocks.clear();
        job.lines.clear();

        // Lines of the text, in characters and bytes.
        std::vector<long> starts{0};
        std::vector<std::size_t> byteStarts{0};
        long chars = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto byte = static_cast<unsigned char>(text[i]);
            if ((byte & 0xC0) != 0x80) {
                ++chars;
            }
            if (byte == '\n') {
                starts.push_back(chars);
                byteStarts.push_back(i + 1);
            }
        }
        const std::size_t count = starts.size();
        starts.push_back(chars + 1);
        byteStarts.push_back(text.size() + 1);
        const auto lineOf = [&starts](long offset) {
            return static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), offset) - starts.begin() - 1);
        };

        struct LineStyle {
            const core::Span* block = nullptr;
            int table = -1;
            bool header = false;
            bool first = false;
            bool last = false;
            bool afterTable = false;
        };
        std::vector<LineStyle> styles(count);
        for (const auto& span : document.spans) {
            const bool block = span.kind == core::SpanKind::Paragraph || span.kind == core::SpanKind::Heading ||
                               span.kind == core::SpanKind::CodeBlock || span.kind == core::SpanKind::Rule;
            if (!block) {
                continue;
            }
            const auto first = lineOf(span.start);
            const auto last = std::min(lineOf(span.end), count - 1);
            for (auto l = first; l <= last && l < count; ++l) {
                styles[l].block = &span;
            }
            if (first < count) {
                styles[first].first = true;
            }
            if (last < count) {
                styles[last].last = true;
            }
        }
        for (std::size_t t = 0; t < document.tables.size(); ++t) {
            const auto& table = document.tables[t];
            for (const auto& row : table.rows) {
                const auto l = lineOf(row.start);
                if (l < count) {
                    styles[l].table = static_cast<int>(t);
                    styles[l].header = row.header;
                }
            }
            const auto after = lineOf(table.end);
            if (table.end < document.length && after < count) {
                styles[after].afterTable = true;
            }
        }

        std::vector<std::vector<std::size_t>> tableRows(document.tables.size());
        for (std::size_t l = 0; l < count; ++l) {
            const auto& style = styles[l];
            const long lineStart = starts[l];
            const long lineEnd = starts[l + 1] - 1;
            const std::string line = text.substr(byteStarts[l], byteStarts[l + 1] - 1 - byteStarts[l]);
            const auto byteAt = [&line, lineStart, lineEnd](long offset) {
                const long at = std::clamp(offset, lineStart, lineEnd) - lineStart;
                return static_cast<unsigned>(g_utf8_offset_to_pointer(line.c_str(), at) - line.c_str());
            };

            PrintBlock block;
            block.layout = context->create_pango_layout();
            block.layout->set_text(line);
            Pango::FontDescription font("Sans");
            font.set_size(12 * PANGO_SCALE);
            core::Ink ink = core::Ink::Body;
            unsigned listDepth = 0;
            unsigned quoteDepth = 0;
            bool marker = false;
            const auto* span = style.block;
            if (style.table >= 0) {
                const auto& table = document.tables[static_cast<std::size_t>(style.table)];
                listDepth = table.listDepth;
                quoteDepth = table.quoteDepth;
                font.set_size(11 * PANGO_SCALE);
                if (style.header) {
                    font.set_weight(Pango::Weight::BOLD);
                    ink = core::Ink::Strong;
                }
                block.above = 5 * kPixel;
                block.below = 5 * kPixel;
                tableRows[static_cast<std::size_t>(style.table)].push_back(job.blocks.size());
            } else if (span != nullptr) {
                listDepth = span->listDepth;
                quoteDepth = span->quoteDepth;
                marker = span->marker;
                switch (span->kind) {
                case core::SpanKind::Heading: {
                    const auto level = std::clamp(span->level, 1U, 6U) - 1;
                    font.set_weight(Pango::Weight::BOLD);
                    font.set_size(static_cast<int>(kHeadingPoints[level] * PANGO_SCALE));
                    ink = kHeadingInk[level];
                    block.above = 17 * kPixel;
                    block.below = 11 * kPixel;
                    break;
                }
                case core::SpanKind::CodeBlock:
                    font.set_family("Monospace");
                    font.set_size(11 * PANGO_SCALE);
                    ink = core::Ink::CodeText;
                    block.code = true;
                    block.above = style.first ? 7 * kPixel : 0;
                    block.below = style.last ? 11 * kPixel : 0;
                    break;
                case core::SpanKind::Rule:
                    ink = core::Ink::Rule;
                    block.below = 10 * kPixel;
                    break;
                default:
                    block.below = style.last ? 10 * kPixel : 0;
                    break;
                }
            }
            if (style.afterTable) {
                block.above = std::max(block.above, 10 * kPixel);
            }
            if (quoteDepth > 0 && !block.code && ink == core::Ink::Body) {
                ink = core::Ink::Quote;
            }
            block.quote = quoteDepth;
            block.layout->set_font_description(font);

            const double base = (listDepth * 21.0 + quoteDepth * 19.0 + (block.code ? 12.0 : 0.0)) * kPixel;
            const double hang = 26 * kPixel;
            if (style.table >= 0) {
                block.x = base;
            } else if (marker) {
                block.x = std::max(base, hang) - hang;
                block.layout->set_indent(static_cast<int>(-hang * PANGO_SCALE));
                Pango::TabArray tabs(1, false);
                tabs.set_tab(0, Pango::TabAlign::LEFT, static_cast<int>(hang * PANGO_SCALE));
                block.layout->set_tabs(tabs);
            } else {
                block.x = base;
            }
            const double room = std::max(36.0, pageWidth - block.x - (block.code ? 12 * kPixel : 0));
            if (style.table < 0) {
                block.layout->set_width(static_cast<int>(room * PANGO_SCALE));
                block.layout->set_wrap(Pango::WrapMode::WORD_CHAR);
                if (!block.code) {
                    block.layout->set_spacing(static_cast<int>(3 * kPixel * PANGO_SCALE));
                }
            }

            Pango::AttrList attributes;
            const auto add = [&attributes](Pango::Attribute attribute, unsigned first, unsigned last) {
                attribute.set_start_index(first);
                attribute.set_end_index(last);
                attributes.insert(attribute);
            };
            add(PrintColor(ink), 0, static_cast<unsigned>(line.size()));
            for (auto it = document.spans.rbegin(); it != document.spans.rend(); ++it) {
                const auto& inline_ = *it;
                if (inline_.end <= lineStart || inline_.start >= lineEnd) {
                    continue;
                }
                const unsigned first = byteAt(inline_.start);
                const unsigned last = byteAt(inline_.end);
                switch (inline_.kind) {
                case core::SpanKind::Strong:
                    add(Pango::Attribute::create_attr_weight(Pango::Weight::BOLD), first, last);
                    add(PrintColor(core::Ink::Strong), first, last);
                    break;
                case core::SpanKind::Emphasis:
                    add(Pango::Attribute::create_attr_style(Pango::Style::ITALIC), first, last);
                    add(PrintColor(core::Ink::Emphasis), first, last);
                    break;
                case core::SpanKind::Strike:
                    add(Pango::Attribute::create_attr_strikethrough(true), first, last);
                    break;
                case core::SpanKind::Code:
                    add(Pango::Attribute::create_attr_family("Monospace"), first, last);
                    add(Pango::Attribute::create_attr_size(11 * PANGO_SCALE), first, last);
                    add(PrintColor(core::Ink::CodeText), first, last);
                    add(PrintColor(core::Ink::CodeFill, true), first, last);
                    break;
                case core::SpanKind::Link:
                    add(Pango::Attribute::create_attr_underline(Pango::Underline::SINGLE), first, last);
                    add(PrintColor(core::Ink::Link), first, last);
                    break;
                case core::SpanKind::Syntax:
                    add(PrintColor(inline_.ink), first, last);
                    break;
                case core::SpanKind::Font:
                    if (inline_.face > 0 && inline_.face <= job.faces.size()) {
                        add(Pango::Attribute::create_attr_family(job.faces[inline_.face - 1]), first, last);
                    }
                    break;
                default:
                    break;
                }
            }
            for (const auto& picture : document.pictures) {
                if (picture.position < lineStart || picture.position >= lineEnd) {
                    continue;
                }
                PrintBlock::Image image;
                image.index = static_cast<int>(byteAt(picture.position));
                image.source = FindPicture(job.folder, job.pictures, picture.target);
                if (image.source.width > 0) {
                    double fit = pageWidth - block.x;
                    if (picture.columns > 0) {
                        fit = fit / picture.columns - 12;
                    }
                    std::tie(image.width, image.height) = PicturePoints(picture, image.source);
                    const double scale = std::min({1.0, std::max(12.0, fit) / image.width,
                                                   pageHeight * 0.9 / image.height});
                    image.width *= scale;
                    image.height *= scale;
                }
                const Pango::Rectangle shape(0, static_cast<int>(-image.height * PANGO_SCALE),
                                             static_cast<int>(image.width * PANGO_SCALE),
                                             static_cast<int>(image.height * PANGO_SCALE));
                add(Pango::Attribute::create_attr_shape(shape, shape), static_cast<unsigned>(image.index),
                    static_cast<unsigned>(image.index) + 3);
                block.images.push_back(std::move(image));
            }
            block.layout->set_attributes(attributes);
            job.blocks.push_back(std::move(block));
        }

        // Table columns as wide as their widest cell, measured in the row's
        // own layout with far apart tab stops, then squeezed to the paper.
        for (std::size_t t = 0; t < document.tables.size(); ++t) {
            const auto& table = document.tables[t];
            const auto& rows = tableRows[t];
            if (rows.empty() || table.columns == 0 || rows.size() != table.rows.size()) {
                continue;
            }
            const double pad = 6;
            const double far = 2000;
            std::vector<double> widths(table.columns, 2 * pad);
            for (std::size_t r = 0; r < rows.size(); ++r) {
                auto& block = job.blocks[rows[r]];
                Pango::TabArray wide(static_cast<int>(table.columns), false);
                for (unsigned c = 0; c < table.columns; ++c) {
                    wide.set_tab(static_cast<int>(c), Pango::TabAlign::LEFT, static_cast<int>(c * far * PANGO_SCALE));
                }
                block.layout->set_tabs(wide);
                const auto& row = table.rows[r];
                const long rowStart = row.start;
                const auto& line = block.layout->get_text();
                const auto byteAt = [&line, rowStart](long offset) {
                    return static_cast<int>(g_utf8_offset_to_pointer(line.c_str(), offset - rowStart) - line.c_str());
                };
                for (std::size_t c = 0; c < row.cells.size() && c < widths.size(); ++c) {
                    const auto left = block.layout->index_to_pos(byteAt(row.cells[c].start));
                    const auto right = block.layout->index_to_pos(byteAt(row.cells[c].end));
                    const double width = (right.get_x() - left.get_x()) / static_cast<double>(PANGO_SCALE);
                    widths[c] = std::max(widths[c], width + 2 * pad);
                }
            }
            const double room = std::max(72.0, pageWidth - job.blocks[rows.front()].x);
            double total = 0;
            for (const double width : widths) {
                total += width;
            }
            if (total > room) {
                for (auto& width : widths) {
                    width *= room / total;
                }
            }
            std::vector<double> edges{0};
            for (const double width : widths) {
                edges.push_back(edges.back() + width);
            }
            Pango::TabArray stops(static_cast<int>(table.columns), false);
            for (unsigned c = 0; c < table.columns; ++c) {
                const auto align = c < table.align.size() ? table.align[c] : core::Align::Default;
                double at = edges[c] + pad;
                auto kind = Pango::TabAlign::LEFT;
                if (align == core::Align::Center) {
                    at = (edges[c] + edges[c + 1]) / 2;
                    kind = Pango::TabAlign::CENTER;
                } else if (align == core::Align::Right) {
                    at = edges[c + 1] - pad;
                    kind = Pango::TabAlign::RIGHT;
                }
                stops.set_tab(static_cast<int>(c), kind, static_cast<int>(at * PANGO_SCALE));
            }
            for (const auto index : rows) {
                job.blocks[index].layout->set_tabs(stops);
                job.blocks[index].edges = edges;
            }
        }

        // Pages: whole lines, spacing dropped at the top of a page.
        double y = 0;
        int page = 0;
        for (std::size_t b = 0; b < job.blocks.size(); ++b) {
            const auto& block = job.blocks[b];
            auto iter = block.layout->get_iter();
            int index = 0;
            const int lineCount = block.layout->get_line_count();
            do {
                Pango::Rectangle ink;
                Pango::Rectangle logical;
                iter.get_line_extents(ink, logical);
                PrintLine placed;
                placed.block = b;
                placed.line = index;
                placed.height = logical.get_height() / static_cast<double>(PANGO_SCALE);
                placed.baseline = (iter.get_baseline() - logical.get_y()) / static_cast<double>(PANGO_SCALE);
                placed.x = logical.get_x() / static_cast<double>(PANGO_SCALE);
                double space = index == 0 ? block.above : 0;
                if (y > 0 && y + space + placed.height > pageHeight) {
                    ++page;
                    y = 0;
                    space = 0;
                }
                y += space;
                placed.page = page;
                placed.top = y;
                placed.padTop = space;
                placed.padBottom = index == lineCount - 1 ? block.below : 0;
                job.lines.push_back(placed);
                y += placed.height;
                ++index;
            } while (iter.next_line());
            y += block.below;
        }
        job.pages = page + 1;
    }

    void DrawPrintPage(const PrintJob& job, const Glib::RefPtr<Gtk::PrintContext>& context, int page)
    {
        constexpr double kPixel = 0.75;
        auto cairo = context->get_cairo_context();
        const double pageWidth = context->get_width();
        for (const auto& placed : job.lines) {
            if (placed.page != page) {
                continue;
            }
            const auto& block = job.blocks[placed.block];
            const double top = placed.top;
            if (block.code) {
                SetSource(cairo, core::Ink::CodeFill);
                const double left = block.x - 8 * kPixel;
                cairo->rectangle(left, top - placed.padTop, pageWidth - left,
                                 placed.height + placed.padTop + placed.padBottom);
                cairo->fill();
            }
            if (block.quote > 0) {
                SetSource(cairo, core::Ink::Rule);
                for (unsigned level = 1; level <= block.quote; ++level) {
                    cairo->rectangle((level * 19.0 - 13.0) * kPixel, top - placed.padTop, 3 * kPixel,
                                     placed.height + placed.padTop + placed.padBottom);
                }
                cairo->fill();
            }
            if (!block.edges.empty()) {
                SetSource(cairo, core::Ink::Rule);
                cairo->set_line_width(0.6);
                const double rowTop = top - placed.padTop;
                const double rowBottom = top + placed.height + placed.padBottom;
                cairo->rectangle(block.x, rowTop, block.edges.back(), rowBottom - rowTop);
                for (std::size_t e = 1; e + 1 < block.edges.size(); ++e) {
                    cairo->move_to(block.x + block.edges[e], rowTop);
                    cairo->line_to(block.x + block.edges[e], rowBottom);
                }
                cairo->stroke();
            }
            auto line = block.layout->get_line(placed.line);
            if (!line) {
                continue;
            }
            SetSource(cairo, core::Ink::Body);
            cairo->move_to(block.x + placed.x, top + placed.baseline);
            line->show_in_cairo_context(cairo);
            for (const auto& image : block.images) {
                const bool here = image.index >= line->get_start_index() &&
                                  image.index < line->get_start_index() + line->get_length();
                const auto pixbuf = here && image.width > 0 && image.height > 0 ? image.source.pixbuf()
                                                                               : Glib::RefPtr<Gdk::Pixbuf>();
                if (!pixbuf) {
                    continue;
                }
                const auto at = block.layout->index_to_pos(image.index);
                cairo->save();
                cairo->translate(block.x + at.get_x() / static_cast<double>(PANGO_SCALE),
                                 top + placed.baseline - image.height);
                cairo->scale(image.width / pixbuf->get_width(), image.height / pixbuf->get_height());
                Gdk::Cairo::set_source_pixbuf(cairo, pixbuf, 0, 0);
                cairo->paint();
                cairo->restore();
            }
        }

        auto footer = context->create_pango_layout();
        Pango::FontDescription font("Sans");
        font.set_size(9 * PANGO_SCALE);
        footer->set_font_description(font);
        footer->set_text(job.name + "  \u2014  page " + std::to_string(page + 1));
        footer->set_width(static_cast<int>(pageWidth * PANGO_SCALE));
        footer->set_alignment(Pango::Alignment::CENTER);
        int width = 0;
        int height = 0;
        footer->get_pixel_size(width, height);
        cairo->set_source_rgb(110 / 255.0, 110 / 255.0, 110 / 255.0);
        cairo->move_to(0, context->get_height() - height);
        footer->show_in_cairo_context(cairo);
    }

    // ===== Commands =====

    void Run(Command command)
    {
        if (!Available(command)) {
            return;
        }
        switch (command) {
        case Command::Open:
            OpenDialog();
            break;
        case Command::Find:
            ShowFind();
            break;
        case Command::Edit:
            ExternalEdit();
            break;
        case Command::Reload:
            CaptureScroll();
            LoadCurrent(true);
            break;
        case Command::Print:
            Print();
            break;
        case Command::Contents:
            ToggleContents();
            break;
        case Command::Theme:
            ToggleTheme();
            break;
        case Command::Help:
            ShowHelpTopics();
            break;
        case Command::About:
            ShowAbout();
            break;
        }
    }

    void ToggleContents()
    {
        tocVisible = !tocVisible;
        SyncCommands();
        Save();
    }

    void OpenDialog()
    {
        fileDialog = Gtk::FileDialog::create();
        fileDialog->set_title("Open files");
        auto markdown = Gtk::FileFilter::create();
        markdown->set_name("Markdown, PDF and EPUB files");
        for (const char* suffix : {"md", "markdown", "mdown", "txt", "pdf", "epub"}) {
            markdown->add_suffix(suffix);
        }
        auto all = Gtk::FileFilter::create();
        all->set_name("All files");
        all->add_pattern("*");
        auto filters = Gio::ListStore<Gtk::FileFilter>::create();
        filters->append(markdown);
        filters->append(all);
        fileDialog->set_filters(filters);
        fileDialog->set_default_filter(markdown);
        if (shownTab != nullptr) {
            fileDialog->set_initial_folder(Gio::File::create_for_path(shownTab->path.parent_path().string()));
        }
        fileDialog->open_multiple(*window, [this](const Glib::RefPtr<Gio::AsyncResult>& result) {
            std::vector<std::filesystem::path> paths;
            try {
                for (const auto& file : fileDialog->open_multiple_finish(result)) {
                    paths.emplace_back(file->get_path());
                }
            } catch (const Glib::Error&) {
                // Cancelled, or the portal failed; nothing to open.
                return;
            }
            openIncoming(paths);
        });
    }

    /*************************************************************************
     * ReadingPlace
     *
     * Where the user is reading, as a line and column in the file: the
     * caret (a click or a find result) when it is on screen, otherwise the
     * first character shown. A blank line there is the gap before the next
     * block, which is what the user is about to read.
     *
     *************************************************************************/
    core::SourcePlace ReadingPlace(const Tab& tab) const
    {
        Gdk::Rectangle visible;
        reader->get_visible_rect(visible);
        Gtk::TextIter top;
        Gtk::TextIter bottom;
        reader->get_iter_at_location(top, visible.get_x(), visible.get_y());
        reader->get_iter_at_location(bottom, visible.get_x() + visible.get_width(), visible.get_y() + visible.get_height());
        auto at = buffer->get_insert()->get_iter();
        if (at.get_offset() < top.get_offset() || at.get_offset() > bottom.get_offset()) {
            at = top;
        }
        for (int skipped = 0; !at.is_end() && g_unichar_isspace(at.get_char()) && skipped < 200; ++skipped) {
            at.forward_char();
        }
        return core::LocateSource(tab.source, core::SourceOffset(tab.document, tab.source, at.get_offset()));
    }

    // Editors whose command line takes the line to open at.
    enum class EditorKind { Other, GnomeTextEditor, Gedit, Kate, VsCode, Sublime, Geany };

    static EditorKind KindOfEditor(std::string name)
    {
        name = Glib::ustring(name).lowercase();
        const auto slash = name.rfind('/');
        if (slash != std::string::npos) {
            name.erase(0, slash + 1);
        }
        if (name.rfind("--command=", 0) == 0) {
            name.erase(0, 10);
        }
        if (name.size() > 8 && name.compare(name.size() - 8, 8, ".desktop") == 0) {
            name.erase(name.size() - 8);
        }
        if (name == "org.gnome.texteditor" || name == "gnome-text-editor" ||
            name == "gnome-text-editor_gnome-text-editor") {
            return EditorKind::GnomeTextEditor;
        }
        if (name == "org.gnome.gedit" || name == "gedit" || name == "xed" || name == "org.x.editor" || name == "pluma") {
            return EditorKind::Gedit;
        }
        if (name == "org.kde.kate" || name == "kate" || name == "org.kde.kwrite" || name == "kwrite") {
            return EditorKind::Kate;
        }
        if (name == "code" || name == "code-insiders" || name == "codium" || name == "code_code" ||
            name == "com.visualstudio.code" || name == "com.vscodium.codium") {
            return EditorKind::VsCode;
        }
        if (name == "sublime_text" || name == "subl" || name == "sublime-text" || name == "com.sublimetext.three") {
            return EditorKind::Sublime;
        }
        if (name == "geany" || name == "org.geany.geany") {
            return EditorKind::Geany;
        }
        return EditorKind::Other;
    }

    /*************************************************************************
     * EditorCommand
     *
     * The editor's own command line from its desktop entry, with the file
     * and the place to open it at in the editor's syntax. Empty when the
     * editor has no such option or the command line cannot be read, and
     * the file is then simply opened.
     *
     *************************************************************************/
    static std::vector<std::string> EditorCommand(const Glib::RefPtr<Gio::AppInfo>& info,
                                                  const std::filesystem::path& file, const core::SourcePlace& place)
    {
        std::vector<std::string> command;
        try {
            command = Glib::shell_parse_argv(info->get_commandline());
        } catch (const Glib::Error&) {
            return {};
        }
        auto kind = KindOfEditor(info->get_id());
        for (std::size_t i = 0; kind == EditorKind::Other && i < command.size(); ++i) {
            kind = KindOfEditor(command[i]);
        }
        const bool forwarding = std::find(command.begin(), command.end(), "@@") != command.end() ||
                                std::find(command.begin(), command.end(), "@@u") != command.end();
        const auto line = std::to_string(place.line);
        const auto column = std::to_string(place.column);
        const auto path = file.string();
        std::vector<std::string> before;
        std::vector<std::string> files{path};
        std::vector<std::string> after;
        switch (kind) {
        case EditorKind::GnomeTextEditor:   // FILE +LINE:COLUMN, in that order
        case EditorKind::Gedit:
            after = {"+" + line + ":" + column};
            break;
        case EditorKind::Kate:
            before = {"--line", line, "--column", column};
            break;
        case EditorKind::Geany:
            before = {"--line=" + line};
            break;
        case EditorKind::VsCode:
        case EditorKind::Sublime:
            // FILE:LINE:COLUMN is no file Flatpak's document portal could
            // forward.
            if (forwarding) {
                return {};
            }
            if (kind == EditorKind::VsCode) {
                before = {"--goto"};
            }
            files = {path + ":" + line + ":" + column};
            break;
        case EditorKind::Other:
            return {};
        }
        // Field codes: %f %F %u %U take the file, the others are dropped.
        // Flatpak's "@@ %F @@" (or "@@u %U @@") marks files to forward into the sandbox;
        // options go before it and the +LINE after it.
        std::vector<std::string> result;
        bool placed = false;
        for (std::size_t i = 0; i < command.size(); ++i) {
            const auto& token = command[i];
            if (token == "%f" || token == "%F" || token == "%u" || token == "%U") {
                if (placed) {
                    continue;
                }
                placed = true;
                auto insertAt = result.end();
                if (!result.empty() && (result.back() == "@@" || result.back() == "@@u")) {
                    insertAt = std::prev(result.end());
                }
                result.insert(insertAt, before.begin(), before.end());
                result.insert(result.end(), files.begin(), files.end());
                if (i + 1 < command.size() && command[i + 1] == "@@") {
                    result.push_back(command[++i]);
                }
                result.insert(result.end(), after.begin(), after.end());
                continue;
            }
            if (token.size() == 2 && token[0] == '%') {
                continue;
            }
            std::string plain;
            for (std::size_t c = 0; c < token.size(); ++c) {
                plain += token[c];
                if (token[c] == '%' && c + 1 < token.size() && token[c + 1] == '%') {
                    ++c;
                }
            }
            result.push_back(plain);
        }
        if (!placed) {
            result.insert(result.end(), before.begin(), before.end());
            result.insert(result.end(), files.begin(), files.end());
            result.insert(result.end(), after.begin(), after.end());
        }
        return result;
    }

    /*************************************************************************
     * ExternalEdit
     *
     * Opens the file in the desktop's editor for Markdown. When xmr is
     * itself the Markdown default, the plain text editor is used instead,
     * as WinMR falls back to Notepad. Editors that take a line on their
     * command line open at the place being read.
     *
     *************************************************************************/
    void ExternalEdit()
    {
        const auto* tab = Current();
        if (tab == nullptr) {
            return;
        }
        auto info = Gio::AppInfo::get_default_for_type("text/markdown", false);
        const bool isSelf = info && info->get_id() == std::string(kAppId) + ".desktop";
        if (!info || isSelf) {
            info = Gio::AppInfo::get_default_for_type("text/plain", false);
        }
        if (!info) {
            SetStatus("No editor is set up for Markdown or text files.");
            return;
        }
        auto context = reader->get_display()->get_app_launch_context();
        if (tab == shownTab && tab->loaded) {
            const auto command = EditorCommand(info, tab->path, ReadingPlace(*tab));
            if (!command.empty()) {
                // As a desktop entry Exec line, where '%' starts a field code.
                std::string line;
                for (const auto& argument : command) {
                    std::string quoted;
                    for (const char ch : Glib::shell_quote(argument)) {
                        quoted += ch;
                        if (ch == '%') {
                            quoted += '%';
                        }
                    }
                    line += (line.empty() ? "" : " ") + quoted;
                }
                try {
                    const auto placed = Gio::AppInfo::create_from_commandline(
                        line, info->get_name(), Gio::AppInfo::CreateFlags::SUPPORTS_STARTUP_NOTIFICATION);
                    if (placed && placed->launch(std::vector<Glib::RefPtr<Gio::File>>{}, context)) {
                        return;
                    }
                } catch (const Glib::Error&) {
                    // Opened without a place below.
                }
            }
        }
        try {
            const bool launched = info->launch(Gio::File::create_for_path(tab->path.string()), context);
            if (!launched) {
                SetStatus("Cannot start " + info->get_name());
            }
        } catch (const Glib::Error& error) {
            SetStatus("Cannot start " + info->get_name() + ": " + error.what());
        }
    }

    // ===== Keyboard =====

    /*************************************************************************
     * Key
     *
     * WinMR's shortcuts, caught before the focused widget sees them.
     * Returns true when the key was used.
     *
     *************************************************************************/
    bool Key(guint key, Gdk::ModifierType state)
    {
        const bool control = (state & Gdk::ModifierType::CONTROL_MASK) == Gdk::ModifierType::CONTROL_MASK;
        const bool shift = (state & Gdk::ModifierType::SHIFT_MASK) == Gdk::ModifierType::SHIFT_MASK;
        const guint lower = gdk_keyval_to_lower(key);
        const int count = static_cast<int>(tabs.size());
        const bool alt = (state & Gdk::ModifierType::ALT_MASK) == Gdk::ModifierType::ALT_MASK;
        const bool modifier = (key >= GDK_KEY_Shift_L && key <= GDK_KEY_Hyper_R) || key == GDK_KEY_ISO_Level3_Shift;
        if (popup->Visible() && !modifier) {
            HidePopup();
            if (key == GDK_KEY_Escape) {
                return true;
            }
        }
        // Alt+X exits, as in xsap; closing the window saves the tabs like the title bar button.
        if (alt && !control && lower == GDK_KEY_x) {
            window->close();
            return true;
        }
        if (control) {
            switch (lower) {
            case GDK_KEY_o: Run(Command::Open); return true;
            case GDK_KEY_f: Run(Command::Find); return true;
            case GDK_KEY_e: Run(Command::Edit); return true;
            case GDK_KEY_r: Run(Command::Reload); return true;
            case GDK_KEY_p: Run(Command::Print); return true;
            case GDK_KEY_b: Run(Command::Contents); return true;
            case GDK_KEY_t: Run(Command::Theme); return true;
            case GDK_KEY_w: CloseTab(active); return true;
            case GDK_KEY_Tab:
            case GDK_KEY_ISO_Left_Tab:
                if (count > 0) {
                    const bool back = shift || lower == GDK_KEY_ISO_Left_Tab;
                    SwitchTab((active + (back ? -1 : 1) + count) % count);
                }
                return true;
            case GDK_KEY_plus:
            case GDK_KEY_equal:
            case GDK_KEY_KP_Add: SetTextScale(shownScale + kScaleStep); return true;
            case GDK_KEY_minus:
            case GDK_KEY_KP_Subtract: SetTextScale(shownScale - kScaleStep); return true;
            case GDK_KEY_0:
            case GDK_KEY_KP_0: ResetScale(); return true;
            default: break;
            }
            if (lower >= GDK_KEY_1 && lower <= GDK_KEY_9) {
                SwitchTab(static_cast<int>(lower - GDK_KEY_1));
                return true;
            }
            return false;
        }
        auto* focus = window->get_focus();
        const bool inSearch = SearchFocused();
        if (key == GDK_KEY_Menu || (shift && key == GDK_KEY_F10)) {
            if (focus == reader.get()) {
                ReaderMenuAtCaret();
                return true;
            }
            if (focus == &pdfView->Pages()) {
                PdfMenuAtSelection();
                return true;
            }
        }
        switch (key) {
        case GDK_KEY_F3: Find(shift); return true;
        case GDK_KEY_F1: Run(Command::Help); return true;
        case GDK_KEY_F5: Run(Command::Reload); return true;
        case GDK_KEY_F6: {
            const bool inTree = focus != nullptr && (focus == listView.get() || focus->is_ancestor(*listView));
            if (inTree || !sidebar->get_visible()) {
                FocusDocument();
            } else {
                listView->grab_focus();
            }
            return true;
        }
        case GDK_KEY_Escape:
            if (findVisible) {
                HideFind();
                return true;
            }
            return false;
        case GDK_KEY_Return:
        case GDK_KEY_KP_Enter:
            if (inSearch) {
                Find(shift);
                return true;
            }
            return false;
        default: return false;
        }
    }

    // ===== Help =====

    /*************************************************************************
     * ShowHelpTopics
     *
     * WinMR's Help Topics page, reworded for Linux, in the current theme's
     * colours.
     *
     *************************************************************************/
    void ShowHelpTopics() const
    {
        static const char* const Markup =
            "# xmr Help\n"
            "xmr is a fast, read-only reader for Markdown, PDF and EPUB files. Open them with **Open** or Ctrl+O, "
            "drop them onto the window, or start xmr with file names.\n"
            "## Reading\n"
            "- Up to 20 files open in tabs, in at most two rows of ten. Drag a tab to move it; the \u00d7 or a "
            "middle-click closes it. Point at a tab to see its full path.\n"
            "- **Contents** shows the headings as a tree. Click one to go there; the current section follows as you "
            "read. Drag the divider to resize the sidebar.\n"
            "- Links to #headings scroll within the file, links to other .md, .pdf and .epub files open in a new tab, and web and "
            "mail links open in the desktop's default browser or mail program.\n"
            "- Local pictures are shown in the text; click one to open it in the default image viewer.\n"
            "- A file that changes on disk reloads by itself and keeps your place.\n"
            "- Starting xmr while it is already running opens the files in the existing window.\n"
            "- A .txt file without headings gets them from its chapter lines (第一章, 第十回, 序言, Chapter 3, "
            "Epilogue, ...), and its first line becomes the title, so the contents list its chapters.\n"
            "## PDF documents\n"
            "- PDF files open in tabs like Markdown files: all pages one under another, fitted to the window width. "
            "Scroll with the wheel, the scroll bars or the arrow, Page Up/Down, Space, Home and End keys.\n"
            "- The text size control, Ctrl+Plus/Minus and Ctrl+wheel zoom the pages from 20% to 400%; Ctrl+0 or a "
            "click on the percentage fits the width again. The status line shows the page and the zoom.\n"
            "- The bookmarks of a PDF are shown in the contents sidebar, folded to the top level when first opened; "
            "choose one to go to its page. Right-click the contents for **Expand All** and **Collapse All**.\n"
            "- Find works in PDFs. Drag to select text, double-click for a word, click three times for a line, "
            "Shift+click to extend the selection; Ctrl+A selects everything and Ctrl+C copies. Scanned pages are "
            "pictures: their text cannot be found or selected.\n"
            "- Edit externally and Print are muted while a PDF is shown, as is Contents for a PDF without "
            "bookmarks. Password-protected PDFs are not supported yet.\n"
            "## EPUB books\n"
            "- EPUB 2 and EPUB 3 books open in tabs and read like Markdown: Find, text size, themes and Print all "
            "work. Each chapter follows the one before, divided by a line.\n"
            "- The book's own table of contents is shown in the contents sidebar, folded to the top level when first "
            "opened. Links within the book move to their place, and the book's pictures are shown in the text.\n"
            "- Of the publisher's styles only fonts installed on this computer are used; the body font, sizes and "
            "colours stay the reader's. Fixed-layout pages are not applied, and Edit externally is muted. Books "
            "protected by DRM cannot be shown.\n"
            "## Translation\n"
            "- Chinese and English words in Markdown, text, PDF and EPUB files can be looked up in the CC-CEDICT "
            "dictionary that comes with xmr.\n"
            "- Right-click the text for **Translate** (the selection, or the word under the mouse), **Copy**, "
            "**Select All** and **Translate on Hover**, which is off at first and remembered for each document.\n"
            "- With Translate on Hover, rest the mouse on an English word for a moment to see its Chinese. Plain word "
            "forms are found too (eating, books, tried).\n"
            "- Chinese has no spaces between words, so xmr does not guess the word under the mouse by itself: select "
            "a word or phrase, then rest the mouse on the selection to see its pinyin and meanings.\n"
            "- The translation closes when the mouse leaves the word, or with a click, a key or Esc.\n"
            "## Toolbar\n"
            "Open\tOpen one or more Markdown, PDF or EPUB files\n"
            "Find\tShow the find bar\n"
            "Edit externally\tOpen the file in the default text editor at the line you are reading\n"
            "Reload\tRead the file again\n"
            "Print\tPrint in Ayu Light; choose Print to File or Save as PDF in the print dialog for a PDF\n"
            "Contents\tShow or hide the contents sidebar\n"
            "Ayu Dark / Light\tSwitch the theme\n"
            "Help, About\tThis page, and the version\n"
            "Buttons light up under the mouse. Edit externally, Reload and Print are muted while no file is open.\n"
            "## Tab menu\n"
            "Right-click a tab for **Copy File Name**, **Copy Full Path**, **Show in Folder** (the file manager with "
            "the file selected), **Reload** and **Close**.\n"
            "## Text size\n"
            "One size, 50% to 250%, applies to the whole document and the contents. Drag the slider at the right of the "
            "status line, click its small or large A, or use the keys below. Click the percentage for 100%.\n"
            "## Shortcut keys\n"
            "### Files and tabs\n"
            "Ctrl+O\tOpen files\n"
            "Ctrl+W\tClose the tab\n"
            "Ctrl+Tab / Ctrl+Shift+Tab\tNext or previous tab\n"
            "Ctrl+1 \u2026 Ctrl+9\tGo to tab 1 \u2026 9\n"
            "Ctrl+R or F5\tReload\n"
            "Ctrl+E\tEdit externally\n"
            "Ctrl+P\tPrint or save as PDF\n"
            "### Reading\n"
            "Ctrl+F\tFind\n"
            "F3 / Shift+F3\tFind next or previous\n"
            "Ctrl+A / Ctrl+C\tSelect all or copy\n"
            "Esc\tClose the translation or the find bar\n"
            "Ctrl+B\tShow or hide the contents\n"
            "F6\tMove between the contents and the document\n"
            "Ctrl+T\tSwitch between Ayu Dark and Ayu Light\n"
            "### Text size\n"
            "Ctrl+Plus / Ctrl+Minus\tLarger or smaller text\n"
            "Ctrl+wheel\tLarger or smaller text\n"
            "Ctrl+0\tNormal size; a PDF fits the width\n"
            "### Help\n"
            "F1\tThis page\n"
            "Esc\tClose this page\n"
            "### Window\n"
            "Alt+X\tExit\n"
            "## Settings\n"
            "Open tabs, reading positions, the window, the sidebar, the theme and the text size are kept in "
            "~/.config/xmr/settings.ini. Each document, even after its tab is closed, remembers where you were "
            "reading, its contents folding and its own Translate on Hover, for the 200 most recently used "
            "documents.\n";
        const auto color = [](core::Rgb rgb) {
            return Gdk::RGBA(rgb.red / 255.0F, rgb.green / 255.0F, rgb.blue / 255.0F, 1.0F);
        };
        const wavedsp::HelpTheme theme{color(colors->background), color(colors->foreground), color(colors->title),
                                       color(colors->accent),     color(colors->muted),      color(colors->surface),
                                       colors->dark};
        wavedsp::ShowHelp(*window, "xmr Help Topics", Markup, theme);
    }

    // ===== About =====

    /*************************************************************************
     * ShowAbout
     *
     * WinMR's About box: icon, name in the title colour, description,
     * version, copyright and author, and an OK button.
     *
     *************************************************************************/
    void ShowAbout()
    {
        if (!about) {
            about = std::make_unique<Gtk::Window>();
            about->set_title("About xmr");
            about->set_transient_for(*window);
            about->set_modal(true);
            about->set_resizable(false);
            about->set_hide_on_close(true);
            about->add_css_class("about");
            auto* outer = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 18);
            outer->set_margin(22);
            auto* row = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 22);
            auto* icon = Gtk::make_managed<Gtk::Image>();
            icon->set_from_icon_name(kAppId);
            icon->set_pixel_size(64);
            icon->set_valign(Gtk::Align::START);
            row->append(*icon);
            auto* text = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 6);
            const auto addLine = [text](const std::string& value, const char* style) {
                auto* label = Gtk::make_managed<Gtk::Label>(value);
                label->set_xalign(0.0F);
                if (style != nullptr) {
                    label->add_css_class(style);
                }
                text->append(*label);
                return label;
            };
            addLine("xmr", "title");
            addLine("Markdown, PDF and EPUB Reader for Linux", nullptr);
            addLine("Version " XMR_VERSION_STRING, nullptr);
            addLine("Copyright 2026 Tian Wang", nullptr);
            addLine("Tian Wang @ Bellevue WA, USA", nullptr)->set_margin_top(10);
            addLine("Free software under the GNU GPL, version 3 or later.\n"
                    "Uses Poppler, MD4C and the CC-CEDICT dictionary (CC BY-SA 4.0).",
                    "muted")
                ->set_margin_top(10);
            row->append(*text);
            outer->append(*row);
            auto* ok = Gtk::make_managed<Gtk::Button>("OK");
            ok->add_css_class("tool");
            ok->set_size_request(90, 30);
            ok->set_halign(Gtk::Align::CENTER);
            ok->signal_clicked().connect([this]() { about->set_visible(false); });
            outer->append(*ok);
            about->set_child(*outer);
            about->set_default_widget(*ok);
            auto keys = Gtk::EventControllerKey::create();
            keys->signal_key_pressed().connect(
                [this](guint key, guint, Gdk::ModifierType) {
                    if (key != GDK_KEY_Escape) {
                        return false;
                    }
                    about->set_visible(false);
                    return true;
                },
                false);
            about->add_controller(keys);
        }
        about->present();
    }

    // ===== Smoke test =====

    /*************************************************************************
     * Smoke
     *
     * The self-check behind --smoke-test, as WinMR's: headings land on
     * their text, a second open of a file reuses its tab, the sidebar
     * resizes, a contents jump and a search move the cursor to the right
     * place. Writes PASS or FAIL and the timings to --report.
     *
     *************************************************************************/
    void Smoke()
    {
        std::ostringstream report;
        try {
            auto* tab = Current();
            if (tab == nullptr || !tab->loaded || shownTab != tab) {
                throw std::runtime_error("No document was loaded. " + status);
            }
            if (tab->pdf) {
                SmokePdf(*tab, report);
                FinishSmoke(report.str());
                return;
            }
            const auto& headings = tab->document.headings;
            // A book's table of contents may word an entry unlike its text.
            const bool ownTitles = !tab->book || tab->book->contents.empty();
            for (const auto& heading : headings) {
                if (!ownTitles) {
                    break;
                }
                const std::string shownText =
                    buffer->get_text(At(heading.position), At(heading.position + core::CountCodePoints(heading.title)));
                if (shownText != heading.title) {
                    throw std::runtime_error("Heading '" + heading.title + "' is shown as '" + shownText + "'.");
                }
            }
            const auto before = tabs.size();
            OpenPath(tab->path);
            if (tabs.size() != before) {
                throw std::runtime_error("Opening the same file again created a second tab.");
            }
            const int width = sidebarWidth;
            ResizeSidebar(380);
            const bool resized = sidebarWidth == 380 && paned->get_position() == 380;
            ResizeSidebar(width);
            if (!resized) {
                throw std::runtime_error("The sidebar did not resize.");
            }
            if (!headings.empty()) {
                const auto last = std::min(headings.size(), kMaxContents) - 1;
                JumpToHeading(last);
                const long cursor = buffer->get_insert()->get_iter().get_offset();
                if (cursor != headings[last].position) {
                    throw std::runtime_error("The contents jump did not reach its heading.");
                }
                if (!reader->get_cursor_visible()) {
                    throw std::runtime_error("The reader shows no caret.");
                }
                // Edit externally opens the editor on the heading's line,
                // once the jump has scrolled it into view.
                for (int spin = 0; spin < 2000; ++spin) {
                    Gdk::Rectangle visible;
                    Gdk::Rectangle caret;
                    reader->get_visible_rect(visible);
                    reader->get_iter_location(buffer->get_insert()->get_iter(), caret);
                    if (caret.get_y() >= visible.get_y() &&
                        caret.get_y() < visible.get_y() + visible.get_height()) {
                        break;
                    }
                    g_main_context_iteration(nullptr, FALSE);
                    g_usleep(5000);
                }
                const auto place = ReadingPlace(*tab);
                std::size_t lineStart = 0;
                for (std::size_t line = 1; line < place.line && lineStart != std::string::npos; ++line) {
                    lineStart = tab->source.find('\n', lineStart);
                    lineStart = lineStart == std::string::npos ? lineStart : lineStart + 1;
                }
                const auto lineText = lineStart == std::string::npos
                                          ? std::string()
                                          : tab->source.substr(lineStart, tab->source.find('\n', lineStart) - lineStart);
                if (!tab->epub && lineText.find(headings[last].title) == std::string::npos) {
                    throw std::runtime_error("The reading place is line " + std::to_string(place.line) +
                                             ", not the heading's line.");
                }
                const auto expect = [&](const std::string& exec, const std::string& wanted) {
                    const auto info = Gio::AppInfo::create_from_commandline(exec, "Editor",
                                                                            Gio::AppInfo::CreateFlags::NONE);
                    std::string got;
                    for (const auto& argument : EditorCommand(info, "/tmp/a b.md", core::SourcePlace{12, 3})) {
                        got += (got.empty() ? "" : "|") + argument;
                    }
                    if (got != wanted) {
                        throw std::runtime_error("Editor command for '" + exec + "' is '" + got + "'.");
                    }
                };
                expect("gnome-text-editor %U", "gnome-text-editor|/tmp/a b.md|+12:3");
                expect("/usr/bin/flatpak run --file-forwarding org.gnome.TextEditor @@u %U @@",
                       "/usr/bin/flatpak|run|--file-forwarding|org.gnome.TextEditor|@@u|/tmp/a b.md|@@|+12:3");
                expect("kate -b %U", "kate|-b|--line|12|--column|3|/tmp/a b.md");
                expect("/usr/share/code/code --unity-launch %F",
                       "/usr/share/code/code|--unity-launch|--goto|/tmp/a b.md:12:3");
                expect("foo %F", "");
                searchEntry->set_text(headings.front().title);
                Find(false, true);
                Gtk::TextIter start;
                Gtk::TextIter end;
                buffer->get_selection_bounds(start, end);
                if (ownTitles && start.get_offset() != headings.front().position) {
                    throw std::runtime_error("Search did not find the first heading.");
                }
            }
            SmokeTranslation();
            // The tab menu opens on the right-clicked tab, and Copy Full Path
            // puts the path on the clipboard.
            tabStrip->popupMenu(active, 20, 10);
            const bool menuShown = tabStrip->menuVisible() && menuTab == active;
            tabStrip->popdownMenu();
            if (!menuShown) {
                throw std::runtime_error("The tab menu did not open.");
            }
            window->activate_action("tab.copy-path");
            std::string copied;
            bool pasted = false;
            auto clipboard = window->get_clipboard();
            clipboard->read_text_async([&](const Glib::RefPtr<Gio::AsyncResult>& result) {
                try {
                    copied = clipboard->read_text_finish(result);
                } catch (const Glib::Error&) {
                }
                pasted = true;
            });
            for (int spin = 0; spin < 400 && !pasted; ++spin) {
                g_main_context_iteration(nullptr, FALSE);
                g_usleep(5000);
            }
            if (copied != DisplayName(tab->path)) {
                throw std::runtime_error("Copy Full Path copied '" + copied + "'.");
            }
            // Printing, through a PDF export that needs no dialog.
            const bool keepPdf = !options.report.empty();
            const auto pdf = keepPdf ? std::filesystem::path(options.report.string() + ".pdf")
                                     : std::filesystem::temp_directory_path() / "xmr-smoke.pdf";
            const bool printed = Print(pdf);
            std::error_code pdfError;
            const auto pdfSize = std::filesystem::file_size(pdf, pdfError);
            if (!keepPdf) {
                std::filesystem::remove(pdf, pdfError);
            }
            if (!printed || pdfSize == 0) {
                throw std::runtime_error("Printing to PDF failed. " + status);
            }
            SetTextScale(146);
            const bool scaled = zoom == 150 && std::lround(scaleSlider->get_value()) == 150 &&
                                scaleButton->get_label() == "150%" &&
                                std::abs(tags.body->property_size_points().get_value() - 18.0) < 0.01;
            SetTextScale(100);
            if (!scaled || zoom != 100) {
                throw std::runtime_error("The text size did not change.");
            }
            report << "PASS\nheadings=" << headings.size() << "\ncharacters=" << tab->document.length
                   << "\nstartup_ms=" << std::fixed << std::setprecision(1) << startupMs
                   << "\nsidebar_resize=pass\ntoc_navigation=pass\nsearch=pass\nduplicate_tabs=pass\nprint=pass"
                   << "\ntext_size=pass\nreading_place=pass\ntab_menu=pass\n";
            smokeResult = 0;
            FinishSmoke(report.str());
        } catch (const std::exception& error) {
            smokeResult = 1;
            FinishSmoke(std::string("FAIL\n") + error.what() + '\n');
        }
    }

    void FinishSmoke(const std::string& text)
    {
        if (!options.report.empty()) {
            std::ofstream output(options.report, std::ios::binary);
            output << text;
        } else {
            std::cout << text;
        }
        application->quit();
    }

    static bool SpinUntil(const std::function<bool()>& done)
    {
        for (int spin = 0; spin < 2000 && !done(); ++spin) {
            g_main_context_iteration(nullptr, FALSE);
            g_usleep(5000);
        }
        return done();
    }

    // The pages render, zoom, and follow the bookmarks.
    void SmokePdf(Tab& tab, std::ostream& report)
    {
        const auto& state = pdfView->State();
        if (!SpinUntil([&]() { return state.phase == PdfState::Phase::Ready && state.rendered > 0; })) {
            throw std::runtime_error("The PDF was not shown. " + status);
        }
        if (!Available(Command::Find) || Available(Command::Print) ||
            sidebar->get_visible() != (tocVisible && !tab.document.headings.empty())) {
            throw std::runtime_error("Commands that do not apply to a PDF are offered.");
        }
        SetTextScale(150);
        if (state.zoom != 150 || state.fitWidth || std::lround(scaleSlider->get_value()) != 150) {
            throw std::runtime_error("The PDF did not zoom.");
        }
        const auto& headings = tab.document.headings;
        for (std::size_t i = std::min(headings.size(), kMaxContents); i-- > 0;) {
            if (headings[i].position < 0) {
                continue;
            }
            JumpToHeading(i);
            const auto page = static_cast<int>(headings[i].position);
            if (pdfView->Position().page != page && state.page != state.pages && state.page - 1 != page) {
                throw std::runtime_error("The bookmark '" + headings[i].title + "' did not reach its page.");
            }
            break;
        }
        ResetScale();
        if (!state.fitWidth) {
            throw std::runtime_error("The PDF did not fit the width again.");
        }
        ShowFind();
        if (!findBar->get_visible() || !SearchFocused()) {
            throw std::runtime_error("The find bar did not open for a PDF.");
        }
        const auto find = pdfView->Find({L"page", false, PdfFind::From::Edge, {}}, 20000);
        if (find == PdfView::FindState::Searching) {
            throw std::runtime_error("The search in the PDF did not end.");
        }
        const bool found = find == PdfView::FindState::Found;
        if (pdfView->HasSelection() != found) {
            throw std::runtime_error("The match in the PDF was not selected.");
        }
        HideFind();
        if (findBar->get_visible() || window->get_focus() != &pdfView->Pages()) {
            throw std::runtime_error("Hiding the find bar did not go back to the PDF.");
        }
        const auto translated = SmokePdfTranslation(found);
        pdfView->SelectAll();
        if (!pdfView->HasSelection()) {
            throw std::runtime_error("Select All did not select the PDF text.");
        }
        report << "PASS\npages=" << state.pages << "\nbookmarks=" << headings.size() << "\nstartup_ms=" << std::fixed
               << std::setprecision(1) << startupMs << "\npdf_zoom=pass\npdf_bookmarks=pass\npdf_find="
               << (found ? "found" : "missing") << "\npdf_translation=" << translated << "\n";
        smokeResult = 0;
    }

    // The match for "page" (`found`), and the first Chinese in the PDF, are
    // translated where they are selected.
    std::string SmokePdfTranslation(bool found)
    {
        WaitDictionary();
        if (!words) {
            return "skipped";
        }
        const auto check = [this]() {
            const auto selection = pdfView->SelectionSpot();
            const auto range = pdfView->SelectedRange(selection.page);
            const auto place = range ? pdfView->PlaceOf(selection.page, *range) : std::nullopt;
            if (!place) {
                throw std::runtime_error("The match in the PDF is out of view.");
            }
            const auto spot = pdfView->SpotAt(place->get_x() + place->get_width() / 2.0,
                                              place->get_y() + place->get_height() / 2.0);
            ShowTranslation(TranslateSpot(spot, true), true);
            if (!spot.selected || !popup->Visible() || !WatchPopup()) {
                throw std::runtime_error("The selection in the PDF was not translated.");
            }
            SetTextScale(pdfView->State().zoom == 150 ? 200 : 150);
            if (WatchPopup() || popup->Visible()) {
                throw std::runtime_error("Zooming the PDF left the translation open.");
            }
            ResetScale();
        };
        if (found) {
            check();
        }
        const bool chinese = pdfView->Find({L"\u4e2d\u6587", false, PdfFind::From::Edge, {}}, 20000) ==
                             PdfView::FindState::Found;
        if (chinese) {
            check();
        }
        return found || chinese ? "pass" : "none";
    }

    // The first word the dictionary knows is shown in the popup.
    void SmokeTranslation()
    {
        WaitDictionary();
        if (!words) {
            return;
        }
        buffer->place_cursor(buffer->begin());
        const long end = std::min<long>(2000, buffer->get_char_count());
        for (long index = 0; index < end; ++index) {
            const auto found = TranslateIndex(index, false);
            if (found.translation.words.empty()) {
                continue;
            }
            ShowTranslation(found, true);
            const bool shown = popup->Visible();
            HidePopup();
            if (!shown || popup->Visible()) {
                throw std::runtime_error("The translation did not open and close.");
            }
            return;
        }
    }
};

// ===== XmrApp =====

XmrApp::XmrApp()
    : impl_(std::make_unique<Impl>())
{
}

XmrApp::~XmrApp() = default;

int XmrApp::run(int argc, char** argv)
{
    return impl_->run(argc, argv);
}

} // namespace xmr
