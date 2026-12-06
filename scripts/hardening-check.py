#!/usr/bin/env python3
"""Verify PE memory-safety hardening flags on a Windows executable (D00 T01 section 10).

Runs `llvm-readobj --file-headers --coff-load-config --coff-debug-directory <exe>`
and requires all six hardening invariants:
  - DYNAMIC_BASE (IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE)
  - HIGH_ENTROPY_VA (IMAGE_DLL_CHARACTERISTICS_HIGH_ENTROPY_VA)
  - NX_COMPAT (IMAGE_DLL_CHARACTERISTICS_NX_COMPAT)
  - GUARD_CF (IMAGE_DLL_CHARACTERISTICS_GUARD_CF)
  - GuardCFFunctionCount > 0
  - EX_CET_COMPAT (IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT)

Stdlib only. Exit 0 pass, 1 refusal or missing flag.
"""

from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

SDK_ROOT = Path(__file__).resolve().parent.parent

REQUIRED_FLAGS = (
    ("DYNAMIC_BASE", "IMAGE_DLL_CHARACTERISTICS_DYNAMIC_BASE"),
    ("HIGH_ENTROPY_VA", "IMAGE_DLL_CHARACTERISTICS_HIGH_ENTROPY_VA"),
    ("NX_COMPAT", "IMAGE_DLL_CHARACTERISTICS_NX_COMPAT"),
    ("GUARD_CF", "IMAGE_DLL_CHARACTERISTICS_GUARD_CF"),
    ("EX_CET_COMPAT", "IMAGE_DLL_CHARACTERISTICS_EX_CET_COMPAT"),
)

_GUARD_CF_COUNT_RE = re.compile(r"\bGuardCFFunctionCount\s*:\s*(0x[0-9A-Fa-f]+|\d+)\b")


def default_readobj() -> Path:
    candidates = [
        SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "llvm-readobj.exe",
        SDK_ROOT.parent / "reskit" / "llvm-mingw" / "bin" / "llvm-readobj.exe",
    ]
    for cand in candidates:
        if cand.is_file():
            return cand
    return candidates[0]


def check_readobj_output(text: str) -> list[str]:
    """Return list of missing hardening requirements from llvm-readobj output."""
    missing: list[str] = []
    for short_name, full_token in REQUIRED_FLAGS:
        if full_token not in text:
            missing.append(short_name)
    m = _GUARD_CF_COUNT_RE.search(text)
    if not m:
        missing.append("GuardCFFunctionCount")
    else:
        val_str = m.group(1)
        count = int(val_str, 16) if val_str.lower().startswith("0x") else int(val_str, 10)
        if count <= 0:
            missing.append(f"GuardCFFunctionCount (got {count}, require > 0)")
    return missing


def check_executable(exe: Path, readobj: Path | None = None) -> tuple[bool, list[str]]:
    """Run llvm-readobj on exe and return (ok, messages)."""
    if not exe.is_file():
        return False, [f"executable not found: {exe}"]
    try:
        header = exe.read_bytes()[:2]
    except OSError as exc:
        return False, [f"cannot read executable {exe}: {exc}"]
    if header != b"MZ":
        return False, [f"not a PE executable (missing MZ header): {exe}"]
    tool = readobj if readobj is not None else default_readobj()
    if not tool.is_file():
        return False, [f"llvm-readobj executable not found: {tool}"]
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    try:
        proc = subprocess.run(
            [
                str(tool),
                "--file-headers",
                "--coff-load-config",
                "--coff-debug-directory",
                str(exe),
            ],
            capture_output=True,
            text=True,
            errors="replace",
            creationflags=creationflags,
        )
    except OSError as exc:
        return False, [f"failed to run llvm-readobj ({tool}): {exc}"]
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        return False, [f"llvm-readobj failed (exit {proc.returncode}) on {exe}: {detail}"]
    missing = check_readobj_output(proc.stdout)
    if missing:
        return False, missing
    return True, []


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Check PE memory-safety hardening flags.")
    parser.add_argument("executable", help="Path to Windows PE executable to inspect")
    parser.add_argument(
        "--readobj",
        default=None,
        help="Path to llvm-readobj executable (default: pinned reskit/llvm-mingw/bin/llvm-readobj.exe)",
    )
    args = parser.parse_args(argv)
    exe = Path(args.executable)
    readobj = Path(args.readobj) if args.readobj else None
    ok, problems = check_executable(exe, readobj=readobj)
    if ok:
        print(f"hardening-check: PASS {exe}")
        return 0
    print(f"hardening-check: FAIL {exe}: missing/refused: {', '.join(problems)}")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
