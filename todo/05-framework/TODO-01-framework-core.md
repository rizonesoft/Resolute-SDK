---
schema_version: 1
id: framework-core
domain: 05-framework
status: active
title: "TODO-01 -- Framework Core"
---

# TODO-01 -- Framework Core

> **Goal:** One shared C++23 framework library (`framework/`) that every Resolute tool consumes by SDK pin, owning everything a tool does before its own logic: startup, `ToolDescriptor`, settings, logging, localization, update check, elevation refusal, crash handling with hardening traps, single-instance guard, command line, embedded dataset loading, and standalone empty-folder operation.

> **Current state:** Measured 2026-12-07. No `framework/` directory exists in `Resolute-SDK` yet; `shared/resolute-ui/` and `shared/lucide/` are the only shared C++ targets. This plan migrates the open core sections of `rizonesoft/Resolute` `todo/01-framework/TODO-01-framework-core.md` (`docs/layer-plans.md`), preserving every obligation and the seven verified surface specifications in `rizonesoft/Resolute` `docs/framework/*.md` (`D01 T03 §1` to `§7`).

## Inputs

- `docs/layer-plans.md` -- section-by-section mapping from `rizonesoft/Resolute` Domain 01 (`D01 T01`, `D01 T02`, `D01 T03`) and verified specification receipts.
- `rizonesoft/Resolute` `docs/framework/standard-window.md`, `preferences.md`, `language-page.md`, `tool-pages.md`, `log-surface.md`, `update-notices.md`, `notices.md`, `string-audit.md` -- verified specifications (`D01 T03 §1` to `§7`).
- -> XREF: D00 T01 §10 -- hardening policy (`0xC000001D` libc++ trap, `0xC0000409` CFG fast-fail, stack protector) whose traps `§7` handles and explains.
- -> XREF: D02 T01 §3 -- reference-data embedding tooling consumed by `§9`.
- -> XREF: D05 T02 §1 -- framework UI surfaces (standard window, Preferences, About, extended controls) built on this core.
- -> XREF: D05 T03 §1 -- design-system token enforcement, layout, accessibility, and form controls.

## Outcome

- Every tool links `ResoluteFramework_static` and carries only its own domain logic and `ToolDescriptor`.
- Settings live in one INI path per mode, written atomically with read-back and `.lng` migration.
- Every tool logs in one format with flush-before-return durability and level-tagged lines.
- Every UI string resolves through tool pack, common pack, and built-in English fallback with missing-key reporting.
- Update checks run off the UI thread with `https`-only validated links and consolidation announcements.
- Privileged actions refuse by name with a single log entry and support elevated relaunch.
- Crash handling covers ordinary exceptions, libc++ `0xC000001D` traps, and `0xC0000409` / stack-protector fast-fail via a next-start dirty-run marker safe against live second instances.
- Every tool shares one command-line grammar, exit-code table, embedded dataset loader, and standalone empty-folder proof.

