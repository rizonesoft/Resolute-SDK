# C++ Thread-Safety and Memory-Safety Hot-Spot Audit (2026-11-25)

- Repository: `Resolute-SDK`
- Audited SHA: `532361ea856964087973dff06031d478fe17a474`
- Eligible project-owned C++ files: 26 (`*.cpp`, `*.h`, `*.hpp`, `*.cc`, `*.c`, excluding `sdk/` and `reskit/`)
- Scoring rule: sum of `git grep -Ec` line counts across five patterns (`threads`, `locks`, `atomics`, `callbacks`, `buffers`), sorted by total descending then path ascending; select top `min(5, nonzero)` files (or 0 if none match).

Patterns:
- `threads`: `std::thread|std::jthread|CreateThread|_beginthreadex|QueueUserWorkItem|SetTimer`
- `locks`: `std::mutex|std::shared_mutex|std::lock_guard|std::unique_lock|CRITICAL_SECTION|SRWLOCK|AcquireSRWLock`
- `atomics`: `std::atomic|Interlocked`
- `callbacks`: `PostMessage|SendMessage|RegisterWaitForSingleObject|SetWinEventHook|WndProc|CALLBACK|std::function`
- `buffers`: `reinterpret_cast|memcpy|memmove|memset|strcpy|wcscpy|sprintf|swprintf|new \[|malloc|HeapAlloc|VirtualAlloc|data\(\)|\.get\(\)`

| Rank | File | Total | Threads | Locks | Atomics | Callbacks | Buffers | Sel |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 1 | `shared/resolute-ui/src/controls/sidebar.cpp` | 36 | 0 | 0 | 0 | 19 | 17 | yes |
| 2 | `shared/resolute-ui/src/controls/listview.cpp` | 22 | 2 | 0 | 0 | 8 | 12 | yes |
| 3 | `shared/resolute-ui/src/controls/toolbar.cpp` | 21 | 1 | 0 | 0 | 8 | 12 | yes |
| 4 | `shared/resolute-ui/include/resolute/animation.h` | 11 | 0 | 0 | 0 | 11 | 0 | yes |
| 5 | `shared/resolute-ui/src/animation.cpp` | 10 | 1 | 0 | 0 | 9 | 0 | yes |
| 6 | `shared/resolute-ui/src/controls/statusbar.cpp` | 10 | 2 | 0 | 0 | 3 | 5 | no |
| 7 | `shared/resolute-ui/src/controls/contentview.cpp` | 8 | 2 | 0 | 0 | 2 | 4 | no |
| 8 | `shared/resolute-ui/src/icons.cpp` | 7 | 0 | 0 | 0 | 0 | 7 | no |
| 9 | `shared/resolute-ui/src/theme.cpp` | 6 | 0 | 0 | 0 | 0 | 6 | no |
| 10 | `shared/resolute-ui/src/controls/popupmenu.cpp` | 5 | 0 | 0 | 0 | 2 | 3 | no |
| 11 | `shared/lucide/src/lucide.cpp` | 3 | 0 | 0 | 0 | 0 | 3 | no |
| 12 | `shared/resolute-ui/include/resolute/controls/listview.h` | 2 | 0 | 0 | 0 | 2 | 0 | no |
| 13 | `shared/resolute-ui/src/render.cpp` | 2 | 0 | 0 | 0 | 0 | 2 | no |
| 14 | `shared/resolute-ui/include/resolute/controls/contentview.h` | 1 | 0 | 0 | 0 | 1 | 0 | no |
| 15 | `shared/resolute-ui/include/resolute/controls/popupmenu.h` | 1 | 0 | 0 | 0 | 1 | 0 | no |
| 16 | `shared/resolute-ui/include/resolute/controls/sidebar.h` | 1 | 0 | 0 | 0 | 1 | 0 | no |
| 17 | `shared/resolute-ui/include/resolute/controls/statusbar.h` | 1 | 0 | 0 | 0 | 1 | 0 | no |
| 18 | `shared/resolute-ui/include/resolute/controls/toolbar.h` | 1 | 0 | 0 | 0 | 1 | 0 | no |

