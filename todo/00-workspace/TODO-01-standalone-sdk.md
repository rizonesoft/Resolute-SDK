---
schema_version: 1
id: sdk-standalone
domain: 00-workspace
status: active
title: "TODO-01 -- The SDK builds, tests and gates itself"
---

# TODO-01 -- The SDK builds, tests and gates itself

> **Goal:** A clone of Resolute-SDK builds its two libraries, runs their tests and passes its own gates with one command each, on a developer machine and on GitHub, so a change to shared code is proven here before any tool takes it by bumping its pin.

> **Current state:** Measured 2026-11-15. The SDK was extracted from `rizonesoft/Resolute` at `0651c202` that day. It holds `shared/resolute-ui/` (11 sources), `shared/lucide/`, `cmake/ResoluteSdk.cmake` with the platform, link, job-pool and warning policies, `toolchain.json`, `scripts/bootstrap.ps1`, `scripts/cpp-env.ps1` and `scripts/toolchain-latest.ps1`. It has no root `CMakeLists.txt`, no presets, no build script, no tests and no CI: the libraries are compiled only as part of a consumer, and the UI library's Catch2 suite (131 cases) still lives in Resolute's `tests/` and runs there against `sdk/`. `pwsh scripts/toolchain-latest.ps1` reports llvm-mingw `20260908` and CMake `4.4.3` behind upstream. `.conclave/lsp.json` names `clangd` and resolves the one Visual Studio installed, not the pinned one in `reskit/`.

## Inputs

- `cmake/ResoluteSdk.cmake` and the four policy files it includes: what a root project must apply to itself exactly as a consumer does.
- `D:\GitHub\Resolute\tests\` at `840bac79`: the Catch2 suite, its fixtures, goldens and focus guard, and `D:\GitHub\Resolute\scripts\check-all.ps1`, `build.ps1` and `tidy-ratchet.py`: the proven shapes this file adapts instead of inventing.
- `DESIGN.md` section 15 and `brand/build.py`: the asset check §7 wires into the gates.
- -> XREF: D01 T01 §3 -- the goldens that file re-captures run in the suite §3 moves here
- -> XREF: D02 T01 §1 -- the framework plan that section authors owns the crash handler that explains a hardening trap (§10) to the user
- -> XREF: D04 T01 §13 -- moves the presets of §1 to `Obj/` and wires the `VERSION` check into the gate script of §4

## Outcome

- `pwsh scripts/build.ps1 -Config Debug` and `-Config Release` build both libraries and the test executable from a clean clone, and `ctest --preset debug` passes.
- `pwsh scripts/check-all.ps1` runs every gate and prints one line per gate; the `gates` workflow runs it on every push and is green.
- The language servers use the pinned clangd, the toolchain pins are current or their lag is a recorded decision, and a breaking change is announced where a consumer bumping its pin will read it.

**Adjacency:** all=not-applicable (a library repository's build, test and gate tooling: it holds no records a user lists, exports, is notified of or reverses)

**Adjacency rationale:** Everything here is developer tooling around two static libraries. The surfaces a user meets are drawn by the tools that consume the SDK, and each tool's own plan owns its adjacency.

## Implementation Order

| Order | Section | Deliverable | Depends On | Status |
| ----- | ------- | ----------- | ---------- | ------ |
| 1 | §1 | Root CMake project and presets | -- | [x] |
| 2 | §2 | Build script for the SDK | §1 | [x] |
| 3 | §3 | UI test suite moved from Resolute | §2 | [x] |
| 4 | §4 | Gate script and CI workflow | §3 | [x] |
| 5 | §5 | Language servers on the pinned clangd | §1 | [ ] |
| 6 | §6 | Toolchain pin currency decision | -- | [ ] |
| 7 | §7 | Brand asset check in the gates | §4 | [ ] |
| 8 | §8 | Changelog and breaking-change rule | -- | [x] |
| 9 | §9 | Conformance and smoke checks for any tool | §4 | [ ] |
| 10 | §10 | Memory-safety hardening policy for every build | §8, §9 | [ ] |
| 11 | §11 | AddressSanitizer preset and instrumentation probe | §10 | [ ] |
| 12 | §12 | Preserve caller ErrorActionPreference in README | §1 | [ ] |

## 1. Root CMake Project and Presets
> **Started:** 2026-11-30T10:52Z

**Corrected 2026-11-30:** re-planned with `todo-graph.py replan`; the build first began at 2026-11-30T10:07:00Z; its review chain is kept as `docs/reviews/00-workspace/D00-T01-s1-chain1.md`. Item 2 and the checkpoint were updated to state the measured Clang 23 `-flto=thin` bitcode constraint: upstream Clang writes the raw input path into the non-emitted LLVM IR header lines (`; ModuleID =` and `source_filename =`) regardless of `-ffile-prefix-map`, `-ffile-compilation-dir`, or `-Xclang -main-file-name`, and never emits those lines into lowered native COFF `.o` objects or shipped PE `.exe` executables; therefore the no-root-leaked guarantee is verified across the LLVM IR body outside those two header lines, the lowered native COFF `.o`, and the linked Release `.exe`.

The SDK is configured today only from inside a consumer. This section gives it a root project that applies its own policies to itself through the same include a consumer uses, so the SDK never builds under rules its consumers do not get. It must not change what `cmake/ResoluteSdk.cmake` gives a consumer. **Corrected 2026-11-30:** `cmake/ResoluteLinkPolicy.cmake` lines 58-62 already include the standalone guard `if(NOT _resolute_sdk_root STREQUAL "${CMAKE_SOURCE_DIR}")`; item 2 confirms it handles canonical Windows paths (e.g. drive-letter case/symlinks) and proves the Release object's embedded paths via `llvm-strings`. **Corrected 2026-11-30 (plan review):** Applied all 8 findings: ordered root `CMakeLists.txt` (`cmake_minimum_required(VERSION 3.25)`) and `CMakePresets.json` before configuring (with `pwsh scripts/bootstrap.ps1` for clean clones), pinned Ninja/clang/windres/sccache/build-type/`CMAKE_EXPORT_COMPILE_COMMANDS`/separate `build/deps/{debug,release}` in presets, used `--build --preset` and `ctest --preset <name> -N` checks, added canonical Windows path guard + `__FILE__` standalone & consumer probes for `ResoluteLinkPolicy.cmake`, replaced regex path-prefix matching with literal `cmake_path(IS_PREFIX ...)` in `ResoluteWarnings.cmake` (tested in a parenthesized directory), and updated `README.md`.

**Phase:** 1
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write root `CMakeLists.txt` (`cmake_minimum_required(VERSION 3.25)`, `project(ResoluteSDK LANGUAGES CXX)`, `include(cmake/ResoluteSdk.cmake)`, `resolute_sdk_add_libraries()`, `enable_testing()`, and `resolute_assert_warnings_complete()` last) and `CMakePresets.json` (`debug` and `release` configure, build, and test presets naming the pinned tools under `reskit/`, after `pwsh scripts/bootstrap.ps1` on a clean clone). Done when: `reskit\cmake\bin\cmake.exe --preset debug` and `--preset release` configure cleanly with no warning.
2. Harden `cmake/ResoluteLinkPolicy.cmake` for canonical Windows path comparison and `cmake/ResoluteWarnings.cmake` for literal `FETCHCONTENT_BASE_DIR` containment, then verify both builds, archives, compile databases, `ctest -N`, probes, and `README.md`. Done when: every checklist item passes its observable check.

- [x] Write the root `CMakeLists.txt` with `cmake_minimum_required(VERSION 3.25)`, `project(ResoluteSDK LANGUAGES CXX)`, `include(cmake/ResoluteSdk.cmake)`, `resolute_sdk_add_libraries()`, `enable_testing()`, and `resolute_assert_warnings_complete()` last. Done when: `reskit\cmake\bin\cmake.exe --preset debug` and `--build --preset debug` exit 0, produce `libResoluteUI_static.a`, `libLucide_static.a`, and top-level `CTestTestfile.cmake` under `build/debug/` (and omitting `enable_testing()` omits `CTestTestfile.cmake`, covered by `scripts/tests/test_cmake_policies.py`). Cheaper substitute: re-declaring the standard, definitions or link flags in the root file, or omitting `cmake_minimum_required(VERSION 3.25)`.
- [x] Harden the two-root file-prefix map in `cmake/ResoluteLinkPolicy.cmake` using canonical path comparison (`file(REAL_PATH ...)` with Windows case-folded `STREQUAL`, since `cmake_path(COMPARE ...)` is case-sensitive on Windows) and refuse paths containing `=`. Done when: real Release (`-flto=thin`) fixtures in `scripts/tests/test_cmake_policies.py` prove all five exact `__FILE__` mappings (ordinary standalone, Windows junction standalone, sibling consumer + SDK, and nested `<consumer>/sdk` overlapping prefix-map consumer + SDK) with zero checkout-root leakage across the LLVM IR body (excluding upstream Clang 23's non-emitted `; ModuleID =` and `source_filename =` header lines), the lowered native COFF `.o` (`clang++ -x ir -c`), and the linked Release `.exe`; a path containing `=` fails configure clearly; and the Resolute launcher Debug build + Catch2 suite pass against this checkout (`AGENTS.md`). Cheaper substitute: checking only that the build passes or testing only a sibling consumer without the nested `<consumer>/sdk` layout.
- [x] Write `CMakePresets.json` with `debug` and `release` configure, build, and test presets specifying the `Ninja` generator, explicit `CMAKE_BUILD_TYPE` (`Debug` / `Release`), `CMAKE_EXPORT_COMPILE_COMMANDS=ON`, `${sourceDir}/reskit/` paths for `CMAKE_C_COMPILER`, `CMAKE_CXX_COMPILER`, `CMAKE_RC_COMPILER`, `CMAKE_MAKE_PROGRAM`, `CMAKE_C_COMPILER_LAUNCHER` and `CMAKE_CXX_COMPILER_LAUNCHER` (sccache), and separate `FETCHCONTENT_BASE_DIR` directories (`${sourceDir}/build/deps/debug` and `${sourceDir}/build/deps/release`) with `FETCHCONTENT_UPDATES_DISCONNECTED=ON`. Done when: `cmake --preset debug`, `--build --preset debug`, `--preset release`, `--build --preset release`, and `--build --preset debug` again succeed without cleaning in between; `scripts/tests/test_cmake_policies.py` reads back resolved compilers, windres, ninja, sccache launchers (and `build.ninja` compile rules invoking sccache), separate `FETCHCONTENT_BASE_DIR`, `FETCHCONTENT_UPDATES_DISCONNECTED=ON`, `CMAKE_EXPORT_COMPILE_COMMANDS=ON`, Release-only `-flto=thin`, and top-level `CTestTestfile.cmake` in both trees with zero skipped tests on Windows (failing by missing tool name if any `reskit/` tool is absent) and uses `FETCHCONTENT_SOURCE_DIR_LUNASVG` for the offline `ENV{CMAKE_BUILD_TYPE}` test; and `ctest --preset debug -N` and `--preset release -N` exit 0. Cheaper substitute: relying on tools on `PATH`, sharing one `build/deps/` directory across configs, or omitting `CMAKE_EXPORT_COMPILE_COMMANDS`.
- [x] Replace the regex `MATCHES "^${_fc_base}/"` check in `cmake/ResoluteWarnings.cmake` with a literal path-containment check (`cmake_path(IS_PREFIX _fc_base "${_fc_sub}" NORMALIZE _is_dep)`) and verify `resolute_assert_warnings_complete()`. Done when: configuring from a parenthesized directory path (e.g. `Resolute (SDK)`) exempts fetched `lunasvg` while removing `resolute_set_warnings(Lucide_static)` makes configure fail naming `Lucide_static`, then it is restored. Cheaper substitute: keeping regex matching or testing only in a plain directory path.
- [x] Update `README.md` with the bootstrap (`pwsh scripts/bootstrap.ps1`), standalone configure/build preset commands, and exact launcher verification commands (`RESOLUTE_SDK_DIR`, `pwsh scripts/build.ps1 -All -Config Debug`, and Catch2 run matching `AGENTS.md`) until `§3` moves the tests. Done when: `README.md` documents both the standalone presets and the launcher test commands matching `AGENTS.md`.
- [x] Commit: `build: a root project that applies the SDK's own policies to itself`

