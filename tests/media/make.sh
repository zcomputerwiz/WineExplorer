#!/bin/bash
# WineExplorer - makes the media files of this folder
# Copyright 2026 WineExplorer contributors
# SPDX-License-Identifier: GPL-2.0-or-later
#
# make.sh [FOLDER]: two seconds of a 440 Hz tone, and a test picture, in the formats that applications have to play, and a file that nobody can
# decode. Needs Debian's ffmpeg and python3. Nothing here comes from anywhere else.
set -e
out=${1:-$(dirname "$0")}
tone=(-f lavfi -i "sine=frequency=440:duration=2:sample_rate=44100")
picture=(-f lavfi -i "testsrc=duration=2:size=320x240:rate=25")
run() { ffmpeg -hide_banner -loglevel error -y -bitexact "$@"; }

run "${tone[@]}" -ac 1 -ar 22050 -c:a pcm_s16le "$out/tone.wav"
run "${tone[@]}" -ac 2 -c:a flac "$out/tone.flac"
run "${tone[@]}" -ac 2 -c:a libmp3lame -b:a 96k "$out/tone.mp3"
run "${tone[@]}" -ac 2 -c:a aac -b:a 96k "$out/tone.m4a"
run "${picture[@]}" "${tone[@]}" -c:v libx264 -profile:v main -pix_fmt yuv420p -g 25 -c:a aac -ac 2 -b:a 96k -movflags +faststart "$out/picture.mp4"

# A correct WAV file whose sound has a format that does not exist: the application has to say that it cannot be played.
python3 -I - "$out/unknown.wav" <<'EOF'
import struct
import sys

data = bytes(range(256)) * 64
fmt = struct.pack('<HHIIHH', 0x7eee, 2, 44100, 16000, 4, 4)
body = b'WAVE' + b'fmt ' + struct.pack('<I', len(fmt)) + fmt + b'data' + struct.pack('<I', len(data)) + data
with open(sys.argv[1], 'wb') as f:
    f.write(b'RIFF' + struct.pack('<I', len(body)) + body)
EOF
