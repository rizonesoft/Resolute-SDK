# Focus audit

D00 T02 §10, split to `Resolute-SDK` by `D00 T01 §3`. Every place the SDK suite can put a window on the desktop, take the foreground, or hold input, with its disposition. `fence-debt.py` and `fence-inventory.py` read the fenced rows below: each named case must end a fenced run green or on the `Night-owed:` list.

The two tiers:

- **default**: background-safe. Windows are hidden and disabled (`tests/ui_host.h`), input arrives through `SendMessageW`, and the focus guard (`tests/focus_guard.cpp`) fails any case that shows a window, takes the foreground, holds the capture, or leaves a window behind. `ctest --preset debug` and `ctest --preset release` run this tier any time.
- **fenced**: headful. The case needs the desktop, carries `[headful]` (excluded from the default presets), opens with the fence's gate (`tests/fence.h`), and declares its placement in a `[place:...]` tag the guard checks. `ctest --preset headful` runs it in the quiet-hours window or on the night runner's idle signal; `ctest --preset headful-visible` runs it on demand.

Synthetic input: none. No test calls `SendInput`, `keybd_event`, or `mouse_event`; every input is a message sent to a window the test owns.

## Test-side sites

| Site | Cases | Disposition | Tier | Placement intent |
| --- | --- | --- | --- | --- |
| `tests/ui_host.h` `HiddenHost` | every UI case needing a window | keep: hidden disabled host | default | none: never visible |
| `tests/ui_driven_test.cpp` `SendMessageW` | the five D00 T02 §7 cases | converted: disabled host | default | none |
| `tests/ui_coverage_test.cpp` clicks and keys | the four coverage cases | converted: no modal menu | default | none |
| `tests/ui_render_test.cpp` offscreen renders | every `[render]` case | keep: WIC bitmap only | default | none |
| `tests/ui_test.cpp` controls without `Create` | every `[controls]` case | keep: no window exists | default | none |
| `tests/fence_test.cpp` census probe | `The census sees the windows the suite owns` | keep: hidden host | default | none |
| `tests/fence_test.cpp` transient show | `A window shown and gone at once is still seen` | keep: off-monitor probe | default | none: on no monitor |
| `rui::PopupMenu::Show` | `The popup menu returns the command the keyboard chooses`, `The popup menu dismissed with Escape returns no command`, `The popup menu ends when its owner is torn down under it` | fence: modal popup takes foreground | fenced | `[place:primary]`: opens in primary monitor work area |
| `tests/helpers/flasher.cpp`, adopted | `An adopted window is placed where it was shown, not where it moved` | fence: proves in-context hook records initial show | fenced | `[place:primary]`: flasher shows on primary first |
| `TrackPopupMenu` behind overflow button | `The toolbar's overflow button offers the hidden commands` | fence: system menu is visible and modal | fenced | `[place:primary]`: host sits at primary origin |

## Library sites the suite can reach

| Site | Reached by | Disposition |
| --- | --- | --- |
| `listview.cpp` `SetFocus` and `SetCapture` | default clicks | keep: harmless under disabled host, proven by guard |
| `sidebar.cpp` `SetFocus` and `SetCapture` | default clicks | keep: harmless under disabled host |
| `sidebar.cpp` `TrackPopupMenu` on right click | no default test | keep: right-click case would be fenced |
| `sidebar.cpp` tooltip (`WS_POPUP`, top-most) | created hidden | keep: guard flags any accidental show |
| `toolbar.cpp` `PopupMenu::Show` on dropdown | no default test | fence: reached only under fenced contract |
| `toolbar.cpp` `TrackPopupMenu` on overflow | fenced overflow case | fence |
| `statusbar.cpp` `SetCapture` on click | no default test | keep: harmless under disabled host |
| `popupmenu.cpp` modal loop | fenced popup cases | fixed in D00 T02 §10: exits cleanly on owner teardown |
