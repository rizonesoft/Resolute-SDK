## Plan review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:08:57Z
- Candidate: 006816a19dcedb5e857ea26c0fe8df38dc024641
- Effort: medium
- Lenses: plan
- Lines: 13
- Digest: 0d40af32a3dba2af

1. **P2, §1 lines 61-65.** Step 1 requires `cmake --preset debug` before step 2 creates the preset. The root recipe also omits `cmake_minimum_required(...)` before `project()`, so following it literally cannot deliver the promised warning-free configure. Create the root and presets before the first configure, declare the supported CMake minimum, and identify bootstrap as the clean-clone setup. **Path:** A developer follows the build order on Windows. **Evidence:** ran `reskit/cmake/bin/cmake.exe --preset debug` at the candidate and got `File not found: D:/GitHub/Resolute-SDK/CMakePresets.json`. Both library subprojects declare CMake 3.25 at `shared/resolute-ui/CMakeLists.txt:1` and `shared/lucide/CMakeLists.txt:1`.
2. **P2, §1 lines 62, 66 and 70.** Successful configuration does not establish which configuration or tools were selected. Both presets can build Debug, pick up Ninja from `PATH`, or omit sccache and still pass. Specify the Ninja generator, pinned Ninja executable, C and C++ compiler and launcher paths, and explicit `Debug` and `Release` build types. Verify the resulting caches and compile commands in both trees, including the Release-only ThinLTO flag. **Path:** A developer builds Release on a workstation with another Ninja installation. **Evidence:** traced `toolchain.json:45` and `toolchain.json:74` to the Ninja and sccache pins, and `cmake/ResoluteLinkPolicy.cmake:40` to the compile option that only an actual Release configuration receives.
3. **P2, §1 lines 62 and 66.** Neither preset must enable `CMAKE_EXPORT_COMPILE_COMMANDS`. Both libraries can build successfully while the compilation database required by the next tooling section is absent. Enable export in both presets and check that each database contains an SDK translation unit with the corresponding configuration’s flags. **Path:** A developer runs the planned clangd diagnostics after completing §1. **Evidence:** traced `todo/00-workspace/TODO-01-standalone-sdk.md:138`, where §5 explicitly identifies §1 as the producer of `build/debug/compile_commands.json`.
4. **P2, §1 lines 66 and 70.** “Under `build/deps/`” permits Debug and Release to use the same FetchContent binary directory. One build can then overwrite the other configuration’s dependency artifacts. Specify `build/deps/debug` and `build/deps/release` and verify that both configurations coexist through a Debug, Release, Debug build without cleaning between them. **Path:** A developer alternates configurations in one checkout. **Evidence:** traced `shared/lucide/CMakeLists.txt:26` and `:78` from FetchContent to the linked lunasvg target. The launcher’s `D:\GitHub\Resolute\CMakePresets.json:25` and `:47` give it separate dependency directories.
5. **P2, §1 lines 62, 64 and 70.** The checkpoint bypasses the advertised build presets and never opens either test preset. Configure output naming a target also does not prove that its archive was produced. Build both named library targets through each `--build --preset`, verify both archives in the intended tree, and invoke each `ctest --preset <name> -N` to check its directory binding. Execution of actual cases belongs to §3. **Path:** A developer uses the documented build or test preset when it is missing or points at the other configuration. **Evidence:** traced `todo/00-workspace/TODO-01-standalone-sdk.md:70` to its direct directory build and `cmake/ResoluteSdk.cmake:32` to the macro that adds the libraries without printing their target names.
6. **P2, §1 lines 53 and 65.** One standalone Release object cannot prove the promised Windows path equivalence or preserve the consumer’s two-root behavior. Removing the SDK-specific map altogether could pass the standalone check. Use a probe that deliberately embeds `__FILE__`, run the standalone check through an alternate Windows path spelling, and exercise a consumer with the SDK beside its source tree. Require `./shared/...` standalone, `./sdk/shared/...` for the consumer’s SDK source, and `./...` for the consumer’s own source, with neither checkout root embedded. **Path:** A launcher or tool builds against a sibling SDK checkout, or a developer opens the standalone checkout through a junction. **Evidence:** traced `cmake/ResoluteLinkPolicy.cmake:58-62`. The consumer-root map is unconditional, while the SDK-root map depends on a string comparison after `ABSOLUTE` path construction.
7. **P2, §1 lines 66-67.** The warning audit can reject a valid checkout whose directory name contains parentheses. It interpolates the FetchContent base into a regular expression, so the literal parentheses in a path such as `D:/Work/Resolute (SDK)/build/deps` no longer match themselves. The existing negative test only removes the warning policy from Lucide. Use a literal path-containment check and verify that a configure from such a checkout exempts lunasvg while still refusing an unmarked `Lucide_static`. **Path:** A developer clones the SDK into a parenthesized directory and configures either preset. **Evidence:** traced `cmake/ResoluteWarnings.cmake:88-96` to the regex and recursive traversal, then `:115-125` to the fatal error for an unmarked dependency target.
8. **P3, §1 line 70.** Update the developer instructions when the standalone build lands. `README.md:61` still describes that build as future work. Give the bootstrap and standalone build commands there and retain the launcher instructions for the test suite until §3 moves it.

