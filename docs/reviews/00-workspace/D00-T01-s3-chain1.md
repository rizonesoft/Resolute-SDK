## Plan review: none

- Writer: agy
- Run: 2026-11-30T12:39:57Z
- Candidate: a5a2107025d28b91c8a8d965e28490798a0fc8c7
- Effort: medium
- Lenses: plan
- Skipped: astra (incomplete: no final plan verdict line)
- Lines: 22
- Digest: 3b179ef0eba7c327

**D00 T01 §3 needs revision before implementation.** The 113/38 split accounts for all 151 cases. The main gaps are the authority to publish the moved files, two existing checks that lose coverage, and a headful checkpoint that can pass without running the adopted-flasher case. I reviewed the plan at `a5a21070` against `Resolute@f1de0f46` using read-only source inspection.

1. **P1. The plan directs publication before establishing the licence of the moved files.** **Path:** The SDK maintainer pushes the tests, shared harness and golden assets before Resolute bumps its pin. **Evidence:** traced `Resolute/README.md:274`, which identifies Resolute as GPLv3, and `Resolute-SDK/AGENTS.md:33`, which expressly prohibits importing GPL material. The classification at `todo/00-workspace/TODO-01-standalone-sdk.md:119` records ownership by functionality only. Record the applicable MIT-compatible grant or rights-holder authorization for the imported material, including the images, before the SDK push. One documented grant can cover the whole set if its scope does.

2. **P1. The launcher’s tidy evidence can stay green after a shared harness input changes.** **Path:** A developer edits `focus_guard.cpp` or its header through the SDK junction after the launcher build. The launcher now compiles that file from `sdk/tests/`. **Evidence:** traced `Resolute/scripts/tidy-ratchet.py:614`, whose input manifest covers `tests/`, `sdk/shared/` and `sdk/cmake/` but omits `sdk/tests/`. `Resolute/scripts/conformance-check.py:481` uses that manifest to detect changes since measurement. Updating `.tidy-baseline` at plan line 122 leaves this hole open. Include the consumed SDK harness inputs in the manifest and verify that editing one after measurement invalidates the evidence.

3. **P2. Moving the icon scan drops launcher coverage.** **Path:** A launcher change introduces a misspelled icon literal in `src/main.cpp`. After the move, both suites can pass. **Evidence:** traced `Resolute/tests/icon_manifest_test.cpp:112` and `:141`, which scan launcher sources and check each literal against its referring file. `Resolute/tests/icon_manifest.txt:56` already classifies a launcher literal. Plan line 121 removes that scope and proves rejection only for an SDK row. Keep consumer-owned manifest data and a launcher assertion using the shared scanner. Verify that an unlisted launcher literal fails in Resolute and a missing SDK row fails in the SDK.

4. **P2. The headful checkpoint proves discovery only, and the split leaves shared process-containment code without an owner.** **Path:** The launcher capture and SDK flasher both start child processes. A missing adjacent hook DLL, a broken job assignment, or an incorrectly configured visible preset can survive `ctest -N`. **Evidence:** traced `Resolute/tests/focus_guard.cpp:115` for DLL lookup and `Resolute/tests/ui_headful_test.cpp:273`, `:298`, `:316`, `:383`, `:484` and `:540` for the shared wait and kill-on-close job used by both sides. Those helpers are inside the mixed `.cpp` and absent from the shared-harness list. Give them one SDK home. Reconcile discovered names and placements with each audit, then execute both fenced suites and distinguish passes from fence or hardware skips. Preserve the visible opt-in at `Resolute/CMakePresets.json:161`, Catch2 skip code 4 at `Resolute/tests/CMakeLists.txt:139`, and focus-violation exit 5 at `Resolute/tests/main.cpp:23`.

