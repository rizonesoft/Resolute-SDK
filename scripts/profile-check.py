#!/usr/bin/env python3
"""Check that the conformance profile is a contract rather than prose.

`D07 T01 §1` owns `docs/conformance-profile.md`. That document says what a
finished tool is, and every other domain is measured against it.

THIS SCRIPT CHECKS THE DOCUMENT, NOT THE TOOLS. Evaluating real tools against
the profile is `D07 T01 §3`, and the two are deliberately separate: a profile
that is internally broken would make every tool result meaningless, and that
failure has to be visible on its own.

The section's original checkpoint asked that clauses be "stated in evaluable
terms" and that a mapping "is quoted". Both are satisfiable by asserting them,
which is how a document gets signed off without being checked. So every clause
of the checkpoint is now something this script decides:

  1. every clause row is complete, with a kind and a method from a closed set
  2. every clause names an owner section that RESOLVES to a real section
  3. every measured defect class is closed by at least one clause that exists
  4. no design value is restated here, because DESIGN.md is the one source

Run with --self-test to prove the checks can fail. That is not decoration: a
checker nothing exercises is the thing it exists to prevent, and the
independent review of this section found exactly that defect here.

Exit codes:
  0  the profile holds
  1  the profile is broken, and every reason is named
  2  the profile file is missing or unreadable
"""

import argparse
import importlib.util
import re
import subprocess
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
PROFILE = REPO / "docs" / "conformance-profile.md"
GRAPH = REPO / "scripts" / "todo-graph.py"


