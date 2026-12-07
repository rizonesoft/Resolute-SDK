"""Check the committed reference-data exports with no database (D00 T06 section 2).

    python scripts/refdata-verify.py              check data/refdata/export/ and data/refdata/fixtures/
    python scripts/refdata-verify.py <dir>...     check these directories instead
    python scripts/refdata-verify.py --self-test

The database stays on authoring machines; a build and CI have only the committed files. So this gate proves each
committed export is whole and unedited from what the file itself carries: it parses, it is in canonical form (written
again it gives the same bytes), its entry count is right, its file name is its dataset's, and the digest recomputed
from its entries is the one the database stamped into its header. Any failure names the file, the dataset and the
version. Whether the files are what the database holds now is the authoring machine's check: refdata.py export --check.
Stdlib only; the format lives in tools/refdata/refdata_format.py, shared with the exporter and the packer.
"""

from __future__ import annotations

import argparse
import os
import sys
import tempfile
from pathlib import Path

SDK_ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(SDK_ROOT / "tools" / "refdata"))
import refdata_format as fmt   # after the path line above, which is what makes it importable


def _default_consumer_root() -> Path:
    if os.environ.get("RESOLUTE_REFDATA_REPO"):
        return Path(os.environ["RESOLUTE_REFDATA_REPO"]).resolve()
    if SDK_ROOT.name == "sdk":
        return SDK_ROOT.parent
    return Path.cwd().resolve()


REPO = _default_consumer_root()
DEFAULT_DIRS = (REPO / "data" / "refdata" / "export", REPO / "data" / "refdata" / "fixtures")


def check_file(path: Path) -> str | None:
    """None when the export is sound, else one line saying what is wrong, naming the file."""
    try:
        export = fmt.parse(path.read_bytes(), path.name)
    except fmt.FormatError as error:
        return str(error)
    except OSError as error:
        return f"{path.name}: could not be read ({error.strerror or error})"
    if path.name != export.dataset + fmt.SUFFIX:
        return f"{path.name} (dataset {export.dataset}, version {export.version}): the file must be named {export.dataset}{fmt.SUFFIX}"
    return None


def check_dirs(dirs, require_nonempty=()) -> tuple[list[str], int]:
    problems, count = [], 0
    required = {Path(d).resolve() for d in require_nonempty}
    seen_dirs: set[Path] = set()
    for directory in dirs:
        dpath = Path(directory)
        resolved = dpath.resolve()
        if resolved in seen_dirs:
            continue
        seen_dirs.add(resolved)
        if not dpath.is_dir():
            if resolved in required:
                problems.append(f"{dpath}: required reference-data directory is missing")
            continue
        files = sorted(dpath.glob("*" + fmt.SUFFIX))
        if resolved in required and not files:
            problems.append(f"{dpath}: required reference-data directory holds no *{fmt.SUFFIX} files")
        for path in files:
            count += 1
            problem = check_file(path)
            if problem:
                problems.append(problem)
    for req in require_nonempty:
        rpath = Path(req)
        resolved = rpath.resolve()
        if resolved in seen_dirs:
            continue
        seen_dirs.add(resolved)
        if not rpath.is_dir():
            problems.append(f"{rpath}: required reference-data directory is missing")
        else:
            files = sorted(rpath.glob("*" + fmt.SUFFIX))
            if not files:
                problems.append(f"{rpath}: required reference-data directory holds no *{fmt.SUFFIX} files")
            for path in files:
                count += 1
                problem = check_file(path)
                if problem:
                    problems.append(problem)
    return problems, count


