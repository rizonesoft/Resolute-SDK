## Plan review: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-12-01T06:03:48Z
- Candidate: 661f6b2353151a6f106ff9161f89427e4d688b2e
- Effort: medium
- Lenses: plan
- Lines: 26
- Digest: 3a183a071ea47bd0

1. **P1 | §9 lines 253, 265–266. Manifest values can direct writes or cleanup outside the consumer.** Path: A maintainer edits `conformance.json`, then runs elevated smoke or the release reproducibility check. Evidence: traced Resolute `scripts/smoke-run.py:1338`, which uses the tool name as a staging directory, `scripts/smoke-run.py:1128`, which uses it in a capture filename, and `scripts/conformance-check.py:809`, which selects executables that line 816 deletes. Those values currently come from a built-in table. Require both drivers to validate the manifest before any side effect, restrict tool names to safe path components, and verify resolved paths stay within their intended roots, including through Windows junctions. Test refusal with an outside sentinel that survives intact.

2. **P1 | §9 lines 265–267. A standalone release can pass with an undeclared shipped file or smoke the wrong build.** Path: RegStudio builds its executable in the configuration’s build tree. Evidence: traced RegStudio `CMakeLists.txt:31` and `CMakeLists.txt:37`. Resolute `scripts/conformance-check.py:167` searches only `src/CMakeLists.txt` and extension projects, while `scripts/conformance-check.py:204` scans only `Bin/Release` and skips the scan if it is absent. `scripts/smoke-run.py:1284` selects Debug by replacing the literal `Bin/Release`. Define how to locate the real CMake target, distribution directory and executable for each supported flavor. Prove an undeclared sibling file fails conformance and a Debug smoke run starts the Debug binary when both builds exist.

3. **P1 | §9 lines 261, 265, 267. The specified manifest omits inputs that decide which failures count.** Path: A maintainer describes a repair tool using exactly the five fields listed in item 2. Evidence: traced Resolute `scripts/conformance-check.py:186` and `:598` for the size budget, `:640` for `tidy_target`, and `:674` for `kind`, which determines whether repair clauses run. Specify these fields or their authoritative derivation, including allowed values. Exercise the public CLI with an over-budget executable, a repair tool, and missing or invalid policy fields. Require a named, nonzero refusal for a missing, malformed, unsupported-version, empty or duplicate inventory. “The check runs” cannot distinguish correct enforcement from skipped checks.

4. **P1 | §9 lines 253, 264–265. Profile ownership is unresolved after the move.** Path: A standalone tool evaluates the shared profile against its own TODO tree, where a launcher section ID can be absent or mean different work. Evidence: traced Resolute `docs/conformance-profile.md:34`, `scripts/profile-check.py:93`, and `scripts/conformance-check.py:125` and `:662`. Both checkers resolve owner sections, but the plan gives `--todo-root` only to `profile-check.py`. Its self-test supplies a substitute resolver at `scripts/profile-check.py:251`. Assign each reference an authoritative graph accessible from a standalone checkout and use it in both commands. Test the actual shipped profile, including a missing owner and a spent exception, from a consumer whose local graph differs.

5. **P1 | §9 lines 266–267, 272. Smoke can report success while skipping a shipped About dialog.** Path: RegStudio exposes **Help > About RegStudio** at `src/main.cpp:222` and handles it at `:910`. Evidence: traced Resolute `scripts/smoke-run.py:72`, `:89` and `:1139`. An unknown tool defaults to no About or Preferences, and the runner records About as absent without driving it. The manifest has no surface declarations. Specify per-tool expectations and how each supported surface is invoked. Read back the report and require RegStudio’s dialog to open and dismiss. A fixture that ignores the same command must produce a failed row and nonzero exit. A report merely existing proves neither result.

6. **P1 | §9 lines 253, 266, 272. The elevated run lacks an end-to-end trust and ownership check.** Path: An operator registers smoke for the launcher, then checks, runs or removes it from a second consumer. Evidence: traced Resolute `tools/elevated-smoke.ps1:49`, `:51` and `:57` to a shared task, staging directory and registry manifest. Lines 190–193 separately verify and copy drivers before executing their protected snapshots. Line 1819 removes the scheduled task. Define how registration binds the SDK drivers and consumer root, how a second consumer is isolated or refused, and how an existing launcher registration is migrated. Exercise `-Register`, `-Check`, `-Run` and `-Remove`, including changed-driver refusal and preservation of the other consumer’s registration. Resolute `.github/workflows/gates.yml:8` explicitly excludes elevated smoke, so green CI cannot prove this path.

