/************************************************************************
 *
 *  xmr - PDF View
 *
 *  FILE:      PdfView.cpp
 *
 *  PURPOSE:   See PdfView.h.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#include "PdfView.h"

#include "core/Text.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace xmr {
namespace {

constexpr int kCachePages = 12;
constexpr std::size_t kCacheBytes = 200U * 1024 * 1024;
// One page bitmap is at most 64 MB; larger pages are drawn stretched.
constexpr double kMaxBitmapPixels = 16.0 * 1024 * 1024;
constexpr int kLineStep = 48;   // per arrow key
constexpr int kMargin = 12;     // around and between the pages
constexpr int kShadow = 2;
constexpr int kDragStep = 30;         // milliseconds
constexpr int kNoticeTime = 5000;
constexpr int kSearchQuiet = 400;
constexpr int kCopyAtOnce = 8;        // pages
constexpr std::size_t kMaxPrimary = 100000;

graphene_rect_t Bounds(int x, int y, int width, int height)
{
    return GRAPHENE_RECT_INIT(static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                              static_cast<float>(height));
}

// Gtk::Snapshot has no translate() before gtkmm 4.12; Ubuntu 24.04 has 4.10.
void Translate(const Glib::RefPtr<Gtk::Snapshot>& snapshot, int x, int y)
{
    const graphene_point_t origin{static_cast<float>(x), static_cast<float>(y)};
    gtk_snapshot_translate(snapshot->gobj(), &origin);
}

} // namespace

// ===== Canvas =====

/*****************************************************************************
 * PdfView::Canvas
 *
 * The scrolled area. It is itself scrollable, so the scrolled window gives
 * it only the visible size and the view decides what the scroll bars mean;
 * the scroll bars, touchpad and touch scrolling are GTK's. The interface is
 * the first base, so glibmm adds it to the new GType before the widget is
 * created.
 *
 *****************************************************************************/
class PdfView::Canvas : public Gtk::Scrollable, public Gtk::Widget {
public:
    std::function<void(int, int)> allocated;
    std::function<void(const Glib::RefPtr<Gtk::Snapshot>&)> draw;

    Canvas()
        : Glib::ObjectBase("XmrPdfCanvas")
        , Gtk::Scrollable()
        , Gtk::Widget()
    {
        set_focusable(true);
        set_overflow(Gtk::Overflow::HIDDEN);
    }

protected:
    void size_allocate_vfunc(int width, int height, int) override
    {
        if (allocated) {
            allocated(width, height);
        }
    }

    void snapshot_vfunc(const Glib::RefPtr<Gtk::Snapshot>& snapshot) override
    {
        if (draw) {
            draw(snapshot);
        }
    }
};

// ===== Worker =====

struct PdfView::Shared {
    struct OpenTask {
        std::filesystem::path path;
        std::uint64_t generation = 0;
        bool keep = false;   // keep the open document if this one fails
    };
    struct RenderTask {
        std::uint64_t generation = 0;
        int page = 0;
        int width = 0;
        int height = 0;
        bool operator==(const RenderTask&) const = default;
    };
    struct Result {
        bool open = false;   // an open answer, otherwise a page
        std::uint64_t generation = 0;
        bool ok = false;
        bool kept = false;   // the open failed and the old document stays
        std::string message;
        std::vector<pdf::PageSize> pages;
        std::vector<pdf::OutlineItem> outline;
        int page = 0;
        pdf::Bitmap bitmap;
    };

    explicit Shared(Glib::Dispatcher& dispatcher)
        : answered(dispatcher)
        , thread([this]() { Run(); })
    {
    }

    ~Shared()
    {
        {
            std::lock_guard lock(mutex);
            stop = true;
        }
        wake.notify_all();
        thread.join();
    }

    Glib::Dispatcher& answered;
    std::mutex mutex;
    std::condition_variable wake;
    bool stop = false;
    bool close = false;
    std::optional<OpenTask> open;
    std::vector<RenderTask> renders;
    std::vector<Result> results;
    std::thread thread;   // last: it uses the members above

    void Post(Result result)
    {
        {
            std::lock_guard lock(mutex);
            if (!result.open) {
                // The view may have asked for this page again while it was rendered.
                const RenderTask done{result.generation, result.page, result.bitmap.width, result.bitmap.height};
                std::erase(renders, done);
            }
            results.push_back(std::move(result));
        }
        answered.emit();
    }

    void Run()
    {
        std::unique_ptr<pdf::Document> document;
        std::uint64_t generation = 0;
        for (;;) {
            std::unique_lock lock(mutex);
            wake.wait(lock, [this]() { return stop || close || open || !renders.empty(); });
            if (stop) {
                return;
            }
            if (close) {
                close = false;
                lock.unlock();
                document.reset();
                generation = 0;
                continue;
            }
            if (open) {
                const OpenTask task = std::move(*open);
                open.reset();
                lock.unlock();
                Result result;
                result.open = true;
                result.generation = task.generation;
                try {
                    auto opened = pdf::OpenDocument(pdf::ReadPdfFile(task.path));
                    result.pages = opened->Pages();
                    result.outline = opened->Outline();
                    result.ok = true;
                    document = std::move(opened);
                    generation = task.generation;
                } catch (const std::exception& error) {
                    if (!task.keep) {
                        document.reset();
                        generation = 0;
                    }
                    result.message = error.what();
                    result.kept = task.keep && document;
                }
                Post(std::move(result));
                continue;
            }
            const RenderTask task = renders.front();
            renders.erase(renders.begin());
            if (!document || task.generation != generation) {
                continue;
            }
            lock.unlock();
            Result result;
            result.generation = task.generation;
            result.page = task.page;
            try {
                result.bitmap = document->Render(task.page, task.width, task.height);
                result.ok = true;
            } catch (const std::exception&) {
                // An unrenderable page stays a blank sheet.
                result.bitmap = {task.width, task.height, {}};
            }
            Post(std::move(result));
        }
    }
};

// ===== Life =====

