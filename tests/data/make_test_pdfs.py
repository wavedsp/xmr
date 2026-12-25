"""Writes the small PDF fixtures used by pdf_test.cpp and ui_test.ps1.

    python test/data/make_test_pdfs.py

pages.pdf     five pages of different sizes; each has "Page N", a frame and a
              blue 100 x 100 point square whose lower left corner is at (36, 36)
password.pdf  one page, RC4 40-bit encrypted with the user password "secret"
damaged.pdf   a PDF header followed by bytes that are not a PDF
bookmarks.pdf the five pages of pages.pdf with an outline that uses every
              kind of target WinMR resolves (see OUTLINE_EXPECTED in
              pdf_test.cpp): explicit, GoTo action, name tree, old /Dests,
              a page number, none; UTF-16 (hex and literal) and
              PDFDocEncoding titles; UTF-16
              titles that lost a byte 09 or end in a stray zero; a title and a named destination stored as string objects of
              their own; and a /Next loop back to the first bookmark
text.pdf      one page for each way WinMR gets at text (see CheckText in
              pdf_test.cpp): a simple font with kerning, ligature and
              accent; Identity-H with a ToUnicode map; the GBK-EUC-H
              encoding without one; a rotated page with a crop box and
              inherited resources; a picture of text to recognize; and
              glyph numbers that nothing explains

No third-party packages are needed: the files are written object by object,
and the encryption follows the standard security handler, revision 2.
"""

import hashlib
import os
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
PADDING = bytes.fromhex(
    "28BF4E5E4E758A4164004E56FFFA01082E2E00B6D0683E802F0CA9FE6453697A")
SIZES = [(612, 792), (595, 842), (792, 612), (300, 400), (612, 1008)]


def rc4(key, data):
    state = list(range(256))
    j = 0
    for i in range(256):
        j = (j + state[i] + key[i % len(key)]) % 256
        state[i], state[j] = state[j], state[i]
    out = bytearray()
    i = j = 0
    for byte in data:
        i = (i + 1) % 256
        j = (j + state[i]) % 256
        state[i], state[j] = state[j], state[i]
        out.append(byte ^ state[(state[i] + state[j]) % 256])
    return bytes(out)


def page_content(number, width, height):
    return (
        "q 0.2 0.4 0.8 rg 36 36 100 100 re f Q\n"
        "q 0 0 0 RG 4 w 10 10 {w} {h} re S Q\n"
        "BT /F1 40 Tf 60 {y} Td (Page {n}) Tj ET\n"
    ).format(w=width - 20, h=height - 20, y=height - 100, n=number).encode("ascii")


def utf16_hex(text):
    return "<FEFF" + text.encode("utf-16-be").hex().upper() + ">"


def utf16_literal(text, lose_tabs=False):
    data = b"\xfe\xff" + text.encode("utf-16-be")
    if lose_tabs:   # as some PDF writers do
        data = data.replace(b"\t", b"")
    for plain, escaped in ((b"\\", b"\\\\"), (b"(", b"\\("), (b")", b"\\)"), (b"\r", b"\\r"), (b"\n", b"\\n")):
        data = data.replace(plain, escaped)
    return "(" + data.decode("latin-1") + ")"


