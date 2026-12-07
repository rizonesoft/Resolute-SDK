---
schema_version: 1
id: design-system
domain: 05-framework
status: active
title: "TODO-03 -- Design System Completion"
---

# TODO-03 -- Design System Completion

> **Goal:** Every rule in `DESIGN.md` is enforced and proven across `shared/resolute-ui/` and `framework/`: unbypassable tokens, 4px spacing grid and density/responsive layout, virtualized smooth scrolling, custom window chrome and shell integration, full accessibility floor, performance floor, text presentation and RTL, MenuBar and complete PopupMenu, and shared form controls.

> **Current state:** Measured 2026-12-07. `D01 T01` shipped the warm neutral palette, WCAG contrast tests, 48 rendered goldens, house-style contract, high-contrast system-colour override, `Chart`, `ToolWindow`, safety hardening, and control interaction/a11y fixes (`design-lint.py` strict mode enforces zero raw literals in `shared/`). This file migrates all nine open sections of `rizonesoft/Resolute` `todo/01-framework/TODO-02-design-system.md` (`docs/layer-plans.md`) so zero design-system obligations are dropped.

## Inputs

- `DESIGN.md` -- authoritative interface design contract for the Resolute suite.
- `docs/layer-plans.md` -- migration mapping from `rizonesoft/Resolute` `D01 T02 §1` to `§9`.
- `scripts/design-lint.py` and `.conclave/design-lint.json` -- existing strict token linter in this repository.
- -> XREF: D05 T01 §1 -- framework core consuming the design-system guarantees.
- -> XREF: D05 T02 §1 -- framework surfaces consuming `§8` (MenuBar/PopupMenu) and `§9` (form controls).

## Outcome

- Colour, font-size, and spacing literals outside the theme/token headers are refused automatically (`C17`).
- Every surface honours the 4px grid, three density modes, responsive sidebar/toolbar behavior, minimum size, and per-monitor geometry persistence.
- Content lists virtualize 10,000+ rows with smooth momentum scrolling, fading indicators, sticky headers, and reflowing grids.
- Custom Direct2D window chrome, DWM attributes, Windows 10 degradation, and taskbar progress work end to end.
- Full UIA tree traversal, stable automation IDs, live notifications, keyboard-only reachability, 2px focus ring, reduced motion, 24x24 hit targets, and UI zoom meet `C18`.
- Performance baselines, pooled resources, scoped repaints, GPU target verification, and unblocked UI thread are proven.
- Ellipsis truncation with truncation-only tooltips, monospace copyable machine values, RTL rendering, MenuBar/PopupMenu, and form controls ship in `shared/resolute-ui/`.

**Adjacency:** list=applicable @ D05 T03 §3; document=applicable @ D05 T03 §1; settings=applicable @ D05 T03 §2; reporting=not-applicable (design system renders reports owned by other layers); notifications=applicable @ D05 T03 §4; permissions=not-applicable (no privilege model in rendering layer); audit=not-applicable (git history audits style rules); exchange=not-applicable (no import/export); reverse=not-applicable (visual rules make no system changes)

**Adjacency rationale:** Document anchors on §1 (`DESIGN.md` enforcement), settings on §2 (density and remembered window geometry), list on §3 (virtualized scrolling), and notifications on §4 (taskbar progress and shell feedback).

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Tokens made unbypassable | -- | [ ] |
| 2 | §2 | Spacing grid, density, and responsive layout | §1 | [ ] |
| 3 | §3 | Content area: virtualization and scrolling | §2 | [ ] |
| 4 | §4 | Window chrome and shell integration | §1 | [ ] |
| 5 | §5 | The accessibility floor | §2 | [ ] |
| 6 | §6 | Performance floor | §3 | [ ] |
| 7 | §7 | Text presentation and machine values | §1 | [ ] |
| 8 | §8 | Menu bar and the complete popup menu | -- | [ ] |
| 9 | §9 | Form controls: button, checkbox, input, combo | -- | [ ] |

## 1. Tokens Made Unbypassable

