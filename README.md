# xy-VSFilter / XySubFilter with libass

[![Regression CI](https://github.com/Masaiki/xy-VSFilter/actions/workflows/main.yml/badge.svg?branch=xysubfilter_libass)](https://github.com/Masaiki/xy-VSFilter/actions/workflows/main.yml)

xy-VSFilter and XySubFilter are Windows DirectShow filters for external and
embedded subtitles. Both use [libass](https://github.com/libass/libass) by
default for ASS/SSA and include a traditional VSFilter renderer with optional
VSFilterMod compatibility.

**[Download the latest release](https://github.com/Masaiki/xy-VSFilter/releases/latest)** ·
[Installation](#installation) · [Player setup](#player-setup) ·
[VSFilterMod](#vsfiltermod-compatibility) · [libass settings](#libass-settings) ·
[Troubleshooting](#troubleshooting)

## Which filter should I use?

Choose the filter that fits your player's video pipeline. You can switch ASS/SSA
renderers later without installing a different DLL.

| Filter | How it works | When to use it |
| --- | --- | --- |
| **XySubFilter** (`XySubFilter.dll`) | Sends subtitle bitmaps to the video renderer for composition. | Your player and video renderer support XySubFilter, for example with madVR. |
| **xy-VSFilter** (`VSFilter.dll`, shown as **DirectVobSub**) | Blends subtitles into the video frames before they reach the video renderer. | You use a traditional DirectShow filter chain or your video renderer cannot accept separate subtitle bitmaps. |

For a script that uses VSFilterMod effects, either filter works. Follow the
[compatibility settings](#vsfiltermod-compatibility) after installation.

## Installation

The filters require Windows 7 or later and a processor with SSE2.

### Manual installation

1. Close the player. Download the archive for your chosen filter from
   [Releases](https://github.com/Masaiki/xy-VSFilter/releases).
2. Match the DLL to the **player's architecture**. Use `x64` for a 64-bit player
   or `x86` (Win32) for a 32-bit player, even on 64-bit Windows.
3. Extract the DLL and its scripts to a permanent folder. Open **Command Prompt
   as administrator**, change to that folder, and run the matching install script.
4. Restart the player and [select the filter](#player-setup). Keep the DLL in
   its registered location.

| Filter | Install or re-register | Uninstall |
| --- | --- | --- |
| XySubFilter | `Install_XySubFilter.bat` | `Uninstall_XySubFilter.bat` |
| xy-VSFilter | `Install_VSFilter.bat` | `Uninstall_VSFilter.bat` |

**To update**, close the player, replace the DLL in its installed location, and
run the install script again as administrator. This registers new property pages
such as **libass** and **Logs**. Replacing the DLL alone can leave these tabs missing.

**To uninstall**, close the player and run the matching uninstall script from
that folder as administrator before removing the files.

### Scoop (XySubFilter only)

You can also install the [Scoop package](https://github.com/ScoopInstaller/Nonportable/blob/master/bucket/xysubfilter-libass-np.json)
from an elevated PowerShell window.

```powershell
scoop bucket add nonportable
scoop install xysubfilter-libass-np -g
```

If you installed with Scoop, use Scoop to update or uninstall the package.

## Player setup

Select **XySubFilter** in your player's subtitle renderer settings.

- **MPC-HC** — Options → Playback → Output → Subtitle Renderer
- **MPC-BE** — Options → Subtitle → Subtitle renderer

For **xy-VSFilter**, enable **DirectVobSub** in the player's DirectShow filter
settings. During playback, check the active filters to see which one loaded.
If subtitles appear twice, disable the player's own subtitle rendering.

For high-bit-depth YUV video, DirectVobSub can keep P010/P016 (4:2:0),
P210/P216 (4:2:2), or Y410/Y416 (4:4:4) when both ends support the format.
On the **Colors** tab, leave **Follow preferred order of upstream filter**
enabled to try the current high-bit-depth format first. A manual order can
prefer an 8-bit format. New formats are appended and enabled on upgrade.
Older versions may reset the list after you save it with a newer version.

In **PotPlayer**, the auto-loading DirectVobSub filter can pick up embedded tracks
with the built-in video decoder when embedded subtitle loading is enabled. Once
DirectVobSub takes over, those tracks may disappear from PotPlayer's subtitle
menu. Use the DirectVobSub tray menu or hotkeys to switch tracks.

## Rendering backends

Open the active filter's properties during playback. The backend determines how
subtitle scripts are interpreted. Different backends can produce different line
breaks, font choices, positioning, and effects.

| Backend | When to use it |
| --- | --- |
| **libass (default)** | Start here for ASS/SSA playback. Use the **libass** tab to adjust fonts, layout, and styles. |
| **VSFilter (legacy)** | Choose this for scripts authored for traditional VSFilter behavior or VSFilterMod extensions. |

XySubFilter and `render_frames` no longer load external CSRI renderers.
For VSFilterMod scripts, use the built-in [MOD mode](#vsfiltermod-compatibility).
`VSFilter.dll` still exports the CSRI API for other applications.

In **XySubFilter**, use **Main → Rendering backend**. Check **Actual backend**
to see what the current track uses. For example, non-ASS/SSA text subtitles can
use the built-in VSFilter renderer even when libass is selected.

In **DirectVobSub**, open **More** and check **Use VSFilter (legacy) ASS
implementation** to switch from libass to VSFilter. Clear it to return to libass.

For legacy text rendering, the **More** tab offers **Legacy GDI (TextOutW)**,
**Auto fallback**, and **Uniscribe**. Try **Auto fallback** if the selected
font lacks characters used by the subtitle.

## VSFilterMod compatibility

VSFilterMod is built in. No separate VSFilterMod DLL is required.

| Filter | How to enable VSFilterMod |
| --- | --- |
| XySubFilter | On **Main**, set **Rendering backend** to **VSFilter (legacy)**, then set **VSFilter compatibility** to **VSFilterMod**. |
| DirectVobSub | On **More**, check **Use VSFilter (legacy) ASS implementation**, then set **VSFilter compatibility** to **VSFilterMod**. |

The default is **xy-VSFilter**. The filter remembers your choice when another
backend is active and never switches modes based on subtitle contents.
Only enable MOD for scripts that use its syntax. For example, `\rnd20` applies
random displacement in MOD mode but selects style `nd20` via `\r` in xy mode.

| Effect | Supported commands |
| --- | --- |
| Image fills | `\1img` through `\4img` |
| Color and alpha gradients | `\1vc` through `\4vc`, `\1va` through `\4va` |
| Transformations | `\distort`, `\frs`, `\fsvp`, `\z` |
| Motion | `\mover`, `\moves3`, `\moves4`, `\movevc` |
| Jitter and random effects | `\jitter`, `\rnd`, `\rndx`, `\rndy`, `\rndz`, `\rnds` |
| Extended syntax | `\fsc`, `\pos`, `\org` |

Image fills support external PNG files and embedded ASS `[Graphics]` resources.
The filter can look up images in the subtitle directory and the Aegisub resource
path. Some scripts may render differently from the original VSFilterMod.

## libass settings

Select libass and open the **libass** tab in either filter.

- **Rendering** — Adjust font scale, line spacing, vertical position, text shaping,
  and font hinting.
- **Style Override** — Load a styles file or enter comma-separated overrides such
  as `Default.FontSize=48,Default.Outline=2`. Select **No** to ignore these
  overrides. To enlarge dialogue without scaling signs, increase **Font scale**
  with **Scale (default)** selected and **Scale signs (typesetting) too** unchecked.
- **Fonts** — Use fonts embedded in the media container or supply a fonts directory.
- **Caches & Memory** — Set glyph and bitmap cache limits. A limit of `0` uses
  the libass default. **Prune delay** applies only to streamed events and `-1`
  disables pruning. External ASS files retain all events for backward seeking.

Changing style overrides rebuilds the track from its original data and preserves
buffered subtitle packets for embedded tracks.

## Performance

The built-in VSFilter renderer reuses unchanged frames, text layouts, and vector
geometry. It can prepare complex events ahead of time and draw independent bitmap
regions in parallel. Both xy and MOD modes benefit automatically.

With libass, the filter can keep distant regions such as dialogue and a sign in
separate bitmaps to avoid copying the empty space between them. Dense animations
can still exceed the time available per frame, especially at high resolutions.

## Troubleshooting

- **The filter is missing.** Check the player's architecture, the registered DLL
  location, and the player's active DirectShow filters.
- **The libass or Logs tab is missing.** Close the player and re-run the matching
  [install script](#manual-installation) as administrator from the DLL folder.
- **Fonts or effects look wrong.** Check the active backend, the compatibility
  mode, and the fonts available to the filter. For libass, reproduce the issue
  and choose **Logs → Refresh → Copy all** before closing the player.

The **Logs** tab shows up to 256 recent libass messages shared by instances of
that filter DLL in the current player process. Messages are limited to 2 KiB
each. The log stays in memory and disappears when the DLL unloads.

When [reporting an issue](https://github.com/Masaiki/xy-VSFilter/issues), include
the filter version, player and video renderer, active backend, subtitle format,
and a timestamp. A short sample and a screenshot help reproduce rendering issues.
Review logs for private paths before sharing them.

## Building from source

Use Visual Studio 2022 with MSVC v143, MFC, ATL, the Windows SDK, and PowerShell 7.

The build gets libass, Boost.Flyweight, log4cplus (Unicode),
GoogleTest, DirectShow BaseClasses, UnRAR and VirtualDub from [vcpkg](https://github.com/microsoft/vcpkg).
The [BaseClasses overlay](ports/baseclasses) builds the static library from
[v0lt/BaseClasses](https://github.com/v0lt/BaseClasses) and installs the headers
under `baseclasses/` to avoid conflicts with Windows SDK headers.
The [log4cplus overlay](ports/log4cplus) disables the internal worker pool
so that unloading a filter does not wait for logging threads under the Windows
loader lock. Logging from multiple threads remains supported.
The [UnRAR overlay](ports/unrar) builds the archive API as a static library so
the filters can read compressed VobSub subtitles without UnRAR.dll.
The [VirtualDub overlay](ports/virtualdub) builds Kasumi and system from MPC-HC
and installs the filter SDK headers. vcpkg also provides YASM for the build.

The [manifest](vcpkg.json) pins the registry baseline. Each overlay pins its
source revision or version and checksum. The first build installs the dependencies
into `vcpkg_installed\`. Use a full clone of vcpkg, not a shallow one,
because the build reads the pinned versions from its Git history. Point the
`VCPKG_ROOT` environment variable at it, or pass `/p:VcpkgRoot=<path>` to MSBuild.

Clone with full history and tags. Run the build and regression tests from
PowerShell 7.

```powershell
git clone https://github.com/microsoft/vcpkg.git C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
$env:VCPKG_ROOT = 'C:\vcpkg'

git clone https://github.com/Masaiki/xy-VSFilter.git
cd xy-VSFilter
./scripts/Run-RegressionTests.ps1 -Configuration Release -Platform x64
```

The first build also compiles libass, FreeType, HarfBuzz, and FriBidi, which
takes several minutes. The Release build produces both DLLs in
`bin\lib_17.0\x64\Release\`. Use
`-Platform Win32` for 32-bit builds. See the [regression test guide](test/unit_test/README.md)
and [pixel comparison guide](test/pixel_regression/README.md) for details.

For diagnostic logging, set `ENABLE_XY_LOG` to `1` in
[vsfilter_config.h](include/vsfilter_config.h) and rebuild. Copy
[the sample configuration](test/vsfilter.dll.properties) next to the target
DLL as `<DLL filename>.properties` (for example, `XySubFilter.dll.properties`).
Set `log4cplus.appender.OUTFILE.File` to a writable path before loading the
filter. Use synchronous appenders. Logging is disabled by default.

To register a locally built DLL without the install script, run
`regsvr32.exe "<full path to the DLL>"` from an elevated Command Prompt.

To inspect subtitle frames without a player, build the `render_frames` project in
[VSFilter.sln](VSFilter.sln). From the repository root, this example renders two
frames and writes a `manifest.tsv` with SHA-256 hashes. Times are in seconds.

```powershell
./bin/lib_17.0/x64/Release/render_frames.exe --times '1.5,2.5' --manifest test/unit_test/fixtures/libass_regression.ass
```

## Credits and license

This project builds on [xy-VSFilter and XySubFilter](https://github.com/Cyberbeing/xy-VSFilter)
and the [original libass integration](https://github.com/Cyberbeing/xy-VSFilter/pull/16).
See [License.txt](License.txt) for the original xy-VSFilter license.

The VSFilterMod-derived compatibility work is covered by GPLv3. See
[NOTICE-VSFilterMod.md](NOTICE-VSFilterMod.md) for its source, copyright,
and distribution details.

In release archives, the `licenses/` folder contains `License.txt`,
[COPYING.GPLv3](COPYING.GPLv3), `NOTICE-VSFilterMod.md`, and the licenses
of the statically linked libraries.
