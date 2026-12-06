# Theme Palette Captures (`D01 T01 §1`)

Rendered composite captures of the ResoluteUI shared controls (`Toolbar`, `Sidebar`, `ListView`, `StatusBar`) at 96 DPI (640x420) using the `DESIGN.md` section 3 warm neutral ramp and Amber no-accent fallback:

- `theme-palette-light.png`: Light theme (`background` `#F6F5F2`, `surface` `#ECEAE5`, `toolbar` `#FCFBF9`, `statusBar` `#E8E6E0`, `accent` fallback `#8A5A00`).
- `theme-palette-dark.png`: Dark theme (`background` `#17191E`, `surface` `#1F2228`, `toolbar` `#23262D`, `statusBar` `#1B1D22`, `accent` fallback `#FFB020`).

## Provenance

- Produced by `Composite window renders warm ramp in both themes with pixel read-back` in `tests/ui_render_test.cpp` through Direct2D software WIC bitmap rendering (`RenderTo`, 96 DPI, grayscale text antialiasing).
- Regenerated only with `RESOLUTE_UPDATE_GOLDENS=1` scoped to a single capture run of `reskit\cmake\bin\ctest.exe --preset debug -L render`, and pixel-compared with `RESOLUTE_UPDATE_GOLDENS` unset on every Debug and Release test run.
