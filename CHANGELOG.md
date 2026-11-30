# Changelog

All consumer-visible changes to Resolute-SDK are recorded here, newest first. A consumer pins this repository by commit in its `sdk.json`. Before bumping from `<old-pin>` to `<target-pin>`, run `git log --format=%h <old-pin>..<target-pin>` inside your `sdk/` checkout and read every matching entry below: using Git ancestry catches merged changes whose date sorts below `<old-pin>` (such as `d716309` when bumping across merge `ea35418`), catches any merge commit that itself carried a consumer-visible conflict resolution, and works when `<target-pin>` is a non-consumer-visible commit with no entry of its own. Entries that require a consumer to change code, build files, or assets are marked **Breaking** and state what to change.

See [CONTRIBUTING.md](./CONTRIBUTING.md) for the rule on recording compatible and breaking changes.

## Entries

- **2026-11-30** (`8b53c74`): `toolchain` and `bootstrap`: declare required `llvm-mingw` companion executables (`bin/clang++.exe`, `bin/llvm-windres.exe`) in `toolchain.json` and check them (plus guarded `.pinned-version` reads) in `scripts/bootstrap.ps1` so partial installations missing a companion binary are detected and repaired by `pwsh scripts/bootstrap.ps1 -Replace` instead of skipped.
- **2026-11-30** (`8ff3b05`): `cmake` and `resolute-ui`: check subdirectory source paths against `FETCHCONTENT_BASE_DIR` and `FETCHCONTENT_SOURCE_DIR_*` overrides (never `BINARY_DIR`, preventing `FETCHCONTENT_BASE_DIR=${CMAKE_BINARY_DIR}` from exempting SDK libraries) in `cmake/ResoluteWarnings.cmake`, and set `ContentView::Create` initial `WS_EX_TRANSPARENT` from `(m_emptyVisible || !m_errorText.empty())` so pre-Create empty/error states match post-Create styles.
- **2026-11-30** (`d7ff126`): `cmake` and `resolute-ui`: exempt `FETCHCONTENT_SOURCE_DIR_<DEP>` offline dependency overrides by checking subdirectory `BINARY_DIR` against `FETCHCONTENT_BASE_DIR` in `cmake/ResoluteWarnings.cmake`, and update `ContentView::ShowEmpty` / `HideEmpty` state before returning on null `HWND` (preserving both headless state checks and zero Win32/animation side effects when uncreated).
- **2026-11-30** (`f786d1e`): `cmake`: refuse checkout paths containing `=` in `cmake/ResoluteLinkPolicy.cmake` (which Clang `-ffile-prefix-map` cannot escape), remove the bare `/_deps/` substring exemption in `cmake/ResoluteWarnings.cmake` so only `FETCHCONTENT_BASE_DIR` (or `${CMAKE_BINARY_DIR}/_deps`) is exempt, respect `ENV{CMAKE_BUILD_TYPE}` in root `CMakeLists.txt`, and add `scripts/tests/test_cmake_policies.py`.
- **2026-11-30** (`05e2be1`): `cmake`: add standalone root `CMakeLists.txt` and `CMakePresets.json` (`debug` and `release` presets), harden `cmake/ResoluteLinkPolicy.cmake` with canonical Windows path comparison across junctions and drive-letter case, and replace regex `FETCHCONTENT_BASE_DIR` matching with literal `cmake_path(IS_PREFIX)` in `cmake/ResoluteWarnings.cmake`.
- **2026-11-25** (`3ae684a`): `resolute-ui`: clear queued animations in `AnimationManager::Stop` even when `SetTimer` failed during `Start`.
- **2026-11-25** (`d613820`) **Breaking**: `resolute-ui`: check `SetTimer` result in `AnimationManager::Start` and change `ContentView::Repaint()` return type from `void` to `bool` (returns `false` on null `HWND` or failed `InvalidateRect`; ordinary callers ignoring the return value are unaffected, while consumers taking `&ContentView::Repaint` as a `void (ContentView::*)()` member pointer must update the signature to `bool (ContentView::*)()`).
- **2026-11-25** (`3f0a2db`): `resolute-ui`: release mouse capture on `ListView::ClearColumns` and guard null `HWND` in `ContentView`.
- **2026-11-25** (`49e9e51`): `resolute-ui`: guard toolbar overflow calculation, `ListView` column/row bounds, and `AnimationManager` stop/throw paths.
- **2026-11-25** (`532361e`): `resolute-ui`: avoid `TTTOOLINFOW_V2_SIZE` null-dereference undefined behavior in `Sidebar` tooltips.
- **2026-11-25** (`47e34c0`): `brand`: enlarge the SDK icon's plate stack a further 5%.
- **2026-11-25** (`db78185`): `brand`: enlarge the SDK icon's plate stack on the tile.
- **2026-11-22** (`d716309`): `DESIGN.md`: scope section 14's application icon rule to Resolute suite tools so non-suite products built on the SDK keep their own icon while following the shared surfaces, tokens, and behavior.
- **2026-11-18** (`d23b8b8`) **Breaking**: `brand`: apply the Deep-with-gloss icon finish (`finish=True` default in `brand/brandkit.py` `app_assets`) to every tool icon. Consumers taking the new default must re-run `python brand/build.py` to regenerate tracked icons or `python brand/build.py --check` fails; the launcher must pass `finish=False` to preserve its hand-shaded icon.
- **2026-11-18** (`38e9729`): `DESIGN.md`: specify the installer contract exact to the unit, with reference renders and the adoption guide.
- **2026-11-18** (`b23ee39`): `DESIGN.md`: define the installer frame (Graphite panel with Graphite arrow badge).
- **2026-11-17** (`1a3e139`): `DESIGN.md`: allow gradients on tool icons and approve Busview's letter mark.
- **2026-11-16** (`1b11e55`): `brand`: add `brand/.gitattributes` (`*.svg text eol=lf`) so Git checks out brand SVGs with LF line endings everywhere, including under `core.autocrlf`.
- **2026-11-16** (`06c952c`): `brand`: allow a brand definition to pass its own credit line in `brandkit`.
- **2026-11-16** (`e4ead01`): `brand`: fit long tool names cleanly in the banner and social preview assets.
- **2026-11-15** (`4d08cbf`): `DESIGN.md`: establish the sidebar layout as the suite's shared tool window structure.
- **2026-11-15** (`d1fb2c9`): `brand`: wrap the social banner's tagline inside its column.
- **2026-11-15** (`b776ce4`): `brand`: share the asset builder (`brandkit`) and drop the tile background from application icons.
- **2026-11-15** (`8af3cac`): `brand` and `DESIGN.md`: add the Layers SDK identity and the suite interface design contract.
- **2026-11-15** (`cae686b`): Initial extraction from `rizonesoft/Resolute`: `shared/resolute-ui` (`ResoluteUI_static`), `shared/lucide` (`Lucide_static`), `cmake/ResoluteSdk.cmake` (platform, link, job-pool, and warning policies), and the pinned toolchain (`toolchain.json`, `scripts/bootstrap.ps1`, `scripts/cpp-env.ps1`).
