#!/usr/bin/env python3
"""Compare rendered golden PNGs against a git baseline for palette-only invariance.

Verifies exact filename-set equality, successful PNG decoding, identical
dimensions, identical foreground bounding boxes, zero outer foreground-vs-ground
hard mask differences, and zero internal edge-map (4-neighbor gradient) hard
differences so any 1px layout shift (including an interior glyph moving inside
an unchanged filled button) fails closed.
"""

from __future__ import annotations

import argparse
import io
import subprocess
import sys
from pathlib import Path
from typing import Iterable

from PIL import Image, UnidentifiedImageError


def _pixel_list(img: Image.Image) -> list[tuple[int, int, int, int]]:
    rgba = img.convert("RGBA")
    if hasattr(rgba, "get_flattened_data"):
        return list(rgba.get_flattened_data())
    return list(rgba.getdata())


def _max_channel_delta(a: tuple[int, int, int, int], b: tuple[int, int, int, int]) -> int:
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2]))


def _edge_gradients(px: list[tuple[int, int, int, int]], w: int, h: int) -> list[int]:
    grads = [0] * (w * h)
    for y in range(h):
        row = y * w
        for x in range(w):
            p = px[row + x]
            m = 0
            if x + 1 < w:
                d = _max_channel_delta(p, px[row + x + 1])
                if d > m:
                    m = d
            if y + 1 < h:
                d = _max_channel_delta(p, px[row + w + x])
                if d > m:
                    m = d
            grads[row + x] = m
    return grads


def _bbox(mask: list[bool], w: int) -> tuple[int, int, int, int] | None:
    min_x = w
    max_x = -1
    min_y = len(mask) // w if w else 0
    max_y = -1
    for idx, val in enumerate(mask):
        if not val:
            continue
        x = idx % w
        y = idx // w
        if x < min_x:
            min_x = x
        if x > max_x:
            max_x = x
        if y < min_y:
            min_y = y
        if y > max_y:
            max_y = y
    if max_x < 0:
        return None
    return (min_x, min_y, max_x, max_y)


def compare_images(
    old_img: Image.Image,
    new_img: Image.Image,
    *,
    core_threshold: int = 8,
) -> list[str]:
    """Return a list of geometry defects between old_img and new_img (empty if identical)."""
    if old_img.size != new_img.size:
        return [f"size mismatch: {old_img.size[0]}x{old_img.size[1]} != {new_img.size[0]}x{new_img.size[1]}"]

    w, h = old_img.size
    old_px = _pixel_list(old_img)
    new_px = _pixel_list(new_img)
    if not old_px:
        return ["empty image"]

    old_bg = old_px[0]
    new_bg = new_px[0]

    old_any = [_max_channel_delta(p, old_bg) > 0 for p in old_px]
    new_any = [_max_channel_delta(p, new_bg) > 0 for p in new_px]
    old_core = [_max_channel_delta(p, old_bg) > core_threshold for p in old_px]
    new_core = [_max_channel_delta(p, new_bg) > core_threshold for p in new_px]

    reasons: list[str] = []
    ob = _bbox(old_core, w)
    nb = _bbox(new_core, w)
    if ob != nb:
        reasons.append(f"foreground bbox changed: {ob} != {nb}")

    fg_hard = sum(
        1
        for oc, na, nc, oa in zip(old_core, new_any, new_core, old_any)
        if (oc and not na) or (nc and not oa)
    )
    if fg_hard > 0:
        reasons.append(f"foreground mask hard diff: {fg_hard} pixel(s)")

    old_edges = _edge_gradients(old_px, w, h)
    new_edges = _edge_gradients(new_px, w, h)
    edge_hard = sum(
        1
        for og, ng in zip(old_edges, new_edges)
        if (og > core_threshold and ng == 0) or (ng > core_threshold and og == 0)
    )
    if edge_hard > 0:
        reasons.append(f"internal edge hard diff: {edge_hard} pixel(s)")

    return reasons


