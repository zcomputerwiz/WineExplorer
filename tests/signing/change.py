#!/usr/bin/env python3
"""change.py SIGNED.exe OUTDIR: copies of a signed program that no check may accept (section c5_signed of scripts/test_sysrun_server.sh)

  changed.exe  one byte of the program is another one
  cut.exe      the signature is gone
  moved.exe    the program is another one and the signature's contents name its hash, but the signature was made for other contents

SPDX-License-Identifier: GPL-2.0-or-later
Copyright 2026 WineExplorer Desktop Environment Project
"""
import hashlib, os, struct, sys


def layout(b):
    pe = struct.unpack_from('<I', b, 0x3c)[0]
    plus = struct.unpack_from('<H', b, pe + 24)[0] == 0x20b
    entry = pe + 24 + (112 if plus else 96) + 4 * 8      # the security directory
    return pe + 24 + 64, entry, struct.unpack_from('<II', b, entry)


def authenticode_hash(b):
    checksum, entry, (offset, size) = layout(b)
    end = offset or len(b)
    return hashlib.sha256(bytes(b[:checksum] + b[checksum + 4:entry] + b[entry + 8:end])).digest()


signed, out = open(sys.argv[1], 'rb').read(), sys.argv[2]
_, entry, (offset, size) = layout(signed)
assert size and offset + size == len(signed)
old = authenticode_hash(signed)
assert signed.count(old) == 1, 'the hash is not in the signature'

changed = bytearray(signed)
changed[0x50] ^= 1                                       # the text of the DOS program
open(os.path.join(out, 'changed.exe'), 'wb').write(changed)
open(os.path.join(out, 'moved.exe'), 'wb').write(bytes(changed).replace(old, authenticode_hash(changed)))
cut = bytearray(signed[:offset])
struct.pack_into('<II', cut, entry, 0, 0)
open(os.path.join(out, 'cut.exe'), 'wb').write(cut)
