# Configuring xy-VSFilter and XySubFilter

[Installation](../README.md#installation) · [Renderer selection](../README.md#subtitle-rendering) · [VSFilterMod](vsfiltermod.md)

Start playback and open the active filter's properties from the player's filter
list. **xy-VSFilter** appears as **DirectVobSub**. In XySubFilter, check
**Main → Actual backend** before changing settings. A non-ASS/SSA text track
can use VSFilter even when you selected libass for ASS/SSA.

If an external ASS/SSA file opens in VSFilter unexpectedly, check its encoding.
The libass path accepts UTF-8 or UTF-16/UTF-32 with a byte order mark.
For older files in GBK or Shift-JIS, open the file with the correct encoding
in a text editor and save a copy as UTF-8.

**Upgrading from [20261216](https://github.com/Masaiki/xy-VSFilter/releases/tag/20261216)?**
Current source builds of XySubFilter no longer load external CSRI renderers.
The old CSRI selection falls back to libass. If you used an external
VSFilterMod DLL, [enable the built-in MOD mode](../README.md#vsfiltermod-compatibility).

## Enlarge dialogue without scaling signs

For an ASS script with dialogue and signs positioned over the picture, try
these settings on the **libass** tab.

1. Set **Style override** to **Scale (default)**.
2. Leave **Scale signs (typesetting) too** unchecked.
3. Set **Font scale (%)** to `120` and apply the change. Compare a scene
   containing both dialogue and a sign. Return to `100` for the original scale.

libass identifies typeset lines from the script. If a sign scales unexpectedly
and the author used separate styles, reset **Font scale (%)** to `100` and
[target the dialogue style by name](#change-one-ass-style).

## Change one ASS style

In **libass → Style overrides**, enter a comma-separated list of assignments.
For example, if the dialogue uses the style named `Default`, this sets its
font size to 48 and its outline width to 2.

```text
Default.FontSize=48,Default.Outline=2
```

Replace `Default` with the style name in the script. Omitting the style name
applies the setting to all styles. You can also load styles from **Styles file**.

| Style override | Effect |
| --- | --- |
| **No** | Ignore **Styles file**, **Style overrides** and **Justify text**. **Font scale (%)** still affects both dialogue and signs. |
| **Yes** | Apply the supplied styles and overrides. Font scaling also affects signs. |
| **Scale (default)** | Apply the supplied styles and overrides with separate control over sign scaling. |
| **Force** | Keep the styles, overrides and sign scaling options from **Scale**. Also apply the default text style from **Main → Styles...** to eligible lines. |

XySubFilter also has a separate **Main → Force Default** checkbox. It applies
the filter's default style across script styles, including signs. Leave it
unchecked if you want to change only the dialogue.

Changing the **Style overrides** text rebuilds the track from the original
data. For embedded tracks, the filter replays the packets still in its buffer.

## Find a missing font

1. For an embedded ASS track, check **libass → Use fonts embedded in the media
   container**. The splitter must expose the font attachments to the filter.
2. For fonts supplied separately, set **Fonts directory** to the folder
   containing the font files.
3. Replay the line, open **Logs** and click **Refresh**. Look for the requested
   font name and the font that libass selected.

With the classic renderer, open **More → Text renderer for legacy VSFilter
paths**. Try **Auto fallback** for missing characters. **Legacy GDI (TextOutW)**
and **Uniscribe** are also available.

## Adjust layout and memory use

| libass setting | Default | When to change it |
| --- | --- | --- |
| Font scale (%) | 100 | Change the size of the text relative to the script. |
| Line spacing | 0 | Increase the gap between lines of a multiline subtitle. |
| Vertical position | 100 | Lower the value to move bottom-aligned dialogue up. Explicitly positioned text can stay in place. |
| Text shaper | Complex | Keep this for scripts that require contextual shaping. Try **Simple** to compare layout. |
| Font hinting | None | Compare **Light**, **Normal** or **Native** if small text looks uneven. |
| Justify text | Off | Adjust how lines of different lengths align within a subtitle block. Requires **Style override** to be set to **Yes**, **Scale** or **Force**. |
| Glyph cache limit | 0 | Limit the number of cached glyphs. Zero uses the libass default. |
| Bitmap cache max (MB) | 0 | Limit the bitmap cache. Zero uses the libass default. |
| Prune delay (s) | -1 | Set a delay in seconds to discard expired embedded events. `-1` disables pruning. |

Pruning affects which events remain available after a renderer switch or style
change. External ASS files retain their events for backward seeking. Reducing
cache limits can increase the work needed to redraw repeated text.

## PotPlayer and embedded tracks

Open **Main → Loading** in XySubFilter or **General → Loading** in DirectVobSub.
Select **Load when needed** and check **Embedded**. With **Always load**,
embedded tracks are already enabled and the checkbox is greyed out.

With PotPlayer's built-in video decoder, **DirectVobSub (auto-loading version)**
can pick up unused subtitle tracks. If they disappear from PotPlayer's
subtitle menu, use DirectVobSub's tray menu or hotkeys to switch tracks.

Current source builds also let XySubFilter pick up supported tracks from the
built-in decoder once it connects to a compatible video renderer such as
madVR. This feature is unavailable in the 20261216 release. If the renderer
cannot accept separate subtitle bitmaps, try DirectVobSub.

## Keep high-bit-depth video in DirectVobSub

Open **Colors** and leave **Follow preferred order of upstream filter** enabled.
This lets DirectVobSub try the incoming video format first. A manual order
can select an 8-bit format even when the decoder outputs 10-bit video.

Both the decoder and the downstream filter must support the chosen format.
Check the connected filters during playback to see which format they negotiated.

| Chroma sampling | Formats |
| --- | --- |
| 4:2:0 | P010, P016 |
| 4:2:2 | P210, P216 |
| 4:4:4 | Y410, Y416 |

The 20261216 release supports the 4:2:0 formats. Current source builds add
P210, P216, Y410 and Y416.
An upgrade appends and enables new formats. An older build may reset the
format list if you switch back after saving it with a newer build.

## Collect a libass log

Reproduce the issue, then choose **Logs → Refresh → Copy all** before closing
the player. Instances of the same DLL in one player process share the last
256 messages. Each message has a 2 KiB buffer. The log disappears when the
DLL unloads. Check it for private file paths before posting it.

For diagnostic file logging in a custom build, see the [build guide](building.md#diagnostic-logging).