PdfView::PdfView()
    : canvas(std::make_unique<Canvas>())
{
    canvas->allocated = [this](int width, int height) {
        viewWidth = width;
        viewHeight = height;
        Layout();
        // Status line and page list changes resize widgets, which must not
        // happen in the middle of a layout pass.
        settle.disconnect();
        settle = Glib::signal_idle().connect([this]() {
            Schedule();
            Report();
            return false;
        });
    };
    canvas->draw = [this](const Glib::RefPtr<Gtk::Snapshot>& snapshot) { Draw(snapshot); };

    scroller.set_overlay_scrolling(false);
    // The vertical bar is always there, so the width, and with it the
    // fit-width zoom, does not flip as documents load.
    scroller.set_policy(Gtk::PolicyType::AUTOMATIC, Gtk::PolicyType::ALWAYS);
    scroller.set_child(*canvas);
    scroller.set_hexpand(true);
    connections.push_back(scroller.get_vadjustment()->signal_value_changed().connect([this]() { Scrolled(); }));
    connections.push_back(scroller.get_hadjustment()->signal_value_changed().connect([this]() { Scrolled(); }));

    auto keys = Gtk::EventControllerKey::create();
    keys->signal_key_pressed().connect(
        [this](guint key, guint, Gdk::ModifierType modifiers) { return Key(key, modifiers); }, false);
    canvas->add_controller(keys);
    BuildMouse();

    answered.connect([this]() { Pump(); });
    shared = std::make_unique<Shared>(answered);
    textAnswered.connect([this]() { PumpText(); });
    worker = std::make_unique<pdf::TextWorker>([this]() { textAnswered.emit(); });
}

PdfView::~PdfView()
{
    for (auto& connection : connections) {
        connection.disconnect();
    }
    for (auto* timer : {&settle, &dragTimer, &noticeTimer, &searchTimer}) {
        timer->disconnect();
    }
    shared.reset();
    worker.reset();
    scroller.unset_child();
}

Gtk::Widget& PdfView::Pages()
{
    return *canvas;
}

void PdfView::Focus()
{
    canvas->grab_focus();
}

// Forgets the shown document and its bitmaps.
void PdfView::Clear()
{
    ForgetText();
    points.clear();
    cache.clear();
    cacheBytes = 0;
    outline.clear();
    documentGeneration = 0;
    state = {};
    scrollX = 0;
    scrollY = 0;
}

void PdfView::Open(const std::filesystem::path& file, PdfPosition position, int percent, bool reload)
{
    const bool keep = reload && file == path && documentGeneration != 0;
    pending = keep ? Anchor() : position;
    if (!keep) {
        zoom = percent != 0 ? std::clamp(percent, MinZoom, MaxZoom) : 0;
        Clear();
        state.phase = PdfState::Phase::Loading;
    }
    path = file;
    openGeneration = ++nextGeneration;
    {
        std::lock_guard lock(shared->mutex);
        shared->open = Shared::OpenTask{file, openGeneration, keep};
        shared->close = false;
        if (!keep) {
            shared->renders.clear();
        }
    }
    shared->wake.notify_all();
    Layout();
    canvas->queue_draw();
    Report();
}

void PdfView::Close()
{
    {
        std::lock_guard lock(shared->mutex);
        shared->open.reset();
        shared->renders.clear();
        shared->close = true;
    }
    shared->wake.notify_all();
    path.clear();
    openGeneration = ++nextGeneration;
    Clear();
    reported = {};
    Layout();
    canvas->queue_draw();
}

void PdfView::SetZoom(int percent)
{
    const int value = percent != 0 ? std::clamp(percent, MinZoom, MaxZoom) : 0;
    if (value == zoom) {
        return;
    }
    zoom = value;
    Layout();
    canvas->queue_draw();
    Schedule();
    Report();
}

void PdfView::SetColors(const Gdk::RGBA& back, const Gdk::RGBA& frame, const Gdk::RGBA& front)
{
    background = back;
    border = frame;
    ink = front;
    canvas->queue_draw();
}

// Device pixels per unit, fractional on a fractionally scaled screen.
double PdfView::DeviceScale() const
{
#if GTK_CHECK_VERSION(4, 12, 0)
    if (auto* native = gtk_widget_get_native(static_cast<Gtk::Widget&>(*canvas).gobj())) {
        if (auto* surface = gtk_native_get_surface(native)) {
            return std::max(1.0, gdk_surface_get_scale(surface));
        }
    }
#endif
    return std::max(1, canvas->get_scale_factor());
}

// The zoom at which the widest page fills the view between the margins.
int PdfView::FitZoom() const
{
    if (points.empty() || viewWidth <= 0) {
        return 100;
    }
    const double widest =
        std::max_element(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.width < b.width; })
            ->width;
    const double fit = (viewWidth - 2.0 * kMargin) * 72.0 * 100.0 / (widest * 96.0);
    return static_cast<int>(std::floor(std::clamp(fit, 5.0, static_cast<double>(MaxFitZoom))));
}

// ===== Layout and scrolling =====

PdfPosition PdfView::Anchor() const
{
    if (tops.empty()) {
        return pending;
    }
    // The last page starting at or above the view's top edge.
    const auto next = std::upper_bound(tops.begin(), tops.end(), scrollY);
    const auto page = next == tops.begin() ? std::size_t{0} : static_cast<std::size_t>(next - tops.begin()) - 1;
    return {static_cast<int>(page), static_cast<double>(scrollY - tops[page]) / std::max(1, heights[page])};
}

PdfPosition PdfView::Position() const
{
    return documentGeneration != 0 ? Anchor() : pending;
}

void PdfView::Restore(PdfPosition position)
{
    if (tops.empty()) {
        return;
    }
    const auto page = static_cast<std::size_t>(std::clamp(position.page, 0, static_cast<int>(tops.size()) - 1));
    const double fraction = std::clamp(position.fraction, 0.0, 1.0);
    scrollY = tops[page] + static_cast<int>(std::lround(fraction * heights[page]));
}

/*****************************************************************************
 * Layout
 *
 * Places the pages for the current zoom and size, keeping the page and the
 * point within it at the top of the view where they were.
 *
 *****************************************************************************/
