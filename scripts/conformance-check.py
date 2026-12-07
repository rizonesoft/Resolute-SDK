#!/usr/bin/env python3
"""Evaluate the conformance profile against every shipped tool.

Owner: D07 T01 section 3. Reports one matrix cell per tool per clause
of docs/conformance-profile.md: PASS, FAIL, EXC (dated exception), or
NYE (not yet evaluable). A clause fails the gate only when its owner
section has shipped; an open owner reports NYE with the owner named,
never a pass. A shipped owner with no evaluator in the table below
is a checker error, so an owner shipping without extending this
check turns the gate red instead of leaving a silent cell. Beyond
the clauses, the section's own checks gate: inventory reconciliation,
shipped-set composition, PE dependency policy, size budgets, and
duplicate repair subjects.

Stdlib only, like every TODO tool. Exit 0 pass, 1 refusal.
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os as _os
import re
import shutil
import stat as _stat
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


class Refusal(Exception):
    """A named reason the check will not pass."""


SDK_ROOT = Path(__file__).resolve().parent.parent


def _load_conformance_config():
    path = Path(__file__).resolve().parent / "lib" / "conformance_config.py"
    spec = importlib.util.spec_from_file_location("conformance_config", path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


_cc = _load_conformance_config()


def load_consumer_config(consumer_root: Path) -> dict:
    """Load and validate `<consumer_root>/conformance.json`, translating ConfigError to Refusal."""
    try:
        return _cc.load_conformance_config(consumer_root)
    except _cc.ConfigError as exc:
        raise Refusal(str(exc)) from None


SELF_SECTION = "D07 T01 \u00a73"

_TEST_SUBDIRS = frozenset({"tests", "test"})


def _parse_codemodel_reply(
    reply_dir: Path, source_root: Path, root_res: Path, bdir: Path
) -> tuple[dict[str, str], set[str], set[str], set[Path]]:
    """Parse a CMake File API codemodel-v2 reply for its Release configuration."""
    norm_cmp = (lambda s: s.lower()) if sys.platform == "win32" else (lambda s: s)
    cm_files = sorted(reply_dir.glob("codemodel-v2-*.json"))
    if not cm_files:
        raise Refusal(f"CMake File API refresh did not produce codemodel-v2 reply in {bdir}")
    try:
        cm_data = json.loads(cm_files[-1].read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as exc:
        raise Refusal(f"CMake File API codemodel-v2 reply unreadable in {bdir}: {exc}") from None
    configs = cm_data.get("configurations") or []
    if not configs:
        raise Refusal(f"CMake File API codemodel-v2 reply in {bdir} contains no configurations")
    chosen_cfg = next(
        (c for c in configs if str(c.get("name") or "").strip().lower() == "release"),
        None,
    )
    if chosen_cfg is None:
        raise Refusal(
            f"CMake File API codemodel-v2 reply in {bdir} has no Release configuration after refresh"
        )
    covered_dirs: set[Path] = {source_root.resolve()}
    for dentry in chosen_cfg.get("directories") or []:
        d_raw = str(dentry.get("source") or ".").strip() or "."
        dp = Path(d_raw)
        covered_dirs.add(dp.resolve() if dp.is_absolute() else (source_root / dp).resolve())
    prod_exes: dict[str, str] = {}
    test_exes: set[str] = set()
    test_dlls: set[str] = set()
    skip_ext = frozenset({"sdk", "third_party", "external", "_deps"})
    for tref in chosen_cfg.get("targets") or []:
        jf = tref.get("jsonFile")
        if not jf:
            raise Refusal(f"CMake File API codemodel-v2 target entry missing jsonFile in {bdir}")
        tp = reply_dir / jf
        if not tp.is_file():
            raise Refusal(f"CMake File API target reply missing: {tp}")
        try:
            tdata = json.loads(tp.read_text(encoding="utf-8"))
        except (OSError, UnicodeError, json.JSONDecodeError) as exc:
            raise Refusal(f"CMake File API target reply unreadable ({tp}): {exc}") from None
        tname = str(tdata.get("name") or "")
        ttype = str(tdata.get("type") or "")
        src_rel = str((tdata.get("paths") or {}).get("source") or ".")
        src_p = Path(src_rel)
        src_path = src_p.resolve() if src_p.is_absolute() else (source_root / src_p).resolve()
        try:
            rel_from_root = src_path.relative_to(root_res)
        except ValueError:
            continue
        parts_low = [p.lower() for p in rel_from_root.parts]
        if any(p in skip_ext for p in parts_low):
            continue
        in_test = any(p in _TEST_SUBDIRS for p in parts_low)
        cm_loc = (rel_from_root / "CMakeLists.txt").as_posix() if rel_from_root.parts else "CMakeLists.txt"
        art_rels: set[str] = set()
        for a in tdata.get("artifacts") or []:
            raw_ap = str(a.get("path") or "").strip()
            if not raw_ap:
                continue
            ap = Path(raw_ap)
            resolved_ap = ap.resolve() if ap.is_absolute() else (bdir / ap).resolve()
            try:
                art_rels.add(norm_cmp(resolved_ap.relative_to(root_res).as_posix()))
            except ValueError:
                continue
        if in_test:
            if ttype == "EXECUTABLE":
                test_exes.update(art_rels)
            elif ttype in {"SHARED_LIBRARY", "MODULE_LIBRARY"}:
                test_dlls.update(art_rels)
        else:
            if ttype == "EXECUTABLE":
                prod_exes[tname] = cm_loc
    return prod_exes, test_exes, test_dlls, covered_dirs


_PROTECTED_CMAKE_CACHE_KEYS = frozenset({
    "CMAKE_BUILD_TYPE",
    "CMAKE_C_COMPILER_WORKS",
    "CMAKE_CXX_COMPILER_WORKS",
})


def _resolve_build_preset_to_configure_preset(root_res: Path | None, preset_name: str) -> str | None:
    """Resolve a CMake buildPreset name to its configurePreset via CMakePresets.json / CMakeUserPresets.json,
    recursively loading `include` files and following `buildPresets` `inherits` chains with fail-closed
    semantics on any unreadable include or missing inherited parent."""
    if root_res is None:
        return None
    presets_by_name: dict[str, dict] = {}
    visited_files: set[Path] = set()
    include_error = False

    def _load_preset_file(p: Path) -> None:
        nonlocal include_error
        p_res = p.resolve()
        if p_res in visited_files:
            return
        visited_files.add(p_res)
        try:
            data = json.loads(p_res.read_text(encoding="utf-8"))
        except (OSError, UnicodeError, json.JSONDecodeError):
            include_error = True
            return
        if not isinstance(data, dict):
            include_error = True
            return
        raw_includes = data.get("include")
        if raw_includes is not None and not isinstance(raw_includes, list):
            include_error = True
            return
        for raw_inc in raw_includes or []:
            if not isinstance(raw_inc, str):
                include_error = True
                return
            inc_str = raw_inc.strip()
            if not inc_str or "${" in inc_str or "$env{" in inc_str or "$penv{" in inc_str:
                include_error = True
                return
            inc_p = Path(inc_str)
            target = inc_p if inc_p.is_absolute() else (p_res.parent / inc_p)
            if not target.is_file():
                include_error = True
                return
            _load_preset_file(target)
            if include_error:
                return
        raw_bps = data.get("buildPresets")
        if raw_bps is not None and not isinstance(raw_bps, list):
            include_error = True
            return
        for bp in raw_bps or []:
            if not isinstance(bp, dict):
                include_error = True
                return
            name = str(bp.get("name") or "").strip()
            if name:
                presets_by_name[name] = bp

    for fname in ("CMakePresets.json", "CMakeUserPresets.json"):
        p = root_res / fname
        if p.is_file():
            _load_preset_file(p)
            if include_error:
                return None

    visiting: set[str] = set()

    def _find_cp(name: str) -> tuple[str | None, bool]:
        """Return (configurePreset, ok). ok is False if any referenced parent preset is missing or cyclic."""
        if name in visiting or name not in presets_by_name:
            return None, False
        visiting.add(name)
        try:
            bp = presets_by_name[name]
            found_cp = str(bp.get("configurePreset") or "").strip() or None
            inh = bp.get("inherits")
            if inh is None:
                parents: list[str] = []
            elif isinstance(inh, str):
                parents = [inh]
            elif isinstance(inh, list) and all(isinstance(x, str) for x in inh):
                parents = list(inh)
            else:
                return None, False
            for parent in parents:
                res, ok = _find_cp(parent.strip())
                if not ok:
                    return None, False
                if found_cp is None and res:
                    found_cp = res
            return found_cp, True
        finally:
            visiting.discard(name)

    cp, ok = _find_cp(preset_name)
    return cp if ok else None


_HARMLESS_CMAKE_CONFIGURE_FLAGS = frozenset({
    "-Wdev",
    "-Wno-dev",
    "-Wdeprecated",
    "-Wno-deprecated",
    "--warn-uninitialized",
    "--no-warn-unused-cli",
    "--fresh",
    "--log-context",
})


def _resolve_cmake_file_arg(raw_path: str, root_res: Path | None) -> str:
    p = Path(raw_path)
    if root_res is not None and not p.is_absolute():
        return str((root_res / p).resolve())
    return raw_path


def _resolve_sdk_cmake(root_res: Path | None) -> Path | None:
    sdk_candidates = [
        Path(__file__).resolve().parents[1],
        Path(__file__).resolve().parents[2],
    ]
    if root_res is not None:
        sdk_candidates.extend([root_res / "sdk", root_res])
    return next(
        (
            c / "reskit" / "cmake" / "bin" / "cmake.exe"
            for c in sdk_candidates
            if (c / "reskit" / "cmake" / "bin" / "cmake.exe").is_file()
        ),
        None,
    )


def _resolve_build_cmake_executable(
    cmd0: str,
    root_res: Path | None,
) -> tuple[str | None, str | None]:
    """Resolve build_command[0] to the exact CMake binary it invokes, or return (None, refusal)."""
    cmd0_lower = cmd0.lower()
    if cmd0_lower in {"cmake", "cmake.exe"}:
        which_cmd0 = shutil.which(cmd0)
        if which_cmd0:
            wp = Path(which_cmd0)
            if wp.name.lower() not in {"cmake", "cmake.exe"}:
                return None, (
                    f"build_command ('{cmd0}') resolves on PATH to non-binary wrapper '{which_cmd0}' "
                    "whose internal CMake configure options cannot be recovered after cleaning the "
                    "Release build tree; keep the configured Release build tree"
                )
            return str(wp.resolve()), None
        sdk_cmake = _resolve_sdk_cmake(root_res)
        if sdk_cmake is not None:
            return str(sdk_cmake.resolve()), None
        return None, (
            f"build_command ('{cmd0}') could not be resolved on PATH or in reskit/; "
            "keep the configured Release build tree"
        )
    p0 = Path(cmd0)
    if p0.name.lower() in {"cmake", "cmake.exe"}:
        p0_res = (root_res / p0).resolve() if (root_res is not None and not p0.is_absolute()) else p0.resolve()
        parts_lower = tuple(part.lower() for part in p0.parts)
        if len(parts_lower) >= 4 and parts_lower[-4:] == ("reskit", "cmake", "bin", "cmake.exe") and p0_res.is_file():
            return str(p0_res), None
        which_cmake = shutil.which("cmake")
        if which_cmake:
            try:
                wp = Path(which_cmake).resolve()
                if wp.name.lower() in {"cmake", "cmake.exe"} and _os.path.normcase(str(p0_res)) == _os.path.normcase(str(wp)):
                    return str(p0_res), None
            except OSError:
                pass
    return None, (
        f"build_command ('{cmd0}') is an opaque build script/command whose internal CMake "
        "configure options cannot be recovered after cleaning the Release build tree; "
        "keep the configured Release build tree"
    )


def _extract_cmake_configure_args(
    argv: list[str] | tuple[str, ...] | None,
    root_res: Path | None = None,
    *,
    is_cli_args: bool = False,
) -> tuple[list[str], str | None]:
    """Extract CMake configure arguments from a build_command or --cmake-arg list using a strict
    fail-closed allowlist. Returns (cmake_args, opaque_reason). Any opaque script, non-configure
    CMake mode, unresolvable `cmake --build` invocation, or unrecognized configure flag returns a
    non-None opaque_reason so ephemeral configure fails closed instead of silently dropping flags."""
    if not argv:
        return [], None
    toks = [str(t) for t in argv]
    if not is_cli_args:
        _resolved_bin, bin_err = _resolve_build_cmake_executable(toks[0], root_res)
        if bin_err:
            return [], bin_err
    is_build_invocation = (not is_cli_args) and ("--build" in toks[1:])
    out: list[str] = []
    source_dirs: list[Path] = []
    saw_build_preset = False
    i = 0 if is_cli_args else 1
    n = len(toks)

    def _record_source_dir(raw_src: str) -> str | None:
        sp = Path(raw_src)
        if root_res is not None and not sp.is_absolute():
            sp = (root_res / sp).resolve()
        else:
            sp = sp.resolve()
        if root_res is not None:
            try:
                sp.relative_to(root_res)
            except ValueError:
                return (
                    f"build_command source directory '{raw_src}' escapes consumer root; "
                    "keep the configured Release build tree"
                )
        if not (sp / "CMakeLists.txt").is_file():
            return (
                f"build_command source directory '{raw_src}' has no CMakeLists.txt; "
                "keep the configured Release build tree"
            )
        if sp not in source_dirs:
            source_dirs.append(sp)
        return None
    while i < n:
        tok = toks[i]
        if tok == "--preset":
            if i + 1 >= n:
                return [], "build_command has '--preset' without a preset name; keep the configured Release build tree"
            pname = toks[i + 1]
            if is_build_invocation:
                saw_build_preset = True
                cp = _resolve_build_preset_to_configure_preset(root_res, pname)
                if not cp:
                    return [], (
                        f"build_command uses 'cmake --build --preset {pname}' whose configurePreset "
                        "could not be resolved from CMakePresets.json/CMakeUserPresets.json; "
                        "keep the configured Release build tree"
                    )
                out.append(f"--preset={cp}")
            else:
                out.append(f"--preset={pname}")
            i += 2
            continue
        if tok.startswith("--preset=") and len(tok) > len("--preset="):
            pname = tok[len("--preset="):]
            if is_build_invocation:
                saw_build_preset = True
                cp = _resolve_build_preset_to_configure_preset(root_res, pname)
                if not cp:
                    return [], (
                        f"build_command uses 'cmake --build --preset={pname}' whose configurePreset "
                        "could not be resolved from CMakePresets.json/CMakeUserPresets.json; "
                        "keep the configured Release build tree"
                    )
                out.append(f"--preset={cp}")
            else:
                out.append(tok)
            i += 1
            continue
        if is_build_invocation:
            i += 1
            continue
        if tok == "-C":
            if i + 1 >= n:
                return [], "build_command has '-C' without an initial-cache file path; keep the configured Release build tree"
            out.extend(["-C", _resolve_cmake_file_arg(toks[i + 1], root_res)])
            i += 2
            continue
        if tok.startswith("-C") and len(tok) > 2:
            out.extend(["-C", _resolve_cmake_file_arg(tok[2:], root_res)])
            i += 1
            continue
        if tok == "--toolchain":
            if i + 1 >= n:
                return [], "build_command has '--toolchain' without a toolchain file path; keep the configured Release build tree"
            out.extend(["--toolchain", _resolve_cmake_file_arg(toks[i + 1], root_res)])
            i += 2
            continue
        if tok.startswith("--toolchain=") and len(tok) > len("--toolchain="):
            out.extend(["--toolchain", _resolve_cmake_file_arg(tok[len("--toolchain="):], root_res)])
            i += 1
            continue
        if tok in {"-G", "-A", "-T"}:
            if i + 1 >= n:
                return [], f"build_command has '{tok}' without a value; keep the configured Release build tree"
            out.extend([tok, toks[i + 1]])
            i += 2
            continue
        if (tok.startswith("-G") or tok.startswith("-A") or tok.startswith("-T")) and len(tok) > 2:
            out.extend([tok[:2], tok[2:]])
            i += 1
            continue
        if tok in {"-D", "-U"}:
            if i + 1 >= n:
                return [], f"build_command has '{tok}' without a cache variable; keep the configured Release build tree"
            val = toks[i + 1]
            key = val.split("=", 1)[0].split(":", 1)[0].strip()
            if key and key not in _PROTECTED_CMAKE_CACHE_KEYS:
                out.append(f"{tok}{val}")
            i += 2
            continue
        if (tok.startswith("-D") or tok.startswith("-U")) and len(tok) > 2:
            val = tok[2:]
            key = val.split("=", 1)[0].split(":", 1)[0].strip()
            if key and key not in _PROTECTED_CMAKE_CACHE_KEYS:
                out.append(tok)
            i += 1
            continue
        if not is_cli_args:
            if tok == "-S":
                if i + 1 >= n:
                    return [], "build_command has '-S' without a value; keep the configured Release build tree"
                src_err = _record_source_dir(toks[i + 1])
                if src_err:
                    return [], src_err
                i += 2
                continue
            if tok.startswith("-S") and len(tok) > 2:
                src_err = _record_source_dir(tok[2:])
                if src_err:
                    return [], src_err
                i += 1
                continue
            if tok in {"-B", "--log-level"}:
                if i + 1 >= n:
                    return [], f"build_command has '{tok}' without a value; keep the configured Release build tree"
                i += 2
                continue
            if tok.startswith("-B") and len(tok) > 2:
                i += 1
                continue
            if tok in _HARMLESS_CMAKE_CONFIGURE_FLAGS or tok.startswith("--log-level="):
                i += 1
                continue
            if not tok.startswith("-"):
                src_err = _record_source_dir(tok)
                if src_err:
                    return [], src_err
                i += 1
                continue
        return [], (
            f"unsupported CMake configure flag '{tok}' whose effect cannot be verified after "
            "cleaning the Release build tree; keep the configured Release build tree"
        )
    if is_build_invocation and not saw_build_preset:
        return [], (
            "build_command invokes 'cmake --build' without a resolvable --preset; "
            "keep the configured Release build tree"
        )
    if len(source_dirs) > 1:
        return [], (
            "build_command specifies multiple conflicting source directories; "
            "keep the configured Release build tree"
        )
    if len(source_dirs) == 1:
        out.extend(["-S", str(source_dirs[0])])
    return out, None


def _query_ephemeral_cmake_codemodel(
    entry_dir: Path,
    root_res: Path,
    cmake_args: list[str] | tuple[str, ...] | None = None,
    opaque_build_reason: str | None = None,
    cmake_executable: str | None = None,
) -> tuple[dict[str, str], set[Path]]:
    """Configure an isolated temporary Release CMake File API tree for entry_dir without mutating root_res."""
    if opaque_build_reason:
        raise Refusal(
            f"cannot verify staged distribution under {entry_dir} without a configured Release "
            f"CMake build tree: {opaque_build_reason}"
        )
    sdk_candidates = [
        Path(__file__).resolve().parents[1],
        Path(__file__).resolve().parents[2],
        root_res / "sdk",
        root_res,
    ]
    cmake_exe = _resolve_sdk_cmake(root_res)
    ninja_exe = next((c / "reskit" / "ninja" / "ninja.exe" for c in sdk_candidates if (c / "reskit" / "ninja" / "ninja.exe").is_file()), None)
    cxx_exe = next((c / "reskit" / "llvm-mingw" / "bin" / "clang++.exe" for c in sdk_candidates if (c / "reskit" / "llvm-mingw" / "bin" / "clang++.exe").is_file()), None)
    c_exe = next((c / "reskit" / "llvm-mingw" / "bin" / "clang.exe" for c in sdk_candidates if (c / "reskit" / "llvm-mingw" / "bin" / "clang.exe").is_file()), None)
    cmake_bin = cmake_executable or (str(cmake_exe) if cmake_exe else (shutil.which("cmake") or ""))
    if not cmake_bin:
        raise Refusal(
            f"cannot evaluate CMakeLists.txt under {entry_dir}: no configured Release CMake build tree "
            "exists and cmake is not available on PATH or in reskit/"
        )
    filtered_args: list[str] = []
    raw_args = list(cmake_args or ())
    idx = 0
    while idx < len(raw_args):
        if raw_args[idx] == "-S" and idx + 1 < len(raw_args):
            idx += 2
            continue
        filtered_args.append(raw_args[idx])
        idx += 1
    has_preset = any(str(a).startswith("--preset") for a in filtered_args)
    explicit_generator: str | None = None
    for gi, ga in enumerate(filtered_args):
        if ga == "-G" and gi + 1 < len(filtered_args):
            explicit_generator = str(filtered_args[gi + 1])
        elif str(ga).startswith("-G") and len(str(ga)) > 2:
            explicit_generator = str(ga)[2:]
    has_generator = explicit_generator is not None
    has_make_program = any(
        str(a).startswith("-DCMAKE_MAKE_PROGRAM=") or str(a).startswith("-DCMAKE_MAKE_PROGRAM:")
        for a in filtered_args
    )
    has_cxx_compiler = any(
        str(a).startswith("-DCMAKE_CXX_COMPILER=") or str(a).startswith("-DCMAKE_CXX_COMPILER:")
        for a in filtered_args
    )
    has_c_compiler = any(
        str(a).startswith("-DCMAKE_C_COMPILER=") or str(a).startswith("-DCMAKE_C_COMPILER:")
        for a in filtered_args
    )
    has_toolchain = any(
        str(a) == "--toolchain"
        or str(a).startswith("--toolchain=")
        or str(a).startswith("-DCMAKE_TOOLCHAIN_FILE=")
        or str(a).startswith("-DCMAKE_TOOLCHAIN_FILE:")
        for a in filtered_args
    )
    has_initial_cache = any(str(a) == "-C" or str(a).startswith("-C") for a in filtered_args)
    cmd = [cmake_bin]
    if filtered_args:
        cmd.extend(filtered_args)
    cmd.extend(["-S", str(entry_dir), "-B", "", "-DCMAKE_BUILD_TYPE=Release"])
    bdir_idx = cmd.index("-B") + 1
    if (not has_preset) and (not has_generator) and (ninja_exe or shutil.which("ninja")):
        ninja_bin = ninja_exe.as_posix() if ninja_exe else Path(shutil.which("ninja")).as_posix()
        cmd.extend(["-G", "Ninja"])
        if not has_make_program:
            cmd.append(f"-DCMAKE_MAKE_PROGRAM={ninja_bin}")
    elif (
        (not has_make_program)
        and (ninja_exe or shutil.which("ninja"))
        and (explicit_generator is not None and "ninja" in explicit_generator.lower())
    ):
        ninja_bin = ninja_exe.as_posix() if ninja_exe else Path(shutil.which("ninja")).as_posix()
        cmd.append(f"-DCMAKE_MAKE_PROGRAM={ninja_bin}")
    sub_env = dict(_os.environ)
    if ninja_exe is not None:
        sub_env["PATH"] = str(ninja_exe.parent) + _os.pathsep + sub_env.get("PATH", "")
    if (not has_cxx_compiler) and (not has_toolchain) and (not has_initial_cache):
        if cxx_exe or shutil.which("clang++") or shutil.which("g++"):
            cxx_bin = cxx_exe.as_posix() if cxx_exe else Path(shutil.which("clang++") or shutil.which("g++")).as_posix()
            sub_env.setdefault("CXX", cxx_bin)
            cmd.append("-DCMAKE_CXX_COMPILER_WORKS=1")
    if (not has_c_compiler) and (not has_toolchain) and (not has_initial_cache):
        if c_exe or shutil.which("clang") or shutil.which("gcc"):
            c_bin = c_exe.as_posix() if c_exe else Path(shutil.which("clang") or shutil.which("gcc")).as_posix()
            sub_env.setdefault("CC", c_bin)
            cmd.append("-DCMAKE_C_COMPILER_WORKS=1")
    with tempfile.TemporaryDirectory(prefix="resolute-cmake-api-") as td:
        tmp_build = Path(td)
        cmd[bdir_idx] = str(tmp_build)
        qdir = tmp_build / ".cmake" / "api" / "v1" / "query"
        qdir.mkdir(parents=True, exist_ok=True)
        (qdir / "codemodel-v2").write_text("", encoding="utf-8")
        creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
        proc = subprocess.run(cmd, cwd=entry_dir, env=sub_env, capture_output=True, text=True, creationflags=creationflags)
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout or "").strip()
            raise Refusal(f"CMake File API evaluation failed for {entry_dir}: {detail}")
        reply_dir = tmp_build / ".cmake" / "api" / "v1" / "reply"
        prod_exes, _test_exes, _test_dlls, covered_dirs = _parse_codemodel_reply(
            reply_dir, entry_dir.resolve(), root_res, tmp_build
        )
        return prod_exes, covered_dirs


def _query_cmake_codemodel(
    root: Path,
    tools: dict,
    build_dirs: list[str] | None = None,
    release_build_dir: str | None = None,
) -> tuple[dict[str, str], set[str], set[str], bool] | None:
    """Read authoritative Release configured targets from CMake File API codemodel-v2 when a real
    configured CMake build tree exists under root; returns (prod_exes, test_exes, test_dlls, exact_paths)
    or None for unconfigured synthetic fixtures."""
    root_res = root.resolve()
    cand_dirs: list[Path] = []
    seen_bd: set[Path] = set()
    if release_build_dir:
        rbd_p = (root_res / release_build_dir).resolve()
        try:
            rbd_p.relative_to(root_res)
        except ValueError:
            raise Refusal(f"release_build_dir '{release_build_dir}' escapes consumer root") from None
        if not (rbd_p.is_dir() and (rbd_p / "CMakeCache.txt").is_file()):
            raise Refusal(
                f"release_build_dir '{release_build_dir}' has no configured CMakeCache.txt; "
                "configure that Release build tree or update release_build_dir in conformance.json"
            )
        seen_bd.add(rbd_p)
        cand_dirs.append(rbd_p)
    else:
        search_rels: list[str] = list(build_dirs or ()) + ["build/release", "build"]
        for rel in search_rels:
            p = (root_res / rel).resolve()
            try:
                p.relative_to(root_res)
            except ValueError:
                continue
            if p.is_dir() and (p / "CMakeCache.txt").is_file() and p not in seen_bd:
                seen_bd.add(p)
                cand_dirs.append(p)
        for spec in (tools or {}).values():
            exe_p = (root_res / spec["exe"]).resolve()
            for anc in exe_p.parents:
                try:
                    anc.relative_to(root_res)
                except ValueError:
                    break
                if (anc / "CMakeCache.txt").is_file() and anc not in seen_bd:
                    seen_bd.add(anc)
                    cand_dirs.append(anc)
    if not cand_dirs:
        return None
    norm_cmp = (lambda s: s.lower()) if sys.platform == "win32" else (lambda s: s)
    root_cmp = norm_cmp(str(root_res))
    cmake_exe = SDK_ROOT / "reskit" / "cmake" / "bin" / "cmake.exe"
    if not cmake_exe.is_file():
        which_cm = shutil.which("cmake")
        cmake_exe = Path(which_cm) if which_cm else None

    # Filter candidate build dirs to those belonging to root_res and carrying a Release configuration:
    # - Single-config non-Release trees (Debug, RelWithDebInfo, MinSizeRel) are skipped.
    # - Multi-config trees (CMAKE_CONFIGURATION_TYPES=...) without Release are skipped.
    # - If multiple Release trees remain (without release_build_dir), fail closed unconditionally
    #   and ask for release_build_dir (no mtime or directory-prefix guesswork).
    release_cands: list[Path] = []
    for bdir in cand_dirs:
        cache_p = bdir / "CMakeCache.txt"
        cache_text = cache_p.read_text(errors="replace")
        home_m = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.+)$", cache_text, re.MULTILINE)
        if not home_m or norm_cmp(str(Path(home_m.group(1).strip()).resolve())) != root_cmp:
            continue
        cfg_types_m = re.search(r"^CMAKE_CONFIGURATION_TYPES:[^=]*=(.*)$", cache_text, re.MULTILINE)
        if cfg_types_m and cfg_types_m.group(1).strip():
            ctypes = {c.strip().lower() for c in cfg_types_m.group(1).split(";") if c.strip()}
            if "release" not in ctypes:
                continue
        else:
            bt_m = re.search(r"^CMAKE_BUILD_TYPE:[^=]*=(.*)$", cache_text, re.MULTILINE)
            btype = bt_m.group(1).strip().lower() if bt_m else ""
            if btype != "release":
                continue
        release_cands.append(bdir)
    if release_build_dir and not release_cands:
        raise Refusal(
            f"release_build_dir '{release_build_dir}' is not a Release CMake build tree for {root_res}; "
            "configure it as Release or update release_build_dir in conformance.json"
        )
    if len(release_cands) > 1:
        names = ", ".join(bd.relative_to(root_res).as_posix() for bd in release_cands)
        raise Refusal(
            f"multiple configured Release CMake build trees found ({names}); "
            "set release_build_dir in conformance.json or remove stale Release build trees"
        )

    for bdir in release_cands:
        # Unconditionally refresh codemodel-v2 via cmake on every qualifying Release build tree
        # (whether intact or partially cleaned, regardless of file timestamps) so stale replies
        # can never become authoritative.
        if cmake_exe is None:
            raise Refusal(
                f"CMake build tree {bdir} needs File API codemodel-v2 refresh, but cmake was not found"
            )
        reply_dir = bdir / ".cmake" / "api" / "v1" / "reply"
        qdir = bdir / ".cmake" / "api" / "v1" / "query" / "client-resolute"
        qmarker = qdir / "codemodel-v2"
        # Guard against symlink/junction/hard-link traversal inside .cmake/api/v1/query before writing.
        for seg_p in (
            bdir / ".cmake",
            bdir / ".cmake" / "api",
            bdir / ".cmake" / "api" / "v1",
            bdir / ".cmake" / "api" / "v1" / "query",
            qdir,
            qmarker,
        ):
            is_junc = hasattr(seg_p, "is_junction") and seg_p.is_junction()
            if seg_p.is_symlink() or is_junc:
                raise Refusal(
                    f"CMake File API query path {seg_p} is a symlink or junction; refusing to write"
                )
            if seg_p.exists():
                try:
                    seg_p.resolve().relative_to(bdir.resolve())
                except ValueError:
                    raise Refusal(
                        f"CMake File API query path {seg_p} resolves outside build tree {bdir}; refusing to write"
                    ) from None

        def _validate_qmarker() -> None:
            is_j = hasattr(qmarker, "is_junction") and qmarker.is_junction()
            if qmarker.is_symlink() or is_j:
                raise Refusal(
                    f"CMake File API query path {qmarker} is a symlink or junction; refusing to write"
                )
            try:
                qmarker.resolve().relative_to(bdir.resolve())
            except ValueError:
                raise Refusal(
                    f"CMake File API query path {qmarker} resolves outside build tree {bdir}; refusing to write"
                ) from None
            st = _os.lstat(qmarker)
            if not _stat.S_ISREG(st.st_mode):
                raise Refusal(f"CMake File API query marker {qmarker} is not a regular file")
            if st.st_nlink > 1:
                raise Refusal(
                    f"CMake File API query marker {qmarker} has {st.st_nlink} hard links; refusing to write"
                )
            if st.st_size != 0:
                raise Refusal(
                    f"CMake File API query marker {qmarker} is non-empty ({st.st_size} bytes); refusing to overwrite"
                )

        if qmarker.exists():
            _validate_qmarker()
        else:
            qdir.mkdir(parents=True, exist_ok=True)
            try:
                fd = _os.open(str(qmarker), _os.O_CREAT | _os.O_EXCL | _os.O_WRONLY)
                _os.close(fd)
            except FileExistsError:
                _validate_qmarker()
        creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
        proc = subprocess.run(
            [str(cmake_exe), str(bdir)],
            cwd=root_res,
            capture_output=True,
            text=True,
            errors="replace",
            creationflags=creationflags,
        )
        if proc.returncode != 0:
            raise Refusal(
                f"CMake File API refresh failed in {bdir} (exit {proc.returncode}): "
                f"{(proc.stderr or proc.stdout).strip()[-400:]}"
            )
        prod_exes, test_exes, test_dlls, covered_dirs = _parse_codemodel_reply(
            reply_dir, root_res, root_res, bdir
        )
        return prod_exes, test_exes, test_dlls, True, covered_dirs
    return None


def _discover_cmake_targets(
    root: Path,
    tools: dict,
    start_files: list[Path],
    build_dirs: list[str] | None = None,
    release_build_dir: str | None = None,
    cmake_args: list[str] | tuple[str, ...] | None = None,
    opaque_build_reason: str | None = None,
    cmake_executable: str | None = None,
) -> tuple[dict[str, str], set[str], set[str], bool]:
    if not start_files and not release_build_dir:
        return {}, set(), set(), False
    root_res = root.resolve()
    cm_model = _query_cmake_codemodel(root, tools, build_dirs=build_dirs, release_build_dir=release_build_dir)
    if cm_model is not None:
        prod_exes, test_exes, test_dlls, exact_paths, covered_dirs = cm_model
    else:
        prod_exes, test_exes, test_dlls, exact_paths, covered_dirs = {}, set(), set(), False, set()
    for sf in start_files:
        if not sf.is_file():
            continue
        sf_dir = sf.parent.resolve()
        if sf_dir in covered_dirs:
            continue
        extra_prod, extra_dirs = _query_ephemeral_cmake_codemodel(
            sf_dir,
            root_res,
            cmake_args=cmake_args,
            opaque_build_reason=opaque_build_reason,
            cmake_executable=cmake_executable,
        )
        prod_exes.update(extra_prod)
        covered_dirs.update(extra_dirs)
    return prod_exes, test_exes, test_dlls, exact_paths


CLAUSE_RE = re.compile(
    r"^\|\s*(C\d+)\s*\|\s*(universal|repair)\s*\|\s*([a-z]+)\s*\|([^|]*)\|([^|]*)\|\s*(D\d\d T\d\d \u00a7\d+)\s*\|?"
)
EXCEPTION_RE = re.compile(
    r"^\|\s*([A-Za-z0-9_.-]+)\s*\|\s*(C\d+)\s*\|\s*(\d{4}-\d{2}-\d{2})\s*\|([^|]+)\|\s*(D\d\d T\d\d \u00a7\d+)\s*\|?"
)
CLAUSE_SHAPED_RE = re.compile(r"^\|\s*C\d+\s*\|")


def parse_profile(text: str):
    clauses, exceptions = [], []
    in_exceptions = False
    for raw_line in text.splitlines():
        # The governing validator (profile-check.py) strips cells, so
        # an indented row is a clause there; dropping it here would
        # silently un-evaluate it (review round 3). Parse the same
        # grammar: leading whitespace is not an opt-out.
        line = raw_line.lstrip()
        if line.startswith("## "):
            in_exceptions = line.strip().lower() == "## exceptions"
            continue
        m = CLAUSE_RE.match(line)
        if m:
            clauses.append(
                {
                    "id": m.group(1),
                    "kind": m.group(2),
                    "method": m.group(3),
                    "clause": m.group(4).strip(),
                    "evidence": m.group(5).strip(),
                    "owner": m.group(6),
                }
            )
            continue
        if CLAUSE_SHAPED_RE.match(line):
            raise Refusal(f"unparsed clause row in profile: {line.strip()!r}")
        if in_exceptions:
            if line.startswith("|") and "---" not in line and "Tool" not in line.split("|")[1]:
                if not EXCEPTION_RE.match(line):
                    raise Refusal(f"unparsed exception row in profile: {line.strip()!r}")
            m = EXCEPTION_RE.match(line)
            if m:
                exceptions.append(
                    {
                        "tool": m.group(1),
                        "clause": m.group(2),
                        "date": m.group(3),
                        "reason": m.group(4).strip(),
                        "closing": m.group(5),
                    }
                )
    if not clauses:
        raise Refusal("profile carries no clause rows this parser recognizes")
    ids = [c["id"] for c in clauses]
    dupes = sorted({i for i in ids if ids.count(i) > 1})
    if dupes:
        raise Refusal(f"profile carries duplicate clause rows: {', '.join(dupes)}")
    return clauses, exceptions


def owner_status(root: Path, cache: dict, todo_root: Path | None = None):
    """ref -> 'shipped' | 'open' | 'moved', via `--todo-root` live graph or authoritative
    `SDK_ROOT/docs/conformance-owners.json`. Anything else is a checker error: a missing
    owner must never read as not-yet."""
    moved_details: dict[str, str] = {}
    try:
        resolve = _cc.make_owner_resolver(SDK_ROOT, todo_root=todo_root, moved_details=moved_details)
    except _cc.ConfigError as exc:
        raise Refusal(str(exc)) from None

    def status(ref: str) -> str:
        if ref == SELF_SECTION:
            return "shipped"
        if ref not in cache:
            try:
                val = resolve(ref)
            except _cc.ConfigError as exc:
                raise Refusal(str(exc)) from None
            cache[ref] = val
            cache[ref + "|moved"] = moved_details.get(ref, "")
        val = cache[ref]
        if val in ("shipped", "open", "moved"):
            return val
        raise Refusal(
            f"owner {ref} does not resolve; the profile cites a section that is not there"
        )

    return status


def reconcile_inventory(
    root: Path,
    tools: dict,
    cmake_lists=None,
    build_dirs=None,
    release_build_dir=None,
    cmake_args=None,
    opaque_build_reason=None,
    cmake_executable: str | None = None,
):
    """CMake executable targets (tests excluded by directory) must be
    exactly the registered tools, each with artifact and budget."""
    problems = []
    found = {}
    cmake_files: list[Path] = []
    seen_cm: set[Path] = set()
    if cmake_lists:
        for rel in cmake_lists:
            p = root / rel
            if p not in seen_cm:
                seen_cm.add(p)
                cmake_files.append(p)
    for spec in tools.values():
        for rel in spec.get("cmake_lists", ()):
            p = root / rel
            if p not in seen_cm:
                seen_cm.add(p)
                cmake_files.append(p)
    build_src_dir: Path | None = None
    filtered_cmake_args: list[str] = []
    raw_cargs = list(cmake_args or ())
    ci = 0
    while ci < len(raw_cargs):
        if raw_cargs[ci] == "-S" and ci + 1 < len(raw_cargs):
            build_src_dir = Path(raw_cargs[ci + 1]).resolve()
            ci += 2
            continue
        filtered_cmake_args.append(raw_cargs[ci])
        ci += 1
    if build_src_dir is not None:
        build_cm = build_src_dir / "CMakeLists.txt"
        if not cmake_files:
            cmake_files.append(build_cm)
            seen_cm.add(build_cm)
        elif build_cm.resolve() not in {p.resolve() for p in cmake_files}:
            cmake_files.append(build_cm)
            seen_cm.add(build_cm)
    if not cmake_files:
        for rel in ("CMakeLists.txt", "src/CMakeLists.txt"):
            p = root / rel
            if p.is_file() and p not in seen_cm:
                seen_cm.add(p)
                cmake_files.append(p)
    existing_cm: list[Path] = []
    for f in cmake_files:
        if not f.is_file():
            problems.append(f"declared CMakeLists file is missing: {f.relative_to(root).as_posix()}")
            continue
        existing_cm.append(f)
    found, _test_exes, _test_dlls, _exact = _discover_cmake_targets(
        root,
        tools,
        existing_cm,
        build_dirs=build_dirs,
        release_build_dir=release_build_dir,
        cmake_args=filtered_cmake_args,
        opaque_build_reason=opaque_build_reason,
        cmake_executable=cmake_executable,
    )
    registered = {spec["target"]: name for name, spec in tools.items()}
    for target, where in sorted(found.items()):
        if target not in registered:
            problems.append(
                f"executable target '{target}' ({where}) is not a registered tool; "
                "register it in conformance.json"
            )
    for name, spec in sorted(tools.items()):
        if spec["target"] not in found:
            problems.append(f"tool '{name}' registers target '{spec['target']}' no CMake file declares")
        if not spec.get("budget"):
            problems.append(f"tool '{name}' has no recorded size budget")
        exe = root / spec["exe"]
        if not exe.is_file():
            problems.append(f"tool '{name}': declared artifact {spec['exe']} is missing; the release build must run first")
        for rel in spec["shipped"]:
            if not (root / rel).is_file():
                problems.append(f"tool '{name}': declared shipped file {rel} is missing")
    return problems


def shipped_set_problems(root: Path, tools: dict, test_artifacts=None, build_dirs=None, release_build_dir=None):
    """Every file under each tool's dist_dir is declared shipped, a named test
    artifact backed by a CMake test target, or a failure by name (the stray a.exe rule)."""
    norm_cmp = (lambda s: s.lower()) if sys.platform == "win32" else (lambda s: s)
    problems = []
    valid_test_artifacts: set[str] = set()
    if test_artifacts:
        cm_model = _query_cmake_codemodel(root, tools, build_dirs=build_dirs, release_build_dir=release_build_dir)
        if cm_model is not None:
            _prod, test_exe_targets, test_lib_targets, exact_paths, _covered = cm_model
        else:
            test_exe_targets, test_lib_targets, exact_paths = set(), set(), False
        if not exact_paths:
            for rel in sorted(test_artifacts):
                problems.append(
                    f"test_artifacts entry '{rel}' requires a configured Release CMake build tree "
                    "(CMake File API codemodel-v2) to verify the exact produced Release artifact path"
                )
        else:
            for rel in sorted(test_artifacts):
                p = Path(rel)
                suffix = p.suffix.lower()
                rel_key = norm_cmp(rel)
                if suffix == ".exe":
                    matched = rel_key in test_exe_targets
                elif suffix == ".dll":
                    matched = rel_key in test_lib_targets
                else:
                    matched = False
                if matched:
                    valid_test_artifacts.add(rel_key)
                else:
                    problems.append(
                        f"test_artifacts entry '{rel}' does not match any declared CMake test target of matching kind; "
                        "only test executables (.exe) and test support libraries (.dll) declared under configured test directories may be exempted"
                    )
    declared = set(valid_test_artifacts)
    dist_dirs: list[str] = []
    seen_dd: set[str] = set()
    for spec in tools.values():
        for rel in spec["shipped"]:
            declared.add(norm_cmp(rel))
        dd = spec.get("dist_dir") or Path(spec["exe"]).parent.as_posix()
        dd_key = norm_cmp(dd)
        if dd_key not in seen_dd:
            seen_dd.add(dd_key)
            dist_dirs.append(dd)
    for dd in dist_dirs:
        base = root / dd
        if not base.is_dir():
            problems.append(f"declared distribution directory {dd} is missing")
            continue
        for f in sorted(p for p in base.rglob("*") if p.is_file()):
            rel = f.relative_to(root).as_posix()
            if norm_cmp(rel) not in declared:
                problems.append(
                    f"undeclared file in the shipped set: {rel} is produced by no registered tool; "
                    "declare it, register its tool, or remove it"
                )
    return problems


# ------------------------------------------------------------- PE policy
# Allowed imports: Windows API-set contracts and this system allowlist.
# Compiler runtimes are refused (the suite links static), msvcrt.dll
# excepted as a Windows system library. Anything else means the tool
# is not standalone.
# API-set trust is an explicit contract allowlist, not syntax: a
# fabricated version-shaped name (api-ms-win-<anything>-l99-99-99)
# satisfies every grammatical rule and still names no Windows
# contract (repair plan review). These are the contracts the
# shipped tools import today, enumerated from their binaries
# 2026-11-09; a new contract fails by name until it is added here
# with the tool that needs it, exactly like SYSTEM_DLLS below.
API_SET_CONTRACTS = {
    "api-ms-win-crt-convert-l1-1-0.dll",
    "api-ms-win-crt-environment-l1-1-0.dll",
    "api-ms-win-crt-filesystem-l1-1-0.dll",
    "api-ms-win-crt-heap-l1-1-0.dll",
    "api-ms-win-crt-locale-l1-1-0.dll",
    "api-ms-win-crt-math-l1-1-0.dll",
    "api-ms-win-crt-multibyte-l1-1-0.dll",
    "api-ms-win-crt-private-l1-1-0.dll",
    "api-ms-win-crt-runtime-l1-1-0.dll",
    "api-ms-win-crt-stdio-l1-1-0.dll",
    "api-ms-win-crt-string-l1-1-0.dll",
    "api-ms-win-crt-time-l1-1-0.dll",
    "api-ms-win-crt-utility-l1-1-0.dll",
}

SYSTEM_DLLS = {
    "advapi32.dll", "bcrypt.dll", "cfgmgr32.dll", "comctl32.dll",
    "comdlg32.dll", "crypt32.dll", "d2d1.dll", "dbghelp.dll",
    "dwmapi.dll", "dwrite.dll", "gdi32.dll", "imm32.dll",
    "kernel32.dll", "msimg32.dll", "msvcrt.dll", "ntdll.dll", "ole32.dll",
    "oleaut32.dll", "powrprof.dll", "rpcrt4.dll", "secur32.dll",
    "setupapi.dll", "shcore.dll", "shell32.dll", "shlwapi.dll",
    "user32.dll", "userenv.dll", "uxtheme.dll", "version.dll",
    "windowscodecs.dll", "winhttp.dll", "winmm.dll", "ws2_32.dll",
}


def pe_imports(data: bytes):
    """Normal and delay-load imported DLL names from PE bytes.
    A malformed or unreadable PE is a Refusal, never a pass."""
    try:
        if data[:2] != b"MZ":
            raise ValueError("no MZ signature")
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe_off : pe_off + 4] != b"PE\0\0":
            raise ValueError("no PE signature")
        num_sections = struct.unpack_from("<H", data, pe_off + 6)[0]
        opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
        opt = pe_off + 24
        magic = struct.unpack_from("<H", data, opt)[0]
        if magic not in (0x10B, 0x20B):
            raise ValueError(f"unknown optional-header magic {magic:#x}")
        if num_sections == 0:
            raise ValueError("no sections")
        dd_base = opt + (112 if magic == 0x20B else 96)
        if dd_base + 14 * 8 > opt + opt_size or dd_base + 14 * 8 > len(data):
            raise ValueError("data directories truncated")

        def directory(index):
            return struct.unpack_from("<II", data, dd_base + index * 8)

        sections = []
        sec_off = opt + opt_size
        if sec_off + num_sections * 40 > len(data):
            raise ValueError("section table truncated")
        for i in range(num_sections):
            vsize, vaddr, rsize, rptr = struct.unpack_from(
                "<IIII", data, sec_off + i * 40 + 8
            )
            if rsize and rptr + rsize > len(data):
                raise ValueError(
                    f"section {i} raw data [{rptr:#x}, {rptr + rsize:#x}) beyond EOF"
                )
            sections.append((vaddr, rsize, rptr))

        def rva_to_off(rva, size=1):
            # File-backed bytes only: an RVA in the virtual-only tail
            # of a section (or a zero-raw section) has no bytes in
            # the file, and reading through it accepts import data
            # that does not exist (review round 4).
            for vaddr, raw_span, rptr in sections:
                if vaddr <= rva and rva + size <= vaddr + raw_span:
                    return rptr + (rva - vaddr)
            raise ValueError(f"RVA {rva:#x} (+{size}) outside raw section data")

        def cstring(rva):
            off = rva_to_off(rva)
            end = data.index(b"\0", off)
            rva_to_off(rva, end - off + 1)
            return data[off:end].decode("ascii", "strict")

        names = []
        imp_rva, _ = directory(1)
        if imp_rva:
            desc = imp_rva
            while True:
                fields = struct.unpack_from("<IIIII", data, rva_to_off(desc, 20))
                if not any(fields):
                    break
                names.append(cstring(fields[3]))
                desc += 20
        delay_rva, _ = directory(13)
        if delay_rva:
            desc = delay_rva
            while True:
                fields = struct.unpack_from("<IIIIIIII", data, rva_to_off(desc, 32))
                if not any(fields):
                    break
                names.append(cstring(fields[1]))
                desc += 32
        return names
    except (ValueError, struct.error, IndexError, UnicodeDecodeError) as exc:
        raise Refusal(f"malformed or unreadable PE: {exc}") from exc


def pe_problems(path: Path):
    try:
        data = path.read_bytes()
    except OSError as exc:
        return [f"{path.name}: cannot read executable ({exc})"]
    try:
        names = pe_imports(data)
    except Refusal as exc:
        return [f"{path.name}: {exc}"]
    problems = []
    for name in names:
        low = name.lower()
        if "/" in name or "\\" in name:
            problems.append(
                f"{path.name} imports path-bearing DLL name '{name}'; imports name contracts, never paths"
            )
            continue
        if low in API_SET_CONTRACTS:
            continue
        if low in SYSTEM_DLLS:
            continue
        problems.append(
            f"{path.name} imports non-system DLL '{name}'; the suite links static and ships standalone"
        )
    return problems


# ------------------------------------------------------------ evaluators
SHARED_BASENAMES = {
    "settings", "logging", "localization", "update", "elevation",
    "crash", "singleinstance", "commandline", "aboutdialog",
    "preferences", "repairitem", "repairrun", "resultlist",
    "restorerecord", "transcript",
}
SOURCE_SUFFIXES = {".h", ".hpp", ".cpp", ".cc", ".cxx", ".inl"}


def eval_layout(root: Path, tool, spec, ctx):
    """C23: no shared-layer file in a tool, no tool file in a layer."""
    problems = []
    src = root / spec["source_dir"]
    if not src.is_dir():
        return ("FAIL", f"declared source_dir {spec['source_dir']!r} is missing")
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or f.suffix.lower() not in SOURCE_SUFFIXES:
            continue
        rel_posix = f.relative_to(root).as_posix()
        # Shared layers themselves (src/framework/, src/repair/) are allowed
        # to hold framework-named files; tool sources directly under src/ or
        # extensions/<Tool>/ are not.
        if rel_posix.startswith(("src/framework/", "src/repair/")):
            continue
        stem = f.stem.lower()
        if stem in SHARED_BASENAMES:
            problems.append(
                f"{rel_posix} carries a shared-layer name "
                f"('{f.stem}') in a tool tree"
            )
    for layer in ("src/framework", "src/repair"):
        base = root / layer
        if not base.is_dir():
            continue
        for f in sorted(p for p in base.rglob("*") if p.is_file()):
            if f.suffix.lower() not in SOURCE_SUFFIXES:
                continue
            text = f.read_text(errors="replace")
            if re.search(r'#include\s+["<][^">]*extensions/', text):
                problems.append(
                    f"{f.relative_to(root).as_posix()} is shared-layer code including a tool-private path"
                )
    if problems:
        return "FAIL", "; ".join(problems)
    return "PASS", "no shared-layer name or cross-include found"


COPYRIGHT_YEAR_RE = re.compile(r"(?i)copyright[^0-9]{0,12}(19|20)\d\d")
VERSION_LITERAL_RE = re.compile(r'(?i)\bversion\s*[:=]\s*"\d+\.\d+')


def eval_generated_values(root: Path, tool, spec, ctx):
    """C22: no hardcoded copyright year or version in tool sources.
    Generated inputs (.rc.in templates) are the mechanism, exempt."""
    hits = []
    src = root / spec["source_dir"]
    if not src.is_dir():
        return ("FAIL", f"declared source_dir {spec['source_dir']!r} is missing")
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or f.name.endswith(".in"):
            continue
        if f.suffix.lower() not in SOURCE_SUFFIXES | {".rc", ".txt", ".md"}:
            continue
        for lineno, line in enumerate(f.read_text(errors="replace").splitlines(), 1):
            if COPYRIGHT_YEAR_RE.search(line) or VERSION_LITERAL_RE.search(line):
                hits.append(f"{f.relative_to(root).as_posix()}:{lineno}")
    if hits:
        return "FAIL", "hardcoded year/version literal at " + ", ".join(hits[:6])
    return "PASS", "no hardcoded copyright year or version literal"


def eval_build_clean(root: Path, tool, spec, ctx):
    """C24: current gate evidence, bound to this run. The ratchet's
    result record (counts plus SHA-256 of the exact log and baseline
    bytes it measured) is the evidence; the log is recounted as a
    cross-check. A missing record, a hash mismatch, or a recount
    that disagrees is a checker error: an empty, interrupted, stale,
    or unrelated log certifies nothing (review round 1)."""
    import hashlib
    import json

    result_path = ctx.get("tidy_result")
    log = ctx.get("tidy_log")
    if not result_path or not Path(result_path).is_file():
        raise Refusal(
            "C24 has no ratchet result record; run through check-all.ps1 "
            "or pass --tidy-result from the same ratchet run"
        )
    if not log or not Path(log).is_file():
        raise Refusal("C24 has no tidy log beside its result record")
    try:
        record = json.loads(Path(result_path).read_text(encoding="utf-8"))
    except (ValueError, OSError) as exc:
        raise Refusal(f"C24 result record unreadable: {exc}") from exc
    log_bytes = Path(log).read_bytes()
    if record.get("log_sha256") != hashlib.sha256(log_bytes).hexdigest():
        raise Refusal("C24: tidy log does not match the result record (stale or unrelated log)")
    baseline_bytes = (root / "todo" / ".tidy-baseline").read_bytes()
    if record.get("baseline_sha256") != hashlib.sha256(baseline_bytes).hexdigest():
        raise Refusal("C24: baseline changed since the ratchet measured it; rerun the gate")
    # The record binds to the candidate it measured: the shipped
    # artifacts and compile databases by hash, and no source file
    # newer than the record itself. Changed sources beside an old
    # executable certify nothing (review round 4).
    exe_rel = spec["exe"]
    recorded_artifacts = record.get("artifacts", {})
    exe_path = root / exe_rel
    if exe_path.is_file():
        digest = hashlib.sha256(exe_path.read_bytes()).hexdigest()
        if recorded_artifacts.get(exe_rel) != digest:
            raise Refusal(
                f"C24: {exe_rel} differs from the artifact the ratchet measured; rerun the gate"
            )
    for rel_db, digest in record.get("compile_dbs", {}).items():
        db_path = root / rel_db
        if not db_path.is_file() or hashlib.sha256(db_path.read_bytes()).hexdigest() != digest:
            raise Refusal(f"C24: compile database {rel_db} changed since measurement; rerun the gate")
    # The record binds to the exact build inputs by content hash,
    # captured by the ratchet before analysis and verified by it
    # after: a change before, during, or after measurement voids
    # the evidence, with no timestamp race left to find.
    current_inputs = ctx["ratchet"].input_manifest(root)
    if record.get("inputs_sha256") != current_inputs:
        raise Refusal(
            "C24: build inputs differ from the measured manifest; rerun the gate"
        )
    if record.get("build_config") != "Release" or not record.get("build_targets"):
        raise Refusal("C24: result record carries no full Release build binding; rerun the gate")
    if record.get("build_inputs_sha256") != current_inputs:
        raise Refusal(
            "C24: artifacts were not built from these inputs "
            "(build record mismatch); rebuild and rerun the gate"
        )
    target = spec["tidy_target"]
    if target is None:
        raise Refusal(
            f"C24: tool '{tool}' declares tidy_target: null; add a baseline target to satisfy C24"
        )
    if target not in record.get("targets", {}):
        raise Refusal(f"C24: result record carries no count for target '{target}'")
    measured = record["targets"][target]
    ceiling = ctx["baseline"]["targets"][target]
    # The recount must exclude dependency findings exactly as the ratchet
    # did, or it counts a dependency's headers against the project: the
    # FetchContent bases of every database the record binds, read from
    # those builds' own CMake caches through the ratchet's one reader.
    deps_prefixes = sorted({
        prefix
        for rel_db in record.get("compile_dbs", {})
        for prefix in ctx["ratchet"].fetchcontent_prefixes((root / rel_db).parent)
    })
    recount = len(ctx["ratchet"].collect_findings(log_bytes.decode("utf-8", "replace").splitlines(), root, deps_prefixes))
    if recount != record.get("count"):
        raise Refusal(
            f"C24: log recount {recount} disagrees with recorded count {record.get('count')}"
        )
    exe = root / spec["exe"]
    if not exe.is_file():
        return "FAIL", f"declared artifact {spec['exe']} missing"
    if measured > ceiling:
        return "FAIL", f"recorded {measured} findings above baseline {ceiling}"
    return "PASS", f"recorded {measured} finding(s) <= baseline {ceiling}, log and baseline hashes bound"


def eval_hardening(root: Path, tool, spec, ctx):
    """C34: shipped executable carries the suite memory-safety hardening image flags."""
    exe = root / spec["exe"]
    if not exe.is_file():
        return ("FAIL", f"executable missing: {spec['exe']}")
    checker = SDK_ROOT / "scripts" / "hardening-check.py"
    if not checker.is_file():
        raise Refusal(f"hardening-check.py missing: {checker}")
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    proc = subprocess.run(
        [sys.executable, str(checker), str(exe)],
        capture_output=True,
        text=True,
        errors="replace",
        creationflags=creationflags,
    )
    out = (proc.stdout or proc.stderr or "").strip()
    if proc.returncode == 0:
        return ("PASS", out or f"hardening flags verified on {spec['exe']}")
    return ("FAIL", out or f"hardening-check failed (exit {proc.returncode}) on {spec['exe']}")


_C01_BARE_IDENTIFIERS = {
    "ShowSplash": "private splash screen",
    "SplashWindow": "private splash screen",
    "SplashScreen": "private splash screen",
    "ShowDonate": "private Donate surface",
    "DonateDialog": "private Donate surface",
    "DonateWindow": "private Donate surface",
}

_C01_CALL_IDENTIFIERS = {
    "SetProcessDpiAwarenessContext": "private DPI awareness setup",
    "SetProcessDPIAware": "private DPI awareness setup",
    "WritePrivateProfileString": "private settings I/O",
    "WritePrivateProfileStringA": "private settings I/O",
    "WritePrivateProfileStringW": "private settings I/O",
    "GetPrivateProfileString": "private settings I/O",
    "GetPrivateProfileStringA": "private settings I/O",
    "GetPrivateProfileStringW": "private settings I/O",
    "GetPrivateProfileInt": "private settings I/O",
    "GetPrivateProfileIntA": "private settings I/O",
    "GetPrivateProfileIntW": "private settings I/O",
    "LoadLanguagePack": "private localization loader",
    "ParseLngFile": "private localization loader",
    "CheckForUpdates": "private updater implementation",
    "DownloadUpdateManifest": "private updater implementation",
    "ShowPreferencesDialog": "private Preferences/About dialog",
    "PreferencesDialog": "private Preferences/About dialog",
    "ShowAboutDialog": "private Preferences/About dialog",
    "AboutDialog": "private Preferences/About dialog",
}

_C01_FUNC_DEFINITIONS = {
    "WriteLog": "private logger definition",
    "InitLog": "private logger definition",
    "OpenLogFile": "private logger definition",
}

_C01_TYPE_DECLARATIONS = {
    ("class", "Logger"): "private logger definition",
    ("struct", "Logger"): "private logger definition",
    ("class", "Localization"): "private localization loader",
    ("struct", "Localization"): "private localization loader",
    ("class", "Updater"): "private updater implementation",
    ("struct", "Updater"): "private updater implementation",
    ("class", "Theme"): "private theme definition",
    ("struct", "Theme"): "private theme definition",
    ("struct", "ColorPalette"): "private theme definition",
    ("class", "ColorPalette"): "private theme definition",
}

_CLANG_RAW_TOKEN_RE = re.compile(
    r"^(?P<kind>[a-z0-9_]+)\s+'(?P<text>.*?)'\s+Loc=<(?P<file>.*?):(?P<line>\d+):\d+(?:\s|<|>)"
)


def _find_clang_cxx() -> Path | None:
    pinned = SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / ("clang++.exe" if sys.platform == "win32" else "clang++")
    return pinned if pinned.is_file() else None


def _tokenize_cpp_with_clang(path: Path, clang_exe: Path, keep_strings: bool = False) -> list[tuple[str, str, int]]:
    """Tokenize a C/C++ source file using the pinned Clang C++23 lexer
    (`-E -Xclang -dump-raw-tokens`), returning significant non-comment/non-literal
    tokens (or also string literals when `keep_strings=True`) as `(kind, text, physical_line)` tuples."""
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    proc = subprocess.run(
        [str(clang_exe), "-x", "c++", "-std=c++23", "-E", "-Xclang", "-dump-raw-tokens", str(path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        creationflags=creationflags,
    )
    if proc.returncode != 0:
        raise Refusal(f"C01 Clang lexer failed on {path} (exit {proc.returncode})")
    tokens: list[tuple[str, str, int]] = []
    parsed_records = 0
    for line in proc.stderr.splitlines():
        m = _CLANG_RAW_TOKEN_RE.match(line)
        if not m:
            continue
        parsed_records += 1
        kind = m.group("kind")
        if kind in ("unknown", "comment", "eof") or kind.endswith("_constant"):
            continue
        if kind.endswith("_literal") and not (keep_strings and kind.endswith("string_literal")):
            continue
        tokens.append((kind, m.group("text"), int(m.group("line"))))
    if parsed_records == 0 and path.stat().st_size > 0:
        raise Refusal(f"C01 Clang lexer produced no recognized token records for non-empty file {path}")
    return tokens


def _split_compile_args(text: str) -> list[str]:
    """Split a compile command or @response-file string into argv tokens using
    Win32 `CommandLineToArgvW` on Windows (handling embedded quotes such as
    `-I"generated config"` and standalone quoted paths natively) and POSIX
    `shlex.split` elsewhere."""
    stripped = text.strip()
    if not stripped:
        return []
    if sys.platform != "win32":
        import shlex

        return shlex.split(stripped, posix=True)
    import ctypes
    from ctypes import wintypes

    shell32 = ctypes.windll.shell32
    kernel32 = ctypes.windll.kernel32
    shell32.CommandLineToArgvW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(ctypes.c_int)]
    shell32.CommandLineToArgvW.restype = ctypes.POINTER(wintypes.LPWSTR)
    kernel32.LocalFree.argtypes = [wintypes.HLOCAL]
    result: list[str] = []
    for line in text.splitlines():
        line_stripped = line.strip()
        if not line_stripped:
            continue
        argc = ctypes.c_int(0)
        # Prefix a dummy argv[0] so Windows parses every token in `line_stripped` with argument rules.
        argv_ptr = shell32.CommandLineToArgvW("c01 " + line_stripped, ctypes.byref(argc))
        if not argv_ptr:
            raise Refusal("C01 failed to parse Windows compile command line")
        try:
            result.extend(argv_ptr[i] for i in range(1, argc.value))
        finally:
            kernel32.LocalFree(argv_ptr)
    return result


def _extract_entry_flags(entry: dict, target_norm: str) -> tuple[list[str], Path | None] | None:
    """Expand `@response-file`s and extract the full verbatim compiler flag vector for one
    `compile_commands.json` entry, stripping only the compiler/launcher executable, action/
    output/depfile flags, and the input source path itself."""
    entry_dir_raw = entry.get("directory")
    entry_dir = Path(entry_dir_raw) if isinstance(entry_dir_raw, str) and entry_dir_raw else None
    raw_args = entry.get("arguments")
    if isinstance(raw_args, list):
        argv = [str(a) for a in raw_args]
    elif isinstance(entry.get("command"), str):
        argv = _split_compile_args(entry["command"])
    else:
        return None
    expanded_argv: list[str] = []
    seen_rsp: set[str] = set()
    stack = list(reversed(argv))
    while stack:
        tok = stack.pop()
        if tok.startswith("@") and len(tok) > 1:
            rp = Path(tok[1:])
            if not rp.is_absolute() and entry_dir is not None:
                rp = entry_dir / rp
            rp_key = _os.path.normcase(str(rp.resolve()))
            if rp_key in seen_rsp:
                continue
            seen_rsp.add(rp_key)
            if not rp.is_file():
                raise Refusal(f"C01 compile database response file missing: {rp}")
            try:
                rsp_tokens = _split_compile_args(rp.read_text(encoding="utf-8", errors="replace"))
            except OSError as exc:
                raise Refusal(f"C01 compile database response file unreadable ({rp}): {exc}") from None
            stack.extend(reversed(rsp_tokens))
            continue
        expanded_argv.append(tok)
    flags: list[str] = []
    i = 1
    if i < len(expanded_argv) and Path(expanded_argv[0]).stem.lower() in (
        "ccache", "sccache", "buildcache", "distcc",
    ):
        i += 1
    _drop_solo = {
        "-c", "-S", "-E", "-fsyntax-only",
        "-M", "-MM", "-MD", "-MMD", "-MP", "-MG", "-MV",
        "-P", "-dM", "-dD", "-dI", "-dU", "-H",
        "--save-temps", "-save-temps",
    }
    _drop_pair = {"-o", "-MF", "-MT", "-MQ", "-MJ"}
    _keep_pair = {
        "-D", "-U", "-I", "-isystem", "-iquote", "-idirafter",
        "-include", "-imacros", "-x", "-target", "--target", "-isysroot",
    }
    while i < len(expanded_argv):
        a = expanded_argv[i]
        if a in _drop_solo or a.startswith("-save-temps="):
            i += 1
            continue
        if a in _drop_pair:
            i += 2
            continue
        if any(a.startswith(p) and len(a) > len(p) for p in _drop_pair):
            i += 1
            continue
        if a in _keep_pair and i + 1 < len(expanded_argv):
            flags.extend([a, expanded_argv[i + 1]])
            i += 2
            continue
        if not a.startswith("-"):
            ap = Path(a)
            if not ap.is_absolute() and entry_dir is not None:
                ap = entry_dir / ap
            try:
                if _os.path.normcase(str(ap.resolve())) == target_norm:
                    i += 1
                    continue
            except OSError:
                pass
        flags.append(a)
        i += 1
    return flags, entry_dir if (entry_dir and entry_dir.is_dir()) else None


def _load_compile_database(root: Path) -> tuple[Path, list[tuple[Path, str, dict]]] | None:
    """Load the highest-priority `compile_commands.json` under `root` (`build/release`,
    `build/debug`, or root). Raises `Refusal` immediately if an existing database is
    unreadable or invalid JSON, without falling through to a lower-priority configuration."""
    candidates = [
        root / "build" / "release" / "compile_commands.json",
        root / "build" / "debug" / "compile_commands.json",
        root / "compile_commands.json",
    ]
    for db_path in candidates:
        if not db_path.is_file():
            continue
        try:
            entries = json.loads(db_path.read_text(encoding="utf-8", errors="replace"))
        except (OSError, json.JSONDecodeError) as exc:
            raise Refusal(f"C01 compile database unreadable or invalid ({db_path}): {exc}") from None
        if not isinstance(entries, list):
            raise Refusal(f"C01 compile database must be a JSON array ({db_path})")
        parsed: list[tuple[Path, str, dict]] = []
        for entry in entries:
            if not isinstance(entry, dict):
                continue
            ef = entry.get("file")
            if not isinstance(ef, str):
                continue
            entry_dir_raw = entry.get("directory")
            entry_dir = Path(entry_dir_raw) if isinstance(entry_dir_raw, str) and entry_dir_raw else None
            ep = Path(ef)
            if not ep.is_absolute() and entry_dir is not None:
                ep = entry_dir / ep
            ep_res = ep.resolve()
            parsed.append((ep_res, _os.path.normcase(str(ep_res)), entry))
        return db_path, parsed
    return None


_UNITY_INCLUDE_RE = re.compile(r'^\s*#\s*include\s*["<]([^">]+)[">]', re.MULTILINE)


def _find_defined_functions_with_clang_ast(
    path: Path,
    src_root: Path,
    root: Path,
    clang_exe: Path,
    db_entry: tuple[list[str], Path | None] | None = None,
) -> list[tuple[str, Path, int]]:
    """Parse `path` with the pinned Clang AST dumper (`-fsyntax-only -Xclang -ast-dump=json`)
    and return `(name, file_path, physical_line)` for every `FunctionDecl` defined (having a
    `CompoundStmt` or `CXXTryStmt` body) in any file inside `src_root`. When `db_entry` is
    supplied, forwards the consumer's exact compile-database flags verbatim."""
    creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
    has_db_entry = db_entry is not None
    db_flags, entry_dir = db_entry if db_entry is not None else ([], None)
    has_lang = any(f == "-x" or (f.startswith("-x") and len(f) > 2) for f in db_flags)
    has_std = any(f.startswith("-std=") for f in db_flags)
    is_c_source = path.suffix.lower() == ".c"
    cmd = [str(clang_exe)]
    if not has_lang:
        cmd.extend(["-x", "c" if is_c_source else "c++"])
    if not has_std:
        cmd.append("-std=c17" if is_c_source else "-std=c++23")
    if has_db_entry:
        # Use the consumer's exact compile-database flags verbatim without injecting any
        # synthetic -D or -I paths that could shadow -isystem or alter header precedence.
        cmd.extend(db_flags)
    else:
        cmd.extend([
            "-DUNICODE",
            "-D_UNICODE",
            "-DWIN32",
            "-D_WIN32",
            "-I", str(path.parent),
            "-I", str(src_root),
        ])
        if (src_root / "include").is_dir():
            cmd.extend(["-I", str(src_root / "include")])
        for sdk_inc in (
            root / "sdk" / "framework" / "include",
            root / "sdk" / "shared" / "resolute-ui" / "include",
            SDK_ROOT / "framework" / "include",
            SDK_ROOT / "shared" / "resolute-ui" / "include",
        ):
            if sdk_inc.is_dir():
                cmd.extend(["-idirafter", str(sdk_inc)])
    cmd.extend(["-Wno-everything", "-ferror-limit=0", "-fsyntax-only", "-Xclang", "-ast-dump=json", str(path)])
    proc = subprocess.run(
        cmd,
        cwd=str(entry_dir) if entry_dir is not None else None,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        creationflags=creationflags,
    )
    if proc.returncode != 0:
        err_line = next((ln.strip() for ln in (proc.stderr or "").splitlines() if ln.strip()), "")
        raise Refusal(f"C01 Clang AST parse failed for {path} (exit {proc.returncode}): {err_line}")
    try:
        ast = json.loads(proc.stdout)
    except json.JSONDecodeError as exc:
        raise Refusal(f"C01 Clang AST parser produced invalid JSON for {path}: {exc}") from None
    if not isinstance(ast, dict) or ast.get("kind") != "TranslationUnitDecl":
        raise Refusal(f"C01 Clang AST parser returned unexpected root for {path}")

    src_root_res = src_root.resolve()
    state: list = [path.resolve(), 1]
    defined: list[tuple[str, Path, int]] = []

    def _in_src_root(p: Path) -> bool:
        try:
            p.relative_to(src_root_res)
            return True
        except ValueError:
            return False

    def _update_loc(loc_obj) -> None:
        if not isinstance(loc_obj, dict):
            return
        eff = loc_obj.get("expansionLoc") or loc_obj
        if isinstance(eff, dict):
            if "file" in eff and isinstance(eff["file"], str):
                fp = Path(eff["file"])
                if not fp.is_absolute() and entry_dir is not None:
                    fp = entry_dir / fp
                state[0] = fp.resolve()
            if "line" in eff and isinstance(eff["line"], int):
                state[1] = eff["line"]

    def _walk(node) -> None:
        if not isinstance(node, dict):
            return
        _update_loc(node.get("loc"))
        _update_loc((node.get("range") or {}).get("begin"))
        if node.get("kind") == "FunctionDecl":
            name = node.get("name")
            if isinstance(name, str) and _in_src_root(state[0]):
                inner = node.get("inner") or []
                if any(
                    isinstance(c, dict) and c.get("kind") in ("CompoundStmt", "CXXTryStmt")
                    for c in inner
                ):
                    defined.append((name, state[0], state[1]))
        for child in node.get("inner") or ():
            _walk(child)

    _walk(ast)
    return defined


