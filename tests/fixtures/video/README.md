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
