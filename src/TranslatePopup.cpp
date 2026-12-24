/************************************************************************
 *
 *  xmr - Translation Popup
 *
 *  FILE:      TranslatePopup.cpp
 *
 *  PURPOSE:   See TranslatePopup.h.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#include "TranslatePopup.h"

#include "core/Text.h"

#include <algorithm>

namespace xmr {
namespace {

constexpr std::size_t kMaxSenses = 400;   // characters of senses shown per word
constexpr int kLineChars = 60;            // about WinMR's 440 pixels
constexpr int kPanels = 80;               // height left for the desktop's panels
constexpr int kPadding = 32;              // height of the popover around its contents, at most
constexpr int kMinimumRoom = 120;

Gtk::Label* AddLabel(Gtk::Box& box, const std::string& text, const char* style, bool wrap)
{
    auto* label = Gtk::make_managed<Gtk::Label>(text);
    label->add_css_class(style);
    label->set_xalign(0.0F);
    if (wrap) {
        label->set_wrap(true);
        label->set_wrap_mode(Pango::WrapMode::WORD_CHAR);
        label->set_max_width_chars(kLineChars);
    } else {
        label->set_ellipsize(Pango::EllipsizeMode::END);
        label->set_max_width_chars(kLineChars / 2);
        label->set_valign(Gtk::Align::BASELINE_FILL);
    }
    box.append(*label);
    return label;
}

} // namespace

TranslatePopup::TranslatePopup(Gtk::Widget& parent)
{
    popover.add_css_class("translation");
    popover.set_autohide(false);
    popover.set_has_arrow(false);
    popover.set_can_focus(false);
    popover.set_can_target(false);
    popover.set_position(Gtk::PositionType::BOTTOM);
    popover.set_halign(Gtk::Align::START);
    // GTK hides a popover at once when the desktop grants it less than its
    // minimum height. In a scrolled window it is cut short instead.
    frame.set_policy(Gtk::PolicyType::NEVER, Gtk::PolicyType::EXTERNAL);
    frame.set_propagate_natural_width(true);
    frame.set_propagate_natural_height(true);
    popover.set_child(frame);
    popover.set_parent(parent);
}

TranslatePopup::~TranslatePopup()
{
    popover.unparent();
}

// The height the popup can have above or below `word`. Wayland does not tell
// where the window is: there is room up to the window's own edges, and on one
// side of the word at least half of the screen.
int TranslatePopup::Room(const Gdk::Rectangle& word)
{
    auto* parent = popover.get_parent();
    int room = std::max(word.get_y(), parent->get_height() - word.get_y() - word.get_height());
    auto* native = parent->get_native();
    const auto surface = native != nullptr ? native->get_surface() : nullptr;
    const auto monitor = surface ? surface->get_display()->get_monitor_at_surface(surface) : nullptr;
    if (monitor) {
        Gdk::Rectangle screen;
        monitor->get_geometry(screen);
        room = std::max(room, (screen.get_height() - kPanels - word.get_height()) / 2);
    }
    return std::max(room, kMinimumRoom);
}

// Of the contents: a hidden popover itself measures as nothing.
int TranslatePopup::Height()
{
    int minimum = 0;
    int width = 0;
    int height = 0;
    int baseline = 0;
    frame.measure(Gtk::Orientation::HORIZONTAL, -1, minimum, width, baseline, baseline);
    frame.measure(Gtk::Orientation::VERTICAL, width, minimum, height, baseline, baseline);
    return height + kPadding;
}

void TranslatePopup::Show(const dictionary::Translation& translation, const std::string& note,
                          const Gdk::Rectangle& word)
{
    const int room = Room(word);
    auto count = translation.words.size();
    Fill(translation, count, note);
    while (count > 1 && Height() > room) {
        Fill(translation, --count, note);
    }
    popover.set_pointing_to(word);
    popover.popup();
}

// The first `count` words of `translation`.
void TranslatePopup::Fill(const dictionary::Translation& translation, std::size_t count, const std::string& note)
{
    auto* box = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::VERTICAL, 2);
    for (std::size_t i = 0; i < count; ++i) {
        const auto& entry = translation.words[i];
        if (i > 0) {
            auto* rule = Gtk::make_managed<Gtk::Separator>(Gtk::Orientation::HORIZONTAL);
            rule->set_margin_top(3);
            rule->set_margin_bottom(3);
            box->append(*rule);
        }
        auto* head = Gtk::make_managed<Gtk::Box>(Gtk::Orientation::HORIZONTAL, 10);
        AddLabel(*head, core::FromWide(entry.headword), "headword", false);
        if (!entry.pinyin.empty()) {
            AddLabel(*head, core::FromWide(entry.pinyin), "pinyin", false);
        }
        box->append(*head);
        std::wstring senses;
        for (const auto& sense : entry.senses) {
            if (!senses.empty()) {
                senses += L"  \u2022  ";
            }
            senses += sense;
        }
        if (senses.size() > kMaxSenses) {
            senses = senses.substr(0, kMaxSenses) + L"\u2026";
        }
        AddLabel(*box, core::FromWide(senses), "senses", true);
    }
    std::string footer = note;
    const auto more = translation.more + (translation.words.size() - count);
    if (more > 0) {
        footer += (footer.empty() ? "+" : "\n+") + std::to_string(more) + " more";
    }
    if (!footer.empty()) {
        AddLabel(*box, footer, "note", true);
    }
    frame.set_child(*box);
}

void TranslatePopup::Hide()
{
    if (Visible()) {
        popover.popdown();
    }
}

} // namespace xmr
