# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Original illustrations for the open picture generator."""

from PIL import Image, ImageDraw, ImageFilter, ImageOps

INK = "#28364b"
WHITE = "#f5faf8"
STEEL = "#9aafc3"
SHADE = "#526c88"
SKY = "#b8e3ee"
SIGNAL = "#387cb7"
SIGNAL_LIGHT = "#4e97ce"
TEAL = "#479f98"
DEEP_TEAL = "#27656b"
GOLD = "#eeb96b"
WINE = "#9e3f62"
IR = "#c74d57"
MAGENTA = (255, 0, 255)
WZC_KEY = (0, 128, 128)


def product_picture():
    """A textless monitor and glass with premultiplied alpha for GdiAlphaBlend."""
    size = (118, 113)
    scale = 3
    im = Image.new("RGBA", (size[0] * scale, size[1] * scale))
    d = ImageDraw.Draw(im)

    def px(coords):
        return tuple(v * scale for v in coords)

    def rounded(box, radius, color, edge=None, width=1):
        d.rounded_rectangle(px(box), radius * scale, color, outline=edge, width=width * scale)

    def polygon(points, color):
        d.polygon([px(p) for p in points], fill=color)

    def line(points, color, width=1):
        d.line([px(p) for p in points], fill=color, width=width * scale, joint="curve")

    shadow = Image.new("RGBA", im.size)
    mask = Image.new("L", im.size)
    ImageDraw.Draw(mask).ellipse(px((14, 93, 107, 104)), fill=36)
    shadow.putalpha(mask.filter(ImageFilter.GaussianBlur(scale)))
    polygon([(49, 75), (72, 75), (73, 89), (83, 94), (83, 98), (36, 98),
             (36, 94), (47, 89)], INK)
    polygon([(51, 80), (69, 80), (70, 91), (78, 94), (41, 94), (50, 91)], STEEL)
    polygon([(52, 81), (57, 81), (55, 90), (50, 92), (44, 93), (51, 89)], WHITE)
    line([(40, 96), (79, 96)], SHADE)

    # The shaded right edge is the monitor housing, not a drop shadow.
    rounded((14, 14, 106, 83), 11, SHADE, INK, 2)
    rounded((10, 12, 101, 81), 10, STEEL, INK, 2)
    rounded((13, 15, 97, 76), 7, "#cbd9e1")
    line([(16, 22), (16, 19), (20, 17), (87, 17)], WHITE, 2)
    line([(17, 75), (89, 75)], SHADE)
    rounded((18, 21, 93, 70), 6, INK)

    screen = ImageOps.colorize(Image.linear_gradient("L"), "#76c6da", "#19466f")
    screen = screen.resize(im.size)
    mask = Image.new("L", im.size)
    ImageDraw.Draw(mask).rounded_rectangle(px((20, 23, 91, 68)), 4 * scale, fill=255)
    im.paste(screen, mask=mask)
    reflection = Image.new("L", im.size)
    ImageDraw.Draw(reflection).polygon(
        [px(p) for p in ((22, 27), (25, 24), (64, 24), (39, 50), (21, 58), (21, 29))], fill=65
    )
    im.paste("#c6f0f2", mask=reflection)
    line([(24, 66), (86, 66), (89, 63)], "#2d6387")
    d.ellipse(px((89, 73, 94, 78)), fill=INK)
    d.ellipse(px((90, 74, 92, 76)), fill="#96dbc0")

    # Glass rim, bowl, stem and foot, in front of the screen reflection.
    rounded((45, 59, 66, 64), 2, WHITE, INK)
    rounded((53, 50, 58, 61), 1, WHITE, INK)
    polygon([(42, 30), (69, 30), (68, 40), (65, 49), (61, 53),
             (56, 55), (50, 53), (45, 49), (43, 42)], INK)
    polygon([(44, 32), (67, 32), (66, 40), (63, 48), (59, 51),
             (56, 52), (51, 51), (47, 47), (45, 41)], SKY)
    polygon([(45, 42), (51, 43), (60, 41), (66, 41), (63, 48),
             (59, 51), (56, 52), (51, 51), (47, 47)], WINE)
    line([(49, 44), (53, 45), (61, 43)], "#c06b81")
    line([(46, 35), (47, 41), (49, 45)], WHITE, 2)
    line([(44, 32), (66, 32)], WHITE)
    im = Image.alpha_composite(shadow, im).resize(size, Image.Resampling.LANCZOS)
    # BMP's RGBA writer stores the channels verbatim; keep the premultiplied values.
    return Image.merge("RGBA", im.convert("RGBa").split())


