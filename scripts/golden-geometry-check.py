#!/usr/bin/env python3
"""Compare rendered golden PNGs against a git baseline for palette-only invariance.

Verifies exact filename-set equality, strict PNG decoding, identical dimensions,
threshold-free foreground mask and bounding-box equality, and independent right
and bottom directional edge-map invariance (using local 3x3 contrast so subtle
low-contrast marks cannot hide behind a fixed threshold and single-direction
edge erasures cannot hide behind a surviving perpendicular edge).
"""

from __future__ import annotations

import argparse
import io
import subprocess
import sys
from pathlib import Path
from typing import Iterable

from PIL import Image, UnidentifiedImageError


def _open_png(source: Path | io.BytesIO) -> Image.Image:
    img = Image.open(source, formats=("PNG",))
    if img.format != "PNG":
        img.close()
        raise ValueError(f"expected PNG format, got {img.format!r}")
    img.load()
    return img


def _pixel_list(img: Image.Image) -> list[tuple[int, int, int, int]]:
    rgba = img.convert("RGBA")
    if hasattr(rgba, "get_flattened_data"):
        return list(rgba.get_flattened_data())
    return list(rgba.getdata())


def _max_channel_delta(a: tuple[int, int, int, int], b: tuple[int, int, int, int]) -> int:
    return max(abs(a[0] - b[0]), abs(a[1] - b[1]), abs(a[2] - b[2]))


def _local_contrast(px: list[tuple[int, int, int, int]], w: int, h: int, x: int, y: int) -> int:
    p0 = px[y * w + x]
    best = 0
    y0 = 0 if y == 0 else y - 1
    y1 = h if y + 2 > h else y + 2
    x0 = 0 if x == 0 else x - 1
    x1 = w if x + 2 > w else x + 2
    for yy in range(y0, y1):
        row = yy * w
        for xx in range(x0, x1):
            d = _max_channel_delta(p0, px[row + xx])
            if d > best:
                best = d
    return best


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
    quant_cap: int = 8,
    quant_ratio: float = 0.15,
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

    # Exact threshold-free foreground mask and bounding box: palette contrast cannot shift bounds.
    old_fg = [p != old_bg for p in old_px]
    new_fg = [p != new_bg for p in new_px]

    reasons: list[str] = []
    ob = _bbox(old_fg, w)
    nb = _bbox(new_fg, w)
    if ob != nb:
        reasons.append(f"foreground bbox changed: {ob} != {nb}")

    fg_diff = sum(1 for a, b in zip(old_fg, new_fg) if a != b)
    if fg_diff > 0:
        reasons.append(f"foreground mask diff: {fg_diff} pixel(s)")

    # Independent right and bottom neighbor edge comparison with local-contrast quantization allowance.
    right_diff = 0
    bottom_diff = 0
    for y in range(h):
        row = y * w
        for x in range(w):
            if x + 1 < w:
                da = _max_channel_delta(old_px[row + x], old_px[row + x + 1])
                db = _max_channel_delta(new_px[row + x], new_px[row + x + 1])
                if (da > 0) != (db > 0):
                    if da > 0:
                        lc = max(_local_contrast(old_px, w, h, x, y), _local_contrast(old_px, w, h, x + 1, y))
                        if da > min(quant_cap, int(lc * quant_ratio)):
                            right_diff += 1
                    else:
                        lc = max(_local_contrast(new_px, w, h, x, y), _local_contrast(new_px, w, h, x + 1, y))
                        if db > min(quant_cap, int(lc * quant_ratio)):
                            right_diff += 1
            if y + 1 < h:
                da = _max_channel_delta(old_px[row + x], old_px[row + w + x])
                db = _max_channel_delta(new_px[row + x], new_px[row + w + x])
                if (da > 0) != (db > 0):
                    if da > 0:
                        lc = max(_local_contrast(old_px, w, h, x, y), _local_contrast(old_px, w, h, x, y + 1))
                        if da > min(quant_cap, int(lc * quant_ratio)):
                            bottom_diff += 1
                    else:
                        lc = max(_local_contrast(new_px, w, h, x, y), _local_contrast(new_px, w, h, x, y + 1))
                        if db > min(quant_cap, int(lc * quant_ratio)):
                            bottom_diff += 1

    if right_diff > 0 or bottom_diff > 0:
        reasons.append(
            f"internal edge hard diff: right={right_diff} bottom={bottom_diff} pixel(s)"
        )

    return reasons


def compare_directories(
    old_dir: Path,
    new_dir: Path,
    *,
    expect_count: int | None = None,
    quant_cap: int = 8,
) -> tuple[int, list[str]]:
    """Compare all *.png files in old_dir vs new_dir. Returns (compared_count, errors)."""
    errors: list[str] = []
    if not old_dir.is_dir():
        errors.append(f"baseline directory does not exist: {old_dir}")
    if not new_dir.is_dir():
        errors.append(f"current directory does not exist: {new_dir}")
    if errors:
        return (0, errors)

    old_files = sorted(p.name for p in old_dir.glob("*.png"))
    new_files = sorted(p.name for p in new_dir.glob("*.png"))

    if old_files != new_files:
        only_old = sorted(set(old_files) - set(new_files))
        only_new = sorted(set(new_files) - set(old_files))
        if only_old:
            errors.append(f"missing in current: {', '.join(only_old)}")
        if only_new:
            errors.append(f"unexpected in current: {', '.join(only_new)}")
        return (0, errors)

    if not new_files:
        errors.append("no PNG files found to compare")
        return (0, errors)

    if expect_count is not None and len(new_files) != expect_count:
        errors.append(f"expected {expect_count} PNGs, found {len(new_files)}")
        return (0, errors)

    compared = 0
    for name in new_files:
        try:
            with _open_png(old_dir / name) as old_img:
                with _open_png(new_dir / name) as new_img:
                    reasons = compare_images(old_img, new_img, quant_cap=quant_cap)
        except (OSError, UnidentifiedImageError, ValueError) as exc:
            errors.append(f"{name}: decode failed ({exc})")
            continue
        compared += 1
        if reasons:
            errors.append(f"{name}: {'; '.join(reasons)}")

    return (compared, errors)


