<p align="center">
  <img src="brand/readme-banner.png" alt="Resolute SDK: the shared foundation of the Resolute suite" width="100%">
</p>

# Resolute-SDK

**The shared foundation of the Resolute suite: one UI library, one toolchain and one set of build rules, pinned by commit by the launcher and by every tool.**

Resolute is Rizonesoft's suite of Windows system utilities. Each tool lives in its own repository and ships as one standalone executable. What they share lives here, once, so that no tool carries a private copy of it.

## What is in it?

| Path | What it is |
| --- | --- |
| `shared/resolute-ui/` | The Direct2D UI library every surface is drawn with. Target `ResoluteUI_static` |
| `shared/lucide/` | The icon set, embedded into each executable. Target `Lucide_static` |
| `cmake/ResoluteSdk.cmake` | The one include a consumer needs. It applies everything below |
| `cmake/ResolutePlatform.cmake` | C++23 and the Windows 10 1809 floor |
| `cmake/ResoluteLinkPolicy.cmake` | A fully static runtime, ThinLTO for Release and reproducible binaries |
| `cmake/ResoluteWarnings.cmake` | The warning policy, applied per target, warnings as errors |
| `cmake/ResoluteJobPools.cmake` | Ninja job pools sized to the machine's memory |
| `toolchain.json` | The pinned toolchain: llvm-mingw, CMake, Ninja, CPython and sccache, each with a SHA-256 |
| `scripts/bootstrap.ps1` | Downloads the pinned toolchain into `reskit/`, hash-checked, nothing system-wide |
| `scripts/cpp-env.ps1` | Reports each toolchain component; fails by name when one is missing or off the pin |
| `scripts/build.ps1` | Builds `ResoluteUI_static` and `Lucide_static` in Release (default) or Debug |
| `scripts/toolchain-latest.ps1` | Says whether a pin has fallen behind upstream. It never changes a pin |
| `DESIGN.md` | The suite's design contract: every surface of every tool answers to it |
| `brand/` | The SDK's icon, wordmark and banners, built by `brand/build.py` |

The UI library's namespace is `rui::` and its headers are included as `resolute/...`.

## How does a tool use it?

A consumer names the SDK in one file, `sdk.json`, by repository and full commit hash. Its `scripts/sdk.ps1` puts that commit at `sdk/` inside the consumer, and its root `CMakeLists.txt` includes one file:

```cmake
project(MyTool LANGUAGES CXX RC)

include("${CMAKE_SOURCE_DIR}/sdk/cmake/ResoluteSdk.cmake")
resolute_sdk_add_libraries()

add_executable(MyTool WIN32 src/main.cpp)
resolute_set_warnings(MyTool)
target_link_libraries(MyTool PRIVATE ResoluteUI_static Lucide_static)
```

`sdk/` is either a clone at the pinned commit, which is what CI and a fresh machine get, or a link to a checkout the developer already has, named by the `RESOLUTE_SDK_DIR` environment variable. With the link, one checkout and one toolchain serve every tool on the machine.

A tool takes a newer SDK by changing the commit in its `sdk.json`, and nothing else. Until it does, it builds against exactly what it was tested with.

## Quick start

On Windows 10 or 11 x64 with Git and PowerShell 7:

```powershell
git clone https://github.com/rizonesoft/Resolute-SDK.git
cd Resolute-SDK
pwsh scripts/bootstrap.ps1                          # downloads the pinned toolchain into reskit/, hash-checked
pwsh scripts/cpp-env.ps1                            # reports what resolved
pwsh scripts/build.ps1                              # builds Release (default) via CMakePresets.json
reskit\cmake\bin\ctest.exe --preset release         # runs the SDK Catch2 suite (Release)
pwsh scripts/build.ps1 -Config Debug                # builds Debug
reskit\cmake\bin\ctest.exe --preset debug           # runs the SDK Catch2 suite (Debug)
```