5. **P2. The junction can validate a different SDK from the published pin.** **Path:** A developer runs the launcher checkpoint with a dirty or advanced SDK checkout behind `sdk/`. **Evidence:** traced `Resolute/scripts/sdk.ps1:101` and `:105`, where `-Check` makes a linked HEAD mismatch fatal, and `:121`, which rejects uncommitted changes. Plan line 122 specifies the correct push order, but its acceptance commands only exercise CTest, inventory and grep. Require `pwsh scripts/sdk.ps1 -Check` against the new `sdk.json` before a fresh launcher configure, build and test. This binds the result to the commit a consumer actually receives.

6. **P2. The offline checkpoint can use the network on a cold cache.** **Path:** A developer runs the real SDK build fixture before either local dependency cache is populated. **Evidence:** traced `scripts/tests/test_build.py:880`, which stages `reskit`, `cmake` and `shared` but no `tests` directory, and `:896`, which disables HTTPS fetching only when a lunasvg cache was found. A Catch2 source override alone cannot supply the missing first-party directory. Set `RESOLUTE_BUILD_TESTS=OFF` explicitly in the library-only fixtures, make network refusal unconditional, and report a missing required local source before configure. Exercise the tests-enabled configuration separately with staged test sources and local dependency overrides.

7. **P2. Counts and zero overlap do not prove that every original case survived.** **Path:** While splitting either mixed file, an implementer drops one original case and registers a differently named case in its place. The planned counts and overlap check still pass. **Evidence:** traced plan lines 119, 122 and 126. They compare file counts, suite totals and cross-repository duplicates, but never compare the resulting union with the original names. Compare the two discovered inventories against `Resolute@f1de0f46` by case name and headful label, with exactly one expected owner per case. Record any deliberate new launcher icon assertion separately.

8. **P2. The existing sanitizer command silently loses the moved cases.** **Path:** A maintainer runs the same launcher sanitizer command after the pin bump and receives a green result covering only the remaining default cases. **Evidence:** traced `Resolute/scripts/test-sanitizer.ps1:46` and `:53`, which build `resolute_tests` and run the launcher sanitizer preset. SDK sanitizer work is scheduled later at `todo/00-workspace/TODO-01-standalone-sdk.md:292`. Preserve a runnable sanitizer path for the moved cases during the transition, or explicitly record the coverage interruption and its restoring section.

9. **P3. The plan omits warning-policy ordering and the verification handoff in the docs.** `CMakeLists.txt:21` audits targets already declared. Place `add_subdirectory(tests)` before that audit and retain warning registration for the runner, hook and flasher from `Resolute/tests/CMakeLists.txt:71`, `:106` and `:110`. Update `README.md:64`, which still sends SDK developers to the launcher until §3 lands, and record the new consumer harness path in `CHANGELOG.md` as required by `AGENTS.md:27`.

LENS plan: findings  
HIGHEST: P1

- Planned: document sole-author MIT licence provenance (Derick Payne / Rizonesoft across all Resolute/tests/ commits, zero third-party GPL code, BSL-1.0 fetched Catch2, MIT+ISC rendered goldens) in docs/tests-move.md before pushing in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: add sdk/tests to Resolute/scripts/tidy-ratchet.py input_manifest() and verify editing a file under sdk/tests/ invalidates stale tidy evidence in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: keep launcher icon-manifest coverage in Resolute via shared sdk/tests/icon_manifest_audit.h plus Resolute/tests/icon_manifest.txt and launcher_icon_manifest_test.cpp, verifying unlisted launcher literal fails in Resolute and missing SDK row fails in SDK in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: extract shared Child/CaseJob/StartInJob/WaitOrStandDown helpers to sdk/tests/headful_helpers.h, preserve RESOLUTE_HEADFUL=visible, SKIP_RETURN_CODE 4, and exit 5 on focus violation, and execute both headful suites distinguishing pass vs fence/hardware skips in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: run pwsh scripts/sdk.ps1 -Check against the bumped Resolute/sdk.json before fresh launcher configure, build, and test in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: set RESOLUTE_BUILD_TESTS=OFF in library-only offline fixtures with unconditional HTTPS refusal and add a separate tests-enabled offline fixture with both lunasvg and Catch2 local overrides in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: verify exact case-name and headful-label union of both repositories against Resolute@f1de0f46 (+1 documented launcher icon case) with zero overlap in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: record the temporary sanitizer-coverage boundary (until D00 T01 s11 restores SDK sanitizer runs) in docs/tests-move.md and Resolute/scripts/test-sanitizer.ps1 in 08b45a479c30d965110aa5a84e040cfcf63aeafd
- Planned: place add_subdirectory(tests) before resolute_assert_warnings_complete(), register resolute_set_warnings on resolute_tests/resolute_focus_hook/resolute_flasher, update README.md, and record the shared harness in CHANGELOG.md in 08b45a479c30d965110aa5a84e040cfcf63aeafd