Selected files (5):
- `shared/resolute-ui/src/controls/sidebar.cpp`
- `shared/resolute-ui/src/controls/listview.cpp`
- `shared/resolute-ui/src/controls/toolbar.cpp`
- `shared/resolute-ui/include/resolute/animation.h`
- `shared/resolute-ui/src/animation.cpp`

## Round 1: astra (`gpt-6.2-astra` via `codex`)

- Writer: agy
- Run: 2026-11-25T20:34:03Z
- Candidate: 532361ea856964087973dff06031d478fe17a474
- Effort: medium
- Lenses: adversarial, integration, source-defect, consistency, quality, optimization, thread-safety, memory-safety
- Lines: 62
- Digest: 50ad231cc8cc4006

**Needs attention.** `git rev-parse HEAD` returned `532361ea856964087973dff06031d478fe17a474`. I inspected the complete committed contents of `sidebar.cpp`, `listview.cpp`, `toolbar.cpp`, `animation.h`, and `animation.cpp`. The findings are static traces. I did not run a GUI reproduction, sanitizer, or timing benchmark. Paths below are relative to `shared/resolute-ui/` unless otherwise stated.

1. **P1 | The three control destructors leave a live HWND pointing at freed C++ storage.** Path: A consumer removes a sidebar, list view, or toolbar object while its parent window remains open. Evidence: traced. `src/controls/sidebar.cpp:701`, `src/controls/listview.cpp:877`, and `src/controls/toolbar.cpp:625` store `this` in `GWLP_USERDATA`. The destructors at `sidebar.cpp:17`, `listview.cpp:11`, and `toolbar.cpp:10` only cancel animations. A subsequent paint retrieves the expired pointer and calls `OnPaint` at `sidebar.cpp:723`, `listview.cpp:888`, or `toolbar.cpp:636`. List-view and toolbar window timers provide additional dispatch paths. Destroying the child first has a separate consequence: none of the three WndProcs clears the wrapper's HWND or cancels its animations on `WM_NCDESTROY`.

2. **P1 | Synchronous command notifications resume on controls their parent can already have destroyed.** Path: A user selects a category, commits an edit, selects a row, or activates a toolbar command whose parent handler replaces the current view. Evidence: traced. `src/controls/sidebar.cpp:781` sends the command, then writes through `self` at line 788. `src/controls/listview.cpp:465` sends the edit notification, then calls `Repaint` at line 468. Its row-selection path sends at line 1044 and writes a timer ID at line 1049. `src/controls/toolbar.cpp:682` and line 732 send commands before writing `m_pressed` at lines 685 and 738. Even a parent that correctly destroys both the HWND and wrapper can trigger these accesses. Animator cancellation cannot protect an already executing WndProc.

3. **P1 | A toolbar layout change during mouse capture can turn the overflow sentinel into an array index.** Path: The user presses the overflow button and the toolbar repaints at a wider size before button-up, for example during a host layout change. Evidence: traced. `src/controls/toolbar.cpp:216` returns `-2` for overflow, line 656 stores it, and lines 352 and 356 can clear `m_overflowStart` during paint. At line 669 the overflow branch then fails, but line 692 still schedules the spring callback. Line 694 writes `m_pressScale[pressedIdx]` with `pressedIdx == -2`. This is an out-of-bounds write on the next animation update.

4. **P1 | Inline edit reports a successful commit without delivering the edited value.** Path: A user presses F2 in Details view, types a change, and presses Enter. Evidence: traced. `src/controls/listview.cpp:440` copies the provider's text into `m_editText`, and line 1121 edits that private copy. Lines 462 and 465 end editing and send only the HWND. The public editing API in `include/resolute/controls/listview.h` exposes `BeginEdit`, `EndEdit`, and `IsEditing`, with no edited-value accessor or commit callback. At `listview.cpp:627` and line 652 the next paint reads the original provider value. The user's edit is lost on the normal commit path.

