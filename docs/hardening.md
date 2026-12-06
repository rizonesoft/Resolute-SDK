# Memory-Safety Hardening Policy

Every consumer that includes `cmake/ResoluteSdk.cmake` inherits `cmake/ResoluteHardening.cmake` at directory scope (including fetched dependencies), with compile options and definitions language-scoped to C/C++ so Windows resource compilation (`.rc`) is unaffected.

## Options and what each stops

| Option | Scope | What it stops |
| --- | --- | --- |
| `_LIBCPP_HARDENING_MODE_FAST` | C++ (all) | Traps checked libc++ preconditions (`vector::operator[]`). |
| `_FORTIFY_SOURCE=2` | C/C++ (Release) | Bounds-checks standard C buffer calls where object sizes are known. |
| `-fstack-protector-strong` | C/C++ (all) | Detects stack buffer overflows before function return. |
| `-ftrivial-auto-var-init=zero` | C/C++ (all) | Zero-initializes automatic local variables on the stack. |
| `-mguard=cf` | C/C++ + link | Enables Control Flow Guard (`GUARD_CF` + `GuardCFFunctionCount > 0`). |
| `-Wl,-Xlink=-cetcompat` | Link (x86_64) | Marks image Intel CET compatible (`EX_CET_COMPAT`; `--cetcompat` refused). |

Note on `_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST`: checked subscript accesses such as `std::vector::operator[]` trap with `STATUS_ILLEGAL_INSTRUCTION` (`0xC000001D`); `std::vector::at()` still throws `std::out_of_range` and raw `.data()` pointers are not bounds-checked.

## Measured cost (2026-12-06)

Measured on Windows x86_64 with the pinned toolchain (`reskit/llvm-mingw` clang 23.1.1, CMake 4.4.3, Ninja) on `build/release/tests/resolute_tests.exe` and `reskit\cmake\bin\ctest.exe --preset release -LE hardening --output-on-failure`:

| Metric | Without policy | With policy | Delta |
| --- | --- | --- | --- |
| `resolute_tests.exe` size | 4,724,224 bytes | 4,902,400 bytes | +178,176 bytes (+3.77%) |
| Release CTest (`-LE hardening`) | 48.48 s (45.10 s real) | 51.32 s (51.19 s real) | +2.84 s (+5.86%) |

## Limits

This policy covers bounds checks (in checked libc++ operations), stack-smashing protection, uninitialized automatic variables, and control-flow integrity only. Lifetime errors (use-after-free, dangling pointers or references) are out of its reach and will be caught in tests by the AddressSanitizer preset planned in `D00 T01 §11` (not yet present in `CMakePresets.json`), never in a shipped binary. Because a hardening trap ends the process immediately, user-facing crash reporting belongs to the framework crash handler (`D02 T01 §1`).

## Verification

- `reskit\cmake\bin\ctest.exe --preset release -L hardening` runs `tests/hardening/oob_probe.cpp` and passes only on exit `0xC000001D`.
- `python scripts/hardening-check.py <executable>` verifies `DYNAMIC_BASE`, `HIGH_ENTROPY_VA`, `NX_COMPAT`, `GUARD_CF`, `GuardCFFunctionCount > 0`, and `EX_CET_COMPAT` via `reskit/llvm-mingw/bin/llvm-readobj.exe`.
- Both checks run in the `hardening` gate of `scripts/check-all.ps1` (`scripts/hardening-gate.ps1`), and `docs/conformance-profile.md` clause `C34` enforces `hardening-check.py` on every consumer executable.

## Recorded verification (2026-12-06)

- Rebuilt `oob_probe` control (`cmake/ResoluteHardening.cmake` at `9e83004da3e09812423710f6f1fe54682db151c2`): initial Release `ctest --preset release -L hardening --output-on-failure` passed (exit `0`, `1/1 Test #114: hardening_oob_probe Passed` on exit `0xC000001D`); temporarily removing `_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST` and reconfiguring/rebuilding `oob_probe` caused `ctest --preset release -L hardening --output-on-failure` to fail (exit `8`, `oob_probe` printed `UNEXPECTED_NO_TRAP` and exited `0`); restoring the definition and reconfiguring/rebuilding `oob_probe` returned `ctest` to pass (exit `0`, `1/1 Test #114: hardening_oob_probe Passed`).
- Real consumer launcher build (`Resolute` revision `fdbde06493a8edcc6dd960cc582dc483f3d74677`, SDK commit `6a3bcf189ea88e9a0684098c038498bda6ff0f05` inheriting `cmake/ResoluteHardening.cmake` from `9e83004da3e09812423710f6f1fe54682db151c2`): `sdk\reskit\cmake\bin\cmake.exe --preset release` and `sdk\reskit\cmake\bin\cmake.exe --build --preset release --target Resolute` succeeded cleanly including Windows resource compilation (`build/release/src/CMakeFiles/Resolute.dir/Resolute.rc.res`).
- Representative launcher compile command (`build/release/compile_commands.json`, `src/main.cpp`): includes `-D_FORTIFY_SOURCE=2`, `-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST`, `-fstack-protector-strong`, `-ftrivial-auto-var-init=zero`, and `-mguard=cf`.
- Launcher image verification: `python scripts/hardening-check.py D:\GitHub\Resolute\Bin\Release\Resolute.exe` printed `hardening-check: PASS D:\GitHub\Resolute\Bin\Release\Resolute.exe` (exit `0`).
