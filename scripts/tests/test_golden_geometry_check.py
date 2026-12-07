import importlib.util
import io
import subprocess
import tempfile
import unittest
from pathlib import Path

from PIL import Image, ImageDraw, UnidentifiedImageError

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
SCRIPT_PATH = REPO_ROOT / "scripts" / "golden-geometry-check.py"

spec = importlib.util.spec_from_file_location("golden_geometry_check", SCRIPT_PATH)
assert spec is not None and spec.loader is not None
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)


def _draw_button_with_glyph(
    bg: tuple[int, int, int, int],
    fill: tuple[int, int, int, int],
    glyph: tuple[int, int, int, int],
    glyph_dx: int = 0,
    size: tuple[int, int] = (64, 32),
) -> Image.Image:
    img = Image.new("RGBA", size, bg)
    draw = ImageDraw.Draw(img)
    # Filled button interior
    draw.rectangle([8, 4, 56, 28], fill=fill)
    # Interior glyph (a 6x10 bar strictly inside the filled button)
    draw.rectangle([28 + glyph_dx, 11, 34 + glyph_dx, 21], fill=glyph)
    return img


def _encode_image(img: Image.Image, fmt: str = "PNG") -> io.BytesIO:
    buf = io.BytesIO()
    img.save(buf, format=fmt)
    buf.seek(0)
    return buf


class InMemoryGoldenGeometryCheckTests(unittest.TestCase):
    """Filesystem-write-free tests that run cleanly in read-only sandboxes."""

    def test_palette_only_recolor_passes(self) -> None:
        old_img = _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255))
        new_img = _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255))
        self.assertEqual(mod.compare_images(old_img, new_img), [])

    def test_outer_border_recolor_across_delta_8_boundary_passes(self) -> None:
        old_img = Image.new("RGBA", (16, 16), (100, 100, 100, 255))
        new_img = Image.new("RGBA", (16, 16), (100, 100, 100, 255))
        for x in range(2, 14):
            old_img.putpixel((x, 2), (109, 109, 109, 255))
            new_img.putpixel((x, 2), (108, 108, 108, 255))
        self.assertEqual(mod.compare_images(old_img, new_img), [])

    def test_interior_glyph_shift_inside_unchanged_button_fails(self) -> None:
        old_img = _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255), glyph_dx=0)
        new_img = _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255), glyph_dx=1)
        reasons = mod.compare_images(old_img, new_img)
        self.assertTrue(reasons)
        self.assertTrue(any("internal edge hard diff" in r for r in reasons))

    def test_single_direction_interior_edge_erasure_on_real_sidebar_fails(self) -> None:
        sidebar_path = REPO_ROOT / "tests" / "golden" / "sidebar-dark-96.png"
        self.assertTrue(sidebar_path.is_file())
        with mod._open_png(sidebar_path) as orig:
            mutated = orig.copy()
            mutated.putpixel((19, 22), orig.getpixel((20, 22)))
            reasons = mod.compare_images(orig, mutated)
        self.assertEqual(reasons, ["internal edge hard diff: right=1 bottom=0 pixel(s)"])

    def test_subtle_low_contrast_mark_shift_fails(self) -> None:
        old_img = Image.new("RGBA", (32, 32), (20, 20, 20, 255))
        new_img = Image.new("RGBA", (32, 32), (20, 20, 20, 255))
        for img in (old_img, new_img):
            draw = ImageDraw.Draw(img)
            draw.rectangle([4, 4, 27, 27], fill=(100, 100, 100, 255))
            img.putpixel((1, 1), (250, 250, 250, 255))
        old_img.putpixel((12, 12), (106, 106, 106, 255))
        new_img.putpixel((13, 12), (106, 106, 106, 255))
        reasons = mod.compare_images(old_img, new_img)
        self.assertTrue(reasons)

    def test_dimension_change_fails(self) -> None:
        old_img = _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255), size=(64, 32))
        new_img = _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255), size=(66, 32))
        reasons = mod.compare_images(old_img, new_img)
        self.assertTrue(reasons)
        self.assertTrue(any("size mismatch" in r for r in reasons))

    def test_open_png_bytes_io_accepts_png_and_rejects_bmp_and_corrupt(self) -> None:
        sample = _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255))
        with mod._open_png(_encode_image(sample, "PNG")) as loaded:
            self.assertEqual(loaded.format, "PNG")
            self.assertEqual(loaded.size, sample.size)
            self.assertEqual(mod.compare_images(sample, loaded), [])

        # Valid BMP bytes are decodable by Pillow in general, so _open_png must explicitly reject them.
        bmp_buf = _encode_image(sample.convert("RGB"), "BMP")
        with Image.open(io.BytesIO(bmp_buf.getvalue())) as sanity:
            self.assertEqual(sanity.format, "BMP")
            sanity.load()
        with self.assertRaises((UnidentifiedImageError, ValueError)):
            mod._open_png(bmp_buf)

        with self.assertRaises((UnidentifiedImageError, ValueError)):
            mod._open_png(io.BytesIO(b"not a png"))