def _resolve_commit(repo_root: Path, ref: str) -> tuple[str | None, str | None]:
    proc = subprocess.run(
        ["git", "rev-parse", "--verify", f"{ref}^{{commit}}"],
        cwd=repo_root,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        return (None, f"git rev-parse failed for {ref}: {proc.stderr.strip()}")
    return (proc.stdout.strip(), None)


def _list_git_pngs(repo_root: Path, commit_sha: str, prefix: str) -> tuple[list[str] | None, str | None]:
    proc = subprocess.run(
        ["git", "ls-tree", "-r", "--name-only", commit_sha, "--", prefix],
        cwd=repo_root,
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        return (None, f"git ls-tree failed for {commit_sha}: {proc.stderr.strip()}")
    return (sorted(p for p in proc.stdout.splitlines() if p.endswith(".png")), None)


def _read_git_blob(repo_root: Path, commit_sha: str, rel: str) -> tuple[bytes | None, str | None]:
    proc = subprocess.run(
        ["git", "show", f"{commit_sha}:{rel}"],
        cwd=repo_root,
        capture_output=True,
        check=False,
    )
    if proc.returncode != 0:
        return (None, proc.stderr.decode("utf-8", "replace").strip())
    return (proc.stdout, None)


def compare_git_baseline(
    repo_root: Path,
    baseline_ref: str,
    golden_rel: str,
    *,
    target_ref: str = "HEAD",
    expect_count: int | None = None,
    quant_cap: int = 8,
) -> tuple[int, list[str]]:
    """Compare golden PNGs at git baseline_ref against committed target_ref."""
    prefix = golden_rel.strip("/").rstrip("/")
    base_sha, err = _resolve_commit(repo_root, baseline_ref)
    if err or base_sha is None:
        return (0, [err or f"could not resolve {baseline_ref}"])
    target_sha, err = _resolve_commit(repo_root, target_ref)
    if err or target_sha is None:
        return (0, [err or f"could not resolve {target_ref}"])

    old_paths, err = _list_git_pngs(repo_root, base_sha, prefix)
    if err or old_paths is None:
        return (0, [err or "git ls-tree failed"])
    new_paths, err = _list_git_pngs(repo_root, target_sha, prefix)
    if err or new_paths is None:
        return (0, [err or "git ls-tree failed"])

    errors: list[str] = []
    if old_paths != new_paths:
        only_old = sorted(set(old_paths) - set(new_paths))
        only_new = sorted(set(new_paths) - set(old_paths))
        if only_old:
            errors.append(f"missing in {target_ref}: {', '.join(only_old)}")
        if only_new:
            errors.append(f"unexpected in {target_ref}: {', '.join(only_new)}")
        return (0, errors)

    if not new_paths:
        errors.append(f"no PNG files found under {prefix} at {target_ref}")
        return (0, errors)

    if expect_count is not None and len(new_paths) != expect_count:
        errors.append(f"expected {expect_count} PNGs, found {len(new_paths)}")
        return (0, errors)

    compared = 0
    for rel in new_paths:
        old_bytes, err = _read_git_blob(repo_root, base_sha, rel)
        if err or old_bytes is None:
            errors.append(f"{rel}: git show baseline failed ({err})")
            continue
        new_bytes, err = _read_git_blob(repo_root, target_sha, rel)
        if err or new_bytes is None:
            errors.append(f"{rel}: git show target failed ({err})")
            continue
        try:
            with _open_png(io.BytesIO(old_bytes)) as old_img:
                with _open_png(io.BytesIO(new_bytes)) as new_img:
                    reasons = compare_images(old_img, new_img, quant_cap=quant_cap)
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
    mode.add_argument("--baseline", help="Git commit/ref to compare target-ref goldens against.")
    mode.add_argument("--old-dir", type=Path, help="Baseline directory of golden PNGs.")
    parser.add_argument("--target", default="HEAD", help="Target git commit/ref (with --baseline; default HEAD).")
    parser.add_argument("--new-dir", type=Path, help="Current directory of golden PNGs (with --old-dir).")
    parser.add_argument("--golden-dir", default="tests/golden", help="Repo-relative golden path (with --baseline).")
    parser.add_argument("--repo-root", type=Path, default=Path(__file__).resolve().parent.parent)
    parser.add_argument("--expect-count", type=int, default=None, help="Exact expected number of PNG comparisons.")
    parser.add_argument(
        "--quant-cap",
        type=int,
        default=8,
        help="Maximum 8-bit AA quantization channel delta allowed (scaled by local 3x3 contrast).",
    )
    args = parser.parse_args(list(argv) if argv is not None else None)

    if args.baseline:
        compared, errors = compare_git_baseline(
            args.repo_root,
            args.baseline,
            args.golden_dir,
            target_ref=args.target,
            expect_count=args.expect_count,
            quant_cap=args.quant_cap,
        )
    else:
        if args.new_dir is None:
            parser.error("--new-dir is required when using --old-dir")
        compared, errors = compare_directories(
            args.old_dir,
            args.new_dir,
            expect_count=args.expect_count,
            quant_cap=args.quant_cap,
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