## Plan review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T12:48:05Z
- Candidate: 113343790d5eaeab3cdbe2a126e8e656de9f8bd4
- Effort: medium
- Lenses: plan
- Lines: 14
- Digest: 4230de2a18e5aecd

**D00 T01 §3 needs revision before implementation.** Candidate `113343790d5eaeab3cdbe2a126e8e656de9f8bd4` accounts for all 151 original cases and the new launcher icon case. Four acceptance gaps remain.

1. **P2. The pin check does not prove which launcher binaries CTest ran.** **Path:** A maintainer bumps `sdk.json` with existing Debug and Release build trees. **Evidence:** traced `Resolute/scripts/sdk.ps1:101` and `:121`. `-Check` verifies the SDK checkout’s commit and cleanliness. The candidate’s checkpoint then invokes CTest, which can run existing executables. The exact inventory catches an unsplit runner, but an earlier build of the split suite can have identical case names and different harness code. Require a fresh launcher configure and build for **both** configurations after `-Check` and before discovery or execution. [Plan checkpoint](D:/GitHub/Resolute-SDK/todo/00-workspace/TODO-01-standalone-sdk.md:127)

2. **P2. A fenced skip can lose its required rerun after the split.** **Path:** A daytime run skips the adopted-flasher case, or a single-monitor host cannot exercise its placement assertion. **Evidence:** traced `Resolute/tests/ui_headful_test.cpp:550` and `:572`, which explicitly mark hardware skips for nightly reprobe. `Resolute/scripts/fence-debt.py:186` reads the cases from its selected audit, and `:198` binds outstanding cases to a candidate. Once the launcher audit contains only five launcher cases, its default invocation cannot account for the five SDK cases. The revised checkpoint accepts a report of skips. Require each verbose headful log to be reconciled against its owning audit, with skipped cases recorded against that repository’s candidate for collection. The existing checker accepts `--audit`. [Headful checkpoint](D:/GitHub/Resolute-SDK/todo/00-workspace/TODO-01-standalone-sdk.md:124) · [Existing collection contract](D:/GitHub/Resolute/todo/README.md:382)

3. **P2. The inventory comparison omits placement intent.** **Path:** During the mixed-file split, a 150-percent launcher capture retains its name and `headful` label but acquires `place:primary` instead of `place:dpi144`. **Evidence:** traced `Resolute/tests/focus_guard.cpp:227` and `:478`. The guard enforces the tag compiled into the case. `Resolute/scripts/fence-inventory.py:39` extracts case names from fenced rows, and `:51` compares those names. On a primary monitor at 144 DPI, the changed case can pass while the audit still promises the original placement. Compare each discovered headful case’s `place:*` label with both the original inventory and its new audit row. [Case-survival checkpoint](D:/GitHub/Resolute-SDK/todo/00-workspace/TODO-01-standalone-sdk.md:123)

