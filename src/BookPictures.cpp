/************************************************************************
 *
 *  xmr - Pictures of an EPUB Book
 *
 *  FILE:      BookPictures.cpp
 *
 *  PURPOSE:   See BookPictures.h.
 *
 *  Update:    2026.12 Created for xmr
 *
 ************************************************************************/

#include "BookPictures.h"

#include <algorithm>
#include <charconv>
#include <cmath>

namespace xmr {
namespace {

constexpr int kMaxPixels = 2000;
constexpr std::size_t kCacheBytes = 128U * 1024U * 1024U;

BookPictures::Size Shrunk(int width, int height)
{
    const int longest = std::max(width, height);
    if (longest <= kMaxPixels) {
        return {width, height};
    }
    const double scale = static_cast<double>(kMaxPixels) / longest;
    return {std::max(1, static_cast<int>(std::lround(width * scale))),
            std::max(1, static_cast<int>(std::lround(height * scale)))};
}

} // namespace

BookPictures::BookPictures(std::shared_ptr<const epub::Book> book)
    : book_(std::move(book))
    , sizes_(book_->pictures.size())
{
}

std::optional<std::size_t> BookPictures::Find(const std::string& target) const
{
    if (!target.starts_with(epub::PicturePrefix)) {
        return std::nullopt;
    }
    std::size_t index = 0;
    const char* first = target.data() + epub::PicturePrefix.size();
    const char* last = target.data() + target.size();
    const auto [end, error] = std::from_chars(first, last, index);
    if (error != std::errc() || end != last || index >= sizes_.size()) {
        return std::nullopt;
    }
    return index;
}

std::optional<BookPictures::Size> BookPictures::SizeOf(std::size_t index)
{
    auto& size = sizes_[index];
    if (!size) {
        size = Size{};
        const auto bytes = book_->Picture(index);
        auto loader = Gdk::PixbufLoader::create();
        loader->signal_size_prepared().connect([&size](int width, int height) {
            if (width > 0 && height > 0) {
                size = Shrunk(width, height);
            }
        });
        try {
            // The header is enough.
            constexpr std::size_t kStep = 16384;
            for (std::size_t at = 0; at < bytes.size() && size->width == 0; at += kStep) {
                loader->write(bytes.data() + at, std::min(kStep, bytes.size() - at));
            }
        } catch (const Glib::Error&) {
        }
        try {
            // Formats without incremental loading decode only here; for the
            // rest this reports the missing remainder.
            loader->close();
        } catch (const Glib::Error&) {
        }
    }
    return size->width > 0 ? size : std::nullopt;
}

const BookPictures::Decoded& BookPictures::Get(std::size_t index)
{
    const auto found = std::find_if(decoded_.begin(), decoded_.end(),
                                    [index](const Decoded& entry) { return entry.index == index; });
    if (found != decoded_.end()) {
        decoded_.splice(decoded_.begin(), decoded_, found);
        return decoded_.front();
    }
    Decoded entry;
    entry.index = index;
    if (const auto size = SizeOf(index)) {
        try {
            const auto bytes = book_->Picture(index);
            auto loader = Gdk::PixbufLoader::create();
            loader->set_size(size->width, size->height);
            loader->write(bytes.data(), bytes.size());
            loader->close();
            entry.pixbuf = loader->get_pixbuf();
        } catch (const Glib::Error&) {
        }
        if (entry.pixbuf) {
            entry.texture = Gdk::Texture::create_for_pixbuf(entry.pixbuf);
            entry.bytes = static_cast<std::size_t>(entry.pixbuf->get_rowstride()) *
                          static_cast<std::size_t>(entry.pixbuf->get_height());
        }
    }
    bytes_ += entry.bytes;
    decoded_.push_front(std::move(entry));
    while (bytes_ > kCacheBytes && decoded_.size() > 1) {
        bytes_ -= decoded_.back().bytes;
        decoded_.pop_back();
    }
    return decoded_.front();
}

Glib::RefPtr<Gdk::Pixbuf> BookPictures::Pixbuf(std::size_t index)
{
    return Get(index).pixbuf;
}

Glib::RefPtr<Gdk::Texture> BookPictures::Texture(std::size_t index)
{
    return Get(index).texture;
}

} // namespace xmr
