# Shared Layer Plans

This document records the migration of the two shared layers (framework and repair contract) from `rizonesoft/Resolute` into `rizonesoft/Resolute-SDK`, and where the frozen AutoIt framework reference lives.

## 1. Framework Plan Inventory (`rizonesoft/Resolute` Domain 01 -> `todo/05-framework/`)

Source repository: `rizonesoft/Resolute` (`D:\GitHub\Resolute`), checked at `b5a1fb77` (identical 30-section domain structure to `840bac79`; `e5015980` added `Surface:` metadata and `c4213af2` removed BiosCodes). Domain numbers `03` and `04` in `Resolute-SDK` are already owned by `todo/03-installer/` (`D03`) and `todo/04-release/` (`D04`), so the framework domain lives at `todo/05-framework/` (`D05`) across three files: `TODO-01-framework-core.md` (10 sections), `TODO-02-framework-surfaces.md` (4 `Surface: yes` sections), and `TODO-03-design-system.md` (9 sections), totaling 23 open sections in `D05`.

Resolute `python scripts/todo-graph.py query stats` before moving Domain 01 (`b5a1fb77`): `domains: 11`, `todo files: 30`, `sections: 262`, `done [x]: 97`, `in progress [/]: 0`, `open [ ]: 74`, `moved: 91`. After marking all 21 open Domain 01 sections `Moved:` in Resolute commit `7f9cedef` (`30 todos, 262 sections -- 0 fatal`, `implementation plan is current -- 97/150 sections complete (65%)`): `done [x]: 97`, `open [ ]: 53`, `moved: 112` (+21). Within `todo/01-framework/`: **30 sections total** (7 verified in `TODO-03-framework-surfaces.md`, 2 prior moves in `TODO-01-framework-core.md` `§12` and `§13`, and 21 newly moved to `Resolute-SDK` `todo/05-framework/` commit `3f19613`: 12 in `TODO-01-framework-core.md` and 9 in `TODO-02-design-system.md`).

### Source-to-SDK Section Mapping (30 of 30 Sections)

| Resolute Ref | Title | State | SDK Owner / Disposition |
| --- | --- | --- | --- |
| `D01 T01 §1` | Application Shell and Lifecycle | Moved | `D05 T01 §1` |
| `D01 T01 §2` | Settings: One Writer, One Path | Moved | `D05 T01 §2` |
| `D01 T01 §3` | Logging and the Log Surface | Moved | `D05 T01 §3` |
| `D01 T01 §4` | Localization and the Pack Loader | Moved | `D05 T01 §4` |
| `D01 T01 §5` | Update Check and Consolidation Announcement | Moved | `D05 T01 §5` |
| `D01 T01 §6` | Elevation and Its Refusal Path | Moved | `D05 T01 §6` |
| `D01 T01 §7` | Adopt the UI Library and Its Surfaces | Split | `D05 T02 §1`, `D05 T02 §2`, `D05 T02 §3` |
| `D01 T01 §8` | Extend the UI Library for the Tools | Moved | `D05 T02 §4` |
| `D01 T01 §9` | Standalone Proof in an Empty Folder | Moved | `D05 T01 §10` |
| `D01 T01 §10` | Crash Handling and Single Instance | Moved | `D05 T01 §7` |
| `D01 T01 §11` | Command Line and Exit Codes | Moved | `D05 T01 §8` |
| `D01 T01 §12` | About Dialog, From the Registry | Prior move | Resolute `D06 T01 §17`; desc. About `D05 T02 §3` |
| `D01 T01 §13` | F1 Context Help | Prior move | Resolute `D06 T01 §18`; Help slot in `D05 T02 §1` |
| `D01 T01 §14` | Embedded Dataset Loader | Moved | `D05 T01 §9` (depends on `D02 T01 §3`) |
| `D01 T02 §1` | Tokens Made Unbypassable | Moved | `D05 T03 §1` |
| `D01 T02 §2` | Spacing Grid, Density, and Responsive Layout | Moved | `D05 T03 §2` |
| `D01 T02 §3` | Content Area: Virtualization and Scrolling | Moved | `D05 T03 §3` |
| `D01 T02 §4` | Window Chrome and Shell Integration | Moved | `D05 T03 §4` |
| `D01 T02 §5` | The Accessibility Floor | Moved | `D05 T03 §5` |
| `D01 T02 §6` | Performance Floor | Moved | `D05 T03 §6` |
| `D01 T02 §7` | Text Presentation and Machine Values | Moved | `D05 T03 §7` |
| `D01 T02 §8` | Menu Bar and the Complete Popup Menu | Moved | `D05 T03 §8` |
| `D01 T02 §9` | Form Controls: Button, Checkbox, Input, and Combo | Moved | `D05 T03 §9` |
| `D01 T03 §1` | Standard Window, Menus, and Message Layer | Verified | Spec; 25-row matrix in `D05 T02 §1` |
| `D01 T03 §2` | Preferences Shell, General, and Performance | Verified | Spec; 37 rows `D05 T02 §2`, start `T01 §2` |
| `D01 T03 §3` | Preferences Language and Tool-Page Contract | Verified | Spec; `D05 T02 §2`, `T01 §7`, `T03 §7` |
| `D01 T03 §4` | Per-Tool Log Surface | Verified | Spec; `D05 T01 §3` and `D05 T02 §1` |
| `D01 T03 §5` | Update Dialog and Announcement | Verified | Spec; `D05 T01 §5`, user links `D05 T02 §1` |
| `D01 T03 §6` | Refusal, Crash, Singleton, Shutdown Notices | Verified | Spec; 34 rows `D05 T01 §6`, `§7`, `§8` |
| `D01 T03 §7` | Splash, Donate, and the String Audit | Verified | Spec; `D05 T01 §1`, `D05 T02 §1`, `§3` |

