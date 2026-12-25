# xmr

xmr is a fast, read-only reader for Markdown, PDF and EPUB files on Linux,
built with C++20 and GTK4 (gtkmm-4.0). It is the Linux port of WinMR and keeps
its look, layout, limits and keyboard shortcuts as closely as GTK allows. It
grew out of xmdv, which stays a simple Markdown viewer. PDF pages are drawn by
Poppler.

Not ported from WinMR: the Total Commander Lister plugin, the `WinMR-convert`
command-line tool and text recognition on scanned PDF pages.

## Features

- PDF viewing: `.pdf` files (or any file starting with `%PDF-`) open in tabs.
  All pages are stacked and fitted to the window width; the text size control,
  Ctrl+Plus / Minus and Ctrl+wheel zoom from 20 % to 400 %, and Ctrl+0 fits the
  width again. Pages are rendered on a worker thread, only those near the view.
  The status line shows the page and the zoom. Edit externally and Print are
  muted while a PDF is shown. Password-protected PDFs are not supported
- PDF text: find it (case, accents, ligatures and divided words do not get in
  the way), select it by dragging, double-click (word), triple-click (line),
  Shift+click or Ctrl+A, copy it with Ctrl+C and translate it. The text is read
  on a thread of its own when first needed. Scanned pages are pictures; unlike
  WinMR, xmr has no text recognition for them
- PDF bookmarks fill the contents sidebar, first folded to the top level.
  Choosing one goes to its page, and the bookmark of the page in view is
  highlighted. Contents is muted for a PDF without bookmarks
- EPUB books: EPUB 2 and EPUB 3 files are converted to Markdown when opened, so
  find, text size, themes, printing and the contents sidebar all work. The
  book's own table of contents fills the sidebar, links within the book move to
  their place, and its pictures are shown in the text. Of the publisher's CSS
  only fonts installed on the computer are applied. Books with DRM cannot be
  shown
- Chinese ⇄ English translation in Markdown, text, PDF and EPUB files, from the
  CC-CEDICT dictionary. Right-click the text for Translate (the selection, or
  the word under the mouse), Copy, Select All and Translate on Hover. The last
  is off for a new document and remembered per document: rest the mouse on an
  English word, or on selected Chinese text, to see the translation
- Plain text: a `.txt` file without headings gets them from its chapter lines
  (`第一章 ...`, `序言`, `Chapter 3`, ...), and each line is a paragraph unless
  the file is hard-wrapped. The file itself is never changed
- CommonMark plus the GitHub extensions WinMR enables in MD4C: tables, task
  lists, strikethrough and permissive autolinks (URL, www and e-mail)
- Headings, emphasis, inline code, fenced and indented code blocks, nested
  block quotes, bullet, numbered and task lists, horizontal rules; raw HTML is
  shown as text
- Inline pictures: local PNG, JPEG, GIF, BMP, WebP, TIFF and ICO files (up to
  32 MB, decoded by gdk-pixbuf) are drawn in the text at their own size scaled
  by the text size, shrunk to fit the reader width or their table column; pictures
  over 2000 pixels are reduced once when decoded. Clicking a picture opens it
  in the default image viewer. Remote URLs and missing files stay
  `[Image: alt]` links
- YAML front matter (`---` at the very top) is shown as a highlighted code
  block instead of a rule and a heading, and is left out of the contents
- Syntax highlighting in fenced code blocks with a language: C/C++, C#,
  Java/Kotlin, JavaScript/TypeScript, JSON, Python, PowerShell, shell, batch,
  Rust, Go, Swift, SQL, YAML, INI/TOML, XML/HTML, CSS, CMake, Lua, Ruby, PHP
  and diff; other code stays plain
- Emoji shortcodes such as `:rocket:` and `:tada:` (the common GitHub set)
  outside code; showing them needs a colour emoji font, e.g. Noto Color Emoji