5. **P2 | Clearing columns during a resize drag invalidates the index used by the next mouse move.** Path: A host refreshes or replaces the column schema while the user holds a divider. Capture loss can extend the interval because the drag is cleared only on button-up. Evidence: traced. `src/controls/listview.cpp:1008` saves the column index, line 219 clears the vector without ending the drag, and line 917 writes through `m_columns[m_resizingCol]` after checking only that the index is nonnegative. With an empty vector that write is outside the live element range.

6. **P2 | `BeginEdit` accepts a negative column and reads outside the cell vector.** Path: A consumer invokes the public editing API with a valid row and a failed column lookup, conventionally `-1`. The control's own column lookup uses that sentinel at `src/controls/listview.cpp:393`. Evidence: traced. `src/controls/listview.cpp:433` validates the row, line 435 checks only the column's upper bound, and line 440 passes the negative index to `vector::operator[]`. The built-in F2 handler passes zero and does not take this path.

7. **P2 | Shrinking a virtual list leaves a stale selected row visible to consumers.** Path: A filter or refresh reduces the result count after the user selects and scrolls to a late row. Evidence: traced. `src/controls/listview.cpp:210` replaces only the count and scrollbar visibility. Line 18 still returns the old selection. On Up, line 1089 can request another out-of-range row, which line 235 rejects, but line 1091 still sends a selection notification. A parent indexing its refreshed model by `SelectedIndex()` receives the obsolete index. The existing scroll offset can also leave the viewport blank at lines 587 and 590.

8. **P2 | `Stop()` during an animation callback leaves the current frame running and can restore stopped work.** Path: A timer-driven callback initiates shutdown, including a sidebar collapse update that synchronously enters the host's layout handler at `src/controls/sidebar.cpp:290`. Evidence: traced. `src/animation.cpp:53` moves the active animations into a local vector. `Stop` clears only `m_animations` at line 25. On returning from the callback, line 67 sees no stop cancellation, line 69 can run completion, and line 84 restores survivors. Later callbacks can therefore run during shutdown, and a subsequent `Start` or `Flush` can resume old work. `CancelAll` at line 187 already records the in-flight cancellation that `Stop` omits.

9. **P2 | An exception from a client callback can permanently disable the animation clock.** Path: A consumer update or completion throws, including through a recoverable allocation failure, and the caller catches the exception from public `Flush`. Evidence: traced. `src/animation.cpp:54` sets `m_ticking` before invoking arbitrary callbacks at lines 64 and 69. Unwinding bypasses the reset at line 75 and destroys the moved-out frame. Subsequent timer ticks return at line 36 and subsequent flushes return at line 202. This failure occurs on one thread.

10. **P2 | The global animation queue has no thread-affinity contract or synchronization.** Path: A consumer creates controls on a second window-owning thread while the first thread drives the shared timer. Evidence: traced. `src/animation.cpp:7` returns one process-wide instance. `include/resolute/animation.h:212` stores its shared vector, followed by ordinary mutable timer and cancellation state. `src/animation.cpp:101` appends on the registering thread while lines 53 and 83 swap or iterate on the timer thread. `CancelOwner` at line 193 also races with frame cancellation. This can corrupt container state or invoke an update on a thread other than the control's owner. I found no evidence that the inspected controls themselves create a worker thread. The finding concerns the exported SDK contract and a multi-UI-thread consumer.

11. **P2 | Failed timer registration leaves the manager claiming it is running.** Path: Win32 cannot allocate the timer at application initialization, and the host subsequently retries startup. Evidence: traced. `src/animation.cpp:16` stores the `SetTimer` result and line 17 unconditionally sets `m_running`. A zero result leaves no clock, and line 13 rejects a retry. This is visible immediately in the sidebar: `src/controls/sidebar.cpp:84` initializes entry opacity to zero, and line 399 skips those items until an animation update arrives.

12. **P2 | Sidebar badge painting dereferences a nullable DirectWrite resource.** Path: A sidebar has a positive badge count and DirectWrite initialization or text-format allocation fails. Evidence: traced. `src/controls/sidebar.cpp:525` requests the badge format. `src/typography.cpp:24` can return null, and line 26 calls the fallible `CreateTextFormat`. The badge path dereferences the factory at `sidebar.cpp:534` and the format at line 563 without checking either. An otherwise recoverable rendering-resource failure can crash the UI.

