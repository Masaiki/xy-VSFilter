# xy-VSFilter / XySubFilter with libass

[![Latest release](https://img.shields.io/github/v/release/Masaiki/xy-VSFilter)](https://github.com/Masaiki/xy-VSFilter/releases/latest)
[![Regression CI](https://github.com/Masaiki/xy-VSFilter/actions/workflows/main.yml/badge.svg?branch=xysubfilter_libass)](https://github.com/Masaiki/xy-VSFilter/actions/workflows/main.yml)
[![Downloads](https://img.shields.io/github/downloads/Masaiki/xy-VSFilter/total)](https://github.com/Masaiki/xy-VSFilter/releases)

Two Windows DirectShow filters for playing external and embedded subtitles.
Both use [libass](https://github.com/libass/libass) by default for ASS/SSA
and include the classic VSFilter renderer with optional **VSFilterMod** support.

**[Download the latest release](https://github.com/Masaiki/xy-VSFilter/releases/latest)** ·
[Quick start](#quick-start) · [Configuration](docs/configuration.md) ·
[VSFilterMod](#vsfiltermod-compatibility) · [Plugin APIs](#plugin-apis) ·
[Troubleshooting](#troubleshooting) · [Build](#building-from-source)

## Features

- Adjust fonts, spacing and styles in **libass**, or
  [enlarge dialogue without scaling signs](docs/configuration.md#enlarge-dialogue-without-scaling-signs).
- Play scripts with VSFilterMod gradients, PNG fills and animated transforms
  using the built-in classic renderer.
- Load ASS, SSA, SRT, WebVTT, LRC, TTML, PGS, VobSub, DVB, XSUB and DVD subpictures.
  See [subtitle formats](docs/subtitle-formats.md) for file and embedded stream support.
- Keep [high-bit-depth video](docs/configuration.md#keep-high-bit-depth-video-in-directvobsub)
  in DirectVobSub when the decoder and video renderer support the same format.
- Use the **Logs** tab to see which fonts libass selected during playback.

## Which filter should I use?

Choose **one filter** for playback. Both offer the same ASS/SSA renderer choices.

| Download | When to use it |
| --- | --- |
| **XySubFilter** | Your player and video renderer support XySubFilter. The video renderer (for example, madVR) combines the subtitles with the picture. |
| **xy-VSFilter** | Your video renderer cannot accept separate subtitle bitmaps. This filter blends subtitles directly into the video and appears as **DirectVobSub** in players. |

## Quick start

### Installation

You need Windows 7 or later, a CPU with SSE2 and a DirectShow player.

1. Close the player. Download the [release ZIP](https://github.com/Masaiki/xy-VSFilter/releases/latest)
   containing your chosen filter and extract it to a permanent folder.
2. Open the folder matching **your player**. Use `x64` for a 64-bit player
   or `x86` (called `Win32` in CI builds) for a 32-bit player, even on 64-bit Windows.
3. Open **Command Prompt as administrator**, change to that folder and run
   the matching install script. Keep the DLL there after registration.

| Filter | DLL | Install or update | Uninstall |
| --- | --- | --- | --- |
| XySubFilter | `XySubFilter.dll` | `Install_XySubFilter.bat` | `Uninstall_XySubFilter.bat` |
| xy-VSFilter | `VSFilter.dll` | `Install_VSFilter.bat` | `Uninstall_VSFilter.bat` |

<details>
<summary>Install XySubFilter with Scoop</summary>

Run these commands in an elevated PowerShell window. Use Scoop for future
updates and removal of this [package](https://github.com/ScoopInstaller/Nonportable/blob/master/bucket/xysubfilter-libass-np.json).

```powershell
scoop bucket add nonportable
scoop install xysubfilter-libass-np -g
```

</details>

### Player setup

Restart the player. If you installed **XySubFilter**, select it under **Subtitle Renderer**.

- **MPC-HC** — Options → Playback → Output → Subtitle Renderer
- **MPC-BE** — Options → Subtitle → Subtitle renderer

For **xy-VSFilter**, enable **DirectVobSub** in the player's DirectShow filter
settings. In **PotPlayer**, see [how to load embedded tracks](docs/configuration.md#potplayer-and-embedded-tracks).

Start playback and check the active filters list to confirm which filter loaded.

### Updating or uninstalling

For a manual installation, close the player, open **Command Prompt as
administrator** and change to the folder containing the registered DLL.
Run the [matching script](#installation) from that folder.

- **Update** — Replace the DLL in place, then run the install script again
  to register any new property pages.
- **Uninstall** — Run the uninstall script before deleting the files.

## Subtitle rendering

Open the active filter's properties during playback. For most ASS/SSA scripts,
leave **libass** selected and use the **libass** tab to
[adjust fonts, size and styles](docs/configuration.md).

If line breaks, placement or effects differ from what the author intended,
try **VSFilter (legacy)**.

| Filter | Select the classic renderer | Return to libass |
| --- | --- | --- |
| XySubFilter | On **Main**, set **Rendering backend** to **VSFilter (legacy)**. | Select **libass (default)**. |
| DirectVobSub | On **More**, check **Use VSFilter (legacy) ASS implementation**. | Clear the same checkbox. |

### VSFilterMod compatibility

For scripts written for VSFilterMod, [select the classic renderer](#subtitle-rendering)
and set **VSFilter compatibility** to **VSFilterMod** on the same tab.
See [MOD mode and examples](docs/vsfiltermod.md) for details.

## Plugin APIs

Load `VSFilter.dll` matching the host's bitness. Each entry selects its own
renderer independently of the DirectShow settings. **Existing `TextSub` and
`MaskSub` calls now use legacy VSFilter.** Use the Libass variants to keep
the previous libass rendering of ASS/SSA. Other subtitle formats continue
to use their native readers.

| Renderer | AviSynth, VirtualDub and VapourSynth | AviSynth mask | CSRI renderer name |
| --- | --- | --- | --- |
| Legacy VSFilter | `TextSub` | `MaskSub` | `vsfilter_textsub` |
| libass | `TextSubLibass` | `MaskSubLibass` | `vsfilter_textsub_libass` |
| VSFilterMod | `TextSubMod` | `MaskSubMod` | `vsfilter_textsub_mod` |

**AviSynth** keeps the same arguments for all three variants. This AviSynth
2.5 example assumes a video clip named `clip`. If you set `RGBA` manually,
set it before creating the filter. Each instance reads it at creation time.

```avs
LoadPlugin("C:\filters\VSFilter.dll")
TextSubLibass(clip, file="C:\subs\dialogue.ass")
# Use this call to create a separate mask.
# MaskSubMod("C:\subs\effects.ass", 1920, 1080, 24, 240)
```

**VirtualDub** lists each text filter separately. Choose the renderer when
adding the filter. Saved scripts keep the same `Config(file, charset)` arguments.

**VapourSynth API 4** uses the `xyvsf` namespace. Supply a constant-size
`YUV420P8`, `YUV420P16` or `RGB24` clip and a UTF-8 path. Optional arguments
are `charset` (Windows character set), `fps` (subtitle timing override) and
`vfr` (path to a v1 or v2 timecodes file). Timecodes take precedence. For
variable-rate clips supply either `vfr` or `fps`.

For DVD bitmap subtitles, use `core.xyvsf.VobSub(clip, file="movie.idx")`
with the matching `.sub` alongside the index and a constant frame rate.
This DLL uses the same plugin ID (`com.xy.vsfilter`) as the earlier
VapourSynth plugin. Load only one of them, including auto-loaded copies.

```python
import vapoursynth as vs

core = vs.core
core.std.LoadPlugin(path=r"C:\filters\VSFilter.dll")
clip = core.std.BlankClip(width=1280, height=720, format=vs.YUV420P8, length=240)
core.xyvsf.TextSubMod(clip, file=r"C:\subs\effects.ass").set_output()
```

**CSRI** defaults to `vsfilter_textsub`. Pass the handle returned by
`csri_renderer_byname(name, NULL)` to `csri_open_file` or `csri_open_mem`.
All three accept `CSRI_F_BGR_` frames. Debug builds append `_debug` to each name.
The old `xy.vsfilter.compat` flag is ignored. Callers that passed 1 for MOD
should select `vsfilter_textsub_mod` by name.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Filter missing | Check that the DLL matches your player's architecture and is still in its registered folder. Repeat [installation](#installation) if needed. |
| Missing **libass** or **Logs** tab | Close the player and re-run the install script from the DLL folder as administrator. |
| Subtitles appear twice | Disable the player's own subtitle rendering and check that only one subtitle filter is active. |
| Missing characters or incorrect effects | Check [fonts and renderer settings](docs/configuration.md). In XySubFilter, **Main → Actual backend** shows which renderer is in use. |

To [report a problem](https://github.com/Masaiki/xy-VSFilter/issues), include the
filter version, player, video renderer, active backend, subtitle format and
timestamp. Add a short sample or screenshot if possible. For libass issues,
[collect the log](docs/configuration.md#collect-a-libass-log) before closing the player.

## Documentation

- [Configuration](docs/configuration.md) — fonts, styles, memory, video formats and player settings
- [VSFilterMod](docs/vsfiltermod.md) — tag reference, examples and image resources

## Building from source

Follow the [Windows build guide](docs/building.md) for Visual Studio 2022,
vcpkg, regression tests and the `render_frames` command-line tool.

## Credits and license

Based on [Cyberbeing/xy-VSFilter](https://github.com/Cyberbeing/xy-VSFilter)
and the [original libass integration](https://github.com/Cyberbeing/xy-VSFilter/pull/16).
See [License.txt](License.txt) for the original xy-VSFilter license.
The VSFilterMod-derived work is covered by [GPLv3](COPYING.GPLv3).
See the [VSFilterMod notice](NOTICE-VSFilterMod.md) for attribution and distribution terms.

Current CI packages include project and third-party license files in `licenses/`.
The [20261216 release](https://github.com/Masaiki/xy-VSFilter/releases/tag/20261216)
places the project license files at the root of each ZIP.
