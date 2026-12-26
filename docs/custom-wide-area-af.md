# Custom wide-area AF (C1/C2) / 自定义宽区域 AF（C1/C2）

## 中文

1. 在照片拍摄菜单底部的「静音拍摄」之后打开「自定义宽区域 AF」，选择「宽区域 AF（C1）」或「宽区域 AF（C2）」。
2. 选中预设后直接进入尺寸编辑。用左右键调宽度、上下键调高度。宽度和高度可各自调到取景画面的全宽、全高。预览框会即时更新，按 MENU 保存并返回。
3. 在照片拍摄菜单选择[AF 主体识别选项](af-detection.md)。宽区域 S、L、C1、C2 和自动区域使用同一主体。

从 v0.34.0 起，C1／C2 使用「人物」时，可以使用照片拍摄菜单里的「增强人脸识别」在当前对焦区域内补检人头和眼睛。 [增强人脸识别](enhanced-face-detection.md)

从 v0.43.0 起，C1／C2 设为人物或动物时可显示区域内的多个主体。打开「照片拍摄菜单 → 宽区域主体切换」，可用方向键或 f2 分配的方向键切换区内主体，同时保留区域位置。 [多主体识别框与实机截图](subject-af-multiple-boxes.md)

在[照片 i 菜单的双行选择页](photo-af-area.md)中，上排选 C1 或 C2，下排选主体，按 OK 更新共用的主体，保留宽高。

可在照片拍摄菜单或照片 i 菜单的「AF 区域模式」中选择 C1/C2。高亮 i 菜单里的 AF 区域模式后，也可以用波轮切换。开启「自动旋转信息显示」时，i 菜单和取景状态栏中的 C1/C2 图标会随竖拍界面转正。

在「f2 → 自定义控制」中，可以把 C1/C2 分配给 Fn1、Fn2、AF-ON、辅助选择器中央或照片模式下的录像键。按一下切换，松开后保持。通过快捷键切换到原厂区域时，相机会恢复该区域的对焦框和图标。[AF 区域快捷切换](af-area-shortcut.md)