LENS plan: findings  
HIGHEST: P2  
PLAN: gaps  
OVERALL: needs-attention

- Planned: order root CMakeLists.txt with cmake_minimum_required(VERSION 3.25) and CMakePresets.json before first configure and name bootstrap in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: pin Ninja, clang/clang++, windres, sccache, and explicit Debug/Release build types with cache and ThinLTO verification in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: enable CMAKE_EXPORT_COMPILE_COMMANDS=ON in both presets and verify SDK TUs in both databases in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: separate FETCHCONTENT_BASE_DIR into build/deps/debug and build/deps/release and verify Debug-Release-Debug coexistence in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: build via --build --preset, verify both archives, and run ctest --preset debug/release -N in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: harden ResoluteLinkPolicy.cmake with canonical Windows path comparison and prove standalone/junction/consumer __FILE__ probes via llvm-strings in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: replace regex FETCHCONTENT_BASE_DIR check in ResoluteWarnings.cmake with literal cmake_path(IS_PREFIX) and verify in a parenthesized directory in 1c64ef3e73e3f24e56fc25930c140038f5107085
- Planned: update README.md with bootstrap and standalone preset build commands in 1c64ef3e73e3f24e56fc25930c140038f5107085

## Round 1: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:18:50Z
- Candidate: 05e2be1f94f83a7ec115f29dd481c05889dc9678
- Effort: medium
- Lenses: adversarial, integration, source-defect, consistency, quality, optimization
- Lines: 32
- Digest: 3f25f14ca8fab7d0

### Adversarial: needs-attention

1. **P2** `cmake/ResoluteWarnings.cmake:93` still exempts an entire first-party checkout when any ancestor directory is named `_deps`. **Path:** A superbuild places the SDK under `build/_deps/resolute-sdk-src`, a normal FetchContent layout. **Evidence:** traced from `CMakeLists.txt:20` through `cmake/ResoluteWarnings.cmake:91-95`. Even when the new literal containment check returns false for `shared/lucide`, the `_deps` regex prevents recursion. To reproduce, configure from that layout with `resolute_set_warnings(Lucide_static)` removed. The completeness check accepts the missing policy. Removing the directory-name fallback lets the configured FetchContent base determine the exemption.

### Integration: needs-attention

2. **P2** `cmake/ResoluteLinkPolicy.cmake:71` produces an incorrect `__FILE__` when the checkout path contains `=`. **Path:** A developer or build agent uses a valid Windows workspace such as `D:/builds/team=one/Resolute-SDK`. **Evidence:** ran the pinned `clang++.exe -E -P -x c++ - '-ffile-prefix-map=D:/builds/team=one/Resolute-SDK=.'` with `#line 1 "D:/builds/team=one/Resolute-SDK/shared/test.cpp"` followed by `__FILE__` on stdin. It emitted `"one\\Resolute-SDK=.=one\\Resolute-SDK\\shared\\test.cpp"`. The workspace name survives in the compiled string, so moving the same source to another workspace changes the output.

3. **P2** `CMakeLists.txt:5` silently selects Release when a caller requests Debug through the standard `CMAKE_BUILD_TYPE` environment variable. **Path:** A developer or CI job configures a fresh Ninja tree directly with `$env:CMAKE_BUILD_TYPE = 'Debug'` and no `-D` override. **Evidence:** traced `CMakeLists.txt:4-8` against the pinned `cmake.exe --help-variable CMAKE_BUILD_TYPE`. CMake imports the environment default at the first `project()` call, but line 5 has already forced `Release` into the cache. The named presets supply an explicit cache value, so neither preset exercises this path.

### Source-defect: needs-attention

4. **P3** `todo/00-workspace/TODO-01-standalone-sdk.md:65` marks `cmake_path(COMPARE ... EQUAL ...)` as implemented. Inspect `cmake/ResoluteLinkPolicy.cmake:64-76` to reproduce the discrepancy. The implementation lowercases the canonical strings on Windows and compares them with `STREQUAL`. The checklist should record the actual comparison and its rationale.

### Consistency: needs-attention

5. **P3** `CHANGELOG.md:7` lacks the companion entry for the two consumer-visible `cmake/` changes. `git log -1 --oneline` showed the candidate at `HEAD`, and searching the changelog for `05e2be1` returned no entry. `CONTRIBUTING.md:17-22` requires a separate `docs:` commit naming the change hash before the pair is pushed.

### Quality: needs-attention

6. **P2** `cmake/ResoluteWarnings.cmake:91` and `cmake/ResoluteLinkPolicy.cmake:76` have no committed regression test for either policy fix. **Path:** A subsequent SDK edit restores the regex or drops a prefix map, and consumers take that commit by pin. **Evidence:** `git show --stat 05e2be1` lists no test change. The checkpoint describes temporary probes. Reverting either fix still allows ordinary Debug and Release builds from a plain checkout to pass. Preserve the parenthesized-path negative warning check and the standalone and consumer `__FILE__` assertions as repeatable tests.

### Optimization: approve