void PdfView::Layout()
{
    const PdfPosition place = Anchor();
    const double scale = (zoom != 0 ? zoom : FitZoom()) / 100.0 * 96.0 / 72.0;
    tops.clear();
    widths.clear();
    heights.clear();
    int y = kMargin;
    int widest = 0;
    for (const auto& page : points) {
        widths.push_back(std::max(1, static_cast<int>(std::lround(page.width * scale))));
        heights.push_back(std::max(1, static_cast<int>(std::lround(page.height * scale))));
        tops.push_back(y);
        y += heights.back() + kMargin;
        widest = std::max(widest, widths.back());
    }
    contentHeight = tops.empty() ? 0 : y;
    contentWidth = tops.empty() ? 0 : widest + 2 * kMargin;
    // Without a size yet, the place waits for the first real layout.
    if (viewHeight <= 0) {
        pending = place;
    }
    Restore(place);
    SyncAdjustments();
}

void PdfView::SyncAdjustments()
{
    if (viewHeight > 0) {
        scrollY = std::clamp(scrollY, 0, std::max(0, contentHeight - viewHeight));
        scrollX = std::clamp(scrollX, 0, std::max(0, contentWidth - viewWidth));
    }
    syncing = true;
    const auto configure = [](const Glib::RefPtr<Gtk::Adjustment>& bar, int value, int content, int view) {
        bar->configure(value, 0, std::max(content, view), kLineStep, std::max(kLineStep, view - kLineStep), view);
    };
    configure(scroller.get_vadjustment(), scrollY, contentHeight, viewHeight);
    configure(scroller.get_hadjustment(), scrollX, contentWidth, viewWidth);
    syncing = false;
}

// The user, or GTK's own scrolling, moved a scroll bar.
void PdfView::Scrolled()
{
    if (syncing) {
        return;
    }
    const int x = static_cast<int>(std::lround(scroller.get_hadjustment()->get_value()));
    const int y = static_cast<int>(std::lround(scroller.get_vadjustment()->get_value()));
    if (x == scrollX && y == scrollY) {
        return;
    }
    scrollX = x;
    scrollY = y;
    canvas->queue_draw();
    Schedule();
    SetTextCursor();
    Report();
}

void PdfView::ScrollTo(int x, int y)
{
    scroller.get_hadjustment()->set_value(x);
    scroller.get_vadjustment()->set_value(y);
}

void PdfView::GoToPage(int page)
{
    if (tops.empty()) {
        pending = {std::max(0, page), 0};
        return;
    }
    ScrollTo(scrollX, tops[static_cast<std::size_t>(std::clamp(page, 0, static_cast<int>(tops.size()) - 1))]);
}

bool PdfView::Key(guint key, Gdk::ModifierType modifiers)
{
    const auto held = modifiers & (Gdk::ModifierType::CONTROL_MASK | Gdk::ModifierType::ALT_MASK);
    if (held == Gdk::ModifierType::CONTROL_MASK) {
        switch (gdk_keyval_to_lower(key)) {
        case GDK_KEY_c:
        case GDK_KEY_Insert:
        case GDK_KEY_KP_Insert: Copy(); return true;
        case GDK_KEY_a: SelectAll(); return true;
        default: return false;
        }
    }
    if (held != Gdk::ModifierType{}) {
        return false;
    }
    const bool shift = (modifiers & Gdk::ModifierType::SHIFT_MASK) != Gdk::ModifierType{};
    const int page = std::max(kLineStep, viewHeight - kLineStep);
    switch (key) {
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up: ScrollTo(scrollX, scrollY - kLineStep); return true;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down: ScrollTo(scrollX, scrollY + kLineStep); return true;
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left: ScrollTo(scrollX - kLineStep, scrollY); return true;
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right: ScrollTo(scrollX + kLineStep, scrollY); return true;
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up: ScrollTo(scrollX, scrollY - page); return true;
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down: ScrollTo(scrollX, scrollY + page); return true;
    case GDK_KEY_space:
    case GDK_KEY_KP_Space: ScrollTo(scrollX, scrollY + (shift ? -page : page)); return true;
    case GDK_KEY_Home:
    case GDK_KEY_KP_Home: ScrollTo(scrollX, 0); return true;
    case GDK_KEY_End:
    case GDK_KEY_KP_End: ScrollTo(scrollX, contentHeight); return true;
    default: return false;
    }
}

// ===== Rendering =====

// The bitmap size for a page at the current zoom, capped in pixel count.
PdfView::Size PdfView::Target(int page) const
{
    const auto index = static_cast<std::size_t>(page);
    double width = widths[index] * drawnScale;
    double height = heights[index] * drawnScale;
    const double pixels = width * height;
    if (pixels > kMaxBitmapPixels) {
        const double shrink = std::sqrt(kMaxBitmapPixels / pixels);
        width *= shrink;
        height *= shrink;
    }
    return {std::max(1, static_cast<int>(std::lround(width))), std::max(1, static_cast<int>(std::lround(height)))};
}

/*****************************************************************************
 * Schedule
 *
 * Takes the finished pages and replaces the worker's wish list with the
 * pages in view and one either side that are not drawn at this size yet.
 * Both happen under one lock, so a page is never asked for twice.
 *
 *****************************************************************************/
