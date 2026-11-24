---
trigger: always_on
---
# Design Contract Rule

## Contract
- Authoritative UI contract: `DESIGN.md` (shared interface contract for the Resolute launcher and every Resolute tool).

## Tokens and icons
- Theme tokens and typography live in `shared/resolute-ui/include/resolute/theme.h` and `shared/resolute-ui/include/resolute/typography.h`.
- Embedded Lucide icon set lives in `shared/lucide/icons/SOURCES.md` and `shared/resolute-ui/include/resolute/icons.h`; SDK brand icons live in `brand/resolute-sdk-icon.svg`.

## Never
- Never add raw `#RRGGBB` or `0xRRGGBB`, hardcoded `rgb()` or `ColorF`, or literal spacing, radius, or font size in `shared/` where a token in `shared/resolute-ui/include/resolute/theme.h` exists.
- Never add an inline unmanaged SVG, an emoji as an icon, or an unapproved backdrop.

## Static lint
- Run `python scripts/design-lint.py` (`strict` mode, `.conclave/design-lint.json`, enforced by `scripts/hooks/pre-commit`).

## Rendered check
- No standalone built-app render command exists today (`docs/captures/installer/capture.ps1` covers installer art only); each surface section must build or name its own rendered check.
- Planned rendered golden capture and UI test suite: `D00 T01 §3` in `todo/00-workspace/TODO-01-standalone-sdk.md` and `D01 T01 §3` in `todo/01-design/TODO-01-theme-palette.md`.