LENS adversarial: findings  
LENS integration: findings  
LENS source-defect: findings  
LENS consistency: findings  
LENS quality: findings  
LENS optimization: clean  
HIGHEST: P2  
OVERALL: needs-attention

## Completion review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:23:52Z
- Candidate: 267cd4cb9fe87f819ddf0c3dfac427bee9604326
- Effort: low
- Lenses: plan-delivery, record
- Lines: 30
- Digest: 1af8a8f300b1cdbe

## Part 1. Completeness

1. `present` The standalone root applies the consumer policy include, adds both libraries, enables testing and runs the warning audit last. Commit `05e2be1` records both named archives and their sizes in both configurations. Evidence: `CMakeLists.txt:1`, `:15`, `:17`, `:19`, `:21`.
2. `present` Both presets select the pinned tools, separate their build and dependency directories, and export compile databases. The `05e2be1` checkpoint records a clean Debug, Release, Debug sequence, a no-work final build, Release-only ThinLTO and both CTest listings against the intended trees. Evidence: `CMakePresets.json:10`, `:32`, `:54`, `:64`. These are recorded runs. I did not rerun commands that write files.
3. `missing-in-scope` **P3.** The build-order criterion requires both configurations to emit zero warnings. The checkpoint records exit codes, and the `f786d1e` rerun also records exit codes. CMake can warn and still exit zero. The record leaves this criterion unverified.
4. `present` The link policy compares canonical roots with Windows case folding, emits the consumer and SDK maps, and refuses `=` with a recovery instruction. The `05e2be1` checkpoint records manual object probes for standalone, junction and sibling-consumer builds. Evidence: `cmake/ResoluteLinkPolicy.cmake:60`, `:67`, `:80`, `:85` and `test_link_policy_refuses_equals_in_path`.
5. `missing-in-scope` **P2.** The required standalone regression can report success without compiling any standalone probe. Path: a developer bootstraps a fresh checkout and runs the policy suite before the first preset build. Evidence: traced `scripts/tests/test_cmake_policies.py:177` through `:182`. If neither dependency cache exists, the entire junction configure, compile and inspection block is bypassed. The `finally` at `:214` completes and unittest counts the combined test as passed. The ordinary standalone spelling also has no independent automated probe.
6. `missing-in-scope` **P2.** The object checks accept incorrect mapped paths. Path: a policy edit changes the consumer destination from `./sdk` to `./wrong/sdk`, or gives standalone files an extra directory prefix. Evidence: traced `scripts/tests/test_cmake_policies.py:145`, `:151`, `:166` and `:211`. Another flag ending in `=./sdk` can satisfy the flag check, and a string such as `./wrong/sdk/shared/resolute-ui/src/probe.cpp` satisfies the object substring check. The manual checkpoint establishes the observed result for one build. The committed assertions do not enforce that result on subsequent builds.
7. `present` The warning audit uses literal containment. Its regression exercises a parenthesized path and refuses an unmarked first-party target, including under an ancestor named `_deps`. The `05e2be1` checkpoint separately records removing the real `Lucide_static` warning assignment and observing its name in the failure. Evidence: `cmake/ResoluteWarnings.cmake:96`, `scripts/tests/test_cmake_policies.py:67`, `:93`, `:101`.
8. `missing-in-scope` **P2.** The new regression runner violates the supplied child-process teardown rule. Path: a Windows configure times out while CMake is waiting for Ninja, a compiler or a dependency-fetch child. Evidence: traced `scripts/tests/test_cmake_policies.py:23` through `:32` and the configure call at `:65`. The timeout terminates the direct process only. A descendant can keep running and hold the temporary build tree open.
9. `present` The README documents bootstrap and both build modes, identifies the launcher as the current test-suite owner, and the changelog identifies both implementation commits. Evidence: `README.md:57`, `:59`, `:61`, `:65`, `CHANGELOG.md:9`. The open stamp and implementation-order row are expected. The section declares `Surface: no` and its Adjacency line assigns no user-record operations.

## Part 2. Excellence

The strongest existing alternative is the Resolute launcher's consumer build. Its documented `pwsh scripts/check-all.ps1` builds and runs the suite, with a final gate verdict (`D:/GitHub/Resolute/README.md:65`). The SDK's own gate command already has an owner in §4. The following comparison stays within §1's delivery and evidence.

1. `in-scope` **P2.** A green SDK policy-suite result can conceal an unexecuted standalone check or an incorrectly mapped object path. **Target:** after bootstrap, one policy-suite invocation checks ordinary standalone, junction standalone, consumer source and consumer SDK source. Each must produce its exact expected relative `__FILE__` string. A missing prerequisite must be visible in the result. Path and evidence are in Part 1, items 5 and 6.

## Consolidated gaps