void PdfView::Schedule()
{
    if (documentGeneration == 0 || tops.empty() || viewHeight <= 0) {
        return;
    }
    drawnScale = DeviceScale();
    const int count = static_cast<int>(tops.size());
    const auto [firstShown, lastShown] = VisiblePages();
    const int first = firstShown;
    const int last = lastShown;
    const int from = std::max(0, first - 1);
    const int to = std::min(count - 1, last + 1);

    std::vector<Shared::Result> finished;
    std::vector<Shared::RenderTask> wanted;
    bool complete = true;
    {
        std::lock_guard lock(shared->mutex);
        const auto pages = std::stable_partition(shared->results.begin(), shared->results.end(),
                                                 [](const Shared::Result& result) { return result.open; });
        std::move(pages, shared->results.end(), std::back_inserter(finished));
        shared->results.erase(pages, shared->results.end());

        for (auto& result : finished) {
            if (result.generation != documentGeneration || result.page >= count) {
                continue;
            }
            auto& slot = cache[result.page];
            cacheBytes -= slot.bytes;
            slot.generation = result.generation;
            slot.width = result.bitmap.width;
            slot.height = result.bitmap.height;
            slot.bytes = result.bitmap.pixels.size();
            slot.texture.reset();
            if (slot.bytes != 0) {
                slot.texture = Gdk::MemoryTexture::create(
                    slot.width, slot.height, Gdk::MemoryTexture::Format::B8G8R8A8_PREMULTIPLIED,
                    Glib::Bytes::create(result.bitmap.pixels.data(), slot.bytes),
                    static_cast<gsize>(slot.width) * 4);
            }
            cacheBytes += slot.bytes;
            canvas->queue_draw();
        }
        // Drop the pages farthest from the view, never those about to be drawn.
        while (cache.size() > kCachePages || cacheBytes > kCacheBytes) {
            auto farthest = cache.end();
            int distance = 0;
            for (auto it = cache.begin(); it != cache.end(); ++it) {
                const int away = it->first < from ? from - it->first : it->first - to;
                if (away > distance) {
                    distance = away;
                    farthest = it;
                }
            }
            if (farthest == cache.end()) {
                break;
            }
            cacheBytes -= farthest->second.bytes;
            cache.erase(farthest);
        }
        const auto want = [&](int page) {
            const Size size = Target(page);
            const auto found = cache.find(page);
            if (found != cache.end() && found->second.generation == documentGeneration &&
                found->second.width == size.width && found->second.height == size.height) {
                return;
            }
            if (page >= first && page <= last) {
                complete = false;
            }
            wanted.push_back({documentGeneration, page, size.width, size.height});
        };
        for (int page = first; page <= last; ++page) {
            want(page);
        }
        if (to > last) {
            want(to);
        }
        if (from < first) {
            want(from);
        }
        shared->renders = wanted;
    }
    if (!wanted.empty()) {
        shared->wake.notify_all();
    }
    drawn = complete;
    WantText();
}

// Handles the worker's answers to open tasks; pages go through Schedule.
void PdfView::Pump()
{
    std::vector<Shared::Result> answers;
    {
        std::lock_guard lock(shared->mutex);
        const auto pages = std::stable_partition(shared->results.begin(), shared->results.end(),
                                                 [](const Shared::Result& result) { return result.open; });
        std::move(shared->results.begin(), pages, std::back_inserter(answers));
        shared->results.erase(shared->results.begin(), pages);
    }
    for (auto& answer : answers) {
        if (answer.generation != openGeneration) {
            continue;   // a newer open is under way
        }
        if (answer.ok) {
            // A reload may have been scrolled while the new copy was read.
            const PdfPosition place = documentGeneration != 0 ? Anchor() : pending;
            documentGeneration = answer.generation;
            // A reload keeps the old bitmaps on screen until the new ones arrive.
            if (answer.pages.size() != points.size()) {
                cache.clear();
                cacheBytes = 0;
            }
            points = std::move(answer.pages);
            outline = std::move(answer.outline);
            state.document = answer.generation;
            state.phase = PdfState::Phase::Ready;
            state.message.clear();
            const bool search = findWaits;   // asked for while the file opened
            ForgetText();
            worker->Open(path, static_cast<int>(points.size()));
            tops.clear();
            pending = place;
            Layout();
            canvas->queue_draw();
            if (search) {
                Find(finding);
            }
        } else if (!answer.kept) {
            Clear();
            state.phase = PdfState::Phase::Failed;
            state.message = answer.message;
            Layout();
            canvas->queue_draw();
        }
    }
    Schedule();
    Report();
}

// Tells the window when what it shows about the PDF has changed.
void PdfView::Report()
{
    PdfState now = state;
    now.pages = static_cast<int>(tops.size());
    now.fitWidth = zoom == 0;
    now.rendered = documentGeneration != 0 && drawn;
    now.zoom = zoom != 0 || tops.empty() ? zoom : FitZoom();
    now.page = 0;
    if (!tops.empty()) {
        // The page at the middle of the view; at the very end, the last page.
        const auto next = std::upper_bound(tops.begin(), tops.end(), scrollY + viewHeight / 2);
        now.page = std::max(1, static_cast<int>(next - tops.begin()));
        if (scrollY > 0 && scrollY >= contentHeight - viewHeight) {
            now.page = now.pages;
        }
    }
    state = now;
    if (now == reported) {
        return;
    }
    reported = now;
    if (changed) {
        changed();
    }
}

// ===== Text: selecting =====

void PdfView::BuildMouse()
{
    auto focus = Gtk::GestureClick::create();
    focus->set_button(0);
    // Before a menu opens, which would lose the focus again.
    focus->set_propagation_phase(Gtk::PropagationPhase::CAPTURE);
    focus->signal_pressed().connect([this](int, double, double) { canvas->grab_focus(); });
    canvas->add_controller(focus);

    // A finger scrolls; the mouse, a pen and a touchpad select.
    auto click = Gtk::GestureClick::create();
    click->set_button(GDK_BUTTON_PRIMARY);
    click->signal_pressed().connect([this, raw = click.get()](int count, double x, double y) {
        const auto device = raw->get_current_event_device();
        if (device && device->get_source() == Gdk::InputSource::TOUCHSCREEN) {
            return;
        }
        const auto held = raw->get_current_event_state() & Gdk::ModifierType::SHIFT_MASK;
        Press(count, x, y, held != Gdk::ModifierType{});
    });
    canvas->add_controller(click);
    auto drag = Gtk::GestureDrag::create();
    drag->set_button(GDK_BUTTON_PRIMARY);
    drag->signal_drag_update().connect([this, raw = drag.get()](double dx, double dy) {
        double x = 0;
        double y = 0;
        if (pressed && raw->get_start_point(x, y)) {
            Drag(x + dx, y + dy);
        }
    });
    drag->signal_drag_end().connect([this](double, double) { Release(); });
    canvas->add_controller(drag);

    auto motion = Gtk::EventControllerMotion::create();
    const auto moved = [this](double x, double y) {
        mouseX = x;
        mouseY = y;
        SetTextCursor();
    };
    motion->signal_enter().connect(moved);
    motion->signal_motion().connect(moved);
    motion->signal_leave().connect([this]() {
        mouseX = -1;
        mouseY = -1;
    });
    canvas->add_controller(motion);
}

