#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Build the open replacements of the Windows XP pictures the UI was designed against.

Every icon and bitmap in this table comes from ReactOS (references/reactos, GPL; its icons are mostly Tango-based),
from Wine, or is drawn here.  The genuine XP files are never committed: a developer with a local copy puts them over
these (see docs/ASSETS.md).  Entries marked "wanted" still need art of their own; docs/ASSETS.md lists them.

  open_assets.py build [path ...]  write all files or only the named repo-relative paths, and update the manifest
  open_assets.py mark     only the pictures of our mark (MARK below) and their rows; needs neither ReactOS nor Wine
  open_assets.py list              print the table
"""
import io, json, os, subprocess, sys
from PIL import Image, ImageDraw
from open_pictures import BITMAPS, ICONS
from source_layout import project_path

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
ROS = os.path.join(ROOT, "references", "reactos")
WINE = os.path.join(ROOT, "wine")

# Our mark: the Start button, the Welcome screen, the logon, Turn Off and Log Off dialogs, System Properties.  Every size comes from this one SVG
# (assets/art/mark-<name>.svg), so another mark is this line and "open_assets.py mark" (rsvg-convert draws them).
# The owner chose the glass on 2026-12-26; "boat" is to follow it when the user interface gets its last polish.
MARK = "glass"
MARK_SVG = "assets/art/mark-%s.svg" % MARK

# target (under wine/) -> (kind, source, note); kinds:
#   copy        copy the file (source under references/reactos, or wine:<path> for Wine's own files)
#   icon2bmp    render the icon's largest frame centered on a bitmap: source, size, background
#   draw        drawn by a function below
#   mark        our mark: None for an icon, or bitmap size, background (None: transparent), mark size, position
#   wanted      no equivalent yet: a neutral placeholder until someone draws one
R = "dll/cpl/main/resources/"
TABLE = {
    "dlls/desk.cpl/desk.ico": ("copy", "dll/cpl/desk/resources/applet.ico"),
    "dlls/desk.cpl/monitor.bmp": ("copy", "dll/cpl/desk/resources/monitor.bmp"),
    "dlls/main.cpl/admfldsh.ico": ("copy", R + "admintools_folder.ico"),
    "dlls/main.cpl/clklock.ico": ("copy", R + "lock_key.ico"),
    "dlls/main.cpl/dblclk.ico": ("copy", R + "mouse_button.ico"),
    "dlls/main.cpl/delay.ico": ("copy", R + "repeat_delay.ico"),
    "dlls/main.cpl/fldr_clo.ico": ("copy", R + "folder_closed.ico"),
    "dlls/main.cpl/fldr_opn.ico": ("copy", R + "folder_open.ico"),
    "dlls/main.cpl/fntfldsh.ico": ("copy", "dll/win32/shell32/res/icons/39.ico"),
    "dlls/main.cpl/keybd.ico": ("copy", R + "keyboard.ico"),
    "dlls/main.cpl/mouse.bmp": ("icon2bmp", (R + "mouse.ico", (83, 80), (0, 255, 255))),
    "dlls/main.cpl/mouse.ico": ("copy", R + "mouse.ico"),
    "dlls/main.cpl/prtfldsh.ico": ("copy", "dll/win32/shell32/res/icons/38.ico"),
    "dlls/main.cpl/pspeed.ico": ("copy", R + "mouse_speed.ico"),
    "dlls/main.cpl/pt02.ico": ("copy", R + "mouse_trails.ico"),
    "dlls/main.cpl/pt03.ico": ("copy", R + "mouse_speed.ico"),
    "dlls/main.cpl/pt04.ico": ("copy", R + "mouse_button.ico"),
    "dlls/main.cpl/repeat.ico": ("copy", R + "repeat_rate.ico"),
    "dlls/main.cpl/sglclk.ico": ("copy", R + "mouse_left.ico"),
    "dlls/main.cpl/snapto.ico": ("copy", R + "mouse_button.ico"),
    "dlls/main.cpl/sonar.ico": ("copy", R + "mouse_pointer.ico"),
    "dlls/main.cpl/vanish.ico": ("copy", R + "mouse_hide.ico"),
    "dlls/main.cpl/wheel.ico": ("copy", R + "mouse_wheel.ico"),
    "dlls/mmsys.cpl/play.bmp": ("draw", "play"),
    "dlls/mmsys.cpl/stop.bmp": ("draw", "stop"),
    "dlls/mmsys.cpl/playback.ico": ("copy", "dll/cpl/mmsys/resources/3004.ico"),
    "dlls/mmsys.cpl/speaker.ico": ("copy", "dll/cpl/mmsys/resources/speaker.ico"),
    "dlls/mmsys.cpl/syssound.ico": ("copy", "dll/cpl/mmsys/resources/4353.ico"),
    "dlls/mmsys.cpl/volspkr.bmp": ("icon2bmp", ("dll/cpl/mmsys/resources/speaker.ico", (72, 72), (192, 192, 192))),
    "dlls/access.cpl/applet.ico": ("copy", "dll/cpl/access/resources/applet.ico"),
    "dlls/ncpa.cpl/netfol.ico": ("copy", "dll/shellext/netshell/res/netshell.ico"),
    "dlls/netshell/foldwiz.ico": ("copy", "dll/shellext/netshell/res/netsetup.ico"),
    "dlls/netshell/netfol.ico": ("copy", "dll/shellext/netshell/res/netshell.ico"),
    "dlls/nusrmgr.cpl/nusrmgr.ico": ("copy", "wine:dlls/shell32/resources/users.ico"),
    "dlls/powercfg.cpl/batt.ico": ("copy", "dll/cpl/powercfg/resources/batteryfull.ico"),
    "dlls/powercfg.cpl/hibernate.ico": ("copy", "dll/cpl/powercfg/resources/hibernate.ico"),
    "dlls/powercfg.cpl/plug.ico": ("copy", "dll/cpl/powercfg/resources/ac.ico"),
    "dlls/powercfg.cpl/pwrmng.ico": ("copy", "dll/cpl/powercfg/resources/acdc.ico"),
    "dlls/sysdm.cpl/sysdm.ico": ("copy", "dll/cpl/sysdm/resources/applet.ico"),
    "dlls/sysdm.cpl/windows.bmp": ("mark", ((118, 113), None, 96, (11, 8), "premultiplied")),   # System Properties > General
    "dlls/timedate.cpl/timedate.ico": ("copy", "dll/cpl/timedate/resources/applet.ico"),
    "dlls/timedate.cpl/world.bmp": ("copy", "dll/cpl/timedate/resources/world.bmp"),
    "dlls/devmgr/icons/21.ico": ("draw", "firewire"),
    "dlls/devmgr/icons/22.ico": ("draw", "infrared"),
    "dlls/devmgr/icons/25.ico": ("draw", "card_reader"),
    "dlls/devmgr/icons/41.ico": ("draw", "blank"),
    "programs/explorer/startflag.bmp": ("mark", ((25, 20), None, 20, (2, 0))),   # what Luna's Start button draws
    "programs/explorer/batt.ico": ("copy", "dll/shellext/stobject/resources/battery/5.ico"),
    "programs/explorer/battplug.ico": ("copy", "dll/shellext/stobject/resources/battery/charging4.ico"),
    "programs/explorer/explorer.ico": ("copy", "dll/win32/shell32/res/icons/46.ico"),
    "programs/explorer/hotplug.ico": ("copy", "dll/shellext/stobject/resources/2.ico"),
    "programs/explorer/mute.ico": ("copy", "dll/shellext/stobject/resources/4.ico"),
    "programs/explorer/volume.ico": ("copy", "dll/shellext/stobject/resources/3.ico"),
    "programs/explorer/net_adapter.ico": ("copy", "dll/win32/setupapi/res/5.ico"),
    "programs/explorer/net_protocol.ico": ("copy", "dll/win32/setupapi/res/6.ico"),
    "programs/explorer/net_client.ico": ("copy", "dll/win32/setupapi/res/7.ico"),
    "programs/explorer/net_service.ico": ("copy", "dll/win32/setupapi/res/8.ico"),
    "programs/explorer/net_lan.ico": ("copy", "dll/shellext/netshell/res/netidle.ico"),
    "programs/explorer/net_blank.ico": ("copy", "dll/shellext/netshell/res/netidle.ico"),
    "programs/explorer/net_recv.ico": ("copy", "dll/shellext/netshell/res/netrec.ico"),
    "programs/explorer/net_xmit.ico": ("copy", "dll/shellext/netshell/res/nettrans.ico"),
    "programs/explorer/net_xmitrecv.ico": ("copy", "dll/shellext/netshell/res/nettrrec.ico"),
    "programs/explorer/net_disconnect.ico": ("copy", "dll/shellext/netshell/res/netoff.ico"),
    "programs/explorer/net_plugged.ico": ("copy", "dll/shellext/netshell/res/neterror.ico"),
    "programs/explorer/net_sig0.ico": ("draw", 0),
    "programs/explorer/net_sig1.ico": ("draw", 1),
    "programs/explorer/net_sig2.ico": ("draw", 2),
    "programs/explorer/net_sig3.ico": ("draw", 3),
    "programs/explorer/net_sig4.ico": ("draw", 4),
    "programs/explorer/net_sig5.ico": ("draw", 5),
    "programs/explorer/net_wireless.ico": ("draw", "wireless"),
    "programs/explorer/rover.bmp": ("draw", "search_owl"),
    "programs/explorer/start.ico": ("mark", None),
    # stock Wine ships these few as Windows' own files: ReactOS's instead (a stock-Wine change, see STOCK_CHANGES.md)
    "programs/regedit/bin.ico": ("copy", "base/applications/regedit/res/bin.ico"),
    "programs/regedit/string.ico": ("copy", "base/applications/regedit/res/string.ico"),
    "programs/regedit/folder.ico": ("copy", "dll/win32/shell32/res/icons/4.ico"),
    "programs/regedit/folderopen.ico": ("copy", "dll/win32/shell32/res/icons/5.ico"),
    "programs/regedit/computer.ico": ("copy", "dll/win32/shell32/res/icons/16.ico"),
    "programs/taskmgr/windowsm.ico": ("copy", "base/applications/taskmgr/res/windowsm.ico"),
    "dlls/comctl32/idi_dragarrow.ico": ("draw", "dragarrow"),
    # Event Viewer's launcher has the picture of the console that shows it (ReactOS art, programs/mmc/mmc.rc)
    "programs/eventvwr/eventvwr.ico": ("copy", "wine:programs/mmc/mmc.ico"),
    "programs/sndvol32/asound.ico": ("copy", "base/applications/sndvol32/resources/sndvol32.ico"),
    "programs/sndvol32/lspeak.ico": ("copy", "base/applications/sndvol32/resources/speaker_left.ico"),
    "programs/sndvol32/rspeak.ico": ("copy", "base/applications/sndvol32/resources/speaker_right.ico"),
    "programs/sndvol32/mixrcont.ico": ("copy", "base/applications/sndvol32/resources/sndvol32.ico"),
    "programs/sndvol32/mute.ico": ("copy", "dll/shellext/stobject/resources/4.ico"),
    # the Welcome screen (programs/logonui): ReactOS's NT5 frame, our buttons; magenta is transparent
    "programs/logonui/shine.bmp": ("copy", "base/system/logonui/res/100.bmp"),
    "programs/logonui/topstrip.bmp": ("copy", "base/system/logonui/res/125.bmp"),
    "programs/logonui/bottomstrip.bmp": ("copy", "base/system/logonui/res/126.bmp"),
    "programs/logonui/divider.bmp": ("copy", "base/system/logonui/res/unknown.bmp"),
    "programs/logonui/user.bmp": ("copy", "base/system/logonui/res/unknown2.bmp"),
    # its right edge is that of "To begin, click your user name", which ends 25 pixels before the bitmap does
    "programs/logonui/logo.bmp": ("mark", ((137, 86), (90, 126, 220), 80, (32, 3))),
    "programs/logonui/go.bmp": ("draw", ("button", "go", False)),
    "programs/logonui/go_hot.bmp": ("draw", ("button", "go", True)),
    "programs/logonui/help.bmp": ("draw", ("button", "help", False)),
    "programs/logonui/help_hot.bmp": ("draw", ("button", "help", True)),
    "programs/logonui/turnoff.bmp": ("draw", ("button", "turnoff", False)),
    "programs/logonui/turnoff_hot.bmp": ("draw", ("button", "turnoff", True)),
    "programs/logonui/tile.bmp": ("draw", ("tile",)),
    "programs/logonui/frame.bmp": ("draw", ("frame", False)),
    "programs/logonui/frame_hot.bmp": ("draw", ("frame", True)),
    "programs/logonui/editframe.bmp": ("draw", ("editframe",)),
    "programs/explorer/res_power/dlg_bg.bmp": ("draw", ("powerbg",)),
    "programs/explorer/res_power/flag.bmp": ("mark", ((48, 40), (0, 52, 166), 36, (6, 2))),
}



# Open art added to runtime assets when the image is built (installer/stage-runtime-assets.py), not written here;
# listed so assets/open_assets.json records every piece of third-party art and its notice.
RUNTIME = [
    {"path": "/usr/local/share/fonts/seagull-icons/SeagullFluentIcons.otf (U+F23F)", "kind": "font-glyph",
     "source": "Noto Sans Math 3.000, glyph uni229E (notofonts/notofonts.github.io 55773c3e, "
               "fonts/NotoSansMath/unhinted/ttf/NotoSansMath-Regular.ttf)",
     "license": "SIL OFL 1.1, Copyright 2022 The Noto Project Authors (https://github.com/notofonts/math); the derived "
                "font is OFL; notice installed as OFL-noto-sans-math.txt beside it",
     "note": "the Windows-key notation ⊞ (U+229E SQUARED PLUS) at U+F23F, scaled into Seagull's icon box by "
             "scripts/seagull_key_notation.py; not drawn or traced from any Windows art"},
    {"path": "src/programs/wupdmgr/wupdmgr.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors",
     "note": "original blue arrow shield for Windows Update (also copied to wuaucpl.cpl/wuaucpl.ico and sysdm.cpl/update_main.ico)"},
    {"path": "src/dlls/wuaucpl.cpl/wuaucpl.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/wuaucpl.cpl/update_ok.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/wuaucpl.cpl/update_warn.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/wuaucpl.cpl/update_off.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/sysdm.cpl/update_main.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/sysdm.cpl/update_ok.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/sysdm.cpl/update_warn.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/sysdm.cpl/update_off.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/stobject/update_ready.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/stobject/update_warn.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
    {"path": "src/dlls/stobject/update_off.ico", "kind": "draw",
     "source": "drawn by scripts/generate-update-icons.py",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors"},
]


# Art of our own that nothing uses yet
ART = [
    {"path": "assets/art/mark-boat.svg", "kind": "art", "source": "drawn for this project, from nothing",
     "license": "GPL-2.0-or-later, Copyright 2026 WineExplorer contributors",
     "note": "the mark that is to follow the present one (MARK in scripts/open_assets.py)"},
]


def source_path(src):
    return os.path.join(WINE, src[5:]) if src.startswith("wine:") else os.path.join(ROS, src)


def largest_frame(path):
    im = Image.open(path)
    sizes = sorted(im.info.get("sizes", {im.size}), key=lambda s: s[0])
    small = [s for s in sizes if s[0] <= 48]
    im.size = small[-1] if small else sizes[0]
    return im.convert("RGBA")


def icon2bmp(src, size, bg, out):
    canvas = Image.new("RGB", size, bg)
    icon = largest_frame(source_path(src))
    icon.thumbnail((size[0] - 8, size[1] - 8))
    canvas.paste(icon, ((size[0] - icon.width) // 2, (size[1] - icon.height) // 2), icon)
    canvas.save(out)


def save_ico(frames, out):
    frames[0].save(out, format="ICO", sizes=[f.size for f in frames], append_images=frames[1:])


def signal_icon(level, out):
    """Signal strength: an antenna mast and five rising bars, `level` of them green."""
    frames = []
    for s in (48, 32, 16):
        im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        u = s / 16.0
        d.line([(2 * u, 5 * u), (2 * u, 12 * u)], fill=(40, 40, 40, 255), width=max(1, int(u)))
        d.ellipse([1 * u, 3.5 * u, 3 * u, 5.5 * u], outline=(40, 40, 40, 255), width=max(1, int(u / 2)))
        for i in range(5):
            x0, h = (4.5 + i * 2.3) * u, (2 + i * 2) * u
            box = [x0, 12 * u - h, x0 + 1.6 * u, 12 * u]
            on = i < level
            d.rectangle(box, fill=(40, 170, 40, 255) if on else (200, 200, 200, 255), outline=(60, 60, 60, 255))
        frames.append(im)
    save_ico(frames, out)


def drag_arrow(out):
    """The drag list's insertion mark: a black arrow pointing right, 32 x 32."""
    im = Image.new("RGBA", (32, 32), (0, 0, 0, 0))
    ImageDraw.Draw(im).polygon([(6, 12), (16, 12), (16, 6), (26, 16), (16, 26), (16, 20), (6, 20)], fill=(0, 0, 0, 255))
    save_ico([im], out)