1. `missing-in-scope` **P3** Record the warning count for each configure preset so the zero-warning completion claim can be verified.
2. `missing-in-scope` **P2** A fresh checkout can pass the policy test without executing the standalone probes. Path: run the suite before building. Evidence: traced `scripts/tests/test_cmake_policies.py:177`.
3. `missing-in-scope` **P2** Object assertions accept extra path prefixes. Path: a consumer takes a changed mapping by SDK pin. Evidence: traced `scripts/tests/test_cmake_policies.py:151`, `:166`, `:211`.
4. `missing-in-scope` **P2** Configure descendants can survive a test timeout. Path: a compiler or fetch stalls during Windows configure. Evidence: traced `scripts/tests/test_cmake_policies.py:24`, `:30`, `:65`.
5. `in-scope` **P2** The suite's success verdict does not establish all four expected path mappings. Path: a developer relies on the policy suite before a pin bump. Evidence: traced `scripts/tests/test_cmake_policies.py:145`, `:166`, `:180`, `:211`.

LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P2  
COMPLETION: gaps

- Implemented: repaired configure warning count evidence for both debug (0 warnings) and release (0 warnings) in a4210b5612825cdf9b612c77cf6d7422d76e98b8
- Implemented: repaired offline standalone ordinary and junction probes in scripts/tests/test_cmake_policies.py so fresh checkouts never bypass standalone checks in a4210b5612825cdf9b612c77cf6d7422d76e98b8
- Implemented: repaired object path assertions in scripts/tests/test_cmake_policies.py to exact sentinel-delimited equality rejecting extra path prefixes in a4210b5612825cdf9b612c77cf6d7422d76e98b8
- Implemented: repaired process timeout teardown in scripts/tests/test_cmake_policies.py to kill the entire child process tree via taskkill /F /T on Windows and os.killpg on POSIX in a4210b5612825cdf9b612c77cf6d7422d76e98b8
- Implemented: repaired policy suite to assert all four exact relative __FILE__ mappings (ordinary standalone, junction standalone, consumer source, consumer SDK source) in one offline run in a4210b5612825cdf9b612c77cf6d7422d76e98b8

## Reconciliation review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:27:58Z
- Candidate: 48005d81785d92626d8057e6b39201f74fc3e8be
- Effort: low
- Lenses: adversarial, integration, plan-delivery, record
- Lines: 16
- Digest: 315954c9357d23a8

