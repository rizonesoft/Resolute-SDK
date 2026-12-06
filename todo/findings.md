# Findings

Unscheduled defects noticed while working on another section. Record each entry with `file:line` and strike it with its `DNN TNN §N` reference once scheduled via `add-todo`.

- ~~`shared/resolute-ui/src/controls/popupmenu.cpp:261`: `wc.hbrBackground = CreateSolidBrush(RGB(30, 30, 30));` hardcodes a cool-grey window-class brush instead of reading `Theme::Colors()`.~~ -> `D01 T01 §1`
- ~~`shared/resolute-ui/src/controls/sidebar.cpp:1007-1008`: tooltip background/text colours hardcode `RGB(50, 50, 55)`, `RGB(255, 255, 255)`, `RGB(230, 230, 230)`, and `RGB(30, 30, 30)` instead of reading `Theme::Colors()`.~~ -> `D01 T01 §1`
- `shared/resolute-ui/src/controls/listview.cpp`: header labels sit ~22px left of cell text, alternate-row striping is barely visible on light `#F6F5F2`, and rows lack leading state glyphs (noted by Opus 5.5 design check on `D01 T01 §1`; layout/control enhancements outside palette-only scope).