def eval_framework_shell(root: Path, tool, spec, ctx):
    """C01: tool contains no private implementation of framework-owned concerns
    (startup, settings, logging, localization, update, preferences, About, DPI, or theme).
    Uses the pinned Clang C++23 raw lexer (`-dump-raw-tokens`) for token/call/type checks
    and the pinned Clang C++23 AST (`-ast-dump=json`) for free-function definitions."""
    clang_exe = _find_clang_cxx()
    if clang_exe is None:
        raise Refusal("C01 requires pinned clang++ (reskit/llvm-mingw/bin/clang++.exe)")
    hits: list[str] = []
    seen_hits: set[str] = set()
    src = root / spec["source_dir"]
    if not src.is_dir():
        return ("FAIL", f"declared source_dir {spec['source_dir']!r} is missing")

    def _add_hit(msg: str) -> None:
        if msg not in seen_hits:
            seen_hits.add(msg)
            hits.append(msg)

    root_res = root.resolve()
    scanned_files: list[Path] = []
    ast_header_candidates: set[Path] = set()

    c01_suffixes = SOURCE_SUFFIXES | {".c"}
    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or (rel_parts and rel_parts[0] == "sdk"):
            continue
        if f.suffix.lower() not in c01_suffixes:
            continue
        scanned_files.append(f)
        tokens = _tokenize_cpp_with_clang(f, clang_exe, keep_strings=True)
        rel_posix = f.relative_to(root).as_posix()
        for idx, (kind, text, lineno) in enumerate(tokens):
            if kind != "raw_identifier":
                continue
            bare_label = _C01_BARE_IDENTIFIERS.get(text)
            if bare_label is not None:
                _add_hit(f"{bare_label} at {rel_posix}:{lineno}")
                continue
            nxt_kind, nxt_text, _ = tokens[idx + 1] if idx + 1 < len(tokens) else ("", "", 0)
            if nxt_kind == "l_paren":
                call_label = _C01_CALL_IDENTIFIERS.get(text)
                if call_label is not None:
                    _add_hit(f"{call_label} at {rel_posix}:{lineno}")
                    continue
                if text in _C01_FUNC_DEFINITIONS:
                    ast_header_candidates.add(f)
            if nxt_kind == "raw_identifier":
                type_label = _C01_TYPE_DECLARATIONS.get((text, nxt_text))
                if type_label is not None:
                    _add_hit(f"{type_label} at {rel_posix}:{lineno}")

    if hits:
        return "FAIL", "; ".join(hits[:6])

    # Run the Clang C++23 AST pass on every translation unit (.c/.cc/.cpp/.cxx) so definitions
    # inside included headers or .inc fragments are evaluated under each TU's exact compile
    # flags without falsely triggering `#ifndef` fallbacks on standalone headers. Only fall
    # back to standalone headers when the tool has no translation units at all.
    tu_files = [f for f in scanned_files if f.suffix.lower() in (".c", ".cc", ".cpp", ".cxx")]
    db_info = _load_compile_database(root)
    ast_runs: list[tuple[Path, tuple[list[str], Path | None] | None]] = []
    if db_info is not None and tu_files:
        db_path, db_entries = db_info
        by_norm: dict[str, list[tuple[Path, str, dict]]] = {}
        for ep_res, ep_norm, entry in db_entries:
            by_norm.setdefault(ep_norm, []).append((ep_res, ep_norm, entry))
        covered: set[str] = set()
        tu_by_norm = {_os.path.normcase(str(f.resolve())): f for f in tu_files}
        for f_norm, f in tu_by_norm.items():
            for ep_res, ep_norm, entry in by_norm.get(f_norm, ()):
                extracted = _extract_entry_flags(entry, ep_norm)
                if extracted is not None:
                    ast_runs.append((f, extracted))
                    covered.add(f_norm)
        # Also evaluate every generated/unity TU under the build directory that #includes
        # any tool source (even when multiple unity targets include the same source).
        db_dir_res = db_path.parent.resolve()
        for ep_res, ep_norm, entry in db_entries:
            try:
                ep_res.relative_to(db_dir_res)
            except ValueError:
                continue
            if not ep_res.is_file():
                continue
            try:
                unity_text = ep_res.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            hits_tu: set[str] = set()
            for m in _UNITY_INCLUDE_RE.finditer(unity_text):
                inc_p = Path(m.group(1))
                if not inc_p.is_absolute():
                    inc_p = ep_res.parent / inc_p
                try:
                    inc_norm = _os.path.normcase(str(inc_p.resolve()))
                except OSError:
                    continue
                if inc_norm in tu_by_norm:
                    hits_tu.add(inc_norm)
            if hits_tu:
                extracted = _extract_entry_flags(entry, ep_norm)
                if extracted is not None:
                    ast_runs.append((ep_res, extracted))
                    covered.update(hits_tu)
        uncovered = set(tu_by_norm.keys()) - covered
        if uncovered:
            missing = sorted(str(tu_by_norm[n]) for n in uncovered)
            raise Refusal(f"C01 translation unit not covered by compile database ({db_path}): {missing[0]}")
    else:
        ast_targets = tu_files if tu_files else sorted(ast_header_candidates)
        ast_runs = [(f, None) for f in ast_targets]
    for target_path, db_entry in ast_runs:
        for fn_name, fn_file, fn_line in _find_defined_functions_with_clang_ast(
            target_path, src, root, clang_exe, db_entry=db_entry
        ):
            def_label = _C01_FUNC_DEFINITIONS.get(fn_name)
            if def_label is not None:
                try:
                    def_rel = fn_file.relative_to(root_res).as_posix()
                except ValueError:
                    def_rel = fn_file.name
                _add_hit(f"{def_label} at {def_rel}:{fn_line}")
    if hits:
        return "FAIL", "; ".join(hits[:6])
    return "PASS", "no private framework-concern implementation found"