1. **closed**. Both configure presets have explicit warning counts. The supplied gates report exit 0 and zero warnings for Debug and Release, matching the writer’s record at `docs/reviews/00-workspace/D00-T01-s1.md:118`.
2. **closed**. The standalone probes now use a temporary project containing the candidate’s CMake policies. Both the ordinary configure and the Windows junction configure run without a dependency cache. Junction creation failure fails the test. Evidence: `scripts/tests/test_cmake_policies.py:209`, `scripts/tests/test_cmake_policies.py:227`, `scripts/tests/test_cmake_policies.py:240`, `scripts/tests/test_cmake_policies.py:243`, and the writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:119`.
3. **closed**. The test extracts the sentinel-delimited path and compares the entire value. An extra directory prefix now fails equality in each case. Evidence: `scripts/tests/test_cmake_policies.py:76`, `scripts/tests/test_cmake_policies.py:201`, `scripts/tests/test_cmake_policies.py:206`, `scripts/tests/test_cmake_policies.py:234`, `scripts/tests/test_cmake_policies.py:252`, and `docs/reviews/00-workspace/D00-T01-s1.md:120`.
4. **open, P2**. **Path:** A developer interrupts a stalled Windows configure, or the configure timeout races with CMake exiting while a descendant still holds an output pipe. **Evidence:** Traced `scripts/tests/test_cmake_policies.py:54`. Only `TimeoutExpired` enters cleanup, so an interrupt can leave the process tree running. On timeout, `scripts/tests/test_cmake_policies.py:28` invokes `taskkill` by parent PID and ignores its exit status. If the parent has exited, `scripts/tests/test_cmake_policies.py:58` then drains the pipes without a deadline. The tree-teardown claim at `docs/reviews/00-workspace/D00-T01-s1.md:121` remains incomplete.
5. **closed**. One Windows test checks all four exact `__FILE__` values. Its prerequisite skip is visible, and the supplied gate reports that the test ran and passed. Evidence: `scripts/tests/test_cmake_policies.py:79`, `scripts/tests/test_cmake_policies.py:176`, the four equality checks cited in item 3, and `docs/reviews/00-workspace/D00-T01-s1.md:122`.

6. **New finding, P2. The repair dropped the whole-object checkout-root check.** **Path:** A consumer takes an SDK pin that still maps `__FILE__` correctly but embeds an absolute checkout path elsewhere in the object, for example through a compiler debug-path option. **Evidence:** Traced `scripts/tests/test_cmake_policies.py:109`, which selects only prefix-map flags for the probe compile at `scripts/tests/test_cmake_policies.py:120`, and `scripts/tests/test_cmake_policies.py:76`, which discards every object string outside the sentinels. The previous candidate checked the full strings output for checkout names. The unchanged obligation at `todo/00-workspace/TODO-01-standalone-sdk.md:65` requires that neither checkout root be embedded. Keep the exact sentinel comparisons and also inspect the object produced with the configured Release flags for both roots.

The TODO file has the same Git blob at both candidates. The supplied test and configure results were used as recorded.

LENS adversarial: findings  
LENS integration: findings  
LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P2  
RECONCILIATION: gaps

- Implemented: repaired whole-tree teardown in scripts/tests/test_cmake_policies.py using a Win32 Job Object (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE and TerminateJobObject) on BaseException with bounded pipe drain in ed789f38268043a682241ad9d90dc3ab6ce87a62
- Implemented: repaired whole-object checkout-root checks in scripts/tests/test_cmake_policies.py compiling with full configured Release flags (minus -flto=thin) and asserting no checkout root appears anywhere in llvm-strings alongside exact sentinel checks in ed789f38268043a682241ad9d90dc3ab6ce87a62

## Reconciliation review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:32:01Z
- Candidate: 1e40fdb3f5671a516592c5dd6023307741f9cc92
- Effort: low
- Lenses: adversarial, integration, plan-delivery, record
- Lines: 20
- Digest: f4ec9f0473f40379

1. **closed**. The supplied configure results report exit 0 and zero warnings for both Debug and Release, matching the writer’s record at `docs/reviews/00-workspace/D00-T01-s1.md:118`.

2. **closed**. The standalone test copies the candidate policies into a temporary project, configures it directly, then configures it through a Windows junction. Neither configure depends on a populated dependency cache, and junction creation failure fails the test. This supports the implementation recorded at `docs/reviews/00-workspace/D00-T01-s1.md:119`. Evidence at `scripts/tests/test_cmake_policies.py:301`, `scripts/tests/test_cmake_policies.py:318`, `scripts/tests/test_cmake_policies.py:336` and `scripts/tests/test_cmake_policies.py:339`.

3. **closed**. The probe extracts the complete sentinel-delimited value. All four assertions compare the resulting list for equality, so an extra directory prefix fails. This supports `docs/reviews/00-workspace/D00-T01-s1.md:120`. Evidence at `scripts/tests/test_cmake_policies.py:25`, `scripts/tests/test_cmake_policies.py:211`, `scripts/tests/test_cmake_policies.py:292`, `scripts/tests/test_cmake_policies.py:297`, `scripts/tests/test_cmake_policies.py:330` and `scripts/tests/test_cmake_policies.py:353`.

4. **open, P2. Windows process-tree teardown still has a launch race.** Path: A Windows configure starts a compiler or Ninja child before the test runner assigns CMake to its job, then stalls or is interrupted. Evidence: traced `scripts/tests/test_cmake_policies.py:103`, `scripts/tests/test_cmake_policies.py:110` and `scripts/tests/test_cmake_policies.py:112`. The process starts runnable, and the runner ignores the return value of `AssignProcessToJobObject`. A descendant created before assignment escapes the job. If assignment fails, even the parent remains outside it. Terminating the job at `scripts/tests/test_cmake_policies.py:117` cannot stop those processes. The whole-tree guarantee recorded at `docs/reviews/00-workspace/D00-T01-s1.md:151` remains unproven.

5. **closed**. One Windows test exercises both consumer mappings and both standalone mappings, with exact assertions at `scripts/tests/test_cmake_policies.py:292`, `scripts/tests/test_cmake_policies.py:297`, `scripts/tests/test_cmake_policies.py:330` and `scripts/tests/test_cmake_policies.py:353`. A missing toolchain produces a visible skip at `scripts/tests/test_cmake_policies.py:155`. The supplied gate reports that the test ran and passed, supporting `docs/reviews/00-workspace/D00-T01-s1.md:122`.

6. **open, P2. The whole-object scan still does not cover the configured Release object.** Path: A developer relies on the policy suite before taking an SDK pin into a Release build with ThinLTO. Evidence: traced `scripts/tests/test_cmake_policies.py:191`, which explicitly removes `-flto=thin`, and `scripts/tests/test_cmake_policies.py:199`, which creates the physical source outside the tested checkout. The `#line` directive at `scripts/tests/test_cmake_policies.py:202` exercises `__FILE__`, but compiler metadata can use the physical input path. The scan at `scripts/tests/test_cmake_policies.py:208` therefore cannot establish whether the configured Release artifact embeds a checkout root. The writer discloses the flag omission at `docs/reviews/00-workspace/D00-T01-s1.md:152`. The earlier reconciliation explicitly required the configured Release flags at `docs/reviews/00-workspace/D00-T01-s1.md:140`.

The section resolved successfully. Its TODO file has no diff between the failed and repaired candidates, so the promise at `todo/00-workspace/TODO-01-standalone-sdk.md:65` is unchanged. I used the supplied gate results without rerunning the file-producing tests.

LENS adversarial: findings  
LENS integration: findings  
LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P2  
RECONCILIATION: gaps

- Implemented: redesigned Windows process launch in scripts/tests/test_cmake_policies.py (gap 4 reopened twice) using atomic CreateProcessW(CREATE_SUSPENDED | CREATE_NO_WINDOW) -> checked AssignProcessToJobObject -> ResumeThread -> TerminateJobObject on timeout/exit/finally, with grandchild timeout regression test_run_kills_grandchild_on_timeout in bc9b2be246d1efe8eedc40bdbd49b473ce6b82ce
- Implemented: repaired whole-artifact Release scan in scripts/tests/test_cmake_policies.py by building full Release ThinLTO executables via cmake --build with physical sources inside each checkout and scanning the full linked binaries via llvm-strings in bc9b2be246d1efe8eedc40bdbd49b473ce6b82ce