预设和当前选择保存在加载卡的[配置目录](quick-start.md#配置目录)下的 `WIDEAF.CFG`。放大后的取景框在画面边缘留有少量显示余量。

如果放大后仍有彩线，请在关机前选择「设定菜单 → 导出日志」。将同一目录下最新的 `Z72DGnnn.LOG` 发给维护者，并注明使用的是 C1 还是 C2、区域宽高、主体识别设置，以及彩线出现在哪个显示端（后屏或电子取景器）和哪个操作之后。[日志字段说明](firmware-version.md#导出日志--export-log)

## English

1. At the bottom of the Photo Shooting Menu, scroll past **Silent photography** to **Custom wide-area AF** and select **Wide-area AF (C1)** or **Wide-area AF (C2)**.
2. Selecting the preset opens its size editor directly. Use Left or Right to change the width and Up or Down to change the height. Each dimension can extend to the corresponding edges of the live-view image. The preview updates as you adjust it. Press MENU to save and return.
3. Select [AF Detection options](af-detection.md#english) in the Photo Shooting Menu. Wide S, L, C1, C2 and Auto-area share this subject preference. Each preset keeps its own dimensions.

Starting with v0.34.0, C1/C2 with **People** selected can use **Enhanced face detection** in the Photo Shooting Menu to supplement head and eye candidates within the active focus area. [Enhanced face detection](enhanced-face-detection.md#english)

Starting with v0.43.0, C1/C2 with People or Animals can show multiple subjects within the focus area. Enable **Photo Shooting Menu → Wide-area subject switching** to select an in-area subject with a direction key or an f2 direction assignment while keeping the area in place. [Multiple subject boxes and camera screenshots](subject-af-multiple-boxes.md#english)

In the [two-row photo i menu](photo-af-area.md#english), choose C1 or C2 on the top row and a subject below. Press OK to update the shared subject without changing either preset’s dimensions.

Select C1/C2 under **AF-area mode** in the Photo Shooting Menu or the photo i menu. You can also turn a command dial while the i-menu AF-area tile is highlighted. With **Auto rotate info** enabled, the i-menu and live-view C1/C2 icons follow the portrait layout.

In **f2 → Custom controls**, assign C1/C2 to Fn1, Fn2, AF-ON, the sub-selector center, or the movie-record button in photo mode. Press once to select the preset. It stays selected after release. Selecting a native area with a shortcut restores that area's focus box and icon. [AF-area shortcuts](af-area-shortcut.md)

Preset settings and the active selection are saved in `WIDEAF.CFG` in the module card’s [settings folder](quick-start.md#settings-folder). Enlarged focus-area boxes leave a small display margin at the edges of the image.

If colored lines still appear, select **Setup Menu → Export log** before turning the camera off. Send the latest `Z72DGnnn.LOG` from the same folder. Include the preset (C1 or C2), area width and height, subject detection setting, whether you saw the lines on the monitor or in the viewfinder, and what you did just before they appeared. [Log fields](firmware-version.md#导出日志--export-log)

## 实机截图 / Camera screenshots

### 照片 i 菜单中的主体选择 / Subject selection in the photo i menu

| C1 · 人物 → 飞机 / People → Aircraft | C2 · 鸟类 → 飞机 / Birds → Aircraft |
| --- | --- |
| ![C1 选中人物 / People selected for C1](images/custom-wide-area-af/c1-people.png) | ![C2 选中鸟类 / Birds selected for C2](images/custom-wide-area-af/c2-birds.png) |
| ![C1 切换到飞机 / Aircraft selected for C1](images/custom-wide-area-af/c1-aircraft.png) | ![C2 切换到飞机 / Aircraft selected for C2](images/custom-wide-area-af/c2-aircraft.png) |

### 早期版本的菜单 / Menus in earlier versions

这些截图来自较早通过实机验证的组合模块，首行显示当时位于设定菜单的入口。

These photos come from an earlier camera-tested build. The first row shows the former Setup Menu entry.

| 简体中文 | English |
| --- | --- |
| ![旧版设定菜单中的自定义宽区域 AF](images/custom-wide-area-af/setup-menu-zh-cn.jpeg) | ![Custom wide-area AF in the earlier Setup Menu](images/custom-wide-area-af/setup-menu-en.jpeg) |
| ![宽区域 AF 的 C1 和 C2 预设](images/custom-wide-area-af/presets-zh-cn.jpeg) | ![Wide-area AF presets C1 and C2](images/custom-wide-area-af/presets-en.jpeg) |
| ![C1 的对焦区域大小和主体识别设置](images/custom-wide-area-af/preset-settings-zh-cn.jpeg) | ![Focus area size and subject detection settings for C1](images/custom-wide-area-af/preset-settings-en.jpeg) |
| ![对焦区域大小实时预览，按 MENU 保存](images/custom-wide-area-af/focus-area-size-zh-cn.jpeg) | ![Live focus area size preview with the MENU Done hint](images/custom-wide-area-af/focus-area-size-en.jpeg) |
| ![主体识别选项，人物、动物和关闭](images/custom-wide-area-af/subject-detection-zh-cn.jpeg) | ![Subject detection options for People, Animals, and Off](images/custom-wide-area-af/subject-detection-en.jpeg) |
| ![照片 i 菜单的 AF 区域选择界面，显示 C1 和 C2](images/custom-wide-area-af/i-menu-picker-zh-cn.jpeg) | ![Photo i-menu AF-area picker with C1 and C2](images/custom-wide-area-af/i-menu-picker-en.jpeg) |
| ![通过 i 菜单波轮切换 C1 和 C2](images/custom-wide-area-af/i-menu-dial-zh-cn.jpeg) | ![C1 and C2 in the i-menu command-dial strip](images/custom-wide-area-af/i-menu-dial-en.jpeg) |

### 取景中的 C1 / C1 in live view

![取景状态栏显示 C1，识别框覆盖人物眼部 / C1 in live view with subject detection over the eye](images/custom-wide-area-af/c1-live-view.jpeg)

## 版本更新 / Version history

### v0.33.1

- 修复放大 C1/C2 区域框后，框线换色时可能出现的彩线。大框换色时使用独立的缓冲区，避免覆盖前一种颜色的位图。已通过 Z 7 II 实机验证。
- Fixed colored lines that could appear when an enlarged C1/C2 focus-area box changed color. Large boxes now use separate buffers so a color change leaves the previous bitmap intact. Verified on a Z 7 II.

### v0.33.0

- 修复放大 C1/C2 后，取景中的区域框和主体框可能消失的问题。Z 7 II 实机确认 C1 40×40 恢复显示两种框，边缘无色线。C2 20×20 正常显示区域框。
- Fixed an issue where enlarged C1/C2 focus-area and subject boxes could disappear in live view. On a Z 7 II, C1 at 40 × 40 displayed both boxes without colored lines at the edges, and C2 at 20 × 20 displayed its focus-area box.

### v0.32.0

- 修复 C1/C2 对焦区域设为 40×40 时取景出现色线的问题。已在 Z 7 II 上验证，半按和松开快门时均无色线。
- Fixed colored lines in live view when the C1/C2 focus area is set to 40 × 40. On a Z 7 II, no colored lines appeared when half-pressing or releasing the shutter button.

### v0.1.0-preview.51

- 修复在原厂「对焦模式／AF 区域模式」中切换 C1/C2 时要转动多格的问题。AF-C 拨轮列表支持主体跟踪，按住 Fn1 时黄色 AF 区域图标随选择更新。
- Fixed dial cycling through C1 and C2 in Nikon's Focus mode/AF-area mode control. The AF-C dial also includes Subject tracking, and the yellow AF-area icon follows the selection while Fn1 is held.

### v0.1.0-preview.42

- 先完成自定义宽区域 AF 绘制的初始化，再启用对应的显示回调。
- Completes initialization of custom wide-area AF drawing before activating its display callback.

### v0.1.0-preview.38

- 修复 C1/C2 宽高受原厂宽区域 AF（L）尺寸限制的问题。两个方向可分别调至全宽、全高，最大时覆盖整个取景画面。2026-11-25 在 Z 7 II 实机验证。
- Fixed the C1/C2 size cap inherited from Wide-area AF (L). Width and height can each reach the edges, covering the full frame at maximum size. Verified on a Z 7 II on November 25, 2026.
- 尺寸预览随宽高调整更新，取景中的对焦框在画面边缘内显示。
- Updated the size preview and keeps the live focus box within the frame edges.

### v0.1.0-preview.27

- 修复 AF-S 下打开 i 菜单 AF 区域选择页时可能卡死的问题。
- Fixed a freeze that could occur when opening the i-menu AF-area picker in AF-S.

### v0.1.0-preview.21

- 首次加入 C1/C2 自定义宽区域 AF。两个预设可独立设置区域宽高和主体识别，支持 i 菜单、波轮和 f2 快捷键切换。
- Added Wide-area AF (C1/C2) with independent width, height, and subject detection settings. The presets are accessible through the i menu, command dials, and f2 shortcuts.
- 尺寸预览随方向键调整，C1/C2 参数和当前选择在开机时从 SD 设置恢复。
- The size preview updates as the directional buttons are pressed. C1/C2 settings and the active selection are restored from the SD card at startup.