**Adjacency:** list=not-applicable (tools own domain record lists; the log surface lives in §3 and D05 T02 §1); document=applicable @ D05 T02 §1; settings=applicable @ D05 T01 §2; reporting=applicable @ D05 T01 §3; notifications=applicable @ D05 T01 §5; permissions=applicable @ D05 T01 §6; audit=applicable @ D05 T01 §3; exchange=applicable @ D05 T01 §4; reverse=not-applicable (the framework changes nothing on the user's system; the repair contract owns undo)

**Adjacency rationale:** Settings anchors on §2 as the single writer that prevents `.ini`/`.lng` drift. Reporting and audit converge on §3 so every destructive or notable action leaves one durable log trail. Exchange anchors on §4 because translator-edited `.lng` packs are untrusted external input. Notifications anchor on §5 (update announcements) and permissions on §6 (elevation refusals).

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Application shell, lifecycle, and ToolDescriptor | -- | [x] |
| 2 | §2 | Settings: one writer, one path | §1 | [x] |
| 3 | §3 | Logging and the log surface | §1, §2 | [x] |
| 4 | §4 | Localization and the pack loader | §2 | [x] |
| 5 | §5 | Update check and consolidation announcement | §2, §4, D05 T02 §4 | [ ] |
| 6 | §6 | Elevation and its refusal path | §3, §4, D05 T02 §4 | [ ] |
| 7 | §7 | Crash handling and single-instance guard | §1, §2, §3, D05 T02 §4 | [ ] |
| 8 | §8 | Command line and exit codes | §1, §3, §6 | [ ] |
| 9 | §9 | Embedded dataset loader | §1, D02 T01 §3 | [ ] |
| 10 | §10 | Standalone proof in an empty folder | §2, §4, §5, D05 T02 §1, D05 T02 §2, D05 T02 §3 | [ ] |

## 1. Application Shell, Lifecycle, and ToolDescriptor

> **Started:** 2026-12-07T05:20:53Z

Defines the `framework/` library layout (`ResoluteFramework_static`), `ToolDescriptor`, startup/shutdown lifecycle order, no-splash/no-Donate startup contract (`D01 T03 §7`), and the seam between framework ownership and tool ownership.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Create `framework/CMakeLists.txt`, `framework/include/resolute/framework/tool_descriptor.h`, `app.h`, and `framework/src/app.cpp` wired into `cmake/ResoluteSdk.cmake`. Done when: `ResoluteFramework_static` builds in Debug and Release and exports `framework/include`.
2. Implement deterministic startup/shutdown order and Catch2 lifecycle tests (`tests/framework_app_test.cpp`). Done when: lifecycle order, forced-close persist, and no-splash/no-Donate startup pass under Catch2.

- [x] Create the `framework/` directory layout (`framework/CMakeLists.txt`, `framework/include/resolute/framework/`, `framework/src/`) and export `ResoluteFramework_static` from `cmake/ResoluteSdk.cmake`. Done when: Debug and Release builds succeed with `ResoluteFramework_static` linked into `resolute_tests`. Cheaper substitute: header-only stubs outside CMake.
- [x] Define `rui::fw::ToolDescriptor` in `framework/include/resolute/framework/tool_descriptor.h` carrying display name, short name, version, product URL, update short name, and icon identifier. Done when: a fixture descriptor compiles and passes unit validation in `tests/framework_app_test.cpp`.
- [x] Implement startup in `framework/src/app.cpp`: resolve working directories, load configuration, initialize logging, resolve language, construct main window, with no splash screen on start and no Donate dialog on close (`docs/framework/string-audit.md`, `D01 T03 §7`). Done when: `tests/framework_app_test.cpp` records exact step order and asserts zero splash/Donate surfaces.
- [x] Implement shutdown in `framework/src/app.cpp`: persist configuration, flush log, release resources, including on `WM_ENDSESSION` / forced close. Done when: `tests/framework_app_test.cpp` asserts configuration and log flush complete on normal and forced close.
- [x] Document the framework/tool seam and record conformance clause `C01` evaluator coverage in `scripts/conformance-check.py` (or note why none is needed). Done when: `ctest --preset debug -L framework` passes and `C01` evaluates cleanly.
- [x] Commit: `framework: application shell, lifecycle, and ToolDescriptor`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass, proving lifecycle order, forced-close persist, and no-splash/no-Donate startup.

> **Verified:** 2026-12-07 | §1 | ebd927cec016f47eaaef723a30a9e7b43bb14129
> **Review:** `docs/reviews/d05-t01-s1.json`

## 2. Settings: One Writer, One Path

> **Started:** 2026-12-07T08:26:00Z

One INI settings writer (`framework/include/resolute/framework/settings.h`, `framework/src/settings.cpp`) producing one path per tool, atomic write with read-back, installed vs portable mode detection, `.lng` settings migration, and startup process priority / memory-trim timer application (`D01 T03 §2`). **Corrected 2026-12-07 (plan review):** Folded all 8 findings: (P1 #1) fixed 4-rule mode detection (`Portable=0` beside exe -> installed ignoring local settings; `Portable` absent/1 beside exe -> portable; no local INI + Inno install marker -> installed; otherwise -> portable created on first write); (P1 #2) atomic single-replacement write preserving prior file on write/replace failure plus separate forced read-back failure and read-back mismatch tests returning unconfirmed result with path/reason and retry confirmation; (P1 #3) `ProcessPriority`/`SaveRealtime` pair tests with `Normal` default, `High` ceiling when `SaveRealtime=0`, read-back actual Windows class on opt-in, retained stored request on refusal, and both requested/effective exposed to Preferences; (P1 #4) mandatory `C02` and `C03` evaluators in `scripts/conformance-check.py` (no rationale-in-lieu option) with `docs/conformance-profile.md` owners updated to `D05 T01 §2`; (P2 #5) committed AutoIt-format `.ini` and `.lng` fixtures under `tests/fixtures/framework/` proving readback parity, failed-migration source preservation, and idempotent second start preserving newer `.ini` edits with no duplicate migration log; (P2 #6) default `Application` lifecycle wired to shared `Settings` resolver/store with unwritable-portable startup error, `§3` logging handoff for mode/path/rule/migration entries, and full start/save/close/restart + forced-close tests; (P2 #7) `Application`-owned memory-trim timer (`ReduceMemory`, `ReduceEveryMill=300`, `MinSysMemoryPerc=80`) with threshold and disable/shutdown stop assertions; (P3 #8) complete INI and Local-over-Roaming decision record in `docs/layer-plans.md`.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Implement mode detection (all 4 rules including Inno install marker), path resolution, atomic INI read/write with read-back verification, and `.lng` migration in `framework/src/settings.cpp`, plus committed AutoIt-format `.ini`/`.lng` fixtures in `tests/fixtures/framework/`. Done when: Catch2 tests cover round trip, AutoIt fixture parity, defaults, failed write/replace preserving prior file, forced read-back failure/mismatch + retry, read-only portable failure, safe idempotent migration, and all four mode rules.
2. Implement startup process priority (`ProcessPriority`/`SaveRealtime` pair with read-back and requested/effective state) and `Application`-owned memory-trim timer (`ReduceMemory`, `ReduceEveryMill`, `MinSysMemoryPerc`), wire default `Application` settings load/save and `§3` startup-log handoff, record the INI/Local-over-Roaming decision in `docs/layer-plans.md`, and implement `C02`/`C03` evaluators in `scripts/conformance-check.py`. Done when: `ctest --preset debug/release -L framework` and `conformance-check.py --self-test` (`C02` and `C03`) pass.

- [x] Implement `rui::fw::Settings` path resolution and 4-rule mode detection from `ToolDescriptor` in `framework/src/settings.cpp`: next-to-exe `<Tool>.ini` with `Portable=0` resolves installed (`%LOCALAPPDATA%\Rizonesoft\<Tool>\<Tool>.ini`) ignoring other local keys; next-to-exe `<Tool>.ini` with `Portable` absent or `1` resolves portable (`<exeDir>\<Tool>.ini`); absent local INI with Inno install marker resolves installed; otherwise resolves portable (created on first write). Done when: all four rules (exact path, first-write location, `Portable=0` local-key ignore) pass in `tests/framework_settings_test.cpp`. Cheaper substitute: letting tools construct their own `.ini` path.
- [x] Implement typed INI read/write with defaults, single atomic temp-file write + `FlushFileBuffers` + `MoveFileExW` replacement, and mandatory post-replacement disk read-back verification in `framework/src/settings.cpp`. Done when: committed AutoIt-format `.ini` fixture reads back identically, failed write/replace preserves the prior file intact, forced read-back failure and read-back mismatch return unconfirmed status with path/reason without applying, and retry writes and confirms cleanly in `tests/framework_settings_test.cpp`.
- [x] Fail loud at startup when portable mode resolves in an unwritable directory (naming directory and Windows reason), migrate legacy `<Tool>.lng` settings files to `<Tool>.ini` on first start with one log entry (preserving source on failed migration, preserving newer `.ini` edits on second start with no duplicate log), and wire `Application`'s default lifecycle (`framework/src/app.cpp`) to the shared resolver/store with an explicit `§3` startup-log handoff for mode, path, deciding rule, and migration. Done when: `Application` normal start/save/close/restart, forced-close persistence, unwritable portable startup error, and `.lng` fixture migration pass in `tests/framework_settings_test.cpp`.
- [x] Apply saved process priority (`ProcessPriority` 0..5 + `SaveRealtime` 0/1, `Normal` default, `High` ceiling when `SaveRealtime=0`, `GetPriorityClass` read-back, retained stored request on refusal, exposing requested and effective classes) and `Application`-owned memory-trim timer (`ReduceMemory`, `ReduceEveryMill=300`, `MinSysMemoryPerc=80`, trimming only above threshold and stopping on disable/shutdown), and record the Local-over-Roaming + INI-over-JSON/TOML/registry/packaged-store rationale (including AutoIt parity, portable placement, human editability, dependency cost, structured-data boundary, and future migration cost) in `docs/layer-plans.md`. Done when: priority/trim timer tests pass and rationale is recorded.
- [x] Update `docs/conformance-profile.md` owners for `C02`/`C03` to `D05 T01 §2` and implement `C02` (failing on consumer-owned settings calls/types/defs via pinned Clang) and `C03` (failing when a fresh process cannot recover the written `.ini` value or values mismatch) in `scripts/conformance-check.py`. Done when: `C02` and `C03` positive and negative cases pass in `python scripts/conformance-check.py --self-test`.
- [x] Commit: `framework: one settings writer and one settings path`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error`, `ctest --preset release -L framework --no-tests=error`, and `python scripts/conformance-check.py --self-test` pass all settings round-trip, AutoIt fixture parity, mode-detection, atomic-write/readback-unconfirmed, migration, `Application` lifecycle, priority/trim timer, and `C02`/`C03` assertions.

> **Verified:** 2026-12-07 | §2 | a4e884d9dba513a507e9a8d88b6498ee96028b59
> **Review:** `docs/reviews/d05-t01-s2.json`

## 3. Logging and the Log Surface

> **Started:** 2026-12-07T17:58Z

**Corrected 2026-12-07:** re-planned with `todo-graph.py replan`; the build first began at 2026-12-07T10:19:00Z; its review chain is kept as `docs/reviews/05-framework/D05-T01-s3-chain1.md`.

One log writer (`framework/include/resolute/framework/logging.h`, `framework/src/logging.cpp`) preserving the AutoIt log format, shared action-level logging (`action`, `target`), enable switch, size-cap rotation, flush-before-return durability, shared mode-mirrored log-directory resolver, `ClearLog()`, ordered subscriber notifications for the per-tool log surface (`D01 T03 §4`), and `C04`/`C05` conformance evaluators. **Corrected 2026-12-07 (plan review):** Folded all 9 findings: (P1 #1) shared `LogAction(action, target, level, detail)` used by both user-initiated and automatic operations with forced-termination reconciliation; (P1 #2) shared `ClearLog()` closing handle, deleting only this tool's log files while preserving unrelated files, reporting `Cleared`/`NothingToClear`/`PartiallyCleared`, and reopening with a first clear line when enabled; (P1 #3) mandatory `C04` and `C05` evaluators in `scripts/conformance-check.py` (no rationale-in-lieu option, `C05` matching by `(action, target)` so missing+duplicate cannot cancel out) with `docs/conformance-profile.md` owners moved to `D05 T01 §3`; (P2 #4) `§3` depends on `§1, §2` and wires `Application`'s default `InitLogging` / `FlushLog` to deliver `§2` buffered startup/migration logs once and flush on normal and forced shutdown; (P2 #5) reads `LoggingEnabled` (default 1) and `LoggingStorageSize` (default 5,242,880) from `§2` with live `ApplySettings` (final "logging turned off" line, silence, reopen on enable, immediate rotation when limit drops below size); (P2 #6) exact five levels (`Information`, `Success`, `Warning`, `Error`, `Finished`) with pack prefix seam for `§4`, committed AutoIt-format fixture parity, and level-only `ErrorCount()` never guessing from text; (P2 #7) ordered subscriber events (`LineCommitted`, `Rotated`, `Cleared`, `RecordingStopped`, `RecordingRecovered`) with `TryAgain()` and disk parity; (P2 #8) exported `ResolveLogDirectory(const SettingsResolution&)` shared with `§7` crash reports and restore records; (P2 #9) verified `FlushFileBuffers` failure after write and non-blocking UI-thread responsiveness during delayed flush.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Implement `ResolveLogDirectory`, `rui::fw::Logger` (five levels `Information`/`Success`/`Warning`/`Error`/`Finished`, pack prefix lookup seam for `§4`, AutoIt format matching committed fixture, level-only `ErrorCount()`, `LogAction(action, target, ...)`, `LoggingEnabled`/`LoggingStorageSize` live reconfiguration, rotation, `ClearLog()`, mandatory `FlushFileBuffers` durability, and ordered subscriber events) in `framework/include/resolute/framework/logging.h` and `framework/src/logging.cpp`, wired into `Application`'s default `InitLogging`/`FlushLog`. Done when: `tests/framework_logging_test.cpp` passes all format, action reconciliation, rotation, clear, live settings, flush-failure, delayed-flush UI responsiveness, child-process forced-exit durability, and `Application` lifecycle assertions.
2. Update `docs/conformance-profile.md` owners for `C04`/`C05` to `D05 T01 §3`, record the shared log-directory resolver contract in `docs/layer-plans.md` and `§7`, and implement `C04` and `C05` evaluators in `scripts/conformance-check.py`. Done when: `ctest --preset debug/release -L framework`, `conformance-check.py --self-test`, and `profile-check.py` pass.

- [x] Implement `ResolveLogDirectory(const SettingsResolution&)` and `rui::fw::Logger` in `framework/src/logging.cpp` with the five explicit levels (`Information`, `Success`, `Warning`, `Error`, `Finished`), pack prefix lookup seam for `§4`, AutoIt timestamp/line format verified against a committed fixture, level-only `ErrorCount()`, and shared `LogAction(action, target, level, detail)`. Done when: format, fixture parity, resolver (installed/portable), level-only error count, and user+automatic action reconciliation pass in `tests/framework_logging_test.cpp`. Cheaper substitute: writing raw strings without severity levels or guessing levels from text.
- [x] Implement `§2` settings integration (`LoggingEnabled=1`, `LoggingStorageSize=5242880`, live `ApplySettings` writing final disabled line / silencing / reopening / rotating immediately when limit drops), `ClearLog()` (closing handle, deleting only this tool's log files while preserving unrelated files, reporting `Cleared`/`NothingToClear`/`PartiallyCleared`, reopening with clear line when enabled), mandatory `FlushFileBuffers` durability (failing on flush error after write, non-blocking UI responsiveness on delayed flush, and child-process forced-exit durability), and `Application` default `InitLogging`/`FlushLog` wiring delivering `§2` startup/migration logs once. Done when: all settings, clear, durability, flush-failure, delayed-flush UI, and `Application` tests pass in `tests/framework_logging_test.cpp`.
- [x] Expose ordered in-memory log feed and subscriber notifications (`LineCommitted`, `Rotated`, `Cleared`, `RecordingStopped` with path/Windows reason, `RecordingRecovered`) plus `TryAgain()` recovery for the per-tool log surface (`docs/framework/log-surface.md`, `D01 T03 §4`), ensuring failed writes never appear as committed rows. Done when: subscriber ordering, disk parity, repeated failed retry, `TryAgain()` recovery, and next-write recovery tests pass in `tests/framework_logging_test.cpp`.
- [x] Update `docs/conformance-profile.md` owners for `C04`/`C05` to `D05 T01 §3` (and `docs/conformance-owners.json`) and implement `C04` (rejecting private log writers via pinned Clang) and `C05` (reconciling driven `(action, target)` pairs against actual on-disk log lines, rejecting missing and duplicate records) in `scripts/conformance-check.py`. Done when: `C04` and `C05` positive and negative cases pass in `python scripts/conformance-check.py --self-test` and `python scripts/profile-check.py` exits 0.
- [x] Commit: `framework: one log format, one log writer`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error`, `ctest --preset release -L framework --no-tests=error`, `python scripts/conformance-check.py --self-test`, and `python scripts/profile-check.py` pass all format, action reconciliation, clear, rotation, live settings, forced-exit/flush durability, subscriber, `Application` wiring, and `C04`/`C05` assertions.

> **Verified:** 2026-12-07 | §3 | aec9b55aafe3de19f47b7cdcecea2a1d99367852
> **Review:** `docs/reviews/d05-t01-s3.json`

## 4. Localization and the Pack Loader

> **Started:** 2026-12-07T18:41Z

Builds `rui::fw::Localization` (`framework/include/resolute/framework/localization.h`, `framework/src/localization.cpp`) reading `.lng` language packs (UTF-16 LE BOM and UTF-8), resolving keys in three-tier order (tool pack -> common pack -> built-in English), wiring default startup resolution into `Application` via `Settings.Language` and Windows display-language preference matching, exposing off-UI-thread pack discovery and independent preview/application contexts for the Preferences Language page (`D05 T02 §2`) and RTL rendering (`D05 T03 §7`), and implementing universal conformance evaluators `C06` and `C07` in `scripts/conformance-check.py` (updating `docs/conformance-profile.md` and `docs/conformance-owners.json` owner to `D05 T01 §4`).

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Implement strict `.lng` parser (UTF-16 LE BOM and UTF-8 with whole-pack rejection on wrong encoding, truncation, missing `[Language]`/`Name`, duplicate keys with key name and both line numbers, and OS read failure), three-tier lookup (tool pack -> common pack -> built-in English) with per-key once-only missing-key diagnostics, independent application/dialog contexts, RTL metadata, off-UI-thread pack discovery with completeness percentages and folder-error reporting, and `Application` default `Settings.Language` / Windows-language startup wiring (including `iw` and `no` matching) in `framework/src/localization.cpp` and `framework/src/app.cpp`. Done when: `tests/framework_l10n_test.cpp` passes all encoding, 35-pack Firemin corpus (when present) + committed fixture, malformed-pack rejection, missing-key, discovery, async scan, dual-context preview/discard, and `Application` startup tests.
2. Implement `C06` (no private localization loader) and `C07` (no raw user-visible string literal reaching a UI surface) using pinned Clang raw-token/AST helpers in `scripts/conformance-check.py`, update `docs/conformance-profile.md` and `docs/conformance-owners.json` to `D05 T01 §4`, and record the resolved implementation commit hash in `CHANGELOG.md` in a follow-up `docs:` commit per `CONTRIBUTING.md`. Done when: `tests/framework_l10n_test.cpp`, `conformance-check.py --self-test`, and `profile-check.py` pass.

- [x] Implement `rui::fw::Localization` in `framework/src/localization.cpp` reading `.lng` files (UTF-16 LE BOM and UTF-8) with strict whole-pack validation (rejecting unsupported encodings, truncation, missing `[Language]`/`Name`, duplicate keys reporting key + both line numbers, and OS read failures before any value becomes active), verified on committed UTF-16 LE BOM + UTF-8 fixtures and the 35-pack Firemin corpus (checking counts and exact non-Latin lookups) in `tests/framework_l10n_test.cpp`. Done when: all encoding, corpus, and malformed-pack rejection assertions pass. Cheaper substitute: ASCII-only or partial-accept parser.
- [x] Implement three-tier key resolution (tool pack -> common pack -> built-in English), per-key once-only missing-key diagnostics (colliding tool/common, common-only, multiple English-only, repeat-lookup dedup), independent application and dialog preview contexts (simultaneous lookup, discard without mutating app context, refusal if a scanned pack turns invalid while keeping prior context usable), and `Application` default startup wiring to `Settings.Language` + ordered Windows language preferences (regional fallback, Hebrew `iw`, Norwegian Bokmal `no`, English fallback, and retaining invalid saved code with reason). Done when: all precedence, dedup, dual-context, and `Application` startup tests pass in `tests/framework_l10n_test.cpp`.
- [x] Expose synchronous and off-UI-thread pack discovery (`DiscoverLanguagePacks` / `DiscoverLanguagePacksAsync`) with filename identity, pack `Name`, declared `Code` + mismatch flag, usability + exact reason, translated/total key counts across tool+common packs, rounded-down percentage, single usable English row even when `en.lng` is damaged, RTL flag (`ar`, `fa`, `iw`, `he`, etc.), and distinct empty/missing vs unreadable folder diagnostics (with path and Windows reason). Done when: all discovery, RTL, damaged-`en.lng`, folder-error, and held-scan async non-blocking tests pass in `tests/framework_l10n_test.cpp`.
- [x] Update `docs/conformance-profile.md` and `docs/conformance-owners.json` so `C06` and `C07` are owned by `D05 T01 §4`, implement pinned-Clang `C06` and `C07` evaluators and passing + failing self-tests in `scripts/conformance-check.py`, and record the implementation commit hash in `CHANGELOG.md` in a follow-up `docs:` commit per `CONTRIBUTING.md`. Done when: `conformance-check.py --self-test` and `profile-check.py` pass.
- [x] Commit: `framework: localization and language pack loader` (followed by `docs: record <hash> in CHANGELOG.md`)

**Test checkpoint:** Debug and Release `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error`, `python scripts/conformance-check.py --self-test`, `python scripts/profile-check.py`, and `python scripts/design-lint.py` all pass.

> **Verified:** 2026-12-07 | §4 | 270d75e544d9811e37c8d44b21cb6f91164f5da2
> **Review:** `docs/reviews/d05-t01-s4.json`

## 5. Update Check and Consolidation Announcement

Off-UI-thread update checker (`framework/include/resolute/framework/update.h`, `framework/src/update.cpp`) matching `<UpdateServer>/<ShortName>.ru` (`.ruz` on beta), parsing `[Update]` (`LatestBuild`, `UpdateURL`, optional `Successor`), validating `https`-only links, supporting "Skip this version", and proving every row of `docs/framework/update-notices.md` (`D01 T03 §5`).

**Phase:** 3
**Needs:** windows-host
**Surface:** yes
**Fidelity:** update dialog, status-bar progress/cancellation, and consolidation announcement against `DESIGN.md` and `docs/framework/update-notices.md` (`D01 T03 §5`).
**Job:** users learn about updates or tool consolidation without startup blocking or unsafe links. Consumer: tools and Preferences Updates page.
**Treatment:** off-thread 15s-bounded check, one at a time, cancellable, distinguishing seven failure classes from "up to date", validating `https` links on the tool's own host, and honoring frequency / skip-version / show-once rules. Cheaper substitute that fails the checkpoint: blocking UI-thread HTTP or opening unvalidated URLs.
**Chrome:** shared `StatusBar` progress/cancel indicator and framework message/dialog controls (`D05 T02 §4`).

**Build order:**

1. Implement `.ru`/`.ruz` URL derivation, `[Update]` parser (old integer `LatestBuild` and semver, unknown-key tolerance, `Successor` template), and `https` host validation in `framework/src/update.cpp`. Done when: unit tests cover parsing, validation, and all seven failure classes.
2. Implement off-UI-thread cancellable runner (15s timeout, frequency setting including Never, "Skip this version", show-once announcement) and verify every row of `docs/framework/update-notices.md`. Done when: driven tests pass in Debug and Release.

- [ ] Implement `.ru`/`.ruz` URL derivation, `[Update]` parser (`LatestBuild` integer and semver, `UpdateURL`, optional `Successor`, ignoring unknown keys), and strict `https`-only host validation in `framework/src/update.cpp`. Done when: URL derivation, unknown-key tolerance, version parsing, and invalid-scheme/host rejection pass in `tests/framework_update_test.cpp`. Cheaper substitute: passing raw `UpdateURL` to `ShellExecuteW`.
- [ ] Implement off-UI-thread update runner with 15s timeout, single-flight guard, cancellation from Help/Updates/StatusBar, and seven distinct failure classifications (never misreported as "up to date"). Done when: offline, timeout, malformed, and cancel tests pass without blocking the UI thread.
- [ ] Honor check frequency (including Never), "Skip this version" persistence via `§2` (handling refused/unconfirmed writes), and one-time `Successor` consolidation announcement rendered through `§4`. Done when: frequency, skip-version, and announcement show-once tests pass.
- [ ] Prove every row of `docs/framework/update-notices.md`'s matrix (`D01 T03 §5`) in `tests/framework_update_test.cpp`. Done when: all matrix rows pass in Debug and Release.
- [ ] Commit: `framework: update check and consolidation announcement`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass all update parser, off-thread timeout/cancel, link validation, skip-version, and `update-notices.md` matrix assertions.

## 6. Elevation and Its Refusal Path

Single elevation guard (`framework/include/resolute/framework/elevation.h`, `framework/src/elevation.cpp`) refusing privileged actions by name before anything is attempted, logging once per refusal, distinguishing unelevated-safe actions, supporting elevated relaunch, and proving the elevation rows of `docs/framework/notices.md` (`D01 T03 §6`).

**Phase:** 3
**Needs:** windows-host
**Surface:** yes
**Fidelity:** elevation refusal notice and elevated-relaunch prompt against `DESIGN.md` and `docs/framework/notices.md` (`D01 T03 §6`).
**Job:** an unelevated user knows why an action stopped, that nothing changed, and can relaunch elevated or decline without error. Consumer: repair tools and framework CLI (`§8`).
**Treatment:** one `ElevationGuard::Require(actionName)` predicate, refusal notice naming tool and action, single log line, declining treated as non-error, and manifest execution-level decision recorded. Cheaper substitute that fails the checkpoint: letting Win32 calls fail mid-action with `ERROR_ACCESS_DENIED`.
**Chrome:** framework message layer (`D05 T02 §1`, `D05 T02 §4`).

**Build order:**

1. Implement `rui::fw::ElevationGuard` and elevated-relaunch helper in `framework/src/elevation.cpp`, recording the manifest execution-level decision. Done when: unelevated guard, refusal message, single log line, and decline-as-non-error tests pass.
2. Prove the elevation rows of `docs/framework/notices.md` (`D01 T03 §6`) and wire conformance clause `C31`. Done when: all matrix rows and `C31` checks pass.

- [ ] Implement `rui::fw::ElevationGuard` in `framework/src/elevation.cpp` as the single elevation predicate taking action name, distinguishing unelevated-safe vs privileged actions, refusing by name before any side effect, and logging each refusal once via `§3`. Done when: unelevated guard, message, and single-log-line assertions pass in `tests/framework_elevation_test.cpp`. Cheaper substitute: ad-hoc `IsUserAnAdmin()` checks in tools.
- [ ] Record the manifest execution-level decision (`asInvoker` with on-demand elevated relaunch) and implement elevated relaunch with three outcomes (relaunch succeeded, UAC declined as non-error, relaunch failed). Done when: all three outcomes and `docs/framework/notices.md` elevation rows pass in `tests/framework_elevation_test.cpp`.
- [ ] Extend `scripts/conformance-check.py` with `C31` evaluator (or record why none is needed). Done when: `C31` evaluates cleanly.
- [ ] Commit: `framework: gate privileged actions at the call site`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass all elevation guard, single-log-line, relaunch-outcome, and `notices.md` elevation matrix assertions.

## 7. Crash Handling and Single-Instance Guard

Unhandled-exception and SEH crash handler (`framework/include/resolute/framework/crash.h`, `framework/src/crash.cpp`) plus single-instance guard (`framework/include/resolute/framework/single_instance.h`, `framework/src/single_instance.cpp`), covering the `D00 T01 §10` hardening traps (`0xC000001D` in-process libc++ trap and `0xC0000409` CFG fast-fail / measured stack-protector trap via a next-start dirty-run marker), restore-record flush before death, restart-on-request (`D01 T03 §3`), and all crash/singleton/incompatibility/shutdown rows of `docs/framework/notices.md` (`D01 T03 §6`).

**Phase:** 3
**Needs:** windows-host
**Surface:** yes
**Fidelity:** crash notice, next-start unexpected-exit notice, single-instance focus handoff, incompatibility, and shutdown notices against `DESIGN.md` and `docs/framework/notices.md` (`D01 T03 §6`).
**Job:** a hardened tool that faults never vanishes silently, never corrupts a live sibling's state, and leaves repairs undoable. Consumer: every Resolute tool.
**Treatment:** in-process SEH/VEH handler for ordinary exceptions and libc++ `0xC000001D` traps (writing report, flushing restore record, showing notice), plus an instance-owned dirty-run marker for uncatchable fast-fail (`0xC0000409` / measured stack-protector exit) that a live second instance never interprets or clears. Cheaper substitute that fails the checkpoint: handling only ordinary exceptions or letting a second launch clobber the live owner's marker.
**Chrome:** framework message layer (`D05 T02 §1`, `D05 T02 §4`).

**Build order:**

1. Measure what `-fstack-protector-strong` raises on the pinned llvm-mingw toolchain and implement the in-process crash handler (ordinary exceptions + libc++ `0xC000001D` trap, crash report, restore-record flush hook, notice + restart offer). Done when: child-process fault tests prove `0xC000001D` writes the report, flushes the restore hook, and produces the named notice.
2. Implement the single-instance guard (keyed by tool + installation, portable exception documented, restart-on-request for `D01 T03 §3`) and the owner-scoped dirty-run marker for `0xC0000409` / fast-fail recovery. Done when: all four marker scenarios (clean exit + restart, live second launch, forced termination + recovery, subsequent clean restart) and `notices.md` matrix rows pass.

- [ ] Install unhandled-exception / SEH handler in `framework/src/crash.cpp` that flushes a registered restore-record callback, writes a crash report (tool, version, active action, fault code) to the `§3` log directory, and handles libc++'s hardening trap (`0xC000001D`, `D00 T01 §10`) in-process telling the user which tool stopped, that it stopped to protect their data, and where the report is. Done when: a child test triggering `0xC000001D` writes the report, invokes the restore-flush hook, and asserts the notice text in `tests/framework_crash_test.cpp`. Cheaper substitute: handling only standard C++ exceptions, leaving `0xC000001D` silent.
- [ ] Measure the exact exit code `-fstack-protector-strong` raises on this llvm-mingw toolchain, record it in `docs/layer-plans.md`, and implement the owner-scoped dirty-run marker in `framework/src/crash.cpp` for uncatchable fast-fail exits (`0xC0000409` CFG and stack-protector trap, `D00 T01 §10`) so the next start reports that the last run ended unexpectedly. Done when: `tests/framework_crash_test.cpp` proves all four marker lifecycle cases: (1) clean exit followed by restart leaves no marker and shows no notice; (2) second launch while the owner instance is live neither interprets nor clears the owner's marker and shows no false crash notice; (3) forced fast-fail termination followed by next start shows the unexpected-exit notice and clears the stale marker; (4) subsequent clean restart shows no repeat notice. Cheaper substitute: clearing the marker unconditionally on startup, which breaks live second instances.
- [ ] Implement `rui::fw::SingleInstance` in `framework/src/single_instance.cpp` keyed by tool and installation path, focusing the running instance on second launch, recording the portable-copy exception policy, preventing simultaneous repair runs against the same target, and supporting restart-on-request (`D01 T03 §3` Language page "Restart now"): replacement starts with the same executable and working directory omitting one-time action arguments, waits for the original to flush settings before taking over, and covers failed launch, missing acknowledgement at 10 seconds (original stays usable and half-started child exits), cancellation, and child cleanup. Done when: single-instance handoff, mutex contention, and all restart-on-request success/failure/timeout/cancel/cleanup assertions pass in `tests/framework_crash_test.cpp`.
- [ ] Prove crash, single-instance, incompatibility, and shutdown rows of `docs/framework/notices.md` (`D01 T03 §6`) and extend `scripts/conformance-check.py` with `C19` evaluator. Done when: all matrix rows and `C19` checks pass.
- [ ] Commit: `framework: crash handling with hardening traps and single instance`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass `0xC000001D` in-process trap, measured stack-protector / `0xC0000409` fast-fail dirty-run marker (all four lifecycle cases including live second instance), single-instance handoff, restart-on-request (success after settings flush with one-time args omitted, failed launch, 10s missing-ack with original usable and child exit, cancellation, and cleanup), and `notices.md` matrix assertions.

## 8. Command Line and Exit Codes

One shared CLI grammar (`framework/include/resolute/framework/command_line.h`, `framework/src/command_line.cpp`), unattended mode (no window, transcript path, explicit destructive flag), fixed exit codes, `--help`/`--version`, shared open-item verb, unattended elevation refusal, and unattended forms of every framework notice (`D01 T03 §6`).

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Define shared verbs (including open-item), options, exit-code enum (success, nothing-to-do, partial, refused-for-privilege, failed), `--help`/`--version`, and destructive-action flag guard in `framework/src/command_line.cpp`. Done when: parser, exit-code, and destructive-refusal tests pass.
2. Implement unattended notice forms (`docs/framework/notices.md`, `D01 T03 §6`), document GUI-only exclusions, and wire conformance clause `C20`. Done when: unattended notice matrix and `C20` checks pass.

- [ ] Implement `rui::fw::CommandLine` in `framework/src/command_line.cpp` defining shared verbs (including the shared open-item verb), `--help`/`--version` generated from `ToolDescriptor`, and one `ExitCode` enum (`Success`, `NothingToDo`, `Partial`, `RefusedForPrivilege`, `Failed`). Done when: parser, `--help`, `--version`, and exit-code tests pass in `tests/framework_cli_test.cpp`. Cheaper substitute: per-tool ad-hoc `argv` loops.
- [ ] Enforce unattended mode rules: no window or prompt, transcript written to requested path, destructive actions refused unless explicit flag is passed, and privilege refusal exits with `RefusedForPrivilege` naming the action. Done when: unattended refusal and transcript assertions pass in `tests/framework_cli_test.cpp`.
- [ ] Implement unattended forms of every framework notice (`docs/framework/notices.md`, `D01 T03 §6`), record GUI-only exclusions, and extend `scripts/conformance-check.py` with `C20` evaluator. Done when: matrix assertions and `C20` checks pass.
- [ ] Commit: `framework: one command-line grammar and one set of exit codes`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass CLI grammar, exit-code, destructive-refusal, unattended elevation, and unattended notice matrix assertions.

## 9. Embedded Dataset Loader

Loads embedded reference datasets (`framework/include/resolute/framework/dataset_loader.h`, `framework/src/dataset_loader.cpp`) packed by `D02 T01 §3`'s `resolute_embed_refdata()` rule, enforcing dataset isolation and reporting missing/stale datasets through the message layer and `§3` logger.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Implement `rui::fw::DatasetLoader` (open by name, query by stable ID, version check, undeclared-dataset isolation) in `framework/src/dataset_loader.cpp`. Done when: Catch2 tests with a fixture embedded dataset verify open, lookup, missing/stale failure messaging, and isolation.

- [ ] Implement `rui::fw::DatasetLoader` in `framework/src/dataset_loader.cpp` reading datasets embedded via `resolute_embed_refdata()` (`D02 T01 §3`), supporting open by name, query by stable ID, and dataset version read-back. Done when: fixture dataset open/query/version tests pass in `tests/framework_dataset_test.cpp`. Cheaper substitute: reading loose JSON files from disk.
- [ ] Render missing-or-stale dataset errors through the message layer with contract text, log one line naming dataset and versions via `§3`, and refuse undeclared dataset opens naming the dataset. Done when: missing, stale, and undeclared isolation tests pass in `tests/framework_dataset_test.cpp`.
- [ ] Commit: `framework: embedded dataset loader`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass embedded dataset open, stable-ID query, missing/stale failure, and isolation assertions.

## 10. Standalone Proof in an Empty Folder

Proves a single tool executable placed alone in an empty directory with no shared `Resolute/` root starts, localizes, opens About and Preferences, writes settings and logs only inside its own directory, and adds an automated standalone harness test plus conformance clauses `C14` and `C15`.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Document the standalone tool layout and add an automated isolated-temp-directory test (`tests/framework_standalone_test.cpp`) verifying zero writes outside the tool's folder and zero dependency on any `Resolute/` root. Done when: standalone test and `C14`/`C15` conformance checks pass.

- [ ] Document the standalone single-executable layout and verify a fixture tool launched from an empty temporary directory starts, localizes, shows About, opens Preferences, and exits cleanly with no `Resolute/` directory present. Done when: `tests/framework_standalone_test.cpp` passes in Debug and Release. Cheaper substitute: running from the build output directory containing sibling files.
- [ ] Verify via filesystem path checks that settings and logs are written only inside the tool's own directory (portable mode) and never outside it, and extend `scripts/conformance-check.py` with `C14` and `C15` evaluators. Done when: isolation assertion and `C14`/`C15` checks pass.
- [ ] Commit: `framework: prove a tool runs standalone in an empty folder`

**Test checkpoint:** `ctest --preset debug -L framework --no-tests=error` and `--preset release -L framework --no-tests=error` pass the empty-folder standalone isolation test with zero external writes.

## Verification

- `ResoluteFramework_static` builds in Debug and Release via `cmake/ResoluteSdk.cmake`, all `-L framework` CTest suites pass in Debug, Release, and ASan, and `python scripts/todo-graph.py validate` plus `plan --check` pass.
