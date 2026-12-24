/************************************************************************
 *
 *  xmr - PDF Text
 *
 *  FILE:      PdfText.cpp
 *
 *  PURPOSE:   See PdfText.h.
 *
 *  Update:    2026.12 Created for xmr, port of WinMR
 *
 ************************************************************************/

#include "core/PdfText.h"

#include <glib.h>

#include <algorithm>
#include <limits>

namespace xmr::pdf {
namespace {

gunichar Code(wchar_t c) { return static_cast<gunichar>(c); }

bool IsBlank(wchar_t c)
{
    return c == L' ' || c == L'\n' || c == L'\t' || c == L'\r' || c == 0xA0 || c == 0x3000 ||
           (c >= 0x2000 && c <= 0x200B);
}

// Written without spaces between words.
bool IsIdeographic(wchar_t c)
{
    return (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF) ||
           (c >= 0x20000 && c <= 0x3FFFF);
}

bool IsWordCharacter(wchar_t c) { return c == L'_' || g_unichar_isalnum(Code(c)) != FALSE; }

// What Fold does besides taking characters apart and joining lines.
struct FoldOptions {
    bool lower = false;         // letters become lower case
    bool plain = false;         // dashes and quotes become ASCII
    bool keepHyphens = false;   // of words divided at the end of a line
};

wchar_t Plain(wchar_t c)
{
    if ((c >= 0x2010 && c <= 0x2015) || c == 0x2212) {
        return L'-';
    }
    if (c == 0x2018 || c == 0x2019) {
        return L'\'';
    }
    if (c == 0x201C || c == 0x201D) {
        return L'"';
    }
    return c;
}

/*****************************************************************************
 * Fold
 *
 * Text made comparable, with the range in the original each character came
 * from. Characters are taken apart, so an accent can be left out and a
 * ligature becomes its letters. With neither `plain` nor `lower` this is
 * the text for the dictionary, which keeps Latin accents.
 *
 *****************************************************************************/
ReadableText Fold(std::wstring_view source, FoldOptions options)
{
    ReadableText out;
    out.text.reserve(source.size());
    const auto put = [&](wchar_t c, std::size_t start, std::size_t end) {
        out.text += c;
        out.starts.push_back(static_cast<std::uint32_t>(start));
        out.ends.push_back(static_cast<std::uint32_t>(end));
    };
    bool space = false;
    std::size_t spaceAt = 0;
    for (std::size_t i = 0; i < source.size(); ++i) {
        const wchar_t c = source[i];
        if (IsBlank(c)) {
            if (!space) {
                spaceAt = i;
            }
            space = true;
            continue;
        }
        // A word divided at the end of a line.
        if ((c == L'-' || c == 0x2010 || c == 0xAD) && i > 0 && i + 2 < source.size() && source[i + 1] == L'\n' &&
            g_unichar_isalpha(Code(source[i - 1])) && g_unichar_islower(Code(source[i + 2]))) {
            if (options.keepHyphens) {
                put(L'-', i, i + 1);
            }
            ++i;
            continue;
        }
        gunichar pieces[G_UNICHAR_MAX_DECOMPOSITION_LENGTH] = {Code(c)};
        std::size_t count = 1;
        const bool whole = c < 0x80 || (c >= 0x4E00 && c <= 0x9FFF) || (!options.plain && c < 0x250);
        if (!whole) {
            count = std::min<std::size_t>(g_unichar_fully_decompose(Code(c), TRUE, pieces, std::size(pieces)),
                                          std::size(pieces));
        }
        for (std::size_t k = 0; k < count; ++k) {
            auto piece = static_cast<wchar_t>(pieces[k]);
            if (options.plain) {
                piece = Plain(piece);
            } else if (piece == 0x2010) {
                piece = L'-';
            }
            if ((piece >= 0x0300 && piece <= 0x036F) || piece == 0xAD || (piece >= 0x200B && piece <= 0x200F)) {
                continue;
            }
            if (space) {
                if (!out.text.empty() && !(IsIdeographic(out.text.back()) && IsIdeographic(piece))) {
                    put(L' ', spaceAt, i);
                }
                space = false;
            }
            put(options.lower ? static_cast<wchar_t>(g_unichar_tolower(Code(piece))) : piece, i, i + 1);
        }
    }
    return out;
}

} // namespace

// ===== Finding =====

std::size_t ReadableText::Find(std::size_t at) const
{
    return static_cast<std::size_t>(std::upper_bound(ends.begin(), ends.end(), at) - ends.begin());
}

ReadableText MakeReadable(std::wstring_view source, bool keepHyphens)
{
    return Fold(source, {false, false, keepHyphens});
}

bool CanFind(std::wstring_view query)
{
    return !Fold(query, {false, true, false}).text.empty();
}

std::vector<TextRange> FindInText(std::wstring_view text, std::wstring_view query, FindOptions options)
{
    std::vector<TextRange> found;
    const FoldOptions folding{!options.matchCase, true, false};
    const auto wanted = Fold(query, folding).text;
    if (wanted.empty() || text.empty()) {
        return found;
    }
    const auto page = Fold(text, folding);
    for (auto at = page.text.find(wanted); at != std::wstring::npos;) {
        const auto end = at + wanted.size();
        bool good = true;
        if (end < page.text.size()) {
            // Not the first half of a character that was taken apart: a kana
            // with its voicing mark, or a Hangul syllable with more letters.
            const wchar_t next = page.text[end];
            good = next != 0x3099 && next != 0x309A && !(next >= 0x1160 && next <= 0x11FF);
            if (options.wholeWords && IsWordCharacter(next) && IsWordCharacter(wanted.back()) &&
                !IsIdeographic(next)) {
                good = false;
            }
        }
        if (options.wholeWords && at > 0 && IsWordCharacter(page.text[at - 1]) && IsWordCharacter(wanted.front()) &&
            !IsIdeographic(page.text[at - 1])) {
            good = false;
        }
        if (good) {
            found.push_back({page.starts[at], page.ends[end - 1]});
        }
        at = page.text.find(wanted, good ? end : at + 1);
    }
    return found;
}

// ===== Selecting =====

bool IsOnText(const PageText& text, double x, double y)
{
    const double px = x * 65535;
    const double py = y * 65535;
    return std::any_of(text.boxes.begin(), text.boxes.end(), [&](const TextBox& box) {
        return !box.Empty() && px >= box.left && px <= box.right && py >= box.top && py <= box.bottom;
    });
}

std::size_t NearestCharacter(const PageText& text, double x, double y, double aspect)
{
    const double px = x * 65535;
    const double py = y * 65535;
    std::size_t best = text.text.size();
    double nearest = std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < text.boxes.size(); ++i) {
        const auto& box = text.boxes[i];
        if (box.Empty()) {
            continue;
        }
        const double dx = std::max({box.left - px, px - box.right, 0.0});
        const double dy = std::max({box.top - py, py - box.bottom, 0.0}) * aspect;
        // The line at the height of the mouse goes before a nearer one above
        // or below it.
        const double distance = dx + dy * 4;
        if (distance < nearest) {
            nearest = distance;
            best = i;
        }
    }
    return best;
}

