# VSFilterMod rendering reference

[Playback guide](vsfiltermod.md) / [Source and license](../NOTICE-VSFilterMod.md) / [Pixel tests](../test/pixel_regression/README.md)

MOD mode targets the ASS extensions in
[Masaiki/VSFilterMod](https://github.com/Masaiki/VSFilterMod).
The Release (MOD) comparisons use fork commit
`3531836702509cef43abf1c44c290fc0122148a6`.
[`d7e24cb`](https://github.com/Masaiki/VSFilterMod/commit/d7e24cb60534fc757f5089395b828bdb82347c0f)
is the last comparison point **before** these changes. Record the revision
and local changes on both sides. Different builds can share a DLL version.

## Precision changes since d7e24cb

The parser keeps continuous values through animation. Each operation uses
the units of its output. The following checks use equal script and video
sizes unless a scale is specified.

| Operation | Expected result |
| --- | --- |
| Text | `\fs32.9` matches 32.9 in the style. At size 32, `\fs+1.9` gives 38.08. GDI measures and draws `\frs` in tenths of a degree. `\fsvp-1.9` moves by −1.875 before applying the baseline. |
| Karaoke | `\k`, `\K`, `\kf` and `\ko` accumulate fractions of a centisecond in 100 ns ticks. `\kt` resets the clock. Whole milliseconds are taken from each cumulative boundary, so `\k1.25` twice gives 25 ms. |
| Animation | Explicit times for `\t` are whole milliseconds. Acceleration may be fractional. Each nested transform restores the enclosing clock. Angles are interpolated before wrapping, so a 0° to 720° animation still makes two turns. |
| Motion | Interpolate in script coordinates before snapping positions to eighth-pixels. A horizontal curve at Y=60 stays there. For an explicit equal, positive start and end time, motion changes just after that instant. |
| Clips and drawings | Floor rectangular edges after scaling. X=20.5 at 4× gives 82. Vector coordinates snap to 1/64 pixel after scaling. `\pbo` accepts a fractional baseline. Mask translations truncate toward zero, so `\movevc(0,0,1.9,0,0,1000)` first moves at 527 ms. |
| Random displacement | `\rnd` and `\jitter` use the interpolated amplitude in eighth-pixels. The jitter period is specified in milliseconds and rounded to 100 ns ticks. `33.9` gives 339,000 ticks. `\rnds` uses hexadecimal seeds and `\jitter` uses decimal seeds. |
| Paint | Interpolate corner differences and combine opacity with a denominator of 255. Four equal corners match a solid, including during fades. White at `\1a&H80&` on gray 128 gives 192 in direct BGR32. This calculation precedes the final video blend. |
| PNG offsets | Interpolate first, then truncate toward zero and wrap at the image dimensions. At 250 ms of a one-second transform from 0.9 to 1.9, the offset is 1.15 and samples pixel 1. Omitting both target offsets animates back to (0,0). |

PNG alpha and layer opacity use the same nearest-integer product as gradient
opacity and fade. For example, 128 × 127 / 255 gives 64. Repeating a gradient
or changing a parameter without changing its sampled value keeps one
continuous gradient across adjacent text. A different paint still starts a
new run. Nonfinite numeric overrides use zero, like other invalid numbers.

## Checks for combined effects

- For `Banner;5` and `Scroll up;0;360;5`, apply movement first. The effect
  replaces only its own axis. At the midpoint of a three-second event,
  `\move(100,100,300,200)` and `\pos(200,150)` produce the same position.
- An explicit `\kt150\k0` starts a syllable at 1.5 s even if it shares
  the preceding paint. A style override alone can continue a syllable.
- A clip animated from X=0 to X=100 over 1 s reaches 29 at 290 ms. A
  full-width clip at PlayResX=854 still includes X=1919 at 1920 pixels.
- In `\t(1000,2000,\1img(tile.png,4,0))`, keep the previous fill until
  1 s. Select the image at 1 s and interpolate the offsets until 2 s.
  Transparent texels expose the video inside an outlined glyph. The
  first texture column uses the same vertical weights as the others.

## Changes from older fork builds

Compared with [`c19277a`](https://github.com/Masaiki/VSFilterMod/commit/c19277af18acd218bd3ac920ef424f7c6914834c),
the sweep in `\kf` and `\K` follows the transformed path. Blur, outlines and
clipping leave the sweep speed unchanged. Inline `\fscx` and `\fscy` now
preserve fractional percentages, including animation targets.

Two checks require the fixes after `b65ef90`. `\pos(60,80,4)` must match
`\pos(60,80)\z4`. For image fills, `\1a&H40&\1img(texture.png,0,0)`
must match the reverse tag order, including during a fade. Build `b65ef90`
can misplace the first example and discard the alpha in the second.

Scripts that compensated for the behavior at
[`990ae2b`](https://github.com/Masaiki/VSFilterMod/commit/990ae2b7a8213a22b2e0d59952d84d0a3358d605)
may need adjustments.
The following examples use a three-second event with no border or shadow,
matching 640x480 PlayRes and output unless specified.

| Case | Expected output |
| --- | --- |
| `\1vc(FF,FF00,FF0000,FFFFFF)\1c&HFF&` | The main fill is red and keeps the specified opacity. The secondary layer keeps its own settings. |
| `\1vc(FF,FF00,FF0000,FFFFFF)\t(0,1000,\1c&HFF&)` | The transition ends in red. ASS colors remain in BGR order until output conversion. |
| `\frz20\jitter(9,8,7,6,250,32)` | Seeking to 500 ms gives the same frame as playing through 0 and 250 ms. |
| `\an7\moves3(40,100,40,100,240,100,0,1000)` | X reaches 90 at 500 ms and 240 at 1 s, even though the first two points coincide. |
| `\an7\moves4(40,100,40,100,140,100,240,100,0,1000)` | X reaches 102.5 at 500 ms and 240 at 1 s. |
| `\org(100,100,180,100,200,1000)\frz45` | The rotation center reaches script X=140 at 600 ms and X=180 at 1 s. Doubling the output size leaves these times unchanged. |
| `\movevc(14,0,14,24)` | At 250 ms the offset is (14,2). A stationary coordinate stays exact throughout the animation. |
| `\clip(m 30 30 l 60 30 60 60 30 60)` | Rows 30-59 match the equivalent rectangle. A zero offset preserves the first source row and column. |

Moving masks sample the original canvas. Pixels outside it remain visible
for inverse clips. The six-argument form of `\movevc` uses milliseconds,
as does the six-argument form of `\org`.

## Rasterization checks

- **Karaoke.** The primary color includes the divider pixel. At row 125 in
  the example below, the last red pixel is X=140, 180 and 220 at 0.5, 1
  and 1.5 s respectively, with or without `\blur8`. At 2 s the entire halo
  turns red. With `\clip(130,90,239,161)`, only green is visible at 0.25 s.
- **Axis scale.** `\fscx0.9\fscy0.9` matches `\fsc0.9` on the same rectangle.
  Starting at 100%, `\t(0,2000,\fscx101.5\fscy101.5)` reaches 100.75% at 1 s.
- **Edge blur.** Round the final nonnegative pass count, with halves
  rounded up. `\be0.49`, `\be0.5`, `\be1.5` and `\be1.9` give 0, 1, 2 and
  2 passes. Starting from zero, `\t(0,2000,\be3.8)` gives 2 at 800 ms.
- **Small Gaussian blur.** Any positive `\blur` expands the MOD raster.
  In the rectangle below, replace the karaoke and color tags with
  `\1vc(0,FFFFFF,0,FFFFFF)\blur0.1`. On gray (128,128,128), pixel (259,125)
  has gray level 248 instead of 250. With a solid white fill and `\blur0.33`,
  pixel (100,125) has gray level 253. Classic xy keeps its existing threshold.
- **Direct BGR32.** With a white fill over gray (128,128,128), `\1a&H80&`
  yields (192,192,192). Direct MOD draws use weights of `256 - opacity`
  and `opacity + 1` followed by a right shift of eight bits.
- **Dense drawings.** With 512 or more simple polygons, workers draw
  separate horizontal bands in script order. Direct BGR32 draws blend
  into the original video pixels, including when mixed with text. MOD
  bitmap output keeps separate regions for mixed scenes. Adding an
  offscreen polygon to cross the threshold must leave visible pixels unchanged.
  Curved motion and geometry-only MOD tags can use the same path. Direct
  BGR32 also prepares upcoming dense segments while subtitles are visible.
- **Layered gradients.** Direct BGR32 workers can draw separate regions
  and split tall regions with at least 256 items into horizontal bands.
  Each band uses the original gradient coordinates and layer order.
- **Motion and frame reuse.** On bitmap output, a cached frame can last
  only until the next change in position, rotation origin, clip or paint.
  Jitter uses absolute playback time. A bitmap can be reused until the
  earliest jitter change across all words. Sub-millisecond periods bypass
  frame reuse. Direct BGR32 always blends into the current video frame.
- **Text and drawings.** Lookahead and cold draws use the same glyph
  orientation for spaced text with `\frs`. A final rotation or color transform
  on a simple drawing can reuse its endpoints with depth, distortion,
  random displacement or a moving rotation origin.
- **Clipped gradients and images.** Multiply the shape coverage, clip
  coverage and paint opacity before rounding. Rounding the two masks first
  changes pixels where the path and clip both partially cover an edge.
- **Text scale.** For a measured width of 3120, a 115% scale gives 449
  eighth-pixels. The cache retains the unscaled measurements so each
  compatibility mode applies its own rounding order.
- **B-splines.** Evaluate each endpoint directly from its three control
  points as `(a + 4*b + c) / 6`. Adjacent segments now agree on the point
  before truncation. The scanline cache separates MOD and classic xy.

```ass
{\an7\bord0\shad0\p1\pos(100,100)\1c&HFF&\2c&HFF00&\kf200}m 0 0 l 160 0 160 50 0 50
```

## Reproducing the comparisons

The [CSRI tests](../test/unit_test/overall_test.cpp) cover rendering and
playback order. The [font tests](../test/unit_test/test_font_fallback.h)
check scaling across modes.

Run the following from a scratch directory in a Visual Studio 2022
Developer PowerShell with v143, MFC/ATL and a Windows SDK installed.
Use a separate checkout at `d7e24cb` for the historical baseline.

```powershell
git clone https://github.com/Masaiki/VSFilterMod.git
Set-Location VSFilterMod
git switch --detach 3531836702509cef43abf1c44c290fc0122148a6
msbuild VSFilterMod.sln /m '/p:Configuration=Release (MOD)' /p:Platform=x64 /p:PlatformToolset=v143 /p:WindowsTargetPlatformVersion=10.0
```

Use `bin/x64/VSFilter/Release (MOD)/VSFilterMod.dll` as the reference.
From the xy-VSFilter root, run
`python test/pixel_regression/regression.py generate` with Pillow installed.
Use the 45 ASS files in `bin/pixel-regression/fixtures` and render from
that directory so both DLLs can find `texture.png`.

Select `vsfilter_textsub_mod` in xy-VSFilter and the default CSRI renderer
in the reference DLL. Pass identical ASS bytes through `csri_open_mem` and
compare the complete frame buffers after each call to `csri_render`.
This comparison uses two CSRI renderers. The native pixel runner uses a
different set of backgrounds.

Use 320x240 and 640x360 BGR32 frames. Before each request, fill the buffer
with byte 128, byte 0 or the repeating sequence 0 through 255. Start a
fresh instance for each script, size and background. Request 0, 0.01,
0.333, 0.5, 1, 1.999, 2, 0.5, 0.5, 0.333 and 0 seconds in that order.

On x64 Release, all 2,970 frames matched byte for byte. The reference
changed the background in 2,664 frames (2,660 at `d7e24cb`). The sample
includes repeated requests and backward seeks. A separate CSRI-to-CSRI
comparison of 874 samples from the 34 ASS files under `test/` also matched.
Both renderers received identical timestamps, including event boundaries.
Other hosts, installed fonts and pixel formats require separate testing.
