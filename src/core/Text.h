/************************************************************************
 *
 *  xmr - Wide Text
 *
 *  FILE:      Text.h
 *
 *  PURPOSE:   Text as one wchar_t per character, for the code that
 *             looks at characters by position. Here wchar_t holds a
 *             whole code point, so there are no surrogates.
 *
 *  Update:    2026.12 Created for xmr
 *
 ************************************************************************/

#pragma once

#include <string>
#include <string_view>

namespace xmr::core {

static_assert(sizeof(wchar_t) == 4);

// Bytes that are not UTF-8 become U+FFFD.
std::wstring ToWide(std::string_view text);
std::string FromWide(std::wstring_view text);

// Lower case, in any script, for comparing names.
std::string FoldCase(std::string_view text);

// One HTML character reference, "&amp;" or "&#160;" with the & and ;.
// Unknown names are returned as written.
std::string DecodeHtmlEntity(std::string_view entity);

} // namespace xmr::core
