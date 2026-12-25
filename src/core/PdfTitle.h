/************************************************************************
 *
 *  xmr - PDF Bookmark Titles
 *
 *  FILE:      PdfTitle.h
 *
 *  PURPOSE:   Repairs PDF bookmark titles that lost a byte. Poppler only
 *             gives the misread title, without its odd last byte, so the
 *             original strings are looked up in the file itself.
 *
 *  Update:    2026.12 Ported from WinMR src/pdfoutline.cpp
 *
 ************************************************************************/

#pragma once

#include <map>
#include <string>
#include <string_view>

namespace xmr::pdf {

// Some PDF writers lose the byte 09 of a UTF-16 bookmark title, as in U+4E09
// (three), which misreads everything after it. An odd length gives that away:
// this puts the byte back where the title reads best. Takes the string as
// stored in the PDF; empty when it is not damaged or reads well nowhere.
std::u16string RestoredTitle(std::string_view bytes);

// Repaired titles (UTF-8) by TitleKey of the damaged title. An empty one
// means that the damaged title could stand for several.
using TitleRepairs = std::map<std::u16string, std::string>;

// Searches a whole PDF file, also in its compressed object streams, for
// titles to repair. Finds none in an encrypted file.
TitleRepairs FindTitleRepairs(std::string_view file);

// A title from Poppler (UTF-8) without spaces and the characters that may be
// read differently, such as unpaired surrogates.
std::u16string TitleKey(const char* title);

} // namespace xmr::pdf