_C02_CALL_IDENTIFIERS: dict[str, str] = {
    "WritePrivateProfileString": "private settings writer call",
    "WritePrivateProfileStringW": "private settings writer call",
    "WritePrivateProfileStringA": "private settings writer call",
    "GetPrivateProfileString": "private settings reader call",
    "GetPrivateProfileStringW": "private settings reader call",
    "GetPrivateProfileStringA": "private settings reader call",
    "GetPrivateProfileInt": "private settings reader call",
    "GetPrivateProfileIntW": "private settings reader call",
    "GetPrivateProfileIntA": "private settings reader call",
    "WritePrivateProfileSection": "private settings writer call",
    "WritePrivateProfileSectionW": "private settings writer call",
    "WritePrivateProfileSectionA": "private settings writer call",
    "GetPrivateProfileSection": "private settings reader call",
    "GetPrivateProfileSectionW": "private settings reader call",
    "GetPrivateProfileSectionA": "private settings reader call",
    "WritePrivateProfileStruct": "private settings writer call",
    "WritePrivateProfileStructW": "private settings writer call",
    "WritePrivateProfileStructA": "private settings writer call",
    "GetPrivateProfileStruct": "private settings reader call",
    "GetPrivateProfileStructW": "private settings reader call",
    "GetPrivateProfileStructA": "private settings reader call",
}

_C02_TYPE_DECLARATIONS: dict[tuple[str, str], str] = {
    ("class", "Settings"): "private settings type",
    ("struct", "Settings"): "private settings type",
    ("class", "SettingsManager"): "private settings type",
    ("struct", "SettingsManager"): "private settings type",
    ("class", "SettingsStore"): "private settings type",
    ("struct", "SettingsStore"): "private settings type",
    ("class", "IniFile"): "private INI settings type",
    ("struct", "IniFile"): "private INI settings type",
    ("class", "IniReader"): "private INI reader type",
    ("struct", "IniReader"): "private INI reader type",
    ("class", "IniWriter"): "private INI writer type",
    ("struct", "IniWriter"): "private INI writer type",
    ("class", "ConfigStore"): "private settings type",
    ("struct", "ConfigStore"): "private settings type",
    ("class", "PreferencesStore"): "private settings type",
    ("struct", "PreferencesStore"): "private settings type",
}

_C02_FUNC_DEFINITIONS: dict[str, str] = {
    "LoadSettings": "private settings reader definition",
    "SaveSettings": "private settings writer definition",
    "ReadSettings": "private settings reader definition",
    "WriteSettings": "private settings writer definition",
    "ReadIni": "private INI reader definition",
    "WriteIni": "private INI writer definition",
    "ReadIniValue": "private INI reader definition",
    "WriteIniValue": "private INI writer definition",
}


def eval_settings_absent(root: Path, tool: str, spec: dict, result: dict) -> tuple[str, str]:
    """C02 (absent): verify the tool defines no private settings reader or writer of its own.
    Reuses the pinned Clang raw-token + verbatim compile_commands.json AST pipeline."""
    clang_exe = _find_clang_cxx()
    if clang_exe is None:
        raise Refusal("C02 requires pinned clang++ (reskit/llvm-mingw/bin/clang++.exe)")
    hits: list[str] = []
    seen_hits: set[str] = set()
    src = root / spec["source_dir"]
    if not src.is_dir():
        return ("FAIL", f"declared source_dir {spec['source_dir']!r} is missing")

    def _add_hit(msg: str) -> None:
        if msg not in seen_hits:
            seen_hits.add(msg)
            hits.append(msg)

    root_res = root.resolve()
    scanned_files: list[Path] = []
    ast_header_candidates: set[Path] = set()
    c02_suffixes = SOURCE_SUFFIXES | {".c"}

    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or (rel_parts and rel_parts[0] == "sdk"):
            continue
        if f.suffix.lower() not in c02_suffixes:
            continue
        scanned_files.append(f)
        tokens = _tokenize_cpp_with_clang(f, clang_exe, keep_strings=True)
        rel_posix = f.relative_to(root).as_posix()
        for idx, (kind, text, lineno) in enumerate(tokens):
            if kind != "raw_identifier":
                continue
            nxt_kind, nxt_text, _ = tokens[idx + 1] if idx + 1 < len(tokens) else ("", "", 0)
            if nxt_kind == "l_paren":
                call_label = _C02_CALL_IDENTIFIERS.get(text)
                if call_label is not None:
                    _add_hit(f"{call_label} at {rel_posix}:{lineno}")
                    continue
                if text in _C02_FUNC_DEFINITIONS:
                    ast_header_candidates.add(f)
            if nxt_kind == "raw_identifier":
                type_label = _C02_TYPE_DECLARATIONS.get((text, nxt_text))
                if type_label is not None:
                    _add_hit(f"{type_label} at {rel_posix}:{lineno}")

    if hits:
        return "FAIL", "; ".join(hits[:6])

    tu_files = [f for f in scanned_files if f.suffix.lower() in (".c", ".cc", ".cpp", ".cxx")]
    db_info = _load_compile_database(root)
    ast_runs: list[tuple[Path, tuple[list[str], Path | None] | None]] = []
    if db_info is not None and tu_files:
        db_path, db_entries = db_info
        by_norm: dict[str, list[tuple[Path, str, dict]]] = {}
        for ep_res, ep_norm, entry in db_entries:
            by_norm.setdefault(ep_norm, []).append((ep_res, ep_norm, entry))
        covered: set[str] = set()
        tu_by_norm = {_os.path.normcase(str(f.resolve())): f for f in tu_files}
        for f_norm, f in tu_by_norm.items():
            for ep_res, ep_norm, entry in by_norm.get(f_norm, ()):
                extracted = _extract_entry_flags(entry, ep_norm)
                if extracted is not None:
                    ast_runs.append((f, extracted))
                    covered.add(f_norm)
        db_dir_res = db_path.parent.resolve()
        for ep_res, ep_norm, entry in db_entries:
            try:
                ep_res.relative_to(db_dir_res)
            except ValueError:
                continue
            if not ep_res.is_file():
                continue
            try:
                unity_text = ep_res.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            hits_tu: set[str] = set()
            for m in _UNITY_INCLUDE_RE.finditer(unity_text):
                inc_p = Path(m.group(1))
                if not inc_p.is_absolute():
                    inc_p = ep_res.parent / inc_p
                try:
                    inc_norm = _os.path.normcase(str(inc_p.resolve()))
                except OSError:
                    continue
                if inc_norm in tu_by_norm:
                    hits_tu.add(inc_norm)
            if hits_tu:
                extracted = _extract_entry_flags(entry, ep_norm)
                if extracted is not None:
                    ast_runs.append((ep_res, extracted))
                    covered.update(hits_tu)
        uncovered = set(tu_by_norm.keys()) - covered
        if uncovered:
            missing = sorted(str(tu_by_norm[n]) for n in uncovered)
            raise Refusal(f"C02 translation unit not covered by compile database ({db_path}): {missing[0]}")
    else:
        ast_targets = tu_files if tu_files else sorted(ast_header_candidates)
        ast_runs = [(f, None) for f in ast_targets]

    for target_path, db_entry in ast_runs:
        for fn_name, fn_file, fn_line in _find_defined_functions_with_clang_ast(
            target_path, src, root, clang_exe, db_entry=db_entry
        ):
            def_label = _C02_FUNC_DEFINITIONS.get(fn_name)
            if def_label is not None:
                try:
                    def_rel = fn_file.relative_to(root_res).as_posix()
                except ValueError:
                    def_rel = fn_file.name
                _add_hit(f"{def_label} at {def_rel}:{fn_line}")
    if hits:
        return "FAIL", "; ".join(hits[:6])
    return "PASS", "no private settings reader or writer found"


def _parse_ini_file_for_c03(ini_file: Path) -> dict[tuple[str, str], str]:
    """Independent INI reader for C03 disk verification (UTF-8 / UTF-16 LE BOM,
    case-insensitive section/key, first-occurrence semantics matching framework/src/settings.cpp)."""
    raw = ini_file.read_bytes()
    if raw.startswith(b"\xff\xfe"):
        text = raw[2:].decode("utf-16-le", errors="replace")
    elif raw.startswith(b"\xef\xbb\xbf"):
        text = raw[3:].decode("utf-8", errors="replace")
    else:
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            text = raw.decode("cp1252", errors="replace")
    kv: dict[tuple[str, str], str] = {}
    section = ""
    for line in text.splitlines():
        s = line.strip()
        if not s or s.startswith((";", "#")):
            continue
        if s.startswith("[") and s.endswith("]"):
            section = s[1:-1].strip().lower()
            continue
        if "=" in line:
            k, v = line.split("=", 1)
            k_norm = k.strip().lower()
            if k_norm:
                kv.setdefault((section, k_norm), v.strip())
    return kv


