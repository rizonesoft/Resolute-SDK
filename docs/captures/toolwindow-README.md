# ToolWindow Host Captures

Provenance for the four `ToolWindow` host captures committed by `D01 T01 §6` (`todo/01-design/TODO-01-theme-palette.md`).

- **Source test:** `tests/toolwindow_test.cpp` (`ToolWindow captures match in light and dark at 96 and 144 DPI`, `[render][toolwindow]`).
- **Renderer:** Direct2D software WIC bitmap target (`D2D1_RENDER_TARGET_TYPE_SOFTWARE`, grayscale text anti-aliasing) via `rui::ToolWindow::RenderTo`.
- **Sample configuration:** `MemBoost` (2 tool sections `Memory` and `Processes` placed before `Activity`, `Settings`, and `About`; accent-badged app icon in caption bar; content header with `Refresh` secondary and `Trim Now` primary accent button that mutates live row state and status text after the pre-trim baseline capture is saved or compared; live child `rui::ListView` bound to the 3-row process model and live `rui::Chart` rendering its own Working Set and Commit Size memory-usage series, with the offscreen `renderContent` callback rendering the process rows with state icon + word and monospace right-aligned numbers above the live `rui::Chart`; full-width `StatusBar` in prose).
- **Variants:**
  - `toolwindow-light-96.png`: Light theme, 96 DPI (880x540 px).
  - `toolwindow-light-144.png`: Light theme, 144 DPI (1320x810 px).
  - `toolwindow-dark-96.png`: Dark theme, 96 DPI (880x540 px).
  - `toolwindow-dark-144.png`: Dark theme, 144 DPI (1320x810 px).
- **Regeneration (PowerShell from repository root):**

```powershell
$env:RESOLUTE_UPDATE_GOLDENS = '1'
try {
    .\reskit\cmake\bin\ctest.exe --preset debug -L toolwindow --no-tests=error
} finally {
    Remove-Item Env:\RESOLUTE_UPDATE_GOLDENS -ErrorAction SilentlyContinue
}
```
