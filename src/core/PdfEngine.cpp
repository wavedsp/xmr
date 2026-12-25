/************************************************************************
 *
 *  xmr - PDF Engine
 *
 *  FILE:      PdfEngine.cpp
 *
 *  PURPOSE:   See PdfEngine.h.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#include "core/PdfEngine.h"

#include "core/PdfTitle.h"
#include "core/Text.h"

#include <cairo.h>
#include <poppler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace xmr::pdf {
namespace {

struct Unref {
    void operator()(gpointer object) const { g_object_unref(object); }
};
struct Destroy {
    void operator()(cairo_t* context) const { cairo_destroy(context); }
    void operator()(cairo_surface_t* surface) const { cairo_surface_destroy(surface); }
};
struct UnrefBytes {
    void operator()(GBytes* bytes) const { g_bytes_unref(bytes); }
};
struct DestroyTree {
    void operator()(GTree* tree) const { g_tree_destroy(tree); }
};
using PagePointer = std::unique_ptr<PopplerPage, Unref>;

// The title on one line, without control characters.
std::string Collapse(const char* title)
{
    std::string result;
    bool space = false;
    for (const char* at = title != nullptr ? title : ""; *at != '\0'; ++at) {
        const auto byte = static_cast<unsigned char>(*at);
        if (byte <= ' ' || byte == 0x7f) {
            space = !result.empty();
            continue;
        }
        if (space) {
            result += ' ';
        }
        space = false;
        result += *at;
    }
    return result;
}

class PopplerFile final : public Document {
public:
    explicit PopplerFile(std::vector<std::uint8_t> bytes)
    {
        auto* owned = new std::vector<std::uint8_t>(std::move(bytes));
        data.reset(g_bytes_new_with_free_func(
            owned->data(), owned->size(), [](gpointer pointer) { delete static_cast<std::vector<std::uint8_t>*>(pointer); },
            owned));
        GError* error = nullptr;
        document.reset(poppler_document_new_from_bytes(data.get(), nullptr, &error));
        if (!document) {
            const bool locked = g_error_matches(error, POPPLER_ERROR, POPPLER_ERROR_ENCRYPTED);
            g_clear_error(&error);
            if (locked) {
                throw Error(Problem::Password, PasswordMessage);
            }
            throw Error(Problem::Damaged, "The file is damaged or is not a PDF.");
        }
        const int count = poppler_document_get_n_pages(document.get());
        if (count <= 0) {
            throw Error(Problem::Damaged, "The PDF has no pages it can show.");
        }
        pages.reserve(static_cast<std::size_t>(count));
        for (int index = 0; index < count; ++index) {
            PageSize size;
            if (const PagePointer page{poppler_document_get_page(document.get(), index)}) {
                poppler_page_get_size(page.get(), &size.width, &size.height);
            }
            // A page that cannot be read keeps its place, as a blank sheet.
            if (!(size.width > 0 && size.height > 0)) {
                size = {612, 792};
            }
            pages.push_back(size);
        }
    }

    Bitmap Render(int index, int width, int height) override
    {
        const PagePointer page{poppler_document_get_page(document.get(), index)};
        if (!page || width <= 0 || height <= 0) {
            throw std::runtime_error("The page cannot be drawn.");
        }
        const std::unique_ptr<cairo_surface_t, Destroy> surface{
            cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height)};
        const std::unique_ptr<cairo_t, Destroy> context{cairo_create(surface.get())};
        const auto& size = pages.at(static_cast<std::size_t>(index));
        cairo_set_source_rgb(context.get(), 1, 1, 1);
        cairo_paint(context.get());
        cairo_scale(context.get(), width / size.width, height / size.height);
        poppler_page_render(page.get(), context.get());
        cairo_surface_flush(surface.get());
        if (cairo_status(context.get()) != CAIRO_STATUS_SUCCESS ||
            cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS) {
            throw std::runtime_error("The page cannot be drawn.");
        }
        Bitmap bitmap;
        bitmap.width = width;
        bitmap.height = height;
        const auto row = static_cast<std::size_t>(width) * 4;
        bitmap.pixels.resize(row * static_cast<std::size_t>(height));
        const auto* source = cairo_image_surface_get_data(surface.get());
        const int stride = cairo_image_surface_get_stride(surface.get());
        for (int y = 0; y < height; ++y) {
            std::memcpy(bitmap.pixels.data() + static_cast<std::size_t>(y) * row,
                        source + static_cast<std::ptrdiff_t>(y) * stride, row);
        }
        return bitmap;
    }

    std::vector<OutlineItem> Outline() override
    {
        std::vector<OutlineItem> items;
        if (PopplerIndexIter* iterator = poppler_index_iter_new(document.get())) {
            Collect(iterator, 1, items);
            poppler_index_iter_free(iterator);
        }
        RepairTitles(items);
        return items;
    }

    PageText Text(int index) override
    {
        PageText result;
        const PagePointer page{poppler_document_get_page(document.get(), index)};
        if (!page) {
            return result;
        }
        if (char* text = poppler_page_get_text(page.get())) {
            result.text = core::ToWide(text);
            g_free(text);
        }
        // One rectangle for each character of the text, from the top left.
        PopplerRectangle* areas = nullptr;
        guint count = 0;
        poppler_page_get_text_layout(page.get(), &areas, &count);
        const auto& size = pages.at(static_cast<std::size_t>(index));
        const auto unit = [](double at, double whole) {
            return static_cast<std::uint16_t>(std::lround(std::clamp(at / whole, 0.0, 1.0) * 65535));
        };
        result.boxes.resize(result.text.size());
        bool blank = true;
        for (std::size_t i = 0; i < result.text.size(); ++i) {
            auto& c = result.text[i];
            if (c != L'\n' && (c < L' ' || c == 0x7f)) {
                c = L' ';
            }
            if (c == L'\n' || g_unichar_isspace(static_cast<gunichar>(c))) {
                continue;
            }
            blank = false;
            if (i < count) {
                const auto& area = areas[i];
                result.boxes[i] = {unit(std::min(area.x1, area.x2), size.width),
                                   unit(std::min(area.y1, area.y2), size.height),
                                   unit(std::max(area.x1, area.x2), size.width),
                                   unit(std::max(area.y1, area.y2), size.height)};
            }
        }
        g_free(areas);
        if (blank) {
            result.text.clear();
            result.boxes.clear();
            GList* pictures = poppler_page_get_image_mapping(page.get());
            result.scanned = pictures != nullptr;
            poppler_page_free_image_mapping(pictures);
        }
        return result;
    }

private:
    std::unique_ptr<GBytes, UnrefBytes> data;
    std::unique_ptr<PopplerDocument, Unref> document;
    mutable std::unique_ptr<GTree, DestroyTree> names;

    // The 1-based page of a named destination, 0 when there is none.
    int NamedPage(const char* name) const
    {
        if (PopplerDest* found = poppler_document_find_dest(document.get(), name)) {
            const int page = found->page_num;
            poppler_dest_free(found);
            return page;
        }
        // The lookup skips the name tree of a file that also has the older
        // dictionary of destinations; the list of all names has both.
        if (!names) {
            names.reset(poppler_document_create_dests_tree(document.get()));
        }
        const auto* found =
            names ? static_cast<const PopplerDest*>(g_tree_lookup(names.get(), name)) : nullptr;
        return found != nullptr ? found->page_num : 0;
    }

    int Target(const PopplerAction& action) const
    {
        if (action.type != POPPLER_ACTION_GOTO_DEST || action.goto_dest.dest == nullptr) {
            return -1;
        }
        const PopplerDest* dest = action.goto_dest.dest;
        int page = dest->page_num;
        if (dest->type == POPPLER_DEST_NAMED && dest->named_dest != nullptr) {
            page = NamedPage(dest->named_dest);
        }
        return page >= 1 && page <= static_cast<int>(pages.size()) ? page - 1 : -1;
    }

    // Chinese titles that some PDF writers damaged; see PdfTitle.h.
    void RepairTitles(std::vector<OutlineItem>& items) const
    {
        // Bytes from E0 start the characters from U+0800 in UTF-8.
        if (std::none_of(items.begin(), items.end(), [](const OutlineItem& item) {
                return std::any_of(item.title.begin(), item.title.end(),
                                   [](char c) { return static_cast<unsigned char>(c) >= 0xe0; });
            })) {
            return;
        }
        gsize size = 0;
        const auto* bytes = static_cast<const char*>(g_bytes_get_data(data.get(), &size));
        const auto repairs = FindTitleRepairs({bytes, size});
        for (auto& item : items) {
            const auto found = repairs.find(TitleKey(item.title.c_str()));
            if (found == repairs.end()) {
                continue;
            }
            if (auto title = Collapse(found->second.c_str()); !title.empty()) {
                item.title = std::move(title);
            }
        }
    }

    void Collect(PopplerIndexIter* iterator, unsigned level, std::vector<OutlineItem>& items) const
    {
        do {
            if (items.size() >= MaxOutlineItems) {
                return;
            }
            unsigned childLevel = level;
            if (PopplerAction* action = poppler_index_iter_get_action(iterator)) {
                auto title = Collapse(action->any.title);
                if (!title.empty()) {
                    items.push_back({std::move(title), level, Target(*action)});
                    ++childLevel;
                }
                poppler_action_free(action);
            }
            if (childLevel > MaxOutlineDepth) {
                continue;
            }
            if (PopplerIndexIter* child = poppler_index_iter_get_child(iterator)) {
                Collect(child, childLevel, items);
                poppler_index_iter_free(child);
            }
        } while (poppler_index_iter_next(iterator) != FALSE);
    }
};

} // namespace

std::unique_ptr<Document> OpenDocument(std::vector<std::uint8_t> bytes)
{
    return std::make_unique<PopplerFile>(std::move(bytes));
}

bool HasPdfExtension(const std::filesystem::path& path)
{
    const auto extension = path.extension().string();
    return g_ascii_strcasecmp(extension.c_str(), ".pdf") == 0;
}

bool HasPdfSignature(std::string_view head)
{
    head = head.substr(0, 1024);
    constexpr std::string_view mark = "%PDF-";
    for (auto at = head.find(mark); at != std::string_view::npos; at = head.find(mark, at + 1)) {
        const bool lineStart = at == 0 || head[at - 1] == '\n' || head[at - 1] == '\r';
        const auto version = at + mark.size();
        if (lineStart && version < head.size() && head[version] >= '0' && head[version] <= '9') {
            return true;
        }
    }
    return false;
}

bool IsPdfFile(const std::filesystem::path& path)
{
    if (HasPdfExtension(path)) {
        return true;
    }
    std::ifstream input(path, std::ios::binary);
    char head[1024];
    input.read(head, sizeof head);
    return HasPdfSignature({head, static_cast<std::size_t>(input.gcount())});
}

std::vector<std::uint8_t> ReadPdfFile(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        throw Error(Problem::Unreadable, "The file cannot be opened.");
    }
    if (size > MaxPdfBytes) {
        throw Error(Problem::TooLarge, "The PDF is larger than 512 MB.");
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw Error(Problem::Unreadable, "The file cannot be opened.");
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
        throw Error(Problem::Unreadable, "The file cannot be read.");
    }
    return bytes;
}

} // namespace xmr::pdf