**Test checkpoint:** From an empty `build/`, `reskit\cmake\bin\cmake.exe --preset debug`, `--build --preset debug`, `--preset release`, `--build --preset release`, and `--build --preset debug` exit 0 with 0 configure warnings, both archives (`libResoluteUI_static.a`, `libLucide_static.a`), `compile_commands.json` (with Release-only `-flto=thin`), and top-level `CTestTestfile.cmake` exist in both trees, `reskit\cmake\bin\ctest.exe --preset debug -N` and `--preset release -N` exit 0, `python -m unittest scripts.tests.test_cmake_policies -v` exits 0 with 0 skips covering standalone, junction, sibling consumer, and nested `<consumer>/sdk` Release (`-flto=thin`) probes, preset cache/sccache/`CTestTestfile.cmake` read-backs, offline `FETCHCONTENT_SOURCE_DIR_LUNASVG` `ENV{CMAKE_BUILD_TYPE}` check, `=` refusal, parenthesized and `_deps` warning audits, and Job Object teardown, and in `D:\GitHub\Resolute` with `sdk/` linked to this checkout `pwsh scripts/build.ps1 -All -Config Debug` and its Catch2 suite pass.

> **Verified:** 2026-11-30 | §1 | f0e29bf148d03ad6fa731c7b1999362d1cc9d5a4
> **Review:** `docs/reviews/d00-t01-s1.json`

## 2. Build Script for the SDK
> **Started:** 2026-11-30T11:42:00Z

One command builds the SDK, as `scripts/build.ps1` does in Resolute, with the same output discipline: a bounded excerpt on failure and the full log in scratch. It must rebuild a tree made at another path or naming a tool that is gone, which Resolute's script learned twice. **Corrected 2026-11-30 (plan review):** Applied all 7 findings: moved full logs from `build/logs/` to scratch (`R:\scratch\resolute-sdk-build-logs` when present, else temp, overridable via `-LogDir`) per `AGENTS.md`; required strict repository-local `reskit/` presence + `toolchain.json` version/stamp pin validation (never accepting `PATH` copies, advising `bootstrap.ps1` / `bootstrap.ps1 -Replace`) before cleanup or configure; scoped stale-tree cleanup to the stale configuration and its matching `build/deps/<preset>` while preserving healthy sibling configs and `build/sccache`; verified clean empty-tree builds for default (`Release`), `-Config Debug`, and `-Config Release`, invalid `-Config` refusal, separate configure and compile failure handling (no `OK` over stale archives, nonzero exit, >25-line log vs 25-line console truncation proof); and documented `scripts/build.ps1` in `README.md`.

**Phase:** 1
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `scripts/build.ps1` with `-Config Debug|Release` (default `Release`), strict `Assert-Toolchain` validating `reskit/` files and `toolchain.json` pins/stamps, per-configuration stale-tree cleanup (`Get-MovedBuildTrees` / `Reset-MovedBuildTrees`), scratch logging with 25-line failure excerpts, and per-target archive verification. Done when: clean-tree builds for default (`Release`), `-Config Debug`, and `-Config Release` succeed and report both targets `OK`.
2. Cover toolchain/pin validation, cross-configuration stale cleanup, configure/compile failure exit codes and log truncation, and default/invalid CLI behavior in `scripts/tests/test_build.py`, and document `scripts/build.ps1` in `README.md`. Done when: `python -m unittest scripts.tests.test_build -v` passes with zero skips and all negative proofs hold.