Split-behavior ownership for the verified specifications above: `D01 T03 §2` owns the 37-row Preferences matrix in `D05 T02 §2` and startup priority/memory-trim application in `D05 T01 §2`; `D01 T03 §3` owns the Language and tool-page matrices in `D05 T02 §2`, restart-on-request in `D05 T01 §7`, and RTL text rendering in `D05 T03 §7`; `D01 T03 §7` owns no-splash startup in `D05 T01 §1` and zero Donate surfaces in `D05 T02 §1` and `D05 T02 §3`.

### Verified Specification Evidence (`rizonesoft/Resolute` `D01 T03 §1` to `§7`)

All seven sections of `todo/01-framework/TODO-03-framework-surfaces.md` were stamped in `rizonesoft/Resolute` (file closed out in commit `d4361805`). Every review record below lives under `docs/reviews/01-framework/` in `rizonesoft/Resolute`:

| Resolute Ref | Stamp | Spec Document (`docs/framework/`) | Review Record (`docs/reviews/01-framework/`) |
| --- | --- | --- | --- |
| `D01 T03 §1` | `ff812f5a` | `standard-window.md` | `D01-T03-s1.md` |
| `D01 T03 §1` | `ff812f5a` | `standard-window.md` | `D01-T03-s1-repair.md` |
| `D01 T03 §1` | `ff812f5a` | `standard-window.md` | `D01-T03-s1-repair2.md` |
| `D01 T03 §1` | `ff812f5a` | `standard-window.md` | `D01-T03-s1-repair3.md` |
| `D01 T03 §2` | `1f70e3e8` | `preferences.md` | `D01-T03-s2.md` |
| `D01 T03 §2` | `1f70e3e8` | `preferences.md` | `D01-T03-s2-repair.md` |
| `D01 T03 §2` | `1f70e3e8` | `preferences.md` | `D01-T03-s2-repair2.md` |
| `D01 T03 §2` | `1f70e3e8` | `preferences.md` | `D01-T03-s2-repair3.md` |
| `D01 T03 §3` | `5d990b77` | `language-page.md`, `tool-pages.md` | `D01-T03-s3.md` |
| `D01 T03 §3` | `5d990b77` | `language-page.md`, `tool-pages.md` | `D01-T03-s3-repair.md` |
| `D01 T03 §4` | `151aeebd` | `log-surface.md` | `D01-T03-s4.md` |
| `D01 T03 §4` | `151aeebd` | `log-surface.md` | `D01-T03-s4-repair.md` |
| `D01 T03 §5` | `8448d57c` | `update-notices.md` | `D01-T03-s5.md` |
| `D01 T03 §5` | `8448d57c` | `update-notices.md` | `D01-T03-s5-repair.md` |
| `D01 T03 §6` | `0f7644db` | `notices.md` | `D01-T03-s6.md` |
| `D01 T03 §6` | `0f7644db` | `notices.md` | `D01-T03-s6-repair.md` |
| `D01 T03 §7` | `e5052a70` | `string-audit.md` | `D01-T03-s7.md` |