`scripts/build.ps1` validates every pinned executable under `reskit/` against `toolchain.json` before touching `build/`, builds both `ResoluteUI_static` and `Lucide_static` (plus the Catch2 suite under `tests/`) under the same policies a consumer inherits, cleans only stale build trees, and writes full logs to scratch (`R:\scratch\resolute-sdk-build-logs` when `R:\scratch` exists, else `%TEMP%\resolute-sdk-build-logs`), printing the final 25 lines and exact log path on failure.

For language-server diagnostics (`python scripts/lsp-diagnostics.py --all ...`), `clangd` comes from the bootstrapped `reskit/llvm-mingw/bin/clangd.exe` and reads `build/debug/compile_commands.json` after a Debug build. On a fresh clone, install the Python language server once with `python -m pip install basedpyright==1.40.2` (and `python -m pip install -r brand/requirements.txt` for the brand asset tests). To verify integration against the [Resolute](https://github.com/rizonesoft/Resolute) launcher checkout with `sdk/` linked to this checkout:

```powershell
$prevErrorActionPreference = $ErrorActionPreference
$pushed = $false
$parked = $false
try {
    $ErrorActionPreference = 'Stop'
    $env:RESOLUTE_SDK_DIR = (Get-Location).Path
    Push-Location ..\Resolute
    $pushed = $true
    # Park an existing pinned clone reversibly (never delete it) so local work is preserved.
    if ((Test-Path -LiteralPath sdk) -and (Get-Item -LiteralPath sdk).Target -ne $env:RESOLUTE_SDK_DIR) {
        if (Test-Path -LiteralPath sdk.bak) { throw "sdk.bak already exists; move it aside before switching sdk/" }
        Move-Item -LiteralPath sdk -Destination sdk.bak -ErrorAction Stop
        if ((Test-Path -LiteralPath sdk) -or -not (Test-Path -LiteralPath sdk.bak)) {
            throw "failed to park existing sdk/ clone at sdk.bak; aborting before scripts/sdk.ps1"
        }
        $parked = $true
    }
    pwsh scripts/sdk.ps1
    if ($LASTEXITCODE -ne 0) { throw "scripts/sdk.ps1 failed (exit $LASTEXITCODE)" }
    if ((Get-Item -LiteralPath sdk).Target -ne $env:RESOLUTE_SDK_DIR) { throw "sdk/ does not point to $env:RESOLUTE_SDK_DIR" }
    pwsh scripts/build.ps1 -All -Config Debug
    if ($LASTEXITCODE -ne 0) { throw "scripts/build.ps1 failed (exit $LASTEXITCODE); skipping tests so stale binaries are never run" }
    sdk\reskit\cmake\bin\ctest.exe --preset debug
    if ($LASTEXITCODE -ne 0) { throw "ctest failed (exit $LASTEXITCODE)" }
} finally {
    # To restore the parked pinned clone afterward, remove the junction and move sdk.bak back:
    # if ($parked) { if (Test-Path -LiteralPath ..\Resolute\sdk) { (Get-Item -LiteralPath ..\Resolute\sdk).Delete() }; Move-Item -LiteralPath ..\Resolute\sdk.bak -Destination ..\Resolute\sdk -ErrorAction Stop }
    try {
        if ($pushed) { Pop-Location }
    } finally {
        $ErrorActionPreference = $prevErrorActionPreference
    }
}
```

## Status

Extracted from the Resolute repository on 2026-11-15, when every tool moved to its own repository. The framework (startup, settings, logging, localization, update, About) and the repair contract (diagnose, result list, restore record, undo) are planned here and not yet built.

## License

MIT. See [`LICENSE`](LICENSE). The Lucide icons under `shared/lucide/icons/` are ISC licensed, copyright Lucide Icons and Contributors: see [`shared/lucide/LICENSE-lucide.txt`](shared/lucide/LICENSE-lucide.txt) and [`shared/lucide/icons/SOURCES.md`](shared/lucide/icons/SOURCES.md) for which files are Lucide's and which are the suite's own.
