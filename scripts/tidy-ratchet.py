#!/usr/bin/env python3
"""Clang-tidy one-way ratchet for Resolute-SDK (MIT-original, clean-room).

Verifies ResoluteUI_static and Lucide_static translation units listed in
build/release/compile_commands.json against todo/.tidy-baseline.
"""

from __future__ import annotations

import argparse
import concurrent.futures
import dataclasses
import difflib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

SDK_LIBRARIES = ("Lucide_static", "ResoluteUI_static")
LIBRARY_SOURCE_DIRS = {
    "Lucide_static": Path("shared") / "lucide" / "src",
    "ResoluteUI_static": Path("shared") / "resolute-ui" / "src",
}
NULL_COMMIT = "0" * 40

DIAG_PATTERN = re.compile(
    r"^(?P<path>.*?):(?P<row>\d+):(?P<col>\d+):\s+warning:\s+.*?\[(?P<rule>[A-Za-z0-9_.,-]+)\]\s*$"
)
TOTAL_LINE = re.compile(r"^count:\s*(\d+)$")
LIB_LINE = re.compile(r"^target\s+([A-Za-z0-9_.-]+):\s*(\d+)$")
WAIVER_LINE = re.compile(
    r"^#\s*Raised\s+(?P<scope>[A-Za-z0-9_.-]+)\s+(?P<prev>\d+)\s*->\s*(?P<curr>\d+)\s+on\s+(?P<when>\d{4}-\d{2}-\d{2}):\s*(?P<why>\S.*)$"
)
FATAL_DIAG = re.compile(r"clang-diagnostic-error|error: |Error while processing")
OBJ_TARGET_PATTERN = re.compile(r"(?:^|/)cmakefiles/([A-Za-z0-9_.-]+)\.dir/", re.IGNORECASE)

TRACKED_EXTS = frozenset({".h", ".hpp", ".cpp", ".cc", ".cxx", ".inl", ".cmake", ".txt", ".in", ".json"})


class GateError(Exception):
    """Raised when any ratchet invariant is violated."""


@dataclasses.dataclass(frozen=True)
class BaselineSpec:
    total: int
    libraries: dict[str, int]


@dataclasses.dataclass(frozen=True)
class Waiver:
    scope: str
    prev: int
    curr: int
    raw: str


@dataclasses.dataclass(frozen=True)
class AnalysisOutcome:
    by_library: dict[str, set[str]]
    all_findings: set[str]
    tu_count: int
    log_sha256: str | None
    log_warning: str | None


def canonical_posix(raw_path: str, repo: Path) -> str:
    unixish = raw_path.replace("\\", "/")
    try:
        candidate = Path(unixish)
        if not candidate.is_absolute():
            candidate = repo / candidate
        unixish = os.path.normpath(str(candidate)).replace("\\", "/")
    except (OSError, ValueError):
        pass
    return unixish.lower()


def load_fetchcontent_dirs(build_dir: Path) -> tuple[str, ...]:
    cache_file = build_dir / "CMakeCache.txt"
    if not cache_file.is_file():
        return ()
    found: list[str] = []
    for entry in cache_file.read_text(encoding="utf-8", errors="replace").splitlines():
        if entry.startswith("FETCHCONTENT_BASE_DIR"):
            _, _, rhs = entry.partition("=")
            cleaned = rhs.strip()
            if cleaned:
                found.append(os.path.normpath(cleaned).replace("\\", "/").lower().rstrip("/") + "/")
    return tuple(found)


def belongs_to_third_party(norm_path: str, dep_roots: tuple[str, ...]) -> bool:
    return "/_deps/" in norm_path or any(norm_path.startswith(root) for root in dep_roots)


def extract_diagnostics(text: str, repo: Path, dep_roots: tuple[str, ...] = ()) -> set[str]:
    result: set[str] = set()
    for line in text.splitlines():
        match = DIAG_PATTERN.match(line)
        if match is None:
            continue
        norm = canonical_posix(match.group("path"), repo)
        if belongs_to_third_party(norm, dep_roots):
            continue
        result.add(f"{norm}|{match.group('row')}|{match.group('col')}|{match.group('rule')}")
    return result


def discover_disk_sources(repo: Path) -> dict[str, set[str]]:
    on_disk: dict[str, set[str]] = {}
    for lib, rel_dir in LIBRARY_SOURCE_DIRS.items():
        src_dir = repo / rel_dir
        if src_dir.is_dir():
            on_disk[lib] = {
                canonical_posix(str(p), repo)
                for p in src_dir.rglob("*.cpp")
                if p.is_file()
            }
        else:
            on_disk[lib] = set()
    return on_disk


