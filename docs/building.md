# Building xy-VSFilter and XySubFilter on Windows

To install prebuilt filters, follow the [quick start](../README.md#quick-start).
This guide covers the `xysubfilter_libass` branch. The
[20261216 release](https://github.com/Masaiki/xy-VSFilter/tree/20261216#building-from-source)
predates the migration to vcpkg.

## Prerequisites

- Visual Studio 2022 with **Desktop development with C++**, MSVC v143 for
  x86 and x64, MFC, ATL and a Windows SDK
- Git for Windows and PowerShell 7
- A full [vcpkg](https://github.com/microsoft/vcpkg) checkout with Git history

Use full clones of both repositories. vcpkg reads historical port versions,
and the filter version script uses Git history and the `3.0.0.4` tag.

## Build and test

Run the following in PowerShell 7 from a directory where you want to keep
the two repositories. This checks out the same vcpkg revision as
[Regression CI](../.github/workflows/main.yml) in a new, dedicated clone.

```powershell
git clone https://github.com/Masaiki/xy-VSFilter.git
git clone https://github.com/microsoft/vcpkg.git
Set-Location xy-VSFilter
$env:VCPKG_ROOT = (Resolve-Path ..\vcpkg).Path
$baseline = (Get-Content .\vcpkg.json -Raw | ConvertFrom-Json).'builtin-baseline'
git -C $env:VCPKG_ROOT checkout --detach $baseline
& "$env:VCPKG_ROOT\bootstrap-vcpkg.bat" -disableMetrics
.\scripts\Run-RegressionTests.ps1 -Configuration Release -Platform x64
```

To reuse an existing vcpkg checkout, set `VCPKG_ROOT` to its directory and
run the last command from the project root. Its Git history must include the
`builtin-baseline` commit in [vcpkg.json](../vcpkg.json). If the checkout is
older, fetch the missing history with `git -C $env:VCPKG_ROOT fetch origin`.
For a shallow clone, add `--unshallow` to that command.

The first build installs dependencies under `vcpkg_installed\` and may take
several minutes. Setting `$env:VCPKG_ROOT` only affects this PowerShell
session and programs launched from it. For a direct MSBuild invocation,
you can also pass `/p:VcpkgRoot=C:\path\to\vcpkg`.

A Release build produces `VSFilter.dll` and `XySubFilter.dll` in
`bin\lib_17.0\x64\Release\`. For 32-bit builds, use `-Platform Win32` and
look in `bin\lib_17.0\Win32\Release\`.

The script runs unit tests and exercises the public CSRI API of `VSFilter.dll`.
It writes logs and XML reports to `.ci-results\`. You can run these tests
without registering either filter.

- [Regression tests](../test/unit_test/README.md) — test selection, reports and fixtures
- [Pixel comparison](../test/pixel_regression/README.md) — compare two builds or use a CSRI DLL as a reference

## Render frames without a player

In a Developer PowerShell with `VCPKG_ROOT` set and MSBuild on `PATH`,
build the **render_frames** project from the repository root.

```powershell
msbuild VSFilter.sln /t:render_frames /m /p:Configuration=Release /p:Platform=x64 `
  /p:PlatformToolset=v143 /p:WindowsTargetPlatformVersion=10.0
```

If you prefer the Visual Studio IDE, launch a new instance with
`devenv VSFilter.sln` from that shell so it inherits `VCPKG_ROOT`. Select
**Release** and **x64**, then build **render_frames**.

Render two frames at 1.5 and 2.5 seconds using the [test font](../test/unit_test/fixtures/README.md)
bundled with the repository.

```powershell
.\bin\lib_17.0\x64\Release\render_frames.exe --backend libass `
  --fonts-dir test\unit_test\fixtures --times '1.5,2.5' `
  --out render_output --manifest test\unit_test\fixtures\libass_regression.ass
```

Look under `render_output\` for the bitmaps and `manifest.tsv` with SHA-256
hashes. Use `--backend vsfilter` to try the classic renderer. Keep the fonts,
frame size and timestamps fixed when comparing output.

For comparisons with an external CSRI renderer, use the
[pixel comparison tool](../test/pixel_regression/README.md). The current
`render_frames` tool no longer accepts `--backend csri` or `--csri-lib`.
`VSFilter.dll` still exports the [CSRI API](../src/filters/transform/vsfilter/csri.h)
for other applications.

## Test in a player

Close the player. In an elevated Command Prompt, change to the filter output
directory and register the DLL you want to test. For example, use
`regsvr32.exe XySubFilter.dll` for XySubFilter. Run
`regsvr32.exe /u XySubFilter.dll` before removing that build.

Registration changes which copy players load. If you have a release installed,
run its [install script](../README.md#installation) again when you finish testing.

## Diagnostic logging

For normal playback, the [Logs tab](configuration.md#collect-a-libass-log)
works without a custom build. To enable diagnostic file logging in the filter,
build with the MSBuild property `/p:XyDiagnosticLogging=true`. This selects the
synchronous log4cplus port and enables diagnostic logging in the filters.

Copy the [sample configuration](../test/vsfilter.dll.properties) beside the
DLL as `VSFilter.dll.properties` or `XySubFilter.dll.properties`. Set
`log4cplus.appender.OUTFILE.File` to a writable path before loading the DLL.
Use synchronous appenders.

## Dependencies and packaging

The [manifest](../vcpkg.json) pins the registry baseline. MSBuild uses
`x64-windows-static` or `x86-windows-static` to match the project's static
runtime. vcpkg supplies libass, FreeType, HarfBuzz, FriBidi, Boost.Flyweight,
GoogleTest and the build tools, including YASM.

[Project overlays](../vcpkg-configuration.json) customize five ports.

| Port | Project-specific behavior |
| --- | --- |
| [BaseClasses](../ports/baseclasses) | Builds the DirectShow library from [v0lt/BaseClasses](https://github.com/v0lt/BaseClasses) and puts headers under `baseclasses/` to avoid SDK name conflicts. |
| [log4cplus](../ports/log4cplus) | Disables the worker pool so DLL unload does not wait for logging threads under the Windows loader lock. |
| [UnRAR](../ports/unrar) | Links the archive API statically for compressed VobSub subtitles. |
| [VapourSynth headers](../ports/vapoursynth-headers) | Installs the public API headers used to build the VapourSynth plugin. |
| [VirtualDub](../ports/virtualdub) | Builds Kasumi and system from MPC-HC and installs the filter SDK headers. |

The Release CI jobs stage both DLLs and their install and uninstall scripts
for each architecture. The `licenses/` directory contains the project license
texts, the VSFilterMod notice and the licenses of the statically linked libraries.
