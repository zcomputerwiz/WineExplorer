#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
# lab: BNPAD-8 and BNPAD-9 regression check. Opens Notepad's File menu with np-shot.sh (TAG, CAND as there) and fails when
# the menu does not open, loses its items when the pointer leaves it (BNPAD-9), or the menu area holds a thick dark band
# (BNPAD-8): near-black pixels (gray below 25%) that fill a whole 5x5 square. The band was 8 px wide around the menu card;
# text strokes and the 2 px keyboard focus rectangle are thinner and do not count. The menu counts as open when at least
# MINOPEN pixels of the menu area change with the click, and as kept when the card still holds MINTEXT dark (text) pixels
# after the pointer left.
#   usage: np-menu-band.sh                 run Notepad, compare the shots before and after clicking File
#          np-menu-band.sh --shots DIR     the same checks on the shots of an earlier run (02.png, 03.png, 04.png in DIR)
#          np-menu-band.sh --image FILE    only the band count of a screenshot already taken (REGION applies; REGION=
#                                          for none)
# REGION is the ImageMagick crop of the menu area (default 520x560+0+20, the part of the 1280x800 screen with the File
# menu); MAX the number of thick dark pixels allowed (default 50); MINOPEN default 6000 (the card and the page are both near
# white, so mostly the menu text and the covered page text change: about 10000 pixels with every item drawn). CARD is the
# crop of the card's inside (default 205x385+25+85 of the screen), MINTEXT the dark pixels (gray below 50%) it must hold in
# shot 04 (default 2000).
# Prints the counts and PASS or FAIL. Calibrated on lab shots of 2026-12-07/08: band 3972 with the bug, 0 without; text in
# shot 04 188 with BNPAD-9 (only "Open" left), 3452 without (every item, as in shot 03).
c=/home/debian/uwp-u1-20261111/claude
region=${REGION-520x560+0+20}
max=${MAX:-50}
minopen=${MINOPEN:-6000}
card=${CARD:-205x385+25+85}
mintext=${MINTEXT:-2000}
crop=()
[ -n "$region" ] && crop=(-crop "$region" +repage)

band() { # image
    convert "$1" "${crop[@]}" -colorspace gray -threshold 25% -negate -morphology Erode Square:2 \
        -format '%[fx:round(mean*w*h)]' info:
}

if [ "$1" = --image ]; then
    [ -f "$2" ] || { echo "no screenshot $2"; exit 2; }
    n=$(band "$2")
    echo "band $n ($2)"
    if [ "$n" -le "$max" ]; then echo PASS; else echo FAIL; exit 1; fi
    exit 0
fi

# shots: 01 after typing, 02 after the hover, 03 after the click, 04 after a hover outside the menu, which leaves it open
# (each step waits 2.5 s). Shot 03 may show the card with some items not drawn yet, so the open check takes the larger
# change of the two and the band check looks at both; by shot 04 every item is drawn, unless the menu lost them.
if [ "$1" = --shots ]; then
    [ -n "$2" ] && [ -d "$2" ] || { echo "no shots directory '$2'"; exit 2; }
    o=$2
else
    o=$c/shots/${TAG:-band}
    TAG=${TAG:-band} SEQ="m 400,300;c 30,57;m 400,300" bash "$c/np-shot.sh" > /dev/null
fi
for s in 02 03 04; do [ -f "$o/$s.png" ] || { echo "FAIL (no screenshot $o/$s.png)"; exit 2; }; done
tmp=$(mktemp -d)
convert "$o/02.png" "${crop[@]}" "$tmp/before.png"
opened=0 worst=0
for s in 03 04; do
    convert "$o/$s.png" "${crop[@]}" "$tmp/after.png"
    changed=$(compare -metric AE -fuzz 5% "$tmp/before.png" "$tmp/after.png" null: 2>&1 | cut -d' ' -f1)
    changed=${changed%.*}
    case "$changed" in ''|*[!0-9]*) rm -rf "$tmp"; echo "FAIL (compare $s: $changed)"; exit 2;; esac
    n=$(band "$o/$s.png")
    case "$n" in ''|*[!0-9]*) rm -rf "$tmp"; echo "FAIL (band count $s: $n)"; exit 2;; esac
    echo "$s: menu changed $changed band $n"
    [ "$changed" -gt "$opened" ] && opened=$changed
    [ "$n" -gt "$worst" ] && worst=$n
done
rm -rf "$tmp"
text=$(convert "$o/04.png" -crop "$card" +repage -colorspace gray -threshold 50% -negate -format '%[fx:round(mean*w*h)]' info:)
case "$text" in ''|*[!0-9]*) echo "FAIL (text count 04: $text)"; exit 2;; esac
echo "04: menu text $text"
echo "shots in $o"
if [ "$opened" -lt "$minopen" ]; then echo "FAIL (menu did not open)"; exit 1; fi
if [ "$text" -lt "$mintext" ]; then echo "FAIL (menu lost its items after the pointer left)"; exit 1; fi
if [ "$worst" -gt "$max" ]; then echo "FAIL (band)"; exit 1; fi
echo PASS
