#!/usr/bin/env python3
"""Writes src/charsets.inc: for each 8-bit character set that AROS names
in ENV:CHARSET, the Unicode code point of bytes 0x80-0xFF (0: no
character, or a control character). Run from the repository root."""
import codecs

SETS = [
    # (names as codesets.library and others write them, Python codec, extra changes)
    (["ISO-8859-1"], "latin_1", {}),
    (["ISO-8859-1 + Euro", "ISO-8859-1+Euro"], "latin_1", {0xA4: 0x20AC}),
    (["ISO-8859-2"], "iso8859_2", {}),
    (["ISO-8859-3"], "iso8859_3", {}),
    (["ISO-8859-4"], "iso8859_4", {}),
    (["ISO-8859-5"], "iso8859_5", {}),
    (["ISO-8859-7"], "iso8859_7", {}),
    (["ISO-8859-9"], "iso8859_9", {}),
    (["ISO-8859-10"], "iso8859_10", {}),
    (["ISO-8859-13"], "iso8859_13", {}),
    (["ISO-8859-14"], "iso8859_14", {}),
    (["ISO-8859-15"], "iso8859_15", {}),
    (["ISO-8859-16"], "iso8859_16", {}),
    (["Windows-1250", "CP1250"], "cp1250", {}),
    (["Windows-1251", "CP1251", "Amiga-1251"], "cp1251", {}),
    (["Windows-1252", "CP1252"], "cp1252", {}),
    (["Windows-1253", "CP1253"], "cp1253", {}),
    (["Windows-1254", "CP1254"], "cp1254", {}),
    (["Windows-1257", "CP1257"], "cp1257", {}),
    (["KOI8-R"], "koi8_r", {}),
    (["KOI8-U"], "koi8_u", {}),
]

out = ["/* Made by scripts/make-charsets.py; do not edit. */"]
for names, codec, extra in SETS:
    cps = []
    for b in range(0x80, 0x100):
        try:
            ch = bytes([b]).decode(codec)
            cp = ord(ch)
        except UnicodeDecodeError:
            cp = 0
        cp = extra.get(b, cp)
        if cp < 0xA0 and cp >= 0x80:
            cp = 0  # C1 control characters are not used in names
        cps.append(cp)
    alias = ", ".join('"%s"' % n for n in names)
    rows = []
    for i in range(0, 128, 8):
        rows.append("        " + ", ".join("0x%04X" % c for c in cps[i:i + 8]) + ",")
    out.append("{ { %s, NULL },\n    {\n%s\n    } }," % (alias, "\n".join(rows)))
open("src/charsets.inc", "w").write("\n".join(out) + "\n")
