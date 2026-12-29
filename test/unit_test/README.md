# Regression tests

Run from PowerShell 7 with Visual Studio 2022 C++/MFC tools, the Windows SDK,
and vcpkg (`VCPKG_ROOT`) set up as described in the
[Windows build guide](../../docs/building.md).

```powershell
./scripts/Run-RegressionTests.ps1 -Configuration Release -Platform x64
```

The script builds the dependencies and test executable, then runs:

- `unit-tests`: all compiled tests except `OverallTest`, including the libass
  scalar-reference and golden comparisons (70 render/format/bitmap-limit cases),
  empty-frame transitions, cached-frame format/range/size changes, bitmap identity
  and grouping, subtitle file encodings, VobSub extraction from RAR archives,
  color conversion, font fallback, HDR side data, and cross-subtype VideoInfo2
  metadata.
- `csri-smoke`: the `OverallTest` suite, using the synthetic
  `fixtures/libass_regression.ass`. It calls the built `VSFilter.dll` through
  CSRI, checks renderer enumeration, file and memory loading, ignored
  open flags and VapourSynth API 4 registration without a host. On x64 it
  also renders a frame through each VirtualDub text filter. The suite
  rejects unsupported pixel formats and renders twice on the same instance
  within one test, checking pixels and buffer guards. Both passes contribute to
  one XML test result (GoogleTest's `--gtest_repeat` overwrites XML each iteration).
  This is a smoke test, not a pixel-exact comparison.

A phase fails on a nonzero exit code, a timeout, missing/empty XML results, or
reported assertion failures. Reports and build logs go to `.ci-results` (override
with `-ResultsDirectory`). GitHub Actions runs Debug and Release on
Win32 and x64. Each job uploads XML reports, plus full diagnostics on failure.
On the disposable Release runners only, CI also registers
both DLLs, checks all four entries in the DirectShow Filters category and verifies
that unregistration removes them. The local regression script leaves the registry alone.
CI requires complete Git history and the `3.0.0.4` baseline tag so the DLL numeric
version is not silently reset. XML is first written under a temporary ASCII-named
directory, then moved to `ResultsDirectory`, including Unicode destination paths.
The repository path itself must still be representable in the Windows ANSI code
page used by GoogleTest.

To select or repeat tests after building, run from the repository root:

```powershell
./bin/lib_17.0/x64/Release/unit_test.exe --gtest_list_tests
./bin/lib_17.0/x64/Release/unit_test.exe --gtest_filter=OverallTest.* --gtest_repeat=2
```

The `OverallTest` CSRI suite uses
`test/unit_test/fixtures/libass_regression.ass` by default. Pass another
subtitle path as the positional argument before the GoogleTest options to
override it, for example:

```powershell
./bin/lib_17.0/x64/Release/unit_test.exe custom.ass --gtest_filter=OverallTest.*
```

`AlphaBlendTest` compares YV12, NV12 and P010/P016 output against scalar
references across strides, widths and offsets. It also covers YUY2 alpha
precision and narrow or in-place chroma subsampling. The other legacy test
and benchmark headers commented out in `main.cpp` are not compiled by CI.
Files under `test/` alone do not register automated tests.

See [fixtures/README.md](fixtures/README.md) for the pinned font and deliberate
golden-update procedure. Normal test runs do not update golden files.
