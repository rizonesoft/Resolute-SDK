import importlib.util
import tempfile
import unittest
from pathlib import Path

from PIL import Image, ImageDraw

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

    def test_unreadable_png_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            old_dir = Path(tmp) / "old"
            new_dir = Path(tmp) / "new"
            old_dir.mkdir()
            new_dir.mkdir()
            _draw_button_with_glyph((30, 30, 30, 255), (45, 45, 45, 255), (230, 230, 230, 255)).save(
                old_dir / "a.png"
            )
            (new_dir / "a.png").write_bytes(b"not a png")
            rc = mod.main(["--old-dir", str(old_dir), "--new-dir", str(new_dir), "--expect-count", "1"])
            self.assertEqual(rc, 1)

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


if __name__ == "__main__":
    unittest.main()