- [x] Write `scripts/build.ps1` with `-Config Debug|Release` (default `Release`), `-ResetMovedTrees`, and test hooks (`-RepoRoot`, `-LogDir`), plus strict `Assert-Toolchain` checking every preset tool under `reskit/` (`cmake.exe`, `ninja.exe`, `clang.exe`, `clang++.exe`, `llvm-windres.exe`, `sccache.exe`, `python.exe`) and every `toolchain.json` version/stamp pin without falling back to `PATH`, reporting all missing or off-pin components with `pwsh scripts/bootstrap.ps1` and `pwsh scripts/bootstrap.ps1 -Replace` and exiting 1 before cleanup or configure. Done when: tests prove multiple missing tools, an off-pin version/stamp, and a `PATH`-only tool with its `reskit/` copy absent all exit 1 before touching `build/`, naming the missing/off-pin `reskit\` path and remedy. Cheaper substitute: checking only file existence, stopping at the first missing tool, or accepting a `PATH` binary.
- [x] Implement per-configuration stale-tree cleanup (`Get-MovedBuildTrees` and `Reset-MovedBuildTrees`) handling both moved `CMAKE_HOME_DIRECTORY` and missing rooted tool paths (`CMAKE_AR`, compilers, `CMAKE_MAKE_PROGRAM`, launchers), removing only the stale `build\<preset>` and its matching `build\deps\<preset>` while leaving healthy sibling configurations, their `build\deps\<other>`, and `build\sccache` intact. Done when: a combined test with stale Debug (`CMAKE_AR` missing) and healthy Release in the same run removes and rebuilds only Debug while preserving Release's tree, Release's `build\deps\release`, and `build\sccache`, printing one line explaining why Debug was cleaned. Cheaper substitute: deleting all of `build/` or all of `build/deps/` when one configuration is stale.
- [x] Write full configure/compile logs under the scratch directory (`R:\scratch\resolute-sdk-build-logs` if `R:\scratch` exists, else system temp `resolute-sdk-build-logs`, overridable via `-LogDir`; never inside the checkout) and print only the last 25 lines of tool output plus the full log path on failure; return nonzero on configure or compile failure without building after a failed configure and without printing `OK` for any target even if a prior archive exists. Done when: separate configure-failure and compile-failure (>25 diagnostic lines) tests prove nonzero exit, no build after failed configure, no `OK` over pre-existing archives, full log containing first and last lines, and console containing only the final 25 lines and log path, while passing builds print one `OK` line per target (`ResoluteUI_static`, `Lucide_static`) after verifying both archives in the requested tree. Cheaper substitute: writing logs into `build/logs/` inside the repo, dumping unbounded compiler output, or reporting `OK` without checking build exit code and fresh archives.
- [x] Add `scripts/tests/test_build.py` covering default (`Release`) and explicit `Debug`/`Release` builds from empty config trees (reading back `CMAKE_BUILD_TYPE` and verifying both archives and untouched sibling tree), invalid `-Config` refusal naming accepted values before touching `build/`, strict `Assert-Toolchain` cases, combined stale+healthy cleanup + untouched tree, and configure/compile failure exit codes and log truncation. Done when: `python -m unittest scripts.tests.test_build -v` passes with zero skips and fails when stale cleanup is disabled.
- [x] Document `pwsh scripts/build.ps1` (default `Release`, `-Config Debug`, bootstrap prerequisite, and scratch log reporting on failure) in `README.md`, keeping the launcher verification block separate. Done when: `README.md` documents the standalone build script accurately alongside the launcher verification block.
- [x] Commit: `build: one command builds the SDK in either configuration`

**Test checkpoint:** Starting from empty `build/debug` and `build/release` trees, `pwsh scripts/build.ps1` (default `Release`), `pwsh scripts/build.ps1 -Config Debug`, and `pwsh scripts/build.ps1 -Config Release` each exit 0 producing both `libResoluteUI_static.a` and `libLucide_static.a` in the requested tree with matching `CMAKE_BUILD_TYPE` and leaving the sibling tree untouched; invalid `-Config` exits nonzero; and `python -m unittest scripts.tests.test_build -v` passes with zero skips covering strict `reskit/` pin checks, combined stale+healthy cleanup, untouched tree preservation, and configure/compile failure log truncation.

> **Verified:** 2026-11-30 | §2 | a35fe9fa2a1c4289e3830b17fdd02f7b7f3d6150
> **Review:** `docs/reviews/d00-t01-s2.json`

## 3. UI Test Suite Moved From Resolute
> **Started:** 2026-11-30T14:00Z

**Corrected 2026-11-30:** re-planned with `todo-graph.py replan`; the build first began at 2026-11-30T12:36:00Z; its review chain is kept as `docs/reviews/00-workspace/D00-T01-s3-chain1.md`.
> **Night-owed:** none

The UI library's tests exercise SDK code and live in the launcher's repository, so a change here is proven only after a consumer bumps its pin. This section moves the suite that tests the library to the SDK and leaves in Resolute only what tests the launcher. Nothing is copied: a case lives in one repository. **Corrected 2026-11-30:** Verified against `Resolute@f1de0f46`: `D:\GitHub\Resolute\tests\` holds 87 files and 151 `TEST_CASE`s (up from 131 at `840bac79`), including two mixed files (`sdk_safety_audit_test.cpp`: 8 SDK + 1 launcher; `ui_headful_test.cpp`: 4 UI + 1 adopted-flasher + 5 launcher capture/pair). **Corrected 2026-11-30 (plan review):** Folded all 9 findings: document sole-author MIT licence provenance (`Derick Payne / Rizonesoft` across 100% of `Resolute/tests/` commits, zero third-party GPL code, Catch2 fetched BSL-1.0, goldens rendered from MIT `ResoluteUI` + ISC `Lucide`) in `docs/tests-move.md` before pushing; add `sdk/tests` to `Resolute/scripts/tidy-ratchet.py`'s `input_manifest()` with self-test proof; keep launcher icon-manifest coverage in Resolute via shared `sdk/tests/icon_manifest_audit.h` plus Resolute's launcher-only `icon_manifest.txt` and `launcher_icon_manifest_test.cpp`; extract shared child-process/job helpers (`Child`, `CaseJob`, `StartInJob`, `WaitOrStandDown`) to `sdk/tests/headful_helpers.h` and execute both headful suites (reporting pass vs fence/hardware skips, preserving `RESOLUTE_HEADFUL=visible`, `SKIP_RETURN_CODE 4`, and exit 5 on focus violation); run `pwsh scripts/sdk.ps1 -Check` in Resolute against the pushed SDK pin before building/testing Resolute; keep offline tests strictly network-free (`RESOLUTE_BUILD_TESTS=OFF` in library-only fixtures plus a separate tests-enabled offline fixture with both `lunasvg` and `Catch2` overrides); verify exact case-name and headful-label union against `Resolute@f1de0f46`; record the temporary sanitizer-coverage boundary (`D00 T01 §11` restores SDK sanitizer runs) in `docs/tests-move.md` and `Resolute/scripts/test-sanitizer.ps1`; place `add_subdirectory(tests)` before `resolute_assert_warnings_complete()` with `resolute_set_warnings(...)` on `resolute_tests`, `resolute_focus_hook`, and `resolute_flasher`; and update `README.md` and `CHANGELOG.md`. **Corrected 2026-11-30 (Chain 2 plan review):** Folded all 7 findings: (1) SDK headful cases run green (`> **Night-owed:** none`), while daytime-fenced launcher headful skips are stamped into `D:\GitHub\Resolute\todo\00-workspace\TODO-04-self-correction.md` (`D00 T04 §50`, verified by `python D:\GitHub\Resolute\scripts\todo-graph.py query night-debt` returning 5 open entries) so `\Resolute\Nightly` (`D:\GitHub\Resolute\tools\nightly.ps1`, daily `02:05` and 10-minute idle) collects each owed case against the named launcher commit and records `> **Night-verified:**` lines in `build/nightly/<run-id>/report.md`; (2) default runs execute in golden comparison mode with `RESOLUTE_UPDATE_GOLDENS` unset and verify all 48 `tests/golden/*.png` files stay SHA-256 identical to `Resolute@f1de0f46`; (3) compare all 17 unchanged moved test files byte-for-byte against `Resolute@f1de0f46` and compare assertion and helper counts across both split files; (4) prove `tests/main.cpp` exit-5 override on both pass (`0 -> 5`) and skip (`4 -> 5`) paths through CTest (`SKIP_RETURN_CODE 4`) in `scripts/tests/test_cmake_policies.py` without taking desktop focus; (5) verify launcher production `gates.yml` CI green on the bumped commit plus `pwsh scripts/test-sanitizer.ps1`; (6) run `pwsh scripts/sdk.ps1` before `pwsh scripts/sdk.ps1 -Check` (verifying a linked checkout's target is already at the named commit); and (7) name the exact `D:\GitHub\Resolute\scripts\fence-debt.py --audit <audit> --log <log> [--stamp --candidate <sha>]` invocations per repo.

**Phase:** 1
**Needs:** windows-host, display-session
**Surface:** no

**Build order:**

1. Classify every file under `D:\GitHub\Resolute\tests\` (87 files, 151 cases at `f1de0f46`), verify MIT licence provenance, and record the sanitizer transition boundary in `docs/tests-move.md`. Done when: each file has one home, case count, and reason, and authorship/licence provenance is documented.
2. Move the library and shared harness files (113 cases, plus `headful_helpers.h` and `icon_manifest_audit.h`) to `tests/` here with `tests/CMakeLists.txt` (before `resolute_assert_warnings_complete()`), `headful`/`headful-visible` presets, `tests/focus-audit.md`, `README.md`, and `CHANGELOG.md`, keeping offline script tests strictly network-free. Done when: `ctest --preset debug`, `--preset release`, and `--preset headful` pass/reconcile here.
3. Push the SDK commit, then in one Resolute commit remove moved files, split launcher cases (`launcher_wndproc_test.cpp`, `launcher_headful_test.cpp`, `launcher_icon_manifest_test.cpp`), consume shared harness from `sdk/tests/`, add `sdk/tests` to `tidy-ratchet.py`'s `input_manifest()`, update `focus-audit.md`, `gates.yml`, `test-sanitizer.ps1`, and `.tidy-baseline`, and bump `sdk.json`. Done when: `sdk.ps1 -Check` and both suites pass and exact case-name + headful-label union matches `Resolute@f1de0f46` with zero overlap.

- [x] Write `docs/tests-move.md` classifying every one of the 87 files under Resolute's `tests/` (151 cases at `f1de0f46`) as SDK library/harness or launcher (including splits of `sdk_safety_audit_test.cpp` and `ui_headful_test.cpp`, plus `house_style_test.cpp` for `D01 T01 §4` and `refdata_embed_test.cpp` + `helpers/refdata_blob.h` for `D02 T01 §3`), documenting the sole-author MIT licence provenance (verifying `git log --format="%an <%ae>" HEAD -- tests/` returns solely Derick Payne / Rizonesoft, zero third-party GPL code, BSL-1.0 fetched Catch2, and goldens rendered from MIT `ResoluteUI` + ISC `Lucide`), and recording the temporary sanitizer coverage scope until `D00 T01 §11`. Done when: every file is listed once with its home, case count, reason, and licence provenance. Cheaper substitute: moving everything or omitting licence provenance.
- [x] Add `tests/CMakeLists.txt` (wired from root `CMakeLists.txt` via `option(RESOLUTE_BUILD_TESTS ... ON)` before `resolute_assert_warnings_complete()`, registering `resolute_set_warnings` on `resolute_tests`, `resolute_focus_hook`, and `resolute_flasher`) with Catch2 pinned to `317ac1ed4c0bb6e6b91eafc817e05c488feffcb3` (`v3.16.0`), `SKIP_RETURN_CODE 4`, and exit 5 on focus violation in `main.cpp` (proven on both pass `0 -> 5` and skip `4 -> 5` paths through CTest in `scripts/tests/test_cmake_policies.py` without taking desktop focus); move the 113 SDK/harness cases, `fixtures/`, `parity/`, `golden/`, `focus_guard.*`, `fence.*`, `focus_hook/`, `helpers/flasher.cpp`, `ui_host.h`, `main.cpp`, `tests/README.md`, and extract shared `tests/headful_helpers.h` and `tests/icon_manifest_audit.h`; keep `scripts/tests/test_cmake_policies.py` and `scripts/tests/test_build.py` strictly offline (explicit `RESOLUTE_BUILD_TESTS=OFF` in library-only fixtures, unconditional HTTPS refusal, plus a tests-enabled offline fixture with both `lunasvg` and `Catch2` overrides); update `README.md` and `CHANGELOG.md`. Done when: `reskit\cmake\bin\ctest.exe --preset debug` and `--preset release` run all 108 default moved cases in golden comparison mode (`RESOLUTE_UPDATE_GOLDENS` unset) and pass with all 48 `tests/golden/*.png` files SHA-256 identical to `Resolute@f1de0f46`, all 17 unchanged moved test files match `Resolute@f1de0f46` and split files preserve all assertions and helpers, and both Python test suites pass offline. Cheaper substitute: copying files without removing originals, running in golden-update mode, or letting offline tests fall back to the network.
- [x] Repoint the moved `tests/icon_manifest.txt` and `tests/icon_manifest_test.cpp` (using shared `tests/icon_manifest_audit.h`) from `sdk/shared/` to `shared/` (scanning `shared/resolute-ui/include` and `shared/resolute-ui/src`), and keep both-direction launcher icon-manifest coverage in Resolute via `Resolute/tests/launcher_icon_manifest_test.cpp` (using `sdk/tests/icon_manifest_audit.h` to verify both positive icon SVG/bitmap/referrer resolution and source-literal membership) plus Resolute's launcher-only `tests/icon_manifest.txt`. Done when: both manifest tests pass, removing one SDK referrer row fails in the SDK, and in Resolute both an unlisted literal in `Resolute/src/main.cpp` and a listed nonexistent icon row fail (all reverted after proof).
- [x] After pushing the SDK commit, remove the moved files from Resolute, split the launcher cases (`launcher_wndproc_test.cpp`, `launcher_headful_test.cpp`, `launcher_icon_manifest_test.cpp`), consume the shared harness (`focus_guard`, `fence`, `focus_hook`, `ui_host.h`, `headful_helpers.h`, `icon_manifest_audit.h`, `main.cpp`) from `${CMAKE_SOURCE_DIR}/sdk/tests/`, add `sdk/tests` to `Resolute/scripts/tidy-ratchet.py`'s `input_manifest()` (proving an edit under `sdk/tests/` invalidates stale tidy evidence), update `Resolute/tests/focus-audit.md`, `Resolute/.github/workflows/gates.yml`, `Resolute/scripts/test-sanitizer.ps1`, and `Resolute/todo/.tidy-baseline`, and bump `Resolute/sdk.json` in one Resolute commit. Done when: `pwsh scripts/sdk.ps1` (verifying any linked checkout target is already at the named commit) followed by `pwsh scripts/sdk.ps1 -Check` exits 0 against the bumped `sdk.json`, a fresh launcher configure and build runs for both Debug and Release after `-Check`, Resolute's `ctest --preset debug` and `--preset release` pass with its 34 default cases (33 retained + 1 launcher icon check), `pwsh scripts/test-sanitizer.ps1` passes 34/34, Resolute's `gates.yml` CI workflow is green on the bumped commit, `fence-inventory.py` passes on its 5 headful cases, and exact case-name, `headful`, `place:*`, unchanged-source, and split-assertion comparison of both repos matches `Resolute@f1de0f46`'s 151 cases (+1 launcher icon case) and each new `focus-audit.md` row with zero overlap.
- [x] Record the 5 SDK/guard headful and fenced cases in `tests/focus-audit.md` here, add `headful` and `headful-visible` (`RESOLUTE_HEADFUL=visible`) test presets plus `noTestsAction: error` / exclude `headful` on `debug`/`release` in `CMakePresets.json`, and execute both headful suites. Done when: `reskit\cmake\bin\ctest.exe --preset headful -N` lists exactly the 5 audited SDK headful cases with matching `place:*` tags, SDK `ctest --preset headful-visible -V` passes 5/5 green (`python D:\GitHub\Resolute\scripts\fence-debt.py --audit tests/focus-audit.md --log <sdk-log>` reports `5 green, 0 night-owed, 0 unaccounted`, `violations=0`), and Resolute's `ctest --preset headful -V` reconciles via `python D:\GitHub\Resolute\scripts\fence-debt.py --audit D:\GitHub\Resolute\tests\focus-audit.md --log <resolute-log> --stamp --candidate <resolute-sha>` with any daytime-fenced skips recorded on `D:\GitHub\Resolute\todo\00-workspace\TODO-04-self-correction.md` (`D00 T04 §50`, verified by `python D:\GitHub\Resolute\scripts\todo-graph.py query night-debt`) for collection by `\Resolute\Nightly` (`D:\GitHub\Resolute\tools\nightly.ps1`, writing `> **Night-verified:**` to `build/nightly/<run-id>/report.md`).
- [x] Commit: `tests: the UI library's suite lives with the library`

**Test checkpoint:** With `RESOLUTE_UPDATE_GOLDENS` unset, `reskit\cmake\bin\ctest.exe --preset debug` and `--preset release` pass here (108 default cases) and all 48 `tests/golden/*.png` files stay SHA-256 identical to `Resolute@f1de0f46`; `ctest --preset headful -N` lists the 5 audited SDK headful cases with matching `place:*` tags and `ctest --preset headful-visible -V` passes 5/5 green via `python D:\GitHub\Resolute\scripts\fence-debt.py --audit tests/focus-audit.md --log <sdk-log>` (`0 night-owed`, `violations=0`); `scripts/tests/test_cmake_policies.py` (including the controlled `tests/main.cpp` exit-5 override through CTest on pass and skip paths) and `scripts/tests/test_build.py` pass offline; unchanged moved files and split-file assertions match `Resolute@f1de0f46`; and after pushing and bumping `Resolute/sdk.json`, `pwsh scripts/sdk.ps1`, `pwsh scripts/sdk.ps1 -Check`, fresh Resolute Debug and Release configure + build + CTest (34 default), `pwsh scripts/test-sanitizer.ps1` (34/34), Resolute `gates.yml` CI green on the bumped commit, `tidy-ratchet.py --self-test`, `fence-inventory.py`, and `python D:\GitHub\Resolute\scripts\fence-debt.py --audit D:\GitHub\Resolute\tests\focus-audit.md --log <resolute-log> --stamp --candidate <resolute-sha>` (with daytime skips registered in `D:\GitHub\Resolute\todo\00-workspace\TODO-04-self-correction.md` `D00 T04 §50` and verified via `query night-debt` for `\Resolute\Nightly`) all pass with exact case-name, `headful`, and `place:*` union matching `Resolute@f1de0f46` (+1 launcher icon case) and zero overlap.

> **Verified:** 2026-11-30 | §3 | b60be641ad2f8e052ed203493a270b51211daf2d
> **Review:** `docs/reviews/d00-t01-s3.json`

## 4. Gate Script and CI Workflow
> **Started:** 2026-12-01T00:31Z

A push to the SDK reaches every tool that later bumps its pin, so the SDK owes the same promise Resolute makes: one command runs every gate, and GitHub runs that command on every push. **Corrected 2026-12-01:** Grounded against the SDK tree and MIT licence boundary (`AGENTS.md`): all new scripts (`scripts/check-all.ps1`, `scripts/ci-gate-summary.ps1`, `scripts/tidy-ratchet.py`) are implemented independently from scratch under this repository's MIT licence (no GPL files copied from Resolute). **Corrected 2026-12-01 (plan review):** Folded all 12 findings: (1) pass trusted comparison base (`--base`: `github.event.before` on push, `github.event.pull_request.base.sha` on PR, `HEAD~1` on dispatch) to `tidy-ratchet.py` and define first introduction explicitly via git history (`--allow-initial-baseline` refused if `todo/.tidy-baseline` ever existed before, preventing delete+reintroduce bypasses and self-approving direct pushes); (2) add `--check-only` (automatic when `CI` is set) so uncommitted baseline decreases fail CI with the expected diff instead of vanishing on ephemeral runners; (3) clear `RESOLUTE_UPDATE_GOLDENS` for CTest child processes in `check-all.ps1` and prove a render mismatch fails with the golden byte-identical even when `RESOLUTE_UPDATE_GOLDENS=1` is set in the caller shell; (4) extend `scripts/ci_status.py` with `--commit <sha>` requiring exact `headSha` match and strict `conclusion == "success"` (rejecting queued, missing, skipped, neutral, or older green runs) and printing the matching run URL; (5) test `check-all.ps1` in `scripts/tests/test_check_all.py` with exact ordered gate list, commands, pinned `reskit\cmake\bin\ctest.exe`, per-gate failure injection on every blocking gate using controlled child overrides (no recursive unittest discovery), `-SkipBuild` contract (explicitly skips build/tidy/ctest gates and reports `skipped (-SkipBuild)` separately from `ok`), and offline advisory `toolchain` exit mapping (`0 -> ok`, `1 -> behind`, `2 -> unknown` keeping confirmed lag lines, `3`/other -> blocking `FAILED`); (6) reconcile `ResoluteUI_static` and `Lucide_static` TUs in `tidy-ratchet.py` (refusing 0 TUs for either), test one real mutation in `ResoluteUI_static` (`concurrency-mt-unsafe`) and one in `Lucide_static` (`bugprone-use-after-move`) asserting each reported target, test incomplete DB/analyzer refusal without lowering baseline, manifest mutation refusal, and atomic baseline read-back; (7) build Release before initial baseline measurement and move pinned `brand/requirements.txt` (`resvg-py==0.5.0`, `pillow==13.0.0`) + CI pip installation into `§4` so `scripts/tests/test_brandkit.py` passes on clean hosted runners (leaving the `brand assets` gate itself in `§7`); (8) trigger `gates.yml` on `push` for all branches, `pull_request` targeting `main`, and `workflow_dispatch` (`prove_red`); (9) pass `-LogDir` from `check-all.ps1` into child `build.ps1` invocations (`build-debug`/`build-release`) so full build logs land in the uploaded artifact root, and execute a real `prove_red=true` dispatch verifying failed conclusion, named gate/diagnostic in job summary, and downloadable full log.

**Phase:** 1
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `brand/requirements.txt`, bootstrap/build Release, implement MIT-original `scripts/tidy-ratchet.py` for `ResoluteUI_static` and `Lucide_static`, measure and commit `todo/.tidy-baseline`, and verify `--self-test` plus one real mutation in each library. Done when: `--self-test` and ratchet pass at the measured baseline, CI `--check-only` refuses uncommitted drops, raise guard catches direct-push increases, and both library mutations fail naming their target and diagnostic.
2. Implement MIT-original `scripts/check-all.ps1` (with `-SkipBuild`, `-LogDir`, `-TidyBase`, child `-LogDir` pass-through, cleared `RESOLUTE_UPDATE_GOLDENS`, and advisory `toolchain` mapping) and `scripts/ci-gate-summary.ps1`, plus `scripts/tests/test_check_all.py`. Done when: `pwsh scripts/check-all.ps1` ends `check-all: <n> gate(s) ok` and `test_check_all.py` passes every gate, failure-injection, `-SkipBuild`, golden-guard, and advisory-mapping proof.
3. Extend `scripts/ci_status.py` with `--commit <sha>` strict `success` matching and unit tests, write `.github/workflows/gates.yml` on `windows-2025`, update `AGENTS.md`, push, and verify both the green push run and a `prove_red=true` workflow dispatch. Done when: `python scripts/ci_status.py --commit <sha>` exits 0 printing the green push run URL, and `prove_red=true` fails with named gate summary and downloadable full logs.

- [x] Write `brand/requirements.txt` pinning `resvg-py==0.5.0` and `pillow==13.0.0` (moved from `§7` so `scripts/tests/test_brandkit.py` runs on clean hosted runners) and ensure Release is built (`pwsh scripts/build.ps1 -Config Release`) before measuring the tidy baseline. Done when: `brand/requirements.txt` exists and `python -m unittest scripts.tests.test_brandkit -v` passes under the Python environment with those requirements installed.
- [x] Implement MIT-original `scripts/tidy-ratchet.py` and measure `todo/.tidy-baseline` for `ResoluteUI_static` and `Lucide_static` mapped from `build/release/compile_commands.json` (`CMakeFiles/<target>.dir/`, refusing 0 TUs for either target and excluding FetchContent dependencies) using `.clang-tidy` (`bugprone-*`, `clang-analyzer-*`, `concurrency-*`, `performance-*`, `misc-*`), with `--base <rev>` raise guard (explicit first-introduction check refusing deleted+reintroduced baselines), `--check-only` (automatic under `CI`, failing with diff on uncommitted drops), atomic rewrite-down with read-back, input-manifest integrity check, and `--self-test`. Done when: `python scripts/tidy-ratchet.py --self-test` passes (covering direct-push raise refusal, `--check-only` drop refusal + commit pass + reintroduction fail, incomplete DB/analyzer refusal without lowering baseline, manifest-change refusal, and atomic read-back), `python scripts/tidy-ratchet.py` passes at the measured baseline, and two separate scratch edits (one `concurrency-mt-unsafe` in a `ResoluteUI_static` TU and one `bugprone-use-after-move` in a `Lucide_static` TU) each fail naming the target, diagnostic, and count regression, then pass after revert. Cheaper substitute: copying GPL code from Resolute, dropping `Lucide_static`, starting baseline at zero by excluding checks, or silently lowering in CI.
- [x] Implement MIT-original `scripts/check-all.ps1` (with `-SkipBuild`, `-LogDir` defaulting to scratch outside the repo and passed through to child `build.ps1` calls as `build-debug`/`build-release`, `-TidyBase`, cleared `RESOLUTE_UPDATE_GOLDENS` for CTest children) and `scripts/ci-gate-summary.ps1`, running exact ordered gates: `build Debug`, `build Release`, `tidy ratchet`, `ratchet self-test`, `tests debug` (pinned `reskit\cmake\bin\ctest.exe`), `tests release` (pinned `reskit\cmake\bin\ctest.exe`), `graph validate`, `plan --check`, `design lint`, `reviewers pin`, `agent tiers`, `scripts unit tests`, and advisory `toolchain` (`0 -> ok`, `1 -> behind`, `2 -> unknown` keeping lag lines, `3`/other -> blocking `FAILED`), plus `scripts/tests/test_check_all.py`. Done when: `pwsh scripts/check-all.ps1` ends `check-all: 13 gate(s) ok` from any working directory with logs in scratch, and `python -m unittest scripts.tests.test_check_all -v` proves the exact gate list/commands, per-gate failure injection on every blocking gate (controlled children, no recursion), `-SkipBuild` reporting `skipped (-SkipBuild)` separately from `ok`, `RESOLUTE_UPDATE_GOLDENS=1` render mismatch failing without altering the golden, and all four `toolchain` exit mappings offline. Cheaper substitute: printing every gate's output, skipping `RESOLUTE_UPDATE_GOLDENS` guard, or folding skipped gates into `ok`.
- [x] Extend `scripts/ci_status.py` with `--commit <sha>` requiring exact `headSha` match and strict `conclusion == "success"` (never passing `skipped`, `neutral`, queued, missing, or an older green run) and printing the matching run URL, covered by `scripts/tests/test_ci_status.py`; write `.github/workflows/gates.yml` (`push` on all branches, `pull_request` targeting `main`, `workflow_dispatch` with `prove_red` boolean, per-SHA+kind concurrency with `cancel-in-progress: false`, `windows-2025`, pinned action SHAs, `fetch-depth: 0`, toolchain cache keyed on `toolchain.json`, `pwsh scripts/bootstrap.ps1`, `pip install -r brand/requirements.txt` in the test Python, weekly `build/sccache` cache, `pwsh scripts/check-all.ps1 -LogDir "$env:RUNNER_TEMP\gate-logs" -TidyBase <base>`, failure step summary via `scripts/ci-gate-summary.ps1`, and `$env:RUNNER_TEMP\gate-logs` upload on failure); and update `AGENTS.md` under "Verify with" to name `pwsh scripts/check-all.ps1` and `python scripts/ci_status.py --commit <sha>`. Done when: `python scripts/ci_status.py --commit <sha>` exits 0 naming the green push run URL, `python -m unittest scripts.tests.test_ci_status -v` passes, and a `workflow_dispatch` with `prove_red=true` fails with named gate/diagnostic in the job summary and downloadable full logs containing lines outside the 25-line tail. Cheaper substitute: unpinned actions, `main`-only push filter, shallow clone, or unverified `prove_red`.
- [x] Commit: `gates: one command runs every gate, and GitHub runs it on every push`

**Test checkpoint:** `pwsh scripts/check-all.ps1` ends `check-all: 13 gate(s) ok`, `python scripts/tidy-ratchet.py --self-test` exits 0, `python -m unittest scripts.tests.test_check_all scripts.tests.test_ci_status -v` exits 0, `python scripts/ci_status.py --commit <pushed-sha>` exits 0 printing the green `gates.yml` URL, and `prove_red=true` dispatch produces a failed run with named gate summary and downloadable full logs.

> **Verified:** 2026-12-01 | §4 | 7b8ee002b619a62614b37278c91321b9c0d966fa
> **Review:** `docs/reviews/d00-t01-s4.json`

## 5. Language Servers on the Pinned clangd

The lsp kit resolved `clangd` from Visual Studio, which is a different LLVM from the one that compiles the SDK and reports diagnostics the pinned compiler does not. **Corrected 2026-11-30:** Previously Phase 0 with no dependencies; moved to Phase 1 depending on `§1` because item 3 and the checkpoint run `lsp-diagnostics.py shared/resolute-ui/src/theme.cpp` against `build/debug/compile_commands.json` produced by `§1`.

**Phase:** 1
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Point the `clangd` entry of `.conclave/lsp.json` at `reskit/llvm-mingw/bin/clangd.exe` with the compile database under `build/debug`. Done when: `python scripts/lsp-servers.py list` shows that path.

- [ ] Set the `clangd` server in `.conclave/lsp.json` to the pinned `reskit/llvm-mingw/bin/clangd.exe`, with `--compile-commands-dir=build/debug` and the query driver for `reskit/llvm-mingw/bin/*`. Done when: `python scripts/lsp-servers.py list` prints the pinned path. Cheaper substitute: leaving the Visual Studio clangd, whose diagnostics are not the compiler's.
- [ ] Add `pyright` from the kit's preset for the Python scripts. Done when: `python scripts/lsp-servers.py list` shows both servers.
- [ ] Run `python scripts/lsp-diagnostics.py shared/resolute-ui/src/theme.cpp` after a Debug build. Done when: it returns the file's diagnostics from the pinned clangd, quoted with the server's reported version.
- [ ] Commit: `lsp: the pinned clangd and pyright, read from the build tree`

**Test checkpoint:** `python scripts/lsp-diagnostics.py shared/resolute-ui/src/theme.cpp` exits 0 and names clangd from `reskit/llvm-mingw`.

## 6. Toolchain Pin Currency Decision

`scripts/toolchain-latest.ps1` reported on 2026-11-15 that llvm-mingw `20260908` and CMake `4.4.3` are behind `20261104` and `4.5.0`. Moving a pin changes what every tool is compiled with, so it is the owner's decision and is made once, here, for the whole suite.

**Phase:** 0
**Needs:** owner-decision
**Surface:** no

**Build order:**

1. Record the owner's answer for each lagging pin in `docs/toolchain-pins.md`. Done when: each pin says bump or stay, with the date and the reason.

- [ ] Write `docs/toolchain-pins.md` listing each component, its pin, the latest release and the owner's decision. Done when: every component in `toolchain.json` has a row with a dated decision.
- [ ] Apply each bump in `toolchain.json` with its new URL and SHA-256, one commit per component. Done when: `pwsh scripts/bootstrap.ps1 -Replace` installs it and `pwsh scripts/cpp-env.ps1` reports every component at its pin. Cheaper substitute: bumping the version without re-computing the hash, which bootstrap refuses.
- [ ] Rebuild both configurations after each bump and record any new diagnostic with its disposition in `docs/toolchain-pins.md`. Done when: both builds pass and the record names each new diagnostic or says there was none.
- [ ] Commit: `toolchain: pins reviewed and recorded`

**Test checkpoint:** `pwsh scripts/cpp-env.ps1` ends "All 5 component(s) resolve at the pinned version." and `docs/toolchain-pins.md` carries a decision for every component.

## 7. Brand Asset Check in the Gates

`brand/build.py --check` fails when a tracked asset differs from what the script builds. Until a gate runs it, an asset edited by hand drifts from the identity `DESIGN.md` section 15 states.

**Phase:** 1
**Needs:** none
**Surface:** no

**Build order:**

1. Add the check to `scripts/check-all.ps1` and state the two Python packages it needs. Done when: a hand-edited asset fails the gate by name.

- [ ] Add a `brand assets` gate to `scripts/check-all.ps1` running `python brand/build.py --check`. Done when: changing one byte of `brand/readme-banner.svg` fails the gate naming that file, then it is restored. Cheaper substitute: checking only that the files exist.
- [ ] Verify `brand/requirements.txt` (`resvg_py` and `pillow`, created and installed in `.github/workflows/gates.yml` by `§4`) is used by the `brand assets` gate on GitHub from a clean runner. Done when: the `brand assets` gate passes on GitHub from a clean runner.
- [ ] Commit: `gates: the brand assets are what brand/build.py builds`

**Test checkpoint:** `python brand/build.py --check` prints "18 of 18 asset(s) current" and exits 0, and exits 1 after a one-byte change to any asset.

## 8. Changelog and Breaking-Change Rule
> **Started:** 2026-11-30T09:49:00Z

A tool takes SDK changes by bumping a commit hash, so the person bumping needs one place that says what changed between two commits and whether anything breaks. **Corrected 2026-11-30:** Clarified item 1 so "first two entries" means the two oldest chronological entries (`cae686b` extraction and `8af3cac` identity) at the bottom of the newest-first list, matching the checkpoint. **Corrected 2026-11-30 (plan review):** Expanded items 1, 2 and the checkpoint to cover all consumer-visible commits through HEAD (including `d613820`), require `CONTRIBUTING.md` to govern both compatible and breaking consumer-visible changes, and specify the two-commit hash-recording sequence (commit the change, then record its resolved commit hash in a follow-up `docs:` commit pushed together).

**Phase:** 0
**Needs:** none
**Surface:** no

**Build order:**

1. Write `CHANGELOG.md` from the extraction forward covering every consumer-visible commit through HEAD, newest first, and write `CONTRIBUTING.md` with the ongoing changelog rule (compatible and breaking changes plus the two-commit hash sequence) and link both from `AGENTS.md`. Done when: both files exist, `AGENTS.md` links them, and every consumer-visible commit hash in `CHANGELOG.md` resolves and matches git history in reverse chronological order.

- [x] Write `CHANGELOG.md` with one entry per pushed change that a consumer can observe (changes under `shared/`, `cmake/`, `toolchain.json`, `scripts/bootstrap.ps1`, `scripts/cpp-env.ps1`, `brand/`, `DESIGN.md`), newest first, each naming its resolved commit hash and marked `Breaking` when a consumer must change code or build files. Done when: `cae686b` (extraction) and `8af3cac` (identity) are the two oldest chronological entries at the bottom, and every subsequent consumer-visible commit through HEAD (including `d613820` changing `ContentView::Repaint` return type) appears in newest-first order with an accurate summary and valid commit hash. Cheaper substitute: listing only the two seed entries and omitting later public API or build changes.
- [x] Write `CONTRIBUTING.md` with the ongoing changelog rule covering both compatible and breaking consumer-visible changes: every consumer-visible change gets a `CHANGELOG.md` entry; a breaking change says `Breaking` in its commit subject and its changelog entry and states exactly what a consumer must change; and because a commit cannot contain its own SHA, the author commits the change first and records its hash in a follow-up `docs:` commit pushed together. Done when: `CONTRIBUTING.md` contains all three rules and `AGENTS.md` under "This project" links both `CHANGELOG.md` and `CONTRIBUTING.md`. Cheaper substitute: a heading-only `CONTRIBUTING.md` or a rule that omits compatible changes or the hash-recording sequence.
- [x] Commit: `docs: a changelog a consumer reads before bumping its pin`

**Test checkpoint:** `python scripts/todo-graph.py validate` exits 0, every commit hash cited in `CHANGELOG.md` resolves via `git cat-file -e <hash>^{commit}` in strict newest-first order from HEAD down to `cae686b` covering all consumer-visible commits including `d613820`, and `AGENTS.md` links both `CHANGELOG.md` and `CONTRIBUTING.md` whose text states the compatible, breaking, and two-commit hash rules.

> **Verified:** 2026-11-30 | §8 | 9c77d891cfd3f5d4006b078b820556c8b3b047e2
> **Review:** `docs/reviews/d00-t01-s8.json`

## 9. Conformance and Smoke Checks for Any Tool

Resolute's `scripts/conformance-check.py` (the profile every shipped tool is measured against) and `scripts/smoke-run.py` (start each built tool, drive it, read it back) are written around exactly two targets inside one tree: the launcher and `extensions/RegStudio`, with their self-tests naming RegStudio throughout. Every tool is now its own repository, so the checks have to work on one tool in its own tree, and they belong here, where every tool can run them from `sdk/`. Until this lands RegStudio cannot leave Resolute without turning its gates red, which is why its move stopped at steps 2 and 3 on 2026-11-16.

**Phase:** 1
**Needs:** windows-host, display-session
**Surface:** no

**Build order:**

1. Move the two checks and the profile here and make their tool list a file the consumer supplies. Done when: they run against one tool described by a `conformance.json` in the consumer.
2. Rewrite their self-tests around a fixture tool. Done when: no self-test names RegStudio or the launcher.

- [ ] Move `scripts/conformance-check.py`, `scripts/profile-check.py` and `docs/conformance-profile.md` from Resolute to the same paths here. Done when: `python scripts/profile-check.py --self-test` passes here. Cheaper substitute: copying them, which leaves two profiles.
- [ ] Replace the built-in tool table of `scripts/conformance-check.py` with a `conformance.json` read from the consumer's root: the tool's name, target, source directory, executable and shipped files. Done when: the check runs for a consumer with one tool and for Resolute with only the launcher. Cheaper substitute: adding each tool to a table here, which makes the SDK know every tool.
- [ ] Move `scripts/smoke-run.py`, `scripts/smoke_fixture.py` and `tools/elevated-smoke.ps1` here, reading the same `conformance.json`. Done when: a smoke run of one tool from its own repository starts it, drives it and writes its report.
- [ ] Rewrite the self-tests of both scripts around a fixture tool built in the test, never a real one. Done when: `git grep -n RegStudio scripts` here prints nothing and both self-tests pass, and each fails when its fixture is broken.
- [ ] Give Resolute a `conformance.json` naming the launcher alone, remove the moved scripts there and bump its `sdk.json`, in one Resolute commit. Done when: Resolute's `check-all` is green on GitHub with no RegStudio target in `todo/.tidy-baseline`.
- [ ] Finish RegStudio's move: step 1 of `docs/plans/2026-11-15-app-split.md` in Resolute for row 8, with its own `conformance.json`. Done when: `extensions/` is gone from Resolute and RegStudio's repository carries its sources.
- [ ] Commit: `gates: conformance and smoke checks that run on any one tool`

**Test checkpoint:** `python scripts/conformance-check.py --self-test` and `python scripts/smoke-run.py --self-test` pass here with no real tool named, and Resolute's `gates` workflow is green with the launcher as its only conformance target.

## 10. Memory-Safety Hardening Policy

No policy file sets a memory-safety option today: `cmake/ResoluteSdk.cmake` applies the platform, link, job-pool and warning policies and nothing else. Measured on 2026-11-16 with the pinned compiler (`reskit/llvm-mingw`, clang 23.1.1, `x86_64-w64-windows-gnu`, `-std=c++23 -O2 -static`) on probe programs outside this repository: an out-of-bounds `std::vector` read returned garbage and exited 0 in a plain build, and ended the process with exit `0xC000001D` (illegal instruction, libc++'s trap) under `-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST` with no change in executable size; `-fstack-protector-strong`, `-D_FORTIFY_SOURCE=2` and `-ftrivial-auto-var-init=zero` each built and linked statically; `-mguard=cf` set `IMAGE_DLL_CHARACTERISTICS_GUARD_CF` with 329 functions in the guard table for 1.5 KB; `-Wl,--cetcompat` was refused by the linker (`lld: error: unknown argument`) and `-Wl,-Xlink=-cetcompat` set `IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT`; address-space randomisation, high-entropy addresses and no-execute were already on. This section puts those options in one policy file every consumer gets through the include it already has. Unlike the warning policy it is applied to the whole build, fetched dependencies included, because hardening emits no diagnostics a dependency could fail on. It covers bounds and control-flow integrity only: a dangling pointer or reference is caught by §11's sanitizer in tests, never in a shipped binary. A trap ends the tool at once, so the user needs the crash handler D02 T01 §1 plans; this section must not ship a handler of its own.

**Phase:** 1
**Needs:** windows-host
**Surface:** no

**Build order:**

1. Write `cmake/ResoluteHardening.cmake` and include it from `cmake/ResoluteSdk.cmake`. Done when: every compile command in `build/release/compile_commands.json` carries the options.
2. Prove the trap with a probe under `tests/hardening/` and the image flags with `scripts/hardening-check.py`. Done when: each fails with its option removed.
3. Record what a consumer observes in `docs/hardening.md` and `CHANGELOG.md`. Done when: both name the options and the measured cost.

- [ ] Write `cmake/ResoluteHardening.cmake` with the same once-only guard as `cmake/ResoluteLinkPolicy.cmake`, applying in the includer's directory scope `add_compile_definitions(_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)` and `add_compile_options(-fstack-protector-strong -ftrivial-auto-var-init=zero -mguard=cf)`, with `add_link_options(-mguard=cf)`. Done when: `reskit\cmake\bin\cmake.exe --preset release` exits 0 and `build/release/compile_commands.json` shows all four on a `shared/lucide` source. Cheaper substitute: a per-target function on the shape of `resolute_set_warnings`, which leaves every fetched dependency unhardened.
- [ ] Add `_FORTIFY_SOURCE=2` for the Release configuration only, through a `$<CONFIG:Release>` generator expression in `cmake/ResoluteHardening.cmake`, because it was measured at `-O2` only. Done when: the Release compile commands carry it, the Debug ones do not, and both configurations build with no new diagnostic.
- [ ] Add the shadow-stack flag for x86_64 only as `add_link_options(-Wl,-Xlink=-cetcompat)` in `cmake/ResoluteHardening.cmake`, with a comment recording that `-Wl,--cetcompat` is refused by lld's MinGW driver. Done when: `reskit\llvm-mingw\bin\llvm-readobj.exe --coff-debug-directory` on the built test executable prints `IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT`.
- [ ] Include `ResoluteHardening.cmake` from `cmake/ResoluteSdk.cmake`, after `ResoluteLinkPolicy.cmake`. Done when: a consumer that includes only `ResoluteSdk.cmake` gets the options with no line of its own, shown by Resolute's `build/release/compile_commands.json` built against this commit as `sdk/`.
- [ ] Add `tests/hardening/oob_probe.cpp`, an executable that reads `std::vector<int>` six elements past its end, registered with CTest under the label `hardening` through a `cmake -P` runner that passes only on exit `0xC000001D`. Done when: `reskit\cmake\bin\ctest.exe --preset release -L hardening` passes, and fails when the `_LIBCPP_HARDENING_MODE` line is removed, then it is restored. Cheaper substitute: asserting that the definition is on the command line, which proves nothing about a trap.
- [ ] Write `scripts/hardening-check.py <executable>`, which runs `reskit/llvm-mingw/bin/llvm-readobj.exe --file-headers --coff-load-config --coff-debug-directory` and requires `DYNAMIC_BASE`, `HIGH_ENTROPY_VA`, `NX_COMPAT`, `GUARD_CF`, a `GuardCFFunctionCount` above 0 and `EX_CET_COMPAT`, naming each one missing and exiting 1. Done when: it exits 0 on the built test executable and exits 1 naming `GUARD_CF` on a probe linked without `-mguard=cf`, covered by `scripts/tests/test_hardening_check.py`. Cheaper substitute: reading the flags from `compile_commands.json`, which says what was asked for and not what the linker wrote.
- [ ] Add a `hardening` gate to `scripts/check-all.ps1` running the probe label and `scripts/hardening-check.py` on the Release test executable. Done when: `pwsh scripts/check-all.ps1` prints the gate's line and its count rises by one.
- [ ] Add the image flags to `docs/conformance-profile.md` as a clause and make `scripts/conformance-check.py` run `scripts/hardening-check.py` on the executable a consumer's `conformance.json` names, so the launcher and every tool are held to it with no line in their own plans. Done when: the conformance self-test's fixture tool passes the clause and fails it when the fixture is linked without `-mguard=cf`. Cheaper substitute: a hardening step written into each tool's plan, which is 79 copies that drift.
- [ ] Measure the Release test executable's size and the suite's wall time with and without `cmake/ResoluteHardening.cmake`, and write `docs/hardening.md`: each option, what it stops, the two measurements, and that lifetime errors are out of its reach. Done when: the document carries both pairs of numbers with their date.
- [ ] Add a `CHANGELOG.md` entry naming this commit: every build that takes it ends at once on an out-of-bounds standard-library access (exit `0xC000001D`), and a consumer that includes the policy files one by one must include `ResoluteHardening.cmake` or move to `ResoluteSdk.cmake`. Done when: the entry exists and names `docs/hardening.md`.
- [ ] Commit: `build: one hardening policy every consumer inherits`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset release -L hardening` passes and `python scripts/hardening-check.py` exits 0 on the Release test executable; the probe fails with the `_LIBCPP_HARDENING_MODE` line removed.

## 11. AddressSanitizer Preset and Probe

§10 stops an out-of-bounds library access in a shipped binary and cannot see a dangling pointer. Measured on 2026-11-16 with the pinned compiler: `-fsanitize=address` (at `-O1 -g`, without `-static`) reported `heap-buffer-overflow` and `heap-use-after-free` on two probe programs, each exiting 1, once `reskit/llvm-mingw/x86_64-w64-mingw32/bin` was on `PATH` for `libclang_rt.asan_dynamic-x86_64.dll`; without it the probe did not start (exit `0xC0000135`). **Measured 2026-11-25 (Conclave-SDK D00 T03 §14):** `-fsanitize=address,undefined -fno-omit-frame-pointer` also compiled (`rc=0`) and reported `AddressSanitizer: heap-buffer-overflow` (`rc=1`) when combined with `-static -static-libgcc -static-libstdc++` from `cmake/ResoluteLinkPolicy.cmake` on the pinned toolchain (`reskit/llvm-mingw/bin` on `PATH`), so `ResoluteLinkPolicy.cmake` does not block sanitizer linkage. The runtime is a DLL, so a sanitizer build is a test build only and must never be what a tool ships.

**Phase:** 1
**Needs:** windows-host, display-session
**Surface:** no

**Build order:**

1. Add the `RESOLUTE_SANITIZE` option to `cmake/ResoluteHardening.cmake` and an `asan` preset to `CMakePresets.json`. Done when: `cmake --preset asan` configures.
2. Prove the instrumentation with a probe, then run the suite under it. Done when: `ctest --preset asan` passes and the probe fails in an uninstrumented build.

- [ ] Link one probe with `-fsanitize=address` and the three `-static` options of `cmake/ResoluteLinkPolicy.cmake`, and record the result in `docs/hardening.md`. Done when: the document says whether the static policy and the sanitizer can be combined, quoting the linker's output.
- [ ] Add `RESOLUTE_SANITIZE` (a cache string, empty or `address`; any other value is a `FATAL_ERROR` naming it) to `cmake/ResoluteHardening.cmake`, adding `-fsanitize=address -fno-omit-frame-pointer` to compile and link options. Done when: `-DRESOLUTE_SANITIZE=thread` fails the configure naming the value. Cheaper substitute: a boolean, which cannot refuse a sanitizer nobody measured.
- [ ] Make `cmake/ResoluteLinkPolicy.cmake` leave out its `-static` options when `RESOLUTE_SANITIZE` is `address`, only if the first step measured that they cannot be combined. Done when: the `asan` test executable links, and a Release build's link line is byte for byte what it was.
- [ ] Add `asan` configure, build and test presets to `CMakePresets.json`: `RelWithDebInfo`, `RESOLUTE_SANITIZE=address`, binary directory `build/asan`, and the test preset's `PATH` led by `${sourceDir}/reskit/llvm-mingw/x86_64-w64-mingw32/bin`. Done when: `reskit\cmake\bin\cmake.exe --preset asan` and `--build --preset asan` exit 0 from an empty `build/asan`.
- [ ] Add `tests/hardening/uaf_probe.cpp`, which reads freed heap memory, built only when `RESOLUTE_SANITIZE` is `address` and registered with `PASS_REGULAR_EXPRESSION "AddressSanitizer: heap-use-after-free"`. Done when: `ctest --preset asan -R uaf_probe` passes, and fails when the preset's `RESOLUTE_SANITIZE` is emptied, then it is restored. Cheaper substitute: `WILL_FAIL`, which also passes when the probe fails to start.
- [ ] Run the whole suite with `reskit\cmake\bin\ctest.exe --preset asan` and fix each report at the line it names in `shared/`, or file it in `todo/findings.md` with `file:line` when it is in a dependency. Done when: the preset passes with every report fixed or filed.
- [ ] Make `scripts/hardening-check.py` exit 1 when the executable imports `libclang_rt.asan`, read from `llvm-readobj --coff-imports`. Done when: it exits 1 naming the import on the `asan` test executable and 0 on the Release one. Cheaper substitute: trusting that nobody ships the `asan` tree.
- [ ] Add an `asan` gate to `scripts/check-all.ps1` that builds and tests the preset, run through `bosun run --` where `bosun` is installed. Done when: `pwsh scripts/check-all.ps1` prints the gate's line.
- [ ] Commit: `tests: the suite runs under AddressSanitizer, proven by a probe`

**Test checkpoint:** `reskit\cmake\bin\ctest.exe --preset asan` passes with `uaf_probe` in its list, and `uaf_probe` fails when `RESOLUTE_SANITIZE` is empty.

## 12. Preserve Caller ErrorActionPreference in README

Filed from `D00 T01 §1` chain-2 reconciliation 2 (P3): the PowerShell launcher verification block in `README.md` sets `$ErrorActionPreference = 'Stop'` without scoping or restoring it in `finally`, leaving an interactive caller's shell preference modified after the block finishes.

**Phase:** 1
**Needs:** none
**Surface:** no

**Build order:**

1. Scope or restore `$ErrorActionPreference` in the `README.md` launcher verification block so an interactive caller's preference is preserved on normal exit and error. Done when: running the block in a PowerShell session leaves `$ErrorActionPreference` unchanged.

- [ ] Update the launcher verification block in `README.md` to save and restore `$ErrorActionPreference` in `finally` (or wrap the block in `& { ... }` child scope). Done when: `README.md` restores or isolates `$ErrorActionPreference` on both success and failure paths. Cheaper substitute: removing `$ErrorActionPreference = 'Stop'`, which weakens error handling inside the block.
- [ ] Commit: `docs: preserve caller ErrorActionPreference in README launcher verification block`

**Test checkpoint:** Running the scoped/restored `README.md` snippet logic with `$ErrorActionPreference = 'Continue'` in a PowerShell process exits with `$ErrorActionPreference` still equal to `Continue` on both normal exit and thrown error, and `python scripts/todo-graph.py validate` exits 0.

## Verification

- A clean clone bootstraps, builds both configurations, passes its tests and passes `pwsh scripts/check-all.ps1`, and the `gates` workflow is green for the same commit.
- Resolute builds and passes its launcher tests against the pin that carries the moved suite.
- `python scripts/todo-graph.py validate` and `python scripts/todo-graph.py plan --check` pass.
