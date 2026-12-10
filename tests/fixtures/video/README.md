# Synthetic AV1 playback fixture

`av1.mkv` has 15 frames at 5 fps and a 64×48 8-bit 4:2:0 AV1 track. It uses
original solid colors. The changes at 1.0 s and 2.2 s let the QEMU regression
check frame progression. SHA-256
`92101d864febe8147b328a8405591f364e118f2b2c29e301f679eb77183db412`.

The source RGB data and encoder command are reproducible on the host.

```sh
python3 - <<'PY' > av1.rgb
import sys
for rgb, frames in [((224, 32, 32), 5), ((32, 192, 80), 6), ((32, 64, 224), 4)]:
    sys.stdout.buffer.write(bytes(rgb) * (64 * 48 * frames))
PY
ffmpeg -v error -f rawvideo -pixel_format rgb24 -video_size 64x48 \
  -framerate 5 -i av1.rgb -an -c:v libaom-av1 -pix_fmt yuv420p \
  -threads 1 -cpu-used 8 -crf 27 -g 15 -map_metadata -1 \
  -fflags +bitexact -flags:v +bitexact -y av1.mkv
```

The fixture was encoded with FFmpeg 7.1 from imageio-ffmpeg 0.6.0.
Different encoder builds may generate different bytes.

## VGA video and PCM

`av1pcm.mkv` contains 16 frames of 640×480 8-bit 4:2:0 AV1 at 8 fps
and two seconds of mono, signed 16-bit PCM at 48 kHz. A moving square
and three backgrounds exercise interframe decoding. A 440 Hz tone
checks the signal captured from AC’97. SHA-256
`1c5598b729e75a1419e6e84d9cf2857b50b3a1c8469fe5d8484fe20082063bab`.

```sh
python3 - <<'PY'
import math
import struct

colors = ((224, 32, 32), (32, 192, 80), (32, 64, 224))
with open('video.rgb', 'wb') as video:
    for i in range(16):
        color = colors[0 if i < 6 else 1 if i < 11 else 2]
        frame = bytearray(bytes(color) * (640 * 480))
        for row in range(440, 456):
            offset = (row * 640 + 42 + i * 30) * 3
            frame[offset:offset + 48] = b'\xff' * 48
        video.write(frame)
with open('sound.pcm', 'wb') as audio:
    for i in range(96000):
        sample = round(8000 * math.sin(2 * math.pi * 440 * i / 48000))
        audio.write(struct.pack('<h', sample))
PY
ffmpeg -v error -f rawvideo -pixel_format rgb24 -video_size 640x480 \
  -framerate 8 -i video.rgb -f s16le -ar 48000 -ac 1 -i sound.pcm \
  -c:v libaom-av1 -pix_fmt yuv420p -threads 1 -cpu-used 8 -crf 27 -g 16 \
  -c:a pcm_s16le -map_metadata -1 -fflags +bitexact -flags:v +bitexact \
  -flags:a +bitexact -y av1pcm.mkv
```