Exposes the complete `DESIGN.md` token set (colour, type ramp, weights, spacing, radii) as named constants in `shared/resolute-ui/include/resolute/theme.h` and `typography.h`, enforces zero raw literals via `scripts/design-lint.py` (allowlisting only the theme definition), verifies contrast floors, and wires `C17`.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Expose any missing `DESIGN.md` spacing/radius/type constants in `shared/resolute-ui/include/resolute/` and verify `scripts/design-lint.py` rejects deliberate `RGB(` and hardcoded-size literals outside `theme.cpp`. Done when: negative literal tests fail by name and `C17` evaluates cleanly.

- [ ] Expose the full `DESIGN.md` token set (colour, type ramp, weights, spacing, radii) in `shared/resolute-ui/include/resolute/theme.h` and `typography.h` as the single source of truth. Done when: every token in `DESIGN.md` resolves as a named constant. Cheaper substitute: scattering magic numbers across controls.
- [ ] Verify `scripts/design-lint.py` refuses raw colour, font-size, and spacing literals outside `shared/resolute-ui/src/theme.cpp` (and consumer code), proving both a deliberate `RGB(` and a deliberate size literal fail by name, and verify contrast floors in `tests/contrast_test.cpp`. Done when: both negative diagnostics and `ctest -L contrast` pass.
- [ ] Extend `scripts/conformance-check.py` with `C17` evaluator (or record why none is needed). Done when: `C17` evaluates cleanly.
- [ ] Commit: `design: make the token set the only path to a colour or a size`

**Test checkpoint:** `python scripts/design-lint.py` passes (and rejects deliberate colour/size literals), `ctest --preset debug -L contrast` passes, and `C17` evaluates cleanly.

## 2. Spacing Grid, Density, and Responsive Layout

Enforces the 4px spacing grid, Compact/Normal/Spacious density modes, responsive sidebar collapse (<600px) and manual toggle, toolbar overflow menu, enforced minimum window size, and per-monitor window geometry persistence respecting Windows 11 snap zones.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** 4px grid, three density modes, responsive sidebar/toolbar, and minimum window bounds against `DESIGN.md` sections 5, 8, and 16.
**Job:** every tool adapts smoothly to narrow windows, high DPI, and multi-monitor setups while remembering window geometry. Consumer: `StandardWindow` (`D05 T02 §1`) and `ToolWindow`.
**Treatment:** shared layout tokens and density metrics in `shared/resolute-ui/`, enforced `WM_GETMINMAXINFO` floor, and per-monitor geometry save/restore. Cheaper substitute that fails the checkpoint: fixed pixel layout that clips controls at narrow widths.
**Chrome:** shared `ToolWindow`, `Sidebar`, and `Toolbar`.

**Build order:**

1. Apply 4px spacing tokens and Compact/Normal/Spacious density across shared controls, verify responsive sidebar collapse and toolbar overflow, enforce minimum window size, and persist per-monitor geometry. Done when: density captures, narrow/wide reflow, min-size clamp, and restart geometry tests pass.

