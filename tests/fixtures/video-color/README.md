# Neutral video regression fixtures

These original, silent test clips were generated for LampaUa. They contain black,
near-black, gray and bright gray rectangles, including encoded black bars.
There is no third-party film, soundtrack or recording in these files.

- `neutral-1080p-h264.mp4`: 1920x1080 H.264, 8-bit YUV 4:2:0, three seconds.
- `neutral-2160p-hevc-hdr.mp4`: the same neutral layout upscaled to 3840x2160,
  HEVC 10-bit YUV 4:2:0, BT.2020/PQ metadata, three seconds. This is a synthetic
  HDR-tagged neutral test, not a reference HDR mastering chart.

The layout at 1920x1080 starts with black. An 820-pixel-tall near-black band
starts at y=130, with three 400x700 rectangles at x=120/600/1080, y=160,
using RGB codes 32/128/224. The near-black band uses code 8.
The test renders the clips to 256x180 to exercise both encoded and output bars.

The files are distributed under the repository's GPL-3.0-or-later license.
