# VSFilterMod rendering reference

[Playback guide](vsfiltermod.md) / [Source and license](../NOTICE-VSFilterMod.md) / [Pixel tests](../test/pixel_regression/README.md)

MOD mode targets the ASS extensions in
[Masaiki/VSFilterMod](https://github.com/Masaiki/VSFilterMod).
The comparison build was a local x64 Release (MOD) build of that fork at
`c19277af18acd218bd3ac920ef424f7c6914834c`. This revision includes fixes
made after the archived build. The revision matters because the DLL file
version alone does not identify the rendering behavior.

## Changes from older fork builds

Scripts that compensated for the behavior at `990ae2b` may need adjustments.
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

- **Karaoke.** The primary color includes the divider pixel. Its position
  depends on the painted width and blur expansion. The last red pixel at
  row 125 is X=181 at 1 s in the example below, or X=193 with `\blur8`.
- **Edge blur.** `\be1.9` has the same effect as `\be1`. MOD parses the
  integer target before rounding an interpolated value.
- **Direct BGR32.** With a white fill over gray (128,128,128), `\1a&H80&`
  yields (192,192,192). Direct MOD draws use weights of `256 - opacity`
  and `opacity + 1` followed by a right shift of eight bits.
- **Text scale.** For a measured width of 3120, a 115% scale gives 449
  eighth-pixels. The cache retains the unscaled measurements so each
  compatibility mode applies its own rounding order.
- **B-splines.** Grouping the outer control points and summing endpoint
  coefficients in pairs affects truncation at 1/64-pixel boundaries.
  The scanline cache separates MOD and default xy results.

```ass
{\an7\bord0\shad0\p1\pos(100,100)\1c&HFF&\2c&HFF00&\kf200}m 0 0 l 160 0 160 50 0 50
```

## Reproducing the comparisons

The [CSRI tests](../test/unit_test/overall_test.cpp) cover rendering and
playback order. The [font tests](../test/unit_test/test_font_fallback.h)
check scaling across modes.

Use `vsfilter_textsub_mod` in xy-VSFilter and the fork's default CSRI
renderer. Pass identical ASS bytes to both. For the synthetic comparison,
generate the 45 fixtures with [regression.py](../test/pixel_regression/regression.py)
and render from their directory so both DLLs can find `texture.png`.

Use 320x240 and 640x360 BGR32 frames. Before each request, fill the buffer
with byte 128, byte 0 or the repeating sequence 0 through 255. Start a
fresh instance for each script, size and background. Request 0, 0.01,
0.333, 0.5, 1, 1.999, 2, 0.5, 0.5, 0.333 and 0 seconds in that order.

All 2,970 sampled frames matched byte for byte on the x64 Release test
machine. These checks include repeated requests and backward seeks.
Other hosts, installed fonts and pixel formats require separate testing.
