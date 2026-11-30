# Moving the UI Test Suite From Resolute

Audit of `D:\GitHub\Resolute\tests\` at commit `f1de0f46` (87 files, 151 Catch2 `TEST_CASE`s) for `D00 T01 §3`. Every case lives in exactly one repository: 113 cases (108 default + 5 `[headful]`) and the shared test harness move to `Resolute-SDK/tests/`, and 38 existing cases (33 default + 5 `[headful]`) plus 1 new launcher-scoped icon-manifest case stay in `Resolute/tests/` consuming the shared harness directly from `${CMAKE_SOURCE_DIR}/sdk/tests/`.

## Licence and Authorship Provenance

Verified on 2026-11-30 with `git -C D:\GitHub\Resolute log --format="%an <%ae>" HEAD -- tests/ | Sort-Object -Unique`: every commit touching `Resolute/tests/` (sources, headers, harness, and golden PNGs) is authored solely by Derick Payne (Rizonesoft, `rizonetech@gmail.com` and `8640728+rizonesoft@users.noreply.github.com`). No third-party GPL source or AutoIt community include exists anywhere under `tests/`. Catch2 v3 (`317ac1ed4c0bb6e6b91eafc817e05c488feffcb3`, BSL-1.0) is fetched at build time via `FetchContent` and never vendored. The 48 PNGs under `tests/golden/` are offscreen Direct2D renders produced by `ui_render_test.cpp` from MIT-licensed `shared/resolute-ui` controls and ISC-licensed `shared/lucide` icons (`shared/lucide/LICENSE-lucide.txt`). As the sole copyright holder of both repositories, Rizonesoft publishes the moved files here under the repository's MIT `LICENSE`, matching the original SDK extraction (`cae686b`) and `D00 T01 §3`.

## Sanitizer Transition Scope

Moving the 113 SDK and harness cases out of Resolute narrows `Resolute/scripts/test-sanitizer.ps1` to Resolute's remaining 34 default launcher/deferred cases until `D00 T01 §11` ("AddressSanitizer Preset and Probe", in this same Phase 1) restores AddressSanitizer coverage over the moved SDK suite via the SDK's own `asan` preset.

## File Classification (87 files at `Resolute@f1de0f46`)

| File under `Resolute/tests/` | Home | Cases | Reason |
| --- | --- | --- | --- |
| `CMakeLists.txt` | Per-repo | 0 | Each repo declares its own suite; Resolute uses `sdk/tests/` harness |
| `README.md` | Per-repo | 0 | Each repo documents its own test commands and tags |
| `focus-audit.md` | Per-repo | 0 | Each repo audits its own 5 `[headful]` cases |
| `dpi_test.cpp` | Resolute-SDK | 6 | Pure `rui::Dpi` scaling unit tests; no launcher include |
| `ui_test.cpp` | Resolute-SDK | 33 | Pure `rui::` theme, typography, animation, control unit tests |
| `ui_driven_test.cpp` | Resolute-SDK | 5 | Hidden-window `rui::` control tests via `ui_host.h` |
| `ui_coverage_test.cpp` | Resolute-SDK | 4 | Driven `rui::` animation, DPI hit-test, and overflow coverage |
| `ui_render_test.cpp` | Resolute-SDK | 13 | Offscreen WIC renders of `rui::` controls against `golden/` |
| `golden/README.md` | Resolute-SDK | 0 | Documents the 48 control golden PNGs for `ui_render_test.cpp` |
| `golden/*.png` (48 files, listed below) | Resolute-SDK | 0 | Control goldens consumed only by `ui_render_test.cpp` |
| `icon_manifest_test.cpp` | Resolute-SDK | 2 | Repointed to `shared/`; scanner shared via `icon_manifest_audit.h` |
| `icon_manifest.txt` | Per-repo | 0 | SDK tracks `shared/resolute-ui/`; Resolute keeps launcher rows |
| `sdk_safety_audit_test.cpp` | Split | 8 / 1 | 8 `rui::` cases to SDK; 1 launcher case to `launcher_wndproc_test.cpp` |
| `ui_headful_test.cpp` | Split | 5 / 5 | 4 UI + 1 flasher to SDK; 5 launcher cases to `launcher_headful_test.cpp` |
| `ui_host.h` | Resolute-SDK | 0 | Shared hidden UI host; Resolute includes from `sdk/tests/` |
| `main.cpp` | Resolute-SDK | 0 | Shared Catch2 + focus-guard entry; Resolute builds from `sdk/tests/` |
| `focus_guard.h` | Resolute-SDK | 0 | Shared focus-guard API; Resolute includes from `sdk/tests/` |
| `focus_guard.cpp` | Resolute-SDK | 0 | Shared focus-guard implementation; Resolute builds from `sdk/tests/` |
| `fence.h` | Resolute-SDK | 0 | Shared headful fence API; Resolute includes from `sdk/tests/` |
| `fence.cpp` | Resolute-SDK | 0 | Shared headful fence implementation; Resolute builds from `sdk/tests/` |
| `fence_test.cpp` | Resolute-SDK | 6 | Tests shared `fence` and `focus_guard`; no launcher dependency |
| `focus_hook/focus_hook.h` | Resolute-SDK | 0 | Shared in-context hook header; Resolute includes from `sdk/tests/` |
| `focus_hook/focus_hook.cpp` | Resolute-SDK | 0 | Shared focus hook DLL source; Resolute builds from `sdk/tests/` |
| `focus_hook_test.cpp` | Resolute-SDK | 4 | Tests shared `focus_hook` failure handling; no launcher dependency |
| `helpers/flasher.cpp` | Resolute-SDK | 0 | Helper exe for the adopted-window case in `ui_headful_test.cpp` |
| `fixtures/fixtures.h` | Resolute-SDK | 0 | Shared disposable registry and file-tree fixture API |
| `fixtures/fixtures.cpp` | Resolute-SDK | 0 | Shared disposable fixture implementation |
| `fixtures/suite_teardown.cpp` | Resolute-SDK | 0 | Shared Catch2 fixture teardown listener |
| `fixtures_test.cpp` | Resolute-SDK | 13 | Tests shared disposable fixtures; no launcher dependency |
| `parity/parity.h` | Resolute-SDK | 0 | Shared registry/file snapshot parity API for ported tools |
| `parity/parity.cpp` | Resolute-SDK | 0 | Shared parity implementation |
| `parity_test.cpp` | Resolute-SDK | 14 | Tests shared parity instrument against shared fixtures |
| `launcher_wndproc_test.cpp` | Resolute | 1 (+1) | Includes `../src/main.cpp` and receives 1 launcher audit case |
| `visual_pair.h` | Resolute | 0 | Launcher visual-pair spec and region comparison types |
| `visual_pair_util.h` | Resolute | 0 | Launcher visual-pair PNG/baseline loader utilities |
| `visual_pair_spec.txt` | Resolute | 0 | Launcher region layout specification |
| `visual_pair_test.cpp` | Resolute | 22 | Launcher visual-pair engine drills and region checks |
| `house_style_test.cpp` | Resolute | 3 | Reads Resolute `contract.md`; moves with contract in `D01 T01 §4` |
| `refdata_embed_test.cpp` | Resolute | 6 | Tests Resolute refdata fixtures; moves with tooling in `D02 T01 §3` |
| `helpers/refdata_blob.h` | Resolute | 0 | Helper header for `refdata_embed_test.cpp`; moves in `D02 T01 §3` |

## Complete Golden PNG Inventory (48 files, all moved to `Resolute-SDK/tests/golden/`)

Every file below is an offscreen render of a `shared/resolute-ui` control consumed exclusively by `ui_render_test.cpp`:

- `golden/contentview-empty-dark-96.png`, `golden/contentview-empty-dark-144.png`, `golden/contentview-empty-light-96.png`, `golden/contentview-empty-light-144.png`
- `golden/contentview-empty-inbox-dark-96.png`, `golden/contentview-empty-inbox-dark-144.png`, `golden/contentview-empty-inbox-light-96.png`, `golden/contentview-empty-inbox-light-144.png`
- `golden/contentview-error-dark-96.png`, `golden/contentview-error-dark-144.png`, `golden/contentview-error-light-96.png`, `golden/contentview-error-light-144.png`
- `golden/contentview-success-dark-96.png`, `golden/contentview-success-dark-144.png`, `golden/contentview-success-light-96.png`, `golden/contentview-success-light-144.png`
- `golden/glyphs-dark-96.png`, `golden/glyphs-dark-144.png`, `golden/glyphs-light-96.png`, `golden/glyphs-light-144.png`
- `golden/listview-dark-96.png`, `golden/listview-dark-144.png`, `golden/listview-light-96.png`, `golden/listview-light-144.png`
- `golden/popupmenu-dark-96.png`, `golden/popupmenu-dark-144.png`, `golden/popupmenu-light-96.png`, `golden/popupmenu-light-144.png`
- `golden/sidebar-collapsed-dark-96.png`, `golden/sidebar-collapsed-dark-144.png`, `golden/sidebar-collapsed-light-96.png`, `golden/sidebar-collapsed-light-144.png`
- `golden/sidebar-dark-96.png`, `golden/sidebar-dark-144.png`, `golden/sidebar-light-96.png`, `golden/sidebar-light-144.png`
- `golden/statusbar-dark-96.png`, `golden/statusbar-dark-144.png`, `golden/statusbar-light-96.png`, `golden/statusbar-light-144.png`
- `golden/toolbar-dark-96.png`, `golden/toolbar-dark-144.png`, `golden/toolbar-light-96.png`, `golden/toolbar-light-144.png`
- `golden/toolbar-overflow-dark-96.png`, `golden/toolbar-overflow-dark-144.png`, `golden/toolbar-overflow-light-96.png`, `golden/toolbar-overflow-light-144.png`

## Shared Headers Added in `Resolute-SDK/tests/`

- `tests/headful_helpers.h`: holds the shared child-process job-object and stand-down helpers (`Child`, `CaseJob`, `StartInJob`, `WaitOrStandDown`) extracted from the split `ui_headful_test.cpp` so both SDK and launcher headful cases share one implementation.
- `tests/icon_manifest_audit.h`: holds the shared manifest parser, SVG/bitmap/referrer resolution check, and narrow-literal source scanner so both `Resolute-SDK/tests/icon_manifest_test.cpp` and `Resolute/tests/launcher_icon_manifest_test.cpp` enforce both audit directions without duplicating logic.
