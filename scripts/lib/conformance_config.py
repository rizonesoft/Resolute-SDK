"""Shared conformance.json loader, path-containment validator, and owner-status resolver (MIT, D00 T01 s9).

Used by scripts/conformance-check.py, scripts/profile-check.py, and scripts/smoke-run.py so every
manifest field, tool name, and path is validated BEFORE any file write, cleanup, or process launch.
Standard library only.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import sys
from pathlib import Path, PurePosixPath, PureWindowsPath

SCHEMA_VERSION = 1
ALLOWED_TOP_KEYS = frozenset({"schema_version", "tools", "test_artifacts", "cmake_lists", "build_command", "build_dirs"})
REQUIRED_TOOL_KEYS = frozenset(
    {"target", "source_dir", "exe", "debug_exe", "dist_dir", "kind", "budget", "tidy_target", "shipped", "surfaces"}
)
OPTIONAL_TOOL_KEYS = frozenset({"cmake_lists"})
ALLOWED_TOOL_KEYS = REQUIRED_TOOL_KEYS | OPTIONAL_TOOL_KEYS
ALLOWED_KINDS = frozenset({"universal", "repair"})
REQUIRED_SURFACE_KEYS = frozenset({"about", "preferences"})
ALLOWED_SURFACE_ENTRY_KEYS = frozenset({"present", "menu", "command_id", "title_contains"})

SAFE_TOOL_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$")
WINDOWS_RESERVED_NAMES = frozenset(
    {"CON", "PRN", "AUX", "NUL"}
    | {f"COM{i}" for i in range(1, 10)}
    | {f"LPT{i}" for i in range(1, 10)}
)


class ConfigError(Exception):
    """Named refusal when conformance.json or conformance-owners.json is missing or invalid."""


def _no_duplicate_keys_hook(pairs: list[tuple[str, object]]) -> dict[str, object]:
    out: dict[str, object] = {}
    for k, v in pairs:
        if k in out:
            raise ConfigError(f"duplicate JSON key {k!r} in conformance manifest")
        out[k] = v
    return out


def validate_tool_name(name: object) -> str:
    if not isinstance(name, str) or not name:
        raise ConfigError(f"tool name must be a non-empty string, got {name!r}")
    if not SAFE_TOOL_NAME_RE.fullmatch(name):
        raise ConfigError(
            f"unsafe tool name {name!r}: must match {SAFE_TOOL_NAME_RE.pattern} (safe single path component)"
        )
    if name.endswith(".") or name.endswith(" "):
        raise ConfigError(f"unsafe tool name {name!r}: trailing dot or space is forbidden on Windows")
    stem = name.split(".", 1)[0].upper()
    if stem in WINDOWS_RESERVED_NAMES:
        raise ConfigError(f"unsafe tool name {name!r}: reserved Windows device name")
    return name


def normalize_rel_path(value: object, field: str) -> str:
    if not isinstance(value, str) or not value.strip():
        raise ConfigError(f"{field}: must be a non-empty relative path string")
    if "\x00" in value or any(ord(ch) < 32 for ch in value):
        raise ConfigError(f"{field}: contains control character in {value!r}")
    if value.startswith(("/", "\\")) or ":" in value:
        raise ConfigError(f"{field}: must be relative to the consumer root, not {value!r}")
    win = PureWindowsPath(value)
    if win.is_absolute() or win.drive:
        raise ConfigError(f"{field}: must be relative to the consumer root, not {value!r}")
    parts = [p for p in re.split(r"[\\/]+", value) if p != ""]
    if not parts:
        raise ConfigError(f"{field}: empty path {value!r}")
    for part in parts:
        if part in (".", ".."):
            raise ConfigError(f"{field}: '..' or '.' segment is forbidden in {value!r}")
        stem = part.split(".", 1)[0].upper()
        if stem in WINDOWS_RESERVED_NAMES:
            raise ConfigError(f"{field}: reserved Windows name {part!r} in {value!r}")
    return PurePosixPath(*parts).as_posix()


def assert_untracked_build_dir(consumer_root: Path, rel_path: str, field: str) -> None:
    """Refuse any build_dir that traverses a symlink/junction or contains git-tracked files."""
    norm = normalize_rel_path(rel_path, field)
    root_real = consumer_root.resolve()
    cur = root_real
    for seg in norm.split("/"):
        cur = cur / seg
        is_junc = hasattr(cur, "is_junction") and cur.is_junction()
        if cur.is_symlink() or is_junc or (
            cur.exists() and os.path.normcase(str(cur.resolve())) != os.path.normcase(str(cur))
        ):
            raise ConfigError(
                f"{field}: {rel_path!r} traverses a symlink or junction at {cur}; refusing to delete linked directories"
            )
    resolved = (root_real / Path(*norm.split("/"))).resolve()
    try:
        resolved.relative_to(root_real)
    except ValueError:
        raise ConfigError(f"{field}: {rel_path!r} resolves outside consumer root {root_real}") from None
    # Refuse if a directory to be deleted contains any nested .git checkout/submodule.
    if resolved.is_dir():
        for nested_git in resolved.rglob(".git"):
            rel_g = nested_git.relative_to(root_real).as_posix()
            raise ConfigError(
                f"{field}: {rel_path!r} contains nested Git checkout {rel_g!r}; refusing to delete tracked repository"
            )
    # Fail closed before repository discovery when GIT_DIR or GIT_WORK_TREE is set:
    # a detached Git directory has no .git entry inside the worktree to discover.
    for env_k, env_v in os.environ.items():
        if env_k.upper() in {"GIT_DIR", "GIT_WORK_TREE"} and env_v:
            raise ConfigError(
                f"{field}: refusing destructive cleanup while {env_k} is set in the environment; "
                "unset it before running --repro-check"
            )
    has_obj_override = any(
        env_k.upper() in {
            "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
            "GIT_COMMON_DIR", "GIT_NAMESPACE",
        } and env_v
        for env_k, env_v in os.environ.items()
    )
    # Walk upward from the target across all enclosing Git repos and inspect staged
    # regular-file entries (mode != 160000 gitlink). Skipping 160000 gitlinks prevents
    # a superproject submodule entry from blocking untracked builds inside the submodule,
    # while still catching regular files tracked in either a child or enclosing parent index.
    probe_start = resolved if resolved.is_dir() else resolved.parent
    git_roots = [p for p in (probe_start, *probe_start.parents) if (p / ".git").exists()]
    if not git_roots:
        return
    creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
    norm_cmp = (lambda s: s.lower()) if os.name == "nt" else (lambda s: s)
    git_env = {
        k: v for k, v in os.environ.items()
        if k.upper() not in {
            "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE",
            "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
            "GIT_COMMON_DIR", "GIT_NAMESPACE",
        }
    }
    raw_alt = next((v for k, v in os.environ.items() if k.upper() == "GIT_INDEX_FILE" and v), None)

    def _alt_indexes_for(g_root: Path) -> list[str]:
        if not raw_alt:
            return []
        p_alt = Path(raw_alt)
        raw_cands = [p_alt] if p_alt.is_absolute() else [root_real / p_alt, g_root / p_alt, Path.cwd() / p_alt]
        seen: set[Path] = set()
        out: list[str] = []
        for cand in raw_cands:
            if not cand.is_file():
                continue
            cand_res = cand.resolve()
            if cand_res in seen:
                continue
            seen.add(cand_res)
            # Offer every existing alternate index candidate to every enclosing repo (including
            # temporary indexes placed inside a superproject's .git directory). Cross-repo
            # disambiguation verifies blob presence and path binding below.
            out.append(str(cand_res))
        return out

    def _any_blob_in_repo(g_root: Path, oids: list[str], *, on_error: bool) -> bool:
        if not oids:
            return False
        unique_oids = sorted(set(oids))
        proc_chk = subprocess.run(
            ["git", "-C", str(g_root), "cat-file", "--batch-check=%(objecttype)"],
            input=("\n".join(unique_oids) + "\n").encode("utf-8"),
            env=git_env,
            capture_output=True,
            creationflags=creationflags,
        )
        if proc_chk.returncode != 0:
            return on_error
        lines = proc_chk.stdout.decode("utf-8", errors="replace").splitlines()
        if len(lines) != len(unique_oids):
            return on_error
        return any("missing" not in line for line in lines)

    def _other_owns_entries(other: Path, pairs: list[tuple[str, str]]) -> bool:
        oids = [oid for _, oid in pairs if oid]
        if not oids or not _any_blob_in_repo(other, oids, on_error=False):
            return False
        # Collect paths where each oid is known in `other`'s ordinary index or commit history.
        # If `other` only holds the blob at a different path (e.g., archived.bin), refuse to skip.
        unrelated_oids: set[str] = set()
        oid_set = set(oids)
        entry_map: dict[str, set[str]] = {}
        for e_path, oid in pairs:
            entry_map.setdefault(oid, set()).add(norm_cmp(e_path))
        p_idx = subprocess.run(
            ["git", "-C", str(other), "ls-files", "-s", "-z"],
            env=git_env,
            capture_output=True,
            creationflags=creationflags,
        )
        if p_idx.returncode != 0:
            return False
        for raw_rec in p_idx.stdout.decode("utf-8", errors="replace").split("\0"):
            if not raw_rec or "\t" not in raw_rec:
                continue
            meta, p_path = raw_rec.split("\t", 1)
            parts = meta.split(" ")
            if len(parts) >= 2 and parts[1] in oid_set and norm_cmp(p_path) not in entry_map[parts[1]]:
                unrelated_oids.add(parts[1])
        p_rev = subprocess.run(
            ["git", "-C", str(other), "rev-list", "--objects", "--all"],
            env=git_env,
            capture_output=True,
            creationflags=creationflags,
        )
        if p_rev.returncode != 0:
            return False
        for line in p_rev.stdout.decode("utf-8", errors="replace").splitlines():
            if " " not in line:
                continue
            r_oid, r_path = line.split(" ", 1)
            if r_oid in oid_set and norm_cmp(r_path) not in entry_map[r_oid]:
                unrelated_oids.add(r_oid)
        for e_path, oid in pairs:
            if oid not in unrelated_oids:
                continue
            # Even if `oid` also exists at another path in `other`, an exact on-disk blob match
            # at `other / e_path` confirms `other` holds that staged artifact at `e_path`.
            disk_file = other / Path(*e_path.split("/"))
            if not disk_file.is_file():
                return False
            p_ho = subprocess.run(
                ["git", "-C", str(other), "hash-object", str(disk_file)],
                env=git_env,
                capture_output=True,
                creationflags=creationflags,
            )
            if p_ho.returncode != 0 or p_ho.stdout.decode("utf-8", errors="replace").strip() != oid:
                return False
        return True

    for git_root in git_roots:
        try:
            git_rel = resolved.relative_to(git_root).as_posix()
        except ValueError:
            continue
        target_c = norm_cmp(git_rel)
        target_prefix = target_c + "/"
        q_envs: list[tuple[dict[str, str], bool]] = [(git_env, False)]
        for alt_path in _alt_indexes_for(git_root):
            q_envs.append(({**git_env, "GIT_INDEX_FILE": alt_path}, True))
        for q_env, is_alt in q_envs:
            proc = subprocess.run(
                ["git", "-C", str(git_root), "ls-files", "-s", "-z"],
                env=q_env,
                capture_output=True,
                creationflags=creationflags,
            )
            if proc.returncode != 0:
                err = proc.stderr.decode("utf-8", errors="replace").strip()
                raise ConfigError(
                    f"{field}: unable to verify git-tracked status for {git_rel!r} ({err or 'git ls-files failed'})"
                )
            tracked: list[str] = []
            tracked_pairs: list[tuple[str, str]] = []
            for raw_rec in proc.stdout.decode("utf-8", errors="replace").split("\0"):
                if not raw_rec or "\t" not in raw_rec:
                    continue
                meta, entry = raw_rec.split("\t", 1)
                parts = meta.split(" ")
                mode = parts[0]
                if mode == "160000":
                    continue
                e_c = norm_cmp(entry)
                if e_c == target_c or e_c.startswith(target_prefix) or target_c.startswith(e_c + "/"):
                    tracked.append(entry)
                    tracked_pairs.append((entry, parts[1] if len(parts) >= 2 else ""))
            if tracked:
                other_roots = [r for r in git_roots if r != git_root]
                matched_oids = [oid for _, oid in tracked_pairs if oid]
                if (
                    is_alt
                    and other_roots
                    and not has_obj_override
                    and not _any_blob_in_repo(git_root, matched_oids, on_error=True)
                    and any(_other_owns_entries(other, tracked_pairs) for other in other_roots)
                ):
                    continue
                sample = ", ".join(tracked[:3])
                more = f" (+{len(tracked) - 3} more)" if len(tracked) > 3 else ""
                raise ConfigError(
                    f"{field}: {rel_path!r} contains git-tracked file(s) ({sample}{more}); refusing to delete tracked assets"
                )


def assert_inside_root(consumer_root: Path, rel_path: str, field: str) -> Path:
    """Resolve `rel_path` under `consumer_root` and refuse if any existing component escapes via junction/symlink."""
    norm = normalize_rel_path(rel_path, field)
    root_real = consumer_root.resolve()
    candidate = root_real / Path(*norm.split("/"))
    # Walk from root down through every segment so an intermediate junction pointing outside root is caught
    # even when the final file does not yet exist.
    cur = root_real
    for seg in norm.split("/"):
        cur = cur / seg
        if cur.exists() or cur.is_symlink():
            try:
                cur.resolve().relative_to(root_real)
            except ValueError:
                raise ConfigError(f"{field}: path {rel_path!r} escapes consumer root {root_real} via link/junction") from None
    try:
        candidate.resolve().relative_to(root_real)
    except ValueError:
        raise ConfigError(f"{field}: resolved path for {rel_path!r} escapes consumer root {root_real}") from None
    return candidate


def _validate_surface_entry(raw: object, where: str) -> dict[str, object]:
    if not isinstance(raw, dict):
        raise ConfigError(f"{where}: must be an object with boolean 'present'")
    unknown = sorted(set(raw.keys()) - ALLOWED_SURFACE_ENTRY_KEYS)
    if unknown:
        raise ConfigError(f"{where}: unknown key(s): {', '.join(unknown)}")
    present = raw.get("present")
    if not isinstance(present, bool):
        raise ConfigError(f"{where}.present: must be a boolean")
    out: dict[str, object] = {"present": present}
    if "menu" in raw:
        menu = raw["menu"]
        if not isinstance(menu, list) or not menu or not all(isinstance(s, str) and s.strip() for s in menu):
            raise ConfigError(f"{where}.menu: must be a non-empty list of non-empty strings")
        out["menu"] = list(menu)
    if "command_id" in raw:
        cid = raw["command_id"]
        if cid is not None and (not isinstance(cid, int) or isinstance(cid, bool) or cid <= 0):
            raise ConfigError(f"{where}.command_id: must be a positive integer or null")
        out["command_id"] = cid
    if "title_contains" in raw:
        tc = raw["title_contains"]
        if tc is not None and (not isinstance(tc, str) or not tc.strip()):
            raise ConfigError(f"{where}.title_contains: must be a non-empty string or null")
        out["title_contains"] = tc
    return out


def load_conformance_config(
    consumer_root: Path,
    filename: str = "conformance.json",
    config_path: Path | None = None,
) -> dict[str, object]:
    """Load and strictly validate `<consumer_root>/conformance.json` (or explicit `config_path`) before any side effect."""
    root = Path(consumer_root).resolve()
    if not root.is_dir():
        raise ConfigError(f"consumer root does not exist or is not a directory: {root}")
    if config_path is not None:
        cfg_path = Path(config_path).resolve()
    else:
        cfg_path = assert_inside_root(root, filename, "conformance manifest")
    if not cfg_path.is_file():
        raise ConfigError(f"missing {filename} at {cfg_path}")
    try:
        raw_text = cfg_path.read_text(encoding="utf-8")
    except UnicodeDecodeError as exc:
        raise ConfigError(f"cannot decode {cfg_path} as UTF-8: {exc} (save conformance.json as UTF-8)") from exc
    except OSError as exc:
        raise ConfigError(f"cannot read {cfg_path}: {exc}") from exc
    try:
        data = json.loads(raw_text, object_pairs_hook=_no_duplicate_keys_hook)
    except json.JSONDecodeError as exc:
        raise ConfigError(f"malformed JSON in {cfg_path}: {exc}") from exc
    if not isinstance(data, dict):
        raise ConfigError(f"{cfg_path}: top-level value must be a JSON object")

    unknown_top = sorted(set(data.keys()) - ALLOWED_TOP_KEYS)
    if unknown_top:
        raise ConfigError(f"{cfg_path}: unknown top-level key(s): {', '.join(unknown_top)}")

    sv = data.get("schema_version")
    if not isinstance(sv, int) or isinstance(sv, bool) or sv != SCHEMA_VERSION:
        raise ConfigError(f"{cfg_path}: unsupported schema_version {sv!r} (expected {SCHEMA_VERSION})")

    raw_tools = data.get("tools")
    if not isinstance(raw_tools, dict) or not raw_tools:
        raise ConfigError(f"{cfg_path}: 'tools' must be a non-empty object")

    tools: dict[str, dict[str, object]] = {}
    seen_lower: dict[str, str] = {}
    for raw_name, raw_spec in raw_tools.items():
        name = validate_tool_name(raw_name)
        lower = name.lower()
        if lower in seen_lower:
            raise ConfigError(f"{cfg_path}: duplicate tool name ignoring case: {name!r} and {seen_lower[lower]!r}")
        seen_lower[lower] = name

        where = f"{cfg_path}: tools.{name}"
        if not isinstance(raw_spec, dict):
            raise ConfigError(f"{where}: must be an object")
        missing = sorted(REQUIRED_TOOL_KEYS - set(raw_spec.keys()))
        if missing:
            raise ConfigError(f"{where}: missing required key(s): {', '.join(missing)}")
        unknown = sorted(set(raw_spec.keys()) - ALLOWED_TOOL_KEYS)
        if unknown:
            raise ConfigError(f"{where}: unknown key(s): {', '.join(unknown)}")

        target = raw_spec["target"]
        if not isinstance(target, str) or not target.strip():
            raise ConfigError(f"{where}.target: must be a non-empty string")
        source_dir = normalize_rel_path(raw_spec["source_dir"], f"{where}.source_dir")
        assert_inside_root(root, source_dir, f"{where}.source_dir")
        exe = normalize_rel_path(raw_spec["exe"], f"{where}.exe")
        assert_inside_root(root, exe, f"{where}.exe")
        debug_exe = normalize_rel_path(raw_spec["debug_exe"], f"{where}.debug_exe")
        assert_inside_root(root, debug_exe, f"{where}.debug_exe")
        dist_dir = normalize_rel_path(raw_spec["dist_dir"], f"{where}.dist_dir")
        assert_inside_root(root, dist_dir, f"{where}.dist_dir")

        kind = raw_spec["kind"]
        if not isinstance(kind, str) or kind not in ALLOWED_KINDS:
            raise ConfigError(f"{where}.kind: must be one of {sorted(ALLOWED_KINDS)}, got {kind!r}")

        budget = raw_spec["budget"]
        if not isinstance(budget, int) or isinstance(budget, bool) or budget <= 0:
            raise ConfigError(f"{where}.budget: must be a positive integer byte budget, got {budget!r}")

        tidy_target = raw_spec["tidy_target"]
        if tidy_target is not None and (not isinstance(tidy_target, str) or not tidy_target.strip()):
            raise ConfigError(f"{where}.tidy_target: must be a non-empty string or null")

        raw_shipped = raw_spec["shipped"]
        if not isinstance(raw_shipped, list) or not raw_shipped:
            raise ConfigError(f"{where}.shipped: must be a non-empty list of relative paths")
        shipped: list[str] = []
        seen_shipped: set[str] = set()
        ship_cmp = (lambda s: s.lower()) if os.name == "nt" else (lambda s: s)
        for idx, item in enumerate(raw_shipped):
            rel = normalize_rel_path(item, f"{where}.shipped[{idx}]")
            assert_inside_root(root, rel, f"{where}.shipped[{idx}]")
            key = ship_cmp(rel)
            if key in seen_shipped:
                raise ConfigError(f"{where}.shipped[{idx}]: duplicate shipped path {rel!r}")
            seen_shipped.add(key)
            shipped.append(rel)
        if ship_cmp(exe) not in seen_shipped:
            raise ConfigError(f"{where}.shipped: must include exe {exe!r}")
        dist_cmp = dist_dir.lower() if os.name == "nt" else dist_dir
        dist_prefix = dist_cmp + "/"
        for rel in shipped:
            rel_cmp = rel.lower() if os.name == "nt" else rel
            if rel_cmp != dist_cmp and not rel_cmp.startswith(dist_prefix):
                raise ConfigError(
                    f"{where}.dist_dir: {dist_dir!r} does not cover shipped path {rel!r}"
                )

        raw_surfaces = raw_spec["surfaces"]
        if not isinstance(raw_surfaces, dict):
            raise ConfigError(f"{where}.surfaces: must be an object with keys {sorted(REQUIRED_SURFACE_KEYS)}")
        missing_surf = sorted(REQUIRED_SURFACE_KEYS - set(raw_surfaces.keys()))
        if missing_surf:
            raise ConfigError(f"{where}.surfaces: missing required key(s): {', '.join(missing_surf)}")
        unknown_surf = sorted(set(raw_surfaces.keys()) - REQUIRED_SURFACE_KEYS)
        if unknown_surf:
            raise ConfigError(f"{where}.surfaces: unknown key(s): {', '.join(unknown_surf)}")
        surfaces = {
            k: _validate_surface_entry(raw_surfaces[k], f"{where}.surfaces.{k}")
            for k in sorted(REQUIRED_SURFACE_KEYS)
        }
        if surfaces["preferences"]["present"] and not isinstance(surfaces["preferences"].get("command_id"), int):
            raise ConfigError(
                f"{where}.surfaces.preferences: positive integer command_id is required when present is true"
            )

        spec: dict[str, object] = {
            "target": target.strip(),
            "source_dir": source_dir,
            "exe": exe,
            "debug_exe": debug_exe,
            "dist_dir": dist_dir,
            "kind": kind,
            "budget": budget,
            "tidy_target": tidy_target.strip() if isinstance(tidy_target, str) else None,
            "shipped": shipped,
            "surfaces": surfaces,
        }
        if "cmake_lists" in raw_spec:
            raw_cm = raw_spec["cmake_lists"]
            if not isinstance(raw_cm, list) or not raw_cm:
                raise ConfigError(f"{where}.cmake_lists: must be a non-empty list of relative paths")
            cm_list = []
            for idx, item in enumerate(raw_cm):
                rel = normalize_rel_path(item, f"{where}.cmake_lists[{idx}]")
                assert_inside_root(root, rel, f"{where}.cmake_lists[{idx}]")
                cm_list.append(rel)
            spec["cmake_lists"] = cm_list
        tools[name] = spec

    test_artifacts: set[str] = set()
    if "test_artifacts" in data:
        raw_ta = data["test_artifacts"]
        if not isinstance(raw_ta, list):
            raise ConfigError(f"{cfg_path}: 'test_artifacts' must be a list of relative paths")
        for idx, item in enumerate(raw_ta):
            rel = normalize_rel_path(item, f"test_artifacts[{idx}]")
            assert_inside_root(root, rel, f"test_artifacts[{idx}]")
            test_artifacts.add(rel)

    top_cmake_lists: list[str] | None = None
    if "cmake_lists" in data:
        raw_cm = data["cmake_lists"]
        if not isinstance(raw_cm, list) or not raw_cm:
            raise ConfigError(f"{cfg_path}: 'cmake_lists' must be a non-empty list of relative paths")
        top_cmake_lists = []
        for idx, item in enumerate(raw_cm):
            rel = normalize_rel_path(item, f"cmake_lists[{idx}]")
            assert_inside_root(root, rel, f"cmake_lists[{idx}]")
            top_cmake_lists.append(rel)

    build_command: list[str] | None = None
    if "build_command" in data:
        raw_bc = data["build_command"]
        if not isinstance(raw_bc, list) or not raw_bc or not all(isinstance(a, str) and a.strip() for a in raw_bc):
            raise ConfigError(f"{cfg_path}: 'build_command' must be a non-empty list of non-empty strings")
        build_command = list(raw_bc)

    build_dirs: list[str] | None = None
    if "build_dirs" in data:
        raw_bd = data["build_dirs"]
        if not isinstance(raw_bd, list) or not raw_bd:
            raise ConfigError(f"{cfg_path}: 'build_dirs' must be a non-empty list of relative paths")
        protected: list[str] = [
            ".git", "scripts", "todo", "conformance.json",
            "resources", "docs", "brand", "cmake", "tests", "include", "shared", "sdk", "tools",
        ]
        for tspec in tools.values():
            protected.append(str(tspec["source_dir"]))
            for cm in tspec.get("cmake_lists", ()):
                protected.append(str(cm))
        for cm in top_cmake_lists or ():
            protected.append(str(cm))
        norm_cmp = (lambda s: s.lower()) if os.name == "nt" else (lambda s: s)
        protected_cmp = [norm_cmp(p) for p in protected]
        build_dirs = []
        for idx, item in enumerate(raw_bd):
            rel = normalize_rel_path(item, f"build_dirs[{idx}]")
            assert_inside_root(root, rel, f"build_dirs[{idx}]")
            rel_c = norm_cmp(rel)
            for p_raw, p_c in zip(protected, protected_cmp):
                if rel_c == p_c or rel_c.startswith(p_c + "/") or p_c.startswith(rel_c + "/"):
                    raise ConfigError(
                        f"{cfg_path}: build_dirs[{idx}] ({rel!r}) overlaps protected path {p_raw!r}"
                    )
            build_dirs.append(rel)

    return {
        "schema_version": SCHEMA_VERSION,
        "root": root,
        "path": cfg_path,
        "tools": tools,
        "test_artifacts": test_artifacts,
        "cmake_lists": top_cmake_lists,
        "build_command": build_command,
        "build_dirs": build_dirs,
    }


def make_owner_resolver(
    sdk_root: Path,
    todo_root: Path | None = None,
    moved_details: dict[str, str] | None = None,
):
    """Return a callable `resolve(ref) -> 'shipped' | 'open' | 'moved' | None`.

    When `todo_root` is provided, resolves live against `<todo_root>/scripts/todo-graph.py`.
    Otherwise reads the authoritative `<sdk_root>/docs/conformance-owners.json` manifest shipped
    beside `docs/conformance-profile.md`.
    If `moved_details` is supplied, moved destinations (from `todo-graph.py` output or manifest
    `moved_to`) are recorded under `moved_details[ref]`.
    """
    cache: dict[str, str | None] = {}

    if todo_root is not None:
        troot = Path(todo_root).resolve()
        graph = troot / "scripts" / "todo-graph.py"
        if not graph.is_file():
            raise ConfigError(f"--todo-root {troot} has no scripts/todo-graph.py")

        def _resolve_graph(ref: str) -> str | None:
            if ref in cache:
                return cache[ref]
            creationflags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
            r = subprocess.run(
                [sys.executable, str(graph), "resolve", ref],
                cwd=troot,
                capture_output=True,
                text=True,
                creationflags=creationflags,
            )
            if r.returncode == 3:
                val: str | None = "shipped"
            elif r.returncode in (0, 4):
                val = "open"
            elif r.returncode == 5:
                val = "moved"
                if moved_details is not None:
                    dest = ""
                    for line in (r.stdout or "").splitlines():
                        m = re.search(r"\bto\s+(\S+)", line)
                        if m:
                            dest = m.group(1)
                            break
                    moved_details[ref] = dest
            elif r.returncode == 1:
                val = None
            else:
                raise ConfigError(f"todo-graph resolve {ref!r} failed (exit {r.returncode}): {r.stderr.strip()}")
            cache[ref] = val
            return val

        return _resolve_graph

    owners_path = Path(sdk_root).resolve() / "docs" / "conformance-owners.json"
    if not owners_path.is_file():
        raise ConfigError(f"missing authoritative owner manifest {owners_path}")
    try:
        payload = json.loads(owners_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ConfigError(f"cannot load {owners_path}: {exc}") from exc
    if not isinstance(payload, dict) or payload.get("schema_version") != 1 or not isinstance(payload.get("owners"), dict):
        raise ConfigError(f"invalid schema in {owners_path}")
    owners = payload["owners"]
    moved_to = payload.get("moved_to", {}) if isinstance(payload.get("moved_to"), dict) else {}
    for ref, st in owners.items():
        if st not in ("shipped", "open", "moved"):
            raise ConfigError(f"{owners_path}: invalid status {st!r} for {ref!r}")

    def _resolve_manifest(ref: str) -> str | None:
        st = owners.get(ref)
        if st == "moved" and moved_details is not None:
            moved_details[ref] = str(moved_to.get(ref, ""))
        return st

    return _resolve_manifest