- [ ] Apply the 4px grid and Compact/Normal/Spacious density modes across `shared/resolute-ui/` controls through shared layout constants. Done when: all three densities render and pass `design-lint.py` in `tests/design_system_test.cpp`. Cheaper substitute: per-control ad-hoc padding.
- [ ] Verify automatic sidebar collapse below 600 DIPs, manual toggle animation, toolbar overflow menu on narrow widths, enforced minimum window size (`WM_GETMINMAXINFO`), and per-monitor geometry persistence respecting Windows 11 snap zones. Done when: driven resize, min-size, and two-monitor restart tests pass.
- [ ] Commit: `design: spacing grid, density modes, and responsive layout`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` pass density, responsive collapse/overflow, min-size, and per-monitor geometry assertions plus `design-lint.py`.

## 3. Content Area: Virtualization and Scrolling

Completes virtualized rendering for 10,000+ rows in `ListView`/`ContentView`, smooth momentum scrolling (honoring reduced motion), fading scroll indicators, sticky group headers, and reflowing tile grid views.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** virtualized list/grid scrolling, fading indicators, and sticky headers against `DESIGN.md` sections 6, 7, and 10.
**Job:** large result sets scroll smoothly without frame drops or losing group context. Consumer: `ListView`, `ContentView`, and `ResultList`.
**Treatment:** visible-range virtualization, momentum curve respecting `AnimationManager::IsReducedMotion()`, interaction-faded scrollbars, pinned group headers, and width-responsive grid reflow. Cheaper substitute that fails the checkpoint: painting all rows or ignoring reduced motion.
**Chrome:** shared `ListView` and `ContentView`.

**Build order:**

1. Verify 10,000-row virtualization, smooth momentum scrolling (with reduced-motion check), fading scrollbars, sticky group headers, and reflowing grid layout at three widths in `shared/resolute-ui/`. Done when: driven scroll/reflow tests and captures pass.

- [ ] Verify 10,000-row virtualization in `ListView` (recording visible-row render cost) and implement smooth momentum scrolling respecting `AnimationManager::IsReducedMotion()` plus fading scroll indicators. Done when: driven 10,000-row scroll, reduced-motion, and indicator fade tests pass in `tests/design_system_test.cpp`. Cheaper substitute: iterating all rows on paint.
- [ ] Add sticky group headers for grouped content and reflowing tile grid layout across three widths. Done when: grouped sticky-header and three-width reflow captures pass in Debug and Release.
- [ ] Commit: `design: virtualized content area with smooth scrolling`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` pass 10,000-row virtualization, momentum/reduced-motion scroll, fading indicator, sticky header, and grid reflow tests.

## 4. Window Chrome and Shell Integration

Implements Direct2D custom caption bar (theme-matched min/max/close), drag/snap-assist/system-menu hit-testing, DWM rounded corners/backdrop/border with documented Windows 10 degradation, `ITaskbarList3` taskbar progress, and recorded keep-or-cut decisions for jump lists, thumbnail toolbars, and badge overlays.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** custom Direct2D caption, DWM attributes, and taskbar progress against `DESIGN.md` section 11.
**Job:** windows match native Windows 11 chrome while degrading cleanly on Windows 10 and reporting long-task progress on the taskbar. Consumer: `StandardWindow` (`D05 T02 §1`).
**Treatment:** Direct2D caption with proper `WM_NCHITTEST` (`HTCAPTION`, `HTMAXBUTTON` snap assist, system menu), `DwmSetWindowAttribute` guarded by OS capability, and `ITaskbarList3` progress cleared on completion. Cheaper substitute that fails the checkpoint: breaking snap assist or assuming Windows 11 DWM attributes always succeed.
**Chrome:** shared custom-chrome helper in `shared/resolute-ui/`.

**Build order:**

1. Implement Direct2D caption, `WM_NCHITTEST` drag/snap/system-menu handling, DWM attribute setup with Windows 10 fallback, and `ITaskbarList3` progress helper. Done when: light/dark chrome captures, hit-test assertions, taskbar progress tests, and shell-integration decisions are recorded.

- [ ] Implement Direct2D custom caption with theme-matched minimize/maximize/close buttons and `WM_NCHITTEST` drag, double-click maximize, snap assist, and system menu behavior. Done when: Light/Dark chrome renders and hit-test assertions pass in `tests/design_system_test.cpp`. Cheaper substitute: breaking Windows 11 snap assist.
- [ ] Apply rounded corners, backdrop material, and theme-matched border via `DwmSetWindowAttribute` with documented Windows 10 degradation, add `ITaskbarList3` taskbar progress (set and clear on completion), and record dated keep-or-cut decisions for jump lists, thumbnail toolbars, and badge overlays. Done when: fallback, taskbar progress, and decision records pass review.
- [ ] Commit: `design: custom window chrome and shell integration`

**Test checkpoint:** Debug and Release `ctest -L ui` pass chrome hit-test, DWM fallback, and taskbar progress assertions plus `design-lint.py`.

## 5. The Accessibility Floor

