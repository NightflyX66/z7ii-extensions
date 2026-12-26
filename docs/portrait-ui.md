# Portrait display / 竖拍界面

The photo and movie i menus rotate on the rear screen and in the electronic viewfinder (EVF). On the rear screen, shooting information and the live histogram also rotate with the camera.

照片和视频 i 菜单在后屏和电子取景器（EVF）中都能随相机方向转正。后屏的拍摄信息和实时直方图也会随相机旋转。

In movie mode, the L/R audio meters and microphone indicators, including **WIDE**, appear upright on the left, clear of the battery, memory-card, and ISO information. The tracking **OK / Exit** hint strip and its inline icons rotate together with their text; their backgrounds and clear areas follow the same layout.

视频竖拍时，L/R 音频电平条及 **WIDE** 等麦克风指示在左侧转正，避开电池、存储卡和 ISO 信息。跟踪对焦的 **OK／退出** 提示栏及行内图标与文字一起转正，背景和清除区域跟随同一布局。

In the Setup Menu, open **Auto rotate info** and choose Enable or Disable. The current state appears on the right. The setting is enabled by default and saved to `EXTENSIONS/ROTDEV.CFG`. The physical MENU screens, playback interface, and regular EVF shooting information keep the camera’s standard orientation.

在「设定菜单」中打开 **自动旋转信息显示**，选择「启用」或「禁用」。列表右侧显示当前状态。此项默认开启，并保存到 `EXTENSIONS/ROTDEV.CFG`。实体 MENU、回放界面和电子取景器中的常规拍摄信息使用相机原有朝向。