def _load_conformance_config():
    path = Path(__file__).resolve().parent / "lib" / "conformance_config.py"
    spec = importlib.util.spec_from_file_location("conformance_config", path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


_cc = _load_conformance_config()

# Closed sets. A value outside one of these arrives by decision, not by
# invention at the point of writing a row.
KINDS = {"universal", "repair"}
METHODS = {"exists", "absent", "search", "run", "readback", "capture", "count"}

# The measured AutoIt defect classes the profile is derived from. Eight, and
# the count is load-bearing: `D07 T01 §1` originally said seven, a figure that
# appeared nowhere in the source it pointed at.
#
# THE EXACT IDS, not the count. Counting alone let a renumbered row pass: swap
# D8 for D9 and the table still holds eight unique rows, so the gate reported
# all classes closed while one measured class had silently left the profile.
# Found by the independent review of the stamp commit, and it is the same
# defect one more level up: a check that looks at the shape of the evidence
# rather than at the evidence.
EXPECTED_DEFECT_IDS = {f"D{n}" for n in range(1, 9)}

# LEADING WHITESPACE IS PART OF THE ROW, not something to require the absence
# of. Markdown renders an indented table row exactly like an unindented one, so
# anchoring at the line start made a clause VISIBLE to a reader and INVISIBLE
# to this check: indenting C31 by two spaces and clearing its owner returned
# "31 clause(s) ok". Found by the independent review of D07 T01 §1, and it is
# the defect this script exists to prevent, one level up: a check reporting
# success on something it never looked at.
CLAUSE_ROW = re.compile(r"^[\s>]*\|\s*(C\d+)\s*\|")
DEFECT_ROW = re.compile(r"^[\s>]*\|\s*(D\d+)\s*\|")
SECTION_REF = re.compile(r"^D\d\d T\d\d §\d+$")
CLAUSE_CITE = re.compile(r"C\d+")

# A design value restated here would become a second source of truth that
# disagrees with DESIGN.md the first time either moves.
HEX_COLOUR = re.compile(r"#[0-9A-Fa-f]{6}\b")
PIXEL_SIZE = re.compile(r"\b\d+px\b")


def cells(line):
    """The cells of a markdown table row, without the outer pipes."""
    return [c.strip() for c in line.strip().strip("|").split("|")]


def make_resolver(todo_root=None):
    """Build an owner-existence resolver backed by `--todo-root` or `docs/conformance-owners.json`."""
    raw = _cc.make_owner_resolver(REPO, todo_root=todo_root)

    def _resolves(ref, cache):
        if ref in cache:
            return cache[ref]
        status = raw(ref)
        cache[ref] = status in ("open", "shipped")
        return cache[ref]

    return _resolves


def evaluate(text, resolver):
    """Return (problems, clauses, defects, owners_checked) for a profile.

    Takes the document as text and the owner resolver as an argument so the
    self-test can drive it without a repository or a subprocess.
    """
    lines = text.split("\n")
    problems = []
    clauses = {}
    defects = {}

    for number, line in enumerate(lines, 1):
        match = CLAUSE_ROW.match(line)
        if match:
            row = cells(line)
            cid = match.group(1)
            if cid in clauses:
                problems.append(f"line {number}: clause {cid} is declared twice")
                continue
            if len(row) != 6:
                problems.append(
                    f"line {number}: clause {cid} has {len(row)} cells, needs 6 "
                    "(ID, Kind, Method, Clause, Evidence, Owner)")
                continue
            _, kind, method, clause, evidence, owner = row
            if kind not in KINDS:
                problems.append(
                    f"line {number}: clause {cid} kind '{kind}' is not one of "
                    + ", ".join(sorted(KINDS)))
            if method not in METHODS:
                problems.append(
                    f"line {number}: clause {cid} is not stated in evaluable terms: "
                    f"method '{method}' is not one of " + ", ".join(sorted(METHODS)))
            if not clause:
                problems.append(f"line {number}: clause {cid} states nothing")
            if not evidence:
                problems.append(
                    f"line {number}: clause {cid} names no evidence, so nothing "
                    "could decide it")
            if not owner:
                problems.append(f"line {number}: clause {cid} names no owner section")
            elif not SECTION_REF.match(owner):
                problems.append(
                    f"line {number}: clause {cid} owner '{owner}' is not a section "
                    "reference of the form 'DNN TNN §N'")
            clauses[cid] = {"kind": kind, "owner": owner, "line": number}
            continue

        match = DEFECT_ROW.match(line)
        if match:
            row = cells(line)
            did = match.group(1)
            if len(row) != 3:
                problems.append(
                    f"line {number}: defect {did} has {len(row)} cells, needs 3 "
                    "(Defect, What was measured, Closed by)")
                continue
            _, measured, closed = row
            cited = CLAUSE_CITE.findall(closed)
            if not measured:
                problems.append(f"line {number}: defect {did} records no measurement")
            if not cited:
                problems.append(
                    f"line {number}: defect {did} is closed by no clause, so the "
                    "profile would not have caught it")
            defects[did] = {"cites": cited, "line": number}

    # Owners must RESOLVE. A reference in valid form pointing at a section that
    # does not exist reads as an address and is not one.
    cache = {}
    for cid, clause in sorted(clauses.items()):
        owner = clause["owner"]
        if SECTION_REF.match(owner) and not resolver(owner, cache):
            problems.append(
                f"line {clause['line']}: clause {cid} owner '{owner}' does not "
                "resolve to a section that exists")

    # Every clause a defect cites must exist, or the mapping is decorative.
    for did, defect in sorted(defects.items()):
        for cid in defect["cites"]:
            if cid not in clauses:
                problems.append(
                    f"line {defect['line']}: defect {did} cites clause {cid}, "
                    "which is not in the profile")

    if not clauses:
        problems.append("the profile contains no clauses at all")
    missing = sorted(EXPECTED_DEFECT_IDS - set(defects),
                     key=lambda d: int(d[1:]))
    unknown = sorted(set(defects) - EXPECTED_DEFECT_IDS,
                     key=lambda d: int(d[1:]))
    if missing:
        problems.append(
            "the profile no longer maps measured defect class(es) "
            + ", ".join(missing))
    if unknown:
        problems.append(
            "the profile maps defect class(es) that were never measured: "
            + ", ".join(unknown))

    for kind in sorted(KINDS):
        if not any(c["kind"] == kind for c in clauses.values()):
            problems.append(
                f"the profile has no '{kind}' clauses, so it does not "
                "distinguish the two tool kinds")

    # Design values belong to DESIGN.md. Checked over the whole document,
    # including the prose, because a value copied into a paragraph drifts
    # exactly as readily as one copied into a table.
    for number, line in enumerate(lines, 1):
        for found in HEX_COLOUR.findall(line) + PIXEL_SIZE.findall(line):
            problems.append(
                f"line {number}: '{found}' is a design value restated here. "
                "DESIGN.md is the one source; adopt it by reference.")

    return problems, clauses, defects, cache


# ── the self-test ────────────────────────────────────────────
#
# Each case is a minimal profile that is correct except for one thing, and the
# assertion is that the one thing is NAMED. A case asserting only a non-zero
# exit would pass on a checker that rejected everything.

def _minimal(clause_rows=None, defect_rows=None):
    """A profile that holds, so a mutation of it isolates one defect."""
    clause_rows = clause_rows if clause_rows is not None else [
        "| C01 | universal | search | Something universal. | Looked at. | D07 T01 §1 |",
        "| C02 | repair | run | Something for repairs. | Driven. | D07 T01 §1 |",
    ]
    defect_rows = defect_rows if defect_rows is not None else [
        f"| {did} | Measured. | C01 |"
        for did in sorted(EXPECTED_DEFECT_IDS, key=lambda d: int(d[1:]))
    ]
    return "\n".join(clause_rows + defect_rows)


def _always(ref, cache):
    cache[ref] = True
    return True


def _never(ref, cache):
    cache[ref] = False
    return False


def self_test():
    failures = []

    def case(name, text, resolver, expect):
        problems, _, _, _ = evaluate(text, resolver)
        joined = " | ".join(problems)
        if expect is None:
            if problems:
                failures.append(f"{name}: expected no problem, got: {joined}")
        elif expect not in joined:
            failures.append(f"{name}: expected {expect!r}, got: {joined or 'nothing'}")

    case("a correct profile passes", _minimal(), _always, None)

    case("missing owner", _minimal([
        "| C01 | universal | search | Something. | Looked at. |  |",
        "| C02 | repair | run | Something. | Driven. | D07 T01 §1 |",
    ]), _always, "names no owner section")

    # THE REGRESSION THE REVIEW FOUND. An indented row renders identically and
    # was skipped entirely, so its missing owner went unreported.
    case("indented row is still checked", _minimal([
        "  | C01 | universal | search | Something. | Looked at. |  |",
        "| C02 | repair | run | Something. | Driven. | D07 T01 §1 |",
    ]), _always, "names no owner section")

    case("indented defect row is still checked", _minimal(None, [
        "  | D1 | Measured. |  |",
    ] + [f"| D{n} | Measured. | C01 |" for n in range(2, 9)]),
        _always, "closed by no clause")

    case("owner that does not resolve", _minimal(), _never,
         "does not resolve to a section that exists")

    case("method outside the closed set", _minimal([
        "| C01 | universal | reasonably | Something. | Looked at. | D07 T01 §1 |",
        "| C02 | repair | run | Something. | Driven. | D07 T01 §1 |",
    ]), _always, "not stated in evaluable terms")

    case("kind outside the closed set", _minimal([
        "| C01 | universal | search | Something. | Looked at. | D07 T01 §1 |",
        "| C02 | sometimes | run | Something. | Driven. | D07 T01 §1 |",
    ]), _always, "is not one of")

    case("a defect citing a clause that is absent",
         _minimal(None, ["| D1 | Measured. | C99 |"]
                  + [f"| D{n} | Measured. | C01 |" for n in range(2, 9)]),
         _always, "which is not in the profile")

    case("too few defect classes", _minimal(None, ["| D1 | Measured. | C01 |"]),
         _always, "no longer maps measured defect class(es) D2")

    # THE SECOND REGRESSION THE REVIEW FOUND. Eight unique rows, one of them
    # renumbered, so a count-only check saw nothing wrong while a measured
    # class had left the profile.
    case("a renumbered defect class", _minimal(None,
         [f"| D{n} | Measured. | C01 |" for n in range(1, 8)]
         + ["| D9 | Measured. | C01 |"]),
         _always, "no longer maps measured defect class(es) D8")

    case("a defect class that was never measured", _minimal(None,
         [f"| D{n} | Measured. | C01 |" for n in range(1, 9)]
         + ["| D9 | Measured. | C01 |"]),
         _always, "never measured: D9")

    case("only one tool kind", _minimal([
        "| C01 | universal | search | Something. | Looked at. | D07 T01 §1 |",
    ]), _always, "does not distinguish the two tool kinds")

    case("a restated colour", _minimal() + "\n\nThe accent is #2F6FEB.",
         _always, "design value restated")

    case("a restated size", _minimal() + "\n\nThe gutter is 16px.",
         _always, "design value restated")

    case("a clause with too few cells", _minimal([
        "| C01 | universal | search | Something. | D07 T01 §1 |",
        "| C02 | repair | run | Something. | Driven. | D07 T01 §1 |",
    ]), _always, "needs 6")

    case("a duplicated clause id", _minimal([
        "| C01 | universal | search | Something. | Looked at. | D07 T01 §1 |",
        "| C01 | repair | run | Something. | Driven. | D07 T01 §1 |",
    ]), _always, "declared twice")

    total = 16
    if failures:
        print(f"profile-check self-test: {len(failures)} of {total} case(s) FAILED")
        for failure in failures:
            print(f"  {failure}")
        return 1
    print(f"profile-check self-test: {total} case(s) ok")
    return 0


OWNERS_FILE = REPO / "docs" / "conformance-owners.json"


def _profile_owner_refs(profile_text: str) -> set[str]:
    owners: set[str] = set()
    for line in profile_text.split("\n"):
        if CLAUSE_ROW.match(line):
            row = cells(line)
            if len(row) == 6 and SECTION_REF.match(row[5]):
                owners.add(row[5])
    return owners


def check_owners_freshness(
    todo_root: Path,
    profile_text: str | None = None,
    live_resolve=None,
    live_moved: dict[str, str] | None = None,
    owners_path: Path | None = None,
) -> list[str]:
    """Compare docs/conformance-owners.json statuses, moved destinations, and profile owner coverage against todo_root."""
    import json as _json

    sdk_root = Path(__file__).resolve().parent.parent
    manifest_path = owners_path if owners_path is not None else OWNERS_FILE
    if not manifest_path.is_file():
        raise _cc.ConfigError(f"missing authoritative owner manifest {manifest_path}")
    try:
        data = _json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, _json.JSONDecodeError) as exc:
        raise _cc.ConfigError(f"cannot load {manifest_path}: {exc}") from exc
    if not isinstance(data, dict) or data.get("schema_version") != 1 or not isinstance(data.get("owners"), dict):
        raise _cc.ConfigError(f"invalid schema in {manifest_path}")
    snap_owners = data["owners"]
    snap_moved = data.get("moved_to", {}) if isinstance(data.get("moved_to"), dict) else {}
    if live_moved is None:
        live_moved = {}
    if live_resolve is None:
        live_resolve = _cc.make_owner_resolver(sdk_root, todo_root=todo_root, moved_details=live_moved)
    drift: list[str] = []
    if (todo_root / ".git").exists():
        import os as _os
        import subprocess as _sp

        src_commit = data.get("source_commit")
        if not isinstance(src_commit, str) or not src_commit.strip():
            drift.append(f"{manifest_path.name} is missing a non-empty 'source_commit' provenance field")
        else:
            cflags = _sp.CREATE_NO_WINDOW if _os.name == "nt" else 0
            chk = _sp.run(
                ["git", "-C", str(todo_root), "merge-base", "--is-ancestor", src_commit.strip(), "HEAD"],
                capture_output=True,
                text=True,
                creationflags=cflags,
            )
            if chk.returncode != 0:
                drift.append(
                    f"owner snapshot source_commit {src_commit!r} is not an ancestor of {todo_root} HEAD"
                )
            else:
                diff = _sp.run(
                    ["git", "-C", str(todo_root), "diff", "--name-only", f"{src_commit.strip()}..HEAD", "--", "todo/"],
                    capture_output=True,
                    text=True,
                    creationflags=cflags,
                )
                if diff.returncode != 0:
                    drift.append(f"unable to verify todo/ diff since source_commit {src_commit!r} in {todo_root}")
                elif diff.stdout.strip():
                    changed = [ln.strip() for ln in diff.stdout.splitlines() if ln.strip()]
                    sample = ", ".join(changed[:3])
                    drift.append(
                        f"owner snapshot source_commit {src_commit!r} predates todo/ changes in {todo_root} ({sample})"
                    )
    if profile_text is None and PROFILE.is_file():
        profile_text = PROFILE.read_text(encoding="utf-8")
    if profile_text is not None:
        for ref in sorted(_profile_owner_refs(profile_text) - set(snap_owners)):
            drift.append(f"profile owner {ref} is missing from {manifest_path.name}")
    for ref, expected_state in sorted(snap_owners.items()):
        actual_state = live_resolve(ref)
        if actual_state != expected_state:
            drift.append(
                f"owner snapshot drift for {ref}: snapshot has {expected_state!r}, live graph has {actual_state!r}"
            )
        elif actual_state == "moved":
            exp_dest = str(snap_moved.get(ref, ""))
            got_dest = str(live_moved.get(ref, ""))
            if exp_dest != got_dest:
                drift.append(
                    f"owner snapshot moved destination drift for {ref}: snapshot has {exp_dest!r}, live graph has {got_dest!r}"
                )
    return drift


