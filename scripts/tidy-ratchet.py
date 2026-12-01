#!/usr/bin/env python3
"""MIT-original one-way clang-tidy ratchet for Resolute-SDK (D00 T01 s4).

Analyses ResoluteUI_static and Lucide_static translation units from
build/release/compile_commands.json using the pinned clang-tidy and .clang-tidy,
deduplicates findings by (normalised_file, line, col, check) excluding
FetchContent dependencies, enforces a fail-closed raise guard against a trusted
git base revision, refuses uncommitted decreases in CI / --check-only mode, and
rewrites todo/.tidy-baseline down atomically on local drops.
"""

from __future__ import annotations

import argparse
import difflib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

EXPECTED_TARGETS = ("Lucide_static", "ResoluteUI_static")
ZERO_SHA = "0" * 40

FINDING_RE = re.compile(
    r"^(?P<file>.*?):(?P<line>\d+):(?P<col>\d+):\s+warning:\s+.*?\[(?P<check>[A-Za-z0-9_.,-]+)\]\s*$"
)
COUNT_RE = re.compile(r"^count:\s*(\d+)$")
TARGET_RE = re.compile(r"^target\s+([A-Za-z0-9_.-]+):\s*(\d+)$")
RAISED_RE = re.compile(
    r"^#\s*Raised\s+(?P<target>[A-Za-z0-9_.-]+)\s+(?P<old>\d+)\s*->\s*(?P<new>\d+)\s+on\s+(?P<date>\d{4}-\d{2}-\d{2}):\s*(?P<reason>\S.*)$"
)
ERROR_RE = re.compile(r"clang-diagnostic-error|error: |Error while processing")
TARGET_DIR_RE = re.compile(r"(?:^|/)cmakefiles/([A-Za-z0-9_.-]+)\.dir/", re.IGNORECASE)

INPUT_SUFFIXES = {
    ".h", ".hpp", ".cpp", ".cc", ".cxx", ".inl", ".cmake", ".txt", ".in", ".json",
}


class Refusal(Exception):
    """Named gate refusal."""


def normalise_path(raw: str, root: Path) -> str:
    cleaned = raw.replace("\\", "/")
    try:
        p = Path(cleaned)
        if not p.is_absolute():
            p = root / p
        cleaned = os.path.normpath(str(p)).replace("\\", "/")
    except (OSError, ValueError):
        pass
    return cleaned.lower()


def fetchcontent_prefixes(build_dir: Path) -> list[str]:
    prefixes: list[str] = []
    cache = build_dir / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("FETCHCONTENT_BASE_DIR"):
                value = line.split("=", 1)[-1].strip()
                if value:
                    norm = os.path.normpath(value).replace("\\", "/").lower().rstrip("/") + "/"
                    prefixes.append(norm)
    return prefixes


def is_dependency_path(norm_path: str, deps_prefixes: list[str]) -> bool:
    if "/_deps/" in norm_path:
        return True
    return any(norm_path.startswith(prefix) for prefix in deps_prefixes)


def collect_findings(lines, root: Path, deps_prefixes: list[str] = ()) -> set[str]:
    seen: set[str] = set()
    for raw in lines:
        m = FINDING_RE.match(raw.rstrip("\r\n"))
        if not m:
            continue
        norm = normalise_path(m.group("file"), root)
        if is_dependency_path(norm, list(deps_prefixes)):
            continue
        seen.add(f"{norm}|{m.group('line')}|{m.group('col')}|{m.group('check')}")
    return seen


