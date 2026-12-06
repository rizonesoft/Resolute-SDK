# ToolWindow Host Captures

Provenance for the four `ToolWindow` host captures committed by `D01 T01 §6` (`todo/01-design/TODO-01-theme-palette.md`).

- **Source test:** `tests/toolwindow_test.cpp` (`ToolWindow captures match in light and dark at 96 and 144 DPI`, `[render][toolwindow]`).
- **Renderer:** Direct2D software WIC bitmap target (`D2D1_RENDER_TARGET_TYPE_SOFTWARE`, grayscale text anti-aliasing) via `rui::ToolWindow::RenderTo`.
- **Sample configuration:** `MemBoost` (2 tool sections `Memory` and `Processes` placed before `Activity`, `Settings`, and `About`; accent-badged app icon in caption bar; content header with `Refresh` secondary and `Trim Now` primary accent button; `ListView` with 3 sample rows showing state icon + word and monospace right-aligned numbers above a shared `rui::Chart` memory-usage chart; full-width `StatusBar` in prose).
- **Variants:**
  - `toolwindow-light-96.png`: Light theme, 96 DPI (880x540 px).
  - `toolwindow-light-144.png`: Light theme, 144 DPI (1320x810 px).
  - `toolwindow-dark-96.png`: Dark theme, 96 DPI (880x540 px).
  - `toolwindow-dark-144.png`: Dark theme, 144 DPI (1320x810 px).
- **Regeneration:** Run `RESOLUTE_UPDATE_GOLDENS=1 reskit\cmake\bin\ctest.exe --preset debug -L toolwindow` and unset `RESOLUTE_UPDATE_GOLDENS` before verification.