4. **P2. The launcher icon checkpoint proves only one direction of the original audit.** **Path:** A launcher developer adds an icon literal and a matching positive manifest row, but the named icon cannot resolve. **Evidence:** traced `Resolute/tests/icon_manifest_test.cpp:83`, `:87` and `:96`. The original suite checks SVG lookup, bitmap creation and whether each declared referrer still contains the name. The scanner at `:141` checks only whether a literal is listed. After the manifests split, the SDK’s resolution case cannot see launcher rows. Require the new launcher case to exercise both directions. A listed, nonexistent launcher icon must fail even when scanner membership succeeds. [Icon checkpoint](D:/GitHub/Resolute-SDK/todo/00-workspace/TODO-01-standalone-sdk.md:122)

LENS plan: findings  
HIGHEST: P2  
PLAN: gaps  
OVERALL: needs-attention

- Planned: require fresh launcher configure and build for both Debug and Release after pwsh scripts/sdk.ps1 -Check and before CTest discovery or execution in 65ae7d49be9e54fcecc304dcff06547bcb96a95c
- Planned: reconcile each verbose headful run log against its owning tests/focus-audit.md via fence-debt.py --audit so any hardware or fence skips are recorded against that repository's candidate in 65ae7d49be9e54fcecc304dcff06547bcb96a95c
- Planned: compare each discovered headful case's place:* label against both Resolute@f1de0f46's original inventory and its new tests/focus-audit.md row in 65ae7d49be9e54fcecc304dcff06547bcb96a95c
- Planned: verify both directions in Resolute/tests/launcher_icon_manifest_test.cpp via shared sdk/tests/icon_manifest_audit.h so both an unlisted launcher literal and a listed nonexistent icon row fail in Resolute in 65ae7d49be9e54fcecc304dcff06547bcb96a95c

## Round 1: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T13:19:55Z
- Candidate: f333b43dd57eb1447d0de396204168b865732a7f
- Effort: medium
- Lenses: adversarial, integration, source-defect, consistency, quality, optimization
- Lines: 30
- Digest: f06b5457ad961098

**`f333b43` needs attention before the SDK push.** I independently matched all 151 original case names and their full tag strings against both new suites. The split has 113 SDK cases, 39 launcher cases, zero overlap, and exactly one addition, the launcher icon audit. All 48 golden PNGs are byte-identical to `Resolute@f1de0f46`. I also confirmed the two documented author identities in the source history. I did not rerun the supplied build or headful results in this read-only review.

1. **P1 · Integration. The launcher conformance gate accepts the retired flasher executable.** **Path:** A developer rebuilds Resolute in an existing checkout after the split. The launcher no longer produces the flasher, but the old executable survives in `Bin/Release`. **Evidence:** ran the existing `shipped_set_problems(root, TOOLS)` against the companion checkout. The result was `flasher exists: True` and `shipped_set_problems: []`. Remove the obsolete exemption and verify the gate identifies the existing file by name. [Launcher artifact allowlist](D:/GitHub/Resolute/scripts/conformance-check.py:59) · [Shipped-set gate](D:/GitHub/Resolute/scripts/conformance-check.py:201)

2. **P2 · Adversarial. One CTest process can delete another process’s live fixtures.** **Path:** A developer uses `ctest --preset debug -j 2`, or runs Debug and Release concurrently. Each discovered case starts its own Catch2 process. Even a case that uses no fixtures sweeps the common registry root on startup. Parallel cases in the same build also sweep the same filesystem directory. **Evidence:** traced the run-start listener to unconditional recursive deletion of both roots. A later process can remove state between another case’s write and readback. Give each active run ownership of its fixtures and reclaim only abandoned state. [Run-start listener](D:/GitHub/Resolute-SDK/tests/fixtures/suite_teardown.cpp:29) · [Registry sweep](D:/GitHub/Resolute-SDK/tests/fixtures/fixtures.cpp:219) · [File sweep](D:/GitHub/Resolute-SDK/tests/fixtures/fixtures.cpp:470)