The [two-row photo AF-area picker](photo-af-area.md#english) supports touch and direction buttons in portrait orientation. The command-dial strip and live-view status icon also support [Wide-area AF (C1/C2)](custom-wide-area-af.md) in portrait orientation.

竖拍时，可在[照片 AF 区域双行菜单](photo-af-area.md)中用方向键或触摸选择区域和主体。也可以用波轮切换 [宽区域 AF（C1/C2）](custom-wide-area-af.md)。取景状态栏也会随方向显示当前预设的图标。

The photo AF-area picker and command-dial strip also include [Subject tracking](subject-tracking.md) in AF-C.

照片 AF-C 下，竖拍 i 菜单的 AF 区域选项和波轮条中也可以选择[主体跟踪](subject-tracking.md)。

## Verification / 验证

Portrait display was verified on a Z 7II. The localized Setup Menu label was also verified in Simplified Chinese and English.

后屏竖拍界面已在 Z 7II 实机验证。设定菜单的简体中文和英文标签也已实机验证。

The movie portrait layout, including the audio meters, WIDE indicator, and tracking hints, passed hardware verification on November 15, 2026. Local checks also cover both portrait orientations, restoration of native audio coordinates, and the battery-percentage display.

视频竖拍的音频电平、WIDE 指示及跟踪对焦提示已于 2026-11-15 实机验证通过。本地检查还覆盖两侧竖拿、原厂音频坐标恢复和电量百分比显示。

## Setup Menu / 设定菜单

![Auto rotate info with the ON indicator in the Setup Menu](images/z7ii-portrait-setup.png)

## Portrait i menu / 竖拍 i 菜单

With **Auto rotate info** enabled, open the i menu on either display and turn the camera. The same twelve items move from six columns and two rows to four columns and three rows in either portrait orientation. The highlight stays on the same item. Directional controls follow the layout on both displays. On the rear screen, touch targets move with the tiles and rotation waits until you release a pressed tile.

启用**自动旋转信息显示**后，在后屏或电子取景器中打开 i 菜单，转动相机即可切换布局。横拍时为 6 列 2 行，向左或向右竖拍时为 4 列 3 行。原来的选中项保持高亮，方向键跟随新布局。后屏触控位置也会随菜单项移动。按住菜单项时，松手后再旋转。

ARM emulation covered rotation on both displays in photo and movie mode, including the command-dial strip, the photo AF-area picker and the movie frame size/frame rate picker.

后屏和电子取景器中的照片、视频 i 菜单旋转均已通过 ARM 模拟测试，覆盖波轮快调、照片 AF 区域模式和视频画面尺寸/帧频选择页。

从 v0.39.1 起，行末按右进入下一行首项，行首按左进入上一行末项。到达菜单首尾时循环。

Starting with v0.39.1, pressing Right at the end of a row moves to the first item of the next row. Pressing Left at the start of a row moves to the last item of the previous row. Navigation wraps at the ends of the menu.

![4×3 i menu in portrait orientation](images/z7ii-portrait-i-menu.png)

## Command-dial quick adjustment / 波轮快速调整

![Picture Control quick adjustment above the portrait i menu](images/z7ii-portrait-quick-adjust.png)

## i-menu settings / i 菜单设置页

**White balance**, **Set Picture Control** and **MB-N11 info** open in the same orientation as the i menu and follow the camera as you turn it. This works in photo and movie mode on the rear screen and in the EVF. **View memory card info** follows the same behavior in photo mode. ARM replay covered all four screens.

在照片和视频模式下，从后屏或电子取景器的 i 菜单打开「白平衡」「设定优化校准」和「MB-N11 信息」时，设置页与 i 菜单朝向一致，打开后也会随相机转动。照片模式的「查看存储卡信息」同样支持旋转。这四个页面已通过 ARM 模拟测试。

![Flash mode settings in portrait orientation](images/z7ii-portrait-flash-settings.png)

## Live view / 取景画面

![Portrait live view with framing grid, histogram, and virtual horizon](images/z7ii-portrait-live-view.jpg)

## Movie live view / 视频取景画面

![Hardware-verified portrait movie display with upright WIDE, audio meters, and OK hint / 已实机验证的视频竖拍画面，WIDE、音频电平和 OK 提示均已转正](images/z7ii-portrait-video.jpg)

## 版本更新 / Version history

### v0.45.0

- 照片和视频 i 菜单打开后可在后屏和取景器中随相机方向切换布局，方向键和后屏触控位置随之调整。已通过 Z 7 II 实机验证。 [PR #60](https://github.com/JKWTCN/z7ii-extensions/pull/60)
- Open photo and movie i menus now rotate on the monitor and in the viewfinder. Directional controls and monitor touch targets follow the new layout. Verified on a Z 7 II.

### v0.39.1

- 竖拍 i 菜单的左右键可跨行移动，已在 Z 7II 实机验证。
- Left and right now move across rows in the portrait i menu, verified on a Z 7II.
- 眼感应器切到取景器再切回后屏时，i 菜单保持竖屏布局。已在 Z 7II 实机确认切回后仍可左右跨行。
- The i menu stays in portrait layout when the eye sensor switches to the viewfinder and back to the rear monitor. Left/right navigation across rows still works after switching back, as verified on a Z 7II.

### v0.38.0

- 照片竖拍时，红色低电量图标现在与后屏左下角的电池轮廓对齐，不再遮挡 ISO 栏。已在 Z 7 II 实机验证。
- In portrait photo live view, the red low-battery warning now aligns with the battery outline at the lower left of the rear screen and leaves the ISO display clear. Verified on a Z 7 II.

### v0.32.0

- 修复照片 i 菜单 AF 区域选择页在竖拍时无法左右移动的问题。实机已确认两种竖持姿势下均可左右移动选中框，并按 OK 确认。
- Fixed left/right movement in the portrait photo i-menu AF-area picker. Moving the highlight left and right and confirming with OK were verified on a Z 7II in both portrait orientations.

### v0.28.1

- 照片竖拍时，即时取景预览指示移至画面左上方，避免遮挡左下角的快门速度。
- In portrait photo live view, the live view preview indicator now appears in the upper left, keeping the shutter speed visible in the lower left.

### v0.1.0-preview.44

- 调整 ISO 或曝光补偿时，后屏保留竖拍取景布局。
- Keeps the portrait live-view layout active while adjusting ISO or exposure compensation.

### v0.1.0-preview.42

- 视频画面忙时暂缓更新电平条布局，收紧竖拍电量文字的重定位范围。
- Defers audio-meter layout updates while movie live view is busy and tightens battery-text positioning in portrait orientation.
- 合并模块在完成初始化后再启用竖拍绘制，修正开机阶段的初始化顺序。
- Enables portrait drawing after module initialization to address a startup ordering issue.

### v0.1.0-preview.36

- 竖拍时，快门速度、光圈、ISO、触控 AF 和 i 按钮的触摸位置跟随画面。曝光快调面板和触控模式提示随取景转正。倒置拍摄时，后屏取景信息、快调和 i 菜单采用 180° 布局。
- In portrait live view, the shutter speed, aperture, ISO, touch AF, and i touch targets follow the display. Exposure adjustment panels and touch-mode prompts rotate with the view. Upside-down shooting rotates rear-screen information, quick adjustments, and the i menu by 180°.
- 从横拍切到竖拍时先清除旧电量文字，再画 ISO 框和电量。
- Clears the old battery text before drawing the ISO control and battery display when rotating from landscape to portrait.

### v0.1.0-preview.22

- 竖拍照片 AF-C 下，可在 i 菜单的 AF 区域选项和波轮条中选择主体跟踪。
- Added Subject tracking to the portrait i-menu AF-area picker and command-dial strip in photo AF-C.

### v0.1.0-preview.21

- 竖拍 i 菜单、波轮条和取景状态栏支持自定义宽区域 AF（C1/C2）。
- Added Wide-area AF (C1/C2) to the portrait i menu, command-dial strip, and live-view status bar.

### v0.1.0-preview.14

- 视频竖拍时，左侧显示转正的 L/R 电平条与 WIDE 等麦克风指示，跟踪对焦提示栏同步转正。
- Movie portrait view rotates the L/R audio meters and microphone indicators, including WIDE, along the left edge and rotates the tracking hint strip.

### v0.1.0-preview.6

- 「自动旋转信息显示」随相机语言显示简体中文、繁体中文或英文。
- Auto rotate info follows the camera language in Simplified Chinese, Traditional Chinese, and English.

### v0.1.0-preview.5

- 首次发布后屏竖拍界面，支持拍摄信息、4×3 i 菜单、支持的设置页和实时直方图转正。
- Added portrait rotation for rear-screen shooting information, the 4×3 i menu, supported settings panels, and the live histogram.