Completes UI Automation providers (`WM_GETOBJECT`, `IRawElementProviderSimple`/fragment) with stable creation-time automation IDs across every shared control, UIA live notification events, mouse-free keyboard navigation with logical tab order, 2px accent focus ring (1px offset), full reduced-motion compliance, 24x24px (48x48px touch) hit-target floor, independent UI zoom shortcuts, and `C18` conformance evaluator.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** UIA tree, focus rings, hit targets, reduced motion, and UI zoom against `DESIGN.md` section 9.
**Job:** keyboard-only, screen-reader, low-vision, and reduced-motion users operate every Resolute surface without barriers. Consumer: every control in `shared/resolute-ui/`.
**Treatment:** real `IUIAutomation` tree traversal assertions, creation-time stable `AutomationId`s, UIA notification events, 2px/1px focus rings, zero-motion reduced-motion mode, measured hit-target floor, and zoom in/out/reset shortcuts. Cheaper substitute that fails the checkpoint: deriving automation IDs from index or skipping UIA tree-walk verification.
**Chrome:** every interactive control in `shared/resolute-ui/`.

**Build order:**

1. Complete UIA providers, stable automation IDs, notification events, keyboard tab-order, focus ring, hit-target audit, reduced-motion sweep, and UI zoom shortcuts across `shared/resolute-ui/`. Done when: UIA tree walk, keyboard-only E2E, hit-target measurements, zoom tests, and `C18` pass.

- [ ] Complete UIA providers (`WM_GETOBJECT`) with creation-time stable `AutomationId`s across every interactive control in `shared/resolute-ui/`, prove tree traversal via `IUIAutomation`, and raise UIA notification events on status/repair completion. Done when: tree-walk descendant count, stable IDs, and notification event assertions pass in `tests/design_system_test.cpp`. Cheaper substitute: position-derived IDs.
- [ ] Verify mouse-free keyboard reachability and logical tab order, 2px accent focus ring with 1px offset on every focusable control in both themes, zero motion when `SPI_GETCLIENTAREAANIMATION` is off, 24x24px (48x48px touch) hit-target floor, and UI zoom shortcuts (in/out/reset). Done when: all accessibility measurements pass and `scripts/conformance-check.py` `C18` evaluates cleanly.
- [ ] Commit: `design: meet the accessibility floor`

**Test checkpoint:** Debug and Release `ctest -L ui` pass UIA tree-walk, notification, focus-ring, reduced-motion, hit-target, and zoom assertions plus `C18`.

## 6. Performance Floor

Records baseline startup time, large-list frame cost, and working set; completes brush/text-format pooling across remaining controls, dirty-region scoped repaints, static bitmap caching, GPU render-target verification with software fallback logging, unblocked UI thread during long operations, and pixel-regression verification against committed goldens.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** no

**Build order:**

1. Record startup, large-list frame cost, and working-set baselines, complete resource pooling, scoped invalidation, static caching, GPU target verification, and async responsiveness proof, and re-verify all committed goldens. Done when: before/after numbers are recorded and all render goldens pass unchanged.

