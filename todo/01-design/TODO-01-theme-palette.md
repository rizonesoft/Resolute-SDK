---
schema_version: 1
id: theme-palette
domain: 01-design
status: active
title: "TODO-01 -- The chosen palette in the UI library"
---

# TODO-01 -- The chosen palette in the UI library

> **Goal:** Every surface drawn with the UI library shows the warm neutral ramp and the Amber fallback accent that `DESIGN.md` section 3 states, in light and dark, with the contrast floor proven by a test and the rendered goldens re-captured, so the code and the contract agree.

> **Current state:** Measured 2026-11-15. The operator chose identity B, "Layers", that day, and `DESIGN.md` section 3 "Palette values" carries its nine token values per theme. `shared/resolute-ui/src/theme.cpp` still holds the earlier cool-grey palette (`background` `RGB(30, 30, 30)` dark and `RGB(243, 243, 243)` light) and falls back to `RGB(0, 120, 212)` when DWM reports no accent. The layout, controls, type ramp and spacing are unchanged by the identity. The goldens and the house-style contract that would catch a wrong colour are still in Resolute (`tests/golden/`, `docs/captures/house-style/contract.md`). **Corrected 2026-12-06:** `tests/golden/` (48 PNGs) and `tests/ui_render_test.cpp` moved to this repository in `D00 T01 §3` (`b60be641`); only `docs/captures/house-style/contract.md` and `tests/house_style_test.cpp` remain in Resolute (`§4`). `Theme::IsHighContrast()` queries `SPI_GETHIGHCONTRAST` only and does not yet map `Theme::Colors()` to `GetSysColor` (gap filed as `§9`).

## Inputs

- `DESIGN.md` section 3: the token table this file implements, and the 4.5:1 text and 3:1 border floors it must keep.
- `shared/resolute-ui/src/theme.cpp` and `shared/resolute-ui/include/resolute/theme.h`: the two palettes and the accent derivation.
- -> XREF: D00 T01 §3 -- the suite that carries the goldens and the house-style test this file re-captures and moves

## Outcome

- A window drawn with the library shows the section 3 values in both themes, read back from the rendered pixels.
- A test fails when any text or border token pair falls under its contrast floor.
- The goldens are the new palette, and the house-style contract lives beside the code it describes.

**Adjacency:** list=not-applicable (a palette holds no records to find); document=not-applicable (nothing is carried or printed); settings=applicable @ D01 T01 §1; reporting=not-applicable (no data is summarised); notifications=not-applicable (no lifecycle to notify); permissions=not-applicable (reading a colour needs no right); audit=not-applicable (no user change to trail); exchange=not-applicable (nothing imported or exported); reverse=not-applicable (the theme setting is its own reverse)

**Adjacency rationale:** The one adjacent surface is the theme setting: follow-system, light or dark, which §1 must keep working across the new values, with the system accent still winning over the fallback. Everything else a tool owes is owned by the tool that draws the surface.

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Palette values in the theme | -- | [x] |
| 2 | §2 | Contrast floor test for token pairs | §1 | [x] |
| 3 | §3 | Rendered goldens re-captured | §1, D00 T01 §3 | [x] |
| 4 | §4 | House-style contract moved from Resolute | D00 T01 §3 | [x] |
| 5 | §5 | Chart control for values over time | §1, §9 | [x] |
| 6 | §6 | Tool window layout as one shared control | §1 | [x] |
| 7 | §7 | Control lifetime, re-entrancy, and safety hardening | D00 T01 §3 | [x] |
| 8 | §8 | Control a11y, interaction and render | §1, D00 T01 §3 | [x] |
| 9 | §9 | High contrast system-colour palette override | §1 | [x] |
| 10 | §10 | Adjacent-pixel inline-edit contrast test | §1 | [x] |
| 11 | §11 | In-memory golden geometry unit tests | §3 | [x] |
| 12 | §12 | Chart headful UIA SetFocus | §5 | [ ] |
| 13 | §13 | Verify ToolWindow capture provenance note | §6 | [x] |
| 14 | §14 | Zero-write audit hook and writable-host checkpoint | §11 | [x] |
| 15 | §15 | Record reviewer-pin design-check alignment | §8 | [x] |

## 1. Palette Values in the Theme

> **Started:** 2026-12-06T14:48:00Z

The two palettes in `theme.cpp` take the values `DESIGN.md` section 3 states, and the accent fallback becomes Amber. The system accent, high contrast and the theme crossfade keep working exactly as they do. **Corrected 2026-12-06:** (1) `tests/golden/` moved here in `D00 T01 §3` and runs in `ctest --preset debug`, `--preset release`, and `gates.yml`, so this section re-captures `tests/golden/*.png` (`RESOLUTE_UPDATE_GOLDENS=1` scoped only to the capture run) in the same implementation commit to keep CI green while `§3` verifies the geometry-only-colour-changed invariant against pre-`§1` goldens and the negative pre-palette-golden failure check. (2) `Theme::IsHighContrast()` currently queries `SPI_GETHIGHCONTRAST` without overriding `Theme::Colors()` via `GetSysColor`; item 4 keeps `Theme::IsHighContrast()` and its test untouched while full high-contrast system-colour override is filed as `§9`. (3) `Theme::ReadSystemAccent()` delegates to a deterministic testable helper `Theme::ApplySystemAccent(std::optional<COLORREF>)` that blends `accentSubtle` against `DarkPalette.background`/`LightPalette.background` (removing hardcoded cool-grey literals) and applies the per-theme Amber fallback (`#FFB020`/`#3A3018` dark, `#8A5A00`/`#F6E7C6` light) when DWM accent is absent. (4) Item 5 captures composite offscreen Direct2D renders of the shared controls (Toolbar, Sidebar, ListView, StatusBar) in both themes to `docs/captures/theme-palette-light.png` and `docs/captures/theme-palette-dark.png` with provenance in `docs/captures/theme-palette-README.md` and pixel read-back verifying the rendered warm ramp. **Corrected 2026-12-06 (plan review):** Folded all 6 plan-review findings: (P1) add `Theme::EnsureContrast(COLORREF fg, COLORREF bg, float minRatio)` preserving accent hue while enforcing 4.5:1 text and 3:1 interactive floors on `Sidebar` badge text (`sidebar.cpp:548,556`) and keyboard focus ring (`sidebar.cpp:584`) and test near-background system accents in both themes; (P2) migrate remaining literal colours in `sidebar.cpp:1007` (tooltip bg/text -> `c.surfaceHigh`/`c.text`), `popupmenu.cpp:261` (`hbrBackground` -> `nullptr` with `WM_ERASEBKGND` returning 1), and `contentview.cpp:239,332,392` (empty icon -> `Theme::SecondaryIconColor()`, error/success text -> `c.error`/`c.success` contrast-safe); (P2) update `System accent derivation wires the registry value` for both Amber defaults and test `ApplySystemAccent(known)` then `ApplySystemAccent(std::nullopt)` across all 10 fields (`accent`, `surfaceActive`, `accentHover`, `accentPressed`, `accentSubtle` in Dark and Light); (P2) drive `IDC_TB_THEME` on `Toolbar` through Dark -> Light -> System and read back repainted control colours including System matching `Theme::IsDarkMode()`; (P2) explicitly rebuild `debug` and `release`, scope `RESOLUTE_UPDATE_GOLDENS=1` to capture only, run both CTest presets with update unset, and rebuild mutated `theme.cpp` for the negative proof; (P3) record the palette and fallback change in `CHANGELOG.md`.

**Phase:** 2
**Needs:** windows-host
**Surface:** yes
**Fidelity:** every surface the library draws, against `DESIGN.md` section 3 "Palette values" in light and dark.
**Job:** a person sees the suite in its own colours and can still read every label. Consumer: the rendered window, read back by pixel.
**Treatment:** the nine tokens per theme set from the table, the remaining tokens derived on the same warm ramp. Cheaper substitute that fails the checkpoint: changing `background` alone, which leaves the toolbar and status bar cool grey beside it.
**Chrome:** the library's own controls; no control gains or loses a part.

**Build order:**

1. Set `DarkPalette` and `LightPalette` in `shared/resolute-ui/src/theme.cpp` from the table and add `Theme::ApplySystemAccent(std::optional<COLORREF>)` and `Theme::EnsureContrast(COLORREF, COLORREF, float)` in `theme.h`/`theme.cpp`. Done when: each listed and derived token equals its table value, no cool-grey literal remains, and contrast-safe accent helper enforces 4.5:1 text and 3:1 interactive floors.
2. Migrate remaining literal control colours (`sidebar.cpp:548,556,584,1007`, `popupmenu.cpp:261`, `contentview.cpp:239,332,392`) to theme tokens and contrast-safe accent roles, and update `DESIGN.md` section 3 and `CHANGELOG.md`. Done when: `python scripts/design-lint.py` passes with zero literals.
3. Update `tests/ui_test.cpp` and `tests/ui_render_test.cpp` (18 listed + derived tokens, 10-field system/fallback accent round-trip, near-background system accent contrast tests, `IDC_TB_THEME` toolbar cycle pixel read-back, composite captures), rebuild `debug` and `release`, re-capture `tests/golden/*.png` with `RESOLUTE_UPDATE_GOLDENS=1` scoped to capture only, then verify both presets with update unset and negative rebuild check. Done when: all presets, pixel read-back, and design checks pass.

- [x] Set the nine listed tokens of `DarkPalette` and `LightPalette` in `shared/resolute-ui/src/theme.cpp` to the `DESIGN.md` section 3 values. Done when: a unit test reads each token back and compares it with the table. Cheaper substitute: typing the values into a tool, which rule 2 of the contract forbids.
- [x] Derive `surfaceHover` (`#2A2E36` dark, `#E2DFD8` light), `surfaceActive` (`#FFB020` dark, `#8A5A00` light), `accentHover` (`#FFC253` dark, `#BD7B00` light), `accentPressed` (`#E19100` dark, `#4C3200` light), the four elevation tokens (`#121418`/`#17191E`/`#1F2228`/`#2A2E36` dark; `#FCFBF9`/`#F6F5F2`/`#ECEAE5`/`#E2DFD8` light), and `statusBarText` (`#B0B3BA` dark, `#56524A` light) on the warm ramp, keeping each pair above its floor, and bind remaining literal control colours in `sidebar.cpp:1007`, `popupmenu.cpp:261`, and `contentview.cpp:239,332,392` to theme tokens. Done when: `DESIGN.md` section 3 lists the derived values, `CHANGELOG.md` records the change, and unit/render tests plus `python scripts/design-lint.py` pass. Cheaper substitute: leaving controls or derived tokens cool grey, which shows as mismatched strips on hover, tooltips, popups, or content states.
- [x] Change the no-accent fallback in `shared/resolute-ui/src/theme.cpp` (`Theme::ApplySystemAccent(std::optional<COLORREF>)` called by `Theme::ReadSystemAccent()`) from `RGB(0, 120, 212)` to Amber `#FFB020`/`#3A3018` in dark and `#8A5A00`/`#F6E7C6` in light, with `accentHover` and `accentPressed` derived via `AdjustLightness` and system-accent `accentSubtle` blended against `DarkPalette.background`/`LightPalette.background`, plus `Theme::EnsureContrast(COLORREF fg, COLORREF bg, float minRatio)` applied to `Sidebar` badge text (4.5:1) and keyboard focus ring (3:1). Done when: the registry test expects both Amber defaults, the deterministic test applies a known system colour then `std::nullopt` asserting all 10 fields (`accent`, `surfaceActive`, `accentHover`, `accentPressed`, `accentSubtle` in Dark and Light), and near-background system accent tests prove >= 4.5:1 badge text and >= 3:1 focus ring contrast in both themes. Cheaper substitute: copying a near-background system colour verbatim into badge text and focus ring without contrast enforcement.
- [x] Keep `Theme::IsHighContrast()` untouched (full system-colour palette override is filed as `§9`). Done when: `IsHighContrast agrees with the system call` continues to pass unchanged.
- [x] Drive `IDC_TB_THEME` on `Toolbar` through Dark -> Light -> System reading back repainted control colours (including System against `Theme::IsDarkMode()`), render a composite window of the shared controls (Toolbar, Sidebar, ListView, StatusBar) in both themes via offscreen Direct2D with pixel read-back against `DESIGN.md` section 3, capture `docs/captures/theme-palette-light.png` and `docs/captures/theme-palette-dark.png` with `docs/captures/theme-palette-README.md`, and re-capture `tests/golden/*.png` with `RESOLUTE_UPDATE_GOLDENS=1` scoped only to the capture run after rebuilding `debug` and `release`. Done when: the two captures and provenance are committed, pixel read-back and toolbar-cycle tests pass, `ctest --preset debug` and `ctest --preset release` pass with `RESOLUTE_UPDATE_GOLDENS` unset after rebuilding both presets, and `python scripts/design-lint.py` passes.
- [x] Commit: `theme: the warm ramp and the Amber fallback accent`