13. **P2 | Icon conversion trusts signed buffer-size arithmetic and loses GDI resources on allocation failure.** Path: A list provider supplies a large bitmap-backed `HICON`, or the process is under memory pressure while converting an icon. Evidence: traced. `src/controls/listview.cpp:119` acquires copied bitmap handles and line 132 acquires a screen DC. Line 141 computes `w * h * 4` as signed `int` before converting to the vector's size type. Only positivity was checked. Line 143 gives GDI the original dimensions. Even with representable dimensions, a throwing allocation bypasses `ReleaseDC` and both `DeleteObject` calls at lines 145-147.

14. **P2 | A legitimate monochrome icon renders as a solid rectangle.** Path: A provider supplies a monochrome Win32 icon, whose image and mask are stored in the two halves of `hbmMask`. Evidence: traced. `src/controls/listview.cpp:122` takes the full mask bitmap height. Line 142 reads pixels only when `hbmColor` exists, so the monochrome path leaves the buffer zeroed. Line 162 then makes every pixel opaque, and line 177 creates a double-height black bitmap. The same opaque fallback also discards mask transparency for legacy color icons without usable alpha.

15. **P2 | Icon-mode painting scales with the entire virtual collection on every frame.** Path: A user scrolls or animates selection in a large icon-mode list. Evidence: traced. `src/controls/listview.cpp:695` visits every item before rejecting invisible cells at line 697. Each visit calls `GridCellRect`, which calls `GridCols` at line 408 and `GetClientRect` at line 69. A 100,000-item collection therefore takes 100,000 geometry queries per paint even if only a few rows fit. The repository's `DESIGN.md:143` requires long-list virtualization. This is an operation count from the loop, not a measured frame time.

16. **P2 | Keyboard activation cannot operate toolbar dropdowns or the sidebar's reorder action.** Path: A keyboard user focuses a toolbar dropdown and presses Enter, or attempts to reorder a sidebar category without a mouse. Evidence: traced. `src/controls/toolbar.cpp:711` opens choices for mouse activation. Line 844 instead sends the dropdown's own ID for keyboard activation, an ID line 187 explicitly identifies as unhandled. Sidebar reordering is available on drag release at `src/controls/sidebar.cpp:796` or right-click at line 855, with no counterpart in the keyboard handler at line 1060. Both violate `DESIGN.md:191`.

17. **P2 | The shared clock ignores the system reduced-motion setting.** Path: A user disables Windows client-area animation and then opens, collapses, or navigates a control. Evidence: traced. `src/controls/sidebar.cpp:266` schedules staggered entry and line 287 schedules collapse. `src/animation.cpp:128` preserves the requested duration and line 133 queues it unconditionally. `include/resolute/animation.h:111` interpolates it over time. `DESIGN.md:163` requires an immediate state change when system animation is disabled. Sidebar entry makes the distinction visible because its items start transparent.

18. **P2 | Losing mouse capture leaves drag or press state active.** Path: Another window takes capture, or the application deactivates during a drag and the original control never receives button-up. Evidence: traced. `src/controls/sidebar.cpp:769` arms reordering and line 920 later starts it from mouse movement alone. `src/controls/listview.cpp:1008` arms column resizing and line 912 resumes it on mouse movement. `src/controls/toolbar.cpp:656` retains the pressed command for the button-up handler at line 665. None of the three WndProcs handles `WM_CAPTURECHANGED` or `WM_CANCELMODE`. Returning the pointer can resize or drag without a held button, or leave a stale toolbar press armed.

19. **P2 | Reordered sidebar positions lose their category identity at the parent boundary.** Path: A user moves a category and then selects it, or the host refreshes category badges. Evidence: traced. `src/controls/sidebar.cpp:826` moves the displayed item to its new slot, but line 782 sends the slot index, line 25 exposes only that index, and line 41 also addresses badges by slot. `SidebarItem` carries a label and icon, with no stable category ID exposed by the control. A host using the original `kCategories` order can open or badge the wrong category. Separately, fallback icon rebuilding at line 183 uses `kCategories[i]` even though drawing at line 488 uses the reordered `m_items[i]`.