def compare_directories(
    old_dir: Path,
    new_dir: Path,
    *,
    expect_count: int | None = None,
    core_threshold: int = 8,
) -> tuple[int, list[str]]:
    """Compare all *.png files in old_dir vs new_dir. Returns (compared_count, errors)."""
    old_files = sorted(p.name for p in old_dir.glob("*.png"))
    new_files = sorted(p.name for p in new_dir.glob("*.png"))

    errors: list[str] = []
    if old_files != new_files:
        only_old = sorted(set(old_files) - set(new_files))
        only_new = sorted(set(new_files) - set(old_files))
        if only_old:
            errors.append(f"missing in current: {', '.join(only_old)}")
        if only_new:
            errors.append(f"unexpected in current: {', '.join(only_new)}")
        return (0, errors)

    if expect_count is not None and len(new_files) != expect_count:
        errors.append(f"expected {expect_count} PNGs, found {len(new_files)}")
        return (0, errors)

    compared = 0
    for name in new_files:
        try:
            with Image.open(old_dir / name) as old_img:
                old_img.load()
                with Image.open(new_dir / name) as new_img:
                    new_img.load()
                    reasons = compare_images(old_img, new_img, core_threshold=core_threshold)
        except (OSError, UnidentifiedImageError, ValueError) as exc:
            errors.append(f"{name}: decode failed ({exc})")
            continue
        compared += 1
        if reasons:
            errors.append(f"{name}: {'; '.join(reasons)}")

    return (compared, errors)


def compare_git_baseline(
    repo_root: Path,
    baseline_ref: str,
    golden_rel: str,
    *,
    expect_count: int | None = None,
    core_threshold: int = 8,
) -> tuple[int, list[str]]:
    """Compare golden PNGs at git baseline_ref against working tree golden_rel."""
    prefix = golden_rel.strip("/").rstrip("/")
    baseline_list_proc = subprocess.run(
        ["git", "ls-tree", "-r", "--name-only", baseline_ref, "--", prefix],
        cwd=repo_root,
        capture_output=True,
        text=True,
        check=False,
    )
    if baseline_list_proc.returncode != 0:
        return (0, [f"git ls-tree failed for {baseline_ref}: {baseline_list_proc.stderr.strip()}"])

    old_paths = sorted(p for p in baseline_list_proc.stdout.splitlines() if p.endswith(".png"))
    new_dir = repo_root / prefix
    new_paths = sorted(f"{prefix}/{p.name}" for p in new_dir.glob("*.png"))

    errors: list[str] = []
    if old_paths != new_paths:
        only_old = sorted(set(old_paths) - set(new_paths))
        only_new = sorted(set(new_paths) - set(old_paths))
        if only_old:
            errors.append(f"missing in working tree: {', '.join(only_old)}")
        if only_new:
            errors.append(f"unexpected in working tree: {', '.join(only_new)}")
        return (0, errors)

    if expect_count is not None and len(new_paths) != expect_count:
        errors.append(f"expected {expect_count} PNGs, found {len(new_paths)}")
        return (0, errors)

    compared = 0
    for rel in new_paths:
        show_proc = subprocess.run(
            ["git", "show", f"{baseline_ref}:{rel}"],
            cwd=repo_root,
            capture_output=True,
            check=False,
        )
        if show_proc.returncode != 0:
            errors.append(f"{rel}: git show failed ({show_proc.stderr.decode('utf-8', 'replace').strip()})")
            continue
        try:
            with Image.open(io.BytesIO(show_proc.stdout)) as old_img:
                old_img.load()
                with Image.open(repo_root / rel) as new_img:
                    new_img.load()
                    reasons = compare_images(old_img, new_img, core_threshold=core_threshold)
        except (OSError, UnidentifiedImageError, ValueError) as exc:
            errors.append(f"{rel}: decode failed ({exc})")
            continue
        compared += 1
        if reasons:
            errors.append(f"{rel}: {'; '.join(reasons)}")

    return (compared, errors)


def main(argv: Iterable[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Verify palette-only golden geometry invariance.")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--baseline", help="Git commit/ref to compare working-tree goldens against.")
    mode.add_argument("--old-dir", type=Path, help="Baseline directory of golden PNGs.")
    parser.add_argument("--new-dir", type=Path, help="Current directory of golden PNGs (with --old-dir).")
    parser.add_argument("--golden-dir", default="tests/golden", help="Repo-relative golden path (with --baseline).")
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--expect-count", type=int, default=None, help="Exact expected number of PNG comparisons.")
    parser.add_argument("--core-threshold", type=int, default=8, help="Channel delta threshold for core edges/shapes.")
    args = parser.parse_args(list(argv) if argv is not None else None)

    if args.baseline:
        compared, errors = compare_git_baseline(
            args.repo_root,
            args.baseline,
            args.golden_dir,
            expect_count=args.expect_count,
            core_threshold=args.core_threshold,
        )
    else:
        if args.new_dir is None:
            parser.error("--new-dir is required when using --old-dir")
        compared, errors = compare_directories(
            args.old_dir,
            args.new_dir,
            expect_count=args.expect_count,
            core_threshold=args.core_threshold,
        )

    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        print(f"golden-geometry-check: {len(errors)} failure(s) across {compared} compared golden(s)", file=sys.stderr)
        return 1

    print(f"golden-geometry-check: {compared}/{compared} goldens geometry-identical (0 shape/edge changes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