7. **P2 | §9 lines 265, 269, 272. RegStudio’s completion check already passes without the feature.** Path: A maintainer clones RegStudio and fetches the SDK named in its pin. Evidence: ran `git show f55da6e:sdk.json`, which returned `d23b8b8ee4b95bee69090c012d96d6c2b1ea6f49`. `git ls-tree -r --name-only f55da6e -- todo/.tidy-baseline scripts/tidy-ratchet.py scripts/build.ps1` returned no paths. RegStudio `CMakeLists.txt:10` still includes `../../sdk`, while Resolute `scripts/conformance-check.py:564`, `:642` and `:862` require a ratchet, baseline and build command. Bump RegStudio’s pin, resolve those build and analysis dependencies, and prove a clean standalone build followed by real conformance and smoke. Its sources having moved proves none of that.

8. **P2 | §9 lines 253, 267–268. The nightly caller is named at the wrong path, and its regression proof has no assigned home.** Path: Resolute’s nightly job invokes Debug smoke after the old driver is removed. Evidence: traced Resolute `tools/nightly.ps1:246`; the plan names `scripts/nightly.ps1`. The existing smoke self-test also reads the launcher’s nightly script at `scripts/smoke-run.py:1725` and `:1774`. Update the actual caller, keep the nightly-specific assertions in Resolute, and exercise that caller against the pinned SDK from its worktree. The SDK fixture test and launcher CI can both pass while nightly is broken.

9. **P2 | §9 lines 267, 272. “Each fails when its fixture is broken” does not prove the public commands preserve their behavior.** Path: A consumer runs from outside its repository, selects a tool or flavor, or requests a reproducibility check before release. Evidence: traced Resolute `scripts/conformance-check.py:803` and `:1367` to a separate `--repro-check` path using the global inventory, and `scripts/smoke-run.py:1424` to the `--list-tools` output consumed by `tools/elevated-smoke.ps1:1712`. Require CLI tests with distinct SDK, consumer and working directories. Verify explicit root and default-root selection, exact listed names and executable paths, unknown-tool refusal, and reproducibility success and mismatch across two clean builds. Breaking one unspecified fixture cannot establish those contracts.

10. **P2 | §9 lines 268–270. Consumer CI needs a published SDK commit before the plan creates it.** Path: GitHub fetches the launcher’s new `sdk.json` pin on a clean runner. Evidence: traced Resolute `.github/workflows/gates.yml:48` and `:53`. Item 5 requires green CI before item 7 commits the SDK, and `CONTRIBUTING.md:17` and `:21` require a separate changelog commit citing the implementation hash. Commit the SDK change, record its verified hash in the follow-up `docs:` commit, publish both, then update the consumer pins and verify CI at the exact consumer commit.

11. **P2 | §9 lines 253, 268. Operator instructions still invoke files the plan deletes.** Path: A maintainer follows Resolute’s testing guide for manual or elevated smoke. Evidence: traced Resolute `docs/testing.md:29`, `:30` and `:99`, which give the old command paths, and `:104`, which describes driver registration. Update those commands and document the manifest fields, root selection, and registration migration. Verify the documented invocations against the pinned checkout.

LENS plan: findings  
HIGHEST: P1  
PLAN: gaps  
OVERALL: needs-attention

- Planned: #1 (shared stdlib `scripts/lib/conformance_config.py` validating `conformance.json` before side effects, safe tool-name regex + reserved-name rejection, and lexical + resolved-path containment inside `consumer_root` blocking Windows junction escapes, tested with an outside sentinel) in b219327
- Planned: #2 (explicit `cmake_lists`, `dist_dir` always scanned, and `debug_exe` per tool so standalone build-tree layouts like RegStudio are checked and Debug smoke runs the Debug binary) in b219327
- Planned: #3 (full required policy fields `schema_version`, `target`, `source_dir`, `exe`, `debug_exe`, `dist_dir`, `kind`, `budget`, `tidy_target`, `shipped`, `surfaces`, with named nonzero refusals for invalid manifests, over-budget exes, and repair-tool clauses) in b219327
- Planned: #4 (authoritative `docs/conformance-owners.json` beside `docs/conformance-profile.md` plus `--todo-root` on both `profile-check.py` and `conformance-check.py`, tested for missing owner and spent exception from a consumer with a different local graph) in b219327
- Planned: #5 (per-tool `surfaces` declarations in `conformance.json` driving About/Preferences in `smoke-run.py` and failing nonzero when ignored, verified against RegStudio's Help > About RegStudio) in b219327
- Planned: #6 (per-consumer `-ConsumerRoot` slug/task/staging/registry isolation, hash-pinning SDK drivers + `conformance.json`, legacy migration, and `-SelfTest` in `tools/elevated-smoke.ps1`) in b219327
- Planned: #7 (fix RegStudio `CMakeLists.txt`, bump RegStudio `sdk.json`, add `conformance.json`, and prove clean standalone build + real conformance + real smoke) in b219327
- Planned: #8 (update Resolute `tools/nightly.ps1:246` and move nightly-specific self-test assertions out of SDK's `smoke-run.py` into Resolute) in b219327
- Planned: #9 (add `scripts/tests/test_conformance_smoke.py` exercising public CLIs from a distinct third cwd covering `--root`, `--list-tools`, unknown-tool refusal, and `--repro-check`) in b219327
- Planned: #10 (publish SDK implementation + `CHANGELOG.md` `docs:` commit to `Resolute-SDK` `origin/main` BEFORE updating consumer pins and verifying consumer CI) in b219327
- Planned: #11 (update Resolute `docs/testing.md` and document `conformance.json` fields, `--root`, and registration migration in `docs/conformance-profile.md`) in b219327