int PdfView::PageLeft(int page) const
{
    return std::max(contentWidth, viewWidth) / 2 - widths[static_cast<std::size_t>(page)] / 2 - scrollX;
}

// The first and last page in view.
std::pair<int, int> PdfView::VisiblePages() const
{
    const int count = static_cast<int>(tops.size());
    const auto after = std::upper_bound(tops.begin(), tops.end(), scrollY);
    const int first = std::max(0, static_cast<int>(after - tops.begin()) - 1);
    int last = first;
    while (last + 1 < count && tops[static_cast<std::size_t>(last) + 1] < scrollY + viewHeight) {
        ++last;
    }
    return {first, last};
}

// The page at a point of the view; -1 outside the pages, unless `nearest`.
PdfView::Mark PdfView::PointAt(double x, double y, bool nearest) const
{
    Mark mark;
    mark.page = -1;
    if (tops.empty()) {
        return mark;
    }
    const double down = y + scrollY;
    const auto after = std::upper_bound(tops.begin(), tops.end(), down);
    auto page = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, after - tops.begin() - 1));
    double partY = (down - tops[page]) / heights[page];
    // Between two pages, the nearer one.
    if (nearest && partY > 1 && page + 1 < tops.size() && tops[page + 1] - down < down - tops[page] - heights[page]) {
        ++page;
        partY = 0;
    }
    const double partX = (x - PageLeft(static_cast<int>(page))) / widths[page];
    if (!nearest && (partX < 0 || partX > 1 || partY < 0 || partY > 1)) {
        return mark;
    }
    mark.page = static_cast<int>(page);
    mark.x = std::clamp(partX, 0.0, 1.0);
    mark.y = std::clamp(partY, 0.0, 1.0);
    return mark;
}

void PdfView::ClearSelection()
{
    marked = false;
    if (copyWaits || copying) {
        copyWaits = false;
        copying = false;
        worker->CancelCopy();
        Notice({}, true);
    }
    canvas->queue_draw();
}

// Everything known about the text of the document shown until now.
void PdfView::ForgetText()
{
    ClearSelection();
    Release();
    worker->Close();
    wishes.clear();
    anchor = {};
    caret = {};
    started = false;
    hoverPage = -1;
    findState = FindState::Idle;
    findWaits = false;
    searchTimer.disconnect();
    Notice({}, true);
}

// Finds the characters at a mark's point once the page has been read.
bool PdfView::Place(Mark& mark)
{
    if (mark.placed) {
        return true;
    }
    const auto text = worker->Text(mark.page);
    if (!text) {
        return false;
    }
    const auto page = static_cast<std::size_t>(mark.page);
    const double aspect = static_cast<double>(heights[page]) / widths[page];
    if (unit == Unit::Character) {
        mark.start = pdf::NearestGap(*text, mark.x, mark.y, aspect);
        mark.end = mark.start;
    } else {
        const auto at = pdf::NearestCharacter(*text, mark.x, mark.y, aspect);
        const auto range = unit == Unit::Word ? pdf::WordAt(*text, at) : pdf::LineAt(*text, at);
        mark.start = range.start;
        mark.end = range.end;
    }
    mark.placed = true;
    return true;
}

void PdfView::PlaceMarks()
{
    if (!marked) {
        return;
    }
    const bool first = Place(anchor);
    const bool second = Place(caret);
    const auto text = first && !emptyTold && anchor.page == caret.page ? worker->Text(anchor.page) : nullptr;
    if (text && text->text.empty()) {
        emptyTold = true;
        Notice(text->scanned ? "This page is a picture, probably a scan. xmr cannot select text in pictures."
                             : "There is no text on this page.",
               true);
    }
    if (first && second && copyWaits) {
        copyWaits = false;
        Copy();
    }
}

// The marked part of a page, once its ends are known; it may go past the
// end of the text.
std::optional<pdf::TextRange> PdfView::Selected(int page) const
{
    if (!marked) {
        return std::nullopt;
    }
    const bool forward = anchor.page <= caret.page;
    const Mark& first = forward ? anchor : caret;
    const Mark& last = forward ? caret : anchor;
    if (page < first.page || page > last.page || (page == first.page && !first.placed) ||
        (page == last.page && !last.placed)) {
        return std::nullopt;
    }
    if (first.page == last.page) {
        return pdf::TextRange{std::min(first.start, last.start), std::max(first.end, last.end)};
    }
    return pdf::TextRange{page == first.page ? first.start : 0, page == last.page ? last.end : pdf::TextWorker::End};
}

bool PdfView::HasSelection() const
{
    if (!marked) {
        return false;
    }
    if (anchor.page != caret.page || !anchor.placed || !caret.placed) {
        return true;
    }
    return std::min(anchor.start, caret.start) < std::max(anchor.end, caret.end);
}

PdfView::TextSpot PdfView::SpotAt(double x, double y) const
{
    TextSpot spot;
    const Mark mark = CanSelect() ? PointAt(x, y, false) : Mark{-1};
    if (mark.page < 0) {
        return spot;
    }
    spot.text = worker->Text(mark.page);
    if (!spot.text) {
        spot.unread = true;
        return spot;
    }
    // Spaces have no area of their own, but a selection covers them.
    if (const auto range = SelectedRange(mark.page)) {
        const auto areas = pdf::MarkedAreas(*spot.text, *range);
        const double px = mark.x * 65535;
        const double py = mark.y * 65535;
        spot.selected = std::any_of(areas.begin(), areas.end(), [&](const pdf::TextBox& box) {
            return px >= box.left && px <= box.right && py >= box.top && py <= box.bottom;
        });
    }
    if (!spot.selected && !pdf::IsOnText(*spot.text, mark.x, mark.y)) {
        return spot;
    }
    const auto page = static_cast<std::size_t>(mark.page);
    spot.at = pdf::NearestCharacter(*spot.text, mark.x, mark.y, static_cast<double>(heights[page]) / widths[page]);
    if (spot.at < spot.text->text.size()) {
        spot.page = mark.page;
    }
    return spot;
}