def select_library_units(
    db_file: Path,
    repo: Path,
    libraries: tuple[str, ...] = SDK_LIBRARIES,
    reconcile_disk: bool = True,
) -> dict[str, list[str]]:
    if not db_file.is_file():
        raise GateError(f"missing compile database: {db_file} (run Release build first)")
    try:
        payload = json.loads(db_file.read_text(encoding="utf-8"))
    except (OSError, ValueError) as err:
        raise GateError(f"unreadable compile database {db_file}: {err}") from err
    if not isinstance(payload, list):
        raise GateError(f"compile database {db_file} must be a JSON array")

    dep_roots = load_fetchcontent_dirs(db_file.parent)
    lookup = {name.lower(): name for name in libraries}
    selected: dict[str, list[str]] = {name: [] for name in libraries}
    seen_norm: dict[str, set[str]] = {name: set() for name in libraries}

    for item in payload:
        if not isinstance(item, dict):
            continue
        src = item.get("file", "")
        if not src or src.lower().endswith(".rc"):
            continue
        norm_src = canonical_posix(src, repo)
        if belongs_to_third_party(norm_src, dep_roots):
            continue
        obj = item.get("output", "")
        if not obj:
            cmd = item.get("command", "")
            m_obj = re.search(r"(?:^|\s)-o\s+(\"[^\"]+\"|\S+)", cmd)
            if m_obj:
                obj = m_obj.group(1).strip('"')
        m_lib = OBJ_TARGET_PATTERN.search(obj.replace("\\", "/"))
        if m_lib is None:
            continue
        lib_name = lookup.get(m_lib.group(1).lower())
        if lib_name is None:
            continue
        if norm_src not in seen_norm[lib_name]:
            seen_norm[lib_name].add(norm_src)
            selected[lib_name].append(src)

    empty = [lib for lib in libraries if not selected[lib]]
    if empty:
        raise GateError(
            f"compile database {db_file} contains zero translation units for: {', '.join(empty)}"
        )

    if reconcile_disk:
        disk = discover_disk_sources(repo)
        missing_by_lib: list[str] = []
        for lib in libraries:
            expected_files = disk.get(lib, set())
            missing = sorted(expected_files - seen_norm[lib])
            if missing:
                missing_by_lib.append(f"{lib} missing {len(missing)} source(s): {', '.join(missing[:5])}")
        if missing_by_lib:
            raise GateError(
                "stale compile database (rebuild Release before running ratchet): "
                + "; ".join(missing_by_lib)
            )

    return selected


def read_baseline(content: str, libraries: tuple[str, ...] | None = SDK_LIBRARIES) -> BaselineSpec:
    total_val: int | None = None
    lib_vals: dict[str, int] = {}
    for line_no, raw in enumerate(content.splitlines(), start=1):
        stripped = raw.strip()
        if not stripped or stripped.startswith("#"):
            continue
        m_tot = TOTAL_LINE.match(stripped)
        if m_tot:
            if total_val is not None:
                raise GateError(f"baseline line {line_no}: repeated count directive")
            total_val = int(m_tot.group(1))
            continue
        m_lib = LIB_LINE.match(stripped)
        if m_lib:
            lib_name = m_lib.group(1)
            if lib_name in lib_vals:
                raise GateError(f"baseline line {line_no}: repeated target '{lib_name}'")
            if libraries is not None and lib_name not in libraries:
                raise GateError(f"baseline line {line_no}: unexpected target '{lib_name}'")
            lib_vals[lib_name] = int(m_lib.group(2))
            continue
        raise GateError(f"baseline line {line_no}: invalid syntax {stripped!r}")

    if total_val is None:
        raise GateError("baseline missing required 'count: <n>' directive")
    if libraries is not None:
        absent = [name for name in libraries if name not in lib_vals]
        if absent:
            raise GateError(f"baseline missing target directive(s): {', '.join(absent)}")
        if total_val > sum(lib_vals.values()):
            raise GateError(
                f"baseline count {total_val} cannot exceed sum of targets {sum(lib_vals.values())}"
            )
    return BaselineSpec(total=total_val, libraries=lib_vals)


def collect_waivers(content: str) -> list[Waiver]:
    waivers: list[Waiver] = []
    for raw in content.splitlines():
        stripped = raw.strip()
        m = WAIVER_LINE.match(stripped)
        if m:
            waivers.append(
                Waiver(
                    scope=m.group("scope"),
                    prev=int(m.group("prev")),
                    curr=int(m.group("curr")),
                    raw=stripped,
                )
            )
    return waivers


def verify_no_unauthorized_raise(
    current_content: str,
    previous_content: str | None,
    libraries: tuple[str, ...] = SDK_LIBRARIES,
) -> list[str]:
    if previous_content is None:
        raise GateError("no reference baseline available; raise check fails closed")
    prior = read_baseline(previous_content, libraries=None)
    current = read_baseline(current_content, libraries=libraries)
    prior_waivers = {w.raw for w in collect_waivers(previous_content)}
    added_waivers = [w for w in collect_waivers(current_content) if w.raw not in prior_waivers]

    def match_waiver(scope: str, old_v: int, new_v: int) -> str | None:
        for w in added_waivers:
            if w.scope == scope and w.prev == old_v and w.curr == new_v:
                return w.raw
        return None

    approved: list[str] = []
    checks: list[tuple[str, int, int]] = [("total", prior.total, current.total)]
    for lib in libraries:
        old_lib = prior.libraries.get(lib, 0 if prior.libraries else None)
        if old_lib is not None:
            checks.append((lib, old_lib, current.libraries[lib]))

    for scope, old_v, new_v in checks:
        if new_v > old_v:
            waiver = match_waiver(scope, old_v, new_v)
            if waiver is None:
                label = "total" if scope == "total" else f"target '{scope}'"
                raise GateError(
                    f"unauthorized baseline raise for {label}: {old_v} -> {new_v} "
                    f"(add '# Raised {scope} {old_v} -> {new_v} on <YYYY-MM-DD>: <reason>')"
                )
            approved.append(waiver)
    return approved