def _run_c03_child(argv: list[str], cwd: Path, timeout_sec: float = 15.0) -> tuple[int, str]:
    """Run a consumer executable for C03 with CREATE_NO_WINDOW | CREATE_SUSPENDED,
    checked Win32 Job Object assignment before resume (killing the entire process tree
    on timeout or teardown), and no inherited output file/pipe (bounded O(1) memory/disk)."""
    if sys.platform != "win32":
        proc = subprocess.Popen(
            argv,
            cwd=str(cwd),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        try:
            return proc.wait(timeout=timeout_sec), ""
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            return -1, f"timed out after {timeout_sec}s"

    import ctypes as _ct
    from ctypes import wintypes as _wt

    k32 = _ct.windll.kernel32
    k32.CreateJobObjectW.argtypes = [_ct.c_void_p, _ct.c_wchar_p]
    k32.CreateJobObjectW.restype = _ct.c_void_p
    k32.SetInformationJobObject.argtypes = [_ct.c_void_p, _ct.c_int, _ct.c_void_p, _ct.c_uint32]
    k32.SetInformationJobObject.restype = _ct.c_int
    k32.AssignProcessToJobObject.argtypes = [_ct.c_void_p, _ct.c_void_p]
    k32.AssignProcessToJobObject.restype = _ct.c_int
    k32.TerminateJobObject.argtypes = [_ct.c_void_p, _ct.c_uint32]
    k32.TerminateJobObject.restype = _ct.c_int
    k32.TerminateProcess.argtypes = [_ct.c_void_p, _ct.c_uint32]
    k32.TerminateProcess.restype = _ct.c_int
    k32.ResumeThread.argtypes = [_ct.c_void_p]
    k32.ResumeThread.restype = _ct.c_uint32
    k32.WaitForSingleObject.argtypes = [_ct.c_void_p, _ct.c_uint32]
    k32.WaitForSingleObject.restype = _ct.c_uint32
    k32.GetExitCodeProcess.argtypes = [_ct.c_void_p, _ct.POINTER(_ct.c_uint32)]
    k32.GetExitCodeProcess.restype = _ct.c_int
    k32.CloseHandle.argtypes = [_ct.c_void_p]
    k32.CloseHandle.restype = _ct.c_int

    class _IO_COUNTERS(_ct.Structure):
        _fields_ = [(f"f{i}", _ct.c_uint64) for i in range(6)]

    class _BASIC_LIMIT(_ct.Structure):
        _fields_ = [
            ("PerProcessUserTimeLimit", _ct.c_int64),
            ("PerJobUserTimeLimit", _ct.c_int64),
            ("LimitFlags", _ct.c_uint32),
            ("MinimumWorkingSetSize", _ct.c_size_t),
            ("MaximumWorkingSetSize", _ct.c_size_t),
            ("ActiveProcessLimit", _ct.c_uint32),
            ("Affinity", _ct.c_size_t),
            ("PriorityClass", _ct.c_uint32),
            ("SchedulingClass", _ct.c_uint32),
        ]

    class _EXT_LIMIT(_ct.Structure):
        _fields_ = [
            ("BasicLimitInformation", _BASIC_LIMIT),
            ("IoInfo", _IO_COUNTERS),
            ("ProcessMemoryLimit", _ct.c_size_t),
            ("JobMemoryLimit", _ct.c_size_t),
            ("PeakProcessMemoryUsed", _ct.c_size_t),
            ("PeakJobMemoryUsed", _ct.c_size_t),
        ]

    class _STARTUPINFOW(_ct.Structure):
        _fields_ = [
            ("cb", _wt.DWORD),
            ("lpReserved", _wt.LPWSTR),
            ("lpDesktop", _wt.LPWSTR),
            ("lpTitle", _wt.LPWSTR),
            ("dwX", _wt.DWORD),
            ("dwY", _wt.DWORD),
            ("dwXSize", _wt.DWORD),
            ("dwYSize", _wt.DWORD),
            ("dwXCountChars", _wt.DWORD),
            ("dwYCountChars", _wt.DWORD),
            ("dwFillAttribute", _wt.DWORD),
            ("dwFlags", _wt.DWORD),
            ("wShowWindow", _wt.WORD),
            ("cbReserved2", _wt.WORD),
            ("lpReserved2", _ct.c_void_p),
            ("hStdInput", _wt.HANDLE),
            ("hStdOutput", _wt.HANDLE),
            ("hStdError", _wt.HANDLE),
        ]

    class _PROCESS_INFORMATION(_ct.Structure):
        _fields_ = [
            ("hProcess", _wt.HANDLE),
            ("hThread", _wt.HANDLE),
            ("dwProcessId", _wt.DWORD),
            ("dwThreadId", _wt.DWORD),
        ]

    k32.CreateProcessW.argtypes = [
        _wt.LPCWSTR, _wt.LPWSTR, _ct.c_void_p, _ct.c_void_p,
        _wt.BOOL, _wt.DWORD, _ct.c_void_p, _wt.LPCWSTR,
        _ct.POINTER(_STARTUPINFOW), _ct.POINTER(_PROCESS_INFORMATION),
    ]
    k32.CreateProcessW.restype = _wt.BOOL

    job = k32.CreateJobObjectW(None, None)
    if not job:
        raise Refusal("C03 failed to create Win32 Job Object for child process isolation")
    ext = _EXT_LIMIT()
    ext.BasicLimitInformation.LimitFlags = 0x00002000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not k32.SetInformationJobObject(job, 9, _ct.byref(ext), _ct.sizeof(ext)):
        k32.CloseHandle(job)
        raise Refusal("C03 failed to configure Win32 Job Object kill-on-close limit")

    cmd_str = subprocess.list2cmdline(argv)
    cmd_buf = _ct.create_unicode_buffer(cmd_str)
    si = _STARTUPINFOW()
    si.cb = _ct.sizeof(_STARTUPINFOW)
    si.dwFlags = 0x00000100  # STARTF_USESTDHANDLES with NULL std handles (no disk/pipe capture)
    si.hStdInput = None
    si.hStdOutput = None
    si.hStdError = None
    pi = _PROCESS_INFORMATION()
    create_flags = subprocess.CREATE_NO_WINDOW | 0x00000004  # CREATE_SUSPENDED
    if not k32.CreateProcessW(
        argv[0], cmd_buf, None, None, False, create_flags, None, str(cwd), _ct.byref(si), _ct.byref(pi)
    ):
        k32.CloseHandle(job)
        return -1, f"CreateProcessW failed for {argv[0]}"

    try:
        if not k32.AssignProcessToJobObject(job, pi.hProcess):
            k32.TerminateProcess(pi.hProcess, 1)
            k32.WaitForSingleObject(pi.hProcess, 5000)
            raise Refusal("C03 failed to assign suspended child process to Win32 Job Object")
        if k32.ResumeThread(pi.hThread) == 0xFFFFFFFF:
            k32.TerminateJobObject(job, 1)
            k32.WaitForSingleObject(pi.hProcess, 5000)
            return -1, "ResumeThread failed"
        wait_rc = k32.WaitForSingleObject(pi.hProcess, int(timeout_sec * 1000))
        if wait_rc != 0:  # WAIT_OBJECT_0 == 0
            k32.TerminateJobObject(job, 1)
            k32.WaitForSingleObject(pi.hProcess, 5000)
            return -1, f"timed out after {timeout_sec}s"
        exit_code = _ct.c_uint32(0xFFFFFFFF)
        if not k32.GetExitCodeProcess(pi.hProcess, _ct.byref(exit_code)):
            return -1, "GetExitCodeProcess failed"
        return int(exit_code.value), ""
    finally:
        k32.TerminateJobObject(job, 1)
        k32.CloseHandle(pi.hThread)
        k32.CloseHandle(pi.hProcess)
        k32.CloseHandle(job)


def eval_settings_readback(root: Path, tool: str, spec: dict, result: dict) -> tuple[str, str]:
    """C03 (readback): drive the consumer executable across fresh processes in an isolated
    empty directory with a per-run nonce: Process 1 writes the nonce via the shared .ini writer
    and exits; C03 independently parses <Tool>.ini on disk; Process 2 starts fresh and verifies
    the nonce; deleting <Tool>.ini causes Process 3 to fail (proving real disk read-back)."""
    import uuid as _uuid

    exe_rel = spec.get("exe")
    if not isinstance(exe_rel, str) or not exe_rel.strip():
        return ("FAIL", "tool spec has no 'exe' path for C03 read-back verification")
    exe_path = Path(exe_rel)
    if not exe_path.is_absolute():
        exe_path = root / exe_path
    if not exe_path.is_file():
        return ("FAIL", f"consumer executable {exe_rel!r} does not exist")

    nonce = f"c03_{_uuid.uuid4().hex}"
    try:
        tmp_run = Path(tempfile.mkdtemp(prefix=f"resolute_c03_{tool}_"))
    except OSError as exc:
        return ("FAIL", f"could not create C03 temp directory: {exc}")
    try:
        rc1, out1 = _run_c03_child([str(exe_path), "--write-setting", str(tmp_run), "C03Probe", nonce], tmp_run)
        if rc1 != 0:
            return ("FAIL", f"C03 writer process failed (exit {rc1}): {out1.strip()[:200]}")

        ini_file = tmp_run / f"{tool}.ini"
        if not ini_file.is_file():
            return ("FAIL", f"writer process did not create {tool}.ini on disk")
        try:
            disk_kv = _parse_ini_file_for_c03(ini_file)
        except OSError as exc:
            return ("FAIL", f"could not read {tool}.ini from disk: {exc}")
        disk_val = disk_kv.get((tool.lower(), "c03probe"))
        if disk_val != nonce:
            return ("FAIL", f"on-disk {tool}.ini mismatch: expected C03Probe={nonce!r}, found {disk_val!r}")

        rc2, out2 = _run_c03_child([str(exe_path), "--verify-setting", str(tmp_run), "C03Probe", nonce], tmp_run)
        if rc2 != 0:
            return ("FAIL", f"C03 fresh reader process failed to recover persisted nonce (exit {rc2}): {out2.strip()[:200]}")

        # Negative proof 1 (file present, wrong expected value): proves the reader compares
        # the actual persisted value rather than merely checking that <Tool>.ini opens.
        wrong_nonce = f"{nonce}_mismatch"
        rc_wrong, out_wrong = _run_c03_child(
            [str(exe_path), "--verify-setting", str(tmp_run), "C03Probe", wrong_nonce], tmp_run
        )
        if rc_wrong != 12:
            return (
                "FAIL",
                f"C03 wrong-value probe expected clean refusal exit 12 with {tool}.ini present, got exit {rc_wrong}: {out_wrong.strip()[:200]}",
            )

        # Negative proof 2: deleting <Tool>.ini must cause a fresh reader process to exit with
        # the designated clean-refusal status (12), never exit 0, crash, or timeout (-1).
        try:
            ini_file.unlink()
        except OSError as exc:
            return ("FAIL", f"could not remove {ini_file} for missing-file probe: {exc}")
        rc3, out3 = _run_c03_child([str(exe_path), "--verify-setting", str(tmp_run), "C03Probe", nonce], tmp_run)
        if rc3 != 12:
            return (
                "FAIL",
                f"C03 missing-file probe expected clean refusal exit 12 after {tool}.ini was deleted, got exit {rc3}: {out3.strip()[:200]}",
            )

        # Require structured typed readback evidence alongside the live nonce check and
        # enforce strict type+value equality (rejecting missing evidence and int 1 vs bool True).
        rec = result.get("settings_readback")
        if isinstance(rec, dict) and tool in rec and isinstance(rec[tool], dict):
            rec = rec[tool]
        if not isinstance(rec, dict):
            return ("FAIL", "missing typed settings_readback evidence in conformance result")
        ini_path = rec.get("ini_path")
        if not isinstance(ini_path, str) or not ini_path.strip():
            return ("FAIL", "typed settings_readback.ini_path is missing")
        if not ini_path.lower().endswith(".ini"):
            return ("FAIL", f"typed settings_readback file {ini_path!r} is not an .ini file")
        if rec.get("fresh_process") is not True:
            return ("FAIL", "typed settings_readback was not verified in a fresh process after restart")
        if rec.get("passed") is not True:
            return ("FAIL", f"typed settings_readback reported passed={rec.get('passed')!r}")
        written = rec.get("written")
        read_back = rec.get("read_back")
        if not isinstance(written, dict) or not written:
            return ("FAIL", "typed settings_readback.written must be a non-empty object")
        if not isinstance(read_back, dict) or not read_back:
            return ("FAIL", "typed settings_readback.read_back must be a non-empty object")
        type_mismatches = [
            f"{k}: wrote {v!r} ({type(v).__name__}), read {read_back.get(k)!r} ({type(read_back.get(k)).__name__})"
            for k, v in written.items()
            if k not in read_back or type(read_back[k]) is not type(v) or read_back[k] != v
        ]
        if type_mismatches:
            return ("FAIL", "typed settings read-back mismatch: " + "; ".join(type_mismatches[:4]))

        return ("PASS", f"fresh-process write, on-disk {tool}.ini read-back, typed parity, and missing-file refusal (exit 12) verified")
    finally:
        shutil.rmtree(tmp_run, ignore_errors=True)


_C04_TYPE_DECLARATIONS: dict[tuple[str, str], str] = {
    ("class", "Logger"): "private logger type",
    ("struct", "Logger"): "private logger type",
    ("class", "LogWriter"): "private log writer type",
    ("struct", "LogWriter"): "private log writer type",
    ("class", "FileLogger"): "private file logger type",
    ("struct", "FileLogger"): "private file logger type",
    ("class", "LogFile"): "private log file type",
    ("struct", "LogFile"): "private log file type",
    ("class", "LogManager"): "private log manager type",
    ("struct", "LogManager"): "private log manager type",
    ("class", "LogRecorder"): "private log recorder type",
    ("struct", "LogRecorder"): "private log recorder type",
}

_C04_FUNC_DEFINITIONS: dict[str, str] = {
    "WriteLog": "private log writer definition",
    "WriteLogLine": "private log writer definition",
    "AppendLog": "private log append definition",
    "AppendLogLine": "private log append definition",
    "FormatLogLine": "private log format definition",
    "OpenLogFile": "private log opener definition",
    "RotateLog": "private log rotator definition",
    "RotateLogFile": "private log rotator definition",
    "ClearLogFile": "private log clear definition",
}

_C04_FILE_OPEN_IDENTIFIERS: frozenset[str] = frozenset({
    "CreateFile", "CreateFileW", "CreateFileA",
    "fopen", "_wfopen", "fopen_s", "_wfopen_s",
    "ofstream", "wofstream",
})


def eval_logging_absent(root: Path, tool: str, spec: dict, result: dict) -> tuple[str, str]:
    """C04 (absent): verify the tool defines no private log writer or log formatter of its own.
    Reuses the pinned Clang raw-token + verbatim compile_commands.json AST pipeline."""
    clang_exe = _find_clang_cxx()
    if clang_exe is None:
        raise Refusal("C04 requires pinned clang++ (reskit/llvm-mingw/bin/clang++.exe)")
    hits: list[str] = []
    seen_hits: set[str] = set()
    src = root / spec["source_dir"]
    if not src.is_dir():
        return ("FAIL", f"declared source_dir {spec['source_dir']!r} is missing")

    def _add_hit(msg: str) -> None:
        if msg not in seen_hits:
            seen_hits.add(msg)
            hits.append(msg)

    root_res = root.resolve()
    scanned_files: list[Path] = []
    ast_header_candidates: set[Path] = set()
    c04_suffixes = SOURCE_SUFFIXES | {".c"}

    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or (rel_parts and rel_parts[0] == "sdk"):
            continue
        if f.suffix.lower() not in c04_suffixes:
            continue
        scanned_files.append(f)
        tokens = _tokenize_cpp_with_clang(f, clang_exe, keep_strings=True)
        rel_posix = f.relative_to(root).as_posix()

        def _extract_call_args(start_idx: int, open_tok: str, close_tok: str) -> list[tuple[str, str, int]]:
            args_out: list[tuple[str, str, int]] = []
            depth = 0
            for j in range(start_idx, len(tokens)):
                tk, tx, ln = tokens[j]
                if tk == open_tok:
                    depth += 1
                    if depth == 1:
                        continue
                elif tk == close_tok:
                    depth -= 1
                    if depth == 0:
                        break
                if depth >= 1:
                    args_out.append((tk, tx, ln))
            return args_out

        def _is_log_path_literal(tok_kind: str, tok_text: str) -> bool:
            if not tok_kind.endswith("string_literal"):
                return False
            low = tok_text.lower()
            return ".log" in low and "*.log" not in low

        # Collect identifiers initialized or assigned from a .log path literal in this file
        # (e.g. `const char* path = "diagnostics.log"; std::ofstream out(path);`) so private
        # log writers that pass a path variable instead of an inline literal are caught too.
        log_path_vars: set[str] = set()
        for idx, (kind, text, _) in enumerate(tokens):
            if kind != "raw_identifier":
                continue
            nxt_k = tokens[idx + 1][0] if idx + 1 < len(tokens) else ""
            if nxt_k == "equal":
                # Scan up to ';' or end of statement for any .log literal.
                j = idx + 2
                while j < len(tokens) and tokens[j][0] != "semi":
                    if _is_log_path_literal(tokens[j][0], tokens[j][1]):
                        log_path_vars.add(text)
                        break
                    j += 1
            elif nxt_k in ("l_paren", "l_brace"):
                init_toks = _extract_call_args(idx + 1, nxt_k, "r_paren" if nxt_k == "l_paren" else "r_brace")
                if any(_is_log_path_literal(ak, ax) for ak, ax, _ in init_toks):
                    log_path_vars.add(text)

        for idx, (kind, text, lineno) in enumerate(tokens):
            if kind != "raw_identifier":
                continue
            nxt_kind, nxt_text, _ = tokens[idx + 1] if idx + 1 < len(tokens) else ("", "", 0)
            if text in _C04_FILE_OPEN_IDENTIFIERS:
                arg_tokens: list[tuple[str, str, int]] = []
                if nxt_kind == "l_paren":
                    arg_tokens = _extract_call_args(idx + 1, "l_paren", "r_paren")
                elif text in ("ofstream", "wofstream") and nxt_kind == "raw_identifier":
                    k2 = tokens[idx + 2][0] if idx + 2 < len(tokens) else ""
                    if k2 == "l_paren":
                        arg_tokens = _extract_call_args(idx + 2, "l_paren", "r_paren")
                    elif k2 == "l_brace":
                        arg_tokens = _extract_call_args(idx + 2, "l_brace", "r_brace")
                has_log_arg = any(
                    _is_log_path_literal(ak, ax) or (ak == "raw_identifier" and ax in log_path_vars)
                    for ak, ax, _ in arg_tokens
                )
                if arg_tokens and has_log_arg:
                    arg_idents = {ax for ak, ax, _ in arg_tokens if ak == "raw_identifier"}
                    arg_strings = [ax.strip('LuU8"') for ak, ax, _ in arg_tokens if ak.endswith("string_literal")]
                    is_read_only = False
                    if text.startswith("CreateFile"):
                        if "GENERIC_READ" in arg_idents and not (
                            {"GENERIC_WRITE", "FILE_APPEND_DATA", "FILE_WRITE_DATA", "GENERIC_ALL"} & arg_idents
                        ):
                            is_read_only = True
                    elif text in ("fopen", "_wfopen", "fopen_s", "_wfopen_s") and len(arg_strings) >= 2:
                        mode_s = arg_strings[-1].lower()
                        if mode_s and all(c in "rbt" for c in mode_s) and "r" in mode_s:
                            is_read_only = True
                    if not is_read_only:
                        _add_hit(f"private .log file open/append call at {rel_posix}:{lineno}")
            if nxt_kind == "l_paren" and text in _C04_FUNC_DEFINITIONS:
                ast_header_candidates.add(f)
            if nxt_kind == "raw_identifier":
                type_label = _C04_TYPE_DECLARATIONS.get((text, nxt_text))
                if type_label is not None:
                    _add_hit(f"{type_label} at {rel_posix}:{lineno}")

    if hits:
        return "FAIL", "; ".join(hits[:6])

    tu_files = [f for f in scanned_files if f.suffix.lower() in (".c", ".cc", ".cpp", ".cxx")]
    db_info = _load_compile_database(root)
    ast_runs: list[tuple[Path, tuple[list[str], Path | None] | None]] = []
    if db_info is not None and tu_files:
        db_path, db_entries = db_info
        by_norm: dict[str, list[tuple[Path, str, dict]]] = {}
        for ep_res, ep_norm, entry in db_entries:
            by_norm.setdefault(ep_norm, []).append((ep_res, ep_norm, entry))
        covered: set[str] = set()
        tu_by_norm = {_os.path.normcase(str(f.resolve())): f for f in tu_files}
        for f_norm, f in tu_by_norm.items():
            for ep_res, ep_norm, entry in by_norm.get(f_norm, ()):
                extracted = _extract_entry_flags(entry, ep_norm)
                if extracted is not None:
                    ast_runs.append((f, extracted))
                    covered.add(f_norm)
        db_dir_res = db_path.parent.resolve()
        for ep_res, ep_norm, entry in db_entries:
            try:
                ep_res.relative_to(db_dir_res)
            except ValueError:
                continue
            if not ep_res.is_file():
                continue
            try:
                unity_text = ep_res.read_text(encoding="utf-8", errors="replace")
            except OSError:
                continue
            hits_tu: set[str] = set()
            for m in _UNITY_INCLUDE_RE.finditer(unity_text):
                inc_p = Path(m.group(1))
                if not inc_p.is_absolute():
                    inc_p = ep_res.parent / inc_p
                try:
                    inc_norm = _os.path.normcase(str(inc_p.resolve()))
                except OSError:
                    continue
                if inc_norm in tu_by_norm:
                    hits_tu.add(inc_norm)
            if hits_tu:
                extracted = _extract_entry_flags(entry, ep_norm)
                if extracted is not None:
                    ast_runs.append((ep_res, extracted))
                    covered.update(hits_tu)
        uncovered = set(tu_by_norm.keys()) - covered
        if uncovered:
            missing = sorted(str(tu_by_norm[n]) for n in uncovered)
            raise Refusal(f"C04 translation unit not covered by compile database ({db_path}): {missing[0]}")
    else:
        ast_targets = tu_files if tu_files else sorted(ast_header_candidates)
        ast_runs = [(f, None) for f in ast_targets]

    for target_path, db_entry in ast_runs:
        for fn_name, fn_file, fn_line in _find_defined_functions_with_clang_ast(
            target_path, src, root, clang_exe, db_entry=db_entry
        ):
            def_label = _C04_FUNC_DEFINITIONS.get(fn_name)
            if def_label is not None:
                try:
                    def_rel = fn_file.relative_to(root_res).as_posix()
                except ValueError:
                    def_rel = fn_file.name
                _add_hit(f"{def_label} at {def_rel}:{fn_line}")
    if hits:
        return "FAIL", "; ".join(hits[:6])
    return "PASS", "no private log writer or formatter found"


_C05_DEFAULT_LEVEL_PREFIXES = {
    "Success": "Success:",
    "Warning": "Warning:",
    "Error": "Error:",
    "Finished": "Finished:",
}
_C05_ACTION_LINE_RE = re.compile(
    r'^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) : '
    r'(?:(.+?) )?'
    r'ACTION="((?:\\.|[^"\\])+)" TARGET="((?:\\.|[^"\\])+)" SESSION="((?:\\.|[^"\\])+)" '
    r'LEVEL="(Information|Success|Warning|Error|Finished)"'
    r'(?: \| .*)?$'
)
_C05_SESSION_START_RE = re.compile(
    r'^(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}) : SESSION_START="((?:\\.|[^"\\])+)"(?: (.*))?$'
)
_C05_PREFIX_FIELD_RE = re.compile(r'P_(SUCCESS|WARNING|ERROR|FINISHED)="((?:\\.|[^"\\])+)"')
_C05_TIMESTAMP_RE = re.compile(r"^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}$")


def _unescape_c05_field(raw: str) -> str:
    return re.sub(r'\\(.)', r'\1', raw)


def _read_nonempty_lines(fpath: Path) -> tuple[list[str] | None, str]:
    try:
        text = fpath.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        return None, f"could not read log file {fpath}: {exc}"
    return [ln.strip() for ln in text.splitlines() if ln.strip()], ""


def _reconcile_c05_log_dir(
    log_dir: Path,
    tool: str,
    expected: dict[tuple[str, str], int],
    *,
    session_id: str | None = None,
    run_started_at: str | None = None,
) -> tuple[str, str]:
    """Reconcile expected `(action, target)` counts against anchored LogAction lines across
    rotated `<tool>.<digits>.log` siblings and active `<tool>.log`.
    When `session_id` is provided (required for submitted `result["logging_actions"]`),
    verifies `session_id == latest_session` (updated by both `SESSION_START` and recovered
    `ACTION` records) and `latest_session_ts >= run_started_at` (when supplied), counting
    only lines stamped with `SESSION="<session_id>"`."""
    log_path = log_dir / f"{tool}.log"
    if not log_path.is_file():
        return ("FAIL", f"log file does not exist: {log_path}")
    if run_started_at is not None and not _C05_TIMESTAMP_RE.match(run_started_at):
        return ("FAIL", f"invalid run_started_at timestamp: {run_started_at!r}")
    rotated_re = re.compile(rf"^{re.escape(tool)}\.(\d+)\.log$", re.IGNORECASE)
    rotated_pairs: list[tuple[int, Path]] = []
    try:
        for sibling in log_dir.iterdir():
            if sibling.is_file() and sibling != log_path:
                rm = rotated_re.match(sibling.name)
                if rm:
                    rotated_pairs.append((int(rm.group(1)), sibling))
    except OSError as exc:
        return ("FAIL", f"could not list log directory {log_dir}: {exc}")
    rotated_pairs.sort(key=lambda pair: pair[0], reverse=True)

    run_lines: list[str] = []
    for _, rp in rotated_pairs:
        rlines, rerr = _read_nonempty_lines(rp)
        if rlines is None:
            return ("FAIL", rerr)
        run_lines.extend(rlines)
    active_lines, err = _read_nonempty_lines(log_path)
    if active_lines is None:
        return ("FAIL", err)
    run_lines.extend(active_lines)

    actual: dict[tuple[str, str], int] = {}
    session_prefixes: dict[str, dict[str, str]] = {}
    latest_session: str | None = None
    latest_session_ts: str | None = None
    for line in run_lines:
        ms = _C05_SESSION_START_RE.match(line)
        if ms:
            latest_session_ts = ms.group(1)
            latest_session = _unescape_c05_field(ms.group(2))
            rest = ms.group(3) or ""
            prefixes = dict(_C05_DEFAULT_LEVEL_PREFIXES)
            for pm in _C05_PREFIX_FIELD_RE.finditer(rest):
                lvl_key = pm.group(1).capitalize()
                prefixes[lvl_key] = _unescape_c05_field(pm.group(2))
            session_prefixes[latest_session] = prefixes
            continue
        m = _C05_ACTION_LINE_RE.match(line)
        if m:
            line_ts = m.group(1)
            line_prefix = m.group(2)
            line_action = _unescape_c05_field(m.group(3))
            line_target = _unescape_c05_field(m.group(4))
            line_session = _unescape_c05_field(m.group(5))
            line_level = m.group(6)
            prefixes = session_prefixes.get(line_session, _C05_DEFAULT_LEVEL_PREFIXES)
            if line_level == "Information":
                if line_prefix is not None:
                    continue
            else:
                if line_prefix != prefixes.get(line_level):
                    continue
            latest_session = line_session
            latest_session_ts = line_ts
            if session_id is not None and line_session != session_id:
                continue
            pair = (line_action, line_target)
            actual[pair] = actual.get(pair, 0) + 1

    if session_id is not None:
        if latest_session is None:
            return ("FAIL", f"no SESSION_START or action session record found in {tool}.log")
        if session_id != latest_session:
            return (
                "FAIL",
                f"stale session_id {session_id!r}: latest session recorded in {tool}.log is {latest_session!r}",
            )
        if run_started_at is not None and (latest_session_ts is None or latest_session_ts < run_started_at):
            return (
                "FAIL",
                f"no log record from current run in {tool}.log (latest timestamp {latest_session_ts!r} < run_started_at {run_started_at!r})",
            )

    mismatches: list[str] = []
    for pair in sorted(set(expected.keys()) | set(actual.keys())):
        exp_n = expected.get(pair, 0)
        act_n = actual.get(pair, 0)
        if exp_n != act_n:
            mismatches.append(f"({pair[0]}, {pair[1]}): expected {exp_n}, found {act_n}")
    if mismatches:
        return ("FAIL", "action log count mismatch: " + "; ".join(mismatches[:6]))
    return ("PASS", f"all {sum(expected.values())} driven action(s) reconciled 1:1 with on-disk log lines")


def eval_logging_action_count(root: Path, tool: str, spec: dict, result: dict) -> tuple[str, str]:
    """C05 (count): independently mints a per-invocation UUID4 session challenge (`c05_session`)
    and drives the consumer executable live across two isolated stages without trusting any
    replayable JSON template:
    (1) Real-actions run (`--run-actions <dir> <c05_session> <target>`) inside a directory
        pre-seeded with a prior session's matching `<tool>.log` and `<tool>.1.log` records,
        proving both normal user-initiated (`user-repair`) and automatic (`memory-trim`)
        operations log 1:1 under `c05_session` and prior-session records can never certify
        a retry even on a failed startup write;
    (2) Forced-termination durability & rotation-spanning probes (`--log-and-terminate`),
        requiring exit code 42 strictly, leading-space and Windows-space UUID targets, and
        real live rotation into `<tool>.1.log`."""
    import uuid as _uuid

    exe_rel = spec.get("exe")
    if not isinstance(exe_rel, str) or not exe_rel.strip():
        return ("FAIL", "tool spec has no 'exe' path for C05 action-count verification")
    exe_path = Path(exe_rel)
    if not exe_path.is_absolute():
        exe_path = root / exe_path
    if not exe_path.is_file():
        return ("FAIL", f"consumer executable {exe_rel!r} does not exist")

    try:
        tmp_run = Path(tempfile.mkdtemp(prefix=f"resolute_c05_{tool}_"))
    except OSError as exc:
        return ("FAIL", f"could not create C05 temp directory: {exc}")
    try:
        # Stage 1: Real consumer operations with C05-minted challenge session ID.
        # Consumers may declare `spec["c05_probe"]` to bind their own command args, observable
        # target post-condition, and expected (action, target) records; defaults cover the
        # framework sample's WM_COMMAND user-repair + WM_TIMER memory-trim contract.
        raw_probe_cfg = spec.get("c05_probe")
        if raw_probe_cfg is not None and not isinstance(raw_probe_cfg, dict):
            return ("FAIL", "spec.c05_probe must be a mapping")
        probe_cfg = raw_probe_cfg if isinstance(raw_probe_cfg, dict) else {}
        act_dir = tmp_run / "real_actions"
        act_logs = act_dir / "Logs"
        act_logs.mkdir(parents=True)
        c05_session = f"c05_{_uuid.uuid4().hex}"
        user_target_path = act_dir / f"user target {_uuid.uuid4().hex[:12]}.txt"
        raw_target_initial = probe_cfg.get("target_initial", "before\n")
        if not isinstance(raw_target_initial, str):
            return ("FAIL", "spec.c05_probe.target_initial must be a string")
        target_initial = raw_target_initial
        user_target_path.write_bytes(target_initial.encode("utf-8"))
        user_target = str(user_target_path)
        subs = {"dir": str(act_dir), "session": c05_session, "target": user_target, "tool": tool}

        def _fmt_probe(template: str, field: str) -> tuple[str | None, str | None]:
            out: list[str] = []
            pos = 0
            n = len(template)
            while pos < n:
                ch = template[pos]
                if ch == "{":
                    if pos + 1 < n and template[pos + 1] == "{":
                        out.append("{")
                        pos += 2
                        continue
                    end = template.find("}", pos + 1)
                    if end == -1:
                        return (None, f"invalid template in spec.c05_probe.{field}: unclosed '{{'")
                    key = template[pos + 1 : end]
                    if key not in subs:
                        return (None, f"invalid template in spec.c05_probe.{field}: unsupported placeholder '{{{key}}}'")
                    out.append(subs[key])
                    pos = end + 1
                elif ch == "}":
                    if pos + 1 < n and template[pos + 1] == "}":
                        out.append("}")
                        pos += 2
                        continue
                    return (None, f"invalid template in spec.c05_probe.{field}: unmatched '}}'")
                else:
                    out.append(ch)
                    pos += 1
            return ("".join(out), None)

        raw_args = probe_cfg.get("args", ["--run-actions", "{dir}", "{session}", "{target}"])
        if not isinstance(raw_args, list) or not raw_args or not all(isinstance(a, str) for a in raw_args):
            return ("FAIL", "spec.c05_probe.args must be a non-empty list of strings")
        act_argv = [str(exe_path)]
        for arg_tmpl in raw_args:
            rendered, err = _fmt_probe(arg_tmpl, "args")
            if err is not None or rendered is None:
                return ("FAIL", err or "invalid spec.c05_probe.args")
            act_argv.append(rendered)

        raw_expected = probe_cfg.get(
            "expected_actions",
            [
                {"action": "user-repair", "target": "{target}"},
                {"action": "memory-trim", "target": "{tool}"},
            ],
        )
        if not isinstance(raw_expected, list) or not raw_expected:
            return ("FAIL", "spec.c05_probe.expected_actions must be a non-empty list")
        stage1_expected: dict[tuple[str, str], int] = {}
        for item in raw_expected:
            if not isinstance(item, dict) or not isinstance(item.get("action"), str) or not isinstance(item.get("target"), str):
                return ("FAIL", "spec.c05_probe.expected_actions entries require string 'action' and 'target'")
            act_rendered, act_err = _fmt_probe(item["action"], "expected_actions.action")
            if act_err is not None or act_rendered is None:
                return ("FAIL", act_err or "invalid spec.c05_probe.expected_actions.action")
            tgt_rendered, tgt_err = _fmt_probe(item["target"], "expected_actions.target")
            if tgt_err is not None or tgt_rendered is None:
                return ("FAIL", tgt_err or "invalid spec.c05_probe.expected_actions.target")
            pair = (act_rendered, tgt_rendered)
            stage1_expected[pair] = stage1_expected.get(pair, 0) + 1

        # Pre-seed matching prior-session records in Logs/ so any retry that mutates state
        # without logging under c05_session CANNOT be certified by prior-session records.
        prior_session = f"prior_{_uuid.uuid4().hex[:12]}"
        prior_lines_1 = [f'2026-12-07 09:00:00 : SESSION_START="{prior_session}" tool={tool}']
        prior_lines_2 = []
        for idx, (act_k, tgt_k) in enumerate(stage1_expected.keys()):
            esc_act = act_k.replace("\\", "\\\\").replace('"', '\\"')
            esc_tgt = tgt_k.replace("\\", "\\\\").replace('"', '\\"')
            ln = f'2026-12-07 09:00:0{idx + 1} : Success: ACTION="{esc_act}" TARGET="{esc_tgt}" SESSION="{prior_session}" LEVEL="Success"'
            (prior_lines_1 if idx == 0 else prior_lines_2).append(ln)
        (act_logs / f"{tool}.1.log").write_text("\n".join(prior_lines_1) + "\n", encoding="utf-8")
        (act_logs / f"{tool}.log").write_text(
            ("\n".join(prior_lines_2) + "\n") if prior_lines_2 else "", encoding="utf-8"
        )

        # Validate independent post-condition mode BEFORE launch:
        # either a consumer-supplied verify_cmd (for non-file system resources: must fail before
        # launch and exit 0 after launch) or a file-target payload check (target_expected must
        # differ from target_initial and bind {session} so a no-op probe can never pass).
        raw_verify_cmd = probe_cfg.get("verify_cmd")
        verify_argv: list[str] | None = None
        expected_target_state: str | None = None
        if raw_verify_cmd is not None:
            if not isinstance(raw_verify_cmd, list) or not raw_verify_cmd or not all(isinstance(a, str) for a in raw_verify_cmd):
                return ("FAIL", "spec.c05_probe.verify_cmd must be a non-empty list of strings")
            verify_argv = []
            for v_tmpl in raw_verify_cmd:
                v_rendered, v_err = _fmt_probe(v_tmpl, "verify_cmd")
                if v_err is not None or v_rendered is None:
                    return ("FAIL", v_err or "invalid spec.c05_probe.verify_cmd")
                verify_argv.append(v_rendered)
            rc_pre, out_pre = _run_c03_child(verify_argv, act_dir)
            if rc_pre != 1:
                return (
                    "FAIL",
                    f"C05 pre-run verify_cmd expected exit 1 (unmet post-condition), got exit {rc_pre}: {out_pre.strip()[:200]}",
                )
        else:
            raw_target_expected = probe_cfg.get("target_expected", "repaired:{session}\n")
            if not isinstance(raw_target_expected, str):
                return ("FAIL", "spec.c05_probe.target_expected must be a string")
            expected_target_state, te_err = _fmt_probe(raw_target_expected, "target_expected")
            if te_err is not None or expected_target_state is None:
                return ("FAIL", te_err or "invalid spec.c05_probe.target_expected")
            if expected_target_state == target_initial or c05_session not in expected_target_state:
                return (
                    "FAIL",
                    "spec.c05_probe.target_expected must differ from target_initial and include {session}",
                )

        rc_act, out_act = _run_c03_child(act_argv, act_dir)
        if rc_act != 0:
            return ("FAIL", f"C05 real-actions run failed (exit {rc_act}): {out_act.strip()[:200]}")

        # Independently verify the consumer's operation actually mutated its target resource
        # before reconciling the log record (prevents certifying an operation that never occurred).
        if verify_argv is not None:
            rc_post, out_post = _run_c03_child(verify_argv, act_dir)
            if rc_post != 0:
                return ("FAIL", f"C05 verify_cmd failed after consumer operation (exit {rc_post}): {out_post.strip()[:200]}")
        else:
            assert expected_target_state is not None
            try:
                actual_target_bytes = user_target_path.read_bytes()
            except OSError as exc:
                return ("FAIL", f"C05 could not read back operation target {user_target_path}: {exc}")
            if actual_target_bytes != expected_target_state.encode("utf-8"):
                return (
                    "FAIL",
                    f"C05 consumer operation did not apply expected on-disk change to {user_target_path.name}",
                )

        v_act, d_act = _reconcile_c05_log_dir(
            act_logs,
            tool,
            stage1_expected,
            session_id=c05_session,
        )
        if v_act != "PASS":
            return ("FAIL", f"C05 real-actions reconciliation failed: {d_act}")

        # Stage 2: Forced-termination durability + live rotation-spanning probes in a clean subdir.
        probe_dir = tmp_run / "forced_probes"
        probe_dir.mkdir(parents=True)

        # Probe 1: leading-space target + forced-termination durability (exit 42 required, never graceful 0).
        target1 = f" c05_{_uuid.uuid4().hex}"
        rc1, out1 = _run_c03_child(
            [str(exe_path), "--log-and-terminate", str(probe_dir), "c05-probe-1", target1], probe_dir
        )
        if rc1 != 42:
            return ("FAIL", f"C05 probe 1 expected forced-termination exit 42, got exit {rc1}: {out1.strip()[:200]}")

        log_dir = probe_dir / "Logs"
        v1, d1 = _reconcile_c05_log_dir(log_dir, tool, {("c05-probe-1", target1): 1})
        if v1 != "PASS":
            return ("FAIL", f"C05 probe 1 reconciliation failed: {d1}")

        # Probe 2: set LoggingStorageSize so Probe 2's startup line rotates Probe 1 into <tool>.1.log
        # while Probe 2's Windows-space action target lands in the new active <tool>.log.
        log_file = log_dir / f"{tool}.log"
        sz1 = log_file.stat().st_size
        cap = sz1 + 40
        ini_file = probe_dir / f"{tool}.ini"
        try:
            ini_file.write_text(
                f"[{tool}]\r\nLoggingEnabled=1\r\nLoggingStorageSize={cap}\r\n",
                encoding="utf-8",
            )
        except OSError as exc:
            return ("FAIL", f"could not write C05 rotation cap to {ini_file}: {exc}")

        target2 = f"C:\\Program Files\\c05_{_uuid.uuid4().hex[:12]}"
        rc2, out2 = _run_c03_child(
            [str(exe_path), "--log-and-terminate", str(probe_dir), "c05-probe-2", target2], probe_dir
        )
        if rc2 != 42:
            return ("FAIL", f"C05 probe 2 expected forced-termination exit 42, got exit {rc2}: {out2.strip()[:200]}")

        rot_file = log_dir / f"{tool}.1.log"
        if not rot_file.is_file():
            return ("FAIL", f"C05 rotation probe did not produce {tool}.1.log at cap={cap}")

        v2, d2 = _reconcile_c05_log_dir(
            log_dir,
            tool,
            {("c05-probe-1", target1): 1, ("c05-probe-2", target2): 1},
        )
        if v2 != "PASS":
            return ("FAIL", f"C05 rotation-spanning reconciliation failed: {d2}")

        return (
            "PASS",
            "live C05 challenge session (user+auto actions ignoring prior session), forced-exit (42) durability, leading-space & Windows-space targets, and rotation-spanning 1:1 count verified",
        )
    except (OSError, UnicodeEncodeError) as exc:
        return ("FAIL", f"C05 probe I/O or encoding error: {exc}")
    finally:
        shutil.rmtree(tmp_run, ignore_errors=True)


_C06_PACK_OPEN_IDENTIFIERS = {
    "CreateFileW", "CreateFileA", "CreateFile2",
    "fopen", "_wfopen", "fopen_s", "_wfopen_s",
    "ifstream", "wifstream", "fstream", "wfstream",
    "GetPrivateProfileStringW", "GetPrivateProfileStringA",
    "GetPrivateProfileSectionW", "GetPrivateProfileSectionA",
}

_C06_PRIVATE_LOADER_RE = re.compile(
    r"^(?:Load|Parse|Read)(?:Language|Lang|Lng|Locale|Translation|Translations)(?:Pack|File|Strings)?$"
    r"|^(?:Language|Localization|Lng|Translation)Pack?(?:Loader|Parser|Reader)$",
    re.IGNORECASE,
)

_C07_SURFACE_TEXT_SINKS = {
    "SetWindowTextW", "SetWindowTextA",
    "MessageBoxW", "MessageBoxA", "MessageBoxExW", "MessageBoxExA",
    "AppendMenuW", "AppendMenuA", "ModifyMenuW", "ModifyMenuA",
    "DrawTextW", "DrawTextA", "TextOutW", "TextOutA",
    "SetTitle", "SetLabel", "SetText", "SetTooltip", "SetStatusText",
    "SetHeaderTitle", "SetButtonText", "ShowMessage", "ShowNotice",
}


def _split_top_level_args(
    tokens: list[tuple[str, str, int]], open_idx: int, open_tok: str = "l_paren", close_tok: str = "r_paren"
) -> list[list[tuple[str, str, int]]]:
    args: list[list[tuple[str, str, int]]] = []
    cur: list[tuple[str, str, int]] = []
    depth = 0
    for j in range(open_idx, len(tokens)):
        tk, tx, ln = tokens[j]
        if tk == open_tok:
            depth += 1
            if depth == 1:
                continue
        elif tk == close_tok:
            depth -= 1
            if depth == 0:
                if cur:
                    args.append(cur)
                break
        elif tk == "comma" and depth == 1:
            args.append(cur)
            cur = []
            continue
        if depth >= 1:
            cur.append((tk, tx, ln))
    return args


def _split_top_level_call_args(tokens: list[tuple[str, str, int]], open_paren_idx: int) -> list[list[tuple[str, str, int]]]:
    return _split_top_level_args(tokens, open_paren_idx, "l_paren", "r_paren")


def _is_func_body_open_brace(tokens: list[tuple[str, str, int]], brace_idx: int) -> bool:
    """Return True when tokens[brace_idx] ('{') opens a function/method body (including trailing return types, requires clauses, and ctor-initializers)."""
    if brace_idx <= 0:
        return False
    if tokens[brace_idx - 1][0] == "equal":
        return False
    # Scan backward to the start of this declaration (previous ';', '{', or '}' at paren depth 0).
    start = brace_idx - 1
    p_depth = 0
    while start >= 0:
        tk = tokens[start][0]
        if tk == "r_paren":
            p_depth += 1
        elif tk == "l_paren":
            if p_depth == 0:
                break
            p_depth -= 1
        elif p_depth == 0 and tk in ("semi", "l_brace", "r_brace"):
            break
        start -= 1
    header = tokens[start + 1 : brace_idx]
    if not header:
        return False
    # Reject initializer assignments (`int x = { ... }`) at depth 0, while allowing
    # `extern "C"` linkage and elaborated return types (`struct Foo f() {`).
    p_depth = 0
    a_depth = 0
    for tk, _, _ in header:
        if tk == "l_paren":
            p_depth += 1
        elif tk == "r_paren":
            p_depth = max(0, p_depth - 1)
        elif tk == "less":
            a_depth += 1
        elif tk == "greater":
            a_depth = max(0, a_depth - 1)
        elif p_depth == 0 and a_depth == 0 and tk == "equal":
            return False
    # A function/method header has a parameter list '(...)' outside attributes/templates
    # whose '(' is not preceded by a control-statement or type-attribute keyword.
    _NON_FUNC_PAREN_KEYWORDS = {
        "if", "for", "while", "switch", "catch",
        "__declspec", "__attribute__", "alignas", "decltype", "static_assert",
    }
    sq_depth = 0
    hi = 0
    while hi < len(header):
        tk = header[hi][0]
        if tk == "l_square":
            sq_depth += 1
        elif tk == "r_square":
            sq_depth = max(0, sq_depth - 1)
        elif sq_depth == 0 and tk == "l_paren":
            before_k = header[hi - 1][0] if hi > 0 else ""
            before_t = header[hi - 1][1] if hi > 0 else ""
            if before_k == "raw_identifier" and before_t in _NON_FUNC_PAREN_KEYWORDS:
                pd = 0
                while hi < len(header):
                    if header[hi][0] == "l_paren":
                        pd += 1
                    elif header[hi][0] == "r_paren":
                        pd -= 1
                        if pd == 0:
                            break
                    hi += 1
                hi += 1
                continue
            return True
        hi += 1
    return False


def eval_l10n_absent(root: Path, tool: str, spec: dict, cfg: dict):
    """C06: no tool-owned .lng parser or localization loader outside framework/src/localization.cpp."""
    src_rel = spec.get("source_dir")
    if not src_rel:
        return ("FAIL", f"{tool} conformance entry has no source_dir for C06")
    src = (root / src_rel).resolve()
    if not src.exists():
        return ("FAIL", f"{src_rel} does not exist")
    clang_exe = _find_clang_cxx()
    if clang_exe is None:
        return ("FAIL", "pinned llvm-mingw clang++.exe not found for C06")

    c_suffixes = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}
    scanned: list[Path] = []
    findings: list[str] = []

    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or (rel_parts and rel_parts[0] == "sdk"):
            continue
        if f.suffix.lower() not in c_suffixes:
            continue
        scanned.append(f)
        tokens = _tokenize_cpp_with_clang(f, clang_exe, keep_strings=True)
        rel_posix = f.relative_to(root).as_posix()

        def _is_lng_literal(tk: str, tx: str) -> bool:
            if not tk.endswith("string_literal"):
                return False
            return ".lng" in tx.lower()

        def _extract_root_var_before(op_idx: int) -> str | None:
            # Walk backward across member/call chains like `entry.path().extension()` to find root `entry`.
            j = op_idx - 1
            p_depth = 0
            b_depth = 0
            root_ident: str | None = None
            while j >= 0:
                tk, tx, _ = tokens[j]
                if tk == "r_paren":
                    p_depth += 1
                elif tk == "l_paren":
                    if p_depth == 0:
                        break
                    p_depth -= 1
                elif tk == "r_square":
                    b_depth += 1
                elif tk == "l_square":
                    if b_depth == 0:
                        break
                    b_depth -= 1
                elif p_depth == 0 and b_depth == 0:
                    if tk == "raw_identifier":
                        root_ident = tx
                    elif tk in ("period", "arrow", "coloncolon"):
                        pass
                    else:
                        break
                j -= 1
            return root_ident

        # Function-scoped monotonic may-taint analysis for .lng paths/handles.
        # Every function/method body gets its own taint set (discarded at its closing '}'),
        # while nested blocks/lambdas inside a function share that function's taint set so
        # multi-declarator (`WIN32_FIND_DATAW first, fd;`) and inner-block updates never lose taint.
        file_lng_taint: set[str] = set()
        brace_stack: list[set[str] | None] = []
        active_func_taint: set[str] | None = None

        def _cur_lng_taint() -> set[str]:
            return active_func_taint if active_func_taint is not None else file_lng_taint

        def _is_lng_tainted(name: str) -> bool:
            return (active_func_taint is not None and name in active_func_taint) or name in file_lng_taint

        def _taint_lng_var(name: str) -> None:
            _cur_lng_taint().add(name)

        for idx, (kind, text, lineno) in enumerate(tokens):
            if kind == "l_brace":
                if active_func_taint is None and _is_func_body_open_brace(tokens, idx):
                    active_func_taint = set()
                    brace_stack.append(active_func_taint)
                else:
                    brace_stack.append(None)
                continue
            if kind == "r_brace":
                if brace_stack:
                    popped = brace_stack.pop()
                    if popped is not None:
                        active_func_taint = None
                continue
            # Track variables compared against a .lng literal (e.g., `entry.path().extension() == L".lng"`).
            if kind in ("equalequal", "exclaimequal"):
                if idx + 1 < len(tokens) and _is_lng_literal(tokens[idx + 1][0], tokens[idx + 1][1]):
                    rv = _extract_root_var_before(idx)
                    if rv:
                        _taint_lng_var(rv)
                elif idx > 0 and _is_lng_literal(tokens[idx - 1][0], tokens[idx - 1][1]):
                    if idx + 1 < len(tokens) and tokens[idx + 1][0] == "raw_identifier":
                        _taint_lng_var(tokens[idx + 1][1])
                continue
            if kind != "raw_identifier":
                continue

            nxt_k = tokens[idx + 1][0] if idx + 1 < len(tokens) else ""
            if _C06_PRIVATE_LOADER_RE.match(text):
                # Flag private localization loader definitions (function or class/struct).
                prev_k = tokens[idx - 1][0] if idx > 0 else ""
                prev_t = tokens[idx - 1][1] if idx > 0 else ""
                if prev_k == "raw_identifier" and prev_t in ("class", "struct"):
                    findings.append(f"{rel_posix}:{lineno} defines private localization type '{text}'")
                elif nxt_k == "l_paren":
                    depth = 0
                    end_p = -1
                    for j in range(idx + 1, len(tokens)):
                        if tokens[j][0] == "l_paren":
                            depth += 1
                        elif tokens[j][0] == "r_paren":
                            depth -= 1
                            if depth == 0:
                                end_p = j
                                break
                    if end_p != -1:
                        k_after = end_p + 1
                        while k_after < len(tokens) and tokens[k_after][1] in ("const", "noexcept", "override"):
                            k_after += 1
                        if k_after < len(tokens) and tokens[k_after][0] == "l_brace":
                            findings.append(f"{rel_posix}:{lineno} defines private localization loader '{text}()'")

            # Track `FindFirstFileW/A(L"...*.lng", &fd)` (arg 1) and `FindFirstFileExW/A(L"...*.lng", info, &fd, ...)` (arg 2).
            if text in ("FindFirstFileW", "FindFirstFileA", "FindFirstFileExW", "FindFirstFileExA") and nxt_k == "l_paren":
                call_args = _split_top_level_call_args(tokens, idx + 1)
                if call_args and any(_is_lng_literal(ak, ax) for ak, ax, _ in call_args[0]):
                    out_idx = 2 if text.startswith("FindFirstFileEx") else 1
                    if len(call_args) > out_idx:
                        for ak, ax, _ in call_args[out_idx]:
                            if ak == "raw_identifier":
                                _taint_lng_var(ax)
                    for extra_arg in call_args[1:]:
                        for ej, (ak, ax, _) in enumerate(extra_arg):
                            if ak == "amp" and ej + 1 < len(extra_arg) and extra_arg[ej + 1][0] == "raw_identifier":
                                _taint_lng_var(extra_arg[ej + 1][1])

            # Track `name.ends_with(L".lng")` / `name.find(L".lng")` receiver variable.
            if text in ("ends_with", "find", "rfind") and nxt_k == "l_paren" and idx >= 2:
                prev_k = tokens[idx - 1][0]
                if prev_k in ("period", "arrow"):
                    call_args = _split_top_level_call_args(tokens, idx + 1)
                    if any(_is_lng_literal(ak, ax) for a in call_args for ak, ax, _ in a):
                        rv = _extract_root_var_before(idx - 1)
                        if rv:
                            _taint_lng_var(rv)

            if text in _C06_PACK_OPEN_IDENTIFIERS:
                arg_toks: list[tuple[str, str, int]] = []
                if nxt_k in ("l_paren", "l_brace"):
                    close_k = "r_paren" if nxt_k == "l_paren" else "r_brace"
                    for a in _split_top_level_args(tokens, idx + 1, nxt_k, close_k):
                        arg_toks.extend(a)
                elif text in ("ifstream", "wifstream", "fstream", "wfstream") and nxt_k == "raw_identifier":
                    k2 = tokens[idx + 2][0] if idx + 2 < len(tokens) else ""
                    if k2 in ("l_paren", "l_brace"):
                        close_k2 = "r_paren" if k2 == "l_paren" else "r_brace"
                        for a in _split_top_level_args(tokens, idx + 2, k2, close_k2):
                            arg_toks.extend(a)
                if arg_toks and any(
                    _is_lng_literal(ak, ax)
                    or (
                        ak == "raw_identifier"
                        and (aj == 0 or arg_toks[aj - 1][0] not in ("period", "arrow", "coloncolon"))
                        and _is_lng_tainted(ax)
                    )
                    for aj, (ak, ax, _) in enumerate(arg_toks)
                ):
                    findings.append(f"{rel_posix}:{lineno} opens .lng pack directly via {text}")
                continue

            prev_k = tokens[idx - 1][0] if idx > 0 else ""
            prev_t = tokens[idx - 1][1] if idx > 0 else ""
            if prev_k in ("period", "arrow", "coloncolon"):
                continue
            is_decl = prev_k in ("raw_identifier", "greater", "star", "amp") and prev_t not in (
                "return", "if", "while", "for", "switch", "catch", "else", "do",
                "goto", "delete", "throw", "co_return", "co_yield", "case",
            )
            if nxt_k == "equal":
                j = idx + 2
                while j < len(tokens) and tokens[j][0] != "semi":
                    tk, tx, _ = tokens[j]
                    if _is_lng_literal(tk, tx) or (
                        tk == "raw_identifier"
                        and (j == idx + 2 or tokens[j - 1][0] not in ("period", "arrow", "coloncolon"))
                        and _is_lng_tainted(tx)
                    ):
                        _taint_lng_var(text)
                        break
                    j += 1
            elif nxt_k in ("l_paren", "l_brace") and is_decl:
                close_k = "r_paren" if nxt_k == "l_paren" else "r_brace"
                depth = 0
                for j in range(idx + 1, len(tokens)):
                    tk, tx, _ = tokens[j]
                    if tk == nxt_k:
                        depth += 1
                    elif tk == close_k:
                        depth -= 1
                        if depth == 0:
                            break
                    elif depth >= 1 and (
                        _is_lng_literal(tk, tx)
                        or (
                            tk == "raw_identifier"
                            and (j == idx + 1 or tokens[j - 1][0] not in ("period", "arrow", "coloncolon"))
                            and _is_lng_tainted(tx)
                        )
                    ):
                        _taint_lng_var(text)
                        break

    if not scanned:
        return ("FAIL", f"no C/C++ source files found under {src_rel}")
    if findings:
        return ("FAIL", "; ".join(findings[:5]))
    return ("PASS", f"no private localization loader or .lng parsing found across {len(scanned)} file(s)")


