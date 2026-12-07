---
schema_version: 1
id: framework-surfaces
domain: 05-framework
status: active
title: "TODO-02 -- Framework Surfaces"
---

# TODO-02 -- Framework Surfaces

> **Goal:** Every shared framework user surface (standard tool window with menus/message layer/log surface, Preferences host with General/Performance/Language/tool pages, descriptor-backed About dialog, and extended repair-tool UI controls) is built once in `framework/` and `shared/resolute-ui/` against `DESIGN.md` and the verified `rizonesoft/Resolute` `docs/framework/*.md` specifications, with every control owned and tested.

> **Current state:** Measured 2026-12-07. `shared/resolute-ui/` provides `Theme`, `Typography`, `AnimationManager`, `Sidebar`, `Toolbar`, `ListView`, `StatusBar`, `ContentView`, `PopupMenu`, `Chart`, and `ToolWindow`. None of the framework-level surfaces (`StandardWindow`, `Preferences`, `AboutDialog`, `ResultList`, `ProgressSurface`, `MessageDialog`) exist yet in `framework/` or `shared/resolute-ui/`. This file migrates the surface obligations of `rizonesoft/Resolute` `D01 T01 §7` and `§8` (`docs/layer-plans.md`).

## Inputs

- `DESIGN.md` -- shared interface design contract for all Resolute surfaces.
- `docs/layer-plans.md` -- exact mapping from `rizonesoft/Resolute` `D01 T01 §7`/`§8` and `D01 T03 §1` to `§7`.
- `rizonesoft/Resolute` `docs/framework/standard-window.md` (25-row matrix), `preferences.md` (37-row matrix), `language-page.md`, `tool-pages.md`, `log-surface.md`, `update-notices.md`, `string-audit.md` -- verified surface specifications.
- -> XREF: D05 T01 §1 -- framework core lifecycle, settings, logging, localization, and update layers consumed here.
- -> XREF: D05 T03 §8 -- MenuBar, complete PopupMenu, and form controls (`D05 T03 §9`) consumed by `§1`, `§2`, and `§3`.

## Outcome

- Every tool opens one standard window with localized File/Help menus, theme persistence across restart, per-tool log surface, message layer, user-level `https` link launch, and zero Donate surfaces.
- One Preferences host covers General, Performance, Language, and plugin tool pages without forking.
- One descriptor-backed About dialog renders from `ToolDescriptor` (distinct from registry-backed About rows owned by `rizonesoft/Resolute` `D06 T01 §17`).
- Shared repair-tool controls (ResultList, ProgressSurface, MessageDialog/ConfirmationDialog) render at 100/125/150/200% DPI in Light and Dark.

**Adjacency:** list=applicable @ D05 T02 §1; document=applicable @ D05 T02 §1; settings=applicable @ D05 T02 §2; reporting=applicable @ D05 T02 §1; notifications=applicable @ D05 T02 §1; permissions=not-applicable (elevation gating lives in D05 T01 §6); audit=applicable @ D05 T02 §1; exchange=applicable @ D05 T02 §2; reverse=not-applicable (repair undo belongs to domain 06)

**Adjacency rationale:** StandardWindow (§1) owns the log list/audit surface, document/menu actions, and message-layer notifications; Preferences (§2) owns user settings and language-pack exchange UI.

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Standard window, menus, log, and message layer | D05 T01 §3, D05 T01 §4, D05 T03 §8, D05 T03 §9 | [ ] |
| 2 | §2 | Preferences host and tool pages | §1, D05 T01 §2, D05 T01 §4 | [ ] |
| 3 | §3 | Descriptor-backed About dialog | §1 | [ ] |
| 4 | §4 | Extend UI library for repair tools | D05 T03 §8, D05 T03 §9 | [ ] |

## 1. Standard Window, Menus, Log, and Message Layer