**Test checkpoint:** Rebuild `debug` and `release` (`cmake --build --preset debug` and `cmake --build --preset release`), run `reskit\cmake\bin\ctest.exe --preset debug -L theme` (covering all 18 listed tokens, derived warm-ramp tokens, 10-field system/fallback accent round-trip, near-background system accent contrast >= 4.5:1 text and >= 3:1 focus ring, `IDC_TB_THEME` cycle pixel read-back, and light/dark composite pixel read-back), run `reskit\cmake\bin\ctest.exe --preset debug` and `reskit\cmake\bin\ctest.exe --preset release` with `RESOLUTE_UPDATE_GOLDENS` unset, run `python scripts/design-lint.py`, and prove negative failure by mutating one token in `theme.cpp`, rebuilding `debug`, observing the named theme assertion fail, and reverting.

> **Verified:** 2026-12-06 | §1 | 717a3e311063307e52c6619e54e5e4bf426df373
> **Review:** `docs/reviews/d01-t01-s1.json`

## 2. Contrast Floor Test for Token Pairs

> **Started:** 2026-12-06T16:07:00Z

`DESIGN.md` section 3 sets 4.5:1 for text and 3:1 for borders and interactive elements, and Resolute found two pairs under the floor only on a capture. A test over the token pairs finds it at build time. **Corrected 2026-12-06:** `tests/CMakeLists.txt` discovers `*_test.cpp` via `CONFIGURE_DEPENDS`, so adding `tests/contrast_test.cpp` registers automatically; the test computes WCAG 2.1 relative luminance and contrast ratio independently from `DarkPalette` and `LightPalette` (never hand-typed ratios), prints every pair's name, measured ratio, and floor, and uses a unique CTest label `[contrast]` (`ctest --preset debug -L contrast -V`). **Corrected 2026-12-06 (plan review):** Folded all 5 plan-review findings: (P1) include `statusBarText` on `surfaceHover` and `StatusBar` notification text on its tinted pill (`statusbar.cpp:568` updated with `Theme::EnsureContrast(..., 4.5f)`) tested with both default accent and a ground-matching colour in both themes; (P1) update `Toolbar` hover border (`toolbar.cpp:447-448`, full settled opacity with `EnsureContrast(c.border, c.toolbar, 3.0f)`) and keyboard focus ring (`toolbar.cpp:598-599`, full opacity with `EnsureContrast(c.accent, c.toolbar, 3.0f)`) and measure settled composited rendered pixels against adjacent ground for Amber fallback and near-ground system accent in both themes at >= 3.0:1; (P2) unify the authoritative border/interactive matrix (`border` on `background`, `surface`, `surfaceHover`, `toolbar`, `statusBar`; `accent` on `background`, `surface`); (P2) prove both negative failures independently (lower `textSecondary` for 4.5:1 text floor AND set `border = background` for 3.0:1 border floor), rebuilding Debug for each; (P2) rebuild Debug before the checkpoint and select the unique `[contrast]` label with `-V`.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Harden `StatusBar` notification text (`statusbar.cpp:568`) and `Toolbar` hover border + focus ring (`toolbar.cpp:447-448,598-599`) with `Theme::EnsureContrast` and full settled opacity. Done when: rendered notification text clears 4.5:1 and rendered toolbar hover border + focus ring clear 3.0:1 even under ground-matching colours.
2. Add `tests/contrast_test.cpp` (`[ui][theme][contrast]`) computing WCAG 2.1 contrast independently for the full text (4.5:1) and border/interactive (3.0:1) matrices plus rendered composited checks on `StatusBar` and `Toolbar` in both themes. Done when: Debug rebuild + `ctest --preset debug -L contrast -V` prints every pair, ratio, and floor and passes, and both text and border mutations fail by name.

- [x] Add `tests/contrast_test.cpp` (`[ui][theme][contrast]`) computing WCAG 2.1 relative luminance and contrast independently for `text` (on `background`, `surface`, `surfaceHover`, `toolbar`, `accentSubtle`, `surfaceBase`, `surfaceLow`, `surfaceMid`, `surfaceHigh`), `textSecondary` (on `background`, `surface`, `surfaceHover`, `toolbar`, `surfaceBase`, `surfaceLow`, `surfaceMid`, `surfaceHigh`), `statusBarText` (on `statusBar`, `surfaceHover`), and `StatusBar` notification text on its tinted pill (default accent and ground-matching colour, hardening `statusbar.cpp:568`), at 4.5:1 in both themes. Done when: `ctest --preset debug -L contrast -V` passes and prints every pair's theme, name, measured ratio, and floor. Cheaper substitute: asserting a hand-typed ratio, which is not a measurement.
- [x] Add the unified 3:1 pairs in `tests/contrast_test.cpp`: `border` on `background`, `surface`, `surfaceHover`, `toolbar`, and `statusBar`; `accent` on `background` and `surface`; and settled composited rendered checks for `Toolbar` hover border (`toolbar.cpp:447-448`) and keyboard focus ring (`toolbar.cpp:598-599`) under both Amber fallback and a near-ground system accent in both themes. Done when: all pairs and rendered indicators pass >= 3.0:1 in both themes.
- [x] Prove both floors can fail: (1) lower `textSecondary` in `theme.cpp`, rebuild `debug`, and observe the named 4.5:1 failure with pair/ratio/floor; (2) set `border` equal to `background` in `theme.cpp`, rebuild `debug`, and observe the named 3.0:1 failure (`1.00:1`); then revert, rebuild `debug` and `release`, and re-run green. Done when: both negative failures and restored passes are recorded.
- [x] Commit: `tests: the contrast floor is measured for every token pair`

**Test checkpoint:** Rebuild `debug` and `release` (`cmake --build --preset debug` and `cmake --build --preset release`), run `reskit\cmake\bin\ctest.exe --preset debug -L contrast -V` confirming both themes and every pair/ratio/floor appear and pass, run full `ctest --preset debug` and `ctest --preset release`, run `python scripts/design-lint.py`, and record both negative rebuild proofs (`textSecondary` 4.5:1 and `border` 3.0:1).

> **Verified:** 2026-12-06 | §2 | 85bd01fd82ec0bac6222b7ee14707aed7f9b930b
> **Review:** `docs/reviews/d01-t01-s2.json`

## 3. Rendered Goldens Re-Captured

> **Started:** 2026-12-06T16:54:00Z

The offscreen render goldens pin what each control looks like per theme and scale. A palette change makes every one of them differ, and each difference has to be the palette and nothing else. **Corrected 2026-12-06:** All 48 `tests/golden/*.png` files were re-captured in `D01 T01 §1` (`79bdd0fc5222ad06e00684a7e955808dabb559b0`) using `RESOLUTE_UPDATE_GOLDENS=1` so `gates.yml` stayed green when the palette landed (`kChannelTolerance == 8` unchanged). **Corrected 2026-12-06 (plan review):** Folded all 5 plan-review findings: (P1) `scripts/golden-geometry-check.py` verifies BOTH outer foreground masks/bounding boxes AND internal local edge maps (4-neighbor per-pixel gradients) independently of palette values, with unit tests accepting a palette-only recolour and rejecting a 1px interior glyph shift inside an unchanged filled outline; (P2) require identical filename sets, successful PNG decoding, equal dimensions, and exact `--expect-count 48` completed comparisons, with unit tests proving missing pair, unreadable PNG, and dimension mismatch each exit non-zero; (P2) verify the committed `tests/golden/*.png` byte-identically without recapturing (`git status --short tests/golden` clean), rebuild Debug and Release, clear BOTH `RESOLUTE_UPDATE_GOLDENS` and `RESOLUTE_GOLDEN_DIR_OVERRIDE`, and run `ctest -L render` in both Debug and Release; (P2) run the negative pre-palette check in an isolated scratch copy via `RESOLUTE_GOLDEN_DIR_OVERRIDE` (replacing `sidebar-dark-96.png` with `aae9e315:tests/golden/sidebar-dark-96.png`) asserting nonzero `differing pixels:` specifically for `sidebar-dark-96` (not a load failure), then clear the override and confirm the committed goldens pass; (P3) fix the tolerance wording (`raising the comparison tolerance` hides layout changes; retain `kChannelTolerance == 8`).

**Phase:** 2
**Needs:** windows-host, display-session
**Surface:** no

**Build order:**

1. Verify all 48 committed `tests/golden/*.png` (re-captured in `D01 T01 §1` `79bdd0fc`) against fresh Debug and Release `ctest -L render` runs with `RESOLUTE_UPDATE_GOLDENS` and `RESOLUTE_GOLDEN_DIR_OVERRIDE` unset. Done when: both presets pass with `kChannelTolerance == 8` unchanged and zero recaptures.
2. Add `scripts/golden-geometry-check.py` and `scripts/tests/test_golden_geometry_check.py` verifying outer foreground masks, bounding boxes, and internal edge maps across all 48 goldens against `aae9e315`. Done when: `python scripts/golden-geometry-check.py --baseline aae9e31549bc7132ea1bb176c1b05d324e0d3502 --expect-count 48` reports `0/48` shape/edge changes and unit tests pass.

