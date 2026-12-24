# Media files for tests

Made by `make.sh` with Debian's ffmpeg: two seconds of a 440 Hz tone, and in `picture.mp4` ffmpeg's test picture. The same bytes come out each time.

| File | What it is | Needs in the image |
|---|---|---|
| `tone.wav` | PCM, mono, 22050 Hz | gstreamer1.0-plugins-good |
| `tone.flac` | FLAC, stereo | gstreamer1.0-plugins-good |
| `tone.mp3` | MP3, stereo | gstreamer1.0-plugins-good |
| `tone.m4a` | AAC in MP4 | gstreamer1.0-plugins-good, gstreamer1.0-libav |
| `picture.mp4` | H.264 and AAC in MP4, 320x240 | gstreamer1.0-plugins-good, gstreamer1.0-libav |
| `unknown.wav` | a correct WAV file in a format that does not exist | cannot be played anywhere: the application has to say so |

`MediaPlayer` on Windows 11 opens the first five and fails with `SourceNotSupported`, 0xc00d5212 for the last one (KNOWN_BUGS BXAML-104).