Builds `rui::fw::StandardWindow` (`framework/include/resolute/framework/ui/standard_window.h`, `framework/src/ui/standard_window.cpp`), binding UI text to `D05 T01 §4` localization, theme mode persistence to `D05 T01 §2` (Light/Dark/System surviving restart), File/Help menu destinations (reserving F1 for `Resolute D06 T01 §18`), per-tool log surface (`D01 T03 §4`), single message layer (`D01 T03 §1`), user-level link launch (`D01 T03 §5`), and zero Donate surfaces (`D01 T03 §7`).

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** standard window chrome, File/Help menus, heading block, log surface, and message layer against `DESIGN.md` sections 3, 8, 10, 11, and 16 and `docs/framework/standard-window.md` + `log-surface.md`.
**Job:** learning one Resolute tool teaches the user all of them, with consistent menus, theme persistence, log view, and safe links. Consumer: every Resolute tool.
**Treatment:** framework owns caption, menus, status bar, log surface, and message layer; tools provide only content area; every external link launches at user privilege level; zero Donate strip or menu items exist. Cheaper substitute that fails the checkpoint: letting tools append custom menu items or call `MessageBoxW` / elevated `ShellExecuteW`.
**Chrome:** shared `ToolWindow`, `MenuBar`/`PopupMenu` (`D05 T03 §8`), `StatusBar`, `ListView`, and `MessageDialog` (`§4`).

**Build order:**

1. Implement `StandardWindow` binding localization (`D05 T01 §4`), theme persistence (`D05 T01 §2`), File/Help menu targets, user-level link launcher, and no-Donate rule. Done when: theme restart read-back, menu target routing, user-level link launch, and zero-Donate checks pass.
2. Build the per-tool log surface (`docs/framework/log-surface.md`, `D01 T03 §4`), prove all 25 rows of `docs/framework/standard-window.md` (`D01 T03 §1`) and `log-surface.md`, compare captures against house-style contract, and wire `C11`/`C12`/`C13` conformance evaluators. Done when: all matrix rows, house-style comparisons, and `design-lint.py` pass.

- [ ] Build `rui::fw::StandardWindow` in `framework/src/ui/standard_window.cpp` binding every control string to `D05 T01 §4` localization and persisting Light/Dark/System theme mode through `D05 T01 §2` across restart. Done when: localized text and theme restart read-back pass in `tests/framework_surfaces_test.cpp`. Cheaper substitute: hardcoded English labels or in-memory-only theme toggles.
- [ ] Wire every File and Help menu item to its real destination per `docs/framework/standard-window.md` (`D01 T03 §1`) while reserving F1 for `Resolute D06 T01 §18`, open every link at the user's own privilege level (`D01 T03 §5`), and include zero Donate strip or menu items (`D01 T03 §7`). Done when: menu routing, user-level link launch, and zero-Donate assertions pass.
- [ ] Build the per-tool log surface consuming `D05 T01 §3`'s structured feed (including empty and write-failure states), wire Clear log and Preferences logging changes through `Application::ScheduleClearLog` / `Application::ScheduleLogReconfigure` with a delayed-flush UI responsiveness proof (hold flush, verify window processes input, release flush, verify displayed result against disk), and prove every row of `docs/framework/log-surface.md` (`D01 T03 §4`) and all 25 rows of `docs/framework/standard-window.md` (`D01 T03 §1`). Done when: every matrix row and delayed-flush UI check pass in `tests/framework_surfaces_test.cpp`.
- [ ] Compare rendered standard-window captures against `docs/captures/house-style/contract.md`, account for every control on the surface, and extend `scripts/conformance-check.py` with `C11`, `C12`, and `C13` evaluators. Done when: capture comparison, control account, `design-lint.py`, and `C11`/`C12`/`C13` checks pass.
- [ ] Commit: `framework: standard window, menus, log surface, and message layer`

**Test checkpoint:** Debug and Release `ctest -L framework` and `-L render` pass all 25 `standard-window.md` rows, `log-surface.md` rows, theme restart read-back, user-level link launch, and `python scripts/design-lint.py`.

## 2. Preferences Host and Tool Pages

Builds `rui::fw::PreferencesDialog` (`framework/include/resolute/framework/ui/preferences.h`, `framework/src/ui/preferences.cpp`) covering General, Performance, Language, and extensible tool-contributed pages without forking, proving all 37 rows of `docs/framework/preferences.md` (`D01 T03 §2`), `language-page.md`, and `tool-pages.md` (`D01 T03 §3`), and activating the Preferences step in `scripts/smoke-run.py`.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** Preferences shell, page list, General/Performance/Language pages, and tool-page host against `DESIGN.md` and `docs/framework/preferences.md`, `language-page.md`, `tool-pages.md`.
**Job:** users configure language, logging, update frequency, process priority, and tool-specific options in one consistent dialog with atomic Save/reconcile behavior. Consumer: every Resolute tool and `scripts/smoke-run.py`.
**Treatment:** multi-page dialog reusing shared sidebar page list and form controls (`D05 T03 §9`), three-step Save with one reconcile rule, tool-page registration interface without host forks, and zero dead keys (`Tab_Cache` omitted). Cheaper substitute that fails the checkpoint: per-tool forked Preferences dialogs or saving without reconciling failed writes.
**Chrome:** shared `Sidebar` page list and `D05 T03 §9` form controls (button, checkbox, input, combo, group heading).