def search_owl():
    """An inquisitive owl, drawn at native size without blending against the key."""
    im = Image.new("RGB", (56, 68), MAGENTA)
    d = ImageDraw.Draw(im)
    d.ellipse((12, 57, 24, 64), fill=GOLD, outline=INK, width=2)
    d.ellipse((26, 57, 38, 64), fill=GOLD, outline=INK, width=2)
    for x in (18, 32):
        d.line((x, 61, x + 1, 63), fill="#935b43")
    d.ellipse((9, 28, 41, 61), fill=DEEP_TEAL, outline=INK, width=2)
    d.ellipse((14, 33, 36, 57), fill="#add2c3")
    d.ellipse((17, 34, 33, 50), fill="#cce4d4")
    for x, y in ((19, 49), (27, 48), (23, 53)):
        d.line((x, y, x + 2, y + 1, x + 4, y), fill="#78afa6")
    d.polygon([(11, 33), (6, 39), (5, 49), (8, 55), (13, 51), (15, 43)], fill=INK)
    d.polygon([(11, 36), (8, 40), (7, 49), (8, 52), (11, 50), (13, 43)], fill=TEAL)
    d.line((8, 45, 9, 40, 11, 38), fill=SKY)

    # Ear tufts and head share one outline.
    d.polygon([(8, 26), (6, 5), (18, 12), (29, 11), (40, 5),
               (39, 26), (34, 32), (14, 32)], fill=INK)
    d.polygon([(10, 26), (8, 9), (17, 14), (29, 13), (38, 8),
               (37, 26), (32, 30), (15, 30)], fill=TEAL)
    d.polygon([(9, 10), (15, 14), (10, 20)], fill=SKY)
    d.polygon([(37, 10), (32, 14), (37, 19)], fill="#85c4bc")
    d.ellipse((6, 11, 41, 45), fill=TEAL, outline=INK, width=2)
    d.arc((9, 13, 38, 43), 192, 284, fill="#85c4bc", width=2)
    d.ellipse((10, 18, 27, 39), fill="#fff2ce")
    d.ellipse((22, 17, 38, 38), fill="#fff2ce")
    for x, y in ((16, 23), (27, 22)):
        d.ellipse((x, y, x + 7, y + 10), fill=INK)
        d.ellipse((x + 1, y + 2, x + 3, y + 4), fill=WHITE)
    d.polygon([(19, 33), (26, 32), (29, 34), (24, 40), (21, 38)], fill=INK)
    d.polygon([(21, 34), (26, 33), (27, 34), (24, 38)], fill=GOLD)

    # The raised wing curls around the magnifier handle.
    d.line((45, 41, 35, 57), fill=INK, width=6)
    d.line((44, 42, 35, 56), fill=GOLD, width=2)
    d.ellipse((34, 27, 54, 47), fill=STEEL, outline=INK, width=2)
    d.ellipse((37, 30, 51, 44), fill="#85bdcf", outline=DEEP_TEAL)
    d.ellipse((39, 31, 49, 41), fill=SKY)
    d.arc((38, 31, 50, 43), 192, 282, fill=WHITE, width=2)
    d.line((41, 37, 44, 34), fill=WHITE)
    d.ellipse((33, 46, 41, 54), fill=TEAL, outline=INK)
    d.arc((34, 47, 40, 53), 180, 270, fill="#85c4bc")
    return im


def icon_canvas(size):
    im = Image.new("RGBA", (size, size))
    return im, ImageDraw.Draw(im)