20. **P3 | An overflow submenu leaks if attachment to the parent menu fails.** At `src/controls/toolbar.cpp:189`, the control owns the newly created submenu. Line 192 ignores the result of `AppendMenuW`. On failure, ownership never transfers, and destroying the root at line 680 cannot release the unattached submenu.

21. **P3 | Animation queries give misleading results inside a callback.** `src/animation.cpp:53` moves active work out of `m_animations`, but `IsAnimating` at line 210 and `Count` at line 214 examine only that vector. A callback can observe zero while unfinished animations remain in the current frame. Reentrant `Flush` at line 202 exposes the same incorrect remaining count against the contract at `include/resolute/animation.h:190`.

22. **P3 | The public animation primitive accepts inputs that cannot produce a valid update.** `include/resolute/animation.h:111` divides by an unchecked duration and line 118 calls an unchecked easing pointer. `src/animation.cpp:128` and line 130 copy both inputs directly from the caller. A negative duration does not finish on positive ticks, a zero-duration step at its exact start produces `0/0`, and a null easing function is dereferenced. The selected controls pass positive durations and named easing functions.

23. **P3 | The toolbar tooltip timer wakes without displaying a tooltip.** `src/controls/toolbar.cpp:277` starts a 500 ms timer on hover. Lines 781-786 kill it and stop at a placeholder. The public toolbar header advertises tooltips, and compact mode removes labels at `toolbar.cpp:457`, precisely where the missing text matters most.

24. **P3 | The sidebar selection animation schedules repaints for a value paint never reads.** `src/controls/sidebar.cpp:215` updates `m_selectionY` and line 216 invalidates the window. Painting chooses the selected slot at line 406 and draws its rectangle at line 438. The highlight jumps while the clock continues requesting frames, contrary to `DESIGN.md:157`.

25. **P3 | Paint paths allocate resources that the design contract requires them to reuse.** `src/controls/sidebar.cpp:382` creates three brushes per paint that the subsequent drawing path does not consume. `src/controls/toolbar.cpp:375` likewise creates brushes for inactive or unused paths, with `active` fixed to false at line 410. `src/controls/listview.cpp:485` shares one brush *within* a paint but recreates it on the next frame. `DESIGN.md:208` requires reuse across frames. The allocation sites are verified, but their elapsed-time cost was not measured.

LENS adversarial: findings  
LENS integration: findings  
LENS source-defect: findings  
LENS consistency: findings  
LENS quality: findings  
LENS optimization: findings  
LENS thread-safety: findings  
LENS memory-safety: findings  
HIGHEST: P1  
OVERALL: needs-attention