## 2. AutoIt Framework Reference (`rizonesoft/Resolute-Classic`)

No copy of the AutoIt framework is kept in `rizonesoft/Resolute-SDK`. This repository is public and MIT-licenced, whereas the AutoIt suite is GPL v3 and includes four community includes of unknown licence. Per the operator's 2026-11-16 decision, the AutoIt suite was archived into the private repository `rizonesoft/Resolute-Classic` (`D:\GitHub\Resolute-Classic`, current HEAD `e507a90`, initial import `a604382` byte-for-byte for all imported files from `rizonesoft/Resolute` at `8fca9fbf`, excluding `SDK/Signing/`). `rizonesoft/Resolute` retains `resolute_au3/` as its own launcher and framework specification.

### Where the Shared AutoIt Framework Is Read and Cited

Read the shared AutoIt framework from these five folders in `rizonesoft/Resolute-Classic`:

- `SDK/Includes/`
- `SDK/UDF/`
- `SDK/Templates/`
- `SDK/Resources/`
- `SDK/Concrete/ReBar/`

Citation form: `Resolute-Classic@<commit>:<path>:<line>` (for example, `Resolute-Classic@e507a90:SDK/Concrete/ReBar/ReBar.au3:374`).

### Licence Rule

- Read the AutoIt source strictly for behavioral specification (what the suite did, its settings keys, message texts, and edge cases).
- Never copy GPL code into `rizonesoft/Resolute-SDK` (which is MIT-licenced).
- Never port line by line from the four community includes whose licence is unknown (`SDK/Includes/CompInfo.au3`, `SDK/Includes/FFLabels.au3`, `SDK/Includes/GUICtrlFFLabel.au3`, `SDK/Includes/SSLG.au3`).

### Historical `SDK/Signing/` Directory

`SDK/Signing/` exists in neither `rizonesoft/Resolute-Classic` nor `rizonesoft/Resolute`'s working tree. It was omitted from `Resolute-Classic` and removed from `Resolute`'s working tree on 2026-11-16, though it remains visible in `Resolute`'s public git history (for example at `8fca9fbf`). Listed strictly by historical file name and type (never content):

