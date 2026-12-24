/************************************************************************
 *
 *  xmr - Pictures of an EPUB Book
 *
 *  FILE:      BookPictures.h
 *
 *  PURPOSE:   The pictures inside one open book. A book can hold hundreds
 *             of large pictures, so opening it only reads their sizes; a
 *             picture is decoded when it comes into view, and the ones
 *             used last are kept.
 *
 *  Update:    2026.12 Created for xmr
 *
 ************************************************************************/

#pragma once

#include "core/Epub.h"

#include <gtkmm.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace xmr {

class BookPictures {
public:
    struct Size {
        int width = 0;
        int height = 0;
    };

    explicit BookPictures(std::shared_ptr<const epub::Book> book);

    // The picture an image target ("epub-picture:N") names.
    std::optional<std::size_t> Find(const std::string& target) const;

    // Its size in pixels, shrunk to `kMaxPixels` on a side; nothing when it
    // is missing or in a format gdk-pixbuf cannot decode.
    std::optional<Size> SizeOf(std::size_t index);

    // Decoded at that size, null when it is damaged.
    Glib::RefPtr<Gdk::Pixbuf> Pixbuf(std::size_t index);
    Glib::RefPtr<Gdk::Texture> Texture(std::size_t index);

private:
    struct Decoded {
        std::size_t index = 0;
        std::size_t bytes = 0;
        Glib::RefPtr<Gdk::Pixbuf> pixbuf;
        Glib::RefPtr<Gdk::Texture> texture;
    };

    const Decoded& Get(std::size_t index);

    std::shared_ptr<const epub::Book> book_;
    std::vector<std::optional<Size>> sizes_;   // 0 x 0 for one that cannot be shown
    std::list<Decoded> decoded_;               // most recently used first
    std::size_t bytes_ = 0;
};

} // namespace xmr