def firewire_16():
    im, d = icon_canvas(16)
    d.rectangle((5, 11, 12, 14), fill=GOLD, outline=INK)
    d.line((8, 12, 8, 13), fill="#a26a49")
    d.line((10, 12, 10, 13), fill="#a26a49")
    d.polygon([(3, 3), (12, 3), (14, 5), (14, 12), (3, 12)], fill=TEAL, outline=INK)
    d.line((4, 4, 11, 4), fill=SKY)
    d.rectangle((1, 2, 3, 13), fill=STEEL, outline=INK)
    d.line((2, 3, 2, 8), fill=WHITE)
    # Beveled end of the six-pin socket.
    d.polygon([(6, 5), (12, 5), (12, 10), (6, 10), (4, 8), (4, 7)], fill=STEEL, outline=INK)
    d.polygon([(6, 7), (11, 7), (11, 9), (6, 9), (5, 8)], fill=INK)
    d.point([(7, 8), (10, 8)], fill=GOLD)
    return im


def firewire_32():
    im, d = icon_canvas(32)
    d.polygon([(10, 23), (26, 23), (26, 28), (20, 28), (19, 27), (17, 27),
               (16, 29), (10, 29)], fill=GOLD, outline=INK)
    for x in (12, 14, 22, 24):
        d.line((x, 25, x, 27), fill="#a26a49")
    d.polygon([(5, 7), (25, 7), (29, 11), (29, 24), (5, 24)], fill=TEAL, outline=INK, width=2)
    d.line((8, 9, 24, 9, 27, 12), fill=SKY)
    d.line((8, 22, 27, 22, 27, 15), fill=DEEP_TEAL, width=2)
    d.polygon([(2, 3), (8, 3), (8, 6), (6, 6), (6, 27), (3, 27),
               (3, 6), (2, 5)], fill=STEEL, outline=INK)
    d.line((3, 4, 4, 4, 4, 24), fill=WHITE)
    d.rounded_rectangle((22, 12, 26, 18), 1, fill=DEEP_TEAL, outline=INK)
    d.point((23, 13), fill=SKY)
    d.polygon([(12, 11), (20, 11), (20, 20), (12, 20), (8, 17), (8, 14)], fill=STEEL, outline=INK)
    d.line((9, 14, 12, 12, 18, 12), fill=WHITE)
    d.polygon([(12, 13), (18, 13), (18, 18), (12, 18), (10, 16), (10, 15)], fill=INK)
    for y in (14, 17):
        for x in (13, 15, 17):
            d.point((x, y), fill=GOLD)
    return im


def infrared_16():
    im, d = icon_canvas(16)
    d.polygon([(1, 10), (4, 7), (11, 7), (14, 10), (14, 13), (12, 14),
               (2, 14), (1, 13)], fill=SHADE, outline=INK)
    d.line((3, 9, 5, 8, 10, 8), fill=STEEL)
    d.rectangle((3, 10, 11, 12), fill=WINE, outline=INK)
    d.line((4, 11, 10, 11), fill="#ed8080")
    d.point((12, 12), fill=SKY)
    d.line((7, 5, 8, 4, 10, 4, 11, 5), fill=WINE)
    d.line((5, 3, 7, 1, 11, 1, 13, 3), fill=IR)
    return im


def infrared_32():
    im, d = icon_canvas(32)
    d.polygon([(2, 20), (7, 14), (23, 14), (29, 19), (29, 26), (26, 29),
               (4, 29), (2, 27)], fill=SHADE, outline=INK, width=2)
    d.polygon([(5, 19), (8, 16), (22, 16), (26, 19), (25, 21), (5, 21)], fill=STEEL)
    d.line((7, 18, 9, 17, 21, 17), fill=WHITE)
    d.rounded_rectangle((5, 21, 23, 26), 2, fill=WINE, outline=INK)
    d.rounded_rectangle((7, 22, 21, 24), 1, fill="#e5777c")
    d.line((8, 22, 15, 22), fill="#f6bdab")
    d.line((17, 23, 20, 23), fill=IR)
    d.point((25, 24), fill=SKY)
    d.point((27, 24), fill="#9fe3b6")
    for box in ((12, 9, 24, 20), (8, 5, 28, 24), (5, 1, 31, 27)):
        d.arc(box, 223, 317, fill=IR, width=2)
    return im