3. **P2 · Adversarial. Cancellation can orphan a suspended child before job assignment.** **Path:** A headful runner is killed while starting the SDK flasher, launcher, or capture helper. **Evidence:** traced `StartInJob` through successful `CreateProcessW` at line 63 and subsequent `AssignProcessToJobObject` at line 66. If the runner dies between those calls, Windows closes its handles, but the suspended child belongs to no kill-on-close job. Assign the job at process creation and verify that terminating the parent during launch leaves no child. [Shared launch helper](D:/GitHub/Resolute-SDK/tests/headful_helpers.h:63)

4. **P2 · Adversarial. Idle collection can take the desktop after the operator returns.** **Path:** Keyboard or mouse input arrives between the fence’s eligibility check and its opening, or Windows fails to return a last-input sample. **Evidence:** traced `Now()` admitting collection from one sample, then `Open()` taking a second sample as its baseline. Input between them becomes the accepted baseline. A failed sample also becomes zero, which `Now()` interprets as elapsed uptime and can treat as sufficient idle time. Carry the validated sample into the open fence and stand down on a failed read. [Idle calculation](D:/GitHub/Resolute-SDK/tests/fence.cpp:23) · [Fence opening](D:/GitHub/Resolute-SDK/tests/fence.cpp:66)

5. **P2 · Integration. A failed hook installation still resumes the unobserved child.** **Path:** A visible or collecting run starts the launcher or flasher with its adjacent hook DLL missing, locked, or unloadable. **Evidence:** traced `AdoptProcess` recording a violation and returning `void` on failure. Both callers then unconditionally call `ResumeThread`. Exit code 5 reports the failure afterward, once the child has already had access to the desktop. Return adoption success and keep the child suspended for teardown on failure. [Adoption failure](D:/GitHub/Resolute-SDK/tests/focus_guard.cpp:405) · [SDK caller](D:/GitHub/Resolute-SDK/tests/ui_headful_test.cpp:244) · [Launcher caller](D:/GitHub/Resolute/tests/launcher_headful_test.cpp:104)

6. **P2 · Quality. The icon audit silently skips unreadable source files.** **Path:** An editor or another Windows process holds a source file with read sharing denied during the audit. **Evidence:** traced the scanner opening an `ifstream` and immediately entering `getline`. Open failure looks like an empty file, and a mid-read failure looks like end of file. Other readable SDK files can satisfy the aggregate literal count, leaving an unlisted literal undetected. Require each selected source to open and reach normal EOF, with its path in the failure. [Shared source scanner](D:/GitHub/Resolute-SDK/tests/icon_manifest_audit.h:112) · [SDK aggregate assertion](D:/GitHub/Resolute-SDK/tests/icon_manifest_test.cpp:30)

7. **P2 · Source-defect. The checked headful item lacks candidate-bound evidence for the five launcher skips.** **Path:** The reported daytime launcher run owes all five cases to the night collector. **Evidence:** traced the checked acceptance item and `fence-debt.py`. The reported `--audit` invocation reconciles the count, while `--stamp --candidate <sha>` produces the record the collector reads. The companion candidate is still pending. Keep the headful item open until the launcher run against the pin either passes or records its remaining skips against that launcher commit. The separate pin-bump item is already correctly open. [Section checkpoint](D:/GitHub/Resolute-SDK/todo/00-workspace/TODO-01-standalone-sdk.md:124) · [Candidate-bound stamp](D:/GitHub/Resolute/scripts/fence-debt.py:195)

8. **P2 · Quality. The root CTest regression changes two variables in its negative leg.** **Path:** A maintainer changes the test subdirectory so it independently enables testing. The required check that removing root `enable_testing()` alone removes the top-level CTest file can still pass. **Evidence:** traced the fixture removing both `enable_testing()` and `add_subdirectory(tests)` before checking for absence. Keep the subdirectory and both offline dependency overrides in place, and mutate only the root call. [Negative fixture](D:/GitHub/Resolute-SDK/scripts/tests/test_cmake_policies.py:885) · [Original acceptance condition](D:/GitHub/Resolute-SDK/todo/00-workspace/TODO-01-standalone-sdk.md:67)

