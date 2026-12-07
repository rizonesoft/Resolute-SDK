# Shared Layer Plans

This document records the migration of the two shared layers (framework and repair contract) from `rizonesoft/Resolute` into `rizonesoft/Resolute-SDK`, and where the frozen AutoIt framework reference lives.

## 1. Framework Plan Inventory (`rizonesoft/Resolute` Domain 01 -> `todo/05-framework/`)

Source repository: `rizonesoft/Resolute` (`D:\GitHub\Resolute`), checked at `b5a1fb77` (identical 30-section domain structure to `840bac79`; `e5015980` added `Surface:` metadata and `c4213af2` removed BiosCodes). Domain numbers `03` and `04` in `Resolute-SDK` are already owned by `todo/03-installer/` (`D03`) and `todo/04-release/` (`D04`), so the framework domain lives at `todo/05-framework/` (`D05`) across three files: `TODO-01-framework-core.md` (10 sections), `TODO-02-framework-surfaces.md` (4 `Surface: yes` sections), and `TODO-03-design-system.md` (9 sections), totaling 23 open sections in `D05`.

Resolute `python scripts/todo-graph.py query stats` before moving Domain 01 (`b5a1fb77`): `domains: 11`, `todo files: 30`, `sections: 262`, `done [x]: 97`, `in progress [/]: 0`, `open [ ]: 74`, `moved: 91`. After marking all 21 open Domain 01 sections `Moved:` in Resolute commit `7f9cedef` (`30 todos, 262 sections -- 0 fatal`, `implementation plan is current -- 97/150 sections complete (65%)`): `done [x]: 97`, `open [ ]: 53`, `moved: 112` (+21). Within `todo/01-framework/`: **30 sections total** (7 verified in `TODO-03-framework-surfaces.md`, 2 prior moves in `TODO-01-framework-core.md` `§12` and `§13`, and 21 newly moved to `Resolute-SDK` `todo/05-framework/` commit `3f19613`: 12 in `TODO-01-framework-core.md` and 9 in `TODO-02-design-system.md`).

### Source-to-SDK Section Mapping (30 of 30 Sections)