def card_reader_16():
    im, d = icon_canvas(16)
    d.rounded_rectangle((4, 1, 11, 11), 1, fill=SKY, outline=INK)
    d.line((5, 2, 10, 2), fill=WHITE)
    d.rectangle((5, 3, 10, 6), fill=GOLD, outline="#935b43")
    d.line((7, 4, 8, 4), fill="#fff0b9")
    d.point((8, 5), fill="#935b43")
    d.polygon([(3, 8), (12, 8), (14, 10), (14, 13), (13, 14),
               (2, 14), (1, 13), (1, 10)], fill=SHADE, outline=INK)
    d.line((3, 9, 12, 9), fill=STEEL)
    d.line((4, 10, 11, 10), fill=INK)
    d.line((3, 12, 9, 12), fill=STEEL)
    d.point((12, 12), fill="#a6ebc4")
    return im


def card_reader_32():
    im, d = icon_canvas(32)
    d.polygon([(8, 3), (22, 2), (24, 4), (25, 20), (9, 22), (7, 5)], fill=SKY, outline=INK, width=2)
    d.line((9, 5, 21, 4), fill=WHITE, width=2)
    d.polygon([(11, 8), (19, 7), (21, 9), (21, 14), (12, 15)], fill=GOLD, outline="#935b43")
    d.line((15, 8, 16, 14), fill="#935b43")
    d.line((12, 11, 20, 10), fill="#935b43")
    d.line((12, 9, 14, 9), fill="#fff0b9")
    d.line((12, 17, 22, 16), fill="#6daebd")
    d.polygon([(6, 17), (25, 17), (29, 20), (29, 27), (26, 29),
               (4, 29), (2, 27), (2, 21)], fill=SHADE, outline=INK, width=2)
    d.polygon([(7, 19), (24, 19), (27, 21), (26, 23), (5, 23), (4, 22)], fill=STEEL)
    d.line((7, 20, 24, 20), fill=INK, width=2)
    d.line((5, 23, 25, 23), fill=SKY)
    d.line((6, 26, 17, 26), fill=STEEL)
    d.rectangle((23, 25, 25, 26), fill="#a6ebc4")
    return im


def wireless_16():
    im, d = icon_canvas(16)
    d.rounded_rectangle((1, 9, 14, 14), 1, fill=DEEP_TEAL, outline=INK)
    d.line((2, 10, 13, 10), fill=TEAL)
    d.line((2, 11, 5, 11), fill=SKY)
    d.rectangle((2, 12, 5, 13), fill=INK)
    d.point((12, 12), fill="#a6ebc4")
    d.rounded_rectangle((6, 2, 8, 11), 1, fill=STEEL, outline=INK)
    d.line((7, 4, 7, 9), fill=SKY)
    d.line((10, 3, 11, 4, 11, 6, 10, 7), fill=SIGNAL)
    d.line((12, 1, 14, 3, 14, 7, 12, 9), fill=SIGNAL_LIGHT)
    return im


def wireless_32():
    im, d = icon_canvas(32)
    d.polygon([(2, 20), (8, 16), (24, 16), (29, 20), (29, 25), (25, 28),
               (5, 28), (2, 25)], fill=DEEP_TEAL, outline=INK, width=2)
    d.polygon([(4, 20), (9, 17), (23, 17), (27, 20), (24, 22), (6, 22)], fill=TEAL)
    d.line((6, 20, 10, 18, 17, 18), fill=SKY)
    d.rectangle((6, 23, 14, 26), fill=INK)
    d.line((8, 24, 12, 24), fill=GOLD)
    d.ellipse((23, 23, 26, 25), fill="#a6ebc4")
    d.rounded_rectangle((15, 4, 20, 22), 2, fill=SHADE, outline=INK)
    d.line((16, 6, 16, 19), fill=SKY)
    d.ellipse((15, 18, 20, 23), fill=STEEL, outline=INK)
    d.arc((15, 4, 25, 15), 308, 52, fill=SIGNAL, width=2)
    d.arc((10, 1, 30, 18), 310, 50, fill=SIGNAL_LIGHT, width=2)
    return im