- Print or save as PDF (Ctrl+P or the Print button) through the GTK print
  dialog; the paper always gets Ayu Light at 100 % with the file name and page
  number at the foot of each page
- Tables with header row, column alignment and grid lines; a table wider than
  the reader scrolls sideways instead of wrapping its cells
- Contents sidebar listing up to 2000 headings as a collapsible tree; clicking
  a heading scrolls to it, the current section follows the reading position,
  and the sidebar can be resized or hidden. Right-click it for Expand All and
  Collapse All
- Links: `#slug` anchors scroll inside the document, relative Markdown,
  PDF and EPUB links open in a new tab, `http`, `https` and `mailto` links open in the desktop's
  default application
- Up to 20 documents in tabs, at most two rows of 10; each tab shows the file
  name (ellipsized) with the full path as tooltip, tabs can be dragged to reorder them, and middle-click closes one.
  Opening more files than fit shows a warning that lists the refused files
- Right-click a tab for its menu: Copy File Name, Copy Full Path (to the
  clipboard; the status line confirms), Show in Folder (the file manager with
  the file selected), Reload and Close
- Automatic reload when an open file changes on disk; a file that failed to
  load (missing, locked, mid-write) is retried until it can be read
- Encodings: UTF-8 with or without BOM, UTF-16 LE/BE with BOM, otherwise
  Windows-1252 (built-in table, no iconv needed); files over 64 MB are refused
- Ayu Dark and Ayu Light themes with the MarkText palettes, switched with the
  toolbar button or Ctrl+T
- Find bar (Ctrl+F, F3 / Shift+F3)
- One text size, 50 % to 250 % in 10 % steps, for body text, headings, code,
  tables and the contents sidebar: drag the slider at the right of the status
  bar, click its small or large "A", or use Ctrl+Plus / Minus, Ctrl+wheel or
  the wheel over the slider; click the percentage or press Ctrl+0 for 100 %.
  The reading position is kept when the size changes
- Open the current file in the desktop's default text editor (Ctrl+E); a
  failed launch is reported in the status bar. The reader shows a caret,
  placed by a click or a find; the editor opens at that line (or at the
  first line shown when the caret is scrolled away), as WinMR does with
  Notepad. GNOME Text Editor, gedit, xed and pluma get `FILE +LINE:COLUMN`,
  Kate and KWrite `--line --column`, Geany `--line`, VS Code `--goto` and
  Sublime Text `FILE:LINE:COLUMN`, also as Flatpak or Snap. Other editors
  open at the top. GNOME Text Editor keeps a file it already has open at
  its own place
- Clickable chrome reacts to the mouse: toolbar buttons, tabs, tab close
  buttons and the text-size controls light up under the pointer, toolbar
  buttons show a hand cursor, and Edit, Reload and Print are greyed out
  while no file is open
- Help Topics (the Help button or F1): a scrollable page with the reading,
  toolbar, tab menu, text size, shortcut keys and settings guide, in the
  current theme's colours; the About button shows the version
- Drag and drop files onto the window
- Single instance: launching `xmr file.md` while xmr runs opens the file in
  the existing window (the 20-tab warning applies there too)
- Every document, even after its tab is closed, comes back where you left it,
  for the 200 most recently used. Open tabs, active tab, window size, sidebar width, contents visibility and theme are remembered between
  runs

## Requirements

- A C++20 compiler
- CMake 3.24 or newer
- gtkmm 4.10 or newer (`libgtkmm-4.0-dev`)
- Poppler with its GLib interface (`libpoppler-glib-dev`), zlib and Fontconfig
- Network access on first configure: CMake fetches MD4C at the commit WinMR
  pins and verifies its SHA-256, and the dictionary: CC-CEDICT from mdbg.net and
  jieba's word counts from GitHub. If the dictionary cannot be downloaded, xmr
  is built without translation; run the configure step again to retry. MDBG
  replaces CC-CEDICT daily under one name, so it has no checksum to verify

