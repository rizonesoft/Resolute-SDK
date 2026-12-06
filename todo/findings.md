# Findings

Unscheduled defects noticed while working on another section. Record each entry with `file:line` and strike it with its `DNN TNN §N` reference once scheduled via `add-todo`.

- ~~`shared/resolute-ui/src/controls/popupmenu.cpp:261`: `wc.hbrBackground = CreateSolidBrush(RGB(30, 30, 30));` hardcodes a cool-grey window-class brush instead of reading `Theme::Colors()`.~~ -> `D01 T01 §1`
- ~~`shared/resolute-ui/src/controls/sidebar.cpp:1007-1008`: tooltip background/text colours hardcode `RGB(50, 50, 55)`, `RGB(255, 255, 255)`, `RGB(230, 230, 230)`, and `RGB(30, 30, 30)` instead of reading `Theme::Colors()`.~~ -> `D01 T01 §1`