def eval_l10n_surface_strings(root: Path, tool: str, spec: dict, cfg: dict):
    """C07: no raw user-visible string literal passed directly to UI surface text sinks."""
    src_rel = spec.get("source_dir")
    if not src_rel:
        return ("FAIL", f"{tool} conformance entry has no source_dir for C07")
    src = (root / src_rel).resolve()
    if not src.exists():
        return ("FAIL", f"{src_rel} does not exist")
    clang_exe = _find_clang_cxx()
    if clang_exe is None:
        return ("FAIL", "pinned llvm-mingw clang++.exe not found for C07")

    c_suffixes = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}
    scanned: list[Path] = []
    findings: list[str] = []

    for f in sorted(p for p in src.rglob("*") if p.is_file()):
        rel_parts = f.relative_to(root).parts
        if "build" in rel_parts or (rel_parts and rel_parts[0] == "sdk"):
            continue
        if f.suffix.lower() not in c_suffixes:
            continue
        scanned.append(f)
        tokens = _tokenize_cpp_with_clang(f, clang_exe, keep_strings=True)
        rel_posix = f.relative_to(root).as_posix()

        _l10n_lookup_names = {"Get", "Format", "Translate", "Tr", "Localized"}

        def _is_user_text_literal(tk: str, tx: str) -> bool:
            if not tk.endswith("string_literal"):
                return False
            q = tx.find('"')
            inner = tx[q + 1 : -1] if q != -1 and tx.endswith('"') else ""
            return any(ch.isalpha() for ch in inner)

        def _find_unlocalized_literal(expr_tokens: list[tuple[str, str, int]]) -> tuple[str, int] | None:
            # Walk expression tokens, skipping arguments inside localization lookup calls
            # (e.g. loc.Get(L"Main", L"Title") or loc.Format(L"Main", L"Body", ...)),
            # while catching both top-level literals and literals inside non-l10n formatting calls.
            skip_depths: list[int] = []
            depth = 0
            for j, (ak, ax, aln) in enumerate(expr_tokens):
                if ak == "l_paren":
                    depth += 1
                    prev_k = expr_tokens[j - 1][0] if j > 0 else ""
                    prev_x = expr_tokens[j - 1][1] if j > 0 else ""
                    if prev_k == "raw_identifier" and prev_x in _l10n_lookup_names:
                        skip_depths.append(depth)
                elif ak == "r_paren":
                    if skip_depths and skip_depths[-1] == depth:
                        skip_depths.pop()
                    depth = max(0, depth - 1)
                elif not skip_depths and _is_user_text_literal(ak, ax):
                    return (ax, aln)
            return None

        # Function-scoped monotonic may-taint analysis for raw user-visible string literals.
        # Every function/method body gets its own taint map (discarded at its closing '}'),
        # while nested blocks/lambdas inside a function share that function's taint map.
        file_c07_taint: dict[str, str] = {}
        c07_brace_stack: list[dict[str, str] | None] = []
        active_c07_func_taint: dict[str, str] | None = None

        def _cur_c07_taint() -> dict[str, str]:
            return active_c07_func_taint if active_c07_func_taint is not None else file_c07_taint

        def _lookup_taint(name: str) -> str | None:
            if active_c07_func_taint is not None and name in active_c07_func_taint:
                return active_c07_func_taint[name] or None
            if name in file_c07_taint:
                return file_c07_taint[name] or None
            return None

        def _find_tainted_var(expr_tokens: list[tuple[str, str, int]]) -> tuple[str, str, int] | None:
            skip_depths: list[int] = []
            depth = 0
            for j, (ak, ax, aln) in enumerate(expr_tokens):
                if ak == "l_paren":
                    depth += 1
                    prev_k = expr_tokens[j - 1][0] if j > 0 else ""
                    prev_x = expr_tokens[j - 1][1] if j > 0 else ""
                    if prev_k == "raw_identifier" and prev_x in _l10n_lookup_names:
                        skip_depths.append(depth)
                elif ak == "r_paren":
                    if skip_depths and skip_depths[-1] == depth:
                        skip_depths.pop()
                    depth = max(0, depth - 1)
                elif not skip_depths and ak == "raw_identifier":
                    prev_k = expr_tokens[j - 1][0] if j > 0 else ""
                    if prev_k in ("period", "arrow", "coloncolon"):
                        continue
                    taint = _lookup_taint(ax)
                    if taint is not None:
                        return (ax, taint, aln)
            return None

        def _collect_rhs(start_idx: int) -> list[tuple[str, str, int]]:
            rhs: list[tuple[str, str, int]] = []
            p_depth = 0
            b_depth = 0
            j = start_idx
            while j < len(tokens):
                tk, tx, ln = tokens[j]
                if tk == "l_paren":
                    p_depth += 1
                elif tk == "r_paren":
                    if p_depth == 0:
                        break
                    p_depth -= 1
                elif tk == "l_brace":
                    b_depth += 1
                elif tk == "r_brace":
                    if b_depth == 0:
                        break
                    b_depth -= 1
                elif p_depth == 0 and b_depth == 0 and tk in ("semi", "comma"):
                    break
                rhs.append((tk, tx, ln))
                j += 1
            return rhs

        for idx, (kind, text, lineno) in enumerate(tokens):
            if kind == "l_brace":
                if active_c07_func_taint is None and _is_func_body_open_brace(tokens, idx):
                    active_c07_func_taint = {}
                    c07_brace_stack.append(active_c07_func_taint)
                else:
                    c07_brace_stack.append(None)
                continue
            if kind == "r_brace":
                if c07_brace_stack:
                    popped = c07_brace_stack.pop()
                    if popped is not None:
                        active_c07_func_taint = None
                continue
            if kind != "raw_identifier":
                continue

            nxt_k = tokens[idx + 1][0] if idx + 1 < len(tokens) else ""
            if text in _C07_SURFACE_TEXT_SINKS and nxt_k == "l_paren":
                args = _split_top_level_call_args(tokens, idx + 1)
                for arg in args:
                    hit = _find_unlocalized_literal(arg)
                    if hit is not None:
                        findings.append(f"{rel_posix}:{hit[1]} passes raw literal {hit[0]} to {text}()")
                        break
                    thit = _find_tainted_var(arg)
                    if thit is not None:
                        findings.append(
                            f"{rel_posix}:{thit[2]} passes raw-literal variable '{thit[0]}' ({thit[1]}) to {text}()"
                        )
                        break
                continue

            if text in _l10n_lookup_names:
                continue
            prev_k = tokens[idx - 1][0] if idx > 0 else ""
            prev_t = tokens[idx - 1][1] if idx > 0 else ""
            if prev_k in ("period", "arrow", "coloncolon"):
                continue
            is_decl = prev_k in ("raw_identifier", "greater", "star", "amp") and prev_t not in (
                "return", "if", "while", "for", "switch", "catch", "else", "do",
                "goto", "delete", "throw", "co_return", "co_yield", "case",
            )
            if nxt_k == "equal":
                rhs = _collect_rhs(idx + 2)
                hit = _find_unlocalized_literal(rhs)
                taint_val: str | None = hit[0] if hit is not None else None
                if taint_val is None:
                    thit = _find_tainted_var(rhs)
                    if thit is not None:
                        taint_val = thit[1]
                if taint_val is not None:
                    _cur_c07_taint()[text] = taint_val
                elif is_decl and text not in _cur_c07_taint():
                    _cur_c07_taint()[text] = ""
            elif nxt_k in ("l_paren", "l_brace") and is_decl:
                close_k = "r_paren" if nxt_k == "l_paren" else "r_brace"
                init_toks: list[tuple[str, str, int]] = []
                for a in _split_top_level_args(tokens, idx + 1, nxt_k, close_k):
                    init_toks.extend(a)
                hit = _find_unlocalized_literal(init_toks)
                if hit is not None:
                    _cur_c07_taint()[text] = hit[0]
                else:
                    thit = _find_tainted_var(init_toks)
                    if thit is not None:
                        _cur_c07_taint()[text] = thit[1]
                    elif text not in _cur_c07_taint():
                        _cur_c07_taint()[text] = ""

    if not scanned:
        return ("FAIL", f"no C/C++ source files found under {src_rel}")
    if findings:
        return ("FAIL", "; ".join(findings[:5]))
    return ("PASS", f"no raw user-visible string literal passed to UI surface sinks across {len(scanned)} file(s)")


EVALUATORS = {
    "C01": eval_framework_shell,
    "C02": eval_settings_absent,
    "C03": eval_settings_readback,
    "C04": eval_logging_absent,
    "C05": eval_logging_action_count,
    "C06": eval_l10n_absent,
    "C07": eval_l10n_surface_strings,
    "C22": eval_generated_values,
    "C23": eval_layout,
    "C24": eval_build_clean,
    "C34": eval_hardening,
}

REPAIR_SUBJECT_RES = [
    re.compile(r'RepairItem\s*\{\s*"([^"]+)"'),
    re.compile(r'REPAIR_ITEM\s*\(\s*"([^"]+)"'),
    re.compile(r'repair_subject\s*=\s*"([^"]+)"'),
]


def repair_duplicate_problems(root: Path):
    subjects = {}
    problems = []
    bases = [root / "extensions", root / "src" / "repair", root / "src"]
    seen_files = set()
    for base in bases:
        if not base.is_dir():
            continue
        for f in sorted(p for p in base.rglob("*") if p.is_file()):
            if f in seen_files or "build" in f.parts:
                continue
            seen_files.add(f)
            if f.suffix.lower() not in SOURCE_SUFFIXES:
                continue
            text = f.read_text(errors="replace")
            for rx in REPAIR_SUBJECT_RES:
                for m in rx.finditer(text):
                    where = f.relative_to(root).as_posix()
                    # The owning tool: extensions/<Tool>/ or launcher.
                    parts = Path(where).parts
                    owner = parts[1] if parts[0] == "extensions" and len(parts) > 1 else "launcher"
                    if m.group(1) in subjects and subjects[m.group(1)][0] != owner:
                        problems.append(
                            f"repair subject '{m.group(1)}' declared by both "
                            f"{subjects[m.group(1)][0]} ({subjects[m.group(1)][1]}) and {owner} ({where})"
                        )
                    subjects.setdefault(m.group(1), (owner, where))
    return problems, len(subjects)


_INPUT_SUFFIXES = frozenset({
    ".h", ".hpp", ".hh", ".c", ".cc", ".cpp", ".cxx", ".inl", ".rc", ".rc2",
    ".manifest", ".cmake", ".in", ".json",
})


class _SdkRatchetAdapter:
    """Adapter exposing Resolute's ratchet helpers over Resolute-SDK's tidy-ratchet.py."""

    def __init__(self, mod):
        self._mod = mod

    def input_manifest(self, root: Path) -> str:
        import hashlib as _hashlib

        entries = []
        for base_name in (
            "src", "shared", "sdk/shared", "sdk/cmake", "sdk/tests",
            "extensions", "cmake", "tests", "resources",
        ):
            base = root / base_name
            if not base.is_dir():
                continue
            for f in sorted(p for p in base.rglob("*") if p.is_file()):
                if "build" in f.parts:
                    continue
                if f.suffix.lower() in _INPUT_SUFFIXES or f.name in (
                    ".clang-tidy", "CMakeLists.txt", "CMakePresets.json",
                ):
                    entries.append(f)
        for extra in (
            root / "CMakeLists.txt",
            root / ".clang-tidy",
            root / "CMakePresets.json",
            root / "sdk" / ".clang-tidy",
        ):
            if extra.is_file():
                entries.append(extra)
        h = _hashlib.sha256()
        for f in sorted(set(entries)):
            h.update(f.relative_to(root).as_posix().encode("utf-8"))
            h.update(b"\0")
            h.update(_hashlib.sha256(f.read_bytes()).hexdigest().encode("ascii"))
            h.update(b"\n")
        return h.hexdigest()

    def parse_baseline(self, text: str, expected_targets) -> dict:
        gate_err = getattr(self._mod, "GateError", ValueError)
        try:
            spec = self._mod.read_baseline(text, libraries=tuple(expected_targets))
        except gate_err as exc:
            raise Refusal(f"baseline invalid: {exc}") from None
        return {"count": spec.total, "targets": dict(spec.libraries)}

    def fetchcontent_prefixes(self, build_dir: Path):
        return self._mod.load_fetchcontent_dirs(build_dir)

    def collect_findings(self, lines, root: Path, deps_prefixes=()):
        return self._mod.extract_diagnostics("\n".join(lines), root, tuple(deps_prefixes))