9. **P3 · Optimization. The policy test copies all of Catch2 for a configure-only check.** I counted 587 non-`.git` files in the local Catch2 source tree. The new build fixture already configures against that tree directly using `FETCHCONTENT_SOURCE_DIR_CATCH2`. Reusing that approach avoids the copy and deletion on every policy run. I found no measured runtime target missed. [Policy fixture copy](D:/GitHub/Resolute-SDK/scripts/tests/test_cmake_policies.py:867) · [Direct override](D:/GitHub/Resolute-SDK/scripts/tests/test_build.py:1001)

10. **P3 · Consistency. Several documentation paths still point to the old owner.** The SDK golden guide names `sdk/shared/` inside the standalone checkout. Resolute’s testing guide still directs readers to `tests/main.cpp`, `tests/focus_guard.cpp`, and `tests/fence.h`. The SDK focus audit also has six table rows over the repository’s 120-character limit, the longest at 308 characters. Preserve the machine-readable case names when shortening those rows. [Golden guide](D:/GitHub/Resolute-SDK/tests/golden/README.md:7) · [Launcher testing guide](D:/GitHub/Resolute/docs/testing.md:64) · [SDK focus audit](D:/GitHub/Resolute-SDK/tests/focus-audit.md:23)

LENS adversarial: findings  
LENS integration: findings  
LENS source-defect: findings  
LENS consistency: findings  
LENS quality: findings  
LENS optimization: findings  
HIGHEST: P1  
OVERALL: needs-attention

- Fixed: removed retired `resolute_flasher.exe` exemption from `Resolute/scripts/conformance-check.py` (verified `shipped_set_problems` flagged stale flasher before cleanup, then passed empty `[]`) in Resolute@5413a2e35871bb01c53863400a33fff6cc882f18
- Fixed: coordinated `tests/fixtures/suite_teardown.cpp` across concurrent `ctest` processes with an OS `LockFileEx` exclusive-sweep / shared-run / exclusive-last-out lock (verified with parallel `ctest -j 4` on Debug and Release) in 99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be
- Fixed: assigned child processes atomically to `CaseJob()` at `CreateProcessW` via `STARTUPINFOEXW` and `PROC_THREAD_ATTRIBUTE_JOB_LIST` in `tests/headful_helpers.h` (with explicit `static_cast<void*>` for clang-tidy cleanliness in `1a12e62a0a785e94b984d2b5d1990e2e5b68724c`) in 99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be
- Fixed: changed `TryLastInput(DWORD&)` to return `bool`, attached validated `inputBaseline` to `fence::Verdict`, passed it into `fence::Open(const Verdict&)`, stood down on failed `GetLastInputInfo`, and added baseline-preservation assertions in `tests/fence_test.cpp` in 99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be
- Fixed: changed `focusguard::AdoptProcess` to return `bool` and gated `ResumeThread` behind `REQUIRE(focusguard::AdoptProcess(...))` in `tests/ui_headful_test.cpp` (`99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be`) and `Resolute/tests/launcher_headful_test.cpp` (`Resolute@5413a2e35871bb01c53863400a33fff6cc882f18`)
- Fixed: added `REQUIRE(in.is_open())`, `CHECK(in.eof())`, and `CHECK_FALSE(in.bad())` with file path capture on manifest and source reads in `tests/icon_manifest_audit.h` in 99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be (referrer EOF read completed in 5bb2516bcfd8625278ba1beab4d3d201729dfb08)
- Fixed: unchecked headful acceptance item until Resolute pin bump landed at `Resolute@5413a2e35871bb01c53863400a33fff6cc882f18`, then executed fenced `ctest --preset headful -V` and recorded the candidate-bound `Night-owed:` stamp from `fence-debt.py --audit tests/focus-audit.md --stamp --candidate 5413a2e35871bb01c53863400a33fff6cc882f18` (SDK `headful-visible` 5/5 green, 0 night-owed)
- Fixed: updated `scripts/tests/test_cmake_policies.py` negative CTest leg to mutate only root `enable_testing()` while keeping `add_subdirectory(tests)` and both offline dependency overrides intact in 99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be
- Fixed: pointed `scripts/tests/test_cmake_policies.py` directly at local `FETCHCONTENT_SOURCE_DIR_CATCH2` instead of copying 587 Catch2 files per test run in 99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be
- Fixed: repointed `tests/golden/README.md` to `shared/` and shortened all `tests/focus-audit.md` table rows to <= 120 chars (`99da4cffef17ac0eb3dd82a2c691ec1edc5ef6be`), and repointed `Resolute/docs/testing.md` to `sdk/tests/...` (`Resolute@5413a2e35871bb01c53863400a33fff6cc882f18`)