- `Rizonesoft(test).cer` (X.509 test certificate)
- `Rizonesoft(test).pfx` (PKCS#12 test certificate archive with private key)
- `Signing.ini` (signing configuration file)
- `certmgr.msc.lnk` (Windows shortcut to Certificate Manager)
- `create.cmd` (batch script)
- `sign.cmd` (batch script)

Nothing is ever signed with that test certificate.

## 3. Framework and tool ownership seam (`D05 T01 §1`)

`ResoluteFramework_static` (`framework/`) owns everything a Resolute tool does before its own domain logic. Tools consume `ResoluteFramework_static` through `cmake/ResoluteSdk.cmake`, supply one `rui::fw::ToolDescriptor`, and never carry private copies of framework concerns (checked by conformance clause `C01`).

| Concern | Owner | Notes |
| --- | --- | --- |
| Startup, dirs, lifecycle, forced close | `ResoluteFramework_static` | `rui::fw::Application`; no splash/Donate |
| Settings, logging, l10n, update, crash, CLI | `ResoluteFramework_static` | Production bindings owned by `§2`-`§8` |
| Standard main window and Preferences/About UI | `ResoluteFramework_static` | Bound by `D05 T02 §1`-`§3` via `AppHooks` |
| Tool identity (names, version, URLs, icon) | Consumer tool | Passed once as `rui::fw::ToolDescriptor` |
| Domain UI pages and tool-specific logic | Consumer tool | Wired into framework window and hooks |

## 4. Settings storage and location decisions (`D05 T01 §2`)

### Local over Roaming (`%LOCALAPPDATA%\Rizonesoft\<Tool>\`)

Installed tools store `<Tool>.ini` under `%LOCALAPPDATA%\Rizonesoft\<Tool>\` (`FOLDERID_LocalAppData`), never `%APPDATA%` (Roaming). Resolute utilities record machine-specific settings (per-monitor window placement, process priority, local log paths and caps, memory-trim intervals) that must not roam across different hardware or displays. The cost of changing this choice is one constant (`FOLDERID_LocalAppData` in `framework/src/settings.cpp`).

### INI over JSON, TOML, the Registry, or a Packaged Store

Settings stay in a plain `.ini` file read and written solely by `rui::fw::Settings` (`framework/src/settings.cpp`):

- **AutoIt readback parity:** Every existing Resolute AutoIt tool wrote `[<Tool>]` INI files; keeping INI lets upgraded users keep their existing settings untouched and read back identically without conversion loss.
- **Portable file beside the executable:** A portable copy carries `<Tool>.ini` beside `<Tool>.exe` (checked first by the 4-rule mode resolver) and requires zero registry writes or MSIX/packaged-store registration.
- **Human editability:** Support staff and power users can inspect and edit `<Tool>.ini` in any text editor, and unedited keys/comments are preserved across saves.
- **Dependency-free:** The atomic INI parser/writer uses only C++23 and Win32 (`CreateFileW`, `FlushFileBuffers`, `MoveFileExW`, `ReadFile`), adding zero third-party libraries and zero runtime DLLs.
- **Boundary for structured per-tool data:** INI holds flat scalar preferences only. Structured or tabular per-tool data (datasets, repair catalogs, transcripts, restore records) lives in dedicated data files rather than settings.
- **Cost of changing format later:** Moving to JSON or TOML later would require adding a dependency (or parser), writing a one-way `.ini` -> new-format migrator that preserves the legacy `.ini` on failure, and breaking direct readback parity with AutoIt installs.

### Startup logging handoff (`§3`) and memory-trim timer ownership

`Application::Run()` loads configuration before `InitLogging`, buffers the mode/path/deciding-rule line and any legacy `.lng` migration line in `PendingStartupLogs()`, and delivers them to `AppHooks::onStartupLog` immediately after `InitLogging` succeeds (where `D05 T01 §3` binds the shared `Logger`). `Application` owns the Win32 `WM_TIMER` (`kMemoryTrimTimerId`) for `ReduceMemory` / `ReduceEveryMill` (300 ms default) / `MinSysMemoryPerc` (80% default), stopping it on disable and during `FinishShutdown()`.

## 5. Logging directory and action audit contract (`D05 T01 §3`)

`rui::fw::ResolveLogDirectory(const ToolDescriptor&, const SettingsResolution&)` (`framework/include/resolute/framework/logging.h`) is the single shared log-directory resolver for the suite: installed mode resolves `%LOCALAPPDATA%\Rizonesoft\<ShortName>\Logs\<ShortName>.log`, and portable mode resolves `<ExeDir>\Logs\<ShortName>.log`. Crash reports (`D05 T01 §7`), restore records, and suite log viewers call `ResolveLogDirectory` directly instead of duplicating path rules.

Every user-initiated and automatic action logs through `Logger::LogAction(action, target, level, detail)` on a worker thread (never blocking the UI message loop) and calls `FlushFileBuffers` before returning `true`, guaranteeing OS-flushed durability even on forced process termination. Level counts (`ErrorCount()`) are tracked strictly by explicit `LogLevel` enum values, never by text heuristics.