PdfView::TextSpot PdfView::SelectionSpot() const
{
    TextSpot spot;
    const int page = std::min(anchor.page, caret.page);
    if (const auto range = SelectedRange(page)) {
        spot.page = page;
        spot.at = range->start;
        spot.selected = true;
        spot.text = worker->Text(page);
    }
    return spot;
}

std::optional<pdf::TextRange> PdfView::SelectedRange(int page) const
{
    auto range = Selected(page);
    const auto text = range ? worker->Text(page) : nullptr;
    if (!text) {
        return std::nullopt;
    }
    range->end = std::min(range->end, text->text.size());
    return range->start < range->end ? range : std::nullopt;
}

std::optional<std::wstring> PdfView::SelectedText(std::size_t limit) const
{
    std::wstring result;
    if (!HasSelection()) {
        return result;
    }
    const auto [first, last] = std::minmax(anchor.page, caret.page);
    for (int page = first; page <= last; ++page) {
        const auto text = worker->Text(page);
        if (!text) {
            return std::wstring();
        }
        if (page > first) {
            result += L'\n';
        }
        if (const auto range = SelectedRange(page)) {
            if (result.size() + range->end - range->start > limit) {
                return std::nullopt;
            }
            result.append(text->text, range->start, range->end - range->start);
        }
    }
    return result;
}

Gdk::Rectangle PdfView::OnPage(int page, const pdf::TextBox& box) const
{
    const auto index = static_cast<std::size_t>(page);
    const auto across = [&](int part) { return PageLeft(page) + static_cast<int>(part * 1.0 * widths[index] / 65535); };
    const auto down = [&](int part) {
        return tops[index] - scrollY + static_cast<int>(part * 1.0 * heights[index] / 65535);
    };
    return {across(box.left), down(box.top), across(box.right) - across(box.left) + 1,
            down(box.bottom) - down(box.top) + 1};
}

std::optional<Gdk::Rectangle> PdfView::PlaceOf(int page, pdf::TextRange range) const
{
    const bool shown = CanSelect() && page >= 0 && page < static_cast<int>(tops.size());
    const auto text = shown ? worker->Text(page) : nullptr;
    const auto areas = text ? pdf::MarkedAreas(*text, range) : std::vector<pdf::TextBox>{};
    if (areas.empty()) {
        return std::nullopt;
    }
    Gdk::Rectangle place = OnPage(page, areas.front());
    for (const auto& area : areas) {
        place.join(OnPage(page, area));
    }
    bool inView = false;
    place.intersect(Gdk::Rectangle(0, 0, viewWidth, viewHeight), inView);
    return inView ? std::optional(place) : std::nullopt;
}

void PdfView::SelectAll()
{
    if (!CanSelect()) {
        return;
    }
    ClearSelection();
    unit = Unit::Character;
    anchor = {0, 0, 0, true, 0, 0};
    caret = {static_cast<int>(tops.size()) - 1, 1, 1, true, pdf::TextWorker::End, pdf::TextWorker::End};
    marked = true;
    started = true;
    WantText();
}

// The left button went down, `count` times in a row at the same place.
void PdfView::Press(int count, double x, double y, bool extend)
{
    if (!CanSelect() || tops.empty()) {
        return;
    }
    const Mark mark = PointAt(x, y, true);
    if (extend && started) {
        if (copyWaits || copying) {
            ClearSelection();
        }
        caret = mark;
        marked = true;
    } else {
        ClearSelection();
        // Click, word, line, and over again.
        const int turn = (count - 1) % 3;
        unit = turn == 0 ? Unit::Character : turn == 1 ? Unit::Word : Unit::Line;
        anchor = mark;
        caret = mark;
        marked = turn != 0;
        started = true;
    }
    pressed = true;
    emptyTold = false;
    pressX = x;
    pressY = y;
    WantText();
    PlaceMarks();
    canvas->queue_draw();
}

void PdfView::Drag(double x, double y)
{
    mouseX = x;
    mouseY = y;
    // A click that shakes a little is not a selection.
    if (!marked && !gtk_drag_check_threshold(static_cast<Gtk::Widget&>(*canvas).gobj(), static_cast<int>(pressX),
                                             static_cast<int>(pressY), static_cast<int>(x), static_cast<int>(y))) {
        return;
    }
    const bool outside = x < 0 || x >= viewWidth || y < 0 || y >= viewHeight;
    if (!outside) {
        dragTimer.disconnect();
    } else if (!dragTimer.connected()) {
        dragTimer = Glib::signal_timeout().connect([this]() { return DragStep(); }, kDragStep);
    }
    const Mark next = PointAt(x, y, true);
    if (marked && next.page == caret.page && next.x == caret.x && next.y == caret.y) {
        return;
    }
    marked = true;
    caret = next;
    WantText();
    PlaceMarks();
    SetTextCursor();
    canvas->queue_draw();
}

// Faster the farther outside the view the mouse is.
bool PdfView::DragStep()
{
    const auto step = [](double at, int size) {
        return static_cast<int>(at < 0 ? at / 3 - 2 : at >= size ? (at - size) / 3 + 2 : 0);
    };
    ScrollTo(scrollX + step(mouseX, viewWidth), scrollY + step(mouseY, viewHeight));
    Drag(mouseX, mouseY);
    return true;
}

// What the mouse selected can be pasted with the middle button, as from
// the Markdown reader.
void PdfView::Release()
{
    dragTimer.disconnect();
    if (!std::exchange(pressed, false)) {
        return;
    }
    const auto text = SelectedText(kMaxPrimary);
    if (text && !text->empty()) {
        canvas->get_primary_clipboard()->set_text(core::FromWide(*text));
    }
}

// An I-beam over text.
void PdfView::SetTextCursor()
{
    bool text = pressed && marked;
    if (!text && CanSelect()) {
        const Mark mark = mouseX >= 0 && mouseY >= 0 ? PointAt(mouseX, mouseY, false) : Mark{-1};
        if (mark.page != hoverPage) {
            hoverPage = mark.page;
            WantText();
        }
        const auto known = mark.page >= 0 ? worker->Text(mark.page) : nullptr;
        text = known && pdf::IsOnText(*known, mark.x, mark.y);
    }
    if (text != overText) {
        overText = text;
        canvas->set_cursor(text ? "text" : "default");
    }
}