def main(argv):
    parser = argparse.ArgumentParser(description="Validate docs/conformance-profile.md.")
    parser.add_argument("--self-test", action="store_true", help="run contract self-tests")
    parser.add_argument("--todo-root", default=None, help="optional consumer root whose scripts/todo-graph.py resolves owners")
    parser.add_argument("--check-owners", action="store_true", help="verify docs/conformance-owners.json matches --todo-root")
    parser.add_argument("--profile", default=None, help="optional path to conformance-profile.md")
    args = parser.parse_args(argv)

    if args.self_test:
        return self_test()

    profile_path = Path(args.profile).resolve() if args.profile else PROFILE
    if not profile_path.exists():
        print(f"profile-check: {profile_path} does not exist")
        return 2
    profile_text = profile_path.read_text(encoding="utf-8")

    live_moved: dict[str, str] = {}
    sdk_root = Path(__file__).resolve().parent.parent
    try:
        shared_resolve = _cc.make_owner_resolver(
            sdk_root,
            todo_root=Path(args.todo_root) if args.todo_root else None,
            moved_details=live_moved,
        )
    except _cc.ConfigError as exc:
        print(f"profile-check: {exc}")
        return 1

    if args.check_owners:
        if not args.todo_root:
            print("profile-check: --check-owners requires --todo-root <path>")
            return 2
        try:
            drift = check_owners_freshness(
                Path(args.todo_root),
                profile_text=profile_text,
                live_resolve=shared_resolve,
                live_moved=live_moved,
            )
        except _cc.ConfigError as exc:
            print(f"profile-check: {exc}")
            return 1
        if drift:
            print(f"profile-check: {len(drift)} owner snapshot drift(s)")
            for item in drift:
                print(f"  {item}")
            return 1
        print("profile-check: docs/conformance-owners.json matches live graph")

    def resolver(ref: str, cache: dict) -> bool:
        if ref not in cache:
            cache[ref] = shared_resolve(ref) in ("open", "shipped")
        return cache[ref]

    problems, clauses, defects, cache = evaluate(profile_text, resolver)

    if problems:
        print(f"profile-check: {len(problems)} problem(s) in {profile_path}")
        for problem in problems:
            print(f"  {problem}")
        return 1

    universal = sum(1 for c in clauses.values() if c["kind"] == "universal")
    repair = sum(1 for c in clauses.values() if c["kind"] == "repair")
    print(f"profile-check: {len(clauses)} clause(s) ok "
          f"-- {universal} universal, {repair} repair "
          f"-- {len(defects)} measured defect class(es), all closed "
          f"-- {len(cache)} owner section(s), all resolve")
    for did, defect in sorted(defects.items(), key=lambda kv: int(kv[0][1:])):
        print(f"  {did} closed by {', '.join(defect['cites'])}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
