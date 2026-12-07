---
schema_version: 1
id: layer-plans
domain: 02-shared-layers
status: active
title: "TODO-01 -- The framework and repair contract come home"
---

# TODO-01 -- The framework and repair contract come home

> **Goal:** The two shared layers every tool is waiting for, the framework and the repair contract, are planned in this repository in full, the shared reference-data tooling has moved here, and the pinned AutoIt framework reference location and licence rules are documented, so a tool's plan can depend on a section that exists.

> **Current state:** Measured 2026-11-15. Neither layer exists in code. Their plans are in `rizonesoft/Resolute` at `840bac79`: `todo/01-framework/` (three files; the plan counts 7 of 33 framework-phase sections done, all of them specification and inventory) and `todo/02-repair-contract/TODO-01-repair-contract.md`. They name paths under `src/framework/` and `src/repair/` in Resolute, which is now the launcher only. The reference-data tooling (`tools/refdata/`, `scripts/refdata-embed.py`, `scripts/refdata-verify.py`, `cmake/ResoluteRefdata.cmake`, `docs/reference-data.md`) and the AutoIt framework (`resolute_au3/SDK/Includes/`, `SDK/Concrete/ReBar/`, `SDK/Resources/`) are still in Resolute.

## Inputs

- `D:\GitHub\Resolute\todo\01-framework\TODO-01-framework-core.md`, `TODO-02-*.md`, `TODO-03-framework-surfaces.md` and `D:\GitHub\Resolute\todo\02-repair-contract\TODO-01-repair-contract.md`: the sections, their checkpoints and their review records, which are the known information this file turns into plan files here.
- `D:\GitHub\Resolute\AGENTS.md` "The source layout": the file-per-concern layout the framework and the repair contract were given (`App`, `ToolDescriptor`, `Settings`, `Logging`, `Localization`, `Update`, `Elevation`, `Crash`, `SingleInstance`, `CommandLine`, `ui/AboutDialog`, `ui/Preferences`; `RepairItem`, `RepairRun`, `ResultList`, `RestoreRecord`, `Transcript`).
- `D:\GitHub\Resolute\docs\plans\2026-11-15-app-split.md`: the split's tracker and the rule that a moved section is marked `Moved:` where it came from.
- -> XREF: D00 T01 §10 -- the hardening policy whose traps the framework's crash section, authored in §1, must explain to the user
- -> XREF: D05 T01 §9 -- embedded dataset loader consuming §3's reference-data tooling

## Outcome

