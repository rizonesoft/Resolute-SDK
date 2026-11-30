# Tests

Catch2 v3. One suite for the shared UI library, icons, disposable fixtures, parity instrument, and focus-guard harness, run with `reskit\cmake\bin\ctest.exe --preset debug` and `--preset release`.

## Running them

```powershell
pwsh scripts/build.ps1 -Config Debug
reskit\cmake\bin\ctest.exe --preset debug --output-on-failure
pwsh scripts/build.ps1 -Config Release
reskit\cmake\bin\ctest.exe --preset release --output-on-failure
reskit\cmake\bin\ctest.exe --preset headful -N
```

## Tagging

Every `TEST_CASE` carries at least one tag naming its area (`[ui]`, `[dpi]`, `[render]`, `[icons]`, `[driven]`, `[fixtures]`, `[parity]`, `[fence]`, `[focus-hook]`, `[sdk-safety-audit]`, or `[headful]` paired with `[place:primary]`). Default presets (`debug`, `release`) exclude `[headful]` and fail if zero tests are discovered (`noTestsAction: error`). Headful cases run under `ctest --preset headful` (quiet-hours fence) or `ctest --preset headful-visible` (`RESOLUTE_HEADFUL=visible`).

## Assertions

A test asserting a system or window effect reads the effect back rather than trusting a helper return value. Any focus violation in the default tier fails the runner with exit code 5 even when Catch2 assertions pass.