def self_test() -> int:
    failed = []

    def check(name: str, ok: bool, detail: str = "") -> None:
        print(("PASS " if ok else "FAIL ") + name + ("" if ok or not detail else f": {detail}"))
        if not ok:
            failed.append(name)

    entries = (("alpha", "first", "a book"), ("beta", "tab\there, line\nbreak, back\\slash, café 日本", None),
               ("gamma", "source is a hyphen", "-"), ("delta", "source is empty", ""))
    good = fmt.Export("sample", 3, fmt.digest_of("sample", 3, entries), entries)
    data = fmt.emit(good)
    with tempfile.TemporaryDirectory(prefix="refdata-verify-") as tmp:
        root = Path(tmp)

        def verdict(content: bytes, name: str = "sample.refdata") -> str | None:
            (root / name).write_bytes(content)
            result = check_file(root / name)
            (root / name).unlink()
            return result

        back = fmt.parse(data)
        check("a sound export passes, every awkward value read back as it was written",
              verdict(data) is None and back.entries == entries and back.entries[1][2] is None and back.entries[2][2] == "-" and back.entries[3][2] == "",
              repr(verdict(data)))
        edited = data.replace(b"first", b"FIRST")
        check("an edited entry fails naming the dataset and version",
              "dataset sample, version 3" in (verdict(edited) or "") and "edited after it was exported" in (verdict(edited) or ""), repr(verdict(edited)))
        lines = data.decode("utf-8").split("\n")
        reordered = "\n".join(lines[:5] + [lines[6], lines[5]] + lines[7:]).encode("utf-8")
        check("a reordered file fails naming the dataset", "dataset sample, version 3" in (verdict(reordered) or ""), repr(verdict(reordered)))
        miscounted = data.replace(b"entries 4", b"entries 5")
        check("a wrong count fails naming the dataset", "says 5 entries and the file holds 4" in (verdict(miscounted) or ""), repr(verdict(miscounted)))
        superscript = data.replace(b"version 3", "version ³".encode("utf-8"))
        check("a version that is a digit only to Unicode is refused by name, not a crash",
              "must be whole numbers" in (verdict(superscript) or ""), repr(verdict(superscript)))
        check("CR LF line ends fail", "LF" in (verdict(data.replace(b"\n", b"\r\n")) or ""))
        check("a file named for another dataset fails", "must be named sample.refdata" in (verdict(data, "other.refdata") or ""), repr(verdict(data, "other.refdata")))
        bad_name = fmt.emit(fmt.Export("Con", 1, fmt.digest_of("Con", 1, ()), ()))
        check("a dataset name that cannot be a file name fails", "lower-case" in (verdict(bad_name, "Con.refdata") or ""), repr(verdict(bad_name, "Con.refdata")))
        check("a name Windows reserves is refused", fmt.name_problem("con") is not None and fmt.name_problem("lpt3") is not None and fmt.name_problem("beep-codes_1") is None)
        check("a path separator in a name is refused", fmt.name_problem("a/b") is not None and fmt.name_problem("..") is not None and fmt.name_problem("a\\b") is not None)
        check("an unknown escape fails", "not an escape" in (verdict(data.replace(b"back\\\\slash", b"back\\qslash")) or ""))
        (root / "sample.refdata").write_bytes(data)
        (root / "broken.refdata").write_bytes(edited.replace(b"dataset sample", b"dataset broken"))
        problems, count = check_dirs([root, root / "absent"])
        check("a directory is checked whole, a missing one is not a fault", count == 2 and len(problems) == 1 and "broken" in problems[0], repr(problems))
        absent = root / "absent"
        req_problems, _ = check_dirs([absent], require_nonempty=[absent])
        check("a missing required directory fails by name",
              len(req_problems) == 1 and str(absent) in req_problems[0] and "required reference-data directory is missing" in req_problems[0],
              repr(req_problems))
        empty_dir = root / "empty_req"
        empty_dir.mkdir()
        empty_problems, _ = check_dirs([empty_dir], require_nonempty=[empty_dir])
        check("an empty required directory fails by name",
              len(empty_problems) == 1 and str(empty_dir) in empty_problems[0] and "holds no *.refdata files" in empty_problems[0],
              repr(empty_problems))
        dup_dir = root / "dup_req"
        dup_dir.mkdir()
        (dup_dir / "sample.refdata").write_bytes(data)
        dup_problems, dup_count = check_dirs([], require_nonempty=[dup_dir, dup_dir])
        check("duplicate required directories are checked once without inflating count",
              not dup_problems and dup_count == 1, repr((dup_problems, dup_count)))
    if failed:
        print(f"self-test: {len(failed)} failed: " + "; ".join(failed))
        return 1
    print("self-test: all pass")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(prog="refdata-verify.py", description="Check the committed reference-data exports with no database.")
    parser.add_argument("dirs", nargs="*", type=Path)
    parser.add_argument("--require-nonempty", action="append", default=[], type=Path,
                        help="Directory that must exist and hold at least one .refdata file.")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args(argv)
    if args.self_test:
        return self_test()
    problems, count = check_dirs(args.dirs or DEFAULT_DIRS, require_nonempty=args.require_nonempty)
    for problem in problems:
        print(f"refdata-verify: {problem}")
    if problems:
        print(f"refdata-verify: {len(problems)} of {count} export(s) failed; a committed export is never edited by hand: "
              "change the data in the database and run python sdk/tools/refdata/refdata.py export")
        return 1
    print(f"refdata-verify: {count} export(s) sound")
    return 0


if __name__ == "__main__":
    sys.exit(main())