## Completion review: none

- Writer: agy
- Run: 2026-11-30T13:46:29Z
- Candidate: 10e9d7c933b4a5bae0ae9d0733acdae73d6ad6bc
- Effort: low
- Lenses: plan-delivery, record
- Skipped: astra (incomplete: no final completion verdict line)
- Lines: 11
- Digest: ad41e81d575e19ad

**Completion verdict: changes required.** Two Round 1 fixes remain partial at SDK candidate `10e9d7c` and the code pin `1a12e62` consumed by Resolute `5413a2e3`.

1. **P2 | Plan delivery | The fixture lock can protect a different scope from the fixtures it guards.** **Path:** Two test runs under the same Windows account use different `TEMP` directories, for example a developer shell and a build runner. Each can acquire its own exclusive lock while both use the same HKCU fixture root. The later run can recursively delete the earlier run’s live registry fixtures. A transient lock-file open failure also lets a run start using fixtures without holding a shared lock. **Evidence:** traced `testRunStarting()` from its temp-relative lock path and early return through the exclusive sweep and conditional shared-lock acquisition. The registry sweep deletes the fixed `kRegistryRoot`. Use a lock shared by every process that can reach that root, and prevent fixture use when coordination fails. [Run-start listener](D:/GitHub/Resolute-SDK/tests/fixtures/suite_teardown.cpp:29) · [Registry sweep](D:/GitHub/Resolute-SDK/tests/fixtures/fixtures.cpp:219)

2. **P2 | Plan delivery and record | The referrer audit does not establish a complete read.** **Path:** A referrer contains the expected icon literal near the start, then a filesystem read fails later. The prefix can satisfy the referrer check. **Evidence:** traced `ReferrerText()` copying `in.rdbuf()` into an output stream, checking `in.bad()`, and returning the accumulated text. Direct stream-buffer extraction does not update the input stream’s state as `getline(in, ...)` does. The caller accepts a matching substring. The Round 1 disposition claims an EOF check on referrer reads, but only the manifest and source-scanner paths perform it. Read referrers through the input stream, require clean EOF before accepting the text, and correct the disposition. [Referrer read](D:/GitHub/Resolute-SDK/tests/icon_manifest_audit.h:63) · [Substring check](D:/GitHub/Resolute-SDK/tests/icon_manifest_audit.h:97) · [Round 1 disposition](D:/GitHub/Resolute-SDK/docs/reviews/00-workspace/D00-T01-s3.md:121)

I independently compared the committed case declarations across both repositories. All 151 original cases retain their names and `headful` and `place:*` tags, with zero overlap. The SDK owns 113 cases and Resolute owns 39, including the one new launcher icon audit. I also verified the companion pin and that only review and TODO records changed between the SDK code pin and the review candidate. The build and runtime counts come from the supplied runs. The candidate-bound stamp accounts for all five launcher headful cases as night-owed. All five SDK headful cases ran green.

LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P2