- [x] Verify all 48 committed `tests/golden/*.png` files (re-captured in `D01 T01 §1` `79bdd0fc`, each control, light and dark, 96 and 144 DPI) without recapturing, rebuilding both `debug` and `release` and running `ctest --preset debug -L render` and `ctest --preset release -L render` with `RESOLUTE_UPDATE_GOLDENS` and `RESOLUTE_GOLDEN_DIR_OVERRIDE` unset. Done when: both presets pass on the committed files with `kChannelTolerance == 8` unchanged. Cheaper substitute: raising the comparison tolerance, which hides a real layout change.
- [x] Add `scripts/golden-geometry-check.py` and `scripts/tests/test_golden_geometry_check.py` comparing all 48 goldens at `aae9e315` vs `HEAD` for exact filename-set equality, successful decode, equal dimensions, foreground mask/bounding box, and internal edge maps (catching a 1px interior glyph shift inside an unchanged outline), and run the isolated scratch-copy negative check (`RESOLUTE_GOLDEN_DIR_OVERRIDE` with pre-palette `sidebar-dark-96.png`) asserting nonzero `differing pixels:` specifically for `sidebar-dark-96`. Done when: the geometry checker reports `0/48` shape/edge changes, its unit tests pass (recolour accepted; interior glyph shift, missing pair, unreadable PNG, and dimension mismatch rejected), and the scratch negative check fails on `sidebar-dark-96` pixel mismatch before committed goldens pass.
- [x] Commit: `tests: goldens re-captured on the new palette, geometry unchanged`

**Test checkpoint:** Rebuild `debug` and `release`, unset `RESOLUTE_UPDATE_GOLDENS` and `RESOLUTE_GOLDEN_DIR_OVERRIDE`, run `reskit\cmake\bin\ctest.exe --preset debug -L render` and `reskit\cmake\bin\ctest.exe --preset release -L render`, run `python scripts/golden-geometry-check.py --baseline aae9e31549bc7132ea1bb176c1b05d324e0d3502 --expect-count 48` and `python -m unittest scripts/tests/test_golden_geometry_check.py`, and prove the isolated scratch-copy negative check fails with nonzero `differing pixels:` specifically for `sidebar-dark-96`.

> **Verified:** 2026-12-06 | §3 | dc4e50bd1101a4473a4598a55b6d76739e3e10ba
> **Review:** `docs/reviews/d01-t01-s3.json`

## 4. House-Style Contract Moved From Resolute

> **Started:** 2026-12-06T17:37:00Z