def lower_baseline_text(
    current_content: str,
    new_total: int,
    new_libs: dict[str, int],
    previous_content: str | None = None,
) -> str:
    prior_waivers = {w.raw for w in collect_waivers(previous_content)} if previous_content else set()
    spec = read_baseline(current_content, libraries=None)
    transitions: dict[str, tuple[int, int]] = {"total": (spec.total, new_total)}
    for lib, old_v in spec.libraries.items():
        if lib in new_libs:
            transitions[lib] = (old_v, new_libs[lib])

    rebuilt: list[str] = []
    for raw in current_content.splitlines():
        stripped = raw.strip()
        if TOTAL_LINE.match(stripped):
            rebuilt.append(f"count: {new_total}")
            continue
        m_lib = LIB_LINE.match(stripped)
        if m_lib:
            lib = m_lib.group(1)
            rebuilt.append(f"target {lib}: {new_libs[lib]}")
            continue
        m_w = WAIVER_LINE.match(stripped)
        if m_w and previous_content is not None and stripped not in prior_waivers:
            scope = m_w.group("scope")
            if scope in transitions:
                old_ceil, measured = transitions[scope]
                if int(m_w.group("curr")) == old_ceil and measured < old_ceil:
                    lead = len(raw) - len(raw.lstrip())
                    s_idx, e_idx = m_w.span("curr")
                    raw = raw[: lead + s_idx] + str(measured) + raw[lead + e_idx :]
        rebuilt.append(raw)
    return "\n".join(rebuilt) + "\n"


def atomic_replace_text(dest: Path, text: str) -> None:
    tmp_path: Path | None = None
    try:
        dest.parent.mkdir(parents=True, exist_ok=True)
        fd, name = tempfile.mkstemp(dir=dest.parent, prefix=f".{dest.name}.", suffix=".tmp")
        tmp_path = Path(name)
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(text)
        os.replace(tmp_path, dest)
    except OSError as err:
        if tmp_path is not None:
            tmp_path.unlink(missing_ok=True)
        raise GateError(f"failed writing {dest}: {err}") from err
    try:
        actual = dest.read_text(encoding="utf-8")
    except OSError as err:
        raise GateError(f"failed reading back {dest}: {err}") from err
    if actual != text:
        raise GateError(f"read-back verification mismatch for {dest}")


