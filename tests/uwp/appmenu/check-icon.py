# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""check-icon.py ICO SIZES MIDDLE [CORNER]: are these the pictures of the icon, with these colors (rrggbb, opaque) in the middle and
in the corner? Without CORNER the corner is not looked at."""
import struct
import sys

data = open(sys.argv[1], 'rb').read()
wanted = [int(size) for size in sys.argv[2].split(',')]
reserved, kind, count = struct.unpack_from('<HHH', data)
bad = (reserved, kind) != (0, 1)
sizes = []
for i in range(count):
    width, height, _, _, planes, bits, length, offset = struct.unpack_from('<BBBBHHII', data, 6 + i * 16)
    size = width or 256
    sizes.append(size)
    head = struct.unpack_from('<IiiHHIIiiII', data, offset)
    stride = (size + 31) // 32 * 4
    if (width != height or head[:5] != (40, size, size * 2, 1, 32) or length != 40 + size * size * 4 + stride * size or
            offset + length > len(data)):
        print('picture', size, 'is damaged')
        bad = True
        continue
    for name, x, y, color in [('middle', size // 2, size // 2, sys.argv[3])] + [('corner', 0, 0, c) for c in sys.argv[4:]]:
        at = offset + 40 + ((size - 1 - y) * size + x) * 4
        blue, green, red, alpha = data[at:at + 4]
        if alpha != 255 or '%02x%02x%02x' % (red, green, blue) != color:
            print('picture %d, %s: %02x%02x%02x alpha %d, expected %s' % (size, name, red, green, blue, alpha, color))
            bad = True
if sizes != wanted:
    print('sizes', sizes, 'expected', wanted)
    bad = True
sys.exit(bad)
