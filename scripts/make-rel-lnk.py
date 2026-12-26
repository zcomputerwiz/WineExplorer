#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Create a minimal .lnk file containing only a RelativePath (no LinkInfo/IDList)
to exercise ShellLink_UpdatePath during IPersistFile::Load (S2)."""
import struct
import sys


def make_rel_lnk(out_path, rel_path):
    # ShellLinkHeader (76 bytes)
    clsid = bytes([
        0x01, 0x14, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00,
        0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46,
    ])
    # LinkFlags: HasRelativePath (0x08) | IsUnicode (0x80)
    link_flags = 0x08 | 0x80
    header = struct.pack("<I", 0x4C) + clsid + struct.pack("<II", link_flags, 0)
    header += b"\x00" * 24  # timestamps
    header += struct.pack("<IIIHH", 0, 0, 1, 0, 0)  # FileSize, IconIndex, ShowCommand, HotKey, Reserved
    header += b"\x00" * 8  # Reserved2, Reserved3
    assert len(header) == 76

    # StringData: CountCharacters (uint16) + UTF-16LE chars (no NUL)
    rel_u16 = rel_path.encode("utf-16-le")
    string_data = struct.pack("<H", len(rel_path)) + rel_u16

    with open(out_path, "wb") as fp:
        fp.write(header + string_data)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(2)
    make_rel_lnk(sys.argv[1], sys.argv[2])