// ===== Text: worker, find and copy =====

// Asks for the pages the selection needs now and the page under the mouse.
// The rest of a long selection is read when it is copied.
void PdfView::WantText()
{
    if (!CanSelect() || tops.empty()) {
        return;
    }
    std::vector<int> wanted;
    const auto want = [&](int page) {
        if (page >= 0 && std::find(wanted.begin(), wanted.end(), page) == wanted.end() && !worker->Text(page)) {
            wanted.push_back(page);
        }
    };
    if (marked) {
        want(caret.page);
        want(anchor.page);
        const auto [first, last] = VisiblePages();
        const auto [from, to] = std::minmax(anchor.page, caret.page);
        for (int page = std::max(first, from); page <= std::min(last, to); ++page) {
            want(page);
        }
    }
    want(hoverPage);
    if (wanted != wishes) {
        wishes = wanted;
        worker->Want(std::move(wanted));
    }
}

// Handles the text worker's answers.
void PdfView::PumpText()
{
    using Kind = pdf::TextWorker::Answer::Kind;
    if (!CanSelect()) {
        return;
    }
    for (const auto& answer : worker->Take()) {
        switch (answer.kind) {
        case Kind::Page: std::erase(wishes, answer.page); break;
        case Kind::Searching:
            searchTimer.disconnect();
            Notice("Searching page " + std::to_string(answer.page + 1) + " of " + std::to_string(tops.size()) +
                       "\u2026",
                   false);
            break;
        case Kind::Found:
            searchTimer.disconnect();
            findState = FindState::Found;
            ClearSelection();
            unit = Unit::Character;
            anchor = {answer.page, 0, 0, true, answer.range.start, answer.range.start};
            caret = {answer.page, 0, 0, true, answer.range.end, answer.range.end};
            marked = true;
            started = true;
            if (answer.wrapped && finding.from == PdfFind::From::Next) {
                Notice(finding.backwards ? "Continued from the end of the document."
                                         : "Continued from the start of the document.",
                       true);
            } else {
                Notice({}, true);
            }
            Reveal(answer.page, answer.range);
            break;
        case Kind::Missing:
            searchTimer.disconnect();
            findState = FindState::Missing;
            Notice("No match for \u201c" + core::FromWide(finding.text) + "\u201d." +
                       (answer.scans ? " Pages that are pictures, such as scans, cannot be searched." : ""),
                   true);
            break;
        case Kind::Copied:
            copying = false;
            if (answer.text.find_first_not_of(L'\n') == std::wstring::npos) {
                Notice("There is no text to copy.", true);
            } else {
                canvas->get_clipboard()->set_text(core::FromWide(answer.text));
                Notice("Copied.", true);
            }
            break;
        }
    }
    PlaceMarks();
    WantText();
    SetTextCursor();
    canvas->queue_draw();
}

PdfView::FindState PdfView::Find(PdfFind query, unsigned wait)
{
    finding = std::move(query);
    if (!CanSelect() || tops.empty()) {
        findWaits = state.phase == PdfState::Phase::Loading && pdf::CanFind(finding.text);
        findState = findWaits ? FindState::Searching : FindState::Idle;
        return findState;
    }
    if (!pdf::CanFind(finding.text)) {
        CancelFind();
        return findState;
    }
    findWaits = false;
    const bool backwards = finding.backwards;
    pdf::TextWorker::Place from{VisiblePages().first, 0};
    if (finding.from == PdfFind::From::Edge) {
        if (backwards) {
            from = {static_cast<int>(tops.size()) - 1, pdf::TextWorker::End};
        } else {
            from = {};
        }
    } else if (marked) {
        const bool end = !backwards && finding.from == PdfFind::From::Next;
        const int page = end ? std::max(anchor.page, caret.page) : std::min(anchor.page, caret.page);
        if (const auto range = Selected(page)) {
            from = {page, end ? range->end : range->start};
        }
    }
    findState = FindState::Searching;
    worker->Find({finding.text, finding.options, backwards, from});
    if (wait != 0) {
        worker->WaitFind(wait);
        PumpText();
    }
    searchTimer.disconnect();
    if (findState == FindState::Searching) {
        searchTimer = Glib::signal_timeout().connect(
            [this]() {
                Notice("Searching\u2026", false);
                return false;
            },
            kSearchQuiet);
    }
    return findState;
}

void PdfView::CancelFind()
{
    worker->CancelFind();
    searchTimer.disconnect();
    findWaits = false;
    findState = FindState::Idle;
    if (!copying) {
        Notice({}, true);
    }
}

void PdfView::Copy()
{
    if (!HasSelection()) {
        return;
    }
    if (!anchor.placed || !caret.placed) {
        copyWaits = true;
        return;
    }
    const auto [first, last] = std::minmax(anchor.page, caret.page);
    // The usual selection, on pages already read, is copied at once.
    if (last - first < kCopyAtOnce) {
        const auto text = SelectedText(static_cast<std::size_t>(-1));
        if (text && !text->empty()) {
            canvas->get_clipboard()->set_text(core::FromWide(*text));
            return;
        }
    }
    copying = true;
    worker->Copy({first, Selected(first)->start}, {last, Selected(last)->end});
    Notice("Reading the text to copy\u2026", false);
}

// Scrolls only when the match is not in view already.
void PdfView::Reveal(int page, pdf::TextRange range)
{
    const auto text = worker->Text(page);
    const auto areas = text ? pdf::MarkedAreas(*text, range) : std::vector<pdf::TextBox>{};
    if (areas.empty()) {
        GoToPage(page);
        return;
    }
    constexpr int kEdge = 24;
    const auto place = OnPage(page, areas.front());
    int x = scrollX;
    int y = scrollY;
    // The notice may cover the bottom of the view.
    if (place.get_y() < kEdge || place.get_y() + place.get_height() > viewHeight - 2 * kEdge) {
        y += place.get_y() - viewHeight / 3;
    }
    if (place.get_x() < kEdge || place.get_x() + place.get_width() > viewWidth - kEdge) {
        x += std::min(place.get_x() - kEdge, place.get_x() + (place.get_width() - viewWidth) / 2 + kEdge);
    }
    ScrollTo(x, y);
}