MARK_SIZES = (256, 96, 72, 64, 60, 48, 40, 36, 32, 30, 24, 20, 16)


def mark(spec, out):
    """Our mark from its SVG: an icon with every size the shell asks for from 100 to 200 %, or a bitmap."""
    def draw(size):
        svg = os.path.join(ROOT, MARK_SVG)
        png = subprocess.run(["rsvg-convert", "-w", str(size), "-h", str(size), svg], check=True, capture_output=True).stdout
        return Image.open(io.BytesIO(png)).convert("RGBA")

    if spec is None:
        save_ico([draw(s) for s in MARK_SIZES], out)
        return
    size, bg, pixels, place, *premultiplied = spec   # what draws it with GdiAlphaBlend wants the colours times alpha
    picture = draw(pixels)
    if bg is None:   # 32 bits with alpha
        im = Image.new("RGBA", size, (0, 0, 0, 0))
        im.paste(picture, place)
        if premultiplied: im = Image.merge("RGBA", im.convert("RGBa").split())
    else:
        im = Image.new("RGB", size, bg)
        im.paste(picture, place, picture)
    im.save(out)


def glyph(kind, out):
    """1-bit 23 x 23 button glyphs (black on white): a play triangle or a stop square."""
    im = Image.new("1", (23, 23), 1)
    d = ImageDraw.Draw(im)
    if kind == "play":
        d.polygon([(8, 6), (8, 16), (14, 11)], fill=0)
    else:
        d.rectangle([7, 7, 15, 15], fill=0)
    im.save(out)