| Resolute Ref | Title | State | SDK Owner / Disposition |
| --- | --- | --- | --- |
| `D01 T01 §1` | Application Shell and Lifecycle | Moved | `D05 T01 §1` (`TODO-01-framework-core.md`) |
| `D01 T01 §2` | Settings: One Writer, One Path | Moved | `D05 T01 §2` (`TODO-01-framework-core.md`) |
| `D01 T01 §3` | Logging and the Log Surface | Moved | `D05 T01 §3` (`TODO-01-framework-core.md`) |
| `D01 T01 §4` | Localization and the Pack Loader | Moved | `D05 T01 §4` (`TODO-01-framework-core.md`) |
| `D01 T01 §5` | Update Check and Consolidation Announcement | Moved | `D05 T01 §5` (`TODO-01-framework-core.md`) |
| `D01 T01 §6` | Elevation and Its Refusal Path | Moved | `D05 T01 §6` (`TODO-01-framework-core.md`) |
| `D01 T01 §7` | Adopt the UI Library and Its Surfaces | Moved (split) | `D05 T02 §1`, `D05 T02 §2`, `D05 T02 §3` (`TODO-02-framework-surfaces.md`) |
| `D01 T01 §8` | Extend the UI Library for the Tools | Moved | `D05 T02 §4` (`TODO-02-framework-surfaces.md`) |
| `D01 T01 §9` | Standalone Proof in an Empty Folder | Moved | `D05 T01 §10` (`TODO-01-framework-core.md`) |
| `D01 T01 §10` | Crash Handling and Single Instance | Moved | `D05 T01 §7` (`TODO-01-framework-core.md`) |
| `D01 T01 §11` | Command Line and Exit Codes | Moved | `D05 T01 §8` (`TODO-01-framework-core.md`) |
| `D01 T01 §12` | About Dialog, From the Registry | Prior move | Kept in Resolute `D06 T01 §17` (registry-backed rows); descriptor-backed About in `D05 T02 §3` |
| `D01 T01 §13` | F1 Context Help | Prior move | Kept in Resolute `D06 T01 §18`; Help menu entry reserved in `D05 T02 §1` |
| `D01 T01 §14` | Embedded Dataset Loader | Moved | `D05 T01 §9` (`TODO-01-framework-core.md`, depends on `D02 T01 §3`) |
| `D01 T02 §1` | Tokens Made Unbypassable | Moved | `D05 T03 §1` (`TODO-03-design-system.md`) |
| `D01 T02 §2` | Spacing Grid, Density, and Responsive Layout | Moved | `D05 T03 §2` (`TODO-03-design-system.md`) |
| `D01 T02 §3` | Content Area: Virtualization and Scrolling | Moved | `D05 T03 §3` (`TODO-03-design-system.md`) |
| `D01 T02 §4` | Window Chrome and Shell Integration | Moved | `D05 T03 §4` (`TODO-03-design-system.md`) |
| `D01 T02 §5` | The Accessibility Floor | Moved | `D05 T03 §5` (`TODO-03-design-system.md`) |
| `D01 T02 §6` | Performance Floor | Moved | `D05 T03 §6` (`TODO-03-design-system.md`) |
| `D01 T02 §7` | Text Presentation and Machine Values | Moved | `D05 T03 §7` (`TODO-03-design-system.md`) |
| `D01 T02 §8` | Menu Bar and the Complete Popup Menu | Moved | `D05 T03 §8` (`TODO-03-design-system.md`) |
| `D01 T02 §9` | Form Controls: Button, Checkbox, Input, and Combo | Moved | `D05 T03 §9` (`TODO-03-design-system.md`) |
| `D01 T03 §1` | Standard Window, Menus, and Message Layer | Verified | Spec in Resolute; build matrix (25 rows) owned by `D05 T02 §1` |
| `D01 T03 §2` | Preferences Shell, General, and Performance | Verified | Spec in Resolute; build matrix (37 rows) owned by `D05 T02 §2` (startup priority/trim in `D05 T01 §2`) |
| `D01 T03 §3` | Preferences Language Page and Tool-Page Contract | Verified | Spec in Resolute; Language & tool-page matrices owned by `D05 T02 §2` (restart in `D05 T01 §7`, RTL in `D05 T03 §7`) |
| `D01 T03 §4` | Per-Tool Log Surface | Verified | Spec in Resolute; log surface matrix owned by `D05 T01 §3` and `D05 T02 §1` |
| `D01 T03 §5` | Update Dialog and Announcement | Verified | Spec in Resolute; update matrix owned by `D05 T01 §5`; user-level link launch in `D05 T02 §1` |
| `D01 T03 §6` | Refusal, Crash, Singleton, and Shutdown Notices | Verified | Spec in Resolute; 34-row matrix owned by `D05 T01 §6`, `D05 T01 §7`, `D05 T01 §8` |
| `D01 T03 §7` | Splash, Donate, and the String Audit | Verified | Spec in Resolute; no-splash in `D05 T01 §1`, no-Donate in `D05 T02 §1` and `D05 T02 §3` |

### Verified Specification Evidence (`rizonesoft/Resolute` `D01 T03 §1` to `§7`)

All seven sections of `todo/01-framework/TODO-03-framework-surfaces.md` were stamped in `rizonesoft/Resolute` (file closed out in commit `d4361805`):

| Resolute Ref | Stamp Commit | Spec Document | Review Record(s) (under `docs/reviews/01-framework/`) |
| --- | --- | --- | --- |
| `D01 T03 §1` | `ff812f5a` | `docs/framework/standard-window.md` | `D01-T03-s1.md`, `D01-T03-s1-repair.md`, `D01-T03-s1-repair2.md`, `D01-T03-s1-repair3.md` |
| `D01 T03 §2` | `1f70e3e8` | `docs/framework/preferences.md` | `D01-T03-s2.md`, `D01-T03-s2-repair.md`, `D01-T03-s2-repair2.md`, `D01-T03-s2-repair3.md` |
| `D01 T03 §3` | `5d990b77` | `docs/framework/language-page.md`, `docs/framework/tool-pages.md` | `D01-T03-s3.md`, `D01-T03-s3-repair.md` |
| `D01 T03 §4` | `151aeebd` | `docs/framework/log-surface.md` | `D01-T03-s4.md`, `D01-T03-s4-repair.md` |
| `D01 T03 §5` | `8448d57c` | `docs/framework/update-notices.md` | `D01-T03-s5.md`, `D01-T03-s5-repair.md` |
| `D01 T03 §6` | `0f7644db` | `docs/framework/notices.md` | `D01-T03-s6.md`, `D01-T03-s6-repair.md` |
| `D01 T03 §7` | `e5052a70` | `docs/framework/string-audit.md` | `D01-T03-s7.md` |