def load_ratchet(root: Path):
    ratchet_path = root / "scripts" / "tidy-ratchet.py"
    if not ratchet_path.is_file():
        ratchet_path = SDK_ROOT / "scripts" / "tidy-ratchet.py"
    spec = importlib.util.spec_from_file_location("tidy_ratchet", ratchet_path)
    if spec is None or spec.loader is None:
        raise Refusal(f"cannot load tidy-ratchet from {ratchet_path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    if hasattr(mod, "input_manifest") and hasattr(mod, "parse_baseline"):
        return mod
    return _SdkRatchetAdapter(mod)


def compile_db_for(root: Path, spec):
    return root / "build" / "release" / "compile_commands.json"


def run(
    root: Path,
    tidy_log,
    tools=None,
    profile_text=None,
    status_fn=None,
    tidy_result=None,
    test_artifacts=None,
    cmake_lists=None,
    todo_root: Path | None = None,
    cmake_args: list[str] | tuple[str, ...] | None = None,
) -> int:
    build_dirs = None
    release_build_dir = None
    build_cmd_cmake_args: list[str] = []
    opaque_build_reason: str | None = None
    build_cmake_executable: str | None = None
    if tools is None:
        cfg = load_consumer_config(root)
        tools = cfg["tools"]
        build_dirs = cfg.get("build_dirs")
        release_build_dir = cfg.get("release_build_dir")
        build_cmd = cfg.get("build_command")
        build_cmd_cmake_args, opaque_build_reason = _extract_cmake_configure_args(
            build_cmd, root_res=root.resolve()
        )
        if build_cmd and not opaque_build_reason:
            build_cmake_executable, _ = _resolve_build_cmake_executable(str(build_cmd[0]), root.resolve())
        if test_artifacts is None:
            test_artifacts = cfg["test_artifacts"]
        if cmake_lists is None:
            cmake_lists = cfg["cmake_lists"]
    cli_cmake_args, _ = _extract_cmake_configure_args(cmake_args, root_res=root.resolve(), is_cli_args=True)
    eff_cmake_args = build_cmd_cmake_args + cli_cmake_args
    profile_path = SDK_ROOT / "docs" / "conformance-profile.md"
    text = profile_text if profile_text is not None else profile_path.read_text(encoding="utf-8")
    clauses, exceptions = parse_profile(text)
    status = status_fn if status_fn is not None else owner_status(root, {}, todo_root=todo_root)

    problems = []
    problems += reconcile_inventory(
        root,
        tools,
        cmake_lists=cmake_lists,
        build_dirs=build_dirs,
        release_build_dir=release_build_dir,
        cmake_args=eff_cmake_args,
        opaque_build_reason=opaque_build_reason,
        cmake_executable=build_cmake_executable,
    )
    problems += shipped_set_problems(root, tools, test_artifacts=test_artifacts, build_dirs=build_dirs, release_build_dir=release_build_dir)
    dup_problems, subject_count = repair_duplicate_problems(root)
    problems += dup_problems

    for name, spec in sorted(tools.items()):
        exe = root / spec["exe"]
        if exe.is_file():
            problems += pe_problems(exe)
            total = sum((root / rel).stat().st_size for rel in spec["shipped"] if (root / rel).is_file())
            if total > spec["budget"]:
                problems.append(
                    f"tool '{name}' ships {total} bytes, above its budget {spec['budget']}"
                )

    # Exceptions are validated before cells are decided. An
    # exception is a dated record naming its reason; a row that
    # cannot be one (impossible date, blank reason, unknown tool or
    # clause, a duplicate) refuses rather than waiving a clause
    # (review round 2).
    import datetime as _dt

    clause_ids = {c["id"] for c in clauses}
    exc_map = {}
    for exc in exceptions:
        key = (exc["tool"], exc["clause"])
        if exc["tool"] not in tools:
            raise Refusal(f"exception names unknown tool '{exc['tool']}'")
        if exc["clause"] not in clause_ids:
            raise Refusal(f"exception names unknown clause '{exc['clause']}'")
        if key in exc_map:
            raise Refusal(f"duplicate exception for {exc['tool']} {exc['clause']}")
        try:
            _dt.date.fromisoformat(exc["date"])
        except ValueError:
            raise Refusal(
                f"exception {exc['tool']} {exc['clause']}: '{exc['date']}' is not a calendar date"
            ) from None
        if not exc["reason"]:
            raise Refusal(
                f"exception {exc['tool']} {exc['clause']}: no reason recorded; "
                "an unnamed reason is a silent skip"
            )
        closing = status(exc["closing"])
        if closing in ("shipped", "moved"):
            problems.append(
                f"exception {exc['tool']} {exc['clause']}: closing section {exc['closing']} "
                f"is {closing}, so the exception is spent; remove it or re-date it"
            )
        exc_map[key] = exc

    ratchet = load_ratchet(root)
    baseline_targets = sorted({
        s["tidy_target"] for s in tools.values() if s.get("tidy_target") is not None
    })
    if baseline_targets:
        baseline = ratchet.parse_baseline(
            (root / "todo" / ".tidy-baseline").read_text(encoding="utf-8"),
            baseline_targets,
        )
    else:
        baseline = {"count": 0, "targets": {}}
    ctx = {
        "tidy_log": tidy_log,
        "tidy_result": tidy_result,
        "ratchet": ratchet,
        "baseline": baseline,
        "tools": tools,
        "compile_db": lambda spec: compile_db_for(root, spec),
    }

    names = sorted(tools)
    cells = {}
    details = []
    advisory_fails = []
    owner_state_cache = {}
    moved_destinations = {}
    if status_fn is None:
        probe_cache = {}
        probe = owner_status(root, probe_cache, todo_root=todo_root)
        for clause in clauses:
            owner_state_cache[clause["owner"]] = probe(clause["owner"])
            moved_destinations[clause["owner"]] = probe_cache.get(
                clause["owner"] + "|moved", ""
            )
        status = lambda ref: owner_state_cache[ref]  # noqa: E731
    for clause in clauses:
        owner_state = status(clause["owner"])
        owner_state_cache.setdefault(clause["owner"], owner_state)
        for name in names:
            spec = tools[name]
            if clause["kind"] == "repair" and spec["kind"] != "repair":
                cells[(clause["id"], name)] = "-"
                continue
            if (name, clause["id"]) in exc_map:
                cells[(clause["id"], name)] = "EXC"
                details.append(
                    f"{clause['id']} {name}: exception dated {exc_map[(name, clause['id'])]['date']}"
                    f" closing at {exc_map[(name, clause['id'])]['closing']}"
                )
                continue
            if owner_state in ("open", "moved"):
                cells[(clause["id"], name)] = "NYE"
                advisory = EVALUATORS.get(clause["id"])
                if advisory is not None:
                    try:
                        a_state, a_evidence = advisory(root, name, spec, ctx)
                        details.append(
                            f"{clause['id']} {name}: NYE (advisory {a_state}: {a_evidence})"
                        )
                        if a_state == "FAIL":
                            advisory_fails.append(f"{clause['id']} {name}")
                    except Refusal:
                        pass
                continue
            evaluator = EVALUATORS.get(clause["id"])
            if evaluator is None:
                raise Refusal(
                    f"clause {clause['id']} owner {clause['owner']} has shipped but no "
                    "evaluator is registered; extend scripts/conformance-check.py EVALUATORS"
                )
            state, evidence = evaluator(root, name, spec, ctx)
            cells[(clause["id"], name)] = state
            if state == "FAIL":
                problems.append(
                    f"{name} fails {clause['id']} (owner {clause['owner']}): {evidence}"
                )
            details.append(f"{clause['id']} {name}: {state} {evidence}")

    # Matrix.
    width = max(len(n) for n in names)
    header = "| Clause | Owner | " + " | ".join(names) + " |"
    print(header)
    print("| --- | --- | " + " | ".join("---" for _ in names) + " |")
    for clause in clauses:
        row = [cells.get((clause["id"], n), "NYE") for n in names]
        owner_label = clause["owner"]
        if owner_state_cache.get(clause["owner"]) == "moved":
            dest = moved_destinations.get(clause["owner"], "")
            owner_label = f"{owner_label} (moved {dest})" if dest else f"{owner_label} (moved)"
        print(f"| {clause['id']} | {owner_label} | " + " | ".join(row) + " |")
    for d in details:
        print(f"conformance detail: {d}")

    suite_total = 0
    for name in names:
        spec = tools[name]
        total = sum((root / rel).stat().st_size for rel in spec["shipped"] if (root / rel).is_file())
        suite_total += total
        print(f"conformance: size {name} {total} bytes, budget {spec['budget']}")
    print(f"conformance: suite total {suite_total} bytes over {len(names)} tool(s)")
    print(f"conformance: repair subjects declared {subject_count}, duplicates {len(dup_problems)}")
    print(
        "conformance: budget rationale: one portable folder per tool, no installer "
        "payload, no shared runtime download; sizes above are the dated evidence"
    )

    if problems:
        raise Refusal("; ".join(problems))
    fails = sum(1 for v in cells.values() if v == "FAIL")
    nyes = sum(1 for v in cells.values() if v == "NYE")
    summary = (
        f"conformance: {len(clauses)} clause(s) x {len(names)} tool(s), "
        f"{fails} failing, {nyes} not yet evaluable"
    )
    if advisory_fails:
        # Advisory failures never fail the gate while their owner is
        # open, but they must reach the developer: check-all.ps1
        # retains this summary line as the gate detail, so the
        # failing advisories are named here (repair2 completion).
        summary += (
            f", {len(advisory_fails)} advisory failing (owner open): "
            + ", ".join(advisory_fails)
        )
    print(summary)
    return 0


def make_pe(imports, delay_imports=()):
    """Minimal PE32+ image carrying the given import DLL names."""
    section_rva = 0x1000
    names = list(imports) + list(delay_imports)
    blob = bytearray()
    name_rvas = {}
    for n in names:
        name_rvas[n] = section_rva + len(blob)
        blob += n.encode() + b"\0"
    while len(blob) % 8:
        blob += b"\0"
    imp_off = len(blob)
    for n in imports:
        blob += struct.pack("<IIIII", 0, 0, 0, name_rvas[n], 0)
    if imports:
        blob += b"\0" * 20
    delay_off = len(blob)
    for n in delay_imports:
        blob += struct.pack("<IIIIIIII", 0, name_rvas[n], 0, 0, 0, 0, 0, 0)
    if delay_imports:
        blob += b"\0" * 32
    raw_size = (len(blob) + 0x1FF) & ~0x1FF
    blob += b"\0" * (raw_size - len(blob))

    headers = bytearray(0x200)
    headers[0:2] = b"MZ"
    pe_off = 0x80
    struct.pack_into("<I", headers, 0x3C, pe_off)
    headers[pe_off : pe_off + 4] = b"PE\0\0"
    struct.pack_into("<H", headers, pe_off + 6, 1)  # sections
    opt_size = 240
    struct.pack_into("<H", headers, pe_off + 20, opt_size)
    opt = pe_off + 24
    struct.pack_into("<H", headers, opt, 0x20B)
    dd = opt + 112
    struct.pack_into("<II", headers, dd + 8, section_rva + imp_off if imports else 0, 0)
    struct.pack_into("<II", headers, dd + 13 * 8, section_rva + delay_off if delay_imports else 0, 0)
    sec = opt + opt_size
    struct.pack_into("<IIII", headers, sec + 8, raw_size, section_rva, raw_size, 0x200)
    return bytes(headers) + bytes(blob)


def repro_check(root: Path) -> int:
    """Build the release set twice (forcing relinks) and compare
    hashes. Not part of the gate: it costs two builds. Run before a
    release, and by D07 T01 section 3's checkpoint."""
    import hashlib

    cfg = load_consumer_config(root)
    exe_rels = [spec["exe"] for spec in cfg["tools"].values()]
    exes = [root / rel for rel in exe_rels]
    if cfg["build_command"]:
        import os as _os

        build_cmd = list(cfg["build_command"])
        prog = build_cmd[0]
        p_prog = Path(prog)
        has_sep = ("/" in prog) or ("\\" in prog)
        exts = (
            [e.strip() for e in _os.environ.get("PATHEXT", ".COM;.EXE;.BAT;.CMD").split(";") if e.strip()]
            if sys.platform == "win32"
            else [""]
        )
        exts_upper = {e.upper() for e in exts}

        def _probe_exec(base: Path, *, allow_literal_fallback: bool) -> Path | None:
            has_pathext = (base.suffix.upper() in exts_upper) if sys.platform == "win32" else bool(base.suffix)
            candidates = [base] if has_pathext else [Path(str(base) + ext) for ext in exts]
            for cand in candidates:
                if cand.is_file():
                    return cand.resolve()
            if allow_literal_fallback and base.is_file():
                return base.resolve()
            return None

        if has_sep and not p_prog.is_absolute():
            try:
                resolved_prog = _cc.assert_inside_root(root, prog, "build_command[0]")
            except _cc.ConfigError as exc:
                raise Refusal(f"{exc}; existing builds left untouched") from None
            cand = _probe_exec(resolved_prog, allow_literal_fallback=True)
            if cand is not None:
                try:
                    cand.relative_to(root.resolve())
                except ValueError:
                    raise Refusal(
                        f"build_command[0]: {prog!r} resolves outside consumer root; existing builds left untouched"
                    ) from None
                build_cmd[0] = str(cand)
                exe_probe = cand
            else:
                exe_probe = None
        elif p_prog.is_absolute():
            cand = _probe_exec(p_prog, allow_literal_fallback=True)
            if cand is not None:
                build_cmd[0] = str(cand)
                exe_probe = cand
            else:
                exe_probe = None
        else:
            # Resolve bare command names strictly from PATH directories (never cwd/checkout)
            # and substitute the absolute path so Windows CreateProcess cannot resolve a
            # shadowing executable from the consumer root.
            exe_probe = None
            for raw_dir in _os.environ.get("PATH", "").split(_os.pathsep):
                d_str = raw_dir.strip().strip('"')
                if not d_str or d_str in (".", "./", ".\\"):
                    continue
                d_path = Path(d_str)
                if not d_path.is_dir():
                    continue
                cand = _probe_exec(d_path / prog, allow_literal_fallback=False)
                if cand is not None:
                    exe_probe = cand
                    build_cmd[0] = str(exe_probe)
                    break
        if not exe_probe:
            raise Refusal(
                f"repro check build_command executable not found: {build_cmd[0]!r}; existing builds left untouched"
            )
    else:
        default_script = root / "scripts" / "build.ps1"
        if not default_script.is_file():
            raise Refusal(
                f"repro check requires build_command in conformance.json or {default_script}; "
                "existing builds left untouched"
            )
        build_cmd = [
            "pwsh", "-NoProfile", "-File", str(default_script),
            "-All", "-Config", "Release",
        ]

    def build_and_hash():
        # A clean build, not a relink: validate all build trees AND every
        # executable to be unlinked BEFORE deleting anything so a refusal
        # leaves both tracked consumer assets and existing executables untouched.
        for rel_exe in exe_rels:
            try:
                _cc.assert_inside_root(root, rel_exe, f"repro exe '{rel_exe}'")
                _cc.assert_untracked_build_dir(root, rel_exe, f"repro exe '{rel_exe}'")
            except _cc.ConfigError as exc:
                raise Refusal(f"{exc}; existing builds left untouched") from None
        if cfg.get("build_dirs"):
            explicit_build_dirs = True
            tree_rels = list(cfg["build_dirs"])
            trees = []
            for rel in tree_rels:
                try:
                    trees.append(_cc.assert_inside_root(root, rel, f"repro build_dir '{rel}'"))
                    _cc.assert_untracked_build_dir(root, rel, f"repro build_dir '{rel}'")
                except _cc.ConfigError as exc:
                    raise Refusal(f"{exc}; existing builds left untouched") from None
        else:
            explicit_build_dirs = False
            tree_rels = ["build/release", "build/debug"]
            ext = root / "extensions"
            if ext.is_dir():
                for d in ext.iterdir():
                    if d.is_dir():
                        tree_rels.append(f"extensions/{d.name}/build")
            trees = []
            for rel in tree_rels:
                try:
                    trees.append(_cc.assert_inside_root(root, rel, f"repro {rel}"))
                    _cc.assert_untracked_build_dir(root, rel, f"repro {rel}")
                except _cc.ConfigError as exc:
                    raise Refusal(f"{exc}; existing builds left untouched") from None
        # Refuse before deleting anything if a cmake build_command explicitly targets a
        # build directory (-B / --build) inside consumer_root not covered by build_dirs.
        norm_cmp = (lambda s: s.lower()) if sys.platform == "win32" else (lambda s: s)
        root_res = root.resolve()
        tree_res_cmps = [norm_cmp(str(t.resolve())) for t in trees]
        cmd_build_args: list[str] = []
        if build_cmd and Path(build_cmd[0]).stem.lower() == "cmake":
            i_arg = 1
            while i_arg < len(build_cmd):
                tok = build_cmd[i_arg]
                if tok in ("-B", "--build") and i_arg + 1 < len(build_cmd):
                    cmd_build_args.append(build_cmd[i_arg + 1])
                    i_arg += 2
                    continue
                if tok.startswith("-B") and len(tok) > 2:
                    cmd_build_args.append(tok[2:])
                elif tok.startswith("--build="):
                    cmd_build_args.append(tok.split("=", 1)[1])
                i_arg += 1
        for raw_bdir in cmd_build_args:
            bpath = Path(raw_bdir)
            b_res = bpath.resolve() if bpath.is_absolute() else (root_res / bpath).resolve()
            try:
                b_rel = b_res.relative_to(root_res).as_posix()
            except ValueError:
                continue
            b_cmp = norm_cmp(str(b_res))
            covered = any(
                b_cmp == tc or b_cmp.startswith(tc + _os.sep)
                for tc in tree_res_cmps
            )
            if not covered:
                raise Refusal(
                    f"repro check: build_command targets build directory '{b_rel}' "
                    f"not covered by build_dirs ({', '.join(tree_rels)}); existing builds left untouched"
                )
        for exe in exes:
            exe.unlink(missing_ok=True)
        import stat as _stat
        import time

        def _clear_readonly(func, path, _exc):
            # FetchContent clones carry read-only git pack files;
            # Windows refuses to delete those until the flag clears
            # (the standard shutil pattern).
            try:
                Path(path).chmod(_stat.S_IWRITE)
                func(path)
            except OSError:
                pass

        def _remove_tree(tree):
            # onexc exists only on Python 3.12+; the tree's tools
            # run on any stdlib Python 3 (AGENTS.md), so select the
            # callback spelling the running interpreter supports.
            if sys.version_info >= (3, 12):
                shutil.rmtree(tree, onexc=_clear_readonly)
            else:
                shutil.rmtree(tree, onerror=lambda f, pth, ei: _clear_readonly(f, pth, ei[1]))

        for tree in trees:
            # Windows can also hold a just-built tree briefly
            # (compiler handles draining, AV scan): retry the
            # removal, but the refusal below still fires if
            # anything remains.
            for _attempt in range(20):
                _remove_tree(tree)
                if not tree.exists():
                    break
                time.sleep(0.5)
            if tree.exists():
                # A cleanup that silently failed would let both
                # builds reuse the same products and still report
                # clean-build reproducibility (review round 3).
                raise Refusal(
                    f"repro check could not remove build tree {tree}; "
                    "a reused product must not certify a clean build"
                )
        _interm_names = {"cmakecache.txt", "build.ninja"}
        _interm_exts = {".obj", ".o"}
        _skip_walk = {".git", "sdk", "reskit"}

        def _is_interm(name: str) -> bool:
            low = name.lower()
            return low in _interm_names or any(low.endswith(ext) for ext in _interm_exts)

        def _scan_outside_interms() -> dict[str, tuple[int, int]]:
            found_out: dict[str, tuple[int, int]] = {}
            for dirpath, dirnames, filenames in _os.walk(root_res):
                dp_cmp = norm_cmp(str(Path(dirpath).resolve()))
                if any(dp_cmp == tc or dp_cmp.startswith(tc + _os.sep) for tc in tree_res_cmps):
                    dirnames[:] = []
                    continue
                dirnames[:] = [d for d in dirnames if d.lower() not in _skip_walk]
                for fn in filenames:
                    if _is_interm(fn):
                        fp = Path(dirpath) / fn
                        try:
                            st = fp.stat()
                        except OSError:
                            continue
                        rel_p = fp.relative_to(root_res).as_posix()
                        found_out[rel_p] = (st.st_mtime_ns, st.st_size)
            return found_out

        before_interms = _scan_outside_interms()
        proc = subprocess.run(
            build_cmd,
            cwd=root, capture_output=True, text=True, errors="replace",
        )
        if proc.returncode != 0:
            raise Refusal(f"release build failed during repro check:\n{proc.stdout[-800:]}{proc.stderr[-400:]}")
        # Verify the cleaned build_dirs were actually populated by the Release build and
        # no uncleaned build intermediates were created or reused outside build_dirs.
        after_interms = _scan_outside_interms()
        changed_outside = sorted(p for p, sig in after_interms.items() if before_interms.get(p) != sig)
        if changed_outside:
            raise Refusal(
                f"repro check: Release build wrote build intermediates outside build_dirs ({', '.join(changed_outside[:3])}); "
                "update build_dirs in conformance.json so --repro-check cleans the active build tree"
            )
        populated = [
            rel for rel, t in zip(tree_rels, trees)
            if t.is_dir() and any(p.is_file() for p in t.rglob("*"))
        ]
        if not populated:
            raise Refusal(
                f"repro check: Release build did not populate any cleaned build_dirs ({', '.join(tree_rels)}); "
                "update build_dirs in conformance.json so --repro-check cleans the active build tree"
            )
        exe_cmps = {norm_cmp(str(e.resolve())) for e in exes}
        has_tree_interm = any(
            t.is_dir()
            and any(
                p.is_file() and norm_cmp(str(p.resolve())) not in exe_cmps
                for p in t.rglob("*")
            )
            for t in trees
        )
        if after_interms and not has_tree_interm:
            sample = ", ".join(sorted(after_interms)[:3])
            raise Refusal(
                f"repro check: cleaned build_dirs ({', '.join(tree_rels)}) contain no build intermediates while "
                f"uncleaned intermediates exist outside them ({sample}); update build_dirs in conformance.json"
            )
        return {
            exe.relative_to(root).as_posix(): hashlib.sha256(exe.read_bytes()).hexdigest() for exe in exes
        }

    first = build_and_hash()
    second = build_and_hash()
    for name in sorted(first):
        print(f"conformance: repro {name} build1 {first[name]} build2 {second[name]}")
    if first != second:
        diff = [n for n in first if first[n] != second[n]]
        raise Refusal(f"release build is not reproducible: {', '.join(diff)} differ across two clean builds")
    print("conformance: repro identical across two clean builds")
    return 0


def self_test() -> int:
    failures = []
    cases = 0
    scratch = []

    def mkdtemp():
        d = Path(tempfile.mkdtemp())
        scratch.append(d)
        return d

    def case(name, fn):
        nonlocal cases
        cases += 1
        try:
            fn()
        except Exception as exc:  # noqa: BLE001
            failures.append(f"{name}: {exc}")

    def refuses(fn, needle):
        try:
            fn()
        except Refusal as exc:
            assert needle in str(exc), f"refusal did not name {needle!r}: {exc}"
            return
        raise AssertionError(f"expected refusal naming {needle!r}")

    def pe_cases():
        ok = make_pe(["KERNEL32.dll", "api-ms-win-crt-heap-l1-1-0.dll"], ["USER32.dll"])
        tmp = mkdtemp()
        p = tmp / "tool.exe"
        p.write_bytes(ok)
        assert pe_problems(p) == [], pe_problems(p)
        p.write_bytes(make_pe(["libstdc++-6.dll"]))
        got = pe_problems(p)
        assert got and "libstdc++-6.dll" in got[0], got
        p.write_bytes(make_pe([], ["EVIL.dll"]))
        got = pe_problems(p)
        assert got and "EVIL.dll" in got[0], got
        p.write_bytes(b"not a pe")
        got = pe_problems(p)
        assert got and "malformed" in got[0], got

    case("PE policy: system pass, runtime and delay-load refused, malformed refused", pe_cases)

    PROFILE = """# P

| ID | Kind | Method | Clause | Evidence | Owner |
| --- | --- | --- | --- | --- | --- |
| C23 | universal | absent | layout | layout check | D07 T01 \u00a73 |
| C24 | universal | run | builds clean | gate evidence | D00 T01 \u00a73 |
| C99 | universal | run | future | future | D01 T01 \u00a71 |
| C98 | repair | run | repair only | repair | D02 T01 \u00a71 |

## Exceptions

| Tool | Clause | Date | Reason | Closing |
| --- | --- | --- | --- | --- |
"""

    def refresh_result(tmp, result):
        import hashlib as _h
        import json as _j

        rec = _j.loads(result.read_text())
        rec["inputs_sha256"] = load_ratchet(tmp).input_manifest(tmp)
        rec["build_inputs_sha256"] = rec["inputs_sha256"]
        rec.setdefault("build_config", "Release")
        rec.setdefault("build_targets", ["ToolA"])
        result.write_text(_j.dumps(rec))


    def _configure_self_test_cmake(src_root: Path) -> None:
        sdk_candidates = [Path(__file__).resolve().parents[1], Path(__file__).resolve().parents[2]]
        cmake_exe = next((c / "reskit" / "cmake" / "bin" / "cmake.exe" for c in sdk_candidates if (c / "reskit" / "cmake" / "bin" / "cmake.exe").is_file()), None)
        ninja_exe = next((c / "reskit" / "ninja" / "ninja.exe" for c in sdk_candidates if (c / "reskit" / "ninja" / "ninja.exe").is_file()), None)
        cxx_exe = next((c / "reskit" / "llvm-mingw" / "bin" / "clang++.exe" for c in sdk_candidates if (c / "reskit" / "llvm-mingw" / "bin" / "clang++.exe").is_file()), None)
        cmake_bin = str(cmake_exe) if cmake_exe else (shutil.which("cmake") or "cmake")
        ninja_bin = ninja_exe.as_posix() if ninja_exe else (Path(shutil.which("ninja")).as_posix() if shutil.which("ninja") else "ninja")
        cxx_bin = cxx_exe.as_posix() if cxx_exe else (Path(shutil.which("clang++") or shutil.which("g++") or "clang++").as_posix())
        cmd = [
            cmake_bin, "-S", str(src_root), "-B", str(src_root / "build" / "release"),
            "-G", "Ninja",
            f"-DCMAKE_MAKE_PROGRAM={ninja_bin}",
            f"-DCMAKE_CXX_COMPILER={cxx_bin}",
            "-DCMAKE_CXX_COMPILER_WORKS=1",
            "-DCMAKE_BUILD_TYPE=Release",
        ]
        creationflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
        proc = subprocess.run(cmd, cwd=src_root, capture_output=True, text=True, creationflags=creationflags)
        if proc.returncode != 0:
            raise AssertionError(f"self-test cmake configure failed:\n{proc.stdout}\n{proc.stderr}")

    def fixture(profile=PROFILE, status_map=None):
        tmp = mkdtemp()
        (tmp / "docs").mkdir()
        (tmp / "todo").mkdir()
        (tmp / "scripts").mkdir()
        shutil.copy(Path(__file__).parent / "tidy-ratchet.py", tmp / "scripts" / "tidy-ratchet.py")
        (tmp / "todo" / ".tidy-baseline").write_text("count: 0\ntarget root: 0\n")
        (tmp / "src").mkdir()
        (tmp / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.25)\nproject(ToolA LANGUAGES CXX)\nadd_subdirectory(src)\n"
        )
        (tmp / "src" / "CMakeLists.txt").write_text("add_executable(ToolA WIN32 main.cpp)\n")
        (tmp / "src" / "main.cpp").write_text("int main(){}\n")
        (tmp / "Bin" / "Release").mkdir(parents=True)
        (tmp / "Bin" / "Release" / "ToolA.exe").write_bytes(make_pe(["KERNEL32.dll"]))
        (tmp / "build" / "release").mkdir(parents=True)
        _configure_self_test_cmake(tmp)
        (tmp / "build" / "release" / "compile_commands.json").write_text("[]")
        log = tmp / "tidy.log"
        log.write_text("")
        import hashlib as _h
        import json as _j

        result = tmp / "tidy-result.json"
        result.write_text(_j.dumps({
            "count": 0, "targets": {"root": 0},
            "baseline_count": 0, "baseline_targets": {"root": 0}, "tus": 1,
            "log_sha256": _h.sha256(log.read_bytes()).hexdigest(),
            "baseline_sha256": _h.sha256((tmp / "todo" / ".tidy-baseline").read_bytes()).hexdigest(),
            "artifacts": {"Bin/Release/ToolA.exe": _h.sha256((tmp / "Bin/Release/ToolA.exe").read_bytes()).hexdigest()},
            "inputs_sha256": load_ratchet(tmp).input_manifest(tmp),
            "build_inputs_sha256": load_ratchet(tmp).input_manifest(tmp),
            "build_config": "Release", "build_targets": ["ToolA"],
            "compile_dbs": {"build/release/compile_commands.json": _h.sha256((tmp / "build/release/compile_commands.json").read_bytes()).hexdigest()},
        }))
        tools = {
            "ToolA": {
                "target": "ToolA", "source_dir": "src",
                "exe": "Bin/Release/ToolA.exe", "kind": "universal",
                "budget": 10 * 1024 * 1024, "tidy_target": "root",
                "shipped": ["Bin/Release/ToolA.exe"],
            }
        }
        statuses = {"D00 T01 \u00a73": "shipped", "D01 T01 \u00a71": "open", "D02 T01 \u00a71": "open"}
        if status_map:
            statuses.update(status_map)

        def status(ref):
            if ref == SELF_SECTION:
                return "shipped"
            if ref in statuses:
                return statuses[ref]
            raise Refusal(f"owner {ref} does not resolve")

        return tmp, tools, log, status, result

    def matrix_ok():
        tmp, tools, log, status, result = fixture()
        assert run(tmp, log, tools, PROFILE, status, result) == 0

    case("matrix passes with shipped C23/C24 and open C99", matrix_ok)

    def c24_recount_excludes_shared_deps():
        # A finding in a dependency header under the shared FetchContent
        # base must recount to the recorded count, not against it: the
        # ratchet excluded it when measuring, so the cross-check must too.
        tmp, tools, log, status, result = fixture()
        import hashlib as _h
        import json as _j
        deps = tmp / "build" / "deps" / "release"
        cache_p = tmp / "build" / "release" / "CMakeCache.txt"
        cache_p.write_text(
            cache_p.read_text(encoding="utf-8")
            + "FETCHCONTENT_BASE_DIR:PATH=" + str(deps).replace("\\", "/") + "\n",
            encoding="utf-8",
        )
        log.write_text(
            str(deps / "catch2-src" / "catch.hpp").replace("\\", "/")
            + ":1:2: warning: x [bugprone-foo]\n"
        )
        record = _j.loads(result.read_text())
        record["log_sha256"] = _h.sha256(log.read_bytes()).hexdigest()
        result.write_text(_j.dumps(record))
        assert run(tmp, log, tools, PROFILE, status, result) == 0

    case("C24 recount excludes findings under the shared FetchContent base", c24_recount_excludes_shared_deps)

    def shipped_without_evaluator():
        tmp, tools, log, status, result = fixture(status_map={"D01 T01 \u00a71": "shipped"})
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "no evaluator is registered")

    case("shipped owner without evaluator is a checker error", shipped_without_evaluator)

    def layout_violation():
        tmp, tools, log, status, result = fixture()
        tools["ToolA"]["source_dir"] = "extensions/ToolA"
        d = tmp / "extensions" / "ToolA"
        d.mkdir(parents=True)
        planted = d / "Settings.cpp"
        planted.write_text("// private settings\n")
        refresh_result(tmp, result)
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "shared-layer name")

    case("layout violation fails by name", layout_violation)

    def stray_file():
        tmp, tools, log, status, result = fixture()
        (tmp / "Bin" / "Release" / "a.exe").write_bytes(b"x")
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "undeclared file in the shipped set: Bin/Release/a.exe")

    case("stray shipped file fails by name", stray_file)

    def unregistered_target():
        tmp, tools, log, status, result = fixture()
        (tmp / "src" / "CMakeLists.txt").write_text(
            "add_executable(ToolA WIN32 main.cpp)\nadd_executable(Sneak WIN32 main.cpp)\n"
        )
        refresh_result(tmp, result)
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "'Sneak'")

    case("unregistered executable target fails by name", unregistered_target)

    def over_budget():
        tmp, tools, log, status, result = fixture()
        tools["ToolA"]["budget"] = 10
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "above its budget")

    case("over-budget tool fails by name", over_budget)

    def dup_repair():
        tmp, tools, log, status, result = fixture()
        import os as _os
        import time as _time

        past = _time.time() - 3600
        for tool in ("ToolA", "ToolB"):
            d = tmp / "extensions" / tool
            d.mkdir(parents=True)
            f = d / "r.cpp"
            f.write_text('RepairItem{ "hosts-file" };\n')
        refresh_result(tmp, result)
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "repair subject 'hosts-file'")

    case("duplicate repair subject fails by name", dup_repair)

    def exceptions():
        prof = PROFILE + "| ToolA | C99 | 2026-11-09 | not yet | D01 T01 \u00a71 |\n"
        tmp, tools, log, status, result = fixture(profile=prof)
        assert run(tmp, log, tools, prof, status, result) == 0
        tmp, tools, log, status, result = fixture(
            profile=prof, status_map={"D01 T01 \u00a71": "shipped"}
        )
        refuses(lambda: run(tmp, log, tools, prof, status, result), "exception is spent")

    case("exception holds while closing open, fails once shipped", exceptions)

    def missing_evidence():
        tmp, tools, log, status, result = fixture()
        refuses(lambda: run(tmp, tmp / "no.log", tools, PROFILE, status, result), "no tidy log beside its result record")

    case("C24 without current evidence is a checker error", missing_evidence)

    def unrelated_log_refused():
        tmp, tools, log, status, result = fixture()
        refuses(
            lambda: run(tmp, tmp / "todo" / ".tidy-baseline", tools, PROFILE, status, result),
            "does not match the result record",
        )

    case("unrelated or stale log cannot certify C24", unrelated_log_refused)

    def moved_exception_fails():
        prof = PROFILE + "| ToolA | C23 | 2026-11-09 | x | D01 T01 \u00a71 |\n"
        tmp, tools, log, status, result = fixture(
            profile=prof, status_map={"D01 T01 \u00a71": "moved"}
        )
        refuses(lambda: run(tmp, log, tools, prof, status, result), "exception is spent")

    case("moved closing section spends its exception", moved_exception_fails)

    def bad_magic():
        data = bytearray(make_pe(["KERNEL32.dll"]))
        pe_off = struct.unpack_from("<I", bytes(data), 0x3C)[0]
        struct.pack_into("<H", data, pe_off + 24, 0xFFFF)
        try:
            pe_imports(bytes(data))
            raise AssertionError("bad magic passed")
        except Refusal as exc:
            assert "magic" in str(exc), exc
        try:
            pe_imports(b"MZ" + b"\0" * 510)
            raise AssertionError("zero headers passed")
        except Refusal:
            pass

    case("unknown PE magic and empty headers refuse", bad_magic)

    def invalid_exceptions_refuse():
        for row, needle in (
            ("| ToolA | C24 | 2026-99-99 | because | D01 T01 \u00a71 |\n", "not a calendar date"),
            ("| ToolA | C24 | 2026-11-09 |   | D01 T01 \u00a71 |\n", "no reason recorded"),
            ("| Nope | C24 | 2026-11-09 | because | D01 T01 \u00a71 |\n", "unknown tool"),
            ("| ToolA | C77 | 2026-11-09 | because | D01 T01 \u00a71 |\n", "unknown clause"),
        ):
            prof = PROFILE + row
            tmp, tools, log, status, result = fixture(profile=prof)
            refuses(lambda: run(tmp, log, tools, prof, status, result), needle)
        prof = PROFILE + "| ToolA | C99 | 2026-11-09 | a | D01 T01 \u00a71 |\n| ToolA | C99 | 2026-11-09 | b | D01 T01 \u00a71 |\n"
        tmp, tools, log, status, result = fixture(profile=prof)
        refuses(lambda: run(tmp, log, tools, prof, status, result), "duplicate exception")

    case("invalid exception rows refuse instead of waiving", invalid_exceptions_refuse)

    def indented_clause_still_evaluates():
        prof = PROFILE.replace("| C24 |", "  | C24 |")
        tmp, tools, log, status, result = fixture(profile=prof)
        refuses(
            lambda: run(tmp, tmp / "none.log", tools, prof, status, result),
            "no tidy log beside its result record",
        )

    case("indented clause row cannot opt out of evaluation", indented_clause_still_evaluates)

    def section_beyond_eof():
        data = bytearray(make_pe(["KERNEL32.dll"]))
        pe_off = struct.unpack_from("<I", bytes(data), 0x3C)[0]
        opt_size = struct.unpack_from("<H", bytes(data), pe_off + 20)[0]
        sec = pe_off + 24 + opt_size
        struct.pack_into("<I", data, sec + 20, len(data) + 0x1000)
        try:
            pe_imports(bytes(data))
            raise AssertionError("section beyond EOF passed")
        except Refusal as exc:
            assert "beyond EOF" in str(exc), exc

    case("section raw data beyond EOF refuses", section_beyond_eof)

    def stale_candidate_refused():
        import os as _os
        import time as _time

        tmp, tools, log, status, result = fixture()
        (tmp / "src" / "main.cpp").write_text("int main(){ return 1; }\n")
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "differ from the measured manifest")
        tmp, tools, log, status, result = fixture()
        (tmp / "Bin/Release/ToolA.exe").write_bytes(make_pe(["USER32.dll"]))
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "differs from the artifact")

    case("changed source or artifact voids C24 evidence", stale_candidate_refused)

    def zero_raw_section():
        data = bytearray(make_pe(["KERNEL32.dll"]))
        pe_off = struct.unpack_from("<I", bytes(data), 0x3C)[0]
        opt_size = struct.unpack_from("<H", bytes(data), pe_off + 20)[0]
        sec = pe_off + 24 + opt_size
        struct.pack_into("<I", data, sec + 16, 0)
        tmp = mkdtemp()
        p = tmp / "tool.exe"
        p.write_bytes(bytes(data))
        got = pe_problems(p)
        assert got and "malformed" in got[0], got

    case("imports outside raw section data refuse", zero_raw_section)

    def shared_source_voids_evidence():
        import os as _os
        import time as _time

        tmp, tools, log, status, result = fixture()
        shared = tmp / "sdk" / "shared" / "lib"   # where the shared library sits since it moved to the pinned SDK
        shared.mkdir(parents=True)
        f = shared / "ui.cpp"
        f.write_text("int x;\n")
        refuses(lambda: run(tmp, log, tools, PROFILE, status, result), "differ from the measured manifest")

    case("shared source change voids C24 evidence", shared_source_voids_evidence)

    def missing_trailing_pipe_still_evaluates():
        prof = PROFILE.replace("| D00 T01 \u00a73 |", "| D00 T01 \u00a73")
        clauses, _ = parse_profile(prof)
        assert any(c["id"] == "C24" for c in clauses), clauses
        bad = PROFILE.replace("| C24 | universal |", "| C24 | someday |")
        try:
            parse_profile(bad)
            raise AssertionError("unparsed clause row passed")
        except Refusal as exc:
            assert "unparsed clause row" in str(exc), exc

    case("clause grammar matches the profile validator, no silent drops", missing_trailing_pipe_still_evaluates)

    def api_set_impersonators_refuse():
        tmp = mkdtemp()
        p = tmp / "tool.exe"
        for bad in ("api-ms-win-attacker.dll", "ext-ms-win-private.dll", "api-ms-win-evil/thirdparty.dll"):
            p.write_bytes(make_pe([bad]))
            got = pe_problems(p)
            assert got, f"{bad} was trusted"
        p.write_bytes(make_pe(["api-ms-win-core-file-l1-1-0.dll", "ext-ms-win-ntuser-window-l1-1-0.dll"]))
        got = pe_problems(p)
        assert got and "api-ms-win-core-file-l1-1-0.dll" in got[0], got
        p.write_bytes(make_pe(["api-ms-win-crt-runtime-l1-1-0.dll"]))
        assert pe_problems(p) == [], pe_problems(p)
        for bad in ("api-ms-win-resolute-private-l1-1-0.dll", "ext-ms-win-private-l99-99-99.dll"):
            p.write_bytes(make_pe([bad]))
            got = pe_problems(p)
            assert got and bad in got[0], (bad, got)

    case("API-set impersonators refused, real contracts pass", api_set_impersonators_refuse)

    PROFILE_C22 = PROFILE.replace(
        "## Exceptions",
        "| C22 | universal | run | generated values | source search | D01 T01 \u00a71 |\n\n## Exceptions",
    )

    def _capture(fn):
        import contextlib
        import io

        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            rc = fn()
        return rc, buf.getvalue()

    def advisory_open_owner_reports_but_stays_nye():
        tmp, tools, log, status, result = fixture(profile=PROFILE_C22)
        rc, out = _capture(lambda: run(tmp, log, tools, PROFILE_C22, status, result))
        assert rc == 0, out
        assert "C22 ToolA: NYE (advisory PASS" in out, out
        assert "| C22 |" in out and "| NYE |" in out, out
        (tmp / "src" / "main.cpp").write_text("/* Copyright (c) 2026 X */\nint main(){}\n")
        refresh_result(tmp, result)
        rc, out = _capture(lambda: run(tmp, log, tools, PROFILE_C22, status, result))
        assert rc == 0, f"advisory FAIL failed the gate: {out}"
        assert "C22 ToolA: NYE (advisory FAIL" in out, out
        assert "1 advisory failing (owner open): C22 ToolA" in out, out

    case("open-owner advisory reports PASS/FAIL while the cell stays NYE", advisory_open_owner_reports_but_stays_nye)

    PROFILE_C34 = PROFILE.replace(
        "## Exceptions",
        "| C34 | universal | run | hardening image flags | hardening-check.py | D07 T01 \u00a73 |\n\n## Exceptions",
    )

    def c34_hardening_linked_positive_and_negative():
        clangxx = SDK_ROOT / "reskit" / "llvm-mingw" / "bin" / "clang++.exe"
        assert clangxx.is_file(), f"pinned clang++ missing: {clangxx}"
        tmp, tools, log, status, result = fixture(profile=PROFILE_C34)
        src = tmp / "probe.cpp"
        src.write_text(
            "#include <cstdio>\nint h(int x){return x+1;}\n"
            "int main(){int(*f)(int)=h;std::printf(\"%d\\n\",f(1));return 0;}\n",
            encoding="utf-8",
        )
        exe_out = tmp / tools["ToolA"]["exe"]
        cflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0
        r_ok = subprocess.run(
            [
                str(clangxx), "-std=c++23", "-O2", "-static",
                "-fstack-protector-strong", "-ftrivial-auto-var-init=zero",
                "-mguard=cf", "-Wl,-Xlink=-cetcompat", str(src), "-o", str(exe_out),
            ],
            capture_output=True, text=True, creationflags=cflags,
        )
        assert r_ok.returncode == 0, r_ok.stdout + r_ok.stderr
        def _sync_exe_and_refresh():
            import hashlib as _hl
            refresh_result(tmp, result)
            rec = json.loads(result.read_text(encoding="utf-8"))
            rec["artifacts"][tools["ToolA"]["exe"]] = _hl.sha256(exe_out.read_bytes()).hexdigest()
            result.write_text(json.dumps(rec), encoding="utf-8")

        _sync_exe_and_refresh()
        rc, out = _capture(lambda: run(tmp, log, tools, PROFILE_C34, status, result))
        assert rc == 0, out
        assert "C34 ToolA: PASS" in out, out

        r_bad = subprocess.run(
            [str(clangxx), "-std=c++23", "-O2", "-static", "-Wl,-Xlink=-cetcompat", str(src), "-o", str(exe_out)],
            capture_output=True, text=True, creationflags=cflags,
        )
        assert r_bad.returncode == 0, r_bad.stdout + r_bad.stderr
        _sync_exe_and_refresh()
        try:
            _capture(lambda: run(tmp, log, tools, PROFILE_C34, status, result))
            raise AssertionError("C34 without CFG passed unexpectedly")
        except Refusal as exc:
            assert "C34" in str(exc) and "GUARD_CF" in str(exc), str(exc)

    case("C34 hardening clause passes linked hardened exe and fails without CFG", c34_hardening_linked_positive_and_negative)

    def moved_destination_parsed():
        tmp = mkdtemp()
        (tmp / "scripts").mkdir()
        (tmp / "scripts" / "todo-graph.py").write_text(
            "import sys\n"
            "print('moved      2026-11-09 to ELSEWHERE.md -- note')\n"
            "sys.exit(5)\n"
        )
        cache = {}
        status = owner_status(tmp, cache, todo_root=tmp)
        assert status("D01 T01 \u00a71") == "moved"
        assert "ELSEWHERE.md" in cache["D01 T01 \u00a71|moved"], cache

    case("moved owner destination parsed from resolver output", moved_destination_parsed)

    def moved_destination_rendered_in_matrix():
        # Through the real resolver path: a stub todo-graph in the
        # fixture root answers resolve with the graph's exit codes,
        # and run() with no status override must render the moved
        # destination in the matrix owner column.
        tmp, tools, log, status, result = fixture(profile=PROFILE_C22)
        (tmp / "scripts" / "todo-graph.py").write_text(
            "import sys\n"
            "ref = sys.argv[-1]\n"
            "if ref.startswith('D01'):\n"
            "    print('moved      2026-11-09 to ELSEWHERE.md -- note'); sys.exit(5)\n"
            "if ref.startswith('D00'):\n"
            "    sys.exit(3)\n"
            "sys.exit(0)\n"
        )
        rc, out = _capture(lambda: run(tmp, log, tools, PROFILE_C22, None, result, todo_root=tmp))
        assert rc == 0, out
        row = next(ln for ln in out.splitlines() if ln.startswith("| C22 |"))
        assert "ELSEWHERE.md" in row, row
        assert "| NYE |" in row, row

    case("moved owner destination reaches the rendered matrix", moved_destination_rendered_in_matrix)

    def owner_resolution_uses_running_interpreter():
        seen = {}
        real_run = _cc.subprocess.run

        class _Proc:
            returncode = 0
            stdout = ""
            stderr = ""

        def fake_run(argv, **kw):
            seen["argv"] = argv
            return _Proc()

        tmp = mkdtemp()
        (tmp / "scripts").mkdir()
        (tmp / "scripts" / "todo-graph.py").write_text("import sys; sys.exit(0)\n")
        _cc.subprocess.run = fake_run
        try:
            status = owner_status(tmp, {}, todo_root=tmp)
            assert status("D01 T01 \u00a71") == "open"
        finally:
            _cc.subprocess.run = real_run
        assert seen["argv"][0] == sys.executable, seen

    case("owner resolution invokes sys.executable, not literal python", owner_resolution_uses_running_interpreter)

    def c01_framework_shell_evaluator():
        tmp = mkdtemp()
        tool_src = tmp / "extensions" / "SampleTool" / "src"
        tool_src.mkdir(parents=True)
        (tool_src / "main.cpp").write_text(
            '// ShowDonate was removed in D01 T03 s7; /* WritePrivateProfileStringW */\n'
            'const char* kMsg = "ShowDonate was removed";\n'
            'int main() { return 0; }\n',
            encoding="utf-8",
        )
        spec = {"source_dir": "extensions/SampleTool"}
        verdict, detail = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert verdict == "PASS", (verdict, detail)
        # Prohibited call after a quoted URL containing '//' must still be caught.
        (tool_src / "url_call.cpp").write_text(
            'const char* u = "https://rizonesoft.com/"; ShowDonate();\n',
            encoding="utf-8",
        )
        v_url, d_url = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_url == "FAIL" and "private Donate surface" in d_url and "url_call.cpp:1" in d_url, (v_url, d_url)
        (tool_src / "url_call.cpp").unlink()
        # C++ literal class regressions: digit separators (decimal/hex), wide/UTF char
        # literals (L'A', u'A', U'A', u8'A', '\''), and prefixed raw strings must never
        # hide a following prohibited call or trigger false positives inside literals.
        (tool_src / "literals_clean.cpp").write_text(
            '#include <system_error>\n'
            'const wchar_t* r = LR"(ShowDonate(); WritePrivateProfileStringW();)";\n'
            'const char8_t* u8s = u8"https://rizonesoft.com/ ShowSplash()";\n'
            "auto n = 1'000 + 0xFF'FF; wchar_t w = L'A'; char q = '\\'';\n"
            "#define LOG_START WriteLog(1)\n"
            "extern void WriteLog(int level);\n"
            "auto OpenLogFile() -> std::error_code;\n"
            "#define DECL_END ;\n"
            "extern void OpenLogFile(int) DECL_END\n"
            "template<class T> void WriteLog(T value) requires requires { value.message(); };\n"
            "template<class T> void WriteLog(T value, int) requires requires(T v) { v.message(); };\n"
            "void Caller() { WriteLog(1); }\n",
            encoding="utf-8",
        )
        v_clean, d_clean = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_clean == "PASS", (v_clean, d_clean)
        (tool_src / "literals_clean.cpp").unlink()

        # Private logger class AND free-function definitions (noexcept, requires-clause, and
        # header-supplied body macro with consumer compile_commands.json defines) all fail at
        # their exact physical line via Clang's C++23 AST.
        for fname, code, want_line in (
            ("priv_logger.cpp", "\n// line 2\nclass Logger { void flush(); };\n", 3),
            ("priv_log.cpp", "\n// line 2\nvoid WriteLog(int level) noexcept(true) {}\n", 3),
            ("priv_log_req.cpp", "template<class T> void WriteLog(T value) requires (sizeof(T) > 0) {}\n", 1),
            ("priv_log_try.cpp", "void OpenLogFile() try {} catch (...) {}\n", 1),
        ):
            p = tool_src / fname
            p.write_text(code, encoding="utf-8")
            v_plog, d_plog = eval_framework_shell(tmp, "SampleTool", spec, {})
            assert v_plog == "FAIL" and "private logger definition" in d_plog and f"{fname}:{want_line}" in d_plog, (
                fname,
                v_plog,
                d_plog,
            )
            p.unlink()

        # Header-supplied logger body macro AND inline header logger definition gated by
        # compile_commands.json `@response-file` with relative `-I"generated config"` (embedded quotes)
        # AND `-include features.h` resolved from the build directory.
        bdir = tmp / "build" / "release"
        gen_inc = bdir / "generated config"
        gen_inc.mkdir(parents=True)
        (gen_inc / "features.h").write_text("#define CONSUMER_FEATURE_LOG 1\n", encoding="utf-8")
        (bdir / "flags.rsp").write_text(
            '-I"generated config"\n-include features.h\n-DUSE_SHARED_LOGGER=1\n',
            encoding="utf-8",
        )
        (tool_src / "log_macros.h").write_text(
            "#ifdef CONSUMER_FEATURE_LOG\n#define LOG_BODY { int done = 1; }\n#endif\n",
            encoding="utf-8",
        )
        hdr_cpp = tool_src / "priv_log_hdr.cpp"
        main_cpp = tool_src / "main.cpp"
        c_log = tool_src / "c_logger.c"
        (bdir / "compile_commands.json").write_text(
            json.dumps([
                {
                    "directory": str(bdir),
                    "file": str(main_cpp),
                    "arguments": ["clang++", "-c", str(main_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(hdr_cpp),
                    "arguments": ["clang++", "@flags.rsp", f"-I{tool_src}", "-c", str(hdr_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(c_log),
                    "arguments": ["clang", "-c", str(c_log)],
                },
            ]),
            encoding="utf-8",
        )
        for inc_line in ('#include "log_macros.h"', '#include <log_macros.h>'):
            hdr_cpp.write_text(
                f"\n{inc_line}\nvoid WriteLog() LOG_BODY;\nint log_level;\n",
                encoding="utf-8",
            )
            v_hdr, d_hdr = eval_framework_shell(tmp, "SampleTool", spec, {})
            assert v_hdr == "FAIL" and "private logger definition" in d_hdr and "priv_log_hdr.cpp:3" in d_hdr, (
                inc_line,
                v_hdr,
                d_hdr,
            )
            hdr_cpp.unlink()

        # Inline header definition gated by TU compile_commands.json `@flags.rsp` must report header file & line.
        (tool_src / "inline_log.h").write_text(
            "#ifdef CONSUMER_FEATURE_LOG\ninline void WriteLog(int x) { (void)x; }\n#endif\n",
            encoding="utf-8",
        )
        hdr_cpp.write_text('#include "inline_log.h"\nint use() { return 0; }\n', encoding="utf-8")
        v_inl, d_inl = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_inl == "FAIL" and "private logger definition" in d_inl and "inline_log.h:2" in d_inl, (v_inl, d_inl)
        hdr_cpp.unlink()
        (tool_src / "inline_log.h").unlink()

        # Disabled `#ifndef USE_SHARED_LOGGER` fallback in a header included by a TU defining
        # USE_SHARED_LOGGER must PASS (never scanned standalone without TU flags).
        (tool_src / "fallback_log.h").write_text(
            "#ifndef USE_SHARED_LOGGER\ninline void WriteLog(int x) { (void)x; }\n#endif\n",
            encoding="utf-8",
        )
        hdr_cpp.write_text('#include "fallback_log.h"\nint ok() { return 0; }\n', encoding="utf-8")
        v_fb, d_fb = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_fb == "PASS", (v_fb, d_fb)
        hdr_cpp.unlink()
        (tool_src / "fallback_log.h").unlink()

        # Private logger definition inside a `.inc` fragment included by a `.cpp` with no logger name must FAIL.
        (tool_src / "priv_frag.inc").write_text("inline void WriteLog(int x) { (void)x; }\n", encoding="utf-8")
        hdr_cpp.write_text('#include "priv_frag.inc"\nint run_frag() { return 0; }\n', encoding="utf-8")
        v_frag, d_frag = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_frag == "FAIL" and "private logger definition" in d_frag and "priv_frag.inc:1" in d_frag, (
            v_frag,
            d_frag,
        )
        hdr_cpp.unlink()
        (tool_src / "priv_frag.inc").unlink()

        # C translation unit (.c) must be parsed as C (not C++), catching `#ifndef __cplusplus` loggers.
        (tool_src / "c_logger.c").write_text(
            "#ifndef __cplusplus\nvoid WriteLog(int x) { (void)x; }\n#endif\n",
            encoding="utf-8",
        )
        v_c, d_c = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_c == "FAIL" and "private logger definition" in d_c and "c_logger.c:2" in d_c, (v_c, d_c)
        (tool_src / "c_logger.c").unlink()

        # Consumer compile_commands.json -isystem (e.g. CMake SYSTEM SDK dependency) and
        # Release optimization flags (-O2 -> __OPTIMIZE__) must both be preserved verbatim.
        ov_inc = bdir / "override_inc" / "resolute" / "framework"
        ov_inc.mkdir(parents=True)
        (ov_inc / "app.h").write_text("#define CONSUMER_OVERRIDE_LOG 1\n", encoding="utf-8")
        ov_cpp = tool_src / "override_hdr.cpp"
        ov_cpp.write_text(
            "#include <resolute/framework/app.h>\n"
            "#ifdef CONSUMER_OVERRIDE_LOG\n"
            "void WriteLog(int x) { (void)x; }\n"
            "#endif\n",
            encoding="utf-8",
        )
        opt_cpp = tool_src / "opt_release_log.cpp"
        multi_cpp = tool_src / "multi_target.cpp"
        unity_dir = bdir / "CMakeFiles" / "SampleTool.dir" / "Unity"
        unity_dir.mkdir(parents=True)
        unity_cxx_0 = unity_dir / "unity_0_cxx.cxx"
        unity_cxx_1 = unity_dir / "unity_1_cxx.cxx"
        unity_log_cpp = tool_src / "unity_log.cpp"
        unity_cxx_0.write_text(f'#include "{unity_log_cpp.as_posix()}"\n', encoding="utf-8")
        unity_cxx_1.write_text(f'#include "{unity_log_cpp.as_posix()}"\n', encoding="utf-8")
        (bdir / "compile_commands.json").write_text(
            json.dumps([
                {
                    "directory": str(bdir),
                    "file": str(main_cpp),
                    "arguments": ["clang++", "-c", str(main_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(hdr_cpp),
                    "arguments": ["clang++", "@flags.rsp", f"-I{tool_src}", "-c", str(hdr_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(ov_cpp),
                    "arguments": ["clang++", "-isystem", "override_inc", "-o", "override_hdr.obj", "-c", str(ov_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(opt_cpp),
                    "arguments": ["clang++", "-O2", "-MD", "-MT", "opt.obj", "-MF", "opt.d", "-o", "opt.obj", "-c", str(opt_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(multi_cpp),
                    "arguments": ["clang++", "-o", "multi_a.obj", "-c", str(multi_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(multi_cpp),
                    "arguments": ["clang++", "-DENABLE_SECOND_TARGET_LOG=1", "-o", "multi_b.obj", "-c", str(multi_cpp)],
                },
                {
                    "directory": str(bdir),
                    "file": str(unity_cxx_0),
                    "arguments": ["clang++", "-o", "unity_0_cxx.obj", "-c", str(unity_cxx_0)],
                },
                {
                    "directory": str(bdir),
                    "file": str(unity_cxx_1),
                    "arguments": ["clang++", "-O2", "-o", "unity_1_cxx.obj", "-c", str(unity_cxx_1)],
                },
            ]),
            encoding="utf-8",
        )
        v_ov, d_ov = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_ov == "FAIL" and "private logger definition" in d_ov and "override_hdr.cpp:3" in d_ov, (v_ov, d_ov)
        ov_cpp.unlink()

        opt_cpp.write_text(
            "#ifdef __OPTIMIZE__\n"
            "void WriteLog(int x) { (void)x; }\n"
            "#endif\n",
            encoding="utf-8",
        )
        v_opt, d_opt = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_opt == "FAIL" and "private logger definition" in d_opt and "opt_release_log.cpp:2" in d_opt, (v_opt, d_opt)
        opt_cpp.unlink()

        # Multi-target direct compilation: second target's compile command enables the logger.
        multi_cpp.write_text(
            "#ifdef ENABLE_SECOND_TARGET_LOG\n"
            "void WriteLog(int x) { (void)x; }\n"
            "#endif\n",
            encoding="utf-8",
        )
        v_mt, d_mt = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_mt == "FAIL" and "private logger definition" in d_mt and "multi_target.cpp:2" in d_mt, (v_mt, d_mt)
        multi_cpp.unlink()

        # Multi-target CMake unity build: unity_0_cxx.cxx lacks -O2, unity_1_cxx.cxx has -O2;
        # C01 must evaluate BOTH unity targets and catch WriteLog at unity_log.cpp:2.
        unity_log_cpp.write_text(
            "#ifdef __OPTIMIZE__\n"
            "void WriteLog(int x) { (void)x; }\n"
            "#endif\n",
            encoding="utf-8",
        )
        v_uni, d_uni = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_uni == "FAIL" and "private logger definition" in d_uni and "unity_log.cpp:2" in d_uni, (v_uni, d_uni)
        unity_log_cpp.unlink()

        # A translation unit present in source_dir but absent from compile_commands.json (and
        # not included by any unity TU) must refuse instead of silently falling back to synthetic flags.
        orphan_cpp = tool_src / "orphan_tu.cpp"
        orphan_cpp.write_text("int orphan() { return 0; }\n", encoding="utf-8")
        refuses(lambda: eval_framework_shell(tmp, "SampleTool", spec, {}), "not covered by compile database")
        orphan_cpp.unlink()

        # Readable @response-file referencing a missing -include header must refuse (never PASS on partial AST).
        (gen_inc / "features.h").unlink()
        hdr_cpp.write_text("int ok() { return 0; }\n", encoding="utf-8")
        refuses(lambda: eval_framework_shell(tmp, "SampleTool", spec, {}), "Clang AST parse failed")

        # Missing @response-file referenced by compile_commands.json must refuse (fail closed, never PASS).
        (bdir / "flags.rsp").unlink()
        refuses(lambda: eval_framework_shell(tmp, "SampleTool", spec, {}), "response file missing")

        # Truncated/invalid Release compile_commands.json must refuse instead of falling back to Debug.
        dbg_dir = tmp / "build" / "debug"
        dbg_dir.mkdir(parents=True)
        (dbg_dir / "compile_commands.json").write_text(
            json.dumps([{
                "directory": str(dbg_dir),
                "file": str(hdr_cpp),
                "arguments": ["clang++", "-c", str(hdr_cpp)],
            }]),
            encoding="utf-8",
        )
        (bdir / "compile_commands.json").write_text("{truncated", encoding="utf-8")
        refuses(lambda: eval_framework_shell(tmp, "SampleTool", spec, {}), "compile database unreadable or invalid")
        hdr_cpp.unlink()

        shutil.rmtree(tmp / "build")
        (tool_src / "log_macros.h").unlink()

        # Local headers and non-standard .inc includes never abort C01 (no fragile header staging).
        (tool_src / "sdk_wrap.h").write_text("#include <resolute/framework/app.h>\n", encoding="utf-8")
        (tool_src / "logging.inc").write_text("/* included fragment */\n", encoding="utf-8")
        (tool_src / "clean_wrap_call.cpp").write_text(
            '#include "sdk_wrap.h"\n#include "logging.inc"\nextern void WriteLog(int);\nvoid Ok() { WriteLog(1); }\n',
            encoding="utf-8",
        )
        v_wrap, d_wrap = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_wrap == "PASS", (v_wrap, d_wrap)
        (tool_src / "clean_wrap_call.cpp").unlink()
        (tool_src / "logging.inc").unlink()
        (tool_src / "sdk_wrap.h").unlink()
        for fname, code in (
            ("digit_sep.cpp", "auto limit = 1'000 + 0xFF'FF; ShowDonate();\n"),
            ("wide_char.cpp", "auto c = L'A'; ShowDonate();\n"),
            ("utf_char.cpp", "auto c = u8'x'; auto d = U'y'; ShowDonate();\n"),
            ("raw_str.cpp", 'const wchar_t* r = LR"d(hello "world")d"; ShowDonate();\n'),
        ):
            p = tool_src / fname
            p.write_text(code, encoding="utf-8")
            v_lit, d_lit = eval_framework_shell(tmp, "SampleTool", spec, {})
            assert v_lit == "FAIL" and "private Donate surface" in d_lit and f"{fname}:1" in d_lit, (
                fname,
                v_lit,
                d_lit,
            )
            p.unlink()
        # Both single-line and multiline settings calls inside tool-owned framework/ subdir must fail.
        tool_fw = tmp / "extensions" / "SampleTool" / "framework"
        tool_fw.mkdir(parents=True)
        (tool_fw / "single.cpp").write_text(
            'void Save() { WritePrivateProfileStringW(L"S", L"K", L"V", L"a.ini"); }\n',
            encoding="utf-8",
        )
        v_single, d_single = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_single == "FAIL" and "private settings I/O" in d_single and "single.cpp:1" in d_single, (
            v_single,
            d_single,
        )
        (tool_fw / "single.cpp").unlink()
        (tool_fw / "macro_splice.cpp").write_text(
            '#define SAVE_CFG() WritePrivateProfileStringW \\   \n'
            '    (L"S", L"K", L"V", L"a.ini")\n',
            encoding="utf-8",
        )
        v_mac, d_mac = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert v_mac == "FAIL" and "private settings I/O" in d_mac and "macro_splice.cpp:1" in d_mac, (v_mac, d_mac)
        (tool_fw / "macro_splice.cpp").unlink()
        (tool_fw / "legacy.cpp").write_text(
            'void Save() {\n'
            '    WritePrivateProfileStringW\n'
            '        (L"S", L"K", L"V", L"a.ini");\n'
            '}\n',
            encoding="utf-8",
        )
        verdict2, detail2 = eval_framework_shell(tmp, "SampleTool", spec, {})
        assert verdict2 == "FAIL" and "private settings I/O" in detail2 and "legacy.cpp:2" in detail2, (verdict2, detail2)

    case("C01 evaluator lexes comments/strings and catches multiline private calls", c01_framework_shell_evaluator)

    def c02_and_c03_settings_evaluators():
        tmp = mkdtemp()
        tool_src = tmp / "extensions" / "SampleTool" / "src"
        tool_src.mkdir(parents=True)
        (tool_src / "main.cpp").write_text(
            '#include <resolute/framework/settings.h>\nint main() { return 0; }\n',
            encoding="utf-8",
        )
        spec = {"source_dir": "extensions/SampleTool"}
        v_clean, d_clean = eval_settings_absent(tmp, "SampleTool", spec, {})
        assert v_clean == "PASS", (v_clean, d_clean)

        # C02 catches private Win32 INI calls (both W/A and unsuffixed TCHAR macros),
        # private Settings types, and private SaveSettings definitions.
        for fname, code in (
            ("bad_call.cpp", 'void f() { WritePrivateProfileStringW(L"S", L"K", L"V", L"a.ini"); }\n'),
            ("bad_macro_call.cpp", 'void f() { WritePrivateProfileString(TEXT("S"), TEXT("K"), TEXT("V"), TEXT("a.ini")); }\n'),
        ):
            (tool_src / fname).write_text(code, encoding="utf-8")
            v_call, d_call = eval_settings_absent(tmp, "SampleTool", spec, {})
            assert v_call == "FAIL" and "private settings writer call" in d_call and f"{fname}:1" in d_call, (
                fname,
                v_call,
                d_call,
            )
            (tool_src / fname).unlink()

        (tool_src / "bad_type.cpp").write_text("class SettingsManager { int x = 0; };\n", encoding="utf-8")
        v_type, d_type = eval_settings_absent(tmp, "SampleTool", spec, {})
        assert v_type == "FAIL" and "private settings type" in d_type and "bad_type.cpp:1" in d_type, (v_type, d_type)
        (tool_src / "bad_type.cpp").unlink()

        (tool_src / "bad_fn.cpp").write_text("void SaveSettings() { int x = 1; (void)x; }\n", encoding="utf-8")
        v_fn, d_fn = eval_settings_absent(tmp, "SampleTool", spec, {})
        assert v_fn == "FAIL" and "private settings writer definition" in d_fn and "bad_fn.cpp:1" in d_fn, (v_fn, d_fn)
        (tool_src / "bad_fn.cpp").unlink()

        # C03 drives the real consumer executable across separate processes with a fresh per-run nonce.
        clangxx = _find_clang_cxx()
        assert clangxx is not None
        cflags = subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0

        def _compile_probe(name: str, code: str) -> Path:
            src_f = tmp / f"{name}.cpp"
            exe_f = tmp / f"{name}.exe"
            src_f.write_text(code, encoding="utf-8")
            r = subprocess.run(
                [str(clangxx), "-std=c++23", "-O2", "-static", str(src_f), "-o", str(exe_f)],
                capture_output=True, text=True, creationflags=cflags,
            )
            assert r.returncode == 0, r.stdout + r.stderr
            return exe_f

        # 1. Consumer that persists to SampleTool.ini and reads back on restart (and fails if deleted) -> PASS.
        good_exe = _compile_probe(
            "c03_good",
            '#include <filesystem>\n#include <fstream>\n#include <string>\n'
            'int main(int argc, char** argv) {\n'
            '  if (argc < 5) return 2;\n'
            '  std::string mode = argv[1], dir = argv[2], key = argv[3], val = argv[4];\n'
            '  auto p = std::filesystem::path(dir) / "SampleTool.ini";\n'
            '  if (mode == "--write-setting") {\n'
            '    std::ofstream out(p, std::ios::binary | std::ios::trunc);\n'
            '    out << "[SampleTool]\\r\\n" << key << "=" << val << "\\r\\n";\n'
            '    return out.good() ? 0 : 3;\n'
            '  }\n'
            '  if (mode == "--verify-setting") {\n'
            '    std::ifstream in(p, std::ios::binary);\n'
            '    if (!in) return 12;\n'
            '    std::string content((std::istreambuf_iterator<char>(in)), {});\n'
            '    return content.find(key + "=" + val) != std::string::npos ? 0 : 12;\n'
            '  }\n'
            '  return 4;\n'
            '}\n',
        )
        typed_ok_res = {
            "settings_readback": {
                "SampleTool": {
                    "ini_path": "SampleTool.ini",
                    "fresh_process": True,
                    "passed": True,
                    "written": {"ProcessPriority": 3, "ReduceMemory": True},
                    "read_back": {"ProcessPriority": 3, "ReduceMemory": True},
                }
            }
        }
        v_ok, d_ok = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)}, typed_ok_res)
        assert v_ok == "PASS" and "SampleTool.ini" in d_ok, (v_ok, d_ok)

        # Contradictory typed evidence (fresh_process=False or non-.ini path) MUST FAIL even when live probe passes.
        v_lng, d_lng = eval_settings_readback(
            tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)},
            {"settings_readback": {"SampleTool": {
                "ini_path": "settings.lng", "fresh_process": True, "passed": True,
                "written": {"ProcessPriority": 3}, "read_back": {"ProcessPriority": 3},
            }}},
        )
        assert v_lng == "FAIL" and ".ini" in d_lng, (v_lng, d_lng)

        v_mem, d_mem = eval_settings_readback(
            tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)},
            {"settings_readback": {"SampleTool": {
                "ini_path": "SampleTool.ini", "fresh_process": False, "passed": True,
                "written": {"ProcessPriority": 3}, "read_back": {"ProcessPriority": 3},
            }}},
        )
        assert v_mem == "FAIL" and "fresh process" in d_mem, (v_mem, d_mem)

        # Missing typed settings_readback evidence MUST FAIL even when the live string nonce passes.
        v_notyped, d_notyped = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)}, {})
        assert v_notyped == "FAIL" and "missing typed settings_readback" in d_notyped, (v_notyped, d_notyped)

        # 2. Fake consumer that exits 0 without writing SampleTool.ini -> FAIL.
        nowrite_exe = _compile_probe("c03_nowrite", "int main() { return 0; }\n")
        v_nw, d_nw = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(nowrite_exe)}, {})
        assert v_nw == "FAIL" and "did not create SampleTool.ini" in d_nw, (v_nw, d_nw)

        # 3. Fake consumer that writes the wrong value to SampleTool.ini -> FAIL.
        wrongval_exe = _compile_probe(
            "c03_wrong",
            '#include <filesystem>\n#include <fstream>\n'
            'int main(int argc, char** argv) {\n'
            '  if (argc >= 5 && std::string(argv[1]) == "--write-setting") {\n'
            '    std::ofstream out(std::filesystem::path(argv[2]) / "SampleTool.ini");\n'
            '    out << "[SampleTool]\\r\\n" << argv[3] << "=stale_value\\r\\n";\n'
            '  }\n'
            '  return 0;\n'
            '}\n',
        )
        v_wv, d_wv = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(wrongval_exe)}, {})
        assert v_wv == "FAIL" and "mismatch" in d_wv, (v_wv, d_wv)

        # 4. Fake consumer that writes the nonce but always returns 0 on --verify-setting even when INI is deleted -> FAIL.
        alwaysok_exe = _compile_probe(
            "c03_alwaysok",
            '#include <filesystem>\n#include <fstream>\n#include <string>\n'
            'int main(int argc, char** argv) {\n'
            '  if (argc >= 5 && std::string(argv[1]) == "--write-setting") {\n'
            '    std::ofstream out(std::filesystem::path(argv[2]) / "SampleTool.ini");\n'
            '    out << "[SampleTool]\\r\\n" << argv[3] << "=" << argv[4] << "\\r\\n";\n'
            '  }\n'
            '  return 0;\n'
            '}\n',
        )
        v_ao, d_ao = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(alwaysok_exe)}, {})
        assert v_ao == "FAIL" and "expected clean refusal exit 12" in d_ao, (v_ao, d_ao)

        # 5. Consumer that crashes / exits abnormally (e.g. exit 99) when INI is missing -> FAIL (never PASS on crash).
        crash_missing_exe = _compile_probe(
            "c03_crash_missing",
            '#include <filesystem>\n#include <fstream>\n#include <string>\n'
            'int main(int argc, char** argv) {\n'
            '  if (argc < 5) return 2;\n'
            '  std::string mode = argv[1], dir = argv[2], key = argv[3], val = argv[4];\n'
            '  auto p = std::filesystem::path(dir) / "SampleTool.ini";\n'
            '  if (mode == "--write-setting") {\n'
            '    std::ofstream out(p, std::ios::binary | std::ios::trunc);\n'
            '    out << "[SampleTool]\\r\\n" << key << "=" << val << "\\r\\n";\n'
            '    return 0;\n'
            '  }\n'
            '  if (mode == "--verify-setting") {\n'
            '    std::ifstream in(p, std::ios::binary);\n'
            '    if (!in) return 99;\n'
            '    std::string content((std::istreambuf_iterator<char>(in)), {});\n'
            '    return content.find(key + "=" + val) != std::string::npos ? 0 : 12;\n'
            '  }\n'
            '  return 4;\n'
            '}\n',
        )
        v_cr, d_cr = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(crash_missing_exe)}, {})
        assert v_cr == "FAIL" and "expected clean refusal exit 12" in d_cr and "got exit 99" in d_cr, (v_cr, d_cr)

        # 5b. Fake consumer that checks only file existence without comparing the persisted value -> FAIL.
        exists_only_exe = _compile_probe(
            "c03_exists_only",
            '#include <filesystem>\n#include <fstream>\n#include <string>\n'
            'int main(int argc, char** argv) {\n'
            '  if (argc < 5) return 2;\n'
            '  std::string mode = argv[1], dir = argv[2], key = argv[3], val = argv[4];\n'
            '  auto p = std::filesystem::path(dir) / "SampleTool.ini";\n'
            '  if (mode == "--write-setting") {\n'
            '    std::ofstream out(p, std::ios::binary | std::ios::trunc);\n'
            '    out << "[SampleTool]\\r\\n" << key << "=" << val << "\\r\\n";\n'
            '    return 0;\n'
            '  }\n'
            '  if (mode == "--verify-setting") {\n'
            '    std::ifstream in(p, std::ios::binary);\n'
            '    return in.good() ? 0 : 12;\n'
            '  }\n'
            '  return 4;\n'
            '}\n',
        )
        v_eo, d_eo = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(exists_only_exe)}, typed_ok_res)
        assert v_eo == "FAIL" and "wrong-value probe expected clean refusal exit 12" in d_eo, (v_eo, d_eo)

        # 5c. Harness regression: _run_c03_child kills an immediately spawned surviving descendant
        # via its checked Win32 Job Object and captures zero output bytes/files.
        if sys.platform == "win32":
            import ctypes as _ct

            desc_exe = _compile_probe(
                "c03_descendant_probe",
                '#include <windows.h>\n#include <cstdio>\n#include <fstream>\n#include <string>\n'
                'int main(int argc, char** argv) {\n'
                '  if (argc >= 2 && std::string(argv[1]) == "--sleep") { Sleep(30000); return 0; }\n'
                '  if (argc < 2) return 2;\n'
                '  std::string cmd = std::string("\\"") + argv[0] + "\\" --sleep";\n'
                '  STARTUPINFOA si{}; si.cb = sizeof(si); PROCESS_INFORMATION pi{};\n'
                '  if (!CreateProcessA(argv[0], cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 3;\n'
                '  std::ofstream pf(argv[1], std::ios::trunc); pf << pi.dwProcessId; pf.close();\n'
                '  HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);\n'
                '  if (hout && hout != INVALID_HANDLE_VALUE) { DWORD t = GetFileType(hout); if (t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE) return 7; }\n'
                '  HANDLE herr = GetStdHandle(STD_ERROR_HANDLE);\n'
                '  if (herr && herr != INVALID_HANDLE_VALUE) { DWORD t = GetFileType(herr); if (t == FILE_TYPE_DISK || t == FILE_TYPE_PIPE) return 7; }\n'
                '  for (int i = 0; i < 64; ++i) std::fprintf(stderr, "noise-line-%d\\n", i);\n'
                '  CloseHandle(pi.hThread); CloseHandle(pi.hProcess);\n'
                '  return 0;\n'
                '}\n',
            )
            harness_dir = tmp / "c03_harness_check"
            harness_dir.mkdir(parents=True, exist_ok=True)
            pid_file = harness_dir / "child.pid"
            h_rc, h_out = _run_c03_child([str(desc_exe), str(pid_file)], harness_dir, timeout_sec=10.0)
            assert h_rc == 0 and h_out == "", (h_rc, h_out)
            assert list(harness_dir.glob("*.log")) == []
            child_pid = int(pid_file.read_text(encoding="utf-8").strip())
            k32 = _ct.windll.kernel32
            k32.OpenProcess.argtypes = [_ct.c_uint32, _ct.c_int, _ct.c_uint32]
            k32.OpenProcess.restype = _ct.c_void_p
            k32.WaitForSingleObject.argtypes = [_ct.c_void_p, _ct.c_uint32]
            k32.WaitForSingleObject.restype = _ct.c_uint32
            k32.CloseHandle.argtypes = [_ct.c_void_p]
            k32.CloseHandle.restype = _ct.c_int
            hp = k32.OpenProcess(0x00100000, 0, child_pid)  # SYNCHRONIZE
            if hp:
                w = k32.WaitForSingleObject(hp, 2000)
                k32.CloseHandle(hp)
                assert w == 0, f"descendant pid {child_pid} survived _run_c03_child job teardown (wait={w})"

        # 6. Typed setting mismatch (int 1 vs bool True) MUST FAIL even when the string nonce survives.
        typed_bad_res = {
            "settings_readback": {
                "SampleTool": {
                    "ini_path": "SampleTool.ini",
                    "fresh_process": True,
                    "passed": True,
                    "written": {"ProcessPriority": 1},
                    "read_back": {"ProcessPriority": True},
                }
            }
        }
        v_tb, d_tb = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)}, typed_bad_res)
        assert v_tb == "FAIL" and "typed settings read-back mismatch" in d_tb, (v_tb, d_tb)

        # 7. Locked probe INI unlink failure and temp-dir mkdtemp failure return C03 FAIL (never abort matrix).
        orig_unlink = Path.unlink

        def _fail_ini_unlink(self, missing_ok=False):
            if self.name == "SampleTool.ini":
                raise PermissionError(13, "Access is denied", str(self))
            return orig_unlink(self, missing_ok=missing_ok)

        Path.unlink = _fail_ini_unlink
        try:
            v_ul, d_ul = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)}, typed_ok_res)
            assert v_ul == "FAIL" and "SampleTool.ini" in d_ul and "Access is denied" in d_ul, (v_ul, d_ul)
        finally:
            Path.unlink = orig_unlink

        orig_tempdir = tempfile.tempdir
        orig_get_default = tempfile._get_default_tempdir

        def _fail_default_tempdir():
            raise FileNotFoundError(2, "No usable temporary directory found")

        tempfile.tempdir = None
        tempfile._get_default_tempdir = _fail_default_tempdir
        try:
            v_td, d_td = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)}, typed_ok_res)
            assert v_td == "FAIL" and "C03 temp directory" in d_td and "No usable temporary directory" in d_td, (v_td, d_td)
        finally:
            tempfile._get_default_tempdir = orig_get_default
            tempfile.tempdir = orig_tempdir

        # 8. Missing exe -> FAIL.
        v_miss, _ = eval_settings_readback(tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": "nonexistent.exe"}, {})
        assert v_miss == "FAIL"

    case("C02 and C03 settings evaluators pass clean evidence and fail violations", c02_and_c03_settings_evaluators)

    def c04_and_c05_logging_evaluators():
        tmp = Path(tempfile.mkdtemp(prefix="conformance_c04_c05_"))
        scratch.append(tmp)
        src = tmp / "extensions" / "SampleTool" / "src"
        src.mkdir(parents=True)
        # 1. Clean tool with unrelated *.log filter and CreateFileW config read passes C04.
        (src / "main.cpp").write_text(
            'void* CreateFileW(const wchar_t*, unsigned);\n'
            'const unsigned GENERIC_READ = 1;\n'
            'int RunTool() {\n'
            '    const wchar_t* filter = L"*.log";\n'
            '    void* h = CreateFileW(L"config.dat", GENERIC_READ);\n'
            '    return (filter && h) ? 0 : 1;\n'
            '}\n',
            encoding="utf-8",
        )
        v, d = eval_logging_absent(tmp, "SampleTool", {"source_dir": "extensions/SampleTool"}, {})
        assert v == "PASS", (v, d)

        # 1b. Private log writer opening a .log path held in a variable inside an ordinary function -> FAIL.
        (src / "private_var_log.cpp").write_text(
            '#include <fstream>\n'
            'void SaveDiagnostics(const char* msg) {\n'
            '    const char* path = "diagnostics.log";\n'
            '    std::ofstream out(path);\n'
            '    out << msg;\n'
            '}\n',
            encoding="utf-8",
        )
        v_var, d_var = eval_logging_absent(tmp, "SampleTool", {"source_dir": "extensions/SampleTool"}, {})
        assert v_var == "FAIL" and "private .log" in d_var, (v_var, d_var)
        (src / "private_var_log.cpp").unlink()

        # 2. Private WriteLogLine definition fails C04.
        (src / "bad_log.cpp").write_text(
            "void WriteLogLine(const char* msg) { (void)msg; }\n",
            encoding="utf-8",
        )
        v_bad, d_bad = eval_logging_absent(tmp, "SampleTool", {"source_dir": "extensions/SampleTool"}, {})
        assert v_bad == "FAIL" and "private log writer definition" in d_bad, (v_bad, d_bad)
        (src / "bad_log.cpp").unlink()

        # 3. Direct .log file append call fails C04.
        (src / "bad_append.cpp").write_text(
            'void* CreateFileW(const wchar_t*, unsigned);\n'
            'const unsigned FILE_APPEND_DATA = 4;\n'
            'void f() { void* p = CreateFileW(L"tool.log", FILE_APPEND_DATA); (void)p; }\n',
            encoding="utf-8",
        )
        v_app, d_app = eval_logging_absent(tmp, "SampleTool", {"source_dir": "extensions/SampleTool"}, {})
        assert v_app == "FAIL" and ".log file open/append" in d_app, (v_app, d_app)
        (src / "bad_append.cpp").unlink()

        # 4. C05 live end-to-end verification against the real compiled framework sample executable:
        # C05 mints its own per-invocation UUID4 challenge session, pre-seeds prior-session records
        # in Logs/, drives both normal user + automatic operations, and proves forced-exit (42) + rotation.
        sample_candidates = [
            SDK_ROOT / "build" / "release" / "tests" / "resolute_framework_sample.exe",
            SDK_ROOT / "build" / "debug" / "tests" / "resolute_framework_sample.exe",
        ]
        good_exe = next((p for p in sample_candidates if p.is_file()), None)
        assert good_exe is not None, "resolute_framework_sample.exe must be built for C05 self-test"

        v5_live, d5_live = eval_logging_action_count(
            tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(good_exe)}, {}
        )
        assert v5_live == "PASS", (v5_live, d5_live)

        # 4b. Fake executable that exits 0 without logging on --run-actions MUST FAIL C05 even though
        # C05 pre-seeded matching prior-session records in Logs/.
        silent_exe = tmp / "silent_probe.exe"
        silent_src = tmp / "silent_probe.cpp"
        silent_src.write_text("int main() { return 0; }\n", encoding="utf-8")
        clang_exe = _find_clang_cxx()
        assert clang_exe is not None
        subprocess.run(
            [str(clang_exe), str(silent_src), "-o", str(silent_exe)],
            check=True,
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
        v5_silent, d5_silent = eval_logging_action_count(
            tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(silent_exe)}, {}
        )
        assert v5_silent == "FAIL" and "did not apply expected on-disk change" in d5_silent, (v5_silent, d5_silent)

        # 4b-2. Fake executable that DOES complete the target file mutation (passing the disk check)
        # while omitting current-session log records MUST reach replay reconciliation and FAIL with
        # stale session_id (never certified by pre-seeded prior-session records).
        mut_nolog_exe = tmp / "mutates_no_log.exe"
        mut_nolog_src = tmp / "mutates_no_log.cpp"
        mut_nolog_src.write_text(
            '#include <fstream>\n'
            '#include <string>\n'
            'int main(int argc, char** argv) {\n'
            '    if (argc >= 5) {\n'
            '        std::ofstream out(argv[4], std::ios::binary | std::ios::trunc);\n'
            '        out << "repaired:" << argv[3] << "\\n";\n'
            '    }\n'
            '    return 0;\n'
            '}\n',
            encoding="utf-8",
        )
        subprocess.run(
            [str(clang_exe), "-static", str(mut_nolog_src), "-o", str(mut_nolog_exe)],
            check=True,
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
        v5_mnl, d5_mnl = eval_logging_action_count(
            tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": str(mut_nolog_exe)}, {}
        )
        assert v5_mnl == "FAIL" and "stale session_id" in d5_mnl, (v5_mnl, d5_mnl)

        # 4b-3. Custom consumer c05_probe contract (non-sample action name + custom payload) passes
        # when the consumer performs its declared operation and logs its declared action.
        custom_exe = tmp / "custom_consumer.exe"
        custom_src = tmp / "custom_consumer.cpp"
        custom_src.write_text(
            '#include <filesystem>\n'
            '#include <fstream>\n'
            '#include <string>\n'
            '#include <windows.h>\n'
            'int main(int argc, char** argv) {\n'
            '    if (argc >= 5 && std::string(argv[1]) == "--custom-scan") {\n'
            '        std::string dir = argv[2], sess = argv[3], tgt = argv[4];\n'
            '        std::ofstream tf(tgt, std::ios::binary | std::ios::trunc);\n'
            '        if (argc >= 6) {\n'
            '            if (std::string(argv[5]) == "--crlf") {\n'
            '                tf << "repaired:" << sess << "\\r\\n";\n'
            '            } else {\n'
            '                std::string wantJson = std::string("{\\"session\\":\\"") + sess + "\\"}";\n'
            '                if (std::string(argv[5]) != wantJson) return 9;\n'
            '                tf << wantJson;\n'
            '            }\n'
            '        } else { tf << "scanned:" << sess << "\\n"; }\n'
            '        std::filesystem::create_directories(std::filesystem::path(dir) / "Logs");\n'
            '        std::ofstream lf(std::filesystem::path(dir) / "Logs" / "CustomTool.log", std::ios::binary | std::ios::app);\n'
            '        std::string esc;\n'
            '        for (char c : tgt) { if (c == \'\\\\\' || c == \'"\') esc.push_back(\'\\\\\'); esc.push_back(c); }\n'
            '        lf << "2026-12-07 09:15:02 : SESSION_START=\\"" << sess << "\\" tool=CustomTool\\r\\n";\n'
            '        lf << "2026-12-07 09:15:02 : Success: ACTION=\\"custom-scan\\" TARGET=\\"" << esc << "\\" SESSION=\\"" << sess << "\\" LEVEL=\\"Success\\"\\r\\n";\n'
            '        return 0;\n'
            '    }\n'
            '    if (argc >= 5 && std::string(argv[1]) == "--log-and-terminate") {\n'
            '        std::string dir = argv[2], act = argv[3], tgt = argv[4];\n'
            '        std::filesystem::path logDir = std::filesystem::path(dir) / "Logs";\n'
            '        std::filesystem::create_directories(logDir);\n'
            '        std::filesystem::path logP = logDir / "CustomTool.log";\n'
            '        std::filesystem::path iniP = std::filesystem::path(dir) / "CustomTool.ini";\n'
            '        if (std::filesystem::exists(iniP) && std::filesystem::exists(logP)) {\n'
            '            std::filesystem::rename(logP, logDir / "CustomTool.1.log");\n'
            '        }\n'
            '        std::string esc;\n'
            '        for (char c : tgt) { if (c == \'\\\\\' || c == \'"\') esc.push_back(\'\\\\\'); esc.push_back(c); }\n'
            '        std::ofstream lf(logP, std::ios::binary | std::ios::app);\n'
            '        lf << "2026-12-07 09:15:02 : ACTION=\\"" << act << "\\" TARGET=\\"" << esc << "\\" SESSION=\\"probe\\" LEVEL=\\"Information\\"\\r\\n";\n'
            '        lf.flush();\n'
            '        TerminateProcess(GetCurrentProcess(), 42);\n'
            '    }\n'
            '    return 1;\n'
            '}\n',
            encoding="utf-8",
        )
        subprocess.run(
            [str(clang_exe), "-std=c++23", "-static", str(custom_src), "-o", str(custom_exe)],
            check=True,
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
        custom_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}"],
                "target_initial": "raw\n",
                "target_expected": "scanned:{session}\n",
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_cust, d5_cust = eval_logging_action_count(tmp, "CustomTool", custom_spec, {})
        assert v5_cust == "PASS", (v5_cust, d5_cust)

        # 4b-4. No-op probe (target_expected == target_initial) MUST BE REFUSED before launch.
        noop_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}"],
                "target_initial": "same\n",
                "target_expected": "same\n",
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_noop, d5_noop = eval_logging_action_count(tmp, "CustomTool", noop_spec, {})
        assert v5_noop == "FAIL" and "must differ from target_initial" in d5_noop, (v5_noop, d5_noop)

        # 4b-5. Consumer using external verify_cmd hook (exits 1 before launch, 0 after launch) -> PASS;
        # a pre-run verifier error (exit != 1, e.g. missing binary / exit -1 or exit 2) -> FAIL.
        verify_exe = tmp / "verify_state.exe"
        verify_src = tmp / "verify_state.cpp"
        verify_src.write_text(
            '#include <fstream>\n'
            '#include <string>\n'
            'int main(int argc, char** argv) {\n'
            '    if (argc < 3) return 2;\n'
            '    std::ifstream in(argv[1], std::ios::binary);\n'
            '    std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());\n'
            '    return (body == std::string("scanned:") + argv[2] + "\\n") ? 0 : 1;\n'
            '}\n',
            encoding="utf-8",
        )
        subprocess.run(
            [str(clang_exe), "-static", str(verify_src), "-o", str(verify_exe)],
            check=True,
            capture_output=True,
            creationflags=subprocess.CREATE_NO_WINDOW if sys.platform == "win32" else 0,
        )
        vcmd_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}"],
                "verify_cmd": [str(verify_exe), "{target}", "{session}"],
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_vcmd, d5_vcmd = eval_logging_action_count(tmp, "CustomTool", vcmd_spec, {})
        assert v5_vcmd == "PASS", (v5_vcmd, d5_vcmd)

        vcmd_err_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}"],
                "verify_cmd": [str(verify_exe)],  # missing args -> exits 2 (error, not exit 1 unmet)
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_verr, d5_verr = eval_logging_action_count(tmp, "CustomTool", vcmd_err_spec, {})
        assert v5_verr == "FAIL" and "expected exit 1" in d5_verr, (v5_verr, d5_verr)

        # 4b2. Escaped literal braces {{ and }} work in both args and target_expected;
        # malformed placeholders (unknown key, attribute access, indexing, unclosed brace) -> clean FAIL.
        json_brace_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}", '{{"session":"{session}"}}'],
                "target_expected": '{{"session":"{session}"}}',
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_brace, d5_brace = eval_logging_action_count(tmp, "CustomTool", json_brace_spec, {})
        assert v5_brace == "PASS", (v5_brace, d5_brace)

        crlf_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}", "--crlf"],
                "target_initial": "before\r\n",
                "target_expected": "repaired:{session}\r\n",
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_crlf, d5_crlf = eval_logging_action_count(tmp, "CustomTool", crlf_spec, {})
        assert v5_crlf == "PASS", (v5_crlf, d5_crlf)

        for bad_arg in ("{sesion}", "{target.name}", "{target[0]}", "{dir", "dir}"):
            bad_tmpl_spec = {
                "source_dir": "extensions/SampleTool",
                "exe": str(custom_exe),
                "c05_probe": {
                    "args": ["--custom-scan", "{dir}", bad_arg, "{target}"],
                    "target_expected": "scanned:{session}\n",
                    "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
                },
            }
            v5_badt, d5_badt = eval_logging_action_count(tmp, "CustomTool", bad_tmpl_spec, {})
            assert v5_badt == "FAIL" and "invalid template" in d5_badt, (bad_arg, v5_badt, d5_badt)

        # 4c. Missing executable -> clean FAIL.
        v5_noexe, d5_noexe = eval_logging_action_count(
            tmp, "SampleTool", {"source_dir": "extensions/SampleTool", "exe": "nonexistent.exe"}, {}
        )
        assert v5_noexe == "FAIL" and "does not exist" in d5_noexe, (v5_noexe, d5_noexe)

        # 4d. Setup I/O error (e.g. disk full writing initial target) -> clean FAIL + temp cleanup.
        from unittest.mock import patch as _mock_patch
        created_tmp_dirs: list[Path] = []
        real_mkdtemp = tempfile.mkdtemp

        def _track_mkdtemp(*a, **kw):
            d = real_mkdtemp(*a, **kw)
            created_tmp_dirs.append(Path(d))
            return d

        with _mock_patch.object(tempfile, "mkdtemp", side_effect=_track_mkdtemp), _mock_patch.object(
            Path, "write_bytes", side_effect=OSError("No space left on device")
        ):
            v5_io, d5_io = eval_logging_action_count(tmp, "CustomTool", custom_spec, {})
        assert v5_io == "FAIL" and "I/O or encoding error" in d5_io, (v5_io, d5_io)
        assert created_tmp_dirs and not created_tmp_dirs[-1].exists(), created_tmp_dirs

        # 4e. Lone UTF-16 surrogate in JSON probe string -> clean FAIL (no UnicodeEncodeError).
        surrogate_spec = {
            "source_dir": "extensions/SampleTool",
            "exe": str(custom_exe),
            "c05_probe": {
                "args": ["--custom-scan", "{dir}", "{session}", "{target}"],
                "target_initial": "\ud800",
                "target_expected": "scanned:{session}\n",
                "expected_actions": [{"action": "custom-scan", "target": "{target}"}],
            },
        }
        v5_sur, d5_sur = eval_logging_action_count(tmp, "CustomTool", surrogate_spec, {})
        assert v5_sur == "FAIL" and "I/O or encoding error" in d5_sur, (v5_sur, d5_sur)

        # 5. Direct reconciliation unit tests covering stale session replay, recovered logger,
        # spoofing, non-cancellation, leading-space exact identity, and rotation-spanning cases.
        log_dir = tmp / "Logs"
        log_dir.mkdir(parents=True)
        log_file = log_dir / "SampleTool.log"
        rot_file = log_dir / "SampleTool.1.log"
        exp_two = {("scan", r"C:\Program Files\App"): 1, ("flush-dns", "resolver-cache"): 1}

        # 5-pre. Replaying prior session after a newer run started -> FAIL; recovered logger -> PASS.
        rot_file.write_text(
            '2026-12-07 09:00:00 : SESSION_START="sess-prior" tool=SampleTool\n'
            '2026-12-07 09:00:01 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="sess-prior" LEVEL="Information"\n',
            encoding="utf-8",
        )
        log_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="sess-recovered" LEVEL="Information"\n'
            '2026-12-07 09:15:03 : Success: ACTION="flush-dns" TARGET="resolver-cache" SESSION="sess-recovered" LEVEL="Success"\n',
            encoding="utf-8",
        )
        v5_replay, d5_replay = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="sess-prior")
        assert v5_replay == "FAIL" and "stale session_id" in d5_replay, (v5_replay, d5_replay)
        v5_rec, d5_rec = _reconcile_c05_log_dir(
            log_dir, "SampleTool", exp_two, session_id="sess-recovered", run_started_at="2026-12-07 09:15:00"
        )
        assert v5_rec == "PASS", (v5_rec, d5_rec)
        rot_file.unlink()

        # 5a. Spoofed diagnostic text echoing ACTION/TARGET/SESSION (with prefix, colon prefix, or
        # missing LEVEL) MUST NOT certify a missing LogAction; session-declared localized prefixes
        # (including colonless "OK") MUST pass.
        log_file.write_text(
            '2026-12-07 09:15:01 : SESSION_START="s1" tool=SampleTool P_SUCCESS="OK" P_WARNING="Warn" P_ERROR="Err" P_FINISHED="Done"\n'
            '2026-12-07 09:15:02 : diagnostic echoed ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Success"\n'
            '2026-12-07 09:15:03 : diagnostic echoed: ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Success"\n'
            '2026-12-07 09:15:04 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1"\n'
            '2026-12-07 09:15:05 : OK ACTION="flush-dns" TARGET="resolver-cache" SESSION="s1" LEVEL="Success" | ok\n',
            encoding="utf-8",
        )
        v5_spoof, d5_spoof = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_spoof == "FAIL" and "expected 1, found 0" in d5_spoof, (v5_spoof, d5_spoof)

        log_file.write_text(
            '2026-12-07 09:15:01 : SESSION_START="s1" tool=SampleTool P_SUCCESS="OK" P_WARNING="Warn" P_ERROR="Err" P_FINISHED="\u5b8c\u6210"\n'
            '2026-12-07 09:15:02 : OK ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Success" | ok\n'
            '2026-12-07 09:15:03 : \u5b8c\u6210 ACTION="flush-dns" TARGET="resolver-cache" SESSION="s1" LEVEL="Finished" | ok\n',
            encoding="utf-8",
        )
        v5_loc, d5_loc = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_loc == "PASS", (v5_loc, d5_loc)

        # 5b. 1 missing + 1 duplicate MUST FAIL (counts cannot cancel out).
        log_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Information" | first\n'
            '2026-12-07 09:15:03 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Information" | duplicate\n',
            encoding="utf-8",
        )
        v5_dup, d5_dup = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_dup == "FAIL" and "expected 1, found 2" in d5_dup and "expected 1, found 0" in d5_dup, (v5_dup, d5_dup)

        # 5c. Exact identity: leading-space filename passes verbatim and fails when trimmed.
        exp_lead = {("scan", " Report.txt"): 1}
        log_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET=" Report.txt" SESSION="s1" LEVEL="Information"\n',
            encoding="utf-8",
        )
        v5_lead_ok, d5_lead_ok = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_lead, session_id="s1")
        assert v5_lead_ok == "PASS", (v5_lead_ok, d5_lead_ok)
        log_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="Report.txt" SESSION="s1" LEVEL="Information"\n',
            encoding="utf-8",
        )
        v5_lead_bad, d5_lead_bad = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_lead, session_id="s1")
        assert v5_lead_bad == "FAIL", (v5_lead_bad, d5_lead_bad)

        # 5d. Rotation-spanning: pass 1:1 across .1.log and .log, fail duplicate/missing on either side.
        rot_file = log_dir / "SampleTool.1.log"
        rot_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Information" | pre-rotate\n',
            encoding="utf-8",
        )
        log_file.write_text(
            '2026-12-07 09:15:03 : Success: ACTION="flush-dns" TARGET="resolver-cache" SESSION="s1" LEVEL="Success" | post-rotate\n',
            encoding="utf-8",
        )
        v5_rot_ok, d5_rot_ok = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_rot_ok == "PASS", (v5_rot_ok, d5_rot_ok)

        # Duplicate in rotated file -> FAIL.
        rot_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Information" | first\n'
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Information" | dup\n',
            encoding="utf-8",
        )
        v5_rot_dup, d5_rot_dup = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_rot_dup == "FAIL" and "expected 1, found 2" in d5_rot_dup, (v5_rot_dup, d5_rot_dup)

        # Duplicate on active side -> FAIL.
        rot_file.write_text(
            '2026-12-07 09:15:02 : ACTION="scan" TARGET="C:\\\\Program Files\\\\App" SESSION="s1" LEVEL="Information" | pre-rotate\n',
            encoding="utf-8",
        )
        log_file.write_text(
            '2026-12-07 09:15:03 : Success: ACTION="flush-dns" TARGET="resolver-cache" SESSION="s1" LEVEL="Success" | first\n'
            '2026-12-07 09:15:04 : Success: ACTION="flush-dns" TARGET="resolver-cache" SESSION="s1" LEVEL="Success" | dup\n',
            encoding="utf-8",
        )
        v5_act_dup, d5_act_dup = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_act_dup == "FAIL" and "expected 1, found 2" in d5_act_dup, (v5_act_dup, d5_act_dup)

        # Missing second action on active side while first action stays in rotated file -> FAIL.
        log_file.write_text('2026-12-07 09:15:03 : Routine heartbeat without action\n', encoding="utf-8")
        v5_miss_active, d5_miss_active = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_miss_active == "FAIL" and "expected 1, found 0" in d5_miss_active, (v5_miss_active, d5_miss_active)

        # Missing first action with active log still present (no rotated sibling) -> FAIL.
        rot_file.unlink()
        log_file.write_text(
            '2026-12-07 09:15:03 : Success: ACTION="flush-dns" TARGET="resolver-cache" SESSION="s1" LEVEL="Success" | current run\n',
            encoding="utf-8",
        )
        v5_miss_act, d5_miss_act = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_miss_act == "FAIL" and "expected 1, found 0" in d5_miss_act, (v5_miss_act, d5_miss_act)

        # 6. Missing log file -> clean FAIL.
        log_file.unlink()
        v5_miss, d5_miss = _reconcile_c05_log_dir(log_dir, "SampleTool", exp_two, session_id="s1")
        assert v5_miss == "FAIL" and "does not exist" in d5_miss, (v5_miss, d5_miss)

    case("C04 and C05 logging evaluators pass clean evidence and fail violations", c04_and_c05_logging_evaluators)

    for d in scratch:
        shutil.rmtree(d, ignore_errors=True)
    # 31. C06 (no private localization loader) and C07 (no raw UI surface string literals).
    cases += 1
    try:
        tmp_l10n = Path(tempfile.mkdtemp(prefix="conformance_c06_c07_"))
        try:
            good_dir = tmp_l10n / "extensions" / "GoodL10n"
            good_dir.mkdir(parents=True)
            (good_dir / "main.cpp").write_text(
                '#include <filesystem>\n'
                '#include <fstream>\n'
                '#include <windows.h>\n'
                'struct Loc { const wchar_t* Get(const wchar_t*, const wchar_t*) { return L""; } };\n'
                'struct __attribute__((aligned(16))) GoodAttrBox {\n'
                '    bool filterLng(const std::filesystem::path& path) { return path.extension() == L".lng"; }\n'
                '    void openCfg() { std::filesystem::path path = "settings.json"; std::ifstream f{path}; (void)f; }\n'
                '};\n'
                'extern "C" auto isLngFilter(const std::filesystem::path& path) -> bool {\n'
                '    const wchar_t* title = L"TrailingReturnDebug";\n'
                '    (void)title;\n'
                '    return path.extension() == L".lng";\n'
                '}\n'
                'void debugOnly() {\n'
                '    const wchar_t* title = L"DebugOnly";\n'
                '    const wchar_t* filter = L"Language Files (*.lng)";\n'
                '    std::filesystem::path path = "settings.json";\n'
                '    std::ifstream cfg{path};\n'
                '    (void)title; (void)filter; (void)cfg;\n'
                '}\n'
                'void update(HWND hwnd, Loc& loc) {\n'
                '    const wchar_t* title = loc.Get(L"Main", L"Title");\n'
                '    SetWindowTextW(hwnd, title);\n'
                '}\n',
                encoding="utf-8",
            )
            v6_ok, d6_ok = eval_l10n_absent(tmp_l10n, "GoodL10n", {"source_dir": "extensions/GoodL10n"}, {})
            v7_ok, d7_ok = eval_l10n_surface_strings(tmp_l10n, "GoodL10n", {"source_dir": "extensions/GoodL10n"}, {})
            assert v6_ok == "PASS", (v6_ok, d6_ok)
            assert v7_ok == "PASS", (v7_ok, d7_ok)

            bad6_dir = tmp_l10n / "extensions" / "BadC06"
            bad6_dir.mkdir(parents=True)
            (bad6_dir / "loader.cpp").write_text(
                '#include <fstream>\n'
                '#include <windows.h>\n'
                'void scanEx(bool ready) {\n'
                '    WIN32_FIND_DATAW first, fd;\n'
                '    (void)first;\n'
                '    if (ready) {\n'
                '        HANDLE h = FindFirstFileExW(L"Language\\\\*.lng", FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, 0);\n'
                '        if (h == INVALID_HANDLE_VALUE) return;\n'
                '        FindClose(h);\n'
                '    }\n'
                '    std::ifstream in{fd.cFileName};\n'
                '}\n',
                encoding="utf-8",
            )
            v6_bad, d6_bad = eval_l10n_absent(tmp_l10n, "BadC06", {"source_dir": "extensions/BadC06"}, {})
            assert v6_bad == "FAIL" and ".lng" in d6_bad, (v6_bad, d6_bad)

            bad7_dir = tmp_l10n / "extensions" / "BadC07"
            bad7_dir.mkdir(parents=True)
            (bad7_dir / "ui.cpp").write_text(
                '#include <windows.h>\n'
                'struct Loc { const wchar_t* Get(const wchar_t*, const wchar_t*) { return L""; } };\n'
                'void show(HWND hwnd, Loc& loc, bool use_translation) {\n'
                '    const wchar_t* title = L"Settings";\n'
                '    if (use_translation) title = loc.Get(L"Main", L"Title");\n'
                '    SetWindowTextW(hwnd, title);\n'
                '}\n',
                encoding="utf-8",
            )
            v7_bad, d7_bad = eval_l10n_surface_strings(tmp_l10n, "BadC07", {"source_dir": "extensions/BadC07"}, {})
            assert v7_bad == "FAIL" and "Settings" in d7_bad, (v7_bad, d7_bad)
        finally:
            shutil.rmtree(tmp_l10n, ignore_errors=True)
    except Exception as exc:
        failures.append(f"31 (C06/C07 l10n evaluators): {exc}")

    if failures:
        for f in failures:
            print(f"conformance-check self-test FAIL: {f}")
        return 1
    print(f"conformance-check self-test: {cases} case(s) ok")
    return 0


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--self-test", action="store_true")
    ap.add_argument("--repro-check", action="store_true")
    ap.add_argument("--tidy-log", default=None)
    ap.add_argument("--tidy-result", default=None)
    ap.add_argument("--root", default=None, help="Consumer repository root carrying conformance.json (default: cwd)")
    ap.add_argument(
        "--todo-root",
        default=None,
        help="Optional Resolute repo root for live owner resolution via todo-graph.py",
    )
    ap.add_argument(
        "--cmake-arg",
        action="append",
        default=[],
        help="Repeatable CMake configure flag (-D/-U/-C/--toolchain/--preset=/-G/-A/-T) forwarded when evaluating CMakeLists.txt without a configured Release tree",
    )
    args = ap.parse_args(argv)
    if args.self_test:
        return self_test()
    root = Path(args.root).resolve() if args.root else Path.cwd().resolve()
    todo_root = Path(args.todo_root).resolve() if args.todo_root else None
    try:
        if args.repro_check:
            return repro_check(root)
        if args.cmake_arg:
            _, cli_err = _extract_cmake_configure_args(args.cmake_arg, root_res=root, is_cli_args=True)
            if cli_err:
                raise Refusal(f"invalid --cmake-arg: {cli_err}")
        return run(root, args.tidy_log, tidy_result=args.tidy_result, todo_root=todo_root, cmake_args=args.cmake_arg)
    except Refusal as exc:
        print(f"conformance: FAILED: {exc}")
        return 1


if __name__ == "__main__":
    sys.exit(main())