- Fixed: moved `tests/fixtures/suite_teardown.cpp` coordination lock from `%TEMP%` to account-scoped `FOLDERID_LocalAppData\ResoluteTestFixtures.lock` (matching `HKCU\Software\ResoluteTestFixtures`, linking `shell32` explicitly in `tests/CMakeLists.txt`) and threw `FixtureError` on any folder-resolution, file-open, or lock-acquisition failure in 5bb2516bcfd8625278ba1beab4d3d201729dfb08
- Fixed: changed `ReferrerText()` in `tests/icon_manifest_audit.h` to read via `std::getline`, check `in.eof()` and `!in.bad()`, and return empty text on incomplete/failed read in 5bb2516bcfd8625278ba1beab4d3d201729dfb08, and corrected Round 1 disposition line 121 in c8493f802a129a2f1c07ff4a2795e057f6c981ba

## Completion review: none

- Writer: agy
- Run: 2026-11-30T13:55:50Z
- Candidate: 72e6a44419046e4a5768935c514b02f1031cff51
- Effort: low
- Lenses: plan-delivery, record
- Skipped: astra (incomplete: no final completion verdict line)
- Lines: 12
- Digest: a32f35644a75d388

Both P2 gaps are closed at `72e6a44`. I found no behavioral regression in either fix. One P3 record finding remains.

- **Fixture coordination.** The run-start listener resolves the lock under the account’s Local AppData folder. Only `ERROR_LOCK_VIOLATION` takes the contention path. Folder resolution, file open, and shared-lock acquisition failures stop the run before any test uses fixtures. [Run-start listener](D:/GitHub/Resolute-SDK/tests/fixtures/suite_teardown.cpp:49)
- **Referrer audit.** `ReferrerText()` reads through `std::getline`, checks EOF and `badbit`, and discards partial text on failure. An icon literal in a successfully read prefix can no longer satisfy the audit after a later read error. [Referrer audit](D:/GitHub/Resolute-SDK/tests/icon_manifest_audit.h:63)
- **P3 | Record.** Line 121 now describes the EOF coverage accurately. Line 151 credits `5bb2516` with correcting that disposition. `git show --stat c8493f8` and the file history place the documentation correction in `c8493f8`. Line 151 should credit `5bb2516` for the code and `c8493f8` for the record. [Completion disposition](D:/GitHub/Resolute-SDK/docs/reviews/00-workspace/D00-T01-s3.md:151)

I verified that Resolute `99eb1684` pins `c8493f8` and that the SDK candidate’s stamp names that Resolute commit and all five night-owed launcher cases. The build and test counts come from the supplied runs. This pass independently checked the committed code and records.

LENS plan-delivery: clean  
LENS record: findings  
HIGHEST: P3  
RECONCILIATION: gaps

## Completion review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T13:57:50Z
- Candidate: 3204d9744a2d164d78c4de7a6763118f2ddbd6f2
- Effort: low
- Lenses: plan-delivery, record
- Lines: 8
- Digest: b2596a9b217ae7d7

D00 T01 §3 meets its delivery contract at `3204d97`. Resolute `99eb1684` pins SDK `c8493f8`. Only the review record and section TODO changed between that SDK pin and the candidate. The last P3 finding is closed. Line 151 correctly credits `5bb2516` for the referrer-read fix and `c8493f8` for correcting the review record. [Review disposition](D:/GitHub/Resolute-SDK/docs/reviews/00-workspace/D00-T01-s3.md:151)

The recorded inventory preserves all 151 original cases and their `headful` and `place:*` labels, with zero overlap and one added launcher icon case. The supplied runs passed all 108 SDK and 34 launcher default cases in both configurations. All five SDK headful cases passed. All five launcher headful cases are recorded as night-owed against `99eb1684`. I verified the committed pins and records in this pass. Runtime counts come from the supplied runs. The named delivery commit exists at `917f29e`, and the section stamp owns its open checkbox.

LENS plan-delivery: clean  
LENS record: clean  
HIGHEST: none  
COMPLETION: complete