def wireless_48():
    im, d = icon_canvas(48)
    d.polygon([(3, 30), (12, 22), (36, 22), (44, 28), (44, 38),
               (38, 43), (8, 43), (3, 39)], fill=DEEP_TEAL, outline=INK, width=2)
    d.polygon([(5, 30), (13, 24), (35, 24), (42, 29), (37, 33), (9, 33)], fill=TEAL)
    d.line((8, 29, 14, 25, 30, 25), fill=SKY, width=2)
    d.polygon([(39, 34), (42, 31), (42, 37), (39, 39)], fill=SHADE)
    d.rounded_rectangle((8, 35, 22, 41), 1, fill=INK)
    d.rectangle((10, 36, 20, 39), fill=SHADE)
    for x in (12, 14, 16, 18):
        d.point((x, 37), fill=GOLD)
    d.ellipse((32, 35, 36, 39), fill=INK)
    d.ellipse((33, 36, 35, 38), fill="#a6ebc4")
    d.rounded_rectangle((22, 7, 30, 33), 4, fill=SHADE, outline=INK, width=2)
    d.line((24, 10, 24, 27), fill=SKY, width=2)
    d.ellipse((22, 27, 30, 35), fill=STEEL, outline=INK, width=2)
    d.ellipse((24, 29, 26, 31), fill=WHITE)
    for box, color in (((22, 9, 35, 20), SIGNAL), ((16, 5, 41, 24), "#4489c6"), ((10, 1, 47, 28), SIGNAL_LIGHT)):
        d.arc(box, 315, 45, fill=color, width=2)
    return im


def network_strip():
    """Eight 16-pixel image-list cells with a hard teal key, in resource order."""
    im = Image.new("RGB", (128, 16), WZC_KEY)
    for i in range(8):
        tile = Image.new("RGB", (16, 16), WZC_KEY)
        d = ImageDraw.Draw(tile)
        if i < 2:
            d.rounded_rectangle((2, 2, 13, 13), 2, fill=WHITE, outline=INK)
            d.line((3, 12, 12, 12, 12, 4), fill=STEEL)
            if i == 1:
                d.polygon([(4, 7), (6, 9), (10, 5), (11, 6), (6, 11), (3, 8)], fill=DEEP_TEAL)
        else:
            state = (i - 2) % 3
            if state == 1:
                d.ellipse((0, 0, 15, 15), outline=SIGNAL)
                d.arc((0, 0, 15, 15), 166, 290, fill=SIGNAL_LIGHT)
            if i < 5:
                d.line((4, 5, 6, 3, 9, 3, 11, 5), fill=SIGNAL_LIGHT)
                d.line((6, 6, 7, 5, 8, 5, 9, 6), fill=SIGNAL)
                d.line((7, 7, 7, 9), fill=INK)
                d.rounded_rectangle((3, 9, 12, 12), 1, fill=TEAL, outline=INK)
                d.line((4, 10, 8, 10), fill=SKY)
                d.point((10, 11), fill=WHITE)
            else:
                d.line((6, 8, 9, 8), fill=SIGNAL_LIGHT)
                for x, y in ((3, 7), (8, 4)):
                    d.rectangle((x, y, x + 4, y + 3), fill=SKY, outline=INK)
                    d.line((x + 1, y + 4, x + 3, y + 4), fill=STEEL)
            if state == 2:
                cross = [(10 + p, 10 + q) for p in range(5) for q in (p, 4 - p)]
                d.point([(x + dx, y + dy) for x, y in cross
                         for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1))], fill=WHITE)
                d.point(cross, fill="#d42e40")
        im.paste(tile, (16 * i, 0))
    return im


BITMAPS = {"product_picture": product_picture, "search_owl": search_owl, "network_strip": network_strip}
# Pillow uses the first frame as the maximum size when encoding an ICO.
ICONS = {
    "firewire": (firewire_32, firewire_16),
    "infrared": (infrared_32, infrared_16),
    "card_reader": (card_reader_32, card_reader_16),
    "wireless": (wireless_48, wireless_32, wireless_16),
}
