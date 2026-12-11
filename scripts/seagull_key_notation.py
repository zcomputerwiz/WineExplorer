#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Add the Windows-key notation ⊞ at U+F23F to Seagull Fluent Icons, our substitute for Segoe Fluent Icons and Segoe
MDL2 Assets.

Those fonts have a glyph at U+F23F, so a program that names them for the Windows key gets one; Seagull has none and
drew a box. The glyph is ⊞ (U+229E SQUARED PLUS) from Noto Sans Math 3.000 (SIL OFL 1.1, no Reserved Font Name),
scaled into Seagull's icon box (112..1680 of 1792 units, as its square icons) with Seagull's advance. Nothing is drawn
or traced from any Windows art: the only outline added is Noto's. Seagull's other glyphs and tables stay as they are
and the font's timestamps are kept, so the same inputs give the same file. No fallback rule is added anywhere: only a
program that names the Segoe icon fonts (substituted by Seagull) gets the glyph, as on Windows.

The result contains an OFL glyph, so the derived font is under the SIL OFL 1.1 (MIT, Seagull's and Fluent UI System
Icons' licence, allows that); the three licence texts are installed beside it. The image build runs this from
installer/stage-runtime-assets.py on the pinned downloads (installer/runtime-assets.json); it needs fontTools
(Debian: python3-fonttools).

  seagull_key_notation.py SEAGULL.otf NOTO-SANS-MATH.ttf OUT.otf
"""
import hashlib, sys

SEAGULL_SHA = "1a943ae59f40558136f675ed9862a890d868a3f0a58f1d011d0ee2e7f38297fb"
NOTO_SHA = "b127e84699212b6b2ef50aff58e0ebebeec04ffe6db1b9eb9e209c8c3d97b4aa"
CODEPOINT = 0xF23F
SOURCE_GLYPH = "uni229E"
NAME = "uniF23F"
BOX = (112, 112, 1680, 1680)   # Seagull's square icons (checkbox, border_all) fill this box of its 1792-unit em
NOTE = ("U+F23F: the Windows-key notation (U+229E SQUARED PLUS) from Noto Sans Math 3.000, SIL Open Font License 1.1; "
        "added by WineExplorer (scripts/seagull_key_notation.py). This derived font is licensed under the SIL OFL 1.1.")


def sha256(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def build(seagull_path, noto_path, out_path):
    try:
        from fontTools.ttLib import TTFont
        from fontTools.pens.boundsPen import BoundsPen
        from fontTools.pens.t2CharStringPen import T2CharStringPen
        from fontTools.pens.transformPen import TransformPen
    except ImportError:
        raise SystemExit("seagull_key_notation: fontTools is needed (Debian: python3-fonttools)")
    for path, expected in ((seagull_path, SEAGULL_SHA), (noto_path, NOTO_SHA)):
        if sha256(path) != expected:
            raise SystemExit(f"{path}: not the pinned file (SHA-256 {expected})")
    font = TTFont(str(seagull_path), recalcTimestamp=False)
    noto = TTFont(str(noto_path))
    cmap = font.getBestCmap()
    if CODEPOINT in cmap:
        raise SystemExit("Seagull already maps U+F23F")

    source = noto.getGlyphSet()[SOURCE_GLYPH]
    bounds = BoundsPen(noto.getGlyphSet())
    source.draw(bounds)
    x0, y0, x1, y1 = bounds.bounds
    scale = min((BOX[2] - BOX[0]) / (x1 - x0), (BOX[3] - BOX[1]) / (y1 - y0))
    dx = BOX[0] + ((BOX[2] - BOX[0]) - (x1 - x0) * scale) / 2 - x0 * scale
    dy = BOX[1] + ((BOX[3] - BOX[1]) - (y1 - y0) * scale) / 2 - y0 * scale

    cff = font["CFF "].cff
    top = cff.topDictIndex[0]
    if getattr(top, "FDSelect", None) is not None or not top.CharStrings.charStringsAreIndexed:
        raise SystemExit("unexpected CFF layout (CID-keyed or not indexed)")
    advance = font["hmtx"][cmap[0xE739]][0]
    pen = T2CharStringPen(advance, None)
    source.draw(TransformPen(pen, (scale, 0, 0, scale, dx, dy)))
    charstring = pen.getCharString(private=top.Private, globalSubrs=cff.GlobalSubrs)

    order = font.getGlyphOrder() + [NAME]
    strings = top.CharStrings
    strings.charStringsIndex.append(charstring)
    strings.charStrings[NAME] = len(strings.charStringsIndex) - 1
    top.charset = order
    font.setGlyphOrder(order)
    out_bounds = BoundsPen(None)
    charstring.draw(out_bounds)
    font["hmtx"][NAME] = (advance, int(round(out_bounds.bounds[0])))
    for table in font["cmap"].tables:
        if table.isUnicode():
            table.cmap[CODEPOINT] = NAME
    name = font["name"]
    for record in [r for r in name.names if r.nameID in (13, 14)]:
        name.removeNames(nameID=record.nameID, platformID=record.platformID, platEncID=record.platEncID, langID=record.langID)
    name.setName(NOTE, 13, 3, 1, 0x409)
    name.setName("https://openfontlicense.org", 14, 3, 1, 0x409)
    font.save(str(out_path), reorderTables=False)
    return sha256(out_path)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    print(f"{sys.argv[3]}: U+{CODEPOINT:04X} added, sha256 {build(*sys.argv[1:])}")
