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

This policy covers bounds checks (in checked libc++ operations), stack-smashing protection, uninitialized automatic variables, and control-flow integrity only. Lifetime errors (use-after-free, dangling pointers or references) are out of its reach in shipped binaries and are caught in tests by the AddressSanitizer preset (`cmake --preset asan`, `cmake --build --preset asan`, `ctest --preset asan`, added in `D00 T01 §11`). Because a hardening trap ends the process immediately, user-facing crash reporting belongs to the framework crash handler (`D02 T01 §1`).

## AddressSanitizer test preset (`RESOLUTE_SANITIZE=address`)

`cmake/ResoluteHardening.cmake` accepts `-DRESOLUTE_SANITIZE=address` (empty by default; any other value fails configure with `FATAL_ERROR`). It adds `-fsanitize=address -fno-omit-frame-pointer` (language-scoped to C/C++, never `.rc`) and links the dynamic ASan runtime (`libclang_rt.asan_dynamic-x86_64.dll`). Because that runtime is a DLL, ASan builds are test-only and must never ship.

- Static-policy linkage measurement (2026-12-06, pinned `reskit/llvm-mingw` clang 23.1.1): linking `uaf.cpp` with `-O1 -g -fsanitize=address -fno-omit-frame-pointer -static -static-libgcc -static-libstdc++` (and also with `-fstack-protector-strong -ftrivial-auto-var-init=zero -mguard=cf -Wl,-Xlink=-cetcompat`) exited `0` with zero linker errors or warnings; `llvm-readobj --coff-imports` showed `Name: libclang_rt.asan_dynamic-x86_64.dll`, and running with `reskit/llvm-mingw/x86_64-w64-mingw32/bin` on `PATH` reported `ERROR: AddressSanitizer: heap-use-after-free`. `cmake/ResoluteLinkPolicy.cmake` therefore stays unchanged and Release link lines are unaffected.
- Commands: `reskit\cmake\bin\cmake.exe --preset asan`, `reskit\cmake\bin\cmake.exe --build --preset asan`, `reskit\cmake\bin\ctest.exe --preset asan --output-on-failure` (plus `--preset asan-headful-visible` for headful cases). Both build and test presets prepend `reskit/llvm-mingw/x86_64-w64-mingw32/bin` to `PATH` so Catch2 post-build discovery and test runs find `libclang_rt.asan_dynamic-x86_64.dll` from a clean shell.
- Shipping guard: `python scripts/hardening-check.py <executable>` passes `--coff-imports` to `llvm-readobj` and exits `1` naming any `libclang_rt.asan` import, preventing an ASan build from passing conformance (`C34`) or shipping.
- Gate: `scripts/check-all.ps1` runs `scripts/asan-gate.ps1` as the `asan` gate (wrapped through `bosun run --` when `bosun` is on `PATH`).

## Verification

- `reskit\cmake\bin\ctest.exe --preset release -L hardening` runs `tests/hardening/oob_probe.cpp` and passes only on exit `0xC000001D`.
- `python scripts/hardening-check.py <executable>` verifies `DYNAMIC_BASE`, `HIGH_ENTROPY_VA`, `NX_COMPAT`, `GUARD_CF`, `GuardCFFunctionCount > 0`, `EX_CET_COMPAT`, and absence of `libclang_rt.asan` imports via `reskit/llvm-mingw/bin/llvm-readobj.exe`.
- Both checks run in the `hardening` gate of `scripts/check-all.ps1` (`scripts/hardening-gate.ps1`), and `docs/conformance-profile.md` clause `C34` enforces `hardening-check.py` on every consumer executable.

## Recorded verification (2026-12-06)

- Rebuilt `oob_probe` control (`cmake/ResoluteHardening.cmake` at `9e83004da3e09812423710f6f1fe54682db151c2`): initial Release `ctest --preset release -L hardening --output-on-failure` passed (exit `0`, `1/1 Test #114: hardening_oob_probe Passed` on exit `0xC000001D`); temporarily removing `_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST` and reconfiguring/rebuilding `oob_probe` caused `ctest --preset release -L hardening --output-on-failure` to fail (exit `8`, `oob_probe` printed `UNEXPECTED_NO_TRAP` and exited `0`); restoring the definition and reconfiguring/rebuilding `oob_probe` returned `ctest` to pass (exit `0`, `1/1 Test #114: hardening_oob_probe Passed`).
- Real consumer launcher build (`Resolute` revision `fdbde06493a8edcc6dd960cc582dc483f3d74677`, SDK commit `6a3bcf189ea88e9a0684098c038498bda6ff0f05` inheriting `cmake/ResoluteHardening.cmake` from `9e83004da3e09812423710f6f1fe54682db151c2`): `sdk\reskit\cmake\bin\cmake.exe --preset release` and `sdk\reskit\cmake\bin\cmake.exe --build --preset release --target Resolute` succeeded cleanly including Windows resource compilation (`build/release/src/CMakeFiles/Resolute.dir/Resolute.rc.res`).
- Representative launcher compile command (`build/release/compile_commands.json`, `src/main.cpp`): includes `-D_FORTIFY_SOURCE=2`, `-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST`, `-fstack-protector-strong`, `-ftrivial-auto-var-init=zero`, and `-mguard=cf`.
- Launcher image verification: `python scripts/hardening-check.py D:\GitHub\Resolute\Bin\Release\Resolute.exe` printed `hardening-check: PASS D:\GitHub\Resolute\Bin\Release\Resolute.exe` (exit `0`).
- Full 20-gate aggregate run (`da5882d328ca5ef39884c4a7262ff262ef125526`): hosted `gates.yml` (`https://github.com/rizonesoft/Resolute-SDK/actions/runs/47639966119`) ran `pwsh scripts/check-all.ps1` and passed all 20 gates (`scripts unit tests ok 828.1s`, `hardening ok 0.6s`, `asan ok 163.5s`, `check-all: 20 gate(s) ok`, exit `0`); local `pwsh -NoProfile -File scripts/check-all.ps1` also passed `asan ok` (`1247.9s`) and `hardening ok` (`0.9s`, with 2 unrelated loopback HTTP `Invoke-WebRequest` tests blocked locally by `http_proxy=http://127.0.0.1:8405`).