## Reconciliation review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:37:12Z
- Candidate: 181c797c7f33ee830c42de580090fc191a917cb5
- Effort: low
- Lenses: adversarial, integration, plan-delivery, record
- Lines: 22
- Digest: f16051323b77908c

1. **Closed. Configure warning counts.** The supplied gates report exit 0 and zero warnings for both Debug and Release, matching the writer’s `Implemented` entry at `docs/reviews/00-workspace/D00-T01-s1.md:118`.

2. **Closed. Fresh-checkout standalone coverage.** The test creates its own source tree and copies the candidate policies at `scripts/tests/test_cmake_policies.py:419`. It configures the ordinary checkout at `scripts/tests/test_cmake_policies.py:444` and the junction at `scripts/tests/test_cmake_policies.py:460`. Neither requires a dependency cache. Junction creation failure fails the test at `scripts/tests/test_cmake_policies.py:457`. This verifies `docs/reviews/00-workspace/D00-T01-s1.md:119`.

3. **Closed. Extra path prefixes.** The assertions compare complete sentinel-delimited values at `scripts/tests/test_cmake_policies.py:449`, `scripts/tests/test_cmake_policies.py:465` and `scripts/tests/test_cmake_policies.py:497`. An extra directory changes the captured value and fails equality, as recorded at `docs/reviews/00-workspace/D00-T01-s1.md:120`.

4. **Open, P2. A failed job assignment leaves a suspended process alive.** **Path:** A Windows CI runner applies job restrictions that prevent assigning the newly created CMake process to the test’s job. **Evidence:** Traced suspended creation at `scripts/tests/test_cmake_policies.py:197`, the checked assignment failure at `scripts/tests/test_cmake_policies.py:226`, and cleanup at `scripts/tests/test_cmake_policies.py:257`. Cleanup terminates the empty job and closes the process and thread handles. Closing those handles does not terminate the unassigned process. The redesign fixes the race before resume, but the timeout regression at `scripts/tests/test_cmake_policies.py:352` exercises successful assignment only. The whole-tree teardown claim at `docs/reviews/00-workspace/D00-T01-s1.md:185` remains open.

5. **Closed. All four exact mappings run together.** The supplied gate reports the combined test passed. It checks the ordinary and junction standalone values individually and requires both consumer values in the same result at `scripts/tests/test_cmake_policies.py:449`, `scripts/tests/test_cmake_policies.py:465` and `scripts/tests/test_cmake_policies.py:499`. The prerequisite skip is explicit at `scripts/tests/test_cmake_policies.py:315`. This verifies `docs/reviews/00-workspace/D00-T01-s1.md:122`.

6. **Open, P2. The configured Release objects still go uninspected.** **Path:** An SDK consumer builds the static libraries with ThinLTO. A compiler-generated checkout path can survive in an archive member even when linking discards the metadata containing it. **Evidence:** Traced all three scans to `.exe` inputs at `scripts/tests/test_cmake_policies.py:448`, `scripts/tests/test_cmake_policies.py:464` and `scripts/tests/test_cmake_policies.py:496`. The writer accurately records executable inspection at `docs/reviews/00-workspace/D00-T01-s1.md:186`. It establishes the linked result, while the earlier review explicitly requires inspection of the configured Release object at `docs/reviews/00-workspace/D00-T01-s1.md:140`. The physical sources and full Release build repair the other two parts of this gap.

7. **New finding, P2. The grandchild regression can pass when its liveness query fails.** **Path:** A Windows test runner starts `tasklist`, but its process enumeration fails and it returns an error with empty stdout. **Evidence:** Traced `scripts/tests/test_cmake_policies.py:357` and `scripts/tests/test_cmake_policies.py:358`. The assertion checks only that stdout lacks the PID. A failed query therefore counts as proof of termination even if the grandchild survived. Require a successful query before accepting PID absence.

The section resolved successfully, and its TODO file has the same Git blob at the failed and repaired candidates. The promise at `todo/00-workspace/TODO-01-standalone-sdk.md:65` is unchanged. I used the supplied results for the file-producing gates.

LENS adversarial: findings  
LENS integration: findings  
LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P2  
RECONCILIATION: gaps

- Implemented: repaired unassigned suspended child cleanup in scripts/tests/test_cmake_policies.py by calling TerminateProcess(h_proc, 1) when AssignProcessToJobObject fails or before assignment in finally in c3735d64fbe983eff4402461e501c6646365eb94
- Implemented: repaired configured Release object inspection in scripts/tests/test_cmake_policies.py by lowering each configured Release ThinLTO .obj via clang++ -x ir -c to native COFF and scanning both lowered objects and linked executables via llvm-strings in c3735d64fbe983eff4402461e501c6646365eb94
- Implemented: repaired grandchild liveness query check in scripts/tests/test_cmake_policies.py to require tasklist exit code 0 and non-empty stdout before checking PID absence in c3735d64fbe983eff4402461e501c6646365eb94