class GoldenGeometryCheckTests(unittest.TestCase):
    def test_palette_only_recolor_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255)).save(
                old_dir / "toolbar-dark-96.png"
            )
            _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255)).save(
                new_dir / "toolbar-dark-96.png"
            )
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 0)

    def test_outer_border_recolor_across_delta_8_boundary_passes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            old_img = Image.new("RGBA", (16, 16), (100, 100, 100, 255))
            new_img = Image.new("RGBA", (16, 16), (100, 100, 100, 255))
            # Outer border changes from delta 9 to delta 8 on identical geometry.
            for x in range(2, 14):
                old_img.putpixel((x, 2), (109, 109, 109, 255))
                new_img.putpixel((x, 2), (108, 108, 108, 255))
            old_img.save(old_dir / "border.png")
            new_img.save(new_dir / "border.png")
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 0)

    def test_interior_glyph_shift_inside_unchanged_button_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255), glyph_dx=0).save(
                old_dir / "toolbar-dark-96.png"
            )
            # Outer button outline and bounding box stay identical; interior glyph shifts right by 1px.
            _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255), glyph_dx=1).save(
                new_dir / "toolbar-dark-96.png"
            )
            compared, errors = mod.compare_directories(old_dir, new_dir, expect_count=1)
            self.assertEqual(compared, 1)
            self.assertTrue(errors)
            self.assertIn("internal edge hard diff", errors[0])
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 1)

    def test_single_direction_interior_edge_erasure_on_real_sidebar_fails(self) -> None:
        sidebar_path = REPO_ROOT / "tests" / "golden" / "sidebar-dark-96.png"
        self.assertTrue(sidebar_path.is_file())
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            with Image.open(sidebar_path) as orig:
                orig.load()
                orig.save(old_dir / "sidebar-dark-96.png")
                mutated = orig.copy()
                # Erase only the right-hand edge at (19, 22) while keeping a surviving bottom edge.
                mutated.putpixel((19, 22), orig.getpixel((20, 22)))
                mutated.save(new_dir / "sidebar-dark-96.png")
            compared, errors = mod.compare_directories(old_dir, new_dir, expect_count=1)
            self.assertEqual(compared, 1)
            self.assertTrue(errors)
            self.assertIn("right=1", errors[0])
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 1)

    def test_subtle_low_contrast_mark_shift_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            # High-contrast image elsewhere, with a subtle delta-6 mark inside a filled region shifted by 1px.
            old_img = Image.new("RGBA", (32, 32), (20, 20, 20, 255))
            new_img = Image.new("RGBA", (32, 32), (20, 20, 20, 255))
            for img in (old_img, new_img):
                draw = ImageDraw.Draw(img)
                draw.rectangle([4, 4, 27, 27], fill=(100, 100, 100, 255))
                img.putpixel((1, 1), (250, 250, 250, 255))
            old_img.putpixel((12, 12), (106, 106, 106, 255))
            new_img.putpixel((13, 12), (106, 106, 106, 255))
            old_img.save(old_dir / "subtle.png")
            new_img.save(new_dir / "subtle.png")
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 1)

    def test_missing_pair_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255)).save(
                old_dir / "a.png"
            )
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir)])
            self.assertEqual(rc, 1)

    def test_missing_or_empty_directories_fail_without_expect_count(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing_a = Path(tmp) / "does-not-exist-1"
            missing_b = Path(tmp) / "does-not-exist-2"
            self.assertEqual(mod.main(["--old-dir", str(missing_a), "--new-dir", str(missing_b)]), 1)

            empty_a = Path(tmp) / "empty-1"
            empty_b = Path(tmp) / "empty-2"
            empty_a.mkdir()
            empty_b.mkdir()
            self.assertEqual(mod.main(["--old-dir", str(empty_a), "--new-dir", str(empty_b)]), 1)

    def test_unreadable_png_and_non_png_format_fail(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            sample = _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255))
            sample.save(old_dir / "a.png")
            (new_dir / "a.png").write_bytes(b"not a png")
            self.assertEqual(
                mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"]),
                1,
            )

            # A valid BMP saved under a .png filename must still be rejected.
            sample.convert("RGB").save(new_dir / "a.png", format="BMP")
            self.assertEqual(
                mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"]),
                1,
            )

    def test_dimension_change_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255), size=(64, 32)).save(
                old_dir / "a.png"
            )
            _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255), size=(66, 32)).save(
                new_dir / "a.png"
            )
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 1)

    def test_git_baseline_reads_committed_target_not_working_tree(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            repo = Path(tmp)
            golden_dir = repo / "tests" / "golden"
            golden_dir.mkdir(parents=True)

            def git(*args: str) -> str:
                proc = subprocess.run(
                    ["git", *args],
                    cwd=repo,
                    capture_output=True,
                    text=True,
                    check=True,
                )
                return proc.stdout.strip()

            git("init")
            git("config", "user.email", "test@example.com")
            git("config", "user.name", "Test")

            _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255), glyph_dx=0).save(
                golden_dir / "btn.png"
            )
            git("add", "tests/golden/btn.png")
            git("commit", "-m", "base")
            base_sha = git("rev-parse", "HEAD")

            # Commit a broken shifted glyph in HEAD.
            _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255), glyph_dx=1).save(
                golden_dir / "btn.png"
            )
            git("add", "tests/golden/btn.png")
            git("commit", "-m", "shifted")

            # Overwrite the working-tree file with a good unshifted recolour; --baseline must still fail on HEAD.
            _draw_button_with_glyph((23, 25, 30, 255), (35, 38, 45, 255), (236, 234, 229, 255), glyph_dx=0).save(
                golden_dir / "btn.png"
            )
            rc = mod.main(
                [
                    "--baseline",
                    base_sha,
                    "--target",
                    "HEAD",
                    "--repo-root",
                    str(repo),
                    "--expect-count",
                    "1",
                ]
            )
            self.assertEqual(rc, 1)


if __name__ == "__main__":
    unittest.main()
