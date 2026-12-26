# 菜单惯性滚动

适用于 Nikon Z 7II C 1.70 的竖向菜单，包括设定菜单、照片拍摄菜单和自定义设定中的编号列表（a1、a2、b1 等）。安装兼容的宿主后，更新卡载模块即可使用。[English](#english)

## 操作

在 **设定菜单 → 优雅动画** 中选择「启用」。此选项默认关闭，关闭时使用原厂滚动方式。设置保存在模块加载卡上。

![设定菜单中的「优雅动画」，设为 ON / Elegant animation set to ON in the Setup Menu](images/menu-scroll/elegant-animation-on.png)

- 在列表上慢慢拖动，停稳后松手，列表会停在当前位置。快速滑动后松手，列表会继续滑动并逐渐减速，可以一次滑过多屏。到达首尾后停住，不循环。
- 滑动时隐藏高亮。滑动结束时不会自动选中屏幕首行或末行。轻触一次可以让正在滑动的列表停下，接着拖动即可继续滚动。
- 列表停稳后，点按项目即可选择。上下边缘只露出一部分的行也能点选。使用方向键会恢复整行显示。高亮隐藏时，第一次按 OK 或右键显示光标，再按一次进入选项。
- 滚动条滑块的长度反映当前可见的比例。例如每屏显示 8 项、列表共 9 项时，滑块约占轨道的 89%。隐藏项不计入总数。

模块只接管单列、等行距、内容超过一屏的标准列表，每屏支持 2 至 8 行，最多 129 项。网格、横向控件和不符合条件的列表保留原厂操作方式。自定义设定的分组快捷入口仍可使用。

## 诊断

默认构建关闭自动滚动日志，不启动记录任务，也不生成滚动 CSV。需要查看累计计数时，使用 **设定菜单 → 导出日志**，查找 `[menu_scroll]`。

仅在需要采集手势和显示时序时，按下方[测试构建说明](#optional-scroll-trace)加入 `--menu-scroll-trace`，并从 SD 卡加载模块。记录从打开菜单开始。退出菜单后请等写卡结束。恢复普通构建即可关闭自动记录。

## English

Enable **Setup Menu → Elegant animation** to use inertial scrolling. The option defaults to Off, which uses stock scrolling. The setting is saved on the module card.

On the Z 7II C 1.70, flick vertically to glide through a list. Drag slowly and pause before lifting to leave the list between rows. The list stops at either end. A tap during a glide stops movement without opening a setting. Drag again to continue from that position.

The highlight stays hidden after a swipe. Tap a visible row to select it, including a partial row at either edge. Button navigation restores whole rows. If the cursor is hidden, press OK or Right once to reveal it and again to open the setting.

Standard single-column lists with evenly spaced rows support scrolling, including the numbered Custom Settings list. Group shortcuts still work. The module accepts two to eight visible rows and up to 129 entries. Grids, horizontal controls, lists that fit on screen and unsupported layouts keep Nikon's handling.

### How scrolling works

- The menu tracks recent movement, accounts for delays during drawing and uses the remaining travel reported at lift. Reversing direction resets the speed estimate. The glide ends at a logical pixel offset, so neither the viewport nor the scrollbar has to snap to a row.
- The menu task fills rows outside the visible area during a long glide. When the list stops between rows, it can save the aligned rows in unused space in the touch bitmap. The next swipe may reuse them once within two seconds. The menu, row map, layout, display buffers and sampled pixels must still match. A failed check triggers a redraw.
- The scrollbar shows the visible fraction of the list, subject to the native minimum size. Eight visible rows out of nine fill about 89% of the track. Hidden rows do not count. On a supported LCD surface, the display task updates the thumb using the interpolated position before each submission. It clips drawing to the track.

### Checks

Run the motion and layout tests from the repository root with a C11 compiler.

```sh
mkdir -p artifacts
cc -std=c11 -Wall -Wextra -Werror extensions/tests/menu_scroll.c -o artifacts/test-menu-scroll
artifacts/test-menu-scroll
```

On a camera with a [compatible host](quick-start.md#english), check the following.

1. Flick from the top of Setup through the list and back. Check that changes to the Help icon do not stop a glide. Repeat in numbered Custom Settings and across a group boundary.
2. Tap to stop, then select a partial row at each edge. Check OK and Right with the highlight hidden. Confirm that a short flick never opens a setting.
3. Reverse direction during a drag. Repeat a swipe within a second, then after a three-second pause. Check the labels, values and landing position in both cases.
4. Compare short and long lists. Check the thumb length, smooth movement, both end stops and the margins beside the track.

### Optional scroll trace

**Automatic tracing is off by default.** A normal build omits the trace worker, queue and CSV writer. The manual **Setup Menu → Export log** action still includes a `[menu_scroll]` summary with gesture counts, timing and distances.

For a test build, run the following command from the repository root with an unused output directory.

```sh
python -B extensions/build_modules.py --menu-scroll-trace --output artifacts/scroll-trace/Z72APP.BIN --slave-output artifacts/scroll-trace/Z72SLV.BIN
```

The option enables `Z72_MENU_SCROLL_TRACE=1` in the main module only. Load the test modules from SD and verify `BIN: SD` in **Setup Menu → Custom firmware version**. Open the menu, swipe, close the menu and wait for card activity to finish before powering off. Rebuild without the flag to disable tracing.

Each startup uses a free name from `EXTENSIONS/Z72SC000.CSV` through `Z72SC999.CSV` (`Z72EXT` on cards using short directory names). A failed append can split a session across files. The logger records relative gesture travel, menu IDs and timing. It omits tap locations, key values, labels and typed text. A worker writes queued events in batches, up to 8 MiB per startup. Card activity can affect timing and shutdown can prevent a final save.

The CSV starts with the module version, sequence, camera clock in milliseconds, session and event. Fields `a` through `h` depend on the event. The final `dropped` column counts lost records since startup. Distances use logical pixels unless marked otherwise. Speeds are pixels per 100 ms.

| Event | Fields in order |
| --- | --- |
| `OPEN`, `CLOSE` | Menu session boundaries |
| `HEARTBEAT` | Queued records, bytes saved, last save time in ms, storage errors |
| `RAW` | Kind (1 press, 2 drag, 3 flick), held, direction, first move, horizontal and upward travel in native 1024 × 682 units, valid motion |
| `INPUT` | Native menu input event type |
| `TOUCH` | Same first six fields as `RAW` with travel in 720 × 480 units, menu ID (493 Setup, 343 numbered Custom Settings), state (0 idle, 1 dragging, 2 settling) |
| `BEGIN` | Menu ID, origin row, last top row, visible slots, row pitch, resumed offset, first offset, LCD list height |
| `WINDOW` | Menu ID, visible top, native first row, native cursor, requested highlight, Help visibility (−1 unknown), buffer origin, coasting |
| `COST` | Top row, row binding time, cursor time, redraw time, total time (all times in ms) |
| `ALIGN` | Top row, time to reset the native row slots and scrollbar in ms |
| `SAVE` | Top row, status, time to save aligned rows, time to park the crop, time to sample the parked list (all times in ms) |
| `RESTORE` | Top row, status, time to check and restore the saved rows in ms |
| `MOVE` | Draw time in ms, ms since press, sampled speed, target offset, target and current LCD Y, sample count, direction |
| `QUICK` | Inferred speed, ms since press, state |
| `LIFT` | Kind, direction, press age, sample age, idle time since movement (all in ms), sampled and estimated speeds, valid coordinates |
| `FLICK` | First draw time in ms, movement count, vertical travel, ms since movement, preliminary and final speeds, reused rows |
| `PLAN` | Absolute start and end, duration in ms, final speed, extra lift travel, sample count, direction, LCD Y |
| `PRESENT` | Requested absolute position, animated, target and current LCD Y, elapsed curve time in ms |
| `TRACK` | Live thumb status, original right edge, bitmap width and height, top inset, travel, thumb length and left edge in LCD pixels |
| `LCD` | State, current and target LCD Y, native offset, remaining refreshes, last painted thumb top in LCD pixels (−1 inactive), refresh count since binding, display mode |
| `READY`, `DRAW` | Display callback with LCD Y, then menu handling with position, LCD Y and pending flag |
| `PREPARE` | Position, boundary row, direction, next window top, current LCD Y |
| `REFILL` | Position, next position, direction, top row, prepared in advance |
| `REJECT`, `NATIVE` | Rejected viewport request (offset, animated) or handoff to Nikon (kind, state, same menu, owned view) |
| `STOP`, `CANCEL` | Interruption (touch brake, position, planned end, LCD Y) or cancellation (event, state, owned view) |
| `COMMIT` | Menu ID, glide landing flag, first row, partial row offset, current position, planned end, parked, cursor |
| `NOTICE` | Row-change notification, touch state, same parked view, saved copy retained |

Compare `PLAN` with `COMMIT` to check where the glide ended. A `STOP` event identifies an interruption. The display samples describe the LCD engine. They cannot measure the physical panel's refresh rate.

A `TRACK` status of 1 enables live updates. Status 0 indicates an unavailable display path, −1 a missing scrollbar, −2 incompatible track geometry and −3 an unsupported bitmap.

For `SAVE` and `RESTORE`, status 1 means success. A saved copy can survive a row-change notification while the same view is settling. The next swipe still checks it. A `RESTORE` status of 0 means no saved copy, −1 expiry, −2 a different window or buffer, −3 changed pixel samples and −4 a failed restore check.