## Reconciliation review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:44:25Z
- Candidate: 2b6ad01361428c9b62f6e1c23e2cb2cc61e2cfaa
- Effort: low
- Lenses: adversarial, integration, plan-delivery, record
- Lines: 24
- Digest: 6a6e00b9a3e939bc

1. **Closed. Configure warnings.** The supplied Debug and Release configure results each report exit 0 and zero warnings, matching the writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:118`.

2. **Closed. Fresh-checkout coverage.** The test copies the candidate policies into its own fixture, configures the ordinary checkout, and requires junction creation to succeed before configuring through it. Neither probe needs a dependency cache. Evidence at `scripts/tests/test_cmake_policies.py:437`, `scripts/tests/test_cmake_policies.py:462`, `scripts/tests/test_cmake_policies.py:481`, and `scripts/tests/test_cmake_policies.py:484`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:119`.

3. **Closed. Extra path prefixes.** Each probe compares the complete sentinel-delimited value for equality. An extra directory fails the assertion at `scripts/tests/test_cmake_policies.py:469`, `scripts/tests/test_cmake_policies.py:491`, `scripts/tests/test_cmake_policies.py:533`, or `scripts/tests/test_cmake_policies.py:534`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:120`.

4. **Closed. Windows process-tree teardown on assignment failure and timeout.** The child starts suspended, assignment failure directly terminates it, and only successful assignment reaches `ResumeThread`. Timeout terminates the job, and cleanup also handles an unassigned child. Evidence at `scripts/tests/test_cmake_policies.py:200`, `scripts/tests/test_cmake_policies.py:229`, `scripts/tests/test_cmake_policies.py:240`, `scripts/tests/test_cmake_policies.py:246`, and `scripts/tests/test_cmake_policies.py:262`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:221`.

5. **Closed. All four exact mappings.** The supplied gate ran the combined test. It checks ordinary standalone, junction standalone, consumer source and consumer SDK source at the four assertions cited in item 3. A missing toolchain produces a visible skip at `scripts/tests/test_cmake_policies.py:331`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:122`.

6. **Open, P1. A configured Release object contains the absolute checkout root, and the repaired gate passes.** **Path:** Ordinary SDK Release builds compile static-library members with ThinLTO at `cmake/ResoluteLinkPolicy.cmake:40`. **Evidence:** Ran `clang++.exe -x ir -S -emit-llvm $obj -o -` with the pinned compiler against the existing Release `typography.cpp.obj`. Its `source_filename` was `"D:/GitHub/Resolute-SDK/shared/resolute-ui/src/typography.cpp"`. The repair lowers each probe object to native COFF at `scripts/tests/test_cmake_policies.py:325` and scans only that derivative at `scripts/tests/test_cmake_policies.py:328`. The writer accurately records that procedure at `docs/reviews/00-workspace/D00-T01-s1.md:222`. It misses the path in the original bitcode, precisely the artifact required by `docs/reviews/00-workspace/D00-T01-s1.md:140` and `todo/00-workspace/TODO-01-standalone-sdk.md:65`.

7. **Closed. Failed liveness query.** The regression now requires `tasklist` to exit successfully and return nonempty output before it accepts PID absence. Evidence at `scripts/tests/test_cmake_policies.py:373`, `scripts/tests/test_cmake_policies.py:374`, and `scripts/tests/test_cmake_policies.py:375`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:223`.

**New finding, P2. The assignment-failure fix lacks a regression for the repaired path.** **Path:** A Windows CI host rejects nested job assignment. **Evidence:** Traced `scripts/tests/test_cmake_policies.py:229` and `scripts/tests/test_cmake_policies.py:262`. The regression at `scripts/tests/test_cmake_policies.py:368` requires the child to run and spawn a grandchild, so it exercises successful assignment only. Removing both unassigned-child termination calls would leave that test green.

The section resolved successfully. Its TODO file is identical at the failed and repaired candidates. I used the supplied results for file-producing gates.

LENS adversarial: findings  
LENS integration: findings  
LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P1  
RECONCILIATION: gaps

- Implemented: repaired Release bitcode object inspection in scripts/tests/test_cmake_policies.py by disassembling each configured Release ThinLTO .obj via clang++ -x ir -S -emit-llvm and asserting zero checkout-root leakage in every IR line outside upstream Clang's non-emitted ModuleID and source_filename header, plus lowered COFF .o and linked .exe scans in b0237745b18f41db91fd42c65f66815fffe6283d
- Implemented: added regression test_run_terminates_unassigned_child_on_job_assign_failure in scripts/tests/test_cmake_policies.py proving TerminateProcess kills the suspended child when AssignProcessToJobObject fails in b0237745b18f41db91fd42c65f66815fffe6283d

## Writer note: upstream Clang 23 ThinLTO bitcode `source_filename` header