std::size_t NearestGap(const PageText& text, double x, double y, double aspect)
{
    const auto index = NearestCharacter(text, x, y, aspect);
    if (index >= text.boxes.size()) {
        return index;
    }
    const auto& box = text.boxes[index];
    const double cx = (box.left + box.right) / 2.0;
    const double cy = (box.top + box.bottom) / 2.0;
    // Which way the line runs, from a neighbour on it.
    double dx = 1;
    double dy = 0;
    const auto toward = [&](std::size_t other, double sign) {
        if (other >= text.boxes.size() || text.boxes[other].Empty()) {
            return false;
        }
        const auto& next = text.boxes[other];
        dx = ((next.left + next.right) / 2.0 - cx) * sign;
        dy = ((next.top + next.bottom) / 2.0 - cy) * sign * aspect;
        return dx != 0 || dy != 0;
    };
    if (!toward(index + 1, 1) && !toward(index - 1, -1)) {
        dx = 1;
        dy = 0;
    }
    const bool after = (x * 65535 - cx) * dx + (y * 65535 - cy) * aspect * dy > 0;
    return index + (after ? 1 : 0);
}

TextRange WordAt(const PageText& text, std::size_t index)
{
    const auto& s = text.text;
    if (index >= s.size()) {
        return {s.size(), s.size()};
    }
    const auto inWord = [](wchar_t c) {
        return !IsBlank(c) && !IsIdeographic(c) &&
               (IsWordCharacter(c) || g_unichar_ismark(Code(c)) || c == L'\'' || c == 0x2019 || c == 0xAD);
    };
    std::size_t start = index;
    std::size_t end = index + 1;
    // No word list here, so Chinese and Japanese select one character.
    if (!inWord(s[index])) {
        return {start, end};
    }
    while (start > 0 && inWord(s[start - 1])) {
        --start;
    }
    while (end < s.size() && inWord(s[end])) {
        ++end;
    }
    return {start, end};
}

TextRange LineAt(const PageText& text, std::size_t index)
{
    const auto& s = text.text;
    if (index >= s.size()) {
        return {s.size(), s.size()};
    }
    const auto before = index != 0 ? s.rfind(L'\n', index - 1) : std::wstring::npos;
    const auto after = s.find(L'\n', index);
    return {before == std::wstring::npos ? 0 : before + 1, after == std::wstring::npos ? s.size() : after};
}

std::vector<TextBox> MarkedAreas(const PageText& text, TextRange range)
{
    std::vector<TextBox> areas;
    bool joined = false;
    const auto end = std::min(range.end, text.boxes.size());
    for (std::size_t i = range.start; i < end; ++i) {
        if (text.text[i] == L'\n') {
            joined = false;
            continue;
        }
        const auto& box = text.boxes[i];
        if (box.Empty()) {
            continue;
        }
        if (joined) {
            auto& last = areas.back();
            const auto shared = [](int a0, int a1, int b0, int b1) {
                return (std::min(a1, b1) - std::max(a0, b0)) * 2 >= std::min(a1 - a0, b1 - b0);
            };
            if (shared(last.top, last.bottom, box.top, box.bottom) ||
                shared(last.left, last.right, box.left, box.right)) {
                last = {std::min(last.left, box.left), std::min(last.top, box.top), std::max(last.right, box.right),
                        std::max(last.bottom, box.bottom)};
                continue;
            }
        }
        areas.push_back(box);
        joined = true;
    }
    return areas;
}

} // namespace xmr::pdf