def map_compile_db_targets(
    db_path: Path, root: Path, expected_targets: tuple[str, ...] = EXPECTED_TARGETS
) -> dict[str, list[str]]:
    """Map compile_commands.json entries to expected CMake targets."""
    if not db_path.is_file():
        raise Refusal(
            f"compile database missing at {db_path}; run a Release build first"
        )
    try:
        entries = json.loads(db_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        raise Refusal(f"compile database at {db_path} could not be parsed: {exc}") from exc
    if not isinstance(entries, list):
        raise Refusal(f"compile database at {db_path} is not a JSON list")

    deps_prefixes = fetchcontent_prefixes(db_path.parent)
    expected_map = {t.lower(): t for t in expected_targets}
    target_tus: dict[str, list[str]] = {t: [] for t in expected_targets}
    seen_per_target: dict[str, set[str]] = {t: set() for t in expected_targets}

    for entry in entries:
        if not isinstance(entry, dict):
            continue
        src = entry.get("file", "")
        if not src or src.lower().endswith(".rc"):
            continue
        norm_src = normalise_path(src, root)
        if is_dependency_path(norm_src, deps_prefixes):
            continue

        output = entry.get("output", "")
        if not output:
            cmd = entry.get("command", "")
            m_out = re.search(r"(?:^|\s)-o\s+(\"[^\"]+\"|\S+)", cmd)
            if m_out:
                output = m_out.group(1).strip('"')
        norm_out = output.replace("\\", "/")
        m_tgt = TARGET_DIR_RE.search(norm_out)
        if not m_tgt:
            continue
        canonical = expected_map.get(m_tgt.group(1).lower())
        if canonical is None:
            continue
        if norm_src not in seen_per_target[canonical]:
            seen_per_target[canonical].add(norm_src)
            target_tus[canonical].append(src)

    missing = [t for t in expected_targets if not target_tus[t]]
    if missing:
        raise Refusal(
            f"compile database {db_path} has no translation units for target(s): "
            + ", ".join(missing)
        )
    return target_tus


def parse_baseline(text: str, expected_targets: tuple[str, ...] = EXPECTED_TARGETS) -> dict:
    count = None
    targets: dict[str, int] = {}
    for lineno, raw in enumerate(text.splitlines(), 1):
        t = raw.strip()
        if not t or t.startswith("#"):
            continue
        m = COUNT_RE.match(t)
        if m:
            if count is not None:
                raise Refusal(f"baseline line {lineno}: duplicate 'count:' line")
            count = int(m.group(1))
            continue
        m = TARGET_RE.match(t)
        if m:
            name = m.group(1)
            if name in targets:
                raise Refusal(f"baseline line {lineno}: duplicate target '{name}'")
            if name not in expected_targets:
                raise Refusal(f"baseline line {lineno}: unknown target '{name}'")
            targets[name] = int(m.group(2))
            continue
        raise Refusal(f"baseline line {lineno}: unrecognised line {t!r}")
    if count is None:
        raise Refusal("baseline has no 'count: <n>' line")
    for name in expected_targets:
        if name not in targets:
            raise Refusal(f"baseline has no 'target {name}:' line")
    if count > sum(targets.values()):
        raise Refusal(
            f"baseline count {count} exceeds per-target sum {sum(targets.values())}"
        )
    return {"count": count, "targets": targets}


def parse_baseline_lenient(text: str) -> dict:
    count = None
    targets: dict[str, int] = {}
    for lineno, raw in enumerate(text.splitlines(), 1):
        t = raw.strip()
        if not t or t.startswith("#"):
            continue
        m = COUNT_RE.match(t)
        if m:
            if count is not None:
                raise Refusal(f"base baseline line {lineno}: duplicate 'count:' line")
            count = int(m.group(1))
            continue
        m = TARGET_RE.match(t)
        if m:
            if m.group(1) in targets:
                raise Refusal(f"base baseline line {lineno}: duplicate target '{m.group(1)}'")
            targets[m.group(1)] = int(m.group(2))
            continue
        raise Refusal(f"base baseline line {lineno}: unrecognised line {t!r}")
    if count is None:
        raise Refusal("base baseline has no 'count: <n>' line; raise guard fails closed")
    return {"count": count, "targets": targets}


def raised_lines(text: str) -> list[tuple[str, int, int, str]]:
    out = []
    for raw in text.splitlines():
        m = RAISED_RE.match(raw.strip())
        if m:
            out.append(
                (m.group("target"), int(m.group("old")), int(m.group("new")), raw.strip())
            )
    return out


def check_raise_guard(
    current_text: str,
    base_text: str | None,
    expected_targets: tuple[str, ...] = EXPECTED_TARGETS,
) -> list[str]:
    if base_text is None:
        raise Refusal(
            "no base baseline to compare against; raise guard fails closed"
        )
    base = parse_baseline_lenient(base_text)
    current = parse_baseline(current_text, expected_targets)
    base_lines = {line for _, _, _, line in raised_lines(base_text)}
    new_lines = [r for r in raised_lines(current_text) if r[3] not in base_lines]

    def authorized(target: str, old: int, new: int) -> str | None:
        for t, o, n, line in new_lines:
            if t == target and o == old and n == new:
                return line
        return None

    named: list[str] = []
    if current["count"] > base["count"]:
        line = authorized("total", base["count"], current["count"])
        if line is None:
            raise Refusal(
                f"baseline total raised {base['count']} -> {current['count']} without a new "
                f"'# Raised total {base['count']} -> {current['count']} on <YYYY-MM-DD>: <reason>' line"
            )
        named.append(line)
    for name in expected_targets:
        old = base["targets"].get(name)
        if old is None and base["targets"]:
            old = 0
        new = current["targets"][name]
        if old is not None and new > old:
            line = authorized(name, old, new)
            if line is None:
                raise Refusal(
                    f"baseline target '{name}' raised {old} -> {new} without a new "
                    f"'# Raised {name} {old} -> {new} on <YYYY-MM-DD>: <reason>' line"
                )
            named.append(line)
    return named


def rewrite_baseline(
    text: str,
    measured_count: int,
    measured_targets: dict[str, int],
    base_text: str | None = None,
) -> str:
    base_lines = (
        {line for _, _, _, line in raised_lines(base_text)} if base_text else set()
    )
    current = parse_baseline_lenient(text)
    ceilings: dict[str, tuple[int, int]] = {"total": (current["count"], measured_count)}
    for name, val in current["targets"].items():
        if name in measured_targets:
            ceilings[name] = (val, measured_targets[name])

    out = []
    for raw in text.splitlines():
        t = raw.strip()
        if COUNT_RE.match(t):
            out.append(f"count: {measured_count}")
            continue
        m = TARGET_RE.match(t)
        if m:
            out.append(f"target {m.group(1)}: {measured_targets[m.group(1)]}")
            continue
        m = RAISED_RE.match(t)
        if m and m.group("target") in ceilings and t not in base_lines and base_text is not None:
            old_ceiling, measured = ceilings[m.group("target")]
            if int(m.group("new")) == old_ceiling and measured < old_ceiling:
                indent = len(raw) - len(raw.lstrip())
                start, end = m.span("new")
                raw = raw[: indent + start] + str(measured) + raw[indent + end :]
        out.append(raw)
    return "\n".join(out) + "\n"


def write_atomic(path: Path, text: str) -> None:
    tmp = None
    try:
        path.parent.mkdir(parents=True, exist_ok=True)
        fd, tmp_name = tempfile.mkstemp(
            dir=path.parent, prefix=path.name + ".", suffix=".tmp"
        )
        tmp = Path(tmp_name)
        with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
        os.replace(tmp, path)
    except OSError as exc:
        if tmp is not None:
            try:
                tmp.unlink()
            except OSError:
                pass
        raise Refusal(f"could not persist {path}: {exc}") from exc
    try:
        readback = path.read_text(encoding="utf-8")
    except OSError as exc:
        raise Refusal(f"could not read back {path} after replace: {exc}") from exc
    if readback != text:
        raise Refusal(f"readback mismatch after writing {path}; file not trusted")


def git_run(root: Path, args: list[str]) -> subprocess.CompletedProcess:
    return subprocess.run(
        ["git", *args],
        cwd=root,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def resolve_base_baseline(
    root: Path, base_override: str | None, allow_initial: bool = False
) -> tuple[str, str | None, bool]:
    """Return (base_label, base_text_or_None, is_initial_introduction).

    Fails closed when the base ref does not resolve, or when todo/.tidy-baseline
    previously existed in base history (refusing delete+reintroduce bypasses).
    """
    rev = base_override
    if rev == ZERO_SHA:
        rev = None

    if rev is None:
        head = git_run(root, ["rev-parse", "--verify", "HEAD^{commit}"])
        origin = git_run(root, ["rev-parse", "--verify", "origin/main^{commit}"])
        if origin.returncode == 0 and head.returncode == 0 and origin.stdout.strip() != head.stdout.strip():
            rev = "origin/main"
        elif head.returncode == 0:
            rev = "HEAD"
        else:
            raise Refusal("could not resolve HEAD commit; raise guard fails closed")

    verify = git_run(root, ["rev-parse", "--verify", f"{rev}^{{commit}}"])
    if verify.returncode != 0:
        raise Refusal(
            f"comparison revision '{rev}' does not resolve (git rev-parse exited {verify.returncode}); "
            "raise guard fails closed"
        )

    show = git_run(root, ["show", f"{rev}:todo/.tidy-baseline"])
    if show.returncode == 0:
        return rev, show.stdout, False

    # Base revision does not carry todo/.tidy-baseline. Distinguish true first
    # introduction (never existed in rev's history) from deletion+reintroduction.
    hist = git_run(root, ["rev-list", "-n", "1", rev, "--", "todo/.tidy-baseline"])
    if hist.returncode != 0:
        raise Refusal(
            f"could not inspect todo/.tidy-baseline history at '{rev}'; raise guard fails closed"
        )
    if hist.stdout.strip():
        raise Refusal(
            f"todo/.tidy-baseline is absent at '{rev}' but previously existed in its history "
            f"({hist.stdout.strip()[:12]}); deleting and reintroducing the baseline is refused"
        )
    if allow_initial or base_override is not None:
        return rev, None, True
    raise Refusal(
        f"comparison revision '{rev}' has no todo/.tidy-baseline; pass --base <rev> or "
        "--allow-initial-baseline for initial baseline introduction"
    )


def input_manifest(root: Path, db_path: Path) -> str:
    entries: list[Path] = []
    for base_name in ("shared", "cmake"):
        base = root / base_name
        if not base.is_dir():
            continue
        for f in sorted(p for p in base.rglob("*") if p.is_file()):
            if "build" in f.parts:
                continue
            if f.suffix.lower() in INPUT_SUFFIXES or f.name in (".clang-tidy", "CMakeLists.txt"):
                entries.append(f)
    for extra in (
        root / "CMakeLists.txt",
        root / "CMakePresets.json",
        root / ".clang-tidy",
        db_path,
        db_path.parent / "CMakeCache.txt",
    ):
        if extra.is_file():
            entries.append(extra)

    h = hashlib.sha256()
    for f in sorted(set(entries)):
        try:
            rel = f.relative_to(root).as_posix()
        except ValueError:
            rel = f.as_posix()
        h.update(rel.encode("utf-8"))
        h.update(b"\0")
        h.update(hashlib.sha256(f.read_bytes()).digest())
    return h.hexdigest()


def tidy_jobs() -> int:
    override = os.environ.get("RESOLUTE_TIDY_JOBS", "").strip()
    if override.isdigit() and int(override) >= 1:
        return int(override)
    return max(1, min(4, os.cpu_count() or 1))


def run_analysis(
    root: Path,
    clang_tidy: Path,
    db_path: Path,
    target_tus: dict[str, list[str]],
    log_path: Path | None,
) -> tuple[dict[str, set[str]], set[str], int, str | None]:
    if not clang_tidy.is_file():
        raise Refusal(f"clang-tidy not found at {clang_tidy}")

    deps_prefixes = fetchcontent_prefixes(db_path.parent)
    log_lines: list[str] = []

    def flush_log() -> str | None:
        if log_path is None:
            return "no log path set"
        try:
            write_atomic(log_path, "".join(log_lines))
            return None
        except (OSError, Refusal) as exc:
            return str(exc)

    def diag_where(flush_err: str | None, failing_output: str = "") -> str:
        if flush_err is None:
            return f"diagnostics in {log_path}"
        lines = [ln.strip() for ln in failing_output.splitlines() if ln.strip()]
        errs = [ln for ln in lines if ERROR_RE.search(ln)]
        excerpt = " ".join(errs or lines)[:240]
        return f"diagnostics could not be saved ({flush_err}); output: {excerpt}"

    per_target: dict[str, set[str]] = {}
    global_set: set[str] = set()
    total_tus = 0

    for target_name in sorted(target_tus):
        tus = target_tus[target_name]
        found: set[str] = set()

        def analyse(tu: str) -> subprocess.CompletedProcess:
            return subprocess.run(
                [str(clang_tidy), "-p", str(db_path.parent), "--quiet", tu],
                cwd=root,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
            )

        pool = ThreadPoolExecutor(max_workers=tidy_jobs())
        try:
            for tu, proc in zip(tus, pool.map(analyse, tus)):
                total_tus += 1
                out = (proc.stdout or "") + (proc.stderr or "")
                log_lines.append(f"=== [{target_name}] {tu} ===\n{out}")
                if proc.returncode != 0:
                    where = diag_where(flush_log(), out)
                    raise Refusal(
                        f"target '{target_name}': clang-tidy exited {proc.returncode} on {tu}; "
                        f"analysis incomplete; {where}"
                    )
                if ERROR_RE.search(out):
                    where = diag_where(flush_log(), out)
                    raise Refusal(
                        f"target '{target_name}': error diagnostic while analysing {tu}; "
                        f"analysis incomplete; {where}"
                    )
                found |= collect_findings(out.splitlines(), root, deps_prefixes)
        finally:
            pool.shutdown(wait=True, cancel_futures=True)

        per_target[target_name] = found
        global_set |= found

    return per_target, global_set, total_tus, flush_log()


def is_ci_env() -> bool:
    return os.environ.get("CI", "").strip().lower() in ("1", "true", "yes")


def run(
    root: Path,
    clang_tidy: Path,
    db_path: Path,
    base_override: str | None,
    log_path: Path | None,
    result_path: Path | None = None,
    check_only: bool = False,
    allow_initial: bool = False,
    print_counts: bool = False,
) -> int:
    target_tus = map_compile_db_targets(db_path, root, EXPECTED_TARGETS)
    names = list(EXPECTED_TARGETS)

    if print_counts:
        per_target, global_set, total_tus, _ = run_analysis(
            root, clang_tidy, db_path, target_tus, log_path
        )
        print(f"count: {len(global_set)}")
        for n in names:
            print(f"target {n}: {len(per_target[n])}")
        print(f"# analysed {total_tus} TU(s)")
        return 0

    baseline_path = root / "todo" / ".tidy-baseline"
    if not baseline_path.is_file():
        raise Refusal("todo/.tidy-baseline is missing")
    current_text = baseline_path.read_text(encoding="utf-8")
    baseline = parse_baseline(current_text, EXPECTED_TARGETS)

    base_rev, base_text, is_initial = resolve_base_baseline(
        root, base_override, allow_initial=allow_initial
    )
    if is_initial:
        print(
            f"tidy-ratchet: initial baseline introduction (no prior todo/.tidy-baseline in {base_rev} history)"
        )
    else:
        named_raises = check_raise_guard(current_text, base_text, EXPECTED_TARGETS)
        for line in named_raises:
            print(f"tidy-ratchet: authorized raise vs {base_rev}: {line}")

    inputs_before = input_manifest(root, db_path)
    per_target, global_set, total_tus, log_error = run_analysis(
        root, clang_tidy, db_path, target_tus, log_path
    )
    if input_manifest(root, db_path) != inputs_before:
        raise Refusal(
            "build inputs changed during analysis; count does not describe current tree, rerun the gate"
        )

    if log_error is not None and log_path is not None:
        print(f"tidy-ratchet: diagnostics could not be saved to {log_path} ({log_error})")

    measured_targets = {n: len(per_target[n]) for n in names}
    measured_count = len(global_set)

    regressed: list[str] = []
    if measured_count > baseline["count"]:
        regressed.append(
            f"total {measured_count} is above the baseline {baseline['count']}"
        )
    for name in names:
        if measured_targets[name] > baseline["targets"][name]:
            all_findings = sorted(per_target[name])
            shown = all_findings[:20]
            findings = "\n".join(shown)
            if len(all_findings) > len(shown):
                findings += f"\n... and {len(all_findings) - len(shown)} more"
            regressed.append(
                f"target '{name}' {measured_targets[name]} is above its baseline "
                f"{baseline['targets'][name]}; its findings:\n{findings}"
            )
    if regressed:
        summary = "; ".join(
            r.split("; its findings:")[0] if "; its findings:" in r else r.split("\n")[0]
            for r in regressed
        )
        raise Refusal("; ".join(regressed) + f"\nsummary: {summary}")

    dropped = measured_count < baseline["count"] or any(
        measured_targets[n] < baseline["targets"][n] for n in names
    )
    if dropped:
        new_text = rewrite_baseline(current_text, measured_count, measured_targets, base_text)
        if check_only or is_ci_env():
            diff = "".join(
                difflib.unified_diff(
                    current_text.splitlines(keepends=True),
                    new_text.splitlines(keepends=True),
                    fromfile="todo/.tidy-baseline (committed)",
                    tofile="todo/.tidy-baseline (measured)",
                )
            )
            raise Refusal(
                f"measured count dropped (total {baseline['count']} -> {measured_count}, "
                + ", ".join(
                    f"{n} {baseline['targets'][n]} -> {measured_targets[n]}" for n in names
                )
                + ") in check-only/CI mode; run 'python scripts/tidy-ratchet.py' locally "
                f"and commit todo/.tidy-baseline:\n{diff}"
            )
        write_atomic(baseline_path, new_text)
        print(
            f"tidy-ratchet: REWRITTEN DOWN total {baseline['count']} -> {measured_count}, "
            + ", ".join(
                f"{n} {baseline['targets'][n]} -> {measured_targets[n]}" for n in names
            )
            + "; commit todo/.tidy-baseline with the change that earned it"
        )
        baseline = {"count": measured_count, "targets": dict(measured_targets)}

    if result_path is not None:
        record = {
            "count": measured_count,
            "targets": dict(measured_targets),
            "baseline_count": baseline["count"],
            "baseline_targets": dict(baseline["targets"]),
            "tus": total_tus,
            "inputs_sha256": inputs_before,
            "baseline_sha256": hashlib.sha256(baseline_path.read_bytes()).hexdigest(),
            "log_sha256": hashlib.sha256(log_path.read_bytes()).hexdigest()
            if log_path and log_path.is_file()
            else None,
        }
        write_atomic(result_path, json.dumps(record, indent=2) + "\n")

    print(
        f"tidy-ratchet: {measured_count} finding(s), baseline {baseline['count']}, "
        + ", ".join(f"{n} {measured_targets[n]}/{baseline['targets'][n]}" for n in names)
        + f", over {total_tus} TU(s)"
    )
    return 0


def self_test() -> int:
    failures: list[str] = []
    cases = 0
    scratch_dirs: list[Path] = []

    def mkdtemp() -> Path:
        d = Path(tempfile.mkdtemp(prefix="tidy-ratchet-test-"))
        scratch_dirs.append(d)
        return d

    def case(name: str, fn) -> None:
        nonlocal cases
        cases += 1
        try:
            fn()
        except Exception as exc:
            failures.append(f"{name}: {exc}")

    def refuses(fn, needle: str) -> None:
        try:
            fn()
        except Refusal as exc:
            assert needle in str(exc), f"refusal did not name {needle!r}: {exc}"
            return
        raise AssertionError(f"expected Refusal naming {needle!r}")

    def git_init(repo: Path) -> dict[str, str]:
        env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1")
        for args in (
            ["git", "init", "-q", "-b", "main"],
            ["git", "config", "user.email", "t@example.invalid"],
            ["git", "config", "user.name", "t"],
        ):
            subprocess.run(args, cwd=repo, check=True, capture_output=True, env=env)
        return env

    def git_commit(repo: Path, env: dict[str, str], msg: str) -> str:
        subprocess.run(["git", "add", "-A"], cwd=repo, check=True, capture_output=True, env=env)
        subprocess.run(["git", "commit", "-qm", msg], cwd=repo, check=True, capture_output=True, env=env)
        return subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True, env=env).strip()

    root = Path("C:/repo")
    good = "count: 5\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 4\n"

    def test_dedup():
        lines = [
            "C:/repo/shared/resolute-ui/src/a.cpp:1:2: warning: x [bugprone-use-after-move]",
            "C:/REPO/shared/resolute-ui/src/../src/a.cpp:1:2: warning: x [bugprone-use-after-move]",
            "C:/repo/shared/lucide/src/lucide.cpp:3:4: warning: y [clang-analyzer-security.ArrayBound]",
            "C:/repo/build/_deps/lunasvg/a.h:1:1: warning: z [bugprone-foo]",
            "C:/repo/build/deps/release/lunasvg-src/a.h:1:1: warning: z [bugprone-foo]",
            "not a warning",
        ]
        got = collect_findings(lines, root, ["c:/repo/build/deps/release/"])
        assert len(got) == 2, sorted(got)

    case("dedup, normalise, analyzer names, deps excluded", test_dedup)

    def test_target_mapping():
        tmp = mkdtemp()
        db_dir = tmp / "build" / "release"
        db_dir.mkdir(parents=True)
        (db_dir / "CMakeCache.txt").write_text(
            f"FETCHCONTENT_BASE_DIR:PATH={(tmp / 'build' / 'deps' / 'release').as_posix()}\n",
            encoding="utf-8",
        )
        db = db_dir / "compile_commands.json"
        db.write_text(
            json.dumps(
                [
                    {
                        "file": str(tmp / "shared/resolute-ui/src/theme.cpp"),
                        "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/src/theme.cpp.obj",
                        "directory": str(db_dir),
                    },
                    {
                        "file": str(tmp / "shared/lucide/src/lucide.cpp"),
                        "output": "shared/lucide/CMakeFiles/Lucide_static.dir/src/lucide.cpp.obj",
                        "directory": str(db_dir),
                    },
                    {
                        "file": str(tmp / "tests/ui_test.cpp"),
                        "output": "tests/CMakeFiles/resolute_tests.dir/ui_test.cpp.obj",
                        "directory": str(db_dir),
                    },
                    {
                        "file": str(tmp / "build/deps/release/lunasvg-src/source/lunasvg.cpp"),
                        "output": "shared/lucide/CMakeFiles/Lucide_static.dir/lunasvg.cpp.obj",
                        "directory": str(db_dir),
                    },
                ]
            ),
            encoding="utf-8",
        )
        mapped = map_compile_db_targets(db, tmp)
        assert len(mapped["ResoluteUI_static"]) == 1
        assert len(mapped["Lucide_static"]) == 1

        # Missing Lucide_static must refuse.
        db.write_text(
            json.dumps(
                [
                    {
                        "file": str(tmp / "shared/resolute-ui/src/theme.cpp"),
                        "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/src/theme.cpp.obj",
                        "directory": str(db_dir),
                    }
                ]
            ),
            encoding="utf-8",
        )
        refuses(lambda: map_compile_db_targets(db, tmp), "Lucide_static")

    case("target mapping reconciles both libraries and refuses missing target", test_target_mapping)

    case("baseline grammar valid", lambda: parse_baseline(good))
    case("duplicate count refused", lambda: refuses(lambda: parse_baseline(good + "count: 5\n"), "duplicate 'count:'"))
    case("missing target refused", lambda: refuses(lambda: parse_baseline("count: 1\ntarget ResoluteUI_static: 1\n"), "Lucide_static"))
    case("unknown target refused", lambda: refuses(lambda: parse_baseline(good + "target Nope: 0\n"), "unknown target 'Nope'"))
    case("count > sum refused", lambda: refuses(lambda: parse_baseline("count: 9\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 4\n"), "exceeds per-target sum"))

    case(
        "unreasoned total raise refused",
        lambda: refuses(
            lambda: check_raise_guard("count: 6\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 5\n", good),
            "baseline total raised 5 -> 6",
        ),
    )
    case(
        "offset target raise refused",
        lambda: refuses(
            lambda: check_raise_guard("count: 5\ntarget Lucide_static: 2\ntarget ResoluteUI_static: 3\n", good),
            "target 'Lucide_static' raised 1 -> 2",
        ),
    )

    def test_direct_push_and_delete_reintroduce():
        tmp = mkdtemp()
        env = git_init(tmp)
        (tmp / "todo").mkdir()
        (tmp / "README.md").write_text("seed\n", encoding="utf-8")
        c0 = git_commit(tmp, env, "seed")
        # True initial introduction against c0 is allowed.
        rev, text, is_init = resolve_base_baseline(tmp, c0, allow_initial=True)
        assert is_init and text is None and rev == c0

        # Commit initial baseline.
        bl = tmp / "todo" / ".tidy-baseline"
        bl.write_text(good, encoding="utf-8")
        c1 = git_commit(tmp, env, "add baseline")

        # Direct push raises baseline without reason; origin/main already points to c2!
        bl.write_text("count: 6\ntarget Lucide_static: 2\ntarget ResoluteUI_static: 4\n", encoding="utf-8")
        c2 = git_commit(tmp, env, "direct push raise")
        subprocess.run(["git", "update-ref", "refs/remotes/origin/main", c2], cwd=tmp, check=True, env=env)
        _, base_txt, is_init2 = resolve_base_baseline(tmp, c1)
        assert not is_init2 and base_txt is not None
        refuses(lambda: check_raise_guard(bl.read_text(encoding="utf-8"), base_txt), "baseline total raised 5 -> 6")

        # Delete baseline in c3, reintroduce higher in c4 -> MUST be refused!
        bl.unlink()
        c3 = git_commit(tmp, env, "delete baseline")
        bl.write_text("count: 9\ntarget Lucide_static: 5\ntarget ResoluteUI_static: 4\n", encoding="utf-8")
        git_commit(tmp, env, "reintroduce baseline")
        refuses(lambda: resolve_base_baseline(tmp, c3, allow_initial=True), "deleting and reintroducing")
        refuses(lambda: resolve_base_baseline(tmp, "refs/heads/no-such-ref"), "does not resolve")

    case("direct-push raise and delete+reintroduce refused", test_direct_push_and_delete_reintroduce)

    def test_ci_check_only_and_end_to_end():
        tmp = mkdtemp()
        env = git_init(tmp)
        (tmp / "todo").mkdir()
        (tmp / "shared" / "resolute-ui" / "src").mkdir(parents=True)
        (tmp / "shared" / "lucide" / "src").mkdir(parents=True)
        ui_cpp = tmp / "shared" / "resolute-ui" / "src" / "theme.cpp"
        lu_cpp = tmp / "shared" / "lucide" / "src" / "lucide.cpp"
        ui_cpp.write_text("int a = 0;\n", encoding="utf-8")
        lu_cpp.write_text("int b = 0;\n", encoding="utf-8")
        db_dir = tmp / "build" / "release"
        db_dir.mkdir(parents=True)
        db = db_dir / "compile_commands.json"
        db.write_text(
            json.dumps(
                [
                    {"file": str(ui_cpp), "output": "shared/resolute-ui/CMakeFiles/ResoluteUI_static.dir/theme.cpp.obj", "directory": str(db_dir)},
                    {"file": str(lu_cpp), "output": "shared/lucide/CMakeFiles/Lucide_static.dir/lucide.cpp.obj", "directory": str(db_dir)},
                ]
            ),
            encoding="utf-8",
        )
        bl = tmp / "todo" / ".tidy-baseline"
        bl.write_text("count: 2\ntarget Lucide_static: 1\ntarget ResoluteUI_static: 1\n", encoding="utf-8")
        c1 = git_commit(tmp, env, "baseline 2")

        measured = {
            "Lucide_static": {"lu|1|1|bugprone-use-after-move"},
            "ResoluteUI_static": {"ui|1|1|concurrency-mt-unsafe"},
        }
        orig_analysis = globals()["run_analysis"]

        def fake_analysis(r, ct, dbp, tt, lp):
            glob = set().union(*measured.values())
            return {k: set(v) for k, v in measured.items()}, glob, 2, None

        globals()["run_analysis"] = fake_analysis
        try:
            # Equal passes.
            assert run(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=True) == 0

            # Drop in check_only mode MUST fail with diff and NOT rewrite baseline.
            measured["Lucide_static"] = set()
            before_bytes = bl.read_bytes()
            refuses(
                lambda: run(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=True),
                "check-only/CI mode",
            )
            assert bl.read_bytes() == before_bytes, "check-only rewrote baseline"

            # Local rewrite lowers baseline atomically and verifies read-back.
            old_ci = os.environ.pop("CI", None)
            try:
                assert run(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=False) == 0
            finally:
                if old_ci is not None:
                    os.environ["CI"] = old_ci
            assert "count: 1" in bl.read_text(encoding="utf-8")
            assert "target Lucide_static: 0" in bl.read_text(encoding="utf-8")

            # Commit lowered baseline -> check_only passes; reintroducing finding fails!
            c2 = git_commit(tmp, env, "lower baseline")
            assert run(tmp, Path(sys.executable), db, c1, tmp / "t.log", check_only=True) == 0
            measured["Lucide_static"] = {"lu|1|1|bugprone-use-after-move"}
            refuses(
                lambda: run(tmp, Path(sys.executable), db, c2, tmp / "t.log", check_only=True),
                "target 'Lucide_static' 1 is above its baseline 0",
            )

            # Input manifest mutation during analysis refuses without touching baseline.
            def mutating_analysis(r, ct, dbp, tt, lp):
                ui_cpp.write_text("int a = 1;\n", encoding="utf-8")
                return {"Lucide_static": set(), "ResoluteUI_static": set()}, set(), 2, None

            globals()["run_analysis"] = mutating_analysis
            before_bytes = bl.read_bytes()
            refuses(
                lambda: run(tmp, Path(sys.executable), db, c2, tmp / "t.log", check_only=False),
                "build inputs changed during analysis",
            )
            assert bl.read_bytes() == before_bytes

            # Failing analyzer persists log and does not lower baseline.
            globals()["run_analysis"] = orig_analysis
            log_file = tmp / "fail.log"
            before_bytes = bl.read_bytes()
            refuses(
                lambda: run(tmp, Path(sys.executable), db, c2, log_file, check_only=False),
                "clang-tidy exited",
            )
            assert log_file.is_file() and log_file.read_text(encoding="utf-8").strip()
            assert bl.read_bytes() == before_bytes
        finally:
            globals()["run_analysis"] = orig_analysis

    case("CI check-only drop, commit pass, reintroduce fail, manifest & analyzer failure", test_ci_check_only_and_end_to_end)

    for d in scratch_dirs:
        shutil.rmtree(d, ignore_errors=True)

    if failures:
        for f in failures:
            print(f"FAIL: {f}", file=sys.stderr)
        print(f"tidy-ratchet self-test: {len(failures)} of {cases} failed", file=sys.stderr)
        return 1
    print(f"tidy-ratchet self-test: {cases} of {cases} passed")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="One-way clang-tidy ratchet for Resolute-SDK")
    parser.add_argument("--root", default=None, help="Repository root override")
    parser.add_argument("--clang-tidy", default=None, help="Path to clang-tidy.exe")
    parser.add_argument("--compile-db", default=None, help="Path to compile_commands.json")
    parser.add_argument("--base", default=None, help="Git base revision for raise guard")
    parser.add_argument("--log", default=None, help="Path to write full clang-tidy diagnostics")
    parser.add_argument("--result-json", default=None, help="Path to write JSON summary")
    parser.add_argument("--check-only", action="store_true", help="Refuse uncommitted baseline drops")
    parser.add_argument("--allow-initial-baseline", action="store_true", help="Allow first introduction when absent from base history")
    parser.add_argument("--print-counts", action="store_true", help="Measure and print counts without checking baseline")
    parser.add_argument("--self-test", action="store_true", help="Run built-in self-test suite")
    args = parser.parse_args()

    if args.self_test:
        return self_test()

    root = Path(args.root).resolve() if args.root else Path(__file__).resolve().parents[1]
    clang_tidy = (
        Path(args.clang_tidy)
        if args.clang_tidy
        else root / "reskit" / "llvm-mingw" / "bin" / "clang-tidy.exe"
    )
    db_path = (
        Path(args.compile_db)
        if args.compile_db
        else root / "build" / "release" / "compile_commands.json"
    )
    log_path = Path(args.log) if args.log else None
    result_path = Path(args.result_json) if args.result_json else None

    try:
        return run(
            root=root,
            clang_tidy=clang_tidy,
            db_path=db_path,
            base_override=args.base,
            log_path=log_path,
            result_path=result_path,
            check_only=args.check_only,
            allow_initial=args.allow_initial_baseline,
            print_counts=args.print_counts,
        )
    except Refusal as exc:
        print(f"tidy-ratchet: REFUSED: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