Upstream Clang 23 with `-flto=thin` unconditionally writes the driver's raw input filename into the LLVM IR bitcode header (`; ModuleID =` and `source_filename =`) even when `-ffile-prefix-map`, `-ffile-compilation-dir=.`, and `-fcoverage-compilation-dir=.` are passed. Measured directly on a minimal probe with `clang++.exe -std=c++23 -O2 -flto=thin -ffile-prefix-map=<tmp>=. -S -emit-llvm <tmp>/probe.cpp -o -`: `@kP` (`__FILE__`) is remapped to `"probe.cpp\00"` and `!DIFile` is remapped, while `source_filename` remains `"<tmp>/probe.cpp"`. That IR header is never emitted into native COFF objects (`clang++ -x ir -c`) or linked PE executables (`AGENTS.md`: consumers ship one executable, never `.a` archives). `scripts/tests/test_cmake_policies.py` now inspects all three layers: the raw bitcode LLVM IR body (all globals, `!DIFile`, and metadata outside the two non-emitted header lines), the lowered native COFF `.o`, and the linked Release `.exe`.

## Reconciliation review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-30T10:49:34Z
- Candidate: 046fecf0a93154f5e3d3ada05369461fb9191093
- Effort: low
- Lenses: adversarial, integration, plan-delivery, record
- Lines: 24
- Digest: 4226d6cdc57ded67

1. **closed. Configure warning counts.** The supplied Debug and Release configure runs each report exit 0 and zero warnings, matching the writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:118`.

2. **closed. Fresh-checkout standalone coverage.** The test requires an ordinary standalone build to succeed, requires junction creation to succeed, and builds through the junction. Neither probe depends on a prior preset build. Evidence at `scripts/tests/test_cmake_policies.py:503`, `scripts/tests/test_cmake_policies.py:520`, and `scripts/tests/test_cmake_policies.py:526`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:119`.

3. **closed. Extra path prefixes.** Exact equality on each sentinel-delimited value rejects an extra directory in the mapped path. Evidence at `scripts/tests/test_cmake_policies.py:508`, `scripts/tests/test_cmake_policies.py:531`, `scripts/tests/test_cmake_policies.py:572`, and `scripts/tests/test_cmake_policies.py:573`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:120`.

4. **closed. Windows process-tree teardown.** The runner creates the child suspended, assigns it to the job before resuming it, terminates the job on timeout, and directly terminates an unassigned child during cleanup. This closes the earlier launch race and assignment-failure defect. Evidence at `scripts/tests/test_cmake_policies.py:200`, `scripts/tests/test_cmake_policies.py:229`, `scripts/tests/test_cmake_policies.py:240`, `scripts/tests/test_cmake_policies.py:246`, and `scripts/tests/test_cmake_policies.py:263`. Writer’s entries at `docs/reviews/00-workspace/D00-T01-s1.md:185` and `docs/reviews/00-workspace/D00-T01-s1.md:221`.

5. **closed. Four exact mappings in one run.** The supplied gate passed the combined test. It checks the ordinary and junction standalone executables separately and requires both consumer values in the linked consumer executable. Evidence at `scripts/tests/test_cmake_policies.py:512`, `scripts/tests/test_cmake_policies.py:535`, and `scripts/tests/test_cmake_policies.py:578`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:122`.

6. **open, P1. The configured Release object still embeds the checkout root, and the gate accepts it.** **Path:** An ordinary SDK Release build produces ThinLTO static-library members under `cmake/ResoluteLinkPolicy.cmake:40`. **Evidence:** I ran `reskit/llvm-mingw/bin/clang++.exe -x ir -S -emit-llvm build/release/sdk/resolute-ui/CMakeFiles/ResoluteUI_static.dir/src/typography.cpp.obj -o - | rg '^source_filename'`. It returned `source_filename = "D:/GitHub/Resolute-SDK/shared/resolute-ui/src/typography.cpp"`. The repaired test explicitly excludes that field at `scripts/tests/test_cmake_policies.py:336`. The writer discloses the exclusion at `docs/reviews/00-workspace/D00-T01-s1.md:260`. The note about what reaches the shipped executable does not close the whole-object obligation at `docs/reviews/00-workspace/D00-T01-s1.md:140` and `todo/00-workspace/TODO-01-standalone-sdk.md:65`.

7. **closed. Failed grandchild liveness query.** The regression requires `tasklist` to exit successfully and produce nonempty output before accepting PID absence. Evidence at `scripts/tests/test_cmake_policies.py:391` through `scripts/tests/test_cmake_policies.py:394`. Writer’s entry at `docs/reviews/00-workspace/D00-T01-s1.md:223`.

8. **open, P2. The assignment-failure regression proves a termination call occurred, but leaves the child’s exit unverified.** **Path:** A Windows CI host rejects job assignment and the suspended child requires direct termination. **Evidence:** Traced `scripts/tests/test_cmake_policies.py:405`, where the spy records the handle before calling the real API, through `scripts/tests/test_cmake_policies.py:414`, where a nonempty list satisfies the assertion. A call on the wrong handle that returns failure would still pass. The test exercises the intended branch, but the claim at `docs/reviews/00-workspace/D00-T01-s1.md:261` requires observing the created child terminate. A wait on a retained handle to that child would establish the outcome.

The section resolved successfully. Its TODO file has no diff between the failed completion candidate and the repaired candidate. I used the supplied results for the file-producing gates and independently inspected the existing Release object.

LENS adversarial: findings  
LENS integration: findings  
LENS plan-delivery: findings  
LENS record: findings  
HIGHEST: P1  
RECONCILIATION: gaps
