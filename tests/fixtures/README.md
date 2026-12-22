# Audio fixtures (test_audio_decode)

Made here with ffmpeg from sine waves written by a few lines of Python: our own files, free to use for anything.
The signal is 440 Hz at 0.5 on the left and 880 Hz at 0.25 on the right; the mono files are 440 Hz at 0.5.

| File | What | Frames | Made with |
|---|---|---|---|
| `sine.flac` | 44.1 kHz stereo 16-bit | 22050 | `ffmpeg -bitexact -c:a flac -compression_level 12` |
| `sine_cbr.mp3` | 44.1 kHz stereo, 128 kbit/s, ID3v2 tag, Info tag | 22050 | `-c:a libmp3lame -b:a 128k` |
| `sine_vbr.mp3` | 48 kHz mono, VBR, no ID3, Xing tag | 24000 | `-c:a libmp3lame -q:a 4 -id3v2_version 0` |
| `sine.ogg` | 44.1 kHz stereo Vorbis | 22050 | `-c:a libvorbis -q:a 4` |
| `opus.ogg` | 48 kHz mono Opus (the refusal case) | | `-c:a libopus -b:a 32k` |