KEY = (255, 0, 255)   # transparent in the Welcome screen's 24-bit pictures


def welcome(spec, out):
    """The Welcome screen's buttons, picture frames, selected-tile background and password box (24-bit, magenta
    outside the shapes).  Buttons are 26 x 26 rounded squares with a white glyph and a darker edge; hot is lighter."""
    kind = spec[0]
    if kind == "button":
        glyph_kind, hot = spec[1], spec[2]
        base = {"go": (46, 155, 46), "help": (40, 92, 210), "turnoff": (205, 60, 40)}[glyph_kind]
        if hot: base = tuple(min(255, c + 45) for c in base)
        im = Image.new("RGB", (26, 26), KEY)
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([1, 1, 24, 24], 4, fill=tuple(c // 2 for c in base))   # shadow edge
        d.rounded_rectangle([0, 0, 23, 23], 4, fill=base, outline=(255, 255, 255))
        d.rectangle([2, 2, 21, 9], fill=tuple(min(255, c + 30) for c in base))     # upper shine
        w = (255, 255, 255)
        if glyph_kind == "go":
            d.polygon([(5, 10), (12, 10), (12, 6), (19, 12), (12, 18), (12, 14), (5, 14)], fill=w)
        elif glyph_kind == "help":
            d.arc([7, 4, 16, 13], 180, 90, fill=w, width=2)
            d.line([(12, 13), (12, 15)], fill=w, width=2)
            d.rectangle([11, 17, 13, 19], fill=w)
        else:
            d.arc([5, 5, 18, 18], 300, 240, fill=w, width=2)
            d.line([(11, 3), (11, 11)], fill=w, width=2)
        im.save(out)
    elif kind == "frame":
        hot = spec[1]
        im = Image.new("RGB", (58, 58), KEY)
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([0, 0, 57, 57], 5, fill=(0, 34, 110))
        d.rounded_rectangle([2, 2, 55, 55], 4, fill=(255, 204, 51) if hot else (255, 255, 255))
        d.rectangle([5, 5, 52, 52], fill=(160, 180, 220))
        im.save(out)
    elif kind == "tile":
        # the selected account: dark blue at the left fading to the panel blue at the right, rounded left corners
        w, h = 308, 72
        im = Image.new("RGB", (w, h), KEY)
        grad = Image.new("RGB", (w, h))
        gd = ImageDraw.Draw(grad)
        for x in range(w):
            t = min(1.0, x / (w * 0.75))
            gd.line([(x, 0), (x, h)], fill=tuple(int(a + (b - a) * t) for a, b in zip((20, 58, 166), (90, 126, 220))))
        mask = Image.new("L", (w, h), 0)
        ImageDraw.Draw(mask).rounded_rectangle([0, 0, w + 20, h - 1], 9, fill=255)
        im.paste(grad, (0, 0), mask)
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([0, 0, w + 20, h - 1], 9, outline=(120, 150, 230))
        im.save(out)
    elif kind == "powerbg":
        # Turn off computer / Log Off Windows (explorer's power_mgmt.c): dark blue title band (0-47), the light blue
        # panel with the three buttons and their white labels (48-159), dark blue band with Cancel (160-197)
        w, h = 312, 198
        im = Image.new("RGB", (w, h))
        d = ImageDraw.Draw(im)
        for y in range(h):
            if y < 47: c = tuple(int(a + (b - a) * y / 46) for a, b in zip((0, 60, 180), (0, 44, 150)))
            elif y == 47: c = (130, 160, 240)
            elif y < 160: c = tuple(int(a + (b - a) * (y - 48) / 111) for a, b in zip((96, 132, 226), (74, 110, 210)))
            else: c = tuple(int(a + (b - a) * (y - 160) / 37) for a, b in zip((0, 48, 160), (0, 36, 130)))
            d.line([(0, y), (w, y)], fill=c)
        im.save(out)
    elif kind == "editframe":
        im = Image.new("RGB", (171, 26), KEY)
        d = ImageDraw.Draw(im)
        d.rounded_rectangle([0, 0, 170, 25], 4, fill=(255, 255, 255), outline=(28, 56, 160))
        im.save(out)


def placeholder(desc, size, bg, out):
    """A neutral stand-in: a gray frame with a question mark, so missing art is obvious."""
    if out.endswith(".ico"):
        frames = []
        for s in (48, 32, 16):
            im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
            d = ImageDraw.Draw(im)
            d.rectangle([1, 1, s - 2, s - 2], outline=(110, 110, 110, 255), fill=(230, 230, 230, 255))
            d.text((s // 2 - 3, s // 2 - 6), "?", fill=(80, 80, 80, 255))
            frames.append(im)
        save_ico(frames, out)
    else:
        im = Image.new("RGB", size, bg)
        d = ImageDraw.Draw(im)
        d.rectangle([2, 2, size[0] - 3, size[1] - 3], outline=(110, 110, 110))
        if size[1] >= 20: d.text((size[0] // 2 - 3, size[1] // 2 - 6), "?", fill=(80, 80, 80))
        im.save(out)


def write_manifest(manifest):
    with open(os.path.join(ROOT, "assets", "open_assets.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(manifest, f, indent=1)
        f.write("\n")


def build_mark():
    """The mark's pictures alone; the other rows of assets/open_assets.json stay as they are."""
    with open(os.path.join(ROOT, "assets", "open_assets.json"), encoding="utf-8") as f: manifest = json.load(f)
    rows = {entry["path"]: entry for entry in manifest}
    for target, (kind, src) in sorted(TABLE.items()):
        if kind != "mark": continue
        relative = project_path(target)
        mark(src, os.path.join(ROOT, relative))
        rows[relative].clear()
        rows[relative].update(path=relative, kind=kind, source=MARK_SVG)
        print(relative)
    manifest.extend(entry for entry in ART if entry["path"] not in rows)
    write_manifest(manifest)


def build(paths=()):
    manifest_path = os.path.join(ROOT, "assets", "open_assets.json")
    targets = [(project_path(target), kind, src) for target, (kind, src) in sorted(TABLE.items())]
    selected = {path.replace("\\", "/") for path in paths}
    if selected:
        unknown = selected.difference(relative for relative, _, _ in targets)
        if unknown:
            sys.exit("Unknown open picture paths: " + ", ".join(sorted(unknown)))
        with open(manifest_path, encoding="utf-8") as f:
            previous = {entry["path"]: entry for entry in json.load(f)}

    manifest = []
    for relative, kind, src in targets:
        if selected and relative not in selected:
            manifest.append(previous[relative])
            continue
        out = os.path.join(ROOT, relative)
        entry = {"path": relative, "kind": kind}
        if kind == "copy":
            with open(source_path(src), "rb") as f: data = f.read()
            with open(out, "wb") as f: f.write(data)
            entry["source"] = ("wine/" + src[5:]) if src.startswith("wine:") else "reactos/" + src
        elif kind == "icon2bmp":
            icon2bmp(src[0], src[1], src[2], out)
            entry["source"] = "reactos/" + src[0]
        elif kind == "draw":
            entry["source"] = "drawn by scripts/open_assets.py"
            if isinstance(src, int): signal_icon(src, out)
            elif src == "dragarrow": drag_arrow(out)
            elif src == "blank": save_ico([Image.new("RGBA", (s, s), (0, 0, 0, 0)) for s in (32, 16)], out)
            elif isinstance(src, tuple): welcome(src, out)
            elif src in BITMAPS:
                BITMAPS[src]().save(out)
                entry["source"] = "drawn by scripts/open_pictures.py"
            elif src in ICONS:
                save_ico([draw() for draw in ICONS[src]], out)
                entry["source"] = "drawn by scripts/open_pictures.py"
            else: glyph(src, out)
        elif kind == "mark":
            mark(src, out)
            entry["source"] = MARK_SVG
        else:
            desc, size, bg = src
            if isinstance(size, str) and bg:   # an interim stand-in from Wine, as a bitmap: size, or (size, color)
                icon2bmp(size, *(bg if isinstance(bg[0], tuple) else (bg, (0, 0, 0))), out)
                entry["source"] = "wine/" + size[5:] + " (interim)"
            elif isinstance(size, str):   # an interim stand-in from Wine
                with open(source_path(size), "rb") as f: data = f.read()
                with open(out, "wb") as f: f.write(data)
                entry["source"] = "wine/" + size[5:] + " (interim)"
            else:
                placeholder(desc, size, bg, out)
                entry["source"] = "placeholder"
            entry["wanted"] = desc
        manifest.append(entry)
    manifest.extend(RUNTIME)
    manifest.extend(ART)
    write_manifest(manifest)
    print("wrote %d pictures; %d still wanted" % (len(selected) or len(targets), sum(1 for e in manifest if "wanted" in e)))


if __name__ == "__main__":
    if sys.argv[1:2] == ["build"]: build(sys.argv[2:])
    elif sys.argv[1:] == ["mark"]: build_mark()
    elif sys.argv[1:] == ["list"]:
        for t, (k, s) in sorted(TABLE.items()): print("%-40s %-9s %s" % (t, k, MARK_SVG if k == "mark" else s[0] if isinstance(s, tuple) else s))
    else: print(__doc__)