- [ ] Measure and record named-machine baselines (startup time, large-list frame cost, working set), then record per-change before/after measurements for brush/text-format pooling (allocation count per frame), static bitmap caching (large-list frame cost), and dirty-region scoped repaints (explicitly measuring single-row hover invalidation to prove hovering one row repaints only that row's dirty region rather than the entire list). Done when: named-machine baselines, pooling counts, static-cache frame cost, and single-row hover invalidation measurements are recorded and verified in `tests/design_system_test.cpp`. Cheaper substitute: improving aggregate frame cost via pooling while single-row hover still invalidates the whole control.
- [ ] Verify GPU-backed render target creation at runtime (documenting software fallback), prove a long fixture operation leaves the UI thread responsive, and prove zero unintended pixel regressions against committed `tests/golden/*.png`. Done when: GPU check, responsiveness test, and Debug/Release `ctest -L render` pass.
- [ ] Commit: `design: meet the performance floor`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` (golden overrides unset) pass with named-machine baselines, per-change pooling/caching measurements, and measured single-row hover invalidation recorded.

## 7. Text Presentation and Machine Values

Implements ellipsis truncation across controls with tooltips shown only when text actually overflows, monospace rendering for machine values (paths, registry keys, numbers, hex codes) with selection and clipboard copy, and right-to-left (RTL) text rendering verified against Arabic/Persian/Hebrew pack fixtures (`D01 T03 §3`).

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** truncation tooltips, monospace machine values, copyability, and RTL text against `DESIGN.md` section 4 and `docs/framework/language-page.md` (`D01 T03 §3`).
**Job:** users read long paths and machine codes clearly, copy them reliably, and use RTL languages without reversed layout. Consumer: `ListView`, `StatusBar`, `ResultList`, and localized surfaces.
**Treatment:** DirectWrite trimming with overflow detection gating full-text tooltips, `Typography::MonoFormat` for machine values with selection/copy, and DirectWrite `DWRITE_READING_DIRECTION_RIGHT_TO_LEFT` + window layout mirroring for RTL packs. Cheaper substitute that fails the checkpoint: showing tooltips on untruncated text or rendering RTL strings LTR.
**Chrome:** shared `ListView`, `StatusBar`, and `Typography`.

**Build order:**

1. Add truncation-only tooltip gating, monospace selectable/copyable machine values in `ListView`/`StatusBar`, and RTL text rendering in `shared/resolute-ui/`. Done when: truncated vs untruncated tooltip, clipboard copy, and RTL fixture captures pass.

- [ ] Implement ellipsis truncation across shared controls with full-text tooltips shown only when text actually overflows, and render machine values (registry/file paths, numbers, hex) in `Typography::MonoFormat` with keyboard/mouse selection and clipboard copy in `ListView` and `StatusBar`. Done when: truncated-vs-untruncated tooltip and clipboard-copy tests pass in `tests/design_system_test.cpp`. Cheaper substitute: showing tooltips unconditionally.
- [ ] Implement RTL text rendering (`DWRITE_READING_DIRECTION_RIGHT_TO_LEFT` / mirrored layout) verified with Arabic/Hebrew/Persian fixture strings (`D01 T03 §3`). Done when: RTL render test and capture pass in Debug and Release.
- [ ] Commit: `design: text truncation, monospace values, copyable text, and RTL`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` pass truncation-tooltip, monospace-copy, and RTL assertions plus `design-lint.py`.

## 8. Menu Bar and the Complete Popup Menu

Extends `PopupMenu` (separators, disabled items with reason tooltips, right-aligned accelerators, submenus) and adds `MenuBar` (`shared/resolute-ui/include/resolute/controls/menubar.h`, `src/controls/menubar.cpp`) with full keyboard navigation (Alt/F10, Left/Right neighbour switching, mnemonic access keys), UIA `MenuBar`/`MenuItem` roles, and keyboard-focus disabled-item reason tooltips.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** `MenuBar` and extended `PopupMenu` against `DESIGN.md` sections 3, 4, 8, and 9 and `docs/framework/standard-window.md` (`D01 T03 §1`).
**Job:** every tool shares one accessible, keyboard-complete menu bar and popup menu that explains disabled actions. Consumer: `StandardWindow` (`D05 T02 §1`).
**Treatment:** token-painted `MenuBar` and `PopupMenu` supporting separators, accelerators, keyboard focus on disabled items showing their reason tooltip without activating, and UIA `MenuBar`/`MenuItem` roles. Cheaper substitute that fails the checkpoint: Win32 native `HMENU` bar bypassing the dark/light theme or skipping disabled items on keyboard navigation.
**Chrome:** new `MenuBar` and extended `PopupMenu` in `shared/resolute-ui/`.

**Build order:**

1. Extend `PopupMenu` and implement `MenuBar` with full keyboard navigation, disabled-item reason tooltips, and UIA roles in `shared/resolute-ui/`. Done when: 100/150% DPI Light/Dark captures, keyboard navigation, disabled-reason tooltip, and UIA role tests pass.

- [ ] Extend `rui::PopupMenu` with separators, disabled items carrying reason tooltips, and right-aligned accelerator text, and add `rui::MenuBar` (`shared/resolute-ui/include/resolute/controls/menubar.h`, `src/controls/menubar.cpp`). Done when: 100% and 150% DPI Light/Dark captures render cleanly in `tests/design_system_test.cpp`. Cheaper substitute: standard unthemed Win32 menu bar.
- [ ] Implement full keyboard navigation with driven per-key focused-item read-back: Alt/F10 focus, Up/Down, Home/End, Right to open a submenu, Left to return to the parent menu, Left/Right switching between top-level menu titles while open, arrow focus onto disabled items displaying their reason tooltip without invoking, Escape dismissing one submenu level at a time, and Enter/mnemonic activation; expose UIA `MenuBar`/`MenuItem` providers with name, access key, accelerator, and enabled state. Done when: the full driven key sequence with focused-item read-back and UIA assertions pass plus `design-lint.py` and `tidy-ratchet.py`.
- [ ] Commit: `ui: menu bar and the complete popup menu`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` pass `MenuBar`/`PopupMenu` per-key focused-item read-back covering the full driven sequence (Alt/F10, Up/Down, Home/End, Right submenu open, Left return to parent menu, Left/Right switching between open top-level menu titles, Escape one level at a time, disabled-reason tooltip without invoking, and Enter/mnemonic activation of the intended command), UIA role, and 100/150% DPI capture tests plus `design-lint.py` and `tidy-ratchet.py`.

## 9. Form Controls: Button, Checkbox, Input, and Combo

Adds shared Direct2D form controls to `shared/resolute-ui/`: `Button` (default/hover/pressed/focused/disabled, default-button and destructive variants), `Checkbox` (checked/unchecked/disabled, full label hit target, access key), `TextInput` / numeric input (caret, selection, clipboard, unit suffix, range validation), `ComboBox` (closed/open, keyboard selection, type-ahead, disabled), and `GroupHeading` / dialog page list, all meeting the 24x24px hit-target floor, focus ring, UIA roles, and three densities.

**Phase:** 3
**Needs:** windows-host, display-session
**Surface:** yes
**Fidelity:** `Button`, `Checkbox`, `TextInput`, `ComboBox`, and `GroupHeading` against `DESIGN.md` sections 3, 4, 5, 8, and 9.
**Job:** Preferences, About, and tool dialogs share one accessible, theme-consistent form control set instead of mixing raw Win32 controls. Consumer: `PreferencesDialog` (`D05 T02 §2`), `AboutDialog` (`D05 T02 §3`), and `MessageDialog` (`D05 T02 §4`).
**Treatment:** token-driven Direct2D controls with full keyboard/clipboard/type-ahead support, 24x24px hit-target floor at all densities, visible 2px focus ring, and UIA roles/names. Cheaper substitute that fails the checkpoint: embedding raw unthemed Win32 `BUTTON`/`EDIT`/`COMBOBOX` controls.
**Chrome:** new controls under `shared/resolute-ui/include/resolute/controls/` (`button.h`, `checkbox.h`, `textinput.h`, `combobox.h`).

**Build order:**

1. Implement `Button`, `Checkbox`, `TextInput` (with numeric/range variant), `ComboBox`, and `GroupHeading` in `shared/resolute-ui/`. Done when: every state, keyboard/clipboard/type-ahead interaction, 24x24 hit target, focus ring, UIA role, and three-density render pass in Debug and Release.

- [ ] Implement `rui::Button` (all states + default/destructive variants) and `rui::Checkbox` (checked/unchecked/disabled, full label hit target, access key) in `shared/resolute-ui/`. Done when: all states, keyboard activation, hit targets, and UIA roles pass in `tests/form_controls_test.cpp`. Cheaper substitute: raw Win32 `BUTTON` controls.
- [ ] Implement `rui::TextInput` (caret, selection, clipboard, numeric mode with unit suffix and out-of-range/empty handling), `rui::ComboBox` (closed/open, keyboard selection, type-ahead, disabled), and `GroupHeading` / page list helper reusing `Sidebar` rows. Done when: driven input/validation/type-ahead/UIA tests, 24x24 hit-target checks across all three densities, `design-lint.py`, and `tidy-ratchet.py` pass.
- [ ] Commit: `ui: form controls (button, checkbox, input, combo, group heading)`

**Test checkpoint:** Debug and Release `ctest -L ui` and `-L render` pass all form-control state, keyboard, validation, hit-target, focus-ring, UIA, and density tests plus `design-lint.py` and `tidy-ratchet.py`.

## Verification

- All nine design-system sections build and pass Debug/Release `-L ui`, `-L render`, `-L contrast`, `python scripts/design-lint.py`, `python scripts/tidy-ratchet.py`, and `python scripts/todo-graph.py validate` plus `plan --check`.