- `todo/05-framework/` and `todo/06-repair-contract/` hold validated plan files covering every open section of Resolute's two domains, with paths under `framework/`, `shared/resolute-ui/`, and `repair/` in this repository (domains `03` and `04` are owned by `03-installer/` and `04-release/`).
- The reference-data tooling builds and passes its checks from here, and a tool embeds a dataset through the SDK.
- The shared AutoIt framework reference is pinned to private `rizonesoft/Resolute-Classic` in `docs/layer-plans.md` (with no GPL copy in this MIT repository, recognizing `Resolute`'s retained `resolute_au3/` launcher specification), and `Resolute` carries none of the moved framework plans, repair-contract plans, or reference-data tooling.

**Adjacency:** all=not-applicable (this file authors plans and moves tooling and reference material; the surfaces the layers will have are declared by the plan files §1 and §2 author)

**Adjacency rationale:** The framework owns settings, logging, update and About, and the repair contract owns the result list, the transcript and undo. Those adjacency lines belong to the files this one authors, where each key gets a real owner, not to the authoring step.

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Framework plan authored from Resolute's domain 01 | -- | [x] |
| 2 | §2 | Repair contract plan authored from Resolute's domain 02 | §1 | [ ] |
| 3 | §3 | Reference-data tooling moved from Resolute | -- | [x] |
| 4 | §4 | AutoIt framework reference named | -- | [x] |

## 1. Framework Plan Authored From Resolute's Domain 01

> **Started:** 2026-12-07T03:15:00Z

The framework is every tool's startup, settings, logging, localization, update check, elevation guard, crash handler, single-instance guard, command line, About and Preferences. Its plan was written in Resolute against a tree that no longer holds tools. This section authors it here through `create-todo`, one file per subject, so each tool's plan can name the framework section it waits on. **Corrected 2026-12-07:** (1) Domain numbers `03` and `04` are already owned in this repository by `todo/03-installer/` (`D03`) and `todo/04-release/` (`D04`), so the framework domain is authored at `todo/05-framework/` (`D05`) rather than `todo/03-framework/` (and `§2` repair contract will use `todo/06-repair-contract/`). (2) Resolute's `todo/01-framework/` at HEAD (`b5a1fb77`, identical section set to `840bac79`) holds 30 sections total: 7 verified specification sections in `TODO-03-framework-surfaces.md` (`§1..§7`), 2 already-moved sections in `TODO-01-framework-core.md` (`§12` About -> `D06 T01 §17`, `§13` F1 Help -> `D06 T01 §18`), and 21 open sections (12 in `TODO-01-framework-core.md` + 9 in `TODO-02-design-system.md`). To ensure zero silent drops, `todo/05-framework/` holds three files: `TODO-01-framework-core.md` (10 core sections including the `D00 T01 §10` crash-handler hardening cases), `TODO-02-framework-surfaces.md` (4 `Surface: yes` UI sections: Standard Window/Menus/Messages, Preferences host, About dialog, and Tool UI extensions), and `TODO-03-design-system.md` (the 9 open design-system sections). All 21 open sections in Resolute's `todo/01-framework/` are marked `> **Moved:**` to their exact `D05` targets in a Resolute commit.

**Phase:** 3
**Needs:** none
**Surface:** no

**Build order:**

1. Inventory all 30 sections of Resolute's `todo/01-framework/` (7 verified in `TODO-03`, 2 prior moves in `TODO-01`, 21 open in `TODO-01`/`TODO-02`) with exact destination mapping and verified receipts in `docs/layer-plans.md`. Done when: all 30 source sections are accounted for with zero silent drops.
2. Author `todo/05-framework/INDEX.md`, `TODO-01-framework-core.md` (10 sections, including `§7` hardening-trap crash handler and four-case marker lifecycle and `§9` depending on `D02 T01 §3`), `TODO-02-framework-surfaces.md` (4 `Surface: yes` sections), and `TODO-03-design-system.md` (9 sections), wired into `todo/TODO-00-INDEX.md`. Done when: `python scripts/todo-graph.py validate`, `plan --sync`, and `plan --check` exit 0.
3. After committing the SDK destinations, mark all 21 open sections of Resolute's `todo/01-framework/` `> **Moved:**` to their exact `D05` targets in a Resolute commit, regenerating Resolute's plan. Done when: Resolute's `validate` and `plan --check` exit 0 and all 30 source IDs reconcile.

- [x] Write `docs/layer-plans.md` listing all 30 sections of Resolute's `todo/01-framework/` (at `b5a1fb77`, identical 30-section set to `840bac79`) with each title, state, and exact `D05` destination(s) (listing every split target for `D01 T01 §7` and preserving the boundary between descriptor-backed About in `D05 T02 §3` and registry-backed rows in Resolute `D06 T01 §17`), quoting Resolute's `query stats` and domain totals. Done when: all 30 source sections reconcile 1:1 with zero silent drops.
- [x] Author `todo/05-framework/TODO-01-framework-core.md` (10 sections) through `create-todo` conventions: lifecycle/`ToolDescriptor`, settings, logging, localization, update, elevation, crash/single-instance, command line, embedded dataset loader (`§9` depending on `D02 T01 §3`), and empty-folder standalone proof, with paths under `framework/` and every source obligation and conformance clause carried. Done when: `python scripts/todo-graph.py validate` exits 0. Cheaper substitute: one umbrella section named "the framework".
- [x] Give `D05 T01 §7` (crash section of `todo/05-framework/TODO-01-framework-core.md`) both hardening traps of `D00 T01 §10` as named cases: in-process handler for libc++'s trap (`0xC000001D`) and an owner-scoped next-start dirty-run marker for fast-fail (`0xC0000409` CFG and measured `-fstack-protector-strong` exit code) covering all four lifecycle scenarios (clean exit + restart, live second instance not interpreting or clearing owner's marker, forced fast-fail termination + recovery notice, subsequent clean restart). Done when: `D05 T01 §7` has dedicated micro-steps and checkpoints for both traps and all four marker cases. Cheaper substitute: handling only ordinary exceptions or clearing the marker unconditionally on startup.
- [x] Author `todo/05-framework/TODO-02-framework-surfaces.md` (4 `Surface: yes` sections: Standard Window/Menus/Log/Messages, Preferences host, descriptor-backed About dialog, and extended tool UI controls) and `todo/05-framework/TODO-03-design-system.md` (9 sections from Resolute's `TODO-02-design-system.md`), wired into `todo/05-framework/INDEX.md` and `todo/TODO-00-INDEX.md`, carrying every `D01 T03 §1` to `§7` matrix checkpoint and conformance clause. Done when: `validate` and `plan --check` exit 0 and every surface control is owned by a `D05` section.
- [x] Carry each verified specification section's evidence (`D01 T03 §1` to `§7`): record in `docs/layer-plans.md` the Resolute stamp commit (`ff812f5a`..`e5052a70`, closeout `d4361805`), spec doc path, review record path, and owning `D05` build section. Done when: all 7 verified sections name their commit, record path, and build owner.
- [x] Mark all 21 open sections of Resolute's `todo/01-framework/` (12 in `TODO-01-framework-core.md` + 9 in `TODO-02-design-system.md`) `> **Moved:**` to their exact committed `D05` targets in a Resolute commit (`7f9cedef`), preserving the 7 verified stamps and 2 prior moves (`§12`/`§13`) and running `plan --sync`, `plan --check`, and `validate` in Resolute. Done when: Resolute's `validate` and `plan --check` exit 0 and `query stats` reflects 21 newly moved sections.
- [x] Commit: `plan: the framework is planned where it will be built`

**Test checkpoint:** `python scripts/todo-graph.py validate`, `python scripts/todo-graph.py plan --check`, and `python scripts/todo-graph.py query stats` pass here with `todo/05-framework/` (23 open sections across 3 files), and Resolute's `validate`, `plan --check`, and `query stats` reconcile all 30 Domain 01 sections (7 verified, 2 prior moves, 21 newly moved to `D05`).

> **Verified:** 2026-12-07 | §1 | b56db3d5336bdd1b3178378fa42a1e48cbc7b6c2
> **Review:** `docs/reviews/d02-t01-s1.json`

## 2. Repair Contract Plan Authored From Resolute's Domain 02

The repair contract is what the repair tools share and nothing else does: the diagnose pass, the result list with per-item status, the transcript, the restore record and undo, with one log line per action. It consumes the framework, so its plan is authored after §1.

**Phase:** 4
**Needs:** none
**Surface:** no

**Build order:**

1. Author `todo/04-repair-contract/TODO-01-repair-contract.md` from Resolute's file. Done when: `validate` passes and each section names its framework dependency.

- [ ] Author `todo/04-repair-contract/TODO-01-repair-contract.md` through `create-todo`: the item shape, the run loop and pre-flight, the result list, the restore record and undo, and the transcript, with paths under `repair/` and a `Depends On` edge to the framework section each consumes. Done when: `python scripts/todo-graph.py validate` exits 0. Cheaper substitute: copying the Resolute file unchanged, whose paths and cross-references name a tree that no longer exists.
- [ ] Declare the file `frozen: true` where the restore record's format is concerned, with a `Freeze check:` in each section. Done when: `python scripts/todo-graph.py query frozen` lists the file with full coverage.
- [ ] Mark every open section of Resolute's `todo/02-repair-contract/` `Moved:` to this repository, in a Resolute commit. Done when: Resolute's `validate` exits 0.
- [ ] Commit: `plan: the repair contract is planned on top of the framework`

**Test checkpoint:** `python scripts/todo-graph.py validate` exits 0 with `todo/04-repair-contract/` present, and `python scripts/todo-graph.py query frozen` shows its coverage complete.

## 3. Reference-Data Tooling Moved From Resolute

> **Started:** 2026-12-07T04:03:30Z

Reference data (BIOS beep codes first) is authored in a database, exported to committed files and embedded per tool at build time. The embedding rule and its packer are shared build tooling, so they belong here; a tool keeps only its own exported datasets. **Corrected 2026-12-07 (plan review):** Folded all 6 findings: (P1 #1 / P2 #2) `tools/refdata/refdata.py` separates `SDK_ROOT` (`tools/refdata` -> `reskit/mysql/bin` and `server.ps1`) from consumer `REPO` (`SDK_ROOT.parent` when `SDK_ROOT.name == "sdk"`, else `Path.cwd()`, overridable via `RESOLUTE_REFDATA_REPO`) so `data/refdata/schema.sql`, `export/`, `fixtures/`, and `git -C REPO show 61d88277:data/refdata/schema.sql` resolve in the consumer checkout; (P2 #3) `tools/refdata/server.ps1` resolves `reskit/mysql` directly under `$SdkRoot` (no double `sdk/sdk/reskit/mysql`); (P2 #4) recorded first-party Rizonesoft MIT rightsholder provenance in `docs/reference-data.md` and `CHANGELOG.md` (zero third-party GPL code); (P2 #5) added `--require-nonempty <dir>` to `scripts/refdata-verify.py` (with self-tests for missing/empty required dirs) so consumer gates allow empty `export/` while requiring `fixtures/`; (P2 #6) updated live links/diagnostics in `cmake/ResoluteRefdata.cmake`, `docs/reference-data.md`, `Resolute/README.md`, `Resolute/AGENTS.md`, and `Resolute/scripts/check-all.ps1`, wired self-tests into `Resolute-SDK/scripts/check-all.ps1`, and verified both `SOURCE_DIR` override and default `CMAKE_SOURCE_DIR/data/refdata/export` embedding paths.

**Phase:** 3
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Move the packer, the format module, the authoring CLI/server scripts, the CMake rule, and the document here (updating SDK-root vs consumer-root resolution and MIT provenance) and verify all self-tests here. Done when: `refdata-embed.py --self-test`, `refdata-verify.py --self-test`, and `server.ps1 -SelfTest` pass and the SDK commit is pushed.
2. Remove the 8 moved files from `Resolute`, remove its local `ResoluteRefdata.cmake` include, repoint its `check-all.ps1` / `README.md` / `AGENTS.md`, bump `sdk.json` to the pushed SDK commit, and verify `ctest --preset debug -L refdata`, the consumer `refdata-verify.py --require-nonempty` gate (pass + missing-fixture fail), `readme-check.py`, and default-path embedding. Done when: all consumer checks pass and `git ls-files` in `Resolute` lists none of the 8 moved files.

- [x] Move `scripts/refdata-embed.py`, `tools/refdata/refdata_format.py` and `cmake/ResoluteRefdata.cmake` here, and make the rule find its packer, format module, and Python hints beside itself (`_RESOLUTE_REFDATA_SDK_DIR`) instead of under `CMAKE_SOURCE_DIR`. Done when: `resolute_embed_refdata()` configures from a consumer whose tree has no `scripts/refdata-embed.py` (both with `SOURCE_DIR` and with default `CMAKE_SOURCE_DIR/data/refdata/export`). Cheaper substitute: leaving the paths on `CMAKE_SOURCE_DIR`, which makes every tool carry a copy of the packer.
- [x] Include `ResoluteRefdata.cmake` from `cmake/ResoluteSdk.cmake`. Done when: a consumer calls `resolute_embed_refdata()` with no include of its own.
- [x] Move `tools/refdata/refdata.py`, `server.ps1`, `server.json`, `scripts/refdata-verify.py` and `docs/reference-data.md` here, separating `SDK_ROOT` (`reskit/mysql`, `server.ps1`) from consumer `REPO` (`data/refdata/*`), adding `--require-nonempty` to `refdata-verify.py`, recording Rizonesoft MIT provenance, and wiring self-tests into `scripts/check-all.ps1` and `CHANGELOG.md`. Done when: `python scripts/refdata-verify.py --self-test`, `python scripts/refdata-embed.py --self-test`, and `pwsh tools/refdata/server.ps1 -SelfTest` pass here.
- [x] Remove the 8 moved files from `Resolute`, drop its local `ResoluteRefdata.cmake` include, update `Resolute/scripts/check-all.ps1`, `README.md`, and `AGENTS.md`, and bump its `sdk.json` in one commit (`9c260b66`). Done when: `Resolute`'s `ctest --preset debug -L refdata`, `refdata-verify.py --require-nonempty` (positive + negative), `readme-check.py`, and default-path embed check pass and `git ls-files` lists none of the 8 moved files.
- [x] Commit: `refdata: the embedding rule and its tooling are the SDK's`

**Test checkpoint:** `python scripts/refdata-embed.py --self-test`, `python scripts/refdata-verify.py --self-test`, and `pwsh tools/refdata/server.ps1 -SelfTest` pass here; in `Resolute` against the bumped pin, `ctest --preset debug -L refdata --no-tests=error`, the consumer `refdata-verify.py --require-nonempty` gate (and negative missing-dir proof), `readme-check.py`, and default-path `resolute_embed_refdata()` check pass with zero moved files left in `git ls-files`.

> **Verified:** 2026-12-07 | §3 | 77309e400c5426e67d19b71a2f485f9b9bacf92b
> **Review:** `docs/reviews/d02-t01-s3.json`

## 4. AutoIt Framework Reference Named

> **Started:** 2026-12-07T03:51:00Z

Every ported tool is measured against its AutoIt original, and every original includes the shared AutoIt framework: `ReBar`, the shared includes and the shared resources. Each port carries its own tool's source under `reference/au3/`; the shared part lives once. It was to be copied here. The operator decided otherwise on 2026-11-16: this repository is public and MIT, and the AutoIt tree is GPL with four community includes of unknown licence, so the whole AutoIt suite went to the private `rizonesoft/Resolute-Classic` (`D:\GitHub\Resolute-Classic`), byte for byte for all imported files from Resolute at `8fca9fbf` (excluding `SDK/Signing/`), and no copy is kept here. Resolute keeps the launcher's and the framework's AutoIt source under `resolute_au3/` as its own specification. **Corrected 2026-12-07 (plan review):** Folded all 3 findings: (P2) updated Goal, Outcome, and §4 Implementation Order Deliverable so closeout requires the pinned `Resolute-Classic` reference rather than `reference/au3-sdk/`; (P2) recorded all 6 historical `SDK/Signing/` basenames and file types from git tree metadata (`8fca9fbf`, without opening content), qualified "byte-for-byte" as applying to imported files, and required read-back of the GPL prohibition and never-sign rule in Section 2; (P3) reformatted `docs/layer-plans.md` tables to `<= 120` chars per row (closing `D02 T01 §1` Reconciliation 1 P3) while verifying all 30 source-to-SDK mappings and all 17 exact review filenames are preserved 1:1.

**Phase:** 3
**Needs:** none
**Surface:** no

**Build order:**

1. Record in `docs/layer-plans.md` where the AutoIt framework reference is read, its citation form, the licence rule, and the historical `SDK/Signing/` file names/types, and verify all Markdown table rows in `docs/layer-plans.md` stay `<= 120` chars while preserving all 30 mappings and 17 exact review filenames. Done when: `docs/layer-plans.md` passes read-back and table-width/preservation checks, and `validate` plus `plan --check` exit 0.

- [x] Record in `docs/layer-plans.md` where the shared AutoIt framework is read: `SDK/Includes/`, `SDK/UDF/`, `SDK/Templates/`, `SDK/Resources/` and `SDK/Concrete/ReBar/` of `rizonesoft/Resolute-Classic` (`e507a90`, initial import `a604382` byte-for-byte for imported files from `8fca9fbf`), cited as `Resolute-Classic@<commit>:<path>:<line>`, and explain why no copy exists here (recognizing `Resolute`'s retained `resolute_au3/`). Done when: the file names the repository, five folders, citation form, and rationale. Cheaper substitute: a sentence in a commit message, which a later session cannot find.
- [x] State the licence rule beside it: read AutoIt source for behavioral specification only, never port line by line where a community include's licence is unknown (`CompInfo.au3`, `FFLabels.au3`, `GUICtrlFFLabel.au3`, `SSLG.au3`), and copy nothing GPL into this MIT repository. Done when: direct read-back of Section 2 confirms the four includes, the no-line-by-line rule, and the GPL prohibition.
- [x] Record that `SDK/Signing/` is in neither repository's working tree (omitted from `Resolute-Classic` and removed from `Resolute` on 2026-11-16, still visible in `Resolute`'s public history), naming all six historical files strictly by name and type (`Rizonesoft(test).cer`, `Rizonesoft(test).pfx`, `Signing.ini`, `certmgr.msc.lnk`, `create.cmd`, `sign.cmd`, never content) and stating nothing is ever signed with that certificate. Also reformat `docs/layer-plans.md` tables to `<= 120` chars/row preserving all 30 source mappings and all 17 exact review filenames (`D02 T01 §1` P3). Done when: direct read-back confirms the signing rule and Python checks confirm max table row `<= 120`, 30 mappings, and 17 exact filenames.
- [x] Commit: `reference: where the AutoIt framework is read, and why it is not copied here`

**Test checkpoint:** `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check` exit 0, direct read-back of `docs/layer-plans.md` Section 2 confirms `Resolute-Classic`, all five folders, the citation form, the four includes, the GPL prohibition, all six `SDK/Signing/` file names/types, and the never-sign rule, and automated checks confirm every Markdown table row in `docs/layer-plans.md` is `<= 120` chars with all 30 source mappings and 17 exact review filenames preserved.

> **Verified:** 2026-12-07 | §4 | edde1a92ea3c5888514f274e777690961fb35c1b
> **Review:** `docs/reviews/d02-t01-s4.json`

## Verification

- `todo/05-framework/` and `todo/06-repair-contract/` validate and own every open section Resolute's two domains had, the reference-data self-tests pass here, `docs/layer-plans.md` pins the AutoIt framework reference to `rizonesoft/Resolute-Classic` (recognizing `Resolute`'s retained `resolute_au3/` launcher specification), and Resolute carries none of the moved framework plans, repair-contract plans, or reference-data tooling.
- `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check` pass.
