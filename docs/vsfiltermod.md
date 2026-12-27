# VSFilterMod compatibility

Use this mode for ASS scripts written for the
[Masaiki/VSFilterMod fork](https://github.com/Masaiki/VSFilterMod).
Both filters include it. You can try it without installing another DLL.

## Enable MOD mode

Select [VSFilter (legacy)](../README.md#subtitle-rendering) in the active filter's
properties, then set **VSFilter compatibility** to **VSFilterMod** on the same tab.

The filter remembers the compatibility mode when you switch to libass.
It takes effect again when you return to VSFilter. Choose **xy-VSFilter (default)**
to use standard ASS tag names.

Both VSFilter modes use the same renderer for standard ASS, including
`\frx` and `\fry` perspective. MOD enables the extended syntax below.
Drawing precision (`\p1`, `\p2`, etc.) and opaque boxes no longer change
the camera distance.

MOD also accepts negative `Spacing` in styles. The default mode treats
it as zero. Use an inline override such as `\fsp-4` to tighten spacing
in both modes.

Set both `LayoutResX` and `LayoutResY` in `[Script Info]` to keep the
same perspective when resizing a video. Missing or invalid pairs use
the original video size. Keep `PlayResX` and `PlayResY` for script
coordinates. Layout resolution also affects blur and unscaled borders
and shadows. See the [layout example](vsfiltermod-reference.md#projection-and-layout)
before adjusting older MOD scripts.

Automatic detection would be ambiguous. For example, MOD interprets `\rnd20`
as random displacement. In xy mode, the same text starts with the standard
`\r` style reset followed by the style name `nd20`.

MOD mode follows the [corrected behavior](vsfiltermod-reference.md) of the
Masaiki fork. Older builds can produce different pixels for the same script.
If you use reference screenshots, compare them again before updating your
baseline. Check scripts that compensated for these differences.

- Use ASS BGR colors for solid overrides and transitions out of gradients.
- Specify moving `\org` and `\movevc` times in milliseconds at any resolution.
- Use the same Y coordinates for vector and rectangular clips. A zero
  `\movevc` offset leaves the mask unchanged.
- Repeated initial control points in `\moves3` and `\moves4` give a slow
  start. Use `\pos` for a stationary subtitle.
- Use the same `\kf` or `\K` duration for a lyric and its blurred copy.
  Both sweep across the same path, even with different outlines.
- Inline `\fscx` and `\fscy` keep fractional percentages. To reproduce
  the old scale, remove the fractional part of the tag value.
- Fractional `\be` strengths now give a partial edge blur pass. For the
  two full passes previously produced by `\be1.9`, use `\be2`. A small
  Gaussian blur such as `\blur0.33` leaves the gradient bounds unchanged.
- Fractional karaoke times accumulate across syllables. Two consecutive
  `\k1.25` tags now put the next syllable at 25 ms.
- Remove manual corrections for a drifting horizontal line or a rotation
  that ends a pixel away after a full turn. Multi-turn animations still
  complete all their turns.
- A single-color gradient now matches a solid fill with the same opacity.
  Remove any extra color or alpha adjustment used to compensate for it.
- Ordinary static rotations also use a more accurate value of π. Check
  antialiased edges, especially with `\distort` or `\z` perspective.
  Multicolor gradients can differ by a channel level after rounding.
- `Banner` controls horizontal movement and `Scroll` controls vertical
  movement. A simultaneous `\move` still controls the other coordinate.
- Remove manual one-pixel extensions to full-screen rectangular clips.
  A zero-duration syllable after `\kt` keeps its own start time.

Rotated jitter now gives the same position on a seek as during playback.

## Try an effect

Paste one of these examples into the **Text** field of an ASS dialogue event.
The braces and backslashes are part of the subtitle text.

### Four-color gradient

```ass
{\1vc(&H0000FF&,&H00FF00&,&HFF0000&,&HFFFFFF&)}Four colors
```

The four values set the corner colors of the primary fill. ASS uses BGR
order, so `&H0000FF&` is red. Use `\1va` to vary transparency across the fill.

### Curved motion

```ass
{\an7\moves3(10,40,100,80,240,40)}Moving
```

The text starts at `(10,40)` and ends at `(240,40)`. The middle point
`(100,80)` controls the curve. Coordinates use the script's resolution.

### Image fill

```ass
{\1img(texture.png,0,0)}Image fill
```

Put `texture.png` beside the external ASS file. The last two arguments are
horizontal and vertical image offsets. Fractional offsets participate in
animation and are truncated toward zero for sampling. **Only PNG images are supported**,
including images embedded in the ASS `[Graphics]` section.

Inside `\t`, the new image appears at the transform start. The offsets
then animate. Put the image tag outside the transform if the texture
should be visible from the start of the event. Transparent parts of the
fill show the video through the letter, and texture tiles line up at
their first column.

If you see the wrong image, check for a duplicate name. For a relative path,
the renderer tries these locations in order until it can decode the image.

1. A matching resource in `[Graphics]`
2. The host application's current working directory
3. The resource directory supplied by Aegisub, when running in Aegisub
4. The directory containing the subtitle file

If the image is missing, check its dimensions. Neither side may exceed
16,384 pixels, and the decoded RGBA image must fit in 128 MiB.

## Supported extensions

| Effect | Tags |
| --- | --- |
| Image fills | `\1img` through `\4img` |
| Color gradients | `\1vc` through `\4vc` |
| Alpha gradients | `\1va` through `\4va` |
| Transformations | `\distort`, `\frs`, `\fsvp`, `\z` |
| Motion | `\mover`, `\moves3`, `\moves4`, `\movevc` |
| Jitter and random effects | `\jitter`, `\rnd`, `\rndx`, `\rndy`, `\rndz`, `\rnds` |
| Uniform scaling | `\fsc120` sets both horizontal and vertical scale to 120%. |
| Position with depth | `\pos(x,y,z)` adds a Z coordinate to the usual two-dimensional position. |
| Moving rotation origin | `\org(x1,y1,x2,y2)` moves the origin between two points. The six-argument form adds start and end times. |

Some scripts can render differently from Masaiki/VSFilterMod. If you
[report a difference](https://github.com/Masaiki/xy-VSFilter/issues), include
a short ASS sample, any required image resources, a timestamp and screenshots
of the expected and actual results.

[Back to the playback guide](../README.md#subtitle-rendering) · [Source and license](../NOTICE-VSFilterMod.md)
