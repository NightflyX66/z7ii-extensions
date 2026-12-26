# 日期水印 / Date stamp

简体中文 | [English](#english)

从「照片拍摄菜单 → 日期水印」设置拍摄日期或时间。功能默认关闭。请使用 `1.70-r5` 宿主，并按[安装说明](quick-start.md#复制模块)复制完整卡载包。

- **水印样式**提供四个内置格式，菜单用 `2006-01-02` 和 `15:04:05` 一类的示例显示格式。选「关闭」停用水印。
- **编辑水印**可调大小、水平位置、垂直位置、边距和颜色。大小以照片短边的百分比计。水平位置 0% 为左、100% 为右，垂直位置 0% 为上、100% 为下。
- **颜色**用方向键或触屏移动网格光标。按 X（放大）切换到 B 滑条，再按一次返回网格。短按方向键调 1，长按每步调 16。按 OK 保存，按 MENU 取消。

水印用于新拍摄的 JPEG，包括 NEF+JPEG 中的独立 JPG，以及机内回放预览。竖拍按回放方向定位，XPAN 图片裁切开启时按裁切后画幅定位。

### 自定义样式

将以下内容保存为模块加载卡上的 `EXTENSIONS/STAMPSTYLE.TXT`。exFAT 也接受 `EXTENSIONS/STAMPSTY.TXT`。FAT32 使用 `Z72EXT/STAMPSTY.TXT`。重新打开「水印样式」即可看到文件选项。

```ini
format=YYYY.MM.DD HH:mm
font=seven-segment
color=#FF962B
opacity=85
size=3%
position=bottom-right
margin=2%
glow=off
```

`format` 必填，支持 `YYYY`、`YY`、`MM`、`DD`、`HH`、`mm`、`ss`。字体可选 `seven-segment` 或 `mono`，位置可选 `bottom-right`、`bottom-left`、`top-right` 或 `top-left`。机内保存的布局和颜色优先于样式里的对应设置，保存在加载卡的 `STAMPLAY.CFG` 和 `STAMPRGB.CFG`。所选样式保存在 `STAMP.CFG`。

## English

Use **Photo Shooting Menu → Date stamp** to add the capture date or time. Date stamp is off by default. Use host `1.70-r5` and follow the [installation guide](quick-start.md#copy-the-module) to copy the complete card package.

- **Stamp style** shows four built-in formats using examples such as `2006-01-02` and `15:04:05`. Select **Off** to disable the stamp.
- **Edit stamp** adjusts size, horizontal and vertical position, margin, and color. Size is a percentage of the short edge. Set horizontal to 0% for left or 100% for right, and vertical to 0% for top or 100% for bottom.
- **Color** lets you move the cursor with the multi selector or by touch. Press X (zoom in) to switch to the B slider and again to return to the grid. A direction press changes a value by 1, and holding changes it by 16 per repeat. Press OK to save or MENU to cancel.

Stamps appear on newly captured JPEGs, including the separate JPG in NEF+JPEG, and in camera playback previews. Positions follow portrait orientation and the cropped frame when XPAN image crop is enabled.

To use the [custom style example](#自定义样式), save it to `EXTENSIONS/STAMPSTYLE.TXT` on the module's loading card. exFAT also accepts `EXTENSIONS/STAMPSTY.TXT`. On FAT32 use `Z72EXT/STAMPSTY.TXT`. Reopen **Stamp style** to select it.

`format` is required and accepts `YYYY`, `YY`, `MM`, `DD`, `HH`, `mm`, and `ss`. Fonts are `seven-segment` and `mono`. Positions are `bottom-right`, `bottom-left`, `top-right`, and `top-left`. Saved in-camera layout and RGB values take precedence over the style's corresponding values. They use `STAMPLAY.CFG` and `STAMPRGB.CFG` on the loading card. The selected style uses `STAMP.CFG`.

## 实机截图与样张 / Camera screenshots and sample photos

| 照片拍摄菜单 / Photo Shooting Menu | 水印菜单 / Stamp menu | 水印样式 / Stamp style |
| --- | --- | --- |
| ![照片拍摄菜单的日期水印入口 / Date stamp in the Photo Shooting Menu](images/date-stamp/photo-shooting-menu.png) | ![日期水印菜单中的样式和编辑入口 / Stamp style and Edit stamp in the Date stamp menu](images/date-stamp/stamp-menu.png) | ![水印样式列表中选中自定义日期时间格式 / Custom date and time format selected in the stamp style list](images/date-stamp/stamp-style.png) |

| 编辑水印 / Edit stamp | RGB 选色 / RGB color |
| --- | --- |
| ![编辑水印页面中的大小、位置、边距和颜色 / Size, position, margin and color in Edit stamp](images/date-stamp/edit-stamp.png) | ![RGB 选色网格、蓝色滑条和预览色块 / RGB color grid, blue slider and preview swatch](images/date-stamp/stamp-color-grid.png) |

以下 JPEG 样张展示右下角水印的颜色和日期格式。点击图片可查看大图。 The JPEG samples show different stamp colors and date formats in the lower-right corner. Open an image to see the stamp at full documentation size.

| 白色日期与时间 / White date and time | 白色日期与时间 / White date and time |
| --- | --- |
| [![键盘样张，白色点分日期和时间水印 / Keyboard sample with a white dotted date and time stamp](images/date-stamp/sample-white-date-time-1.jpg)](images/date-stamp/sample-white-date-time-1.jpg) | [![另一张键盘样张，白色日期和时间位于右下角 / A second keyboard sample with a white date and time stamp in the lower right](images/date-stamp/sample-white-date-time-2.jpg)](images/date-stamp/sample-white-date-time-2.jpg) |

| 橙色日期 / Orange date | 橙色日期与时间 / Orange date and time | 白色连字符日期 / White hyphenated date |
| --- | --- | --- |
| [![键盘样张，右下角仅显示橙色日期 / Keyboard sample showing an orange date stamp](images/date-stamp/sample-orange-date.jpg)](images/date-stamp/sample-orange-date.jpg) | [![键盘样张，橙色水印包含日期和时间 / Keyboard sample showing an orange date and time stamp](images/date-stamp/sample-orange-date-time.jpg)](images/date-stamp/sample-orange-date-time.jpg) | [![键盘样张，白色水印使用年－月－日格式 / Keyboard sample with a white year-month-day stamp](images/date-stamp/sample-white-iso-date.jpg)](images/date-stamp/sample-white-iso-date.jpg) |