`docs/captures/house-style/contract.md` in Resolute lists the constants the shared controls are built from, and a test fails when the code and the contract disagree. It describes SDK code, so it belongs here with the test that reads it. **Corrected 2026-12-06:** `tests/CMakeLists.txt` in Resolute-SDK must define `RESOLUTE_CONTRACT_PATH="${CMAKE_SOURCE_DIR}/docs/captures/house-style/contract.md"` so `tests/house_style_test.cpp` resolves the contract here. **Corrected 2026-12-06 (plan review):** Folded all plan-review findings: (P1) `ParseContract` in `tests/house_style_test.cpp` must recognize contract table rows independently of integer validation, rejecting malformed values (e.g., `201 px`) with symbol and line number AND rejecting duplicate symbol rows with symbol and both line numbers; (P2) add committed fixture-based Catch2 regression tests in `tests/house_style_test.cpp` proving both malformed values and conflicting duplicate rows (with conflicting row placed first) fail with symbol and line numbers; (P2) follow `CONTRIBUTING.md`'s two-repo release sequence: implementation commit (`design: the house-style contract lives with the controls it describes`), follow-up `CHANGELOG.md` commit citing it (since `DESIGN.md` changes), joint push to `origin/main`, then in `D:\GitHub\Resolute` (where `sdk/` is a junction to `D:\GitHub\Resolute-SDK`) pin `sdk.json` to that pushed changelog commit, run `pwsh scripts/sdk.ps1 -Check`, remove both moved files and `RESOLUTE_CONTRACT_PATH`, repoint `docs/captures/house-style/README.md` (identifying the SDK's `scripts/check-all.ps1` from `sdk/`), `docs/framework/standard-window.md:7`, and live `sdk/` `claim:` lines in `todo/00-workspace/TODO-02-test-backbone.md` (including the `tests/ui_test.cpp` `TEST_CASE` count at line 495), run Resolute's build + `ctest` + `python scripts/todo-claims.py`, and commit the launcher migration; (P2) in `DESIGN.md`, link "How it binds" (`DESIGN.md:11`) to `[docs/captures/house-style/contract.md](./docs/captures/house-style/contract.md)`, verify `contract.md`'s backlink (`../../../DESIGN.md`), and update "Pixel-level layout" (`DESIGN.md:252`) to name `docs/captures/house-style/contract.md` and `tests/golden/`; (P3) qualify launcher-specific `D01 T02` / `D01 T02 §5` references in `contract.md`, require all named `housestyle` cases to execute and pass in Debug and Release, and prove the live negative value-mismatch check (`Sidebar::BASE_WIDTH` `200` -> `201` failing at the equality assertion showing `201 == 200`, then restoring original bytes and rerunning green).

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Move `docs/captures/house-style/contract.md` (qualifying launcher-specific `D01 T02` references) and `tests/house_style_test.cpp` into Resolute-SDK, wire `RESOLUTE_CONTRACT_PATH` in `tests/CMakeLists.txt`, harden `ParseContract` to reject malformed values and duplicate symbol rows (with committed fixture-based Catch2 regression tests), update `DESIGN.md` ("How it binds" link + "Pixel-level layout" visual reference), and verify `contract.md`'s backlink to `DESIGN.md`. Done when: all named `-L housestyle` cases (including duplicate-row and malformed-value regression tests) execute and pass in both Debug and Release, and live-mutating `Sidebar::BASE_WIDTH` `200` -> `201` fails at the equality assertion showing `201 == 200` before restoring green.
2. Commit the SDK implementation, add the follow-up `CHANGELOG.md` commit citing it (`CONTRIBUTING.md`), push both to `origin/main`, then in `D:\GitHub\Resolute` pin `sdk.json` to that pushed changelog commit, verify `pwsh scripts/sdk.ps1 -Check`, remove `docs/captures/house-style/contract.md`, `tests/house_style_test.cpp`, and `RESOLUTE_CONTRACT_PATH` from `tests/CMakeLists.txt`, repoint `docs/captures/house-style/README.md` (naming the SDK's `scripts/check-all.ps1` from `sdk/`), `docs/framework/standard-window.md`, and live `sdk/` `claim:` lines in `todo/00-workspace/TODO-02-test-backbone.md`, run Resolute's build + `ctest` + `python scripts/todo-claims.py`, and commit the launcher migration. Done when: both moved files and `RESOLUTE_CONTRACT_PATH` are absent in Resolute, every live reference resolves to the pinned `sdk/` file, `todo-claims.py` and Resolute's suite pass, and the launcher migration is committed.

- [x] Move `docs/captures/house-style/contract.md` and `tests/house_style_test.cpp` from Resolute to the same paths here, define `RESOLUTE_CONTRACT_PATH` in `tests/CMakeLists.txt`, harden `ParseContract` to reject malformed values (e.g., `201 px`) and duplicate symbol rows with symbol and line numbers, and add committed fixture-based Catch2 regression tests for both. Done when: all `-L housestyle` cases execute and pass in Debug and Release, and live-mutating `Sidebar::BASE_WIDTH` from `200` to `201` fails at the equality assertion showing `201 == 200` before restoring green. Cheaper substitute: copying them without removing from Resolute or overwriting duplicate map keys silently.
- [x] Repoint the "How it binds" paragraph (`DESIGN.md:11`) with a resolvable Markdown link to `[docs/captures/house-style/contract.md](./docs/captures/house-style/contract.md)`, verify `contract.md`'s backlink to `DESIGN.md` (and qualify launcher-specific `D01 T02` citations in `contract.md`), and update "Pixel-level layout" (`DESIGN.md:252`) to name `[docs/captures/house-style/contract.md](./docs/captures/house-style/contract.md)` and `tests/golden/`. Done when: every link and path named in both paragraphs resolves in this repository.
- [x] Record the `DESIGN.md` change in `CHANGELOG.md` (citing the implementation commit), push both SDK commits to `origin/main`, then in `D:\GitHub\Resolute` pin `sdk.json` to that pushed changelog commit, verify `pwsh scripts/sdk.ps1 -Check`, remove `docs/captures/house-style/contract.md`, `tests/house_style_test.cpp`, and `RESOLUTE_CONTRACT_PATH`, repoint `docs/captures/house-style/README.md` (naming the SDK's `scripts/check-all.ps1` from `sdk/`), `docs/framework/standard-window.md`, and live `sdk/` claims in `todo/00-workspace/TODO-02-test-backbone.md`, run Resolute's build + `ctest` + `python scripts/todo-claims.py`, and commit the launcher migration. Done when: both moved files and `RESOLUTE_CONTRACT_PATH` are absent in Resolute, every live reference resolves to `sdk/`, `todo-claims.py` and Resolute's suite pass, and the launcher commit lands cleanly.
- [x] Commit: `design: the house-style contract lives with the controls it describes`

**Test checkpoint:** Rebuild `debug` and `release`, run `reskit\cmake\bin\ctest.exe --preset debug -L housestyle -V` and `reskit\cmake\bin\ctest.exe --preset release -L housestyle -V` verifying all named cases (including committed duplicate-row and malformed-value regression tests) execute and pass, prove the live numeric mismatch check (`Sidebar::BASE_WIDTH` `200` -> `201` failing showing `201 == 200`, then restoring original bytes and rerunning green), push SDK implementation + `CHANGELOG.md` commit, and commit + verify Resolute's pinned `sdk.json` migration (`pwsh scripts/sdk.ps1 -Check`, build, `ctest`, `python scripts/todo-claims.py`).

> **Verified:** 2026-12-06 | §4 | 3d0cbbdad8ec0cea6fc07e7706bd0f4c35f003a3
> **Review:** `docs/reviews/d01-t01-s4.json`

## 5. Chart Control for Values Over Time

> **Started:** 2026-12-06T18:32:00Z

MemBoost and Firemin both show memory use over time, and the operator asked for graphs in both on 2026-11-15. A graph is a control, so it is built once here: a tool names its series and the library draws them. `DESIGN.md` section 16 forbids a tool drawing its own. **Corrected 2026-12-06:** Link `uiautomationcore` (standard Windows OS library present in `reskit/llvm-mingw`) and register `src/controls/chart.cpp` in `shared/resolute-ui/CMakeLists.txt` so `Chart` implements native `IRawElementProviderFragmentRoot` / `IRawElementProviderFragment` / `IValueProvider` via `WM_GETOBJECT` and `tests/chart_test.cpp` verifies it with a real `IUIAutomation` client tree walk; place all chart unit, driven, UIA, performance, and golden-render cases in `tests/chart_test.cpp` tagged `[ui][chart]` (and `[render][chart]` for the 4 offscreen goldens `tests/golden/chart-{light,dark}-{96,144}.png`); add `Chart` to `CHANGELOG.md` as a consumer-visible addition. **Corrected 2026-12-06 (plan review):** Folded all 10 plan-review findings: (P1) dense-column reduction preserves peaks and troughs (selecting each column's extremum for at most 1 polyline vertex per pixel column plus a vertical min-max wick when a column holds both peak and trough) while hover, keyboard navigation, and UIA ALWAYS inspect original unreduced visible samples (verified on a dense fixture with a known peak and trough inside one column); (P2) define and test the full live lifecycle (empty placeholder, single-point and constant-value zero-span scaling, `NaN`/`Inf` rejection, timestamp ordering, plot-rect clipping, and selection clamping/clearing on window expiry); (P2) specify and separately test pointer hover (including crossing-line nearest-Y tie-breaking and `WM_MOUSELEAVE`) and keyboard navigation (`WM_SETFOCUS` 2px/1px accent ring, `VK_LEFT`/`VK_RIGHT` endpoint clamping, `VK_UP`/`VK_DOWN` series switching, `VK_HOME`/`VK_END`, `WM_KILLFOCUS`) asserting exact series, timestamp, value, and unit across both series; (P2) verify live `IUIAutomation` tree walk, read-only `IValueProvider` (`SetValue` refused), empty state, focus/value updates across points and series, and `UIA_ValueValuePropertyId` change notifications; (P2) pin the 100,000-point full-pipeline frame budget (`<= 16.6 ms` Release / `<= 50 ms` Debug on a `640x240` DIP plot, timing window selection + reduction + D2D draw) and assert `LastDrawnPointCount() <= plotWidthPx` independently; (P2) depend on stamped `D01 T01 §9` for high-contrast system-colour tokens and add distinct per-series stroke dash patterns (`Solid`, `Dash`, `Dot`, `DashDot`) verified across live HC on/switch/off transitions; (P2) test live reduced-motion transitions (`SPI_GETCLIENTAREAANIMATION` hook: active animation settles immediately on enable, subsequent updates are immediate, and disabling restores animated entry); (P2) use Unix epoch ms UTC with injectable locale/timezone config for deterministic goldens, test local midnight rollover under two locales (`en-US` and `de-DE`) plus DST repeated-hour disambiguation and non-intersecting unclipped label rects at `BASE_MIN_WIDTH = 220` DIPs (96 and 144 DPI); (P2) assert independent pixel/coordinate/label oracles on the golden fixture and prove mutating an interior sample with fixed axes fails golden comparison (with updates disabled) before restoring green; (P3) register `src/controls/chart.cpp` in `RESOLUTEUI_SOURCES`.

**Phase:** 2
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** the chart control in light and dark at 96 and 144 DPI, against `DESIGN.md` sections 3, 4 and 16.
**Job:** a person sees how a value moved over the last minutes or hours and reads any point's exact value. Consumer: the rendered chart, compared with the series it was given.
**Treatment:** a line or filled area per series in theme colours, a time axis and a value axis with units, and the nearest point's value shown on hover and on keyboard focus. Cheaper substitute that fails the checkpoint: a bitmap drawn by the tool, which is neither themed nor reachable by a screen reader.
**Chrome:** the library's own drawing surface, typography and tokens. No new colour outside the theme.

**Build order:**

1. Add `shared/resolute-ui/include/resolute/controls/chart.h` and `src/controls/chart.cpp`: a series model and a Direct2D renderer. Done when: a test series renders offscreen and matches its golden.
2. Add the interaction: hover and keyboard focus name the nearest point. Done when: the UI Automation tree exposes each series and its current value.

- [x] Declare the model in `shared/resolute-ui/include/resolute/controls/chart.h`: named series of timestamped values, a unit, and a visible time window. Done when: a unit test builds a two-series chart and reads both back. Cheaper substitute: a chart that takes pixels, which makes every tool compute its own layout.
- [x] Render lines and filled areas in `shared/resolute-ui/src/controls/chart.cpp` with series colours taken from theme tokens. Done when: the offscreen render matches its golden in light and dark at 96 and 144 DPI.
- [x] Draw the axes: time along the bottom in the user's locale, values up the side with the unit, both from the type ramp. Done when: a series spanning midnight labels the date change, and no label overlaps another at the minimum width.
- [x] Show the nearest point's time and value on hover and on arrow-key focus. Done when: a driven test moves focus across five points and reads five values. Cheaper substitute: hover only, which leaves keyboard users without values.
- [x] Expose each series and its focused value through UI Automation. Done when: a UI Automation walk names every series with its unit.
- [x] Keep a long series cheap: draw at most one point per pixel column. Done when: a series of 100,000 points renders within the frame budget of `DESIGN.md` section 10, measured.
- [x] Honour reduced motion and high contrast. Done when: with animation off a new point appears without a transition, and in high contrast the series use system colours.
- [x] Commit: `ui: a chart control for values over time`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset debug -L chart` passes, with goldens for both themes and scales, and fails when a series value is changed.

> **Verified:** 2026-12-06 | §5 | d22c6bc73d284acec406f8f0ae21176e0294c891
> **Review:** `docs/reviews/d01-t01-s5.json`

## 6. Tool Window Layout as One Shared Control

> **Started:** 2026-12-06T21:30:00Z

`DESIGN.md` section 16 makes every tool's window the same arrangement: sidebar, content header with actions, content, status bar. Seven tools chose it on 2026-11-15. Built once here as a host a tool fills with its sections, so no tool assembles it by hand and the eighty windows cannot drift. **Corrected 2026-12-06:** (1) `Sidebar` (`shared/resolute-ui/include/resolute/controls/sidebar.h`/`.cpp`) currently hardcodes a 6-item `kCategories` array; extend `Sidebar` cleanly with dynamic items (`SetItems(const std::vector<SidebarItem>&)` preserving `kCategories` as the default so all existing tests and goldens remain untouched), `ItemCount()`, `ItemLabel(int)`, `Select(int)` (animating `m_selectionY` and rendering the accent indicator bar at `m_selectionY`), and `SelectionIndicatorY()`. (2) Use already-embedded Lucide icons for the three trailing host sections (`Activity` -> `"view-list"`, `Settings` -> `"settings"`, `About` -> `"badge-info"`) and register `shared/resolute-ui/src/toolwindow.cpp` in both `shared/resolute-ui/CMakeLists.txt` (`RESOLUTEUI_SOURCES`) and `tests/icon_manifest.txt`. (3) Place all tests in `tests/toolwindow_test.cpp` tagged `[ui][toolwindow]` (and `[render][toolwindow]` for the 4 captures `docs/captures/toolwindow-{light,dark}-{96,144}.png` + `docs/captures/toolwindow-README.md`), keeping `tests/ui_test.cpp`'s `TEST_CASE` count unchanged, and record `ToolWindow` and `Sidebar` extensions in `CHANGELOG.md`. **Corrected 2026-12-06 (plan review):** Folded all 10 plan-review findings: (P1) disable sidebar reordering inside `ToolWindow` (`Sidebar::SetReorderEnabled(false)`) and bind sections by stable section identity so driving the existing reorder command can never desynchronize the sidebar label, active page, and header actions; (P1) open with tool section 0 selected, drive real state changes from a verb-labelled primary action (updating rows with icon + state word, full-width status bar text, disabled reasons, error feedback, and state preservation across section switches); (P2) ship real working `Activity` (virtualized newest-first log `ListView` with empty state and `RecordActivity(...)`), `Settings` (real theme/density/tool-option controls with injectable persistence store verified across reopen), and `About` (tool name, version, selectable/copyable build info) pages rather than placeholder labels; (P2) convert `Sidebar` internal item/icon/badge/animation storage to `std::vector` with owned `std::wstring`/`std::string`, resolve icons from current item descriptors (never `kCategories`), clamp selection/focus on replacement, and test 7+ items, shrinking replacement, and DPI/theme invalidation; (P2) define explicit content HWND ownership, resize, show/hide+disable isolation (hidden pages receive no input), hosted `Chart` keyboard/UIA access, dynamic header actions with keyboard-operable overflow menu, and `ActiveCommands()` for `Ctrl+K` consumers; (P2) support full forward/reverse Tab traversal, keyboard selection/activation, visible focus rings, accessible names on collapsed icon-only items, UIA tree following active page, minimum hit targets, and reduced-motion-aware `Sidebar` indicator (instant snap vs animated slide); (P2) implement library-drawn top-level caption (tool icon + name, `HTCAPTION` drag region, minimize/maximize/close buttons, `WM_GETMINMAXINFO` min size, full-width `StatusBar` under both panes, and per-monitor placement save/restore with visible-monitor fallback); (P2) handle live `Theme::IsSystemSettingChangeMessage(...)`, `WM_DPICHANGED`, 600-DIP collapse threshold (`Dpi::Scale(600, dpi)`), Compact/Normal/Comfortable `ToolDensity`, ellipsis + full-text tooltips for long labels, and selectable/copyable machine values; (P2) build Debug and Release `resolute_tests` and run `ctest --preset debug -L toolwindow --no-tests=error` and `--preset release -L toolwindow --no-tests=error` with geometry, state, focus, status, and negative order assertions plus 4 provenance-recorded captures; (P2) support non-blocking pending actions with status-bar progress while navigating and virtualized Activity rendering for 10,000+ entries with reused D2D brushes.

**Phase:** 2
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** the tool window host in light and dark at 96 and 144 DPI, against `DESIGN.md` section 16.
**Job:** a tool declares its sections and gets the suite's window. Consumer: a sample tool built on the host, driven by keyboard.
**Treatment:** the sidebar, header, content and status bar composed from the existing controls, with Activity, Settings and About placed last by the host. Cheaper substitute that fails the checkpoint: a code sample each tool copies, which is fourteen copies again.
**Chrome:** the library's sidebar, toolbar, list and status bar controls.

**Build order:**

1. Add `shared/resolute-ui/include/resolute/toolwindow.h` and `src/toolwindow.cpp`: a host taking a list of sections. Done when: a sample with two sections shows them above Activity, Settings and About.
2. Add the content header's actions and the status text as section properties. Done when: switching sections changes the header, its buttons and the status bar.

- [x] Declare the host in `shared/resolute-ui/include/resolute/toolwindow.h`: sections with a name, an icon, a content view, header actions and a status text. Done when: a sample builds a window from two sections in under twenty lines. Cheaper substitute: exposing only the existing controls, which leaves the arrangement to each tool.
- [x] Implement it in `shared/resolute-ui/src/toolwindow.cpp`, placing the tool's sections first and Activity, Settings and About last. Done when: the sample's sidebar shows that order and the selection indicator slides.
- [x] Draw the content header: title left, actions right, the primary one last as the accent button. Done when: a section with two actions shows them in that order and they are reachable by Tab.
- [x] Collapse the sidebar to icons under 600 pixels of width. Done when: a driven resize collapses and expands it and the selected section stays selected.
- [x] Capture the sample in both themes and scales to `docs/captures/`. Done when: four captures are committed with their provenance.
- [x] Cover it in the suite. Done when: `reskit\cmake\bin\ctest.exe --preset debug -L toolwindow` passes, and fails when Activity is placed before a tool section.
- [x] Commit: `ui: the suite's tool window, declared by its sections`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset debug -L toolwindow` passes and the four captures exist under `docs/captures/`.

> **Verified:** 2026-12-07 | §6 | cac600d5983148051de2d9b7e2e858b028af4d6e
> **Review:** `docs/reviews/d01-t01-s6.json`

## 7. Control Lifetime, Re-entrancy, and Safety Hardening

> **Started:** 2026-12-06T23:08:00Z

Filed from the 2026-11-25 C++ thread-safety and memory-safety hot-spot audit (`docs/reviews/2026-11-25-cpp-safety-audit.md`, findings #1, #2, #7, #10, #12, #13, #18, #20, #21, #22; finding #11 was fixed in `d613820`). Hardens HWND/wrapper teardown, synchronous notification re-entrancy, virtual list bounds on shrink, mouse-capture cancellation, DirectWrite/GDI error paths, and `AnimationManager` thread-affinity, in-callback query, and input validation contracts. **Corrected 2026-12-06:** (1) `Sidebar` gained `m_uiaProvider` in `D01 T01 §6`, so `Sidebar::~Sidebar()` and `WM_NCDESTROY` must also disconnect `m_uiaProvider` alongside clearing `GWLP_USERDATA`, detaching/destroying the child HWND, and cancelling animations. (2) Re-entrancy protection (#2) uses a per-control `std::shared_ptr<bool>` alive token checked across every synchronous `SendMessageW` and modal `PopupMenu::Show`/`TrackPopupMenu` return path in `Sidebar`, `ListView`, and `Toolbar`. (3) Regression tests live in a new `tests/safety_hardening_test.cpp` (tagged `[ui][safety]`) registered in `tests/CMakeLists.txt` and verified under Debug, Release, and the `asan` preset (`scripts/asan-gate.ps1`), with consumer-visible safety changes recorded in `CHANGELOG.md`. **Corrected 2026-12-06 (plan review):** Folded all 11 plan-review findings: (P1 #2) guard every caller of a notifying helper (including `ListView` row-click calling `EndEdit(true)` before reading `m_lastClickIdx`) and test destroying the control on the edit notification from a row click; (P1 #1/#2) scope the alive token to a single HWND instance (`m_windowAlive` freshly allocated in `Create()` and invalidated on `WM_NCDESTROY` and destructor) so HWND-only destruction and destroy+recreate inside `WM_COMMAND` or both `Toolbar` modal returns (`:684`, `:725`, including dismissal) abandon the originating frame cleanly; (P2 #1) delete copy construction and copy assignment on `Sidebar`, `ListView`, and `Toolbar`, clean up tooltip and window timers on teardown, test both destruction orders with pending animations, and verify retained `Sidebar` root/child UIA providers return `UIA_E_ELEMENTNOTAVAILABLE`; (P2 #7) on `ListView::SetItemCount`, clamp negative counts to 0, set selection `-1` when empty or clamp to `count - 1`, cancel/retarget pending scroll/selection animations, invalidate `m_editRow`/`m_lastClickIdx` for removed rows, clamp `m_scrollY`/`m_scrollTargetY`, and test immediately and after `Flush()`/timer in Details and grid layouts; (P2 #18) handle `WM_CAPTURECHANGED` (clear state without stealing the new owner's capture) and `WM_CANCELMODE` (release capture only if still owned and clear state) across `Sidebar`, `ListView`, and `Toolbar`, verifying no stale drag/resize/command and working subsequent clicks/dropdowns; (P2 #10) enforce strict UI-thread affinity on `AnimationManager` via `std::atomic<DWORD> m_uiThreadId` (bound on `Start(HWND)` via `GetWindowThreadProcessId` or first call before `Start`, cleared on `Stop`), deterministically refusing wrong-thread mutations in Debug and Release (`WrongThreadRejectCount()`), and test with two real `std::thread`s; (P2 #13) validate `w > 0 && h > 0`, `size_t` pixel/byte counts, `UINT32` pitch, `size_t` loop indexing, `GetDIBits == h`, and RAII `ReleaseDC`/`DeleteObject` guards in `ListView::ConvertIcon` with boundary and forced-failure handle-cleanup tests; (P2 #12/#20) independently test null DWrite factory and null text format in `Sidebar` badge painting, and force `MF_POPUP` `AppendMenuW` failure in `Toolbar::BuildOverflowMenu` verifying exact submenu destruction count; (P2 #21) define exact in-callback `Count()`/`IsAnimating()`/`Flush()` semantics (excluding finished/dropped items, counting surviving kept + unstepped siblings + newly added non-dropped items, nested `Flush()` invoking no callbacks) and test inside `onUpdate` and `onComplete`; (P3 #22) define `Animation::Step` for `duration <= 0` (immediate snap to `to`, `progress = 1`, `finished = true`, 1 update + 1 complete after delay), `delay < 0` clamped to 0, `dt < 0` clamped to 0, and `easing == nullptr` falling back to `ease::Linear`; (P3) require `[ui][safety]` cases executed with `--no-tests=error` and zero skips in Debug, Release, and `asan` alongside existing `tests/sdk_safety_audit_test.cpp`.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Harden control HWND lifetime, `WM_NCDESTROY`, synchronous command re-entrancy, and `WM_CAPTURECHANGED`/`WM_CANCELMODE` across `Sidebar`, `ListView`, and `Toolbar`. Done when: teardown and re-entrancy regression tests pass under ASan and fatal UBSan.
2. Harden `ListView` shrink/icon-conversion safety, `Sidebar` nullable DirectWrite guards, `Toolbar` submenu leak guard, and `AnimationManager` thread-affinity, `SetTimer` failure, in-callback query, and duration/easing checks. Done when: unit tests cover every finding and pass under ASan and fatal UBSan.

- [x] Audit #1: Clear `GWLP_USERDATA` and destroy or detach the child HWND in `Sidebar`, `ListView`, and `Toolbar` destructors, and handle `WM_NCDESTROY` in all three WndProcs to clear `m_hwnd` and cancel animations. Done when: destroying wrapper before HWND or HWND before wrapper leaves no dangling pointer dispatch under ASan.
- [x] Audit #2: Guard synchronous `SendMessageW` command and edit notifications in `Sidebar`, `ListView`, and `Toolbar` (including modal `TrackPopupMenu` return paths) against parent destruction of `this` during the call. Done when: a parent handler that destroys the control inside `WM_COMMAND` completes without use-after-free under ASan.
- [x] Audit #7 & #18: Clamp `ListView` selection and scroll offset when `SetItemCount` shrinks the list, and handle `WM_CAPTURECHANGED` and `WM_CANCELMODE` in `Sidebar`, `ListView`, and `Toolbar` to clear drag, resize, and press state. Done when: shrinking a list clamps `SelectedIndex()` and scroll offset, and capture loss clears active drag/resize/press state.
- [x] Audit #12, #13, & #20: Check nullable DirectWrite factory and text format in `Sidebar` badge painting; check `w * h * 4` overflow with `size_t` and use RAII for `ReleaseDC`/`DeleteObject` in `ListView` icon conversion; destroy the submenu on failed `AppendMenuW` in `Toolbar::BuildOverflowMenu`. Done when: regression tests verify null-format, overflow/RAII, and failed-append cleanup without leaks or crashes.
- [x] Audit #10, #21, & #22: Enforce UI-thread affinity or synchronization on `AnimationManager`, report accurate in-callback `IsAnimating()`/`Count()`/`Flush()` state during `TickAll`, and validate non-positive duration and null easing pointers in `Animation`. Done when: animation tests verify each contract under ASan and fatal UBSan.
- [x] Commit: `fix(ui): harden control lifetime, re-entrancy, and animation safety`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset debug -L ui` and the sanitizer suite pass with regression tests covering audit findings #1, #2, #7, #10, #12, #13, #18, #20, #21, and #22.

> **Verified:** 2026-12-07 | §7 | ea870f2cc21e0b13fe69ba6d11d49c25e624ff32
> **Review:** `docs/reviews/d01-t01-s7.json`

## 8. Control A11y, Interaction and Render

> **Started:** 2026-12-07T01:46:30Z

Filed from the 2026-11-25 C++ thread-safety and memory-safety hot-spot audit (`docs/reviews/2026-11-25-cpp-safety-audit.md`, findings #4, #14, #15, #16, #17, #19, #23, #24, #25). Fixes inline-edit commit value delivery, monochrome/legacy icon alpha masks, icon-grid virtualization, keyboard accessibility for toolbar dropdowns and sidebar reorder, reduced-motion handling, stable sidebar category IDs, toolbar tooltips, sidebar selection animation, and cross-frame brush reuse. **Corrected 2026-12-07:** (1) `D01 T01 §6` already added `SidebarEntry::id`, `SelectedId()`, `ItemId(idx)`, and `m_items[i].iconName`-based `RebuildIconCache()` (#19), plus `m_selectionY` for `m_showSelectionIndicator` (#24); this section completes #19 with `SetBadgeById(int id, int count)`/`BadgeById(int id)` and reorder identity tests (ensuring badges, icons, and `SelectedId()` track stable IDs across reorder) and completes #24 by rendering the default `Sidebar` selection highlight centered on `m_selectionY` (pixel-identical to existing goldens when settled, visibly sliding mid-animation). (2) Regression tests live in a new `tests/control_interaction_test.cpp` (registered in `tests/CMakeLists.txt`, tagged `[ui][interaction]` and `[render][interaction]`), verified in Debug and Release (`-L ui`, `-L render`, `-L interaction`) plus `python scripts/design-lint.py`, `python scripts/tidy-ratchet.py`, and an Opus 5.5 `--restricted` design check before commit (superseded for `agy` writer by `.conclave/reviewers.toml`, which pins cross-family reviewer `astra` via `scripts/review-dispatch.py --surface`), with consumer-visible API/behavior changes recorded in `CHANGELOG.md`. **Corrected 2026-12-07 (plan review):** Folded all 10 plan-review findings: (P1 #17) in `AnimationManager`, add `IsReducedMotion()`/`SetReducedMotionQueryHook(...)` (defaulting to `SPI_GETCLIENTAREAANIMATION`), snap duration and delay to 0 in `Add`/`Animate`/`AnimateFor`/`AnimateStaggered`/`AnimateStaggeredFor` so reduced motion completes synchronously on the UI thread (respecting wrong-thread refusal before callbacks, in-`onUpdate` cancellation before `onComplete`, nested additions, exact-once staggered `onAllComplete`, and reversal when restored), and make `ListView`'s inline-edit caret steady (non-blinking, visible) when reduced motion is active so `BlinkLoop::Start` never infinite-recurses; (P1 #4) add `LastEditedItem()`, `LastEditedColumn()`, `LastEditedText()`, and `SetEditCommitCallback(EditCommitCallback)` on `ListView`, snapshot the committed `(item, col, text)` before notifying, invoke `m_editCommitCb` first then `IDC_LISTVIEW_EDITED` checking the per-HWND alive token after each external call, preserve the previous committed snapshot on Escape/row-removal cancel, and test nonzero row/col, changed/empty text, Enter/click-away commit, cancel, and destroy/recreate from either callback; (P1 #16) route `Toolbar` keyboard `VK_RETURN`/`VK_SPACE`/`VK_DOWN` on a focused dropdown through the shared mouse popup path (`s_modalChoiceHook` / `PopupMenu::Show`) with per-HWND alive-token guard on both choice and dismissal, preserving normal button activation; (P2 #14) in `ListView::GetIconBitmap`, decode monochrome double-height `hbmMask` (top AND mask + bottom XOR mask, output height `bm.bmHeight / 2`) and apply `hbmMask` transparency to legacy all-zero-alpha color icons while preserving modern partial alpha, extending §7's layout/scanline/GDI cleanup checks to mask reads and verifying via pixel read-back; (P2 #15) virtualize `ListView::PaintIcons` to compute overflow-safe visible row range `[firstRow, lastRow]` from `m_scrollY`, `CellHeight()`, and `size.height` and visit only `[firstRow * cols, min(m_itemCount - 1, (lastRow + 1) * cols - 1)]`, exposing `LastPaintedIconCount()` and `LastPaintedIconRange()` verified on 100,000 items in both icon sizes, partial scroll, incomplete final row, and shrink-to-empty; (P2 #16/#19) support `Alt+Up`/`Alt+Down` (`WM_SYSKEYDOWN`) and `Ctrl+Shift+Up`/`Down` (`WM_KEYDOWN`) reorder in `Sidebar` (both directions, boundaries, `m_reorderEnabled == false`, focus != selection), plus `SetBadgeById`/`BadgeById` (unknown ID no-op / 0), verifying post-move badge writes, `ItemId`/`SelectedId`/focus identity, and post-`RebuildIconCache` icon identity; (P2 #23) display a real non-activating `WS_EX_NOACTIVATE` tooltip window (`TOOLTIPS_CLASSW` or theme-painted popup) on `Toolbar` `0xAA01` timer expiry using `kItems[m_tooltipIdx].tooltip` (no visible popup on hidden host, `ActiveTooltipText()` and `IsTooltipVisible()` matching the real window, focus unchanged, stale timers ignored, dismissed/destroyed on `HideTooltip`/`WM_MOUSELEAVE`/`WM_LBUTTONDOWN`/`WM_NCDESTROY`); (P2 #24) render default `Sidebar` selection highlight centered on `m_selectionY` (verifying an intermediate interpolated frame with `m_showSelectionIndicator == false` and exact 0-diff settled pixel equality against committed goldens in both themes and scales); (P2 #25) cache one `m_solidBrush` bound to `m_brushTarget` (reset in `ReleaseDeviceResources()`) in each of `Sidebar`, `Toolbar`, and `ListView`, exposing `BrushCreateCount()` accounting for every successful brush creation across repeated stateful paints, target replacement, color accuracy, and creation-failure retry; (P2) rebuild Debug, Release, and ASan, execute all named `[interaction]` cases with zero skips, run `-L render` with both golden overrides unset and `git status --short tests/golden` clean, and run `-L safety` in Debug, Release, and ASan.

**Phase:** 2
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** `Sidebar`, `ListView`, and `Toolbar` interactions and rendering against `DESIGN.md` sections 3, 10, and 16.
**Job:** keyboard, reduced-motion, and inline-edit users get working controls and smooth rendering. Consumer: tools hosting the shared controls.
**Treatment:** expose committed edit text and stable sidebar category IDs, virtualize icon-mode paint, honour reduced motion, wire keyboard dropdown/reorder and toolbar tooltips, preserve icon masks, animate `m_selectionY`, and reuse brushes across frames. Cheaper substitute that fails the checkpoint: leaving keyboard or reduced-motion paths unimplemented.
**Chrome:** the library's existing `Sidebar`, `ListView`, and `Toolbar` controls.

**Build order:**

1. Fix `ListView` inline-edit commit value API, monochrome/mask icon conversion, and icon-grid paint virtualization (#4, #14, #15). Done when: edit commit delivers edited text, monochrome icons keep transparency, and icon paint loops only visible rows.
2. Fix `Toolbar` keyboard dropdowns and tooltip display, `Sidebar` stable category IDs, keyboard reorder, selection indicator animation, `AnimationManager` reduced-motion immediate completion, and cross-frame brush reuse (#16, #17, #19, #23, #24, #25). Done when: driven and render tests verify every behavior against `DESIGN.md`.

- [x] Audit #4: Expose committed inline-edit text and coordinates in `ListView` (`listview.h`/`listview.cpp`) so `EndEdit(true)` delivers the edited value to the host. Done when: a test edits a cell, commits with Enter, and reads the updated value.
- [x] Audit #14 & #15: Fix monochrome and legacy mask transparency in `ListView` icon conversion, and restrict icon-mode painting to the visible row range instead of iterating all `N` items. Done when: monochrome icon transparency test passes and a 100,000-item icon paint visits only visible items.
- [x] Audit #16 & #23: Open `Toolbar` dropdown popups on keyboard activation, add keyboard category reorder in `Sidebar`, and display real tooltips when the `Toolbar` tooltip timer fires. Done when: driven keyboard tests open the dropdown, reorder a category, and show the compact-mode tooltip.
- [x] Audit #17, #19, #24, & #25: Honour Windows reduced-motion settings in `AnimationManager`, expose stable category IDs across `Sidebar` reorder and fallback-icon rebuilds, render `Sidebar`'s animated `m_selectionY`, and reuse Direct2D brushes across frames in `Sidebar`, `Toolbar`, and `ListView`. Done when: tests verify reduced-motion jump, stable IDs after reorder, smooth `m_selectionY` rendering, and brush reuse.
- [x] Commit: `fix(ui): inline edit delivery, accessibility, reduced motion, and rendering`

**Test checkpoint:** Rebuild `debug`, `release`, and `asan`; run `reskit\cmake\bin\ctest.exe --preset debug -L interaction --no-tests=error` and `--preset release -L interaction --no-tests=error` (all named cases executed, zero skips), `--preset debug -L render --no-tests=error` and `--preset release -L render --no-tests=error` (with `RESOLUTE_UPDATE_GOLDENS` and `RESOLUTE_GOLDEN_DIR_OVERRIDE` unset and `tests/golden` unchanged), `--preset debug -L safety --no-tests=error`, `--preset release -L safety --no-tests=error`, and `--preset asan -L safety --no-tests=error`, plus `python scripts/design-lint.py` and `python scripts/tidy-ratchet.py`.

> **Verified:** 2026-12-07 | §8 | a0040c67a84191b4af6a3b2efb02c9e6bef5f45e
> **Review:** `docs/reviews/d01-t01-s8.json`

## 9. High Contrast System-Colour Palette Override

> **Started:** 2026-12-06T18:35:00Z

`DESIGN.md` section 3 requires that when Windows high contrast is active, system colours win over the palette entirely. Today `Theme::IsHighContrast()` queries `SPI_GETHIGHCONTRAST` only, while `Theme::Colors()` still returns `DarkPalette` or `LightPalette`. **Corrected 2026-12-06:** Put the new unit tests in `tests/high_contrast_test.cpp` tagged `[ui][theme][highcontrast]` (so `ctest -L theme` runs them in both Debug and Release without altering `tests/ui_test.cpp`'s `TEST_CASE` count), and include `COLOR_HOTLIGHT` alongside the seven listed `GetSysColor` roles in `HighContrastColors`. **Corrected 2026-12-06 (plan review):** Folded all 6 plan-review findings: (P1) add `Theme::RefreshHighContrast()`, `Theme::IsSystemSettingChangeMessage(UINT, WPARAM, LPARAM)` (matching `WM_SYSCOLORCHANGE`, `WM_THEMECHANGED`, and `WM_SETTINGCHANGE` for `SPI_SETHIGHCONTRAST`/`ImmersiveColorSet`), and `Theme::PaletteGeneration()` so `Toolbar` and `Sidebar` invalidate cached icon bitmaps automatically on high-contrast on, contrast-theme-to-contrast-theme switch, and high-contrast off without click or resize (verified on an already-painted window including cached icons); (P1) map all 23 `ColorPalette` tokens explicitly to Windows `GetSysColor` roles (`background`/`surfaceBase`/`surfaceLow`/`scrim`=`COLOR_WINDOW`, `surface`/`surfaceHover`/`toolbar`/`statusBar`/`surfaceMid`/`surfaceHigh`=`COLOR_BTNFACE`, `surfaceActive`/`accent`/`accentPressed`/`accentSubtle`/`error`=`COLOR_HIGHLIGHT`, `accentHover`/`warning`/`info`=`COLOR_HOTLIGHT`, `text`/`success`=`COLOR_WINDOWTEXT`, `textSecondary`=`COLOR_GRAYTEXT`, `border`/`statusBarText`=`COLOR_BTNTEXT`) and add `Theme::SelectedTextColor()` / `Theme::SelectedIconColor()` returning `COLOR_HIGHLIGHTTEXT` in high contrast so selected `Sidebar` and `Toolbar` items pair `COLOR_HIGHLIGHTTEXT` on `COLOR_HIGHLIGHT` cleanly (verified by rendered checks across selected, hover, focus, and normal states with distinct injected role values); (P2) `Theme::AnimateToggle()` always advances `Toggle()` exactly once, cancels/clears any active crossfade (`s_transitionAnimId`, `s_transitionT`), skips blending while high contrast is active, and repaints immediately, and `RefreshHighContrast()` cancels any in-flight crossfade on entry so exiting high contrast restores exact Dark/Light/System mode and current system accent with `IsTransitioning() == false`; (P2) inject production Windows query hooks (`SetSystemQueryHooks(HighContrastQueryFn, SysColorQueryFn)`) beneath `IsHighContrast()` and `Colors()` (with failed `SystemParametersInfoW` returning `false`), and test all three icon helpers with asymmetric RGB channels to catch `COLORREF` vs `0xRRGGBB` byte-order errors; (P2) rebuild both Debug and Release, verify the named `[highcontrast]` cases execute and pass in both presets, and prove the deliberate `Colors()` mutation fails on rebuild before restoring green; (P3) record the consumer-visible high-contrast override and refresh/notification contract in `CHANGELOG.md`.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Add `Theme::SetSystemQueryHooks`, `Theme::RefreshHighContrast`, `Theme::IsSystemSettingChangeMessage`, `Theme::PaletteGeneration`, `Theme::SelectedTextColor`, `Theme::SelectedIconColor`, and full 23-field `GetSysColor` mapping in `shared/resolute-ui/include/resolute/theme.h` and `shared/resolute-ui/src/theme.cpp`, and wire `Sidebar` and `Toolbar` selected text/icon colours and icon cache invalidation. Done when: all 23 tokens, asymmetric-RGB icon helpers, live on/switch/off transitions on painted controls (including cached icons), and `AnimateToggle()` mid-crossfade transitions pass in Debug and Release.
2. Add `tests/high_contrast_test.cpp` (`[ui][theme][highcontrast]`), prove the negative rebuild failure when `Theme::Colors()` ignores high contrast, restore green, and record the change in `CHANGELOG.md`. Done when: Debug and Release `-L highcontrast` and `-L theme` pass and `design-lint.py` exits 0.

- [x] Add full 23-field `GetSysColor` high-contrast palette mapping, `SetSystemQueryHooks` (with failed `SystemParametersInfoW` returning `false`), `RefreshHighContrast`, `IsSystemSettingChangeMessage`, `PaletteGeneration`, `SelectedTextColor`, and `SelectedIconColor` in `shared/resolute-ui/include/resolute/theme.h` and `shared/resolute-ui/src/theme.cpp`, and update `Sidebar` and `Toolbar` to use `SelectedTextColor()` / `SelectedIconColor()` and invalidate cached icons on palette generation changes. Done when: unit and rendered tests with distinct injected `GetSysColor` roles verify all 23 tokens, live on/switch/off repaints including cached icons, and `COLOR_HIGHLIGHTTEXT` on `COLOR_HIGHLIGHT` selected states, and toggling off restores Dark/Light/System plus active system accent. Cheaper substitute: checking `IsHighContrast()` only inside one control or leaving cached icons stale.
- [x] Ensure `Theme::IconColor()`, `Theme::SecondaryIconColor()`, `Theme::AccentIconColor()`, and `Theme::AnimateToggle()` respect high contrast (including asymmetric RGB byte-order checks, advancing `Toggle()` once, cancelling any in-flight crossfade on entry, and never blending stale warm-ramp colours). Done when: `tests/high_contrast_test.cpp` passes in both Debug and Release and a deliberate `Colors()` high-contrast bypass fails on rebuild before restoring green. Cheaper substitute: leaving `AnimateToggle()` blending `s_fromPalette` or swallowing `Toggle()`.
- [x] Record the high-contrast override and `WM_SYSCOLORCHANGE`/`WM_THEMECHANGED`/`SPI_SETHIGHCONTRAST` consumer notification contract in `CHANGELOG.md`. Done when: `CHANGELOG.md` documents the new `Theme` APIs and consumer refresh contract.
- [x] Commit: `theme: high contrast mode resolves palette tokens from Windows system colours`

**Test checkpoint:** Rebuild `debug` and `release`, run `reskit\cmake\bin\ctest.exe --preset debug -L highcontrast -V`, `reskit\cmake\bin\ctest.exe --preset release -L highcontrast -V`, and `reskit\cmake\bin\ctest.exe --preset debug -L theme`, and prove a deliberate rebuild mutation where `Theme::Colors()` ignores high contrast fails the named `[highcontrast]` assertions before restoring green.

> **Verified:** 2026-12-06 | §9 | b090ef0aa282d7eae9990d171ec80b0d6f8ab0b0
> **Review:** `docs/reviews/d01-t01-s9.json`

## 10. Adjacent-Pixel Inline-Edit Contrast Test

> **Started:** 2026-12-07T00:13:00Z

Filed from `D01 T01 §1` Reconciliation 3 P3 finding (`docs/reviews/01-design/D01-T01-s1.md`): `ListView inline editor keeps >= 3:1 border and caret contrast when system accent matches background` samples a single cell-center interior pixel for all five contrast ratios instead of sampling the pixel directly adjacent to each border edge and the caret.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Update `tests/ui_render_test.cpp` so each of the four border edges and the caret compares against its immediately adjacent interior pixel (`editTop + 1`, `editBot - 1`, `editLeft + 1`, `editRight - 1`, `caretX + 2`). Done when: after rebuilding Debug and Release `resolute_tests`, both `ctest --preset debug -R "ListView inline editor" --no-tests=error` and `ctest --preset release -R "ListView inline editor" --no-tests=error` pass.

- [x] Update `ListView inline editor keeps >= 3:1 border and caret contrast when system accent matches background` in `tests/ui_render_test.cpp` to sample each border edge and the caret against its directly adjacent interior pixel rather than reusing the cell center. Done when: all five contrast checks pass against their adjacent interior pixels in both Light and Dark on unselected and F2-selected rows. Cheaper substitute: reusing a single center pixel across all five edges.
- [x] Commit: `tests: sample adjacent interior pixels for ListView inline-edit border and caret contrast`

**Test checkpoint:** After rebuilding Debug and Release `resolute_tests`, both `reskit\cmake\bin\ctest.exe --preset debug -R "ListView inline editor" --no-tests=error` and `reskit\cmake\bin\ctest.exe --preset release -R "ListView inline editor" --no-tests=error` pass.

> **Verified:** 2026-12-07 | §10 | 6d52e1a93bacc8775c1b9c900185f52e10897cb8
> **Review:** `docs/reviews/d01-t01-s10.json`

## 11. In-Memory Golden Geometry Unit Tests

> **Started:** 2026-12-07T00:40:00Z

Filed from `D01 T01 §3` Completion Review (`docs/reviews/01-design/D01-T01-s3.md`): `scripts/tests/test_golden_geometry_check.py` relies on `tempfile.TemporaryDirectory()` for every test case, so read-only review sandboxes error during setup before any assertion runs.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Add `InMemoryGoldenGeometryCheckTests` in `scripts/tests/test_golden_geometry_check.py` exercising `compare_images` and `_open_png` via `io.BytesIO` without touching the filesystem (aside from reading the committed `tests/golden/sidebar-dark-96.png` fixture) so core geometry invariants run in read-only sandboxes. Done when: `python -B -m unittest scripts.tests.test_golden_geometry_check.InMemoryGoldenGeometryCheckTests -v` passes with zero filesystem writes and the full `test_golden_geometry_check.py` suite passes on a writable host.

- [x] Add `InMemoryGoldenGeometryCheckTests` in `scripts/tests/test_golden_geometry_check.py` testing `compare_images` and `_open_png` (`io.BytesIO`) for palette recolour, border delta 9->8 recolour, interior glyph shift, real `sidebar-dark-96.png` single-direction edge erasure, subtle delta-6 mark shift, dimension mismatch, valid PNG loading via `_open_png(io.BytesIO(...))`, and rejection (`UnidentifiedImageError` or `ValueError`) of both a decodable BMP and corrupt non-image bytes via `_open_png(io.BytesIO(...))`, without requiring writable temp directories. Done when: running the in-memory test class via `python -B -m unittest` succeeds with zero filesystem writes and the full suite passes. Cheaper substitute: skipping disk tests instead of keeping both in-memory and CLI disk tests, or only testing corrupt bytes without a decodable BMP.
- [x] Commit: `tests: add in-memory golden geometry unit tests for read-only sandboxes`

**Test checkpoint:** `python -B -m unittest scripts.tests.test_golden_geometry_check.InMemoryGoldenGeometryCheckTests -v` passes with zero filesystem writes (permitted to read the committed `tests/golden/sidebar-dark-96.png` fixture), and `python -m unittest scripts/tests/test_golden_geometry_check.py -v` passes on a writable host with both in-memory and CLI test classes green.

> **Verified:** 2026-12-07 | §11 | 7755601780b250995968f9d1a9a6cce4078453ed
> **Review:** `docs/reviews/d01-t01-s11.json`

## 12. Chart Headful UIA SetFocus

> **Started:** 2026-12-07T01:12:00Z

Filed from `D01 T01 §5` Reconciliation 1 (`docs/reviews/01-design/D01-T01-s5.md`): verify the cleaned review history in `docs/reviews/01-design/D01-T01-s5.md` and add a headful-tier UIA `IUIAutomationElement::SetFocus()` test on `Chart` series children (so `UIAutomationCore`'s foreground activation is exercised in the headful focus-guard tier while default headless tests remain focus-safe). **Corrected 2026-12-07:** (1) `ctest --preset debug` and `--preset release` exclude `[headful]` (`CMakePresets.json`), so headful execution uses `reskit\cmake\bin\ctest.exe --preset headful-visible -L chart --no-tests=error` (Debug) and `$env:RESOLUTE_HEADFUL='visible'; .\reskit\cmake\bin\ctest.exe --test-dir build/release -L headful -L chart --no-tests=error` (Release) while `ctest --preset debug -L chart` and `--preset release -L chart` verify the default headless tier stays focus-safe. (2) The new test lives in `tests/ui_headful_test.cpp` with tag `[ui][chart][headful][place:primary]`, opens with `RESOLUTE_HEADFUL_GATE()`, places its host window on the primary monitor via `OnPrimary()`, calls `RESOLUTE_HEADFUL_CHECK_INPUT()`, and registers its fenced row in `tests/focus-audit.md`. **Corrected 2026-12-07 (plan review):** Folded all 4 plan-review findings: (P2) use a visible, enabled top-level host window at `OnPrimary()` with RAII `DestroyWindow` teardown on failure or skip, two distinctly named series (`Working Set` and `Commit Size`) with index 0 initially selected, and a UIA control-view walk to `secondChild` calling `secondChild->SetFocus()`; (P2) read the **chart root's** `IUIAutomationValuePattern::get_CurrentValue` before (`Working Set`) and after (`Commit Size`), assert `FocusedSeriesIndex() == 1`, and verify `IUIAutomation::GetFocusedElement` matches `secondChild` via `IUIAutomation::CompareElements`; (P3) add both the named test-side row and the library-side `chart.cpp` UIA child `SetFocus` (`Chart::FocusSeries` -> Win32 `SetFocus`) row to `tests/focus-audit.md`; (P2) assert directly that `docs/reviews/d01-t01-s5.json` names `D01 T01 §5` + `docs/reviews/01-design/D01-T01-s5.md` and that the two-band repair writer note appears exactly once in `docs/reviews/01-design/D01-T01-s5.md`, after the `80fcfb4` single-band completion review and before Reconciliation 1, and record the new case by name as executed and passed in both Debug and Release headful runs.

**Phase:** 2
**Needs:** windows-host, operator
**Surface:** no

**Build order:**

1. Add `Chart UIA child SetFocus selects target series and updates focus` (`[ui][chart][headful][place:primary]`) in `tests/ui_headful_test.cpp` with a visible enabled primary-monitor host (RAII teardown), reading the chart root's `IUIAutomationValuePattern::get_CurrentValue` before and after `secondChild->SetFocus()`, asserting `FocusedSeriesIndex() == 1` and `IUIAutomation::CompareElements(focused, secondChild) == TRUE`; register both test-side and library-side rows in `tests/focus-audit.md`; and verify `docs/reviews/01-design/D01-T01-s5.md` and `docs/reviews/d01-t01-s5.json`. Done when: Debug and Release headless `-L chart` and headful `-L chart` execute and pass the named case with zero focus-guard violations, and the `§5` review-record assertion passes.

- [x] Add `Chart UIA child SetFocus selects target series and updates focus` (`[ui][chart][headful][place:primary]`) in `tests/ui_headful_test.cpp` with visible enabled primary-monitor host and RAII teardown, checking chart-root `IUIAutomationValuePattern::get_CurrentValue` transition (`Working Set` -> `Commit Size`), `FocusedSeriesIndex() == 1`, `GetFocus() == chartHwnd`, `firstChild`/`secondChild` `CurrentHasKeyboardFocus` (`FALSE` -> `TRUE`, asserting both HRESULTs), unconditional `ChartUiaProvider::GetFocus()` identity via `Chart::QueryUiaFocusedElement` (matching name `Commit Size (MB)`, focus flag, and runtime ID `{UiaAppendRuntimeId, 2}` against `secondChild->GetRuntimeId`), and `IUIAutomation::CompareElements(GetFocusedElement, secondChild)` when `GetForegroundWindow() == host`, plus atomic-HWND UI-thread `SetFocus()` marshaling, disabled-host no-focus-event coverage (`tests/chart_test.cpp`), post-teardown `SetFocus()` refusal, `CHANGELOG.md` entry, both `tests/focus-audit.md` rows, and `docs/reviews/01-design/D01-T01-s5.md` + `docs/reviews/d01-t01-s5.json` check. Done when: Debug and Release headless `-L chart` (`9/9`) and headful `-L chart` (`1/1`, named case executed and passed) pass cleanly with zero focus-guard violations. Cheaper substitute: skipping real `IUIAutomationElement::SetFocus()` coverage in headful tier, reading the child's own value instead of the root's, or omitting the `tests/focus-audit.md` rows.
- [x] Commit: `test(ui): add headful UIA SetFocus coverage for Chart series children`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset debug -L chart --no-tests=error` (`9/9`), `reskit\cmake\bin\ctest.exe --preset release -L chart --no-tests=error` (`9/9`), `reskit\cmake\bin\ctest.exe --preset headful-visible -L chart --no-tests=error` (`1/1`, named case passed), and Release headful (`RESOLUTE_HEADFUL=visible`, `ctest --test-dir build/release -L headful -L chart --no-tests=error`, `1/1`, named case passed) all pass with zero focus-guard violations, and `python scripts/todo-graph.py validate` plus the `D01-T01-s5` receipt/note check pass.

## 13. Verify ToolWindow Capture Provenance Note

> **Started:** 2026-12-07T01:04:30Z

Filed from `D01 T01 §6` Reconciliation 1 (`docs/reviews/01-design/D01-T01-s6.md`): P3 record finding noting `docs/captures/toolwindow-README.md` should describe the live `rui::Chart` as rendering its own memory-usage series while `rui::ListView` binds to the 3-row process model (already clarified in `8bc33f7`; verify provenance accuracy across `docs/captures/toolwindow-README.md` and `tests/toolwindow_test.cpp`). **Corrected 2026-12-07 (plan review):** Folded both plan-review findings: (P2) require both Debug and Release `reskit\cmake\bin\ctest.exe --preset debug|release -L toolwindow --no-tests=error` to pass `7/7` with `RESOLUTE_UPDATE_GOLDENS` unset; (P3) replace the POSIX-style env-var regeneration command in `docs/captures/toolwindow-README.md` with runnable PowerShell syntax (`$env:RESOLUTE_UPDATE_GOLDENS = '1'` with `try/finally` cleanup) and note that the committed PNGs are the pre-trim baseline before `Trim Now`.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Verify `docs/captures/toolwindow-README.md` matches the live `ListView` and `Chart` wiring in `tests/toolwindow_test.cpp` (including runnable PowerShell regeneration syntax and pre-trim baseline clarity) and keep Debug and Release `ctest -L toolwindow --no-tests=error` green (`7/7` each). Done when: provenance description matches code and Debug/Release `-L toolwindow` pass `7/7` with `RESOLUTE_UPDATE_GOLDENS` unset.

- [x] Verify `docs/captures/toolwindow-README.md` accurately distinguishes the live `ListView` (bound to `sampleRows`), the live `Chart` (rendering its own Working Set and Commit Size series), the offscreen `renderContent` callback, the pre-trim baseline capture, and runnable PowerShell regeneration syntax, and confirm Debug and Release `ctest -L toolwindow --no-tests=error` pass `7/7` each with `RESOLUTE_UPDATE_GOLDENS` unset. Done when: provenance matches code with zero discrepancies and both presets pass `7/7`. Cheaper substitute: leaving stale provenance or non-PowerShell regeneration syntax unchecked.
- [x] Commit: `docs: verify ToolWindow capture provenance against live sample controls`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset debug -L toolwindow --no-tests=error` (`7/7`) and `reskit\cmake\bin\ctest.exe --preset release -L toolwindow --no-tests=error` (`7/7`) pass with `RESOLUTE_UPDATE_GOLDENS` unset, and `docs/captures/toolwindow-README.md` matches `tests/toolwindow_test.cpp`.

> **Verified:** 2026-12-07 | §13 | 558daa7356bcd9fbff86fa36eaeb0175a5a115e0
> **Review:** `docs/reviews/d01-t01-s13.json`

## 14. Zero-Write Audit Hook and Writable-Host Checkpoint

> **Started:** 2026-12-07T00:54:30Z

Filed from `D01 T01 §11` Completion Review (`docs/reviews/01-design/D01-T01-s11.md`): P3 record finding noting the writable-host full-module checkpoint was not recorded in the review record for `7755601`. Adds an in-suite `sys.addaudithook` zero-filesystem-write assertion covering `InMemoryGoldenGeometryCheckTests` and verifies the full writable-host `test_golden_geometry_check.py` suite. **Corrected 2026-12-07 (plan review):** Folded all 4 plan-review findings: (1) put `test_in_memory_suite_performs_zero_filesystem_writes` inside `InMemoryGoldenGeometryCheckTests` itself, dynamically discovering every other `test_*` method on the class (excluding itself) and propagating any failure or error from the guarded run; (2) specify the write-event predicate (`open` string modes containing `w`/`a`/`x`/`+` or integer flags matching `O_WRONLY`/`O_RDWR`/`O_CREAT`/`O_APPEND`/`O_EXCL`/`O_TRUNC`, plus `os.mkdir`, `os.makedirs`, `os.remove`, `os.unlink`, `os.rename`, `os.replace`, `os.rmdir`, `os.truncate`, `os.link`, `os.symlink`, `os.chmod`, `os.utime`, `shutil.*`, and `tempfile.*`), recording matching attempts before tested code can catch them while permitting ordinary read-only opens (including `tests/golden/sidebar-dark-96.png` and imports); (3) install one process-wide audit hook gated by a scoped active recorder cleared in `finally` (even on exception), and verify running `InMemoryGoldenGeometryCheckTests` before `GoldenGeometryCheckTests` in the same interpreter leaves disk tests unaffected; (4) require the class-only `-B` command in a read-only sandbox (showing the guard test name) and the full writable-host suite plus reverse-order run on the writable host.

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Add `test_in_memory_suite_performs_zero_filesystem_writes` inside `InMemoryGoldenGeometryCheckTests` in `scripts/tests/test_golden_geometry_check.py` with a scoped `sys.addaudithook` write-event recorder and predicate unit checks, and verify both read-only class-only and writable-host full-module + reverse-order runs. Done when: all commands pass with zero recorded write events during the in-memory suite.

- [x] Add `test_in_memory_suite_performs_zero_filesystem_writes` inside `InMemoryGoldenGeometryCheckTests` in `scripts/tests/test_golden_geometry_check.py` dynamically running every other test method on the class under a scoped `sys.addaudithook` write-event predicate (`open` write/create/update modes and flags, `os.mkdir`/`makedirs`/`remove`/`unlink`/`rename`/`replace`/`rmdir`/`truncate`/`link`/`symlink`/`chmod`/`utime`, `shutil.*`, `tempfile.*`), propagating guarded failures/errors, clearing the active recorder in `finally`, and testing predicate positive/negative cases without touching disk. Done when: `python -B -m unittest scripts.tests.test_golden_geometry_check.InMemoryGoldenGeometryCheckTests -v` passes in a read-only sandbox (with the guard test listed) and both full-module and `InMemory`-before-`GoldenGeometry` runs pass on a writable host. Cheaper substitute: relying on manual sandbox inspection, hardcoding method names, or leaving the audit hook active for subsequent disk tests.
- [x] Commit: `tests: enforce zero filesystem writes for in-memory golden geometry tests`

**Test checkpoint:** `python -B -m unittest scripts.tests.test_golden_geometry_check.InMemoryGoldenGeometryCheckTests -v` passes in a read-only sandbox (with `test_in_memory_suite_performs_zero_filesystem_writes` executed), and `python -m unittest scripts.tests.test_golden_geometry_check.InMemoryGoldenGeometryCheckTests scripts.tests.test_golden_geometry_check.GoldenGeometryCheckTests -v` plus `python -m unittest scripts/tests/test_golden_geometry_check.py -v` pass on a writable host.

> **Verified:** 2026-12-07 | §14 | 24ea33d7eb326b2285a2cce02e7f595e8e705963
> **Review:** `docs/reviews/d01-t01-s14.json`

## 15. Record Reviewer-Pin Design-Check Alignment

> **Started:** 2026-12-07T03:01:00Z

Filed from `D01 T01 §8` Reconciliation 1 (`docs/reviews/01-design/D01-T01-s8.md`, P3 #4): `§8` originally named an Opus 5.5 `--restricted` design check while `.conclave/reviewers.toml` pins cross-family reviewer `astra` (`--surface`) for `agy` writer. Verifies the substitution note recorded in `D01 T01 §8` (`6248b39`) and confirms no other active section in `todo/` hardcodes a superseded reviewer model without referencing `.conclave/reviewers.toml`. **Corrected 2026-12-07 (plan review):** Folded both findings: (P2) require a direct read of `D01 T01 §8` (`todo/01-design/TODO-01-theme-palette.md:253`) confirming that, for the `agy` writer, `.conclave/reviewers.toml` selected `astra` via `scripts/review-dispatch.py --surface` in place of the named Opus 5.5 check; (P3) run a case-insensitive regex audit (`opus|sonnet|haiku|astra|gpt|gemini|claude`) across `todo/**/*.md`, classify every hit by file/section status and whether it prescribes a reviewer model, and confirm zero unresolved stale reviewer-model requirements across all active sections (sections with no hardcoded reviewer name require no annotation).

**Phase:** 2
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Read `D01 T01 §8` (`todo/01-design/TODO-01-theme-palette.md:253`) directly to confirm the `.conclave/reviewers.toml` `astra` (`--surface`) substitution for `agy` writer, run the case-insensitive `opus|sonnet|haiku|astra|gpt|gemini|claude` audit over `todo/**/*.md` classifying every hit by status and whether it prescribes a reviewer, and run `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check`. Done when: `§8` contains the explicit substitution note, zero active sections carry an unresolved stale hardcoded reviewer-model requirement, and both graph commands pass.

- [x] Read `D01 T01 §8` (`todo/01-design/TODO-01-theme-palette.md:253`) directly confirming the `.conclave/reviewers.toml` `astra` (`scripts/review-dispatch.py --surface`) substitution for `agy` writer, run the case-insensitive `opus|sonnet|haiku|astra|gpt|gemini|claude` search across `todo/**/*.md` classifying all hits by section status and reviewer prescription (verifying zero unresolved stale requirements), and run `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check`. Done when: `§8` substitution is verified directly, zero active sections prescribe an unannotated stale reviewer model, and `validate` plus `plan --check` pass. Cheaper substitute: checking only `validate`/`plan --check` without reading `§8` or classifying hits.
- [x] Commit: `docs(todo): verify reviewer-pin design-check alignment`

**Test checkpoint:** Direct read of `todo/01-design/TODO-01-theme-palette.md` (`§8`) confirms the `.conclave/reviewers.toml` `astra` (`--surface`) substitution note, case-insensitive `opus|sonnet|haiku|astra|gpt|gemini|claude` search over `todo/**/*.md` classifies all hits with zero unresolved stale reviewer prescriptions in active sections, and `python scripts/todo-graph.py validate` plus `python scripts/todo-graph.py plan --check` pass.

> **Verified:** 2026-12-07 | §15 | e7348bb1745d67d7701cb1f80a39ce04f7441a6e
> **Review:** `docs/reviews/d01-t01-s15.json`

## Verification

- A driven window in both themes shows the section 3 palette, the contrast case lists every pair above its floor, and the render and house-style cases pass on the committed goldens and contract.
- `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check` pass.