def write_pdf(path, sizes, encrypt_password=None, outline=False):
    file_id = hashlib.md5(os.path.basename(path).encode()).digest()
    key = None
    encrypt_entries = b""
    if encrypt_password is not None:
        permissions = -44
        user = (encrypt_password.encode("latin-1") + PADDING)[:32]
        owner_key = hashlib.md5(user).digest()[:5]   # owner password = user password
        owner = rc4(owner_key, user)
        digest = hashlib.md5(user + owner + permissions.to_bytes(4, "little", signed=True) + file_id).digest()
        key = digest[:5]
        user_entry = rc4(key, PADDING)
        encrypt_entries = (
            "<< /Filter /Standard /V 1 /R 2 /O <{o}> /U <{u}> /P {p} >>"
        ).format(o=owner.hex(), u=user_entry.hex(), p=permissions).encode("ascii")

    objects = []   # (number, body bytes); streams are encrypted per object

    def add(body):
        objects.append(body)
        return len(objects)

    def stream(number, data):
        if key is not None:
            object_key = hashlib.md5(key + number.to_bytes(3, "little") + b"\0\0").digest()[:10]
            data = rc4(object_key, data)
        return b"<< /Length %d >>\nstream\n" % len(data) + data + b"\nendstream"

    catalog = add(None)
    pages = add(None)
    font = add(b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>")
    kids = []
    for index, (width, height) in enumerate(sizes, start=1):
        content = add(None)
        objects[content - 1] = stream(content, page_content(index, width, height))
        page = add((
            "<< /Type /Page /Parent {parent} 0 R /MediaBox [0 0 {w} {h}] "
            "/Resources << /Font << /F1 {font} 0 R >> >> /Contents {content} 0 R >>"
        ).format(parent=pages, w=width, h=height, font=font, content=content).encode("ascii"))
        kids.append(page)
    extra = ""
    if outline:
        root = add(None)
        items = [add(None) for _ in range(10)]
        names = add(("<< /Names [(sec11) [%d 0 R /XYZ 0 0 0]] >>" % kids[2]).encode("ascii"))
        definition = add(("<< /D [%d 0 R /Fit] >>" % kids[3]).encode("ascii"))
        appendix_title = add(b"(Appendix)")
        section_dest = add(b"(sec11)")
        intro, chapter, section, terms, appendix, literal, three, have, zero, none = items
        bodies = {
            root: "/Type /Outlines /First %d 0 R /Last %d 0 R /Count 10" % (intro, none),
            intro: "/Title (Introduction) /Parent %d 0 R /Next %d 0 R /Dest [%d 0 R /Fit]" % (root, chapter, kids[0]),
            chapter: "/Title %s /Parent %d 0 R /Prev %d 0 R /Next %d 0 R /First %d 0 R /Last %d 0 R /Count 2 "
                     "/A << /S /GoTo /D [%d 0 R /XYZ 0 842 0] >>" % (
                         utf16_hex("Kapitel 1 \u2013 \u00dcber \u4e2d\u6587"), root, intro, appendix, section, terms, kids[1]),
            section: "/Title (Section 1.1) /Parent %d 0 R /Next %d 0 R /Dest %d 0 R" % (chapter, terms, section_dest),
            terms: "/Title (De\\223nition\\nof   terms) /Parent %d 0 R /Prev %d 0 R /Dest /def" % (chapter, section),
            appendix: "/Title %d 0 R /Parent %d 0 R /Prev %d 0 R /Next %d 0 R /Dest [4 /Fit]" % (appendix_title, root, chapter, literal),
            literal: "/Title %s /Parent %d 0 R /Prev %d 0 R /Next %d 0 R /Dest [%d 0 R /Fit]" % (
                utf16_literal("2013\u5e74 \u534e\u590f\u8fb9\u7f18\uff1a\u5386\u53f2\u8bb0\u5fc6\u4e0e\u65cf\u7fa4\u8ba4\u540c \u0939\u093f\u0928\u094d\u0926\u0940"),
                root, appendix, three, kids[4]),
            three: "/Title %s /Parent %d 0 R /Prev %d 0 R /Next %d 0 R /Dest [%d 0 R /Fit]" % (
                utf16_literal("\u7b2c\u4e09\u7ae0\u3000\u6c11\u65cf\u53f2\u7814\u7a76\u7684\u8fb9\u7f18\u7406\u8bba", lose_tabs=True),
                root, literal, have, kids[4]),
            have: "/Title %s /Parent %d 0 R /Prev %d 0 R /Next %d 0 R /Dest [%d 0 R /Fit]" % (
                utf16_literal("\u4e2d\u56fd\u6ca1\u6709\u8fb9\u754c", lose_tabs=True), root, three, zero, kids[4]),
            zero: "/Title %s /Parent %d 0 R /Prev %d 0 R /Next %d 0 R /Dest [%d 0 R /Fit]" % (
                utf16_hex("\u4e2d\u6587\u76ee\u5f55")[:-1] + "00>", root, have, none, kids[4]),
            none: "/Title (No target) /Parent %d 0 R /Prev %d 0 R /Next %d 0 R" % (root, zero, intro),
        }
        for number, body in bodies.items():
            objects[number - 1] = ("<< " + body + " >>").encode("latin-1")
        extra = " /Outlines %d 0 R /Names << /Dests %d 0 R >> /Dests << /def %d 0 R >>" % (root, names, definition)
    objects[catalog - 1] = b"<< /Type /Catalog /Pages %d 0 R%s >>" % (pages, extra.encode("ascii"))
    objects[pages - 1] = ("<< /Type /Pages /Kids [%s] /Count %d >>" % (
        " ".join("%d 0 R" % kid for kid in kids), len(kids))).encode("ascii")
    encrypt = add(encrypt_entries) if key is not None else None

    trailer = "/Root %d 0 R /ID [<%s> <%s>]" % (catalog, file_id.hex(), file_id.hex())
    if encrypt is not None:
        trailer += " /Encrypt %d 0 R" % encrypt
    write_objects(path, objects, trailer)


def write_objects(path, objects, trailer):
    output = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    offsets = []
    for number, body in enumerate(objects, start=1):
        offsets.append(len(output))
        output += b"%d 0 obj\n" % number + body + b"\nendobj\n"
    xref = len(output)
    output += b"xref\n0 %d\n0000000000 65535 f \n" % (len(objects) + 1)
    for offset in offsets:
        output += b"%010d 00000 n \n" % offset
    output += ("trailer\n<< /Size %d %s >>\nstartxref\n%d\n%%%%EOF\n" % (len(objects) + 1, trailer, xref)).encode("ascii")
    with open(path, "wb") as handle:
        handle.write(output)


# A 5 x 7 dot font, a row of five bits for each line.
DOTS = {
    "A": "0E11111F111111", "C": "0E11101010110E", "D": "1E11111111111E", "E": "1F10101E10101F",
    "F": "1F10101E101010", "I": "0E04040404040E", "L": "1010101010101F", "M": "111B1515111111",
    "N": "11191513111111", "O": "0E11111111110E", "P": "1E11111E101010", "R": "1E11111E141211",
    "S": "0F10100E01011E", "T": "1F040404040404", "U": "1111111111110E", "X": "11110A040A1111",
}


def dot_picture(lines, scale=6):
    """The lines as an 8-bit grey picture: (width, height, bytes)."""
    columns = max(len(line) for line in lines) * 6 + 6
    rows = []
    for line in lines:
        rows += [0] * 4
        for y in range(7):
            bits = [0] * columns
            for i, letter in enumerate(line):
                if letter != " ":
                    row = int(DOTS[letter][y * 2:y * 2 + 2], 16)
                    for x in range(5):
                        bits[3 + i * 6 + x] = row >> (4 - x) & 1
            rows.append(bits)
        rows += [0] * 4
    pixels = bytearray()
    for bits in rows:
        line = bytes(0 if bit else 255 for bit in (bits or [0] * columns) for _ in range(scale))
        pixels += line * scale
    return columns * scale, len(rows) * scale, bytes(pixels)


def write_text_pdf(path):
    objects = []

    def add(body):
        objects.append(body if isinstance(body, bytes) else body.encode("ascii"))
        return len(objects)

    def stream(data, entries=""):
        data = zlib.compress(data, 9)
        return add(("<< /Length %d /Filter /FlateDecode %s >>\nstream\n" % (len(data), entries)).encode("ascii") + data + b"\nendstream")

    catalog, pages = add(""), add("")
    simple = add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding "
                 "<< /BaseEncoding /WinAnsiEncoding /Differences [1 /fi /eacute] >> >>")
    # Codes 1, 2, 3... of a font that only its ToUnicode map explains.
    mapped = "\u4e2d\u6587\u641c\u7d22\u6d4b\u8bd5"
    ranges = "".join("<%04X> <%04X>\n" % (i + 1, ord(c)) for i, c in enumerate(mapped))
    to_unicode = stream((
        "/CIDInit /ProcSet findresource begin 12 dict begin begincmap\n"
        "1 begincodespacerange <0000> <FFFF> endcodespacerange\n"
        "%d beginbfchar\n%sendbfchar\nendcmap end end" % (len(mapped), ranges)).encode("ascii"))

    def composite(encoding, ordering, extra=""):
        descriptor = add("<< /Type /FontDescriptor /FontName /SimSun /Flags 4 /FontBBox [0 -200 1000 900] "
                         "/ItalicAngle 0 /Ascent 859 /Descent -141 /CapHeight 683 /StemV 80 >>")
        child = add("<< /Type /Font /Subtype /CIDFontType0 /BaseFont /SimSun /CIDSystemInfo "
                    "<< /Registry (Adobe) /Ordering (%s) /Supplement 2 >> /FontDescriptor %d 0 R /DW 1000 >>" % (ordering, descriptor))
        return add("<< /Type /Font /Subtype /Type0 /BaseFont /SimSun /Encoding /%s /DescendantFonts [%d 0 R] %s >>" % (
            encoding, child, extra))

    identity = composite("Identity-H", "Identity", "/ToUnicode %d 0 R" % to_unicode)
    legacy = composite("GBK-EUC-H", "GB1")
    width, height, pixels = dot_picture(["SCANNED PAPER", "TEXT FROM A PICTURE"])
    picture = stream(pixels, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray /BitsPerComponent 8" % (width, height))

    unmapped = composite("Identity-H", "Identity")

    contents = [
        "BT /F1 20 Tf 72 700 Td [(W) 60 (inter) -300 (caf\\002) ( of\\001ce)] TJ 0 -30 Td (second line, hyphen-) Tj 0 -24 Td (ated word) Tj ET",
        "BT /F2 20 Tf 72 700 Td <%s> Tj ET" % "".join("%04X" % (i + 1) for i in range(len(mapped))),
        "BT /F3 20 Tf 72 700 Td <%s> Tj ET" % "\u4e2d\u534e\u5b57\u5178".encode("gbk").hex(),
        "BT /F1 20 Tf 150 300 Td (Corner) Tj ET",
        "q 468 0 0 %d 72 400 cm /P Do Q" % (468 * height // width),
        "BT /F4 20 Tf 72 700 Td <002400250026002700280029002A002B> Tj ET",
    ]
    extras = ["", "", "", "/MediaBox [0 0 600 600] /CropBox [100 200 500 500] /Rotate 90", "", ""]
    kids = [add("<< /Type /Page /Parent %d 0 R /Contents %d 0 R %s >>" % (pages, stream(content.encode("ascii")), extra))
            for content, extra in zip(contents, extras)]
    objects[catalog - 1] = b"<< /Type /Catalog /Pages %d 0 R >>" % pages
    objects[pages - 1] = (
        "<< /Type /Pages /Kids [%s] /Count %d /MediaBox [0 0 612 792] /Resources << /Font << /F1 %d 0 R /F2 %d 0 R /F3 %d 0 R /F4 %d 0 R >> "
        "/XObject << /P %d 0 R >> >> >>" % (" ".join("%d 0 R" % kid for kid in kids), len(kids), simple, identity, legacy, unmapped, picture)).encode("ascii")
    write_objects(path, objects, "/Root %d 0 R" % catalog)


def main():
    write_pdf(os.path.join(HERE, "pages.pdf"), SIZES)
    write_pdf(os.path.join(HERE, "password.pdf"), SIZES[:1], encrypt_password="secret")
    write_pdf(os.path.join(HERE, "bookmarks.pdf"), SIZES, outline=True)
    write_text_pdf(os.path.join(HERE, "text.pdf"))
    with open(os.path.join(HERE, "damaged.pdf"), "wb") as handle:
        handle.write(b"%PDF-1.7\n" + bytes((i * 37 + 11) % 256 for i in range(2048)) + b"\n%%EOF\n")


if __name__ == "__main__":
    main()
