# Third-Party Notices

xmr, the Linux port of WinMR, is licensed under the GNU General Public License,
version 3 or later; see `LICENSE`. It includes or derives from the following third-party material.

## WinMR and xmdv

xmr is made from the sources of WinMR and of xmdv, the Linux port of WinMDV,
which are under the MIT License:

```text
MIT License

Copyright (c) 2026 Tian Wang

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## Poppler

xmr links dynamically against Poppler and its GLib interface
(https://poppler.freedesktop.org), which draw the PDF pages and read their
bookmarks. Poppler is licensed under the GNU General Public License, version 2
or 3, which is why xmr is under the GPL. It is not included in the xmr source
or binaries but installed separately by the system package manager.

## MD4C

xmr statically links the MD4C Markdown parser (v0.6.0,
https://github.com/mity/md4c), fetched at build time at the same pinned commit
as WinMR.

```text
# The MIT License (MIT)

Copyright © 2016-2026 Martin Mitáš

Permission is hereby granted, free of charge, to any person obtaining a
copy of this software and associated documentation files (the “Software”),
to deal in the Software without restriction, including without limitation
the rights to use, copy, modify, merge, publish, distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
IN THE SOFTWARE.
```

## MarkText Ayu colour palettes

xmr's Ayu Dark and Ayu Light colour schemes, the same as WinMR's, use colour values adapted from
MarkText's Ayu Dark and Ayu Light themes (https://github.com/marktext/marktext). No MarkText source code
is included.

```text
MIT License

Copyright (c) 2017-present Luo Ran
Copyright (c) 2018-present MarkText Contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## GTK and gtkmm

xmr links dynamically against GTK 4 (https://gtk.org), gtkmm 4
(https://gtkmm.org) and the libraries they depend on (GLib, glibmm, Pango,
pangomm, Cairo, cairomm, libsigc++). These are licensed under the GNU Lesser
General Public License, version 2.1 or later, and are not included in the
xmr source or binaries: they are installed separately by the system package
manager, so they can be replaced with any compatible version.

## zlib and Fontconfig

xmr links dynamically against zlib (https://zlib.net, zlib License), which
unpacks EPUB books, and Fontconfig (https://www.fontconfig.org, MIT-style
license), which finds the fonts a book asks for. Both are installed by the
system package manager.

## CC-CEDICT

xmr ships the CC-CEDICT Chinese-English dictionary unmodified, as
`assets/dictionary/cedict_ts.u8`, for its translation popup. CC-CEDICT is
maintained by MDBG and its contributors
(https://www.mdbg.net/chinese/dictionary?page=cc-cedict) and is licensed under
the Creative Commons Attribution-ShareAlike 4.0 International License
(https://creativecommons.org/licenses/by-sa/4.0/). The dictionary file keeps
its own header naming the licence and the original CEDICT. The licence covers the
dictionary only, not xmr's code, which reads the file at run time.

## jieba word counts

xmr ships `dict.txt` from jieba (https://github.com/fxsjy/jieba) unmodified, as
`assets/dictionary/jieba_dict.txt`. Its word counts order the Chinese words shown for an English word.

```text
The MIT License (MIT)

Copyright (c) 2013 Sun Junyi

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of
the Software, and to permit persons to whom the Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS
FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```
