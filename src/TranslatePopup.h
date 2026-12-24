/************************************************************************
 *
 *  xmr - Translation Popup
 *
 *  FILE:      TranslatePopup.h
 *
 *  PURPOSE:   The small window that shows a dictionary translation next to
 *             a word of the reader: each word in large type (simplified)
 *             with its pinyin, then its senses. It never takes the focus
 *             or the mouse, so reading and selecting go on underneath.
 *             Port of WinMR src/translatepopup.h; the colours come from
 *             the window's style sheet (popover.translation).
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#pragma once

#include "core/Dictionary.h"

#include <gtkmm.h>

#include <cstddef>
#include <string>

namespace xmr {

class TranslatePopup {
public:
    // `parent` must place popovers itself, as a Gtk::Box does, and outlive
    // the popup.
    explicit TranslatePopup(Gtk::Widget& parent);
    ~TranslatePopup();
    TranslatePopup(const TranslatePopup&) = delete;
    TranslatePopup& operator=(const TranslatePopup&) = delete;

    // Shows `translation` below `word` (in the parent's coordinates), or
    // above it when there is no room below. `note` is an extra muted line
    // ("eating → eat", or why there is nothing to show). Entries that do not
    // fit on the screen are left out and counted as "+N more".
    void Show(const dictionary::Translation& translation, const std::string& note, const Gdk::Rectangle& word);
    void Hide();
    bool Visible() const { return popover.get_visible(); }

private:
    void Fill(const dictionary::Translation& translation, std::size_t count, const std::string& note);
    int Room(const Gdk::Rectangle& word);
    int Height();

    Gtk::Popover popover;
    Gtk::ScrolledWindow frame;
};

} // namespace xmr