- Filed: D01 T01 §7 (#1 control destructor `GWLP_USERDATA` detachment and `WM_NCDESTROY` handling across `Sidebar`, `ListView`, and `Toolbar`).
- Filed: D01 T01 §7 (#2 synchronous `SendMessageW` / modal `TrackPopupMenu` re-entrancy after parent control destruction).
- Implemented: #3 Guarded `pressedIdx == -2` (when resize clears overflow during capture) and `pressedIdx` bounds in `shared/resolute-ui/src/controls/toolbar.cpp` in 49e9e51d7af9397c6cf9d3749275b10bee5ffb6b; verified via `Resolute/tests/sdk_safety_audit_test.cpp` (`Toolbar overflow button-up after widen does not write out of bounds`, failed before fix with UBSan `index -2 out of bounds for type 'float[6]'` at `toolbar.cpp:694:21`, passes after fix under sanitizer preset).
- Filed: D01 T01 §8 (#4 `ListView` inline-edit commit value accessor/callback delivery).
- Implemented: #5 Reset `m_resizingCol = -1` in `ListView::ClearColumns()` and bounds-checked `m_resizingCol < m_columns.size()` in `WM_MOUSEMOVE` in `shared/resolute-ui/src/controls/listview.cpp` in 49e9e51d7af9397c6cf9d3749275b10bee5ffb6b; verified via `Resolute/tests/sdk_safety_audit_test.cpp` (`ListView ClearColumns during resize drag does not write out of bounds`, failed before fix with ASan abort, passes after fix under sanitizer preset).
- Implemented: #6 Rejected `colIdx < 0` in `ListView::BeginEdit` in `shared/resolute-ui/src/controls/listview.cpp` in 49e9e51d7af9397c6cf9d3749275b10bee5ffb6b; verified via `Resolute/tests/sdk_safety_audit_test.cpp` (`ListView BeginEdit rejects negative column index`, failed before fix with UBSan unsigned-offset overflow at `listview.cpp:440:18`, passes after fix under sanitizer preset).
- Filed: D01 T01 §7 (#7 clamping `ListView` selection and scroll offset when `SetItemCount` shrinks the list).
- Implemented: #8 Set `m_cancelAll = true` inside `AnimationManager::Stop()` when `m_ticking` is active in `shared/resolute-ui/src/animation.cpp` in 49e9e51d7af9397c6cf9d3749275b10bee5ffb6b; verified via `Resolute/tests/sdk_safety_audit_test.cpp` (`AnimationManager Stop during callback cancels in-flight completions and restores nothing`, failed before fix on `REQUIRE_FALSE(firstCompleted)`, passes after fix under sanitizer preset).
- Implemented: #9 Added RAII `TickScopeGuard` in `AnimationManager::TickAll()` in `shared/resolute-ui/src/animation.cpp` in 49e9e51d7af9397c6cf9d3749275b10bee5ffb6b so callback exceptions reset `m_ticking` and frame-cancel state; verified via `Resolute/tests/sdk_safety_audit_test.cpp` (`AnimationManager recovers from a throwing callback on Flush`, failed before fix on `REQUIRE(ranAfter)`, passes after fix under sanitizer preset).
- Filed: D01 T01 §7 (#10 `AnimationManager` UI-thread affinity or synchronization contract).
- Implemented: #11 Checked `m_running = (m_timerId != 0)` after `SetTimer` in `shared/resolute-ui/src/animation.cpp` in d6138208ffd9ae7b842fc7b538eb30b2bbe22482; verified via `Resolute/tests/sdk_safety_audit_test.cpp` (`AnimationManager Start retries cleanly after failed SetTimer on invalid HWND`, failed before fix on `REQUIRE( settled )` with `rc=8`, passes after fix under sanitizer preset).
- Filed: D01 T01 §7 (#12 nullable DirectWrite factory and text format checks in `Sidebar` badge painting).
- Filed: D01 T01 §7 (#13 `ListView` icon conversion `size_t` overflow check and RAII GDI resource cleanup on throw).
- Filed: D01 T01 §8 (#14 `ListView` monochrome and legacy mask icon transparency conversion).
- Filed: D01 T01 §8 (#15 `ListView` icon-mode painting virtualization to visible rows).
- Filed: D01 T01 §8 (#16 keyboard activation for `Toolbar` dropdowns and `Sidebar` category reorder).
- Filed: D01 T01 §8 (#17 system reduced-motion immediate completion in `AnimationManager`).
- Filed: D01 T01 §7 (#18 `WM_CAPTURECHANGED` and `WM_CANCELMODE` handling across `Sidebar`, `ListView`, and `Toolbar`).
- Filed: D01 T01 §8 (#19 stable `Sidebar` category identity across reorder and fallback icon rebuild).
- Filed: D01 T01 §7 (#20 `Toolbar::BuildOverflowMenu` destroying unattached submenu on failed `AppendMenuW`).
- Filed: D01 T01 §7 (#21 `AnimationManager` accurate `IsAnimating`/`Count`/`Flush` reporting during in-callback ticks).
- Filed: D01 T01 §7 (#22 `Animation` non-positive duration and null easing pointer validation).
- Filed: D01 T01 §8 (#23 `Toolbar` tooltip display on hover timer expiration).
- Filed: D01 T01 §8 (#24 `Sidebar` paint reading animated `m_selectionY`).
- Filed: D01 T01 §8 (#25 cross-frame Direct2D brush reuse across `Sidebar`, `Toolbar`, and `ListView`).