**Build order:**

1. Implement `PreferencesDialog` shell, Save/reconcile pipeline, General, Performance, and Language pages, and tool-page registration API in `framework/src/ui/preferences.cpp`. Done when: every control persists through `D05 T01 §2` and a fixture tool contributes a page without modifying host code.
2. Prove all 37 rows of `docs/framework/preferences.md` (`D01 T03 §2`), `language-page.md`, and `tool-pages.md` (`D01 T03 §3`), compare captures against house-style contract, and activate Preferences in `scripts/smoke-run.py`. Done when: all matrix rows, smoke check, and `design-lint.py` pass.

- [ ] Build `rui::fw::PreferencesDialog` in `framework/src/ui/preferences.cpp` covering General (language, logging), Performance (process priority, memory trim), Updates (frequency), and Language pages, persisting every control through `D05 T01 §2` with Save's three-step reconcile rule (`docs/framework/preferences.md`). Done when: all 37 rows of `preferences.md` pass in `tests/framework_surfaces_test.cpp`. Cheaper substitute: writing individual keys immediately without rollback/reconcile on failure.
- [ ] Implement the tool-page registration interface so a tool adds its own Preferences page without forking `PreferencesDialog`, and prove every row of `docs/framework/language-page.md` and `docs/framework/tool-pages.md` (`D01 T03 §3`). Done when: fixture tool-page and Language-page matrix tests pass in Debug and Release.
- [ ] Account for every control on the Preferences surface, compare rendered captures against `docs/captures/house-style/contract.md`, and activate the Preferences smoke step in `scripts/smoke-run.py`. Done when: capture comparison, smoke check, and `design-lint.py` pass.
- [ ] Commit: `framework: preferences host with General, Performance, Language, and tool pages`

**Test checkpoint:** Debug and Release `ctest -L framework` pass all 37 `preferences.md` rows, `language-page.md` rows, and `tool-pages.md` rows, plus `python scripts/design-lint.py`.

## 3. Descriptor-Backed About Dialog

Builds `rui::fw::AboutDialog` (`framework/include/resolute/framework/ui/about_dialog.h`, `framework/src/ui/about_dialog.cpp`) driven solely from `ToolDescriptor` (`D05 T01 §1`) on shared UI library controls, with user-level link opening (`D01 T03 §5`) and zero Donate tips (`D01 T03 §7`), preserving the boundary with registry-backed About rows owned by `rizonesoft/Resolute` `D06 T01 §17`.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** descriptor-backed About dialog against `DESIGN.md` and `docs/framework/string-audit.md` (`D01 T03 §7`).
**Job:** users inspect tool name, version, licence, and support link in one consistent dialog with zero per-tool copy. Consumer: every Resolute tool.
**Treatment:** renders directly from `ToolDescriptor` via `D05 T01 §4` localization, opens links at user privilege level, omits all Donate tips, and leaves registry-backed suite rows to `Resolute D06 T01 §17`. Cheaper substitute that fails the checkpoint: duplicating About layout per tool or hardcoding registry lookups in the SDK.
**Chrome:** shared UI library typography, Lucide/app icon slot, and `D05 T03 §9` button controls.

**Build order:**

1. Implement `rui::fw::AboutDialog` in `framework/src/ui/about_dialog.cpp` from `ToolDescriptor`, verify user-level link launch and zero Donate tips, and compare rendered captures against `docs/captures/house-style/contract.md`. Done when: About dialog tests, capture check, and `design-lint.py` pass.