## Completion Review (2026-12-01, candidate `86fa9dd161fd0e401c2ae730df37ce38cb67bd83`)

Reviewer: `astra` (`codex`, `gpt-6.2-astra`, `effort: low`). Receipt: `docs/reviews/d00-t01-s9.json`. Verdict: `COMPLETION: gaps` (`HIGHEST: P1`).

1. `missing-in-scope` **P1** Real RegStudio smoke is checked complete despite the recorded blocked run (`requireAdministrator`).
2. `missing-in-scope` **P1** RegStudio's `conformance.json` omitted `title_contains` for `surfaces.about`.
3. `missing-in-scope` **P2** Resolute CI result for `5148c8eb` lacked recorded green run IDs.
4. `in-scope` **P1** Match the direct smoke check on the elevated executable.
5. `in-scope` **P1** Require the real About dialog title to pass and a wrong-title dialog to fail.

- Filed: D00 T01 §14 (Elevated standalone smoke proof for RegStudio with `Needs: windows-host, display-session, operator`, because `RegStudio.exe` carries `requireAdministrator` and registering `\Resolute\ElevatedSmoke-regstudio-d6672125` requires interactive operator UAC consent; covers #1 and #4)
- Implemented: #2 & #5 (`title_contains: "About RegStudio"` added to `D:\GitHub\Resolute_Bin\RegStudio\conformance.json` at `6074ed8`, and `test_about_title_contains_rejects_wrong_dialog_and_accepts_matching_dialog` added in `scripts/tests/test_conformance_smoke.py` proving wrong-title `#32770` dialog fails and matching-title dialog passes)
- Implemented: #3 (recorded Resolute `5148c8eb` green GitHub Actions `gates` run `46598271431` and `plan-gates` run `46598268001` in `todo/00-workspace/TODO-01-standalone-sdk.md`)


## Reconciliation 1 (2026-12-01, candidate `4ed0be6492a2431bccf532e5334e6ebd3f674d0d`)

Reviewer: `astra` (`codex`, `gpt-6.2-astra`, `effort: low`). Receipt: `docs/reviews/d00-t01-s9.json`. Verdict: `RECONCILIATION: gaps` (`HIGHEST: P1`).

- #2 closed (`title_contains: "About RegStudio"` at `6074ed8`).
- #3 closed (`Resolute` `5148c8eb` green `gates` run `46598271431` and `plan-gates` run `46598268001`).
- Implemented: #5 (`test_about_title_contains_rejects_wrong_dialog_and_accepts_matching_dialog` now runs through `smoke_mod.main(["--root", str(consumer), "--visible"])`, proving `rc == 1` and `Suite verdict: **fail**` on wrong dialog title `'Error'` and `rc == 0` and `Suite verdict: **pass**` on matching title `'About TitleApp'`).
- Implemented: #6 (restored exact promised contract wording on `todo/00-workspace/TODO-01-standalone-sdk.md:271` and moved the CI evidence into a dated `**Corrected 2026-12-01:**` note so `section_contract` matches `86fa9dd`).
- Filed: D00 T01 §14 (covers #1 and #4: `RegStudio.exe` carries `requireAdministrator` in its manifest, so an unelevated autonomous session cannot bypass UAC; elevated standalone RegStudio smoke requires operator UAC consent to register `\Resolute\ElevatedSmoke-regstudio-d6672125` and is tracked in `D00 T01 §14` with `Needs: operator`).