Ubuntu 24.04 is the baseline (the same packages work in WSLg):

```sh
sudo apt update
sudo apt install build-essential cmake pkg-config libgtkmm-4.0-dev libpoppler-glib-dev zlib1g-dev libfontconfig-dev
```

## Build

```sh
./build.sh
```

This configures, builds and runs the tests. `--clean` starts from scratch,
`--no-test` skips the tests, `--install` also installs, and `-D` options are
passed on to CMake. The same by hand:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j && ctest --test-dir build
```

If configure stops at `md4c-populate` ("Build step for md4c failed"), the MD4C
download from codeload.github.com failed (network, proxy or firewall). Retry
with a working connection or proxy (`https_proxy`), or point CMake at a copy of
the pinned commit (`7fc1815a5eeba2af7d6120a76202bf59f3b6e6e4`) that you
downloaded or cloned yourself, which needs no network:

```sh
cmake -S . -B build -DFETCHCONTENT_SOURCE_DIR_MD4C=/path/to/md4c
```

Run it with a graphical display (including WSLg):

```sh
./build/xmr [file ...]
```

Install it to register the launcher, the Markdown, PDF, EPUB and plain text
associations and the application icon with the desktop:

```sh
sudo cmake --install build
```

## Command line

```text
xmr [options] [file ...]
  --profile <dir>   keep settings.ini in <dir> instead of the default
  --smoke-test      load the files, report and exit (used by tests)
  --report <file>   write the smoke-test report to <file>
  --help, -h        show help
  --version         show the version
```

## Keyboard shortcuts

| Keys | Action |
| --- | --- |
| Ctrl+O | Open files |
| Ctrl+W | Close tab |
| Ctrl+Tab / Ctrl+Shift+Tab | Next / previous tab |
| Ctrl+1 … Ctrl+9 | Go to tab 1 … 9 |
| Ctrl+F, F3, Shift+F3 | Find, find next, find previous |
| Ctrl+A, Ctrl+C | Select all, copy |
| Ctrl+B | Show or hide the contents |
| Ctrl+E | Edit externally |
| Ctrl+R, F5 | Reload |
| Ctrl+P | Print or save as PDF |
| Ctrl+T | Switch between Ayu Dark and Ayu Light |
| Ctrl+Plus / Ctrl+Minus / Ctrl+0 | Larger / smaller / normal text size (PDF: zoom in / out / fit width) |
| Ctrl+wheel | Larger / smaller text size (PDF: zoom) |
| F6 | Move focus between contents and document |
| F1 | Help Topics (Esc closes the help window) |
| Alt+X | Exit |
| Menu, Shift+F10 | Menu of the text: Translate, Copy, Select All, Translate on Hover |
| Esc | Close the translation or the find bar |

## Settings

Settings live in `~/.config/xmr/settings.ini` (`$XDG_CONFIG_HOME/xmr` when
that variable is set). The file is created with defaults when it is missing
and is rewritten whenever tabs, the theme, the text size (`TextScale`, in percent), the
window or the sidebar change. `[xmr]` holds those and the open tabs.

`[History]` lists the last 200 documents, most recently used first: `File<n>`,
its reading position `Scroll<n>`, a PDF's `Page<n>`, `PageOffset<n>` (in
thousandths of the page) and `Zoom<n>` (0 for fit width), the folded contents
entries `Collapsed<n>`, and `Hover<n>` = 1 for Translate on Hover.

## Limits

- 20 open documents (two rows of 10 tabs)
- 2000 entries in the contents sidebar
- 64 MB per Markdown file, 512 MB per PDF or EPUB
- 32 MB per inline picture; pictures over 2000 pixels are reduced

## License

GNU General Public License, version 3 or later, see [LICENSE](LICENSE); Poppler
is under the GPL, so xmr is too. The parts taken from WinMR and xmdv remain
available under the MIT License in those projects. Third-party components and credits are listed in
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