def run_git(repo: Path, *args: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", *args],
        cwd=repo,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def fetch_reference_baseline(
    repo: Path,
    base_arg: str | None,
    allow_initial: bool = False,
) -> tuple[str, str | None, bool]:
    """Resolve (ref_name, baseline_text_or_None, is_first_introduction).

    Allows initial introduction ONLY when --allow-initial-baseline is passed
    AND todo/.tidy-baseline has never existed in the reference revision's git
    history. Deleting and reintroducing the baseline is always refused.
    """
    ref = None if (base_arg is None or base_arg == NULL_COMMIT) else base_arg
    if ref is None:
        head_res = run_git(repo, "rev-parse", "--verify", "HEAD^{commit}")
        if head_res.returncode != 0:
            raise GateError("cannot resolve HEAD commit; raise check fails closed")
        origin_res = run_git(repo, "rev-parse", "--verify", "origin/main^{commit}")
        if origin_res.returncode == 0 and origin_res.stdout.strip() != head_res.stdout.strip():
            ref = "origin/main"
        else:
            ref = "HEAD"

    check_ref = run_git(repo, "rev-parse", "--verify", f"{ref}^{{commit}}")
    if check_ref.returncode != 0:
        raise GateError(f"invalid --base revision '{ref}'; raise check fails closed")

    blob = run_git(repo, "show", f"{ref}:todo/.tidy-baseline")
    if blob.returncode == 0:
        return ref, blob.stdout, False

    prior_commits = run_git(repo, "rev-list", "-n", "1", ref, "--", "todo/.tidy-baseline")
    if prior_commits.returncode != 0:
        raise GateError(f"cannot inspect baseline history at '{ref}'; raise check fails closed")
    if prior_commits.stdout.strip():
        raise GateError(
            f"todo/.tidy-baseline was previously committed at {prior_commits.stdout.strip()[:12]} "
            f"before '{ref}'; deleting and reintroducing the baseline is refused"
        )
    if not allow_initial:
        raise GateError(
            f"reference revision '{ref}' has no todo/.tidy-baseline; pass --allow-initial-baseline "
            "to explicitly opt in to first-time baseline introduction"
        )
    return ref, None, True


def compute_tree_digest(repo: Path, db_file: Path, baseline_file: Path) -> str:
    files: list[Path] = []
    for folder in ("shared", "cmake"):
        root_dir = repo / folder
        if not root_dir.is_dir():
            continue
        for p in root_dir.rglob("*"):
            if p.is_file() and "build" not in p.parts:
                if p.suffix.lower() in TRACKED_EXTS or p.name in (".clang-tidy", "CMakeLists.txt"):
                    files.append(p)
    for single in (
        repo / "CMakeLists.txt",
        repo / "CMakePresets.json",
        repo / ".clang-tidy",
        db_file,
        db_file.parent / "CMakeCache.txt",
        baseline_file,
    ):
        if single.is_file():
            files.append(single)

    digest = hashlib.sha256()
    for path in sorted(set(files)):
        try:
            label = path.relative_to(repo).as_posix()
        except ValueError:
            label = path.as_posix()
        digest.update(label.encode("utf-8"))
        digest.update(b"\0")
        digest.update(hashlib.sha256(path.read_bytes()).digest())
    return digest.hexdigest()


def worker_count() -> int:
    raw = os.environ.get("RESOLUTE_TIDY_JOBS", "").strip()
    if raw.isdigit() and int(raw) >= 1:
        return int(raw)
    return max(1, min(4, os.cpu_count() or 1))


def execute_clang_tidy(
    repo: Path,
    tidy_exe: Path,
    db_file: Path,
    units_by_lib: dict[str, list[str]],
    log_file: Path | None,
) -> AnalysisOutcome:
    if not tidy_exe.is_file():
        raise GateError(f"clang-tidy executable missing: {tidy_exe}")

    dep_roots = load_fetchcontent_dirs(db_file.parent)
    by_lib: dict[str, set[str]] = {}
    combined: set[str] = set()
    tu_total = 0

    log_tmp: Path | None = None
    log_handle = None
    log_hasher = hashlib.sha256()
    log_warning: str | None = None

    if log_file is not None:
        try:
            log_file.parent.mkdir(parents=True, exist_ok=True)
            fd, tmp_name = tempfile.mkstemp(dir=log_file.parent, prefix=f".{log_file.name}.", suffix=".tmp")
            log_tmp = Path(tmp_name)
            log_handle = os.fdopen(fd, "w", encoding="utf-8", newline="\n")
        except OSError as err:
            log_warning = str(err)
            log_handle = None
            if log_tmp is not None:
                log_tmp.unlink(missing_ok=True)
                log_tmp = None

    def append_log(chunk: str) -> None:
        nonlocal log_warning
        if log_handle is None:
            return
        try:
            log_handle.write(chunk)
            log_hasher.update(chunk.encode("utf-8"))
        except OSError as err:
            log_warning = str(err)

    def finalize_log() -> tuple[str | None, str | None]:
        nonlocal log_handle, log_tmp, log_warning
        if log_file is None:
            return None, None
        if log_handle is not None:
            try:
                log_handle.close()
            except OSError as err:
                log_warning = str(err)
            finally:
                log_handle = None
        if log_tmp is not None and log_warning is None:
            try:
                os.replace(log_tmp, log_file)
                log_tmp = None
                return log_hasher.hexdigest(), None
            except OSError as err:
                log_warning = str(err)
        if log_tmp is not None:
            log_tmp.unlink(missing_ok=True)
            log_tmp = None
        return None, log_warning

    try:
        for lib in sorted(units_by_lib):
            lib_findings: set[str] = set()
            units = units_by_lib[lib]

            config_args: list[str] = []
            if not (repo / ".clang-tidy").is_file():
                sdk_tidy_cfg = Path(__file__).resolve().parent.parent / ".clang-tidy"
                if sdk_tidy_cfg.is_file():
                    config_args = [f"--config-file={sdk_tidy_cfg}"]

            def invoke(tu: str) -> subprocess.CompletedProcess[str]:
                return subprocess.run(
                    [str(tidy_exe), "-p", str(db_file.parent), *config_args, "--quiet", tu],
                    cwd=repo,
                    capture_output=True,
                    text=True,
                    encoding="utf-8",
                    errors="replace",
                )

            with concurrent.futures.ThreadPoolExecutor(max_workers=worker_count()) as pool:
                for tu, proc in zip(units, pool.map(invoke, units)):
                    tu_total += 1
                    output = (proc.stdout or "") + (proc.stderr or "")
                    append_log(f"=== [{lib}] {tu} ===\n{output}")
                    if proc.returncode != 0 or FATAL_DIAG.search(output):
                        _, err_note = finalize_log()
                        where = f"diagnostics in {log_file}" if (log_file and err_note is None) else f"log error: {err_note}"
                        reason = f"exited {proc.returncode}" if proc.returncode != 0 else "reported error diagnostic"
                        raise GateError(f"target '{lib}': clang-tidy {reason} on {tu} ({where})")
                    lib_findings |= extract_diagnostics(output, repo, dep_roots)

            by_lib[lib] = lib_findings
            combined |= lib_findings
    except Exception:
        finalize_log()
        raise

    log_sha, final_warn = finalize_log()
    return AnalysisOutcome(
        by_library=by_lib,
        all_findings=combined,
        tu_count=tu_total,
        log_sha256=log_sha,
        log_warning=final_warn,
    )


def running_in_ci() -> bool:
    return os.environ.get("CI", "").strip().lower() in ("1", "true", "yes")


CONSUMER_INPUT_SUFFIXES = frozenset({
    ".h", ".hpp", ".hh", ".c", ".cc", ".cpp", ".cxx", ".inl", ".rc", ".rc2",
    ".manifest", ".cmake", ".in", ".json",
})


def input_manifest(repo: Path) -> str:
    """SHA-256 over consumer build inputs, shared with conformance-check.py C24."""
    entries: list[Path] = []
    for base_name in (
        "src", "shared", "sdk/shared", "sdk/cmake", "sdk/tests",
        "extensions", "cmake", "tests", "resources",
    ):
        base = repo / base_name
        if not base.is_dir():
            continue
        for f in sorted(p for p in base.rglob("*") if p.is_file()):
            if "build" in f.parts:
                continue
            if f.suffix.lower() in CONSUMER_INPUT_SUFFIXES or f.name in (
                ".clang-tidy", "CMakeLists.txt", "CMakePresets.json",
            ):
                entries.append(f)
    for extra in (
        repo / "CMakeLists.txt",
        repo / ".clang-tidy",
        repo / "CMakePresets.json",
        repo / "sdk" / ".clang-tidy",
    ):
        if extra.is_file():
            entries.append(extra)
    h = hashlib.sha256()
    for f in sorted(set(entries)):
        h.update(f.relative_to(repo).as_posix().encode("utf-8"))
        h.update(b"\0")
        h.update(hashlib.sha256(f.read_bytes()).hexdigest().encode("ascii"))
        h.update(b"\n")
    return h.hexdigest()


def _load_consumer_manifest(repo: Path) -> dict | None:
    cfg_path = repo / "conformance.json"
    if not cfg_path.is_file():
        return None
    lib_dir = Path(__file__).resolve().parent / "lib"
    if lib_dir.is_dir() and str(lib_dir) not in sys.path:
        sys.path.insert(0, str(lib_dir))
    import conformance_config as _cc

    try:
        return _cc.load_conformance_config(repo)
    except _cc.ConfigError as exc:
        raise GateError(str(exc)) from None


def execute_ratchet(
    repo: Path,
    tidy_exe: Path,
    db_file: Path,
    base_arg: str | None,
    log_file: Path | None,
    result_file: Path | None = None,
    check_only: bool = False,
    allow_initial: bool = False,
    print_counts: bool = False,
    reconcile_disk: bool = True,
) -> int:
    consumer_cfg = _load_consumer_manifest(repo)
    if consumer_cfg is not None:
        tools = consumer_cfg["tools"]
        active_libs = tuple(sorted({
            t["tidy_target"] for t in tools.values() if t.get("tidy_target") is not None
        }))
        if not active_libs:
            raise GateError("conformance.json declares no non-null tidy_target for clang-tidy ratchet")
        reconcile_disk = False
    else:
        tools = None
        active_libs = SDK_LIBRARIES

    units_by_lib = select_library_units(db_file, repo, active_libs, reconcile_disk=reconcile_disk)

    if print_counts:
        outcome = execute_clang_tidy(repo, tidy_exe, db_file, units_by_lib, log_file)
        print(f"count: {len(outcome.all_findings)}")
        for lib in active_libs:
            print(f"target {lib}: {len(outcome.by_library[lib])}")
        print(f"# analysed {outcome.tu_count} TU(s)")
        return 0

    baseline_file = repo / "todo" / ".tidy-baseline"
    if not baseline_file.is_file():
        raise GateError("todo/.tidy-baseline is missing")
    baseline_before_bytes = baseline_file.read_bytes()
    current_text = baseline_before_bytes.decode("utf-8")
    spec = read_baseline(current_text, active_libs)

    ref_name, prior_text, is_first = fetch_reference_baseline(repo, base_arg, allow_initial=allow_initial)
    if is_first:
        print(f"tidy-ratchet: initial baseline introduction (no prior todo/.tidy-baseline in {ref_name} history)")
    else:
        for waiver in verify_no_unauthorized_raise(current_text, prior_text, active_libs):
            print(f"tidy-ratchet: authorized raise vs {ref_name}: {waiver}")

    digest_before = input_manifest(repo) if consumer_cfg is not None else compute_tree_digest(repo, db_file, baseline_file)
    outcome = execute_clang_tidy(repo, tidy_exe, db_file, units_by_lib, log_file)
    digest_after = input_manifest(repo) if consumer_cfg is not None else compute_tree_digest(repo, db_file, baseline_file)
    if digest_after != digest_before or baseline_file.read_bytes() != baseline_before_bytes:
        raise GateError("inputs or todo/.tidy-baseline changed during analysis; rerun gate")

    if outcome.log_warning and log_file is not None:
        print(f"tidy-ratchet: warning: could not write {log_file} ({outcome.log_warning})")

    measured_libs = {lib: len(outcome.by_library[lib]) for lib in active_libs}
    measured_total = len(outcome.all_findings)

    failures: list[str] = []
    if measured_total > spec.total:
        failures.append(f"total {measured_total} exceeds baseline {spec.total}")
    for lib in active_libs:
        if measured_libs[lib] > spec.libraries[lib]:
            items = sorted(outcome.by_library[lib])
            preview = "\n".join(items[:20])
            if len(items) > 20:
                preview += f"\n... ({len(items) - 20} more in log)"
            failures.append(
                f"target '{lib}' {measured_libs[lib]} exceeds baseline {spec.libraries[lib]}:\n{preview}"
            )
    if failures:
        brief = "; ".join(part.splitlines()[0].rstrip(":") for part in failures)
        raise GateError("\n".join(failures) + f"\nsummary: {brief}")

    lowered = measured_total < spec.total or any(
        measured_libs[lib] < spec.libraries[lib] for lib in active_libs
    )
    if lowered:
        updated_text = lower_baseline_text(current_text, measured_total, measured_libs, prior_text)
        if check_only or running_in_ci():
            patch = "".join(
                difflib.unified_diff(
                    current_text.splitlines(keepends=True),
                    updated_text.splitlines(keepends=True),
                    fromfile="todo/.tidy-baseline (committed)",
                    tofile="todo/.tidy-baseline (measured)",
                )
            )
            raise GateError(
                f"baseline decreased in check-only/CI mode (total {spec.total} -> {measured_total}); "
                f"run 'python scripts/tidy-ratchet.py' locally and commit todo/.tidy-baseline:\n{patch}"
            )
        if baseline_file.read_bytes() != baseline_before_bytes:
            raise GateError("todo/.tidy-baseline changed concurrently before rewrite; rerun gate")
        atomic_replace_text(baseline_file, updated_text)
        print(
            f"tidy-ratchet: REWRITTEN DOWN total {spec.total} -> {measured_total}, "
            + ", ".join(f"{lib} {spec.libraries[lib]} -> {measured_libs[lib]}" for lib in active_libs)
            + "; commit todo/.tidy-baseline"
        )
        spec = BaselineSpec(total=measured_total, libraries=dict(measured_libs))

    if result_file is not None:
        summary_doc: dict[str, object] = {
            "count": measured_total,
            "targets": measured_libs,
            "baseline_count": spec.total,
            "baseline_targets": spec.libraries,
            "tus": outcome.tu_count,
            "inputs_sha256": digest_before,
            "baseline_sha256": hashlib.sha256(baseline_file.read_bytes()).hexdigest(),
            "log_sha256": outcome.log_sha256,
        }
        if consumer_cfg is not None and tools is not None:
            artifacts: dict[str, str] = {}
            for tspec in tools.values():
                exe_rel = tspec["exe"]
                exe_p = repo / exe_rel
                if exe_p.is_file():
                    artifacts[exe_rel] = hashlib.sha256(exe_p.read_bytes()).hexdigest()
            try:
                db_rel = db_file.resolve().relative_to(repo.resolve()).as_posix()
            except ValueError:
                db_rel = db_file.as_posix()
            summary_doc.update({
                "artifacts": artifacts,
                "build_inputs_sha256": digest_before,
                "build_config": "Release",
                "build_targets": sorted({tspec["target"] for tspec in tools.values()}),
                "compile_dbs": {
                    db_rel: hashlib.sha256(db_file.read_bytes()).hexdigest(),
                },
            })
        atomic_replace_text(result_file, json.dumps(summary_doc, indent=2) + "\n")

    print(
        f"tidy-ratchet: {measured_total} finding(s), baseline {spec.total}, "
        + ", ".join(f"{lib} {measured_libs[lib]}/{spec.libraries[lib]}" for lib in active_libs)
        + f", over {outcome.tu_count} TU(s)"
    )
    return 0


def run_self_tests() -> int:
    errors: list[str] = []
    ran = 0
    temp_roots: list[Path] = []

    def make_temp() -> Path:
        p = Path(tempfile.mkdtemp(prefix="sdk-tidy-test-"))
        temp_roots.append(p)
        return p

    def check(label: str, fn) -> None:
        nonlocal ran
        ran += 1
        try:
            fn()
        except Exception as err:
            errors.append(f"{label}: {err}")

    def expect_error(fn, substring: str) -> None:
        try:
            fn()
        except GateError as err:
            assert substring in str(err), f"missing {substring!r} in: {err}"
            return
        raise AssertionError(f"expected GateError containing {substring!r}")

    def init_repo(path: Path) -> dict[str, str]:
        env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1")
        for cmd in (
            ["git", "init", "-q", "-b", "main"],
            ["git", "config", "user.email", "test@example.invalid"],
            ["git", "config", "user.name", "tester"],
        ):
            subprocess.run(cmd, cwd=path, check=True, capture_output=True, env=env)
        return env

    def commit_all(path: Path, env: dict[str, str], msg: str) -> str:
        subprocess.run(["git", "add", "-A"], cwd=path, check=True, capture_output=True, env=env)
        subprocess.run(["git", "commit", "-qm", msg], cwd=path, check=True, capture_output=True, env=env)
        return subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=path, text=True, env=env).strip()

    fake_repo = Path("C:/sdk")
    sample = "count: 5\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 4\n"

    def case_extract():
        raw = "\n".join([
            "C:/sdk/shared/resolute-ui/src/a.cpp:1:2: warning: m [bugprone-use-after-move]",
            "C:/SDK/shared/resolute-ui/src/../src/a.cpp:1:2: warning: m [bugprone-use-after-move]",
            "C:/sdk/shared/lucide/src/lucide.cpp:9:3: warning: m [clang-analyzer-security.ArrayBound]",
            "C:/sdk/build/_deps/lunasvg/x.h:1:1: warning: m [bugprone-foo]",
            "C:/sdk/build/deps/release/lunasvg-src/x.h:1:1: warning: m [bugprone-foo]",
        ])
        got = extract_diagnostics(raw, fake_repo, ("c:/sdk/build/deps/release/",))
        assert len(got) == 2, got

    check("diagnostic dedup and third-party filtering", case_extract)

    def case_db_reconciliation():
        tmp = make_temp()
        ui_dir = tmp / "shared" / "resolute-ui" / "src"
        lu_dir = tmp / "shared" / "lucide" / "src"
        ui_dir.mkdir(parents=True)
        lu_dir.mkdir(parents=True)
        f1 = ui_dir / "a.cpp"
        f2 = ui_dir / "b.cpp"
        fl = lu_dir / "lucide.cpp"
        for f in (f1, f2, fl):
            f.write_text("int x = 0;\n", encoding="utf-8")
        db_dir = tmp / "build" / "release"
        db_dir.mkdir(parents=True)
        db = db_dir / "compile_commands.json"
        # Missing b.cpp -> stale compile database must be refused!
        db.write_text(json.dumps([
            {"file": str(f1), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/a.cpp.obj"},
            {"file": str(fl), "output": "shared/lucide/CMakeFiles/Lucide_static.dir/lucide.cpp.obj"},
        ]), encoding="utf-8")
        expect_error(lambda: select_library_units(db, tmp), "stale compile database")

        # Complete DB passes.
        db.write_text(json.dumps([
            {"file": str(f1), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/a.cpp.obj"},
            {"file": str(f2), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/b.cpp.obj"},
            {"file": str(fl), "output": "shared/lucide/CMakeFiles/Lucide_static.dir/lucide.cpp.obj"},
        ]), encoding="utf-8")
        mapped = select_library_units(db, tmp)
        assert len(mapped["ResoluteUI_static"]) == 2 and len(mapped["Lucide_static"]) == 1

        # Missing Lucide_static refused.
        db.write_text(json.dumps([
            {"file": str(f1), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/a.cpp.obj"},
            {"file": str(f2), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/b.cpp.obj"},
        ]), encoding="utf-8")
        expect_error(lambda: select_library_units(db, tmp), "Lucide_static")

    check("compile database target and disk source reconciliation", case_db_reconciliation)

    check("baseline grammar valid", lambda: read_baseline(sample))
    check("repeated count refused", lambda: expect_error(lambda: read_baseline(sample + "count: 5\n"), "repeated count"))
    check("missing target refused", lambda: expect_error(lambda: read_baseline("count: 1\ntarget ResoluteUI_static: 1\n"), "Lucide_static"))
    check("unexpected target refused", lambda: expect_error(lambda: read_baseline(sample + "target Extra: 0\n"), "unexpected target"))
    check("count > sum refused", lambda: expect_error(lambda: read_baseline("count: 8\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 4\n"), "cannot exceed sum"))

    check(
        "unauthorized total raise refused",
        lambda: expect_error(
            lambda: verify_no_unauthorized_raise("count: 6\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 5\n", sample),
            "unauthorized baseline raise for total: 5 -> 6",
        ),
    )
    check(
        "offset target raise refused",
        lambda: expect_error(
            lambda: verify_no_unauthorized_raise("count: 5\ntarget Lucide_static: 2\ntarget ResoluteUI_static: 3\n", sample),
            "unauthorized baseline raise for target 'Lucide_static': 1 -> 2",
        ),
    )

    def case_git_history_and_initial():
        tmp = make_temp()
        env = init_repo(tmp)
        (tmp / "todo").mkdir()
        (tmp / "README.md").write_text("seed\n", encoding="utf-8")
        c0 = commit_all(tmp, env, "seed")
        subprocess.run(["git", "update-ref", "refs/remotes/origin/main", c0], cwd=tmp, check=True, env=env)

        # Initial baseline committed locally ahead of origin/main: requires explicit --allow-initial-baseline!
        bl = tmp / "todo" / ".tidy-baseline"
        bl.write_text(sample, encoding="utf-8")
        c1 = commit_all(tmp, env, "initial baseline")
        expect_error(lambda: fetch_reference_baseline(tmp, None, allow_initial=False), "--allow-initial-baseline")
        ref, text, is_first = fetch_reference_baseline(tmp, None, allow_initial=True)
        assert ref == "origin/main" and text is None and is_first

        # Direct push raise caught via before SHA even when origin/main == HEAD.
        bl.write_text("count: 6\ntarget Lucide_static: 2\ntarget ResoluteUI_static: 4\n", encoding="utf-8")
        c2 = commit_all(tmp, env, "direct push raise")
        subprocess.run(["git", "update-ref", "refs/remotes/origin/main", c2], cwd=tmp, check=True, env=env)
        _, base_txt, is_first2 = fetch_reference_baseline(tmp, c1)
        assert not is_first2 and base_txt is not None
        expect_error(lambda: verify_no_unauthorized_raise(bl.read_text(encoding="utf-8"), base_txt), "5 -> 6")

        # Delete and reintroduce refused!
        bl.unlink()
        c3 = commit_all(tmp, env, "delete baseline")
        bl.write_text("count: 9\ntarget Lucide_static: 5\ntarget ResoluteUI_static: 4\n", encoding="utf-8")
        commit_all(tmp, env, "reintroduce")
        expect_error(lambda: fetch_reference_baseline(tmp, c3), "deleting and reintroducing")
        expect_error(lambda: fetch_reference_baseline(tmp, "refs/heads/nonexistent"), "invalid --base")

    check("initial introduction, direct-push raise, and delete+reintroduce", case_git_history_and_initial)

    def case_end_to_end():
        tmp = make_temp()
        env = init_repo(tmp)
        (tmp / "todo").mkdir()
        ui_cpp = tmp / "shared" / "resolute-ui" / "src" / "theme.cpp"
        lu_cpp = tmp / "shared" / "lucide" / "src" / "lucide.cpp"
        ui_cpp.parent.mkdir(parents=True)
        lu_cpp.parent.mkdir(parents=True)
        ui_cpp.write_text("int a = 0;\n", encoding="utf-8")
        lu_cpp.write_text("int b = 0;\n", encoding="utf-8")
        db_dir = tmp / "build" / "release"
        db_dir.mkdir(parents=True)
        db = db_dir / "compile_commands.json"
        db.write_text(json.dumps([
            {"file": str(ui_cpp), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/theme.cpp.obj"},
            {"file": str(lu_cpp), "output": "shared/lucide/CMakeFiles/Lucide_static.dir/lucide.cpp.obj"},
        ]), encoding="utf-8")
        bl = tmp / "todo" / ".tidy-baseline"
        bl.write_text("count: 2\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 1\n", encoding="utf-8")
        c1 = commit_all(tmp, env, "baseline 2")

        findings = {
            "Lucide_static": {"lu|1|1|bugprone-use-after-move"},
            "ResoluteUI_static": {"ui|1|1|concurrency-mt-unsafe"},
        }
        real_exec = globals()["execute_clang_tidy"]

        def stub_exec(r, exe, dbf, ubl, lf):
            all_f = set().union(*findings.values())
            return AnalysisOutcome({k: set(v) for k, v in findings.items()}, all_f, 2, "abc", None)

        globals()["execute_clang_tidy"] = stub_exec
        try:
            assert execute_ratchet(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=True) == 0

            # CI check-only refuses uncommitted decrease without modifying file.
            findings["Lucide_static"] = set()
            snap = bl.read_bytes()
            expect_error(
                lambda: execute_ratchet(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=True),
                "check-only/CI mode",
            )
            assert bl.read_bytes() == snap

            # Concurrent baseline comment edit during analysis is refused and preserved!
            def concurrent_edit_exec(r, exe, dbf, ubl, lf):
                bl.write_text("# concurrent comment\n" + bl.read_text(encoding="utf-8"), encoding="utf-8")
                return AnalysisOutcome({"Lucide_static": set(), "ResoluteUI_static": {"ui|1|1|concurrency-mt-unsafe"}}, {"ui|1|1|concurrency-mt-unsafe"}, 2, "abc", None)

            globals()["execute_clang_tidy"] = concurrent_edit_exec
            old_ci = os.environ.pop("CI", None)
            try:
                expect_error(
                    lambda: execute_ratchet(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=False),
                    "changed during analysis",
                )
                assert "# concurrent comment" in bl.read_text(encoding="utf-8")
            finally:
                if old_ci is not None:
                    os.environ["CI"] = old_ci

            # Local rewrite lowers baseline cleanly.
            globals()["execute_clang_tidy"] = stub_exec
            old_ci = os.environ.pop("CI", None)
            try:
                assert execute_ratchet(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=False) == 0
            finally:
                if old_ci is not None:
                    os.environ["CI"] = old_ci
            assert "count: 1" in bl.read_text(encoding="utf-8")
            assert "target Lucide_static: 0" in bl.read_text(encoding="utf-8")

            c2 = commit_all(tmp, env, "lower baseline")
            assert execute_ratchet(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=True) == 0

            # Reintroducing finding fails.
            findings["Lucide_static"] = {"lu|1|1|bugprone-use-after-move"}
            expect_error(
                lambda: execute_ratchet(tmp, Path(sys.executable), db, c2, tmp / "t.log", check_only=True),
                "target 'Lucide_static' 1 exceeds baseline 0",
            )

            # Analyzer failure writes log and preserves baseline.
            globals()["execute_clang_tidy"] = real_exec
            err_log = tmp / "err.log"
            snap2 = bl.read_bytes()
            expect_error(
                lambda: execute_ratchet(tmp, Path(sys.executable), db, c2, err_log, check_only=False),
                "clang-tidy exited",
            )
            assert err_log.is_file() and err_log.read_text(encoding="utf-8").strip()
            assert bl.read_bytes() == snap2
        finally:
            globals()["execute_clang_tidy"] = real_exec

    check("CI check-only, concurrent edit protection, rewrite, reintroduce, and failure", case_end_to_end)

    for d in temp_roots:
        shutil.rmtree(d, ignore_errors=True)

    if errors:
        for e in errors:
            print(f"FAIL: {e}", file=sys.stderr)
        print(f"tidy-ratchet self-test: {len(errors)} of {ran} failed", file=sys.stderr)
        return 1
    print(f"tidy-ratchet self-test: {ran} of {ran} passed")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Clang-tidy one-way ratchet for Resolute-SDK")
    parser.add_argument("--root", default=None, help="Repository root override")
    parser.add_argument("--clang-tidy", default=None, help="Path to clang-tidy.exe")
    parser.add_argument("--compile-db", default=None, help="Path to compile_commands.json")
    parser.add_argument("--base", default=None, help="Git base revision for raise guard")
    parser.add_argument("--log", default=None, help="Path to stream full clang-tidy diagnostics")
    parser.add_argument("--result-json", default=None, help="Path to write JSON summary")
    parser.add_argument("--check-only", action="store_true", help="Refuse uncommitted baseline decreases")
    parser.add_argument("--allow-initial-baseline", action="store_true", help="Explicit opt-in for initial baseline introduction when absent from base history")
    parser.add_argument("--print-counts", action="store_true", help="Measure and print counts only")
    parser.add_argument("--self-test", action="store_true", help="Run built-in self-test suite")
    args = parser.parse_args()

    if args.self_test:
        return run_self_tests()

    repo = Path(args.root).resolve() if args.root else Path(__file__).resolve().parents[1]
    tidy_exe = Path(args.clang_tidy) if args.clang_tidy else repo / "reskit" / "llvm-mingw" / "bin" / "clang-tidy.exe"
    db_file = Path(args.compile_db) if args.compile_db else repo / "build" / "release" / "compile_commands.json"
    log_file = Path(args.log) if args.log else None
    result_file = Path(args.result_json) if args.result_json else None

    try:
        return execute_ratchet(
            repo=repo,
            tidy_exe=tidy_exe,
            db_file=db_file,
            base_arg=args.base,
            log_file=log_file,
            result_file=result_file,
            check_only=args.check_only,
            allow_initial=args.allow_initial_baseline,
            print_counts=args.print_counts,
        )
    except GateError as err:
        print(f"tidy-ratchet: REFUSED: {err}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
