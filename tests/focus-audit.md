# Focus audit

D00 T02 §10, split to `Resolute-SDK` by `D00 T01 §3`. Every place the SDK suite can put a window on the desktop, take the foreground, or hold input, with its disposition. `fence-debt.py` and `fence-inventory.py` read the fenced rows below: each named case must end a fenced run green or on the `Night-owed:` list.

The two tiers:

- **default**: background-safe. Windows are hidden and disabled (`tests/ui_host.h`), input arrives through `SendMessageW`, and the focus guard (`tests/focus_guard.cpp`) fails any case that shows a window, takes the foreground, holds the capture, or leaves a window behind. `ctest --preset debug` and `ctest --preset release` run this tier any time.
- **fenced**: headful. The case needs the desktop, carries `[headful]` (excluded from the default presets), opens with the fence's gate (`tests/fence.h`), and declares its placement in a `[place:...]` tag the guard checks. `ctest --preset headful` runs it in the quiet-hours window or on the night runner's idle signal; `ctest --preset headful-visible` runs it on demand.

Synthetic input: none. No test calls `SendInput`, `keybd_event`, or `mouse_event`; every input is a message sent to a window the test owns.

## Test-side sites

| Site | Cases | Disposition | Tier | Placement intent |
| --- | --- | --- | --- | --- |
| `tests/ui_host.h` | UI cases needing a host | hidden disabled host | default | none |
| `tests/ui_driven_test.cpp` | five driven cases | disabled host | default | none |
| `tests/ui_coverage_test.cpp` | four coverage cases | no modal menu | default | none |
| `tests/ui_render_test.cpp` | `[render]` cases | WIC bitmap only | default | none |
| `tests/ui_test.cpp` | `[controls]` cases | no window exists | default | none |
| `tests/fence_test.cpp` | `The census sees the windows the suite owns` | hidden host | default | none |
| `tests/fence_test.cpp` | `A window shown and gone at once is still seen` | off-monitor | default | none |
| PopupMenu | `The popup menu returns the command the keyboard chooses` | fence | fenced | `[place:primary]` |
| PopupMenu | `The popup menu dismissed with Escape returns no command` | fence | fenced | `[place:primary]` |
| PopupMenu | `The popup menu ends when its owner is torn down under it` | fence | fenced | `[place:primary]` |
| flasher | `An adopted window is placed where it was shown, not where it moved` | fence | fenced | `[place:primary]` |
| overflow | `The toolbar's overflow button offers the hidden commands` | fence | fenced | `[place:primary]` |
| Chart | `Chart UIA child SetFocus selects target series and updates focus` | fence | fenced | `[place:primary]` |

## Library sites the suite can reach

| Site | Reached by | Disposition |
| --- | --- | --- |
| `listview.cpp` `SetFocus` / `SetCapture` | default clicks | harmless under disabled host |
| `sidebar.cpp` `SetFocus` / `SetCapture` | default clicks | harmless under disabled host |
| `sidebar.cpp` `TrackPopupMenu` | no default test | right-click case would be fenced |
| `sidebar.cpp` tooltip (`WS_POPUP`) | created hidden | guard flags accidental show |
| `toolbar.cpp` `PopupMenu::Show` | no default test | reached under fenced contract |
| `toolbar.cpp` `TrackPopupMenu` | overflow case | fenced |
| `statusbar.cpp` `SetCapture` | no default test | harmless under disabled host |
| `popupmenu.cpp` modal loop | popup cases | exits cleanly on owner teardown |
| `chart.cpp` UIA `SetFocus` (`FocusSeries` -> Win32 `SetFocus`) | Chart headful UIA SetFocus case | fenced |
| `toolbar.cpp` tooltip popup (`ShowWindow(SW_SHOWNOACTIVATE)`) | Toolbar tooltip visible-host headful case | fenced |