- [ ] Implement `rui::fw::AboutDialog` in `framework/src/ui/about_dialog.cpp` populated from `ToolDescriptor` (`D05 T01 §1`) and `D05 T01 §4` localization, with zero per-tool dialog copy and clear separation from registry-backed rows owned by `Resolute D06 T01 §17`. Done when: two distinct fixture descriptors render distinct About dialogs in `tests/framework_surfaces_test.cpp`. Cheaper substitute: hardcoded single-app About strings.
- [ ] Verify About links open at the user's privilege level (`D01 T03 §5`), zero Donate tips appear (`D01 T03 §7`), every control is accounted for, and rendered captures match `docs/captures/house-style/contract.md`. Done when: link, zero-Donate, capture, and `design-lint.py` checks pass.
- [ ] Commit: `framework: descriptor-backed About dialog`

**Test checkpoint:** Debug and Release `ctest -L framework` and `-L render` pass About dialog rendering, descriptor switching, user-level link, and zero-Donate checks plus `python scripts/design-lint.py`.

## 4. Extend UI Library for Repair Tools

Adds the shared repair-tool controls to `shared/resolute-ui/`: `ResultList` (per-item outcome, reason, reconciling counts), `ProgressSurface` (determinate and indeterminate, responsive under long work), and `MessageDialog` / destructive `ConfirmationDialog` (naming what will be changed), verified at 100/125/150/200% DPI in Light and Dark with required Lucide icons.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** `ResultList`, `ProgressSurface`, and `MessageDialog` / `ConfirmationDialog` against `DESIGN.md` sections 3, 6, 8, 10, and 11.
**Job:** repair tools present outcomes, progress, and destructive confirmations with one consistent visual and keyboard contract. Consumer: repair contract (`D06`) and framework notices (`D05 T01 §5`, `§6`, `§7`).
**Treatment:** token-driven Direct2D controls respecting reduced motion, focus ring, and UIA roles, with Lucide glyphs embedded in `shared/lucide/` (keeping app icons out). Cheaper substitute that fails the checkpoint: falling back to Win32 `MessageBoxW` or skipping 125/200% DPI verification.
**Chrome:** new shared controls under `shared/resolute-ui/include/resolute/controls/` (`resultlist.h`, `progress.h`, `messagedialog.h`).

**Build order:**

1. Implement `ResultList`, `ProgressSurface`, and `MessageDialog` / `ConfirmationDialog` in `shared/resolute-ui/` and add any required Lucide glyphs to `shared/lucide/`. Done when: all three controls build and pass driven unit tests in Debug and Release.
2. Verify all three controls at 100, 125, 150, and 200% DPI in Light and Dark, honoring animation/focus/reduced-motion contracts. Done when: multi-DPI captures, `design-lint.py`, and `tidy-ratchet.py` pass.

- [ ] Add `rui::ResultList` (`shared/resolute-ui/include/resolute/controls/resultlist.h`, `src/controls/resultlist.cpp`) displaying one row per item with outcome, reason, and reconciling summary counts. Done when: mixed-outcome fixture renders and reconciles counts in `tests/tool_controls_test.cpp`. Cheaper substitute: plain text list without structured outcome counts.
- [ ] Add `rui::ProgressSurface` (`shared/resolute-ui/include/resolute/controls/progress.h`, `src/controls/progress.cpp`) supporting determinate and indeterminate progress (reduced-motion safe) without blocking the UI thread. Done when: both modes render and a long fixture keeps the window responsive.
- [ ] Add `rui::MessageDialog` and destructive `ConfirmationDialog` (`shared/resolute-ui/include/resolute/controls/messagedialog.h`, `src/controls/messagedialog.cpp`) naming what will be changed before destructive actions, and extend `shared/lucide/` with any needed UI glyphs (no application icons). Done when: dialog keyboard/focus/UIA tests and `ctest -L icons` pass.
- [ ] Verify all three controls at 100, 125, 150, and 200% DPI in Light and Dark with focus rings and reduced-motion compliance, plus `design-lint.py` and `tidy-ratchet.py`. Done when: multi-DPI render tests and static gates pass.
- [ ] Commit: `ui: extend resolute-ui with ResultList, ProgressSurface, and MessageDialog`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` pass all `ResultList`, `ProgressSurface`, and `MessageDialog` tests across 100/125/150/200% DPI in Light and Dark, plus `design-lint.py` and `tidy-ratchet.py`.

## Verification

- All four framework surface sections build in Debug and Release, pass `-L framework`, `-L ui`, `-L render`, `python scripts/design-lint.py`, and `python scripts/tidy-ratchet.py`, and `python scripts/todo-graph.py validate` plus `plan --check` pass.