void PdfView::Notice(const Glib::ustring& words, bool brief)
{
    noticeTimer.disconnect();
    if (brief && !words.empty()) {
        noticeTimer = Glib::signal_timeout().connect(
            [this]() {
                Notice({}, true);
                return false;
            },
            kNoticeTime);
    }
    notice = words;
    canvas->queue_draw();
}

// ===== Painting =====

// A see-through blue over the characters, on dark pictures too. The areas
// are joined first, so lines that overlap are not tinted twice.
void PdfView::DrawSelection(const Glib::RefPtr<Gtk::Snapshot>& snapshot, int page)
{
    const auto range = SelectedRange(page);
    const auto text = range ? worker->Text(page) : nullptr;
    if (!text) {
        return;
    }
    auto region = Cairo::Region::create();
    for (const auto& box : pdf::MarkedAreas(*text, *range)) {
        const auto area = OnPage(page, box);
        region->do_union(Cairo::RectangleInt{area.get_x(), area.get_y(), area.get_width(), area.get_height()});
    }
    const Gdk::RGBA tint(0.0F, 120 / 255.0F, 215 / 255.0F, 95 / 255.0F);
    for (int i = 0; i < region->get_num_rectangles(); ++i) {
        const auto part = region->get_rectangle(i);
        snapshot->append_color(tint, Gdk::Rectangle(part.x, part.y, part.width, part.height));
    }
}

void PdfView::DrawNotice(const Glib::RefPtr<Gtk::Snapshot>& snapshot)
{
    constexpr int kPad = 10;
    const int room = std::min(560, viewWidth - 6 * kPad);
    if (notice.empty() || room <= 0) {
        return;
    }
    auto layout = canvas->create_pango_layout(notice);
    layout->set_wrap(Pango::WrapMode::WORD_CHAR);
    layout->set_alignment(Pango::Alignment::CENTER);
    int width = 0;
    int height = 0;
    layout->get_pixel_size(width, height);
    if (width > room) {
        layout->set_width(room * PANGO_SCALE);
        layout->get_pixel_size(width, height);
        width = room;
    }
    const int left = (viewWidth - width) / 2;
    const int top = viewHeight - height - 3 * kPad;
    const auto bounds = Bounds(left - 2 * kPad, top - kPad, width + 4 * kPad, height + 2 * kPad);
    GskRoundedRect box;
    gsk_rounded_rect_init_from_rect(&box, &bounds, kPad / 2.0F);
    gtk_snapshot_push_rounded_clip(snapshot->gobj(), &box);
    gtk_snapshot_append_color(snapshot->gobj(), background.gobj(), &bounds);
    gtk_snapshot_pop(snapshot->gobj());
    const float line[4] = {1, 1, 1, 1};
    const GdkRGBA edge[4] = {*border.gobj(), *border.gobj(), *border.gobj(), *border.gobj()};
    gtk_snapshot_append_border(snapshot->gobj(), &box, line, edge);
    snapshot->save();
    Translate(snapshot, left, top);
    snapshot->append_layout(layout, ink);
    snapshot->restore();
}

void PdfView::Draw(const Glib::RefPtr<Gtk::Snapshot>& snapshot)
{
    const int width = canvas->get_width();
    const int height = canvas->get_height();
    snapshot->append_color(background, Gdk::Rectangle(0, 0, width, height));
    if (!tops.empty()) {
        if (DeviceScale() != drawnScale) {
            // Moved to a screen with another scale.
            settle.disconnect();
            settle = Glib::signal_idle().connect([this]() {
                Schedule();
                Report();
                return false;
            });
        }
        const Gdk::RGBA white("white");
        const auto start = std::upper_bound(tops.begin(), tops.end(), scrollY) - tops.begin();
        for (auto i = static_cast<std::size_t>(std::max<std::ptrdiff_t>(0, start - 1)); i < tops.size(); ++i) {
            const int top = tops[i] - scrollY;
            if (top > height) {
                break;
            }
            const int left = PageLeft(static_cast<int>(i));
            // A thin frame with a soft offset shadow below and to the right.
            snapshot->append_color(border, Gdk::Rectangle(left + kShadow, top + kShadow, widths[i], heights[i]));
            snapshot->append_color(border, Gdk::Rectangle(left - 1, top - 1, widths[i] + 2, heights[i] + 2));
            snapshot->append_color(white, Gdk::Rectangle(left, top, widths[i], heights[i]));
            const auto found = cache.find(static_cast<int>(i));
            if (found != cache.end() && found->second.texture) {
                const auto bounds = Bounds(left, top, widths[i], heights[i]);
                // Pixel for pixel when the sizes match; otherwise, while a new
                // zoom renders, a smooth stretch of what there is.
                gtk_snapshot_append_scaled_texture(snapshot->gobj(), found->second.texture->gobj(),
                                                   GSK_SCALING_FILTER_LINEAR, &bounds);
            }
            DrawSelection(snapshot, static_cast<int>(i));
        }
        DrawNotice(snapshot);
        return;
    }
    if (state.phase == PdfState::Phase::Empty || width <= 64) {
        return;
    }
    const auto name = Glib::filename_display_basename(path.string());
    auto layout = canvas->create_pango_layout(state.phase == PdfState::Phase::Loading
                                                  ? "Opening " + name + "\u2026"
                                                  : "Cannot show " + name + "\n\n" + state.message);
    layout->set_width((width - 64) * PANGO_SCALE);
    layout->set_wrap(Pango::WrapMode::WORD_CHAR);
    layout->set_alignment(Pango::Alignment::CENTER);
    int textWidth = 0;
    int textHeight = 0;
    layout->get_pixel_size(textWidth, textHeight);
    snapshot->save();
    Translate(snapshot, 32, std::max(0, (height - textHeight) / 2));
    snapshot->append_layout(layout, ink);
    snapshot->restore();
}

} // namespace xmr
