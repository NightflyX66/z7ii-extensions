# 版本更新 / Version history

<!-- 发布流程会把下方标记之间的宿主固件要求放到每份 Release 说明开头。更新要求时编辑段落正文，保留两条标记。 -->

<!-- release-compatibility:start -->

## 兼容性要求 / Host firmware requirements

`1.70-r5` 是标准卡载组合所需的宿主。从 v0.45.0 起，已安装 r5 的机身只需将同一发布包的 `Z72APP.BIN`、`Z72MAIN.BIN`、`Z72SLV.BIN` 和 `Z72SMAIN.BIN` 一起更新到同一张卡的根目录，无需重刷宿主。 [快速开始](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/quick-start.md)

USB 外接识别请下载 ZBridge。 [下载与连接说明](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/usb-external-af.md)

The standard card package requires host firmware `1.70-r5`. Starting with v0.45.0, cameras already on r5 only need a card update. Copy `Z72APP.BIN`, `Z72MAIN.BIN`, `Z72SLV.BIN`, and `Z72SMAIN.BIN` from the same release to the root of the same card. [Quick Start](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/quick-start.md#english)

For USB external recognition, install ZBridge. [Download and setup](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/usb-external-af.md#english)

<!-- release-compatibility:end -->

<!-- 将新版本放在宿主固件要求下方、已有版本上方，使用 `## vX.Y.Z` 或 `## vX.Y.Z-preview.N` 作为标题。 -->

## v0.45.0

### 卡载模块 / Card modules

- 标准卡载包改用主副核独立内存。主侧独立区为 16 MiB，副侧独立区扩展到 15 MiB，原厂内存池容量保持原样。已安装 `1.70-r5` 的机身更新同一张卡上的四个 BIN 即可。 [安装说明](docs/card-installation.md)
- The standard card package uses dedicated memory for both processors, with a 16 MiB main window and a 15 MiB secondary window. Factory memory pool capacities stay the same. Cameras already on `1.70-r5` only need the four BIN files updated together on the same card. [Installation guide](docs/card-installation.md#english)

### 照片功能 / Photo features

- 新增「照片拍摄菜单 → **皮肤柔和**」，可选关闭、低、标准、高。主、副 E6 均可在 JPEG 编码前按本次曝光的脸框进行局部柔化，支持连拍。 [皮肤柔和](docs/skin-softening.md)
- Added **Skin softening** to the Photo Shooting Menu with Off, Low, Standard and High settings. Both EXPEED 6 processors can soften skin before JPEG encoding using face boxes from the current exposure, including during continuous shooting. [Skin softening](docs/skin-softening.md#english)

- **释放模式记忆**。AUTO、P、S、A、M 共用一份设置，开机时恢复单张、连拍档位或自拍及延迟。修复了在 M 档从高速连拍（延长）切到自拍后，重启又回到连拍的问题。 [释放模式](docs/user-settings.md#释放模式) · [PR #51](https://github.com/JKWTCN/z7ii-extensions/pull/51)
- **Release mode memory** restores the last single-frame, continuous or self-timer setting and timer delay across AUTO, P, S, A and M. In M, switching from Continuous H (extended) to Self-timer now survives a restart. [Release mode](docs/user-settings.md#release-mode) · [PR #51](https://github.com/JKWTCN/z7ii-extensions/pull/51)

- 新增「照片拍摄菜单 → **自拍指示灯**」，默认启用。选择「禁用」后，前绿灯在自拍倒计时和多张自拍间隔内保持熄灭。AF 辅助照明、防红眼和自拍提示音仍可单独使用。 [自拍指示灯](docs/self-timer-lamp.md) · [PR #50](https://github.com/JKWTCN/z7ii-extensions/pull/50)
- **Photo Shooting Menu → Self-timer lamp** defaults to Enable. Choose Disable to keep the front lamp dark during the countdown and between shots. AF assist, red-eye reduction and the self-timer beep remain available. [Self-timer lamp](docs/self-timer-lamp.md#english) · [PR #50](https://github.com/JKWTCN/z7ii-extensions/pull/50)

- **胶片颗粒**同步到 JPG 的缩略图、小预览和大预览，包括 NEF+JPEG 中的 JPG。预览中的颗粒粗细和强度随尺寸缩放，减少放大回放时的观感落差。 [胶片模拟](docs/film-simulation.md)
- **Film grain** now appears in JPEG thumbnails and both embedded previews, including the JPEG in NEF+JPEG capture. Grain size and strength scale with preview dimensions for a smoother transition when zooming in during playback. [Film simulation](docs/film-simulation.md#english)

- **柔光**同步到 JPG 的缩略图、小预览和大预览，包括 NEF+JPEG 中的 JPG。黑柔和白柔的光晕半径随预览尺寸缩放。 [柔光](docs/soft-glow.md)
- **Soft glow** now applies Black mist and White mist to JPEG thumbnails and both embedded previews, including the JPEG in NEF+JPEG capture. The glow radius scales with preview size. [Soft glow](docs/soft-glow.md#english)

- **取景区域**开启「图片裁切」后，JPG 和 NEF 的内嵌缩略图及大小预览也按所选画幅裁切，机内回放使用相同构图。NEF 保留原始 RAW 像素和可撤销的 XMP 裁切。 [取景区域](docs/viewfinder-area.md)
- With **Image crop** enabled, JPG and NEF thumbnails and both embedded previews follow the selected viewfinder framing in camera playback. NEF retains the original RAW pixels and a reversible XMP crop. [Viewfinder area](docs/viewfinder-area.md#english)

- **机内合成**利用双 EXPEED 6 的更多核心加快处理，减少重复读卡。修复可能导致 JPEG 和 NEFX 局部损坏的缓存问题，并修正自适应 DNG 的配准数据同步。 [机内合成](docs/pixel-shift.md#机内合成) · [PR #57](https://github.com/JKWTCN/z7ii-extensions/pull/57)
- **In-camera merge** uses additional cores on both EXPEED 6 processors and reduces repeated card reads. Fixed cache handling that could corrupt parts of JPEG and NEFX files, and corrected alignment data synchronization for adaptive DNG. [In-camera merge](docs/pixel-shift.md#in-camera-merge) · [PR #57](https://github.com/JKWTCN/z7ii-extensions/pull/57)

- 照片组列表可完整显示文件名中的下划线。六种输出格式均可按 `?` 查看帮助，合成时显示百分比，可按 OK 或点按「取消」。合成结束后仅在手动选择「导出日志」时写入诊断文件。 [操作与实测](docs/pixel-shift.md#v0450) · [PR #66](https://github.com/JKWTCN/z7ii-extensions/pull/66)
- Series names now display underscores correctly. Press `?` for help on any of the six formats. The progress screen shows a percentage and supports cancellation by pressing OK or tapping **Cancel**. Use **Export log** to save diagnostics manually. [Controls and camera test](docs/pixel-shift.md#v0450) · [PR #66](https://github.com/JKWTCN/z7ii-extensions/pull/66)

### 拍摄显示 / Shooting display

- **照片 f2 自定义控制**总览中的长按钮名称和功能说明会在左栏自动换行。切换到短文字时会清除上一个选项的两行文字，避免右侧图标留下残字。已通过 Z 7 II 实机验证。 [照片 f2 按钮自定义](docs/f2-custom-controls.md) · [PR #53](https://github.com/JKWTCN/z7ii-extensions/pull/53)
- In the **photo f2 Custom controls** overview, long button names and assignments wrap within the left column. Switching to a shorter label clears both lines and keeps the icons on the right legible. Verified on a Z 7 II. [Photo f2 Custom controls](docs/f2-custom-controls.md#english) · [PR #53](https://github.com/JKWTCN/z7ii-extensions/pull/53)

- **照片和视频 i 菜单**在后屏和电子取景器中都能随相机转动。启用「自动旋转信息显示」后，可在菜单打开时切换横竖拍，选中项保持高亮，方向键和后屏触控位置随布局调整。已通过 Z 7 II 实机验证。 [竖拍界面](docs/portrait-ui.md) · [PR #60](https://github.com/JKWTCN/z7ii-extensions/pull/60)
- With **Auto rotate info** enabled, the **photo and movie i menus** rotate while open on the monitor and in the viewfinder. The selected item stays highlighted, and directional controls and monitor touch targets follow the layout. Verified on a Z 7 II. [Portrait display](docs/portrait-ui.md) · [PR #60](https://github.com/JKWTCN/z7ii-extensions/pull/60)

- 新增「**简易曝光补偿显示**」。照片和视频拍摄菜单可分别开启，默认均关闭。开启后，后屏和取景器在 ± 图标旁显示补偿值，归零松键后仍显示 `0.0Ev`。 [显示设置](docs/custom-disp.md#simple-exposure-comp-display) · [PR #52](https://github.com/JKWTCN/z7ii-extensions/pull/52)
- **Simple exposure comp display** has separate switches in the Photo and Movie Shooting Menus, both off by default. When enabled, the monitor and viewfinder show the value beside the ± icon. At zero, `0.0Ev` stays visible after you release the button. [Display settings](docs/custom-disp.md#simple-exposure-comp-display) · [PR #52](https://github.com/JKWTCN/z7ii-extensions/pull/52)

### 播放与传输 / Playback and transfer

- 新增**安卓互传**。回放 i 菜单可发送单张 JPEG，设定菜单可批量选择最多 16 张。兼容的安卓手机可通过系统互传确认并接收原图。接收端仅测试了小米 14 Pro（HyperOS 4.0.2.0），功能文档含同图实测对比。 [安卓互传](docs/android-transfer.md)
- Added **Android transfer**. Send one JPEG from the playback i menu or select up to 16 in the Setup Menu. Compatible Android phones can accept original JPEGs through system sharing. Receiver testing covered the Xiaomi 14 Pro running HyperOS 4.0.2.0. The feature guide includes timings for the same image across development builds. [Android transfer](docs/android-transfer.md#english)

### 自动对焦 / Autofocus

- **鸟类 AF** 锁定鸟头后，下一帧优先检查预测位置附近的鸟头和眼睛。置信度不足时，同一帧恢复完整搜索。鸟眼局部图像改用双线性插值。已在 Z 7 II 上验证，保留原有采集和轮询间隔。 [鸟类 AF](docs/bird-af.md#v0450) · [PR #58](https://github.com/JKWTCN/z7ii-extensions/pull/58)
- After a head lock, **Bird AF** checks the predicted head and eye region first on the next frame. If confidence is low, it runs a full search on that frame. The eye crop now uses bilinear interpolation. Verified on a Z 7 II with the existing capture and polling intervals. [Bird AF](docs/bird-af.md#v0450) · [PR #58](https://github.com/JKWTCN/z7ii-extensions/pull/58)

- 照片 i 菜单的 [AF 区域模式](docs/photo-af-area.md) 改为上排选区域、下排选主体，支持横竖拍、触摸和双拨盘。宽区域 S 新增主体识别，C1／C2 可直接更换主体并保留各自的尺寸。
- The [photo AF-area picker](docs/photo-af-area.md#english) now has separate rows for areas and subjects, with touch and dual-dial controls in landscape and portrait. Wide-area S gains subject detection. Changing the subject for C1 or C2 preserves its dimensions.

- 照片 AF-C 新增**动态区域 AF（M）**，辅助测距候选范围从 S 的 5 × 5 扩大到 7 × 7。后屏和电子取景器的八个辅助点同步外移，主对焦点保持不变。两档均可分配给 [f2 快捷键](docs/af-area-shortcut.md)。
- Photo AF-C adds **Dynamic-area AF (M)**. It expands the assist range from 5 × 5 in S to 7 × 7. The eight assist dots move outward on the rear screen and EVF while the primary point stays in place. Both sizes are available as [f2 shortcuts](docs/af-area-shortcut.md).

- **增强动物识别**改用 Gen4 V8 两阶段模型。打开一个开关即可为猫和狗补检头部和双眼，无需切换物种。原厂候选优先。旧版「猫」「狗」均按「开」读取，「关」保持关闭。已通过 Z 7 II 实机验证。 [增强动物识别](docs/enhanced-animal-detection.md) · [PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61)
- **Enhanced animal detection** uses the two-stage Gen4 V8 model. One switch enables supplementary head and eye detection for both cats and dogs. Nikon candidates take priority. Existing Cat and Dog settings both load as On. Off stays off. Verified on a Z 7 II. [Enhanced animal detection](docs/enhanced-animal-detection.md#english) · [PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61)

- [飞机 AF](docs/aircraft-af.md#v0450) 和 [车辆 AF](docs/vehicle-af.md#v0450) 升级为全幅 S4 双尺度模型。每个模型在同一帧上用 P3 和 P4 两种尺度查找不同大小的目标，宽区域 AF 仍只选取中心位于区域内的目标。两项均已在 Z 7 II 上验证。 [PR #63](https://github.com/JKWTCN/z7ii-extensions/pull/63) · [PR #64](https://github.com/JKWTCN/z7ii-extensions/pull/64)
- [Aircraft AF](docs/aircraft-af.md#v0450) and [Vehicle AF](docs/vehicle-af.md#v0450) now use full-frame S4 models. Each model searches the same frame at two scales (P3 and P4) for subjects of different sizes. Wide-area AF still requires the subject center to fall inside the selected area. Both modes were verified on a Z 7 II. [PR #63](https://github.com/JKWTCN/z7ii-extensions/pull/63) · [PR #64](https://github.com/JKWTCN/z7ii-extensions/pull/64)

- **增强人脸识别**改为按帧唤醒主 E6 的识别任务，空闲时等待事件。已通过 Z 7 II 实机验证。 [增强人脸识别](docs/enhanced-face-detection.md#按帧唤醒--wake-on-frame-arrival)
- **Enhanced Face Detection** wakes its main EXPEED 6 worker when a frame is ready and waits for an event while idle. Verified on a Z 7 II. [Enhanced Face Detection](docs/enhanced-face-detection.md#按帧唤醒--wake-on-frame-arrival)

### 开发工具 / Developer tools

- 开源鸟类与人物两阶段 AF 训练工具，支持数据准备、分阶段训练、量化微调和定点权重导出。 [鸟类 AF](tools/bird_twostage/README.md) · [人物 AF](tools/people_twostage/README.md) · [PR #65](https://github.com/JKWTCN/z7ii-extensions/pull/65)
- Published tools for preparing datasets, training both AF stages, fine-tuning with quantization and exporting fixed-point weights. [Bird AF](tools/bird_twostage/README.md) · [People AF](tools/people_twostage/README.md) · [PR #65](https://github.com/JKWTCN/z7ii-extensions/pull/65)

- 同步公开飞机和车辆 AF 的数据准备、训练、量化微调、门限校准和 Q9 权重导出工具。 [飞机](tools/aircraft_af/README.md) · [车辆](tools/vehicle_detector/README.md)
- Published the [Aircraft AF](tools/aircraft_af/README.md) and [Vehicle AF](tools/vehicle_detector/README.md) tools for data preparation, training, quantization-aware fine-tuning, threshold calibration and Q9 weight export.

### 感谢贡献 / Contributors

感谢以下 PR 作者。 Thanks to the authors of these pull requests.

- `jackControls` · 自拍指示灯、释放模式记忆、简易曝光补偿显示、f2 文字换行、卡载模块编译检查和 i 菜单旋转 / Self-timer lamp, release mode memory, exposure compensation display, f2 label wrapping, card module build checks and i-menu rotation. [PR #50](https://github.com/JKWTCN/z7ii-extensions/pull/50) · [PR #51](https://github.com/JKWTCN/z7ii-extensions/pull/51) · [PR #52](https://github.com/JKWTCN/z7ii-extensions/pull/52) · [PR #53](https://github.com/JKWTCN/z7ii-extensions/pull/53) · [PR #59](https://github.com/JKWTCN/z7ii-extensions/pull/59) · [PR #60](https://github.com/JKWTCN/z7ii-extensions/pull/60)
- Wilfredo Rafael Rodríguez Hernández (`wilfredor`) · 机内合成加速与文件损坏修复、格式帮助、进度显示和取消按钮 / Faster in-camera merging, fixes for file corruption, format help, progress display and a Cancel button. [PR #57](https://github.com/JKWTCN/z7ii-extensions/pull/57) · [PR #66](https://github.com/JKWTCN/z7ii-extensions/pull/66)
- `chenmale` · 鸟类 AF 锁定后的局部搜索和鸟眼裁切的双线性插值 / Local search after Bird AF locks on and bilinear interpolation for eye crops. [PR #58](https://github.com/JKWTCN/z7ii-extensions/pull/58)
- `ADTouGou` · 猫狗共用的 Gen4 V8 两阶段识别模型 / Unified Gen4 V8 two-stage detection model for cats and dogs. [PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61)
- `nie-yuki` · 飞机和车辆 AF 的 S4 双尺度模型，以及飞机、车辆、鸟类和人物 AF 的训练与导出工具 / Dual-scale S4 models for aircraft and vehicles, plus training and export tools for aircraft, vehicles, birds and people. [PR #63](https://github.com/JKWTCN/z7ii-extensions/pull/63) · [PR #64](https://github.com/JKWTCN/z7ii-extensions/pull/64) · [PR #65](https://github.com/JKWTCN/z7ii-extensions/pull/65)

## v0.44.0

- 修复从 SD 冷启动后，首次在照片 i 菜单按 OK 打开「设定优化校准」时可能缺少 L 槽的问题。已通过 Z 7 II 实机验证。 [照片 3D LUT](docs/3d-lut.md#v0440)
- Fixed missing L slots when opening **Set Picture Control** with **OK** from the photo i menu for the first time after a cold boot from SD. Verified on a Z 7 II. [Photo 3D LUTs](docs/3d-lut.md#v0440)

- 照片 f2 的「切换对焦旋向（长按）」支持全部 13 个可分配按下动作的机身按键，涵盖 5 个原厂按键和 8 个扩展按键。删除键、播放键和释放模式键已通过 Z 7 II 实机验证。 [照片 f2 按钮自定义](docs/f2-custom-controls.md#v0440) · [Issue #33](https://github.com/JKWTCN/z7ii-extensions/issues/33)
- **Toggle focus direction (hold)** supports all 13 body buttons with individual press assignments in photo f2, covering five stock and eight extension assignments. Delete, Playback, and Release mode were verified on a Z 7 II. [Photo f2 Custom controls](docs/f2-custom-controls.md#v0440)
- 补全照片 f2 简体中文「方向键（上／下／左／右）」的「键」字。
- Restored the missing character in the Simplified Chinese labels for all four photo f2 direction assignments.
- 灵活色彩校准库新增 `PORTRA-400.NP3` R2，共 116 条记录。同一暖光场景的 Z 7 II 实拍平均 ΔE76 从 14.74 降至 3.77。 [灵活色彩校准](docs/flexible-color.md#v0440)
- Added `PORTRA-400.NP3` R2 to the Flexible Color calibration library, bringing the total to 116 records. Mean ΔE76 in Z 7 II photos of the same warm-lit scene fell from 14.74 to 3.77. [Flexible Color calibration](docs/flexible-color.md#v0440)

- 新增「照片拍摄菜单 → 日期水印」，默认关闭。支持四种内置格式、`STAMPSTYLE.TXT` 自定义样式，以及机内调整大小、位置、边距和 RGB 颜色。水印适用于 JPEG、NEF+JPEG 的独立 JPG 和机内回放预览，支持竖拍和 XPAN 裁切。已通过 Z 7 II 实机验证。 [日期水印](docs/date-stamp.md)
- **Photo Shooting Menu → Date stamp** adds four built-in formats, custom `STAMPSTYLE.TXT` styles, and in-camera size, position, margin, and RGB controls. It is off by default. Stamps appear in JPEGs, separate JPEGs from NEF+JPEG capture, and camera playback previews, with placement for portrait shots and XPAN crop. Verified on a Z 7 II. [Date stamp](docs/date-stamp.md#english)
- 修复 Open Gate 待机和录像中拍照花屏，以及待机拍照后退回同帧率 1080p 的问题。已通过 Z 7 II 实机验证。 [Open Gate 视频](docs/movie-open-gate.md#v0440)
- Fixed corrupted photos in Open Gate standby and during recording. Taking a photo in standby now preserves the selected 1372P setting. Verified on a Z 7 II. [Open Gate video](docs/movie-open-gate.md#v0440)

- 像素变化拍摄新增快速和自适应两种高级 DNG。TIF、NEFX、JPEG、普通 DNG 和两种高级 DNG 均支持双 E6，需搭配 `1.70-r5` 宿主及配对的主副模块。相同四张原片的 NEFX 实测由单 E6 的 77.206 秒缩短至双 E6 的 64.400 秒。 [像素变化拍摄](docs/pixel-shift.md#单-e6-与双-e6-实机合成对照--single-and-dual-e6-camera-timings) · [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38)
- Pixel shift adds fast and adaptive advanced DNG modes. Both advanced modes and TIF, NEFX, JPEG, and standard DNG support dual EXPEED 6 with the `1.70-r5` host and matching main and secondary modules. The same four frames took 77.206 s to merge as NEFX on a single E6 and 64.400 s with dual E6. [Pixel shift timings](docs/pixel-shift.md#单-e6-与双-e6-实机合成对照--single-and-dual-e6-camera-timings)
- 新增「补写照片镜头品牌」，默认关闭。开启后，保留已有品牌。NEF 的品牌字段缺失或为空、JPEG 的品牌字段为空且有可用空间时，根据可识别的镜头型号补全。 [照片镜头品牌](docs/advanced-pixel-shift/LENS_METADATA.md)
- **Fill photo lens brand** is off by default and preserves existing values. With a recognized lens model, it fills a missing or blank brand in NEF, or a blank brand in JPEG when the file has room for the value. [Photo lens metadata](docs/advanced-pixel-shift/LENS_METADATA.md)
- 提供 `z7ii-pixelshift` Windows x64 命令行工具，支持在电脑上合成像素变化拍摄的 NEF 并输出高级 DNG。SD 发布包及工具包均随附第三方许可声明。 [工具下载](releases/z7ii-pixelshift-windows-x64.zip) · [使用说明](tools/z7ii_pixelshift/README.md)
- Added the `z7ii-pixelshift` Windows x64 command-line tool for merging pixel-shift NEF series into advanced DNG on a computer. Third-party notices are included with the SD package and the tool. [Download](releases/z7ii-pixelshift-windows-x64.zip) · [Usage](tools/z7ii_pixelshift/README.md)

- 设定菜单新增「优雅动画」，默认关闭。开启后可滑动浏览竖向菜单，松手后列表逐渐减速，轻触即可停下。已在 Z 7 II 实机验证。 [菜单惯性滚动](docs/menu-scroll.md) · [PR #46](https://github.com/JKWTCN/z7ii-extensions/pull/46)
- **Setup Menu → Elegant animation** enables inertial scrolling in vertical lists. Flick to scroll and tap to stop. Off by default and verified on a Z 7 II. [Menu scrolling](docs/menu-scroll.md#english) · [PR #46](https://github.com/JKWTCN/z7ii-extensions/pull/46)
- 设定菜单新增「播放时保持 LCD 显示」和「菜单中保持 LCD 显示」，两项默认关闭。「自动显示开关」模式下可分别避免眼感应器将回放或完整菜单切到取景器。已在 Z 7 II 实机验证。 [LCD 保持显示](docs/lcd-hold.md) · [PR #47](https://github.com/JKWTCN/z7ii-extensions/pull/47)
- Two Setup Menu switches keep playback or full menus on the LCD when the eye sensor is covered in Automatic display switch mode. Both default to off and were verified on a Z 7 II. [LCD hold](docs/lcd-hold.md#english) · [PR #47](https://github.com/JKWTCN/z7ii-extensions/pull/47)
- 缩减菜单表和快门音效的静态内存占用，释放约 618 KiB。
- Reduced static memory use in menu tables and shutter audio by about 618 KiB.

- 快门音效只缓存实际使用的 PCM，构图参考在读图后释放暂存区。日期水印关闭时不申请编码备份，开启后按水印区域申请，用完释放。相较加入这些优化前的组合版，主模块开机申请量减少约 2.52 MiB，副模块减少约 1.25 MiB。
- Shutter audio caches only decoded clips that have been loaded. Composition reference releases its temporary read buffer after use. Date stamp allocates a backup for the affected region during encoding and frees it immediately afterward. These changes reduce startup allocation by about 2.52 MiB on the main module and 1.25 MiB on the companion.

- 照片 f2 新增「循环切换 AF 区域模式」。13 个按键可分别勾选要循环的区域，切换时会跳过当前 AF-S 或 AF-C 不可用的区域。原有固定区域快捷键继续可用。 [AF 区域快捷切换](docs/af-area-shortcut.md)
- **Cycle AF-area mode** in photo f2 lets each of the 13 controls cycle through its own selection of areas. It skips areas unavailable in AF-S or AF-C. Fixed-area shortcuts remain available. [AF-area shortcuts](docs/af-area-shortcut.md)
- 照片 AF 区域保留按主体区分的宽区域 L 和自动区域选项，f2 循环可分别勾选。C1／C2 各自保存尺寸和主体，取景沿用区域与主体的组合图标。 [AF 区域快捷切换](docs/af-area-shortcut.md) · [C1／C2 设置](docs/custom-wide-area-af.md)
- Wide-area L and Auto-area keep separate choices for each subject in the photo AF-area list and f2 cycle. C1 and C2 save their own dimensions and subject, and live view uses the combined area and subject icons. [AF-area shortcuts](docs/af-area-shortcut.md) · [C1/C2 setup](docs/custom-wide-area-af.md#english)
- 后屏及取景器各有四个自定义 DISP 页面，可分别设置基本和详细拍摄信息。修复水平仪页面的白平衡闪烁，并减少重复的焦距刷新。自定义 DISP 已在 Z 7 II 实机验证。 [自定义 DISP 页面](docs/custom-disp.md) · [PR #55](https://github.com/JKWTCN/z7ii-extensions/pull/55)
- Four custom DISP pages per display offer separate basic and detailed shooting info. The update fixes white balance flicker on the horizon page and reduces repeated focal-length redraws. Custom DISP was verified on a Z 7 II. [Custom DISP pages](docs/custom-disp.md#shooting-information--拍摄信息) · [PR #55](https://github.com/JKWTCN/z7ii-extensions/pull/55)

- 增强人脸识别采用两阶段纯整数人物模型，在同一帧检测人物并定位双眼。实机日志记录 13 次有效副核候选，写入 4 帧头框和 12 帧眼框。 [增强人脸识别](docs/enhanced-face-detection.md) · [PR #49](https://github.com/JKWTCN/z7ii-extensions/pull/49)
- Enhanced face detection uses a two-stage integer model to detect people and localize both eyes in the same frame. A camera log recorded 13 valid companion responses, 4 frames with added head boxes and 12 with added eye boxes. [Enhanced face detection](docs/enhanced-face-detection.md#english) · [PR #49](https://github.com/JKWTCN/z7ii-extensions/pull/49)
- 增强动物识别升级为 Gen3 猫狗串联模型。实机确认猫狗均在副 E6 运行，狗档返回 2 个有效头框，本次采样尚无通过两帧确认的补框。 [增强动物识别](docs/enhanced-animal-detection.md) · [PR #48](https://github.com/JKWTCN/z7ii-extensions/pull/48)
- Enhanced animal detection uses the Gen3 cat and dog cascade. Both modes ran on the second EXPEED 6 in camera tests. Dog mode returned two valid head boxes, and neither mode produced a confirmed candidate in this sample. [Enhanced animal detection](docs/enhanced-animal-detection.md#english) · [PR #48](https://github.com/JKWTCN/z7ii-extensions/pull/48)

### 感谢贡献 / Contributors

感谢以下 PR 作者。 Thanks to the authors of these pull requests.

- Wilfredo Rafael Rodríguez Hernández (`wilfredor`) · 高级 DNG 合成与桌面工具 / Advanced DNG merging and desktop tools. [PR #38](https://github.com/JKWTCN/z7ii-extensions/pull/38)
- `jackControls` · 菜单惯性滚动与 LCD 保持 / Inertial menu scrolling and LCD hold. [PR #46](https://github.com/JKWTCN/z7ii-extensions/pull/46) · [PR #47](https://github.com/JKWTCN/z7ii-extensions/pull/47)
- `ADTouGou` · 猫狗 Gen3 模型 / Cat and dog Gen3 models. [PR #48](https://github.com/JKWTCN/z7ii-extensions/pull/48)
- `nie-yuki` · 人物两阶段检测与双眼定位 / Two-stage people detection and dual-eye localization. [PR #49](https://github.com/JKWTCN/z7ii-extensions/pull/49)
- `NightflyX66` · AF 区域循环与自定义 DISP 改进 / AF-area cycling and custom DISP improvements. [PR #55](https://github.com/JKWTCN/z7ii-extensions/pull/55)

## v0.43.0

- 修复照片 f2 总览中长说明覆盖图标并留下残字，以及按 OK 有时无法打开按键分配页的问题。已通过 Z 7 II 实机验证。 [照片 f2 按钮自定义](docs/f2-custom-controls.md#v0430)
- Fixed long labels overlapping icons and leaving stray text in the photo f2 overview. Fixed an issue where pressing OK could fail to open a button’s assignment page. Verified on a Z 7 II. [Photo f2 Custom controls](docs/f2-custom-controls.md#v0430)
- 修复照片 f2 按键分配页无法上下滑动翻页的问题。已在 Z 7 II 上验证「副选择器中央」和「方向按钮（左）」。 [照片 f2 按钮自定义](docs/f2-custom-controls.md#v0430)
- Fixed vertical swipe scrolling in photo f2 assignment lists. Verified on a Z 7 II for **Sub-selector center** and **Left button**. [Photo f2 Custom controls](docs/f2-custom-controls.md#v0430)

- 设定菜单新增「控制面板电量显示」，默认关闭，仅在 `1.70-r5` 宿主上显示。已在 Z 7 II 实机确认满电时后屏显示 100%、肩屏显示 99。 [功能说明与实机照片](docs/control-panel-battery.md)
- **Setup Menu → Control panel battery %** is available on host `1.70-r5` and defaults to off. A Z 7 II hardware check confirmed 100% on the rear screen and 99 on the top panel at full charge. [Feature guide](docs/control-panel-battery.md#english)
- 赞美 [tylermcm](https://github.com/tylermcm) 贡献控制面板电量显示。 [PR #43](https://github.com/JKWTCN/z7ii-extensions/pull/43)
- Thanks to [tylermcm](https://github.com/tylermcm) for contributing the control panel battery percentage display. [PR #43](https://github.com/JKWTCN/z7ii-extensions/pull/43)

- 照片模式下，LCD 和 EVF 可独立设置 DISP 页面及组件，各自记住所选页面。EVF 自定义默认关闭。已在 Z 7 II 实机验证 EVF 从「曝光」切回「标准」，以及眼感切换后两边各自恢复页面。 [功能说明与实机截图](docs/custom-disp.md)
- In photo mode, the monitor and EVF have separate DISP pages and component settings, and each remembers its selected page. EVF customization is off by default. A Z 7 II test verified cycling from Exposure back to Standard and restoring each display’s page after switching with the eye sensor. [Feature guide and camera screenshots](docs/custom-disp.md)
- 赞美 [NightflyX66](https://github.com/NightflyX66) 贡献照片模式下独立的 EVF DISP 页面设置。 [PR #39](https://github.com/JKWTCN/z7ii-extensions/pull/39)
- Thanks to [NightflyX66](https://github.com/NightflyX66) for contributing independent EVF DISP settings in photo mode. [PR #39](https://github.com/JKWTCN/z7ii-extensions/pull/39)

- 非 CPU 镜头合焦辅助新增 EVF 支持，可选择尼康或反向旋向，并通过照片 f2 长按切换。N/R 旋向提示可短暂显示或常显。已通过 Z 7 II 实机验证。 [功能说明与实机截图](docs/non-cpu-focus-assist.md#v0430) · [Issue #33](https://github.com/JKWTCN/z7ii-extensions/issues/33)
- Non-CPU lens focus assist now works in the EVF. Choose Nikon or reversed ring direction, or switch with an assigned photo f2 long press. The N/R indicator can appear briefly or stay visible. Verified on a Z 7 II. [Feature guide and camera screenshots](docs/non-cpu-focus-assist.md#v0430)

- 非 CPU 镜头新增默认开启的「电子测距」，可提示前焦／后焦并显示原厂合焦绿框。陷阱对焦可在电子测距确认合焦时触发。已通过 Z 7 II 实机验证。 [功能说明与实机截图](docs/non-cpu-focus-assist.md#v0430)
- Non-CPU lenses gain an **Electronic rangefinder** that is on by default. It shows near or far arrows and the camera’s green focus box, and its focus confirmation can trigger trap focus. Verified on a Z 7 II. [Feature guide and camera screenshot](docs/non-cpu-focus-assist.md#v0430)

- 照片自动区域 AF、宽区域 L 和自定义 C1／C2 支持多主体识别框与双眼框。照片拍摄菜单新增「宽区域主体切换」，可用原厂方向键或 f2 分配的方向键切换区内主体。多框显示、切换和截图已通过 Z 7 II 实机验证。 [功能说明与实机截图](docs/subject-af-multiple-boxes.md) · [取景截图](docs/screen-capture.md#v0430)
- Photo Auto-area AF, Wide-area L, and custom C1/C2 can display multiple subjects and both detected eyes. **Wide-area subject switching** allows the native direction keys or f2 direction assignments to select an in-area subject. Multiple boxes, switching, and screen capture were verified on a Z 7 II. [Feature guide and on-camera screenshots](docs/subject-af-multiple-boxes.md#english) · [Live-view capture](docs/screen-capture.md#v0430)

- 导出日志可保留不完整异常记录的可读前缀，并记录同编号附件的字节数。 [导出日志](docs/firmware-version.md#导出日志--export-log)
- **Export log** can save the readable prefix of a partial crash report and report the attachment size. [Export log](docs/firmware-version.md#导出日志--export-log)
- 「照片拍摄菜单 → 增强动物识别」新增关、猫、狗三种模式，默认关闭。Gen2 R14b 使用猫狗专精模型补检，保留贴边和较小的头框。升级后请重新选择模式，并成对更新主、副模块。Z 7 II 实机日志确认两种模式均提交候选，狗模式触发模型眼锁。 [增强动物识别](docs/enhanced-animal-detection.md)
- **Photo Shooting Menu → Enhanced animal detection** offers Off, Cat, and Dog and defaults to Off. Gen2 R14b uses species-specific models and keeps more small or edge-adjacent head boxes. After upgrading, select the mode again and update both modules together. Z 7 II logs confirmed candidate submissions in both modes and a model eye lock in Dog mode. [Enhanced animal detection](docs/enhanced-animal-detection.md#english)
- 赞美 [ADTouGou](https://github.com/ADTouGou) 贡献 Gen2 R14b 猫狗专精识别模型。 [PR #44](https://github.com/JKWTCN/z7ii-extensions/pull/44)
- Thanks to [ADTouGou](https://github.com/ADTouGou) for contributing the Gen2 R14b species-specific cat and dog detection models. [PR #44](https://github.com/JKWTCN/z7ii-extensions/pull/44)

- 鸟类 AF 换用两阶段纯整数模型，在同一帧检测鸟类并定位可见鸟眼。使用副 EXPEED 6 时请成对更新 `Z72APP.BIN` 和 `Z72SLV.BIN`。Z 7 II 实机日志记录了 717 次副核往返，平均 34.51 ms，零超时。 [鸟类 AF](docs/bird-af.md#v0430)
- Bird AF uses a two-stage integer model to detect birds and refine a visible eye in the same frame. Update `Z72APP.BIN` and `Z72SLV.BIN` together for the second EXPEED 6 path. A Z 7 II log recorded 717 companion round trips averaging 34.51 ms with zero timeouts. [Bird AF](docs/bird-af.md#v0430)
- 赞美 [nie-yuki](https://github.com/nie-yuki) 贡献两阶段纯整数鸟类检测与鸟眼定位模型。 [PR #45](https://github.com/JKWTCN/z7ii-extensions/pull/45)
- Thanks to [nie-yuki](https://github.com/nie-yuki) for contributing the two-stage integer model for bird detection and eye refinement. [PR #45](https://github.com/JKWTCN/z7ii-extensions/pull/45)

## v0.42.0

- 新增实验性的「照片拍摄菜单 → 增强动物识别」，默认 OFF。使用 1.70-r5 和配对主、副模块时，副 E6 使用 #28 的 Q9 头部权重补检猫狗。已在 Z 7 II 上测得副核推理和往返耗时，补检带来的对焦收益待验证。 [增强动物识别](docs/enhanced-animal-detection.md)
- Added experimental **Photo Shooting Menu → Enhanced animal detection**, off by default. With host 1.70-r5 and matching modules, the second EXPEED 6 runs the Q9 cat and dog head detector contributed in #28. Inference and round-trip timings were measured on a Z 7 II. Focusing benefits remain unverified. [Enhanced animal detection](docs/enhanced-animal-detection.md#english)
- 赞美 [ADTouGou](https://github.com/ADTouGou) 贡献猫狗 AF 模型、Q9 定点权重及离线训练和回放工具。 [PR #28](https://github.com/JKWTCN/z7ii-extensions/pull/28)
- Thanks to [ADTouGou](https://github.com/ADTouGou) for contributing the cat and dog AF models, Q9 weights, and offline training and replay tools. [PR #28](https://github.com/JKWTCN/z7ii-extensions/pull/28)

- 「照片拍摄菜单 → 取景区域」新增「图片裁切」开关，默认 OFF。打开后，JPEG 按所选画幅裁切，NEF 保存可撤销的 XMP 裁切框，并保留原厂 RAW 像素和内嵌预览。取景区域选「原厂」时，右侧显示 `3:2`。七种画幅已通过 Z 7 II 实拍核对，Lightroom 可套用 NEF 裁切。 [取景区域](docs/viewfinder-area.md)
- **Photo Shooting Menu → Viewfinder area** adds **Image crop**, off by default. When enabled, JPEGs are cropped to the selected ratio and NEF files carry a reversible XMP crop. NEF retains its Nikon RAW pixels and embedded previews. The right-hand value displays `3:2` for **Original**. All seven ratios were checked on a Z 7 II, and Lightroom applied the NEF crop. [Viewfinder area](docs/viewfinder-area.md#english)

- 新增「照片拍摄菜单 → 柔光」。可独立使用黑柔或白柔，强度分弱、中、强三档，适用于 JPEG 和 NEF+JPEG 的 JPEG 主图。开启时使用单张，自拍每次拍一张。已通过 Z 7 II 实机验证。 [柔光](docs/soft-glow.md)
- Added standalone **Soft glow** to the Photo Shooting Menu. Black mist and White mist have Weak, Medium, and Strong settings for the main JPEG in JPEG or NEF+JPEG capture. Soft glow uses single-frame release and limits the self-timer to one photo per countdown. Verified on a Z 7 II. [Soft glow](docs/soft-glow.md#english)

- 风味灵活颜色新增 `filmic_fabio` 和 `vitalityfilm`（机内显示 `mangofilm`）的 NP3 校准。Z 7 II 复拍的平均 ΔE76 分别从 8.69 降至 2.67、从 6.52 降至 3.71。 [风味灵活颜色](docs/flexible-color.md#v0420)
- Flexible Color adds verified NP3 calibrations for `filmic_fabio` and `vitalityfilm` (shown as `mangofilm` on the camera). Mean ΔE76 in Z 7 II retests fell from 8.69 to 2.67 and from 6.52 to 3.71, respectively. [Flexible Color](docs/flexible-color.md#v0420)

- 开启胶片颗粒后，连拍切为单张，自拍每次拍一张。胶片颗粒、3D LUT 和柔光均停用后，相机在拍摄空闲时恢复原来的连拍档位和自拍张数。 [胶片模拟](docs/film-simulation.md)
- Enabling film grain switches continuous release to single frame and limits the self-timer to one photo per countdown. When film grain, 3D LUTs, and Soft glow are all off, the camera restores the previous continuous release speed and self-timer shot count once capture is idle. [Film simulation](docs/film-simulation.md#english)
- 修复冷启动后首次进入「我的菜单」时，收藏项偶尔显示「无法开始即时取景。请稍候。」的问题。已通过 Z 7 II 实机复测。 [我的菜单](docs/my-menu.md#v0420)
- Fixed an issue where favorites could show “Unable to start live view. Please wait.” the first time My Menu was opened after a cold start. Verified on a Z 7 II. [My Menu](docs/my-menu.md#v0420)

- 修复照片 f2 的删除键画幅快捷操作。按住删除键时，前后拨盘均可切换画幅，松手后退出。同时修复扩展按键调用「我的菜单」和「访问我的菜单中的首项」无响应的问题。 [照片 f2 按钮自定义](docs/f2-custom-controls.md#v0420)
- Fixed the Delete button image-area shortcut in photo f2. Both command dials change the image area while Delete is held, and releasing it closes the adjustment. Also fixed extended buttons assigned to **My Menu** or **Access top item in My Menu**. [Photo f2 Custom controls](docs/f2-custom-controls.md#v0420)

- 修复照片 f2 的播放键与释放模式键互换，包括在释放模式选择页再次按播放键时误进入回放的问题。已通过 Z 7 II 实机验证。 [照片 f2 按钮自定义](docs/f2-custom-controls.md#v0420)
- Fixed the Playback and Release mode button swap in photo f2, including repeat presses of the Playback button in the release mode selector. Verified on a Z 7 II. [Photo f2 Custom controls](docs/f2-custom-controls.md#v0420)

- 副 E6 共享任务改为按请求唤醒，取消配对模块的 5 ms 空闲轮询。自动待机恢复后的首次鸟类 AF 与 JPEG 3D LUT 出片已通过 Z 7 II 实机验证。请成对更新主、副模块。 [副 E6 按请求唤醒](docs/firmware-version.md#副-e6-按请求唤醒--second-expeed-6-on-demand-wake)
- The second EXPEED 6's shared worker now wakes on demand, removing its 5 ms idle polling with matching modules. Bird AF on the first AF-ON press after standby and JPEG capture with a 3D LUT were verified on a Z 7 II. Update both modules together. [Second EXPEED 6 on-demand wake](docs/firmware-version.md#副-e6-按请求唤醒--second-expeed-6-on-demand-wake)

## v0.41.0

- 原厂「我的菜单」支持添加、删除和排序扩展项。收藏和顺序只保存在实际加载 `Z72APP.BIN` 的卡上，无需刷写宿主。已通过 Z 7 II 实机验证。 [我的菜单](docs/my-menu.md)
- Nikon **My Menu** supports adding, removing, and ranking extension favorites. The list and its order are saved on the card that loaded `Z72APP.BIN`. Verified on a Z 7 II. [My Menu](docs/my-menu.md#english)

- 新增「照片拍摄菜单 → 胶片模拟」。胶片颗粒可独立开启，提供强度、粗细和中间调偏向三项调节。支持原厂优化校准和 3D LUT 的 JPEG 成片，已通过 Z 7 II 实机验证。[胶片模拟](docs/film-simulation.md)
- Added **Photo Shooting Menu → Film simulation** with a dedicated grain switch and controls for strength, coarseness, and mid-tone bias. Grain works with stock Picture Controls and 3D LUTs in JPEG capture. Verified on a Z 7 II. [Film simulation](docs/film-simulation.md#english)

- 新增「照片拍摄菜单 → 取景区域」。LCD 和 EVF 支持 1:1、5:4、4:3、16:9、2:1、2.39:1 和 65:24 XPAN 遮幅，默认使用原厂取景。JPEG、NEF、预览和回放沿用原厂影像区域。取景功能已通过 Z 7 II 实机验证。 [取景区域](docs/viewfinder-area.md)
- Added **Photo Shooting Menu → Viewfinder area**. The rear monitor and EVF offer framing masks for 1:1, 5:4, 4:3, 16:9, 2:1, 2.39:1, and 65:24 XPAN. The default is Original. JPEG, NEF, previews, and playback retain the Nikon image area. The framing feature passed testing on a Z 7 II. [Viewfinder area](docs/viewfinder-area.md#english)

- 更新飞机、车辆、鸟类和人物 AF 的识别权重及门限。对照 v0.40.0 的同帧回放显示，飞机总体框召回由 40.95% 升至 62.86%，车辆 CompCars 框召回由 89.73% 升至 97.30%，CUB 鸟身框召回由 15.98% 升至 27.11%。更新后的四模型组合已通过 Z 7 II 实机验收。[飞机](docs/aircraft-af.md#v0410) · [车辆](docs/vehicle-af.md#v0410) · [鸟类](docs/bird-af.md#v0410) · [人物](docs/enhanced-face-detection.md#v0410)
- Updated Aircraft, Vehicle, Bird and People AF weights and thresholds. In matched replay against v0.40.0, aircraft box recall increased from 40.95% to 62.86%, CompCars vehicle recall from 89.73% to 97.30% and CUB bird body recall from 15.98% to 27.11%. The four-model build passed on-camera acceptance on a Z 7 II. [Aircraft](docs/aircraft-af.md#v0410) · [Vehicle](docs/vehicle-af.md#v0410) · [Bird](docs/bird-af.md#v0410) · [People](docs/enhanced-face-detection.md#v0410)
- 赞美 [nie-yuki](https://github.com/nie-yuki) 贡献本版四套 AF 模型的权重和识别门限。 [飞机 PR #27](https://github.com/JKWTCN/z7ii-extensions/pull/27) · [车辆 PR #29](https://github.com/JKWTCN/z7ii-extensions/pull/29) · [鸟类 PR #32](https://github.com/JKWTCN/z7ii-extensions/pull/32) · [人物 PR #30](https://github.com/JKWTCN/z7ii-extensions/pull/30)
- Thanks to [nie-yuki](https://github.com/nie-yuki) for the weights and detection thresholds for this release’s four AF models. [Aircraft PR #27](https://github.com/JKWTCN/z7ii-extensions/pull/27) · [Vehicle PR #29](https://github.com/JKWTCN/z7ii-extensions/pull/29) · [Bird PR #32](https://github.com/JKWTCN/z7ii-extensions/pull/32) · [People PR #30](https://github.com/JKWTCN/z7ii-extensions/pull/30)
- 「设定菜单 → 导出日志」增加飞机和车辆 AF 的主 E6 推理、副 E6 推理及请求往返三组计时。副 E6 需要使用 1.70-r5 和配对的主、副模块。[诊断字段](docs/firmware-version.md#导出日志--export-log)
- **Setup Menu → Export log** adds separate main-processor inference, second-processor inference and round-trip timings for Aircraft and Vehicle AF. The second processor requires host 1.70-r5 and matching modules. [Log fields](docs/firmware-version.md#导出日志--export-log)

- 赞美 [jackControls](https://github.com/jackControls) 贡献连拍组删修复和 macOS 版 Z7II Tools。组删时若 RAW 和 JPEG 有配对记录但缺少其中一份，会保留剩余文件。macOS 版提供简体中文和英文界面，以及五个可独立运行的命令行工具。 [组删 PR #24](https://github.com/JKWTCN/z7ii-extensions/pull/24) · [macOS PR #31](https://github.com/JKWTCN/z7ii-extensions/pull/31) · [macOS 构建说明](tools/macos/README.md)
- Thanks to [jackControls](https://github.com/jackControls) for the burst deletion fix and Z7II Tools for macOS. Burst deletion keeps the remaining file if one member of a recorded RAW/JPEG pair is missing. The macOS app has Simplified Chinese and English interfaces, and all five tools can also run from the command line. [Burst deletion PR #24](https://github.com/JKWTCN/z7ii-extensions/pull/24) · [macOS PR #31](https://github.com/JKWTCN/z7ii-extensions/pull/31) · [macOS build instructions](tools/macos/README.md)

## v0.40.0

- 新增「照片拍摄菜单 → 非 CPU 镜头合焦辅助」，默认开启。后屏清晰度条跟随对焦框，中央附近可显示往近或往远调焦的箭头。 [非 CPU 镜头合焦辅助](docs/non-cpu-focus-assist.md)
- Added **Photo Shooting Menu → Non-CPU lens focus assist**, on by default. The rear-monitor sharpness bar follows the focus point, with near and far direction arrows near the center. [Non-CPU lens focus assist](docs/non-cpu-focus-assist.md#english)

- 修复构图参考图在眼感应器自动切回 LCD 后消失的问题，以及参考图与水平仪同屏时出现的中央方框。已通过 Z 7 II 实机验证。 [构图辅助](docs/composition-reference.md#v0400) · [水平仪样式](docs/virtual-horizon.md#v0400)
- Fixed the composition reference disappearing when the eye sensor switches back to the rear monitor and the central rectangle that appeared when the reference and virtual horizon were visible together. Verified on a Z 7 II. [Composition reference](docs/composition-reference.md#v0400) · [Virtual horizon](docs/virtual-horizon.md#v0400)

- 更新鸟类 AF 联合检测和副核确认。同批回放相比 v0.39.4，副核小鸟命中从 967 增至 1,034，500 ms 内首捕从 57 增至 63；无鸟帧触发维持 4 次，有鸟帧框外误选从 171 降至 112。已通过 Z 7 II 实机验证。请成对更新主、副模块。 [鸟类 AF 模型对比](docs/bird-af.md#v0400)
- Updated joint bird detection and second-processor confirmation. In matched replay against v0.39.4, small-bird hits grew from 967 to 1,034 and acquisition within 500 ms from 57 to 63. Triggers on frames without bird labels held at 4 and off-box selections fell from 171 to 112. Verified on a Z 7 II. Update both modules together. [Bird AF model comparison](docs/bird-af.md#v0400)

- 「增强人脸识别」使用重新训练的头脸联合模型，并按亮度补偿前的取景灰度分档调整弱光检测。同一套 CrowdHuman 测试集上，相比 v0.39.3，原灰度多命中 18 张、少 16 个错框，约四分之一灰度下多命中 19 张、少 2 个错框。已通过 Z 7 II 实机验证。请成对更新主、副模块。 [增强人脸识别对比](docs/enhanced-face-detection.md#v0400)
- Enhanced face detection uses retrained joint head and face weights and adapts low-light detection to the live-view grayscale level before correction. On the same CrowdHuman test set, compared with v0.39.3, it gained 18 hits and had 16 fewer wrong boxes at original grayscale. At approximately one-quarter grayscale, it gained 19 hits and had 2 fewer wrong boxes. Verified on a Z 7 II. Update both modules together. [Enhanced face detection comparison](docs/enhanced-face-detection.md#v0400)

## v0.39.4

- 「照片拍摄菜单 → 3D LUT」集中提供取景预览、基础照片风格和强度。可选 28 种原厂优化校准或原有的「中性」曲线，默认「标准」。强度可设为 0%–100%，每 10% 一档，默认 100%。
- The Photo Shooting Menu’s **3D LUT** page groups Live preview, Base Picture Control, and Strength. Choose from 28 Nikon Picture Controls or the existing Neutral curve. The defaults are Standard and 100% strength. Strength ranges from 0% to 100% in 10% steps.
- 「基础照片风格」和「强度」列表使用原厂滚动条。在同一个 L 槽切换基础照片风格会保留 Y3D4 缓存。两项均已通过 Z 7II 实机验证。请一起更新主、副模块。 [照片 3D LUT 与实机截图](docs/3d-lut.md#v0394)
- Both the Base Picture Control and Strength lists use the stock scrollbar. Changing the base on the same L slot retains its Y3D4 table in memory. Both changes were verified on a Z 7II. Update both modules together. [Photo 3D LUTs and camera screenshots](docs/3d-lut.md#v0394)

## v0.39.3

- 风味灵活颜色 B 槽支持机身兼容的 0300 NP3，保留原厂参数和自定义曲线，独立于机内 C 槽。0310 灵活色彩新增非全范围输入曲线支持。两种格式均已通过 Z 7II 实机验证。 [风味灵活颜色](docs/flexible-color.md#v0393)
- Flexible Color B slots support camera-compatible version 0300 NP3 presets with their original Picture Control parameters and custom curves. B slots remain independent of the camera’s C slots. Version 0310 Flexible Color presets now support curves with limited input ranges. Both formats were verified on a Z 7II. [Flexible Color](docs/flexible-color.md#v0393)
- 照片 3D LUT 启用时限制为单张，自拍每次拍一张。退出 L 槽后恢复原来的连拍档位和 c2 自拍张数。已通过 Z 7 II 实机验证。 [照片 3D LUT](docs/3d-lut.md#v0393)
- Photo 3D LUTs limit shooting to one frame per press, including in self-timer mode. Leaving the L slot restores the previous continuous release setting and c2 self-timer shot count. Verified on a Z 7 II. [Photo 3D LUTs](docs/3d-lut.md#v0393)
- 新增肩屏长曝光倒计时。Z 7II 使用 `1.70-r5` 宿主时，1″–30″ 的普通定时曝光会在肩屏显示剩余秒数。15″ 和 30″ 已通过独立测试模块实机验证。 [肩屏长曝光倒计时](docs/shoulder-countdown.md)
- Added a control-panel countdown for standard timed exposures from 1″ to 30″ on the Z 7II with host firmware `1.70-r5`. The 15″ and 30″ settings were verified on camera with the standalone test module. [Control-panel exposure countdown](docs/shoulder-countdown.md#english)
- 修复连拍组首张受保护时无法批量删除的问题。组删会跳过受保护的照片，纯 JPEG 或纯 RAW 连拍可正确核对文件。新版拍摄并保存校验记录的组，重启后也可批量删除未保护的照片。 [连拍分组回放](docs/burst-playback.md#v0393)
- Fixed batch deletion when the burst cover is protected. Protected photos are kept, and file verification handles JPEG-only and RAW-only bursts. New bursts with saved verification records can still be batch-deleted after a restart. [Burst playback](docs/burst-playback.md#v0393)
- 修复 Open Gate MOV 机内回放。可直接播放 25p、29.97p 和 50p 影片及其 PCM 音轨。29.97p 和 50p 的画面与声音已通过 Z 7 II 实机验证。 [Open Gate 机内回放](docs/movie-open-gate.md#v0393)
- Fixed in-camera playback of Open Gate MOV files at 25p, 29.97p, and 50p with PCM audio. Video and audio playback at 29.97p and 50p were verified on a Z 7 II. [Open Gate playback](docs/movie-open-gate.md#v0393)
- 修复 Open Gate 50p 录制取景和成片的固定竖向错位。 [Open Gate 50p 录制](docs/movie-open-gate.md#50p-录制)
- Corrected stationary vertical seams during Open Gate 50p recording. Secondary Raster fallback was verified on a Z 7 II.  [Open Gate 50p recording](docs/movie-open-gate.md#recording-at-50p)

## v0.39.2

- 实体 MENU 的「照片拍摄菜单 → 设定优化校准」可选择风味灵活色彩 B 槽和 3D LUT L 槽。父菜单右侧显示已确认的槽号，再次打开时自动定位。已通过 Z 7II 实机验证。 [风味灵活色彩](docs/flexible-color.md#v0392) · [照片 3D LUT 与实机截图](docs/3d-lut.md#v0392)
- The Photo Shooting Menu’s **Set Picture Control** adds Flexible Color B slots and 3D LUT L slots. The parent menu shows the confirmed slot number, and reopening the list highlights that slot. Verified on a Z 7II. [Flexible Color](docs/flexible-color.md#v0392) · [Photo 3D LUTs and camera screenshot](docs/3d-lut.md#v0392)
- 预拍摄新增 RAW 类型。预拍帧和全按后的续拍帧均只保存为 `.NEF`。已通过 Z 7II 实机验证。 [预拍摄](docs/jpeg-pre-capture.md#v0392)
- Added RAW-only pre-capture. Buffered frames and the burst after a full press are saved as `.NEF` files only. Verified on a Z 7II. [Pre-capture](docs/jpeg-pre-capture.md#v0392)
- 连拍分组回放支持批量删除组内未保护的照片。选中四宫格或九宫格的分组封面后，按垃圾桶键查看待删和保留张数，再按一次确认。已通过 Z 7 II 实机验证。 [连拍分组回放与实机截图](docs/burst-playback.md#删除组内未保护的照片)
- Burst playback can now delete the unprotected photos in a burst. Select its cover in the four- or nine-image grid, press delete to see the counts, and press delete again to confirm. Verified on a Z 7 II. [Burst playback and camera screenshot](docs/burst-playback.md#delete-unprotected-photos-in-a-burst)
- 减少连拍分组回放中按 **W** 返回缩略图及滚动列表时的重复计数。 [连拍分组回放](docs/burst-playback.md#v0392)
- Reduced repeated burst counts when pressing **W** to return to the thumbnail grid or scrolling through it. [Burst playback](docs/burst-playback.md#v0392)
- Open Gate 新增 30p（29.97 fps）和 50p。画面尺寸／帧频菜单将三档连续排列，取景使用 **1372P** 帧率图标。高画质录像支持「提升视频码率」。 [Open Gate](docs/movie-open-gate.md) · [提升视频码率](docs/movie-bitrate.md)
- Open Gate adds 30p (29.97 fps) and 50p. All three rates are grouped in the frame-rate menu and use **1372P** live-view icons. High-quality recording supports the bitrate boost.  [Open Gate](docs/movie-open-gate.md#english) · [Increase video bitrate](docs/movie-bitrate.md#english)

## v0.39.1

- 修正风味灵活色彩 B 槽和照片 3D LUT L 槽的取景标识，显示实际槽号。照片拍摄菜单新增「3D LUT 取景预览」，默认开启，关闭预览后拍摄的 JPEG 仍应用所选 LUT。 [风味灵活色彩](docs/flexible-color.md) · [照片 3D LUT](docs/3d-lut.md#v0391)
- Photo live view shows the active Flexible Color B slot or 3D LUT L slot. The Photo Shooting Menu adds **3D LUT live preview**, enabled by default. Captured JPEGs still use the selected LUT with preview off. [Flexible Color](docs/flexible-color.md#english) · [Photo 3D LUT](docs/3d-lut.md#english)
- 修复竖拍 i 菜单左右跨行。行末按右进入下一行首项，行首按左进入上一行末项。已在 Z 7II 实机验证。 [后屏竖拍界面](docs/portrait-ui.md#v0391)
- Fixed left/right navigation across rows in the portrait i menu. Right at the end of a row moves to the first item of the next row. Left at the start of a row moves to the last item of the previous row. Verified on a Z 7II. [Portrait display](docs/portrait-ui.md#v0391)
- 修复眼感应器切到取景器再切回后屏时，i 菜单变回横屏的问题。已在 Z 7II 实机确认切回后仍为竖屏，左右键可跨行。 [后屏竖拍界面](docs/portrait-ui.md#v0391)
- Fixed the portrait i menu reverting to landscape after the eye sensor switched to the viewfinder and back to the rear monitor. Verified on a Z 7II that the portrait layout and left/right navigation across rows are preserved. [Portrait display](docs/portrait-ui.md#v0391)

## v0.39.0

- 原厂「蜂鸣音选项」新增「AF-C 仅响一次」，默认开启。半按快门或按住 AF-ON 时，仅首次合焦播放提示音。已通过 Z 7 II 实机验证。 [使用说明与菜单截图](docs/afc-focus-feedback.md#af-c-仅响一次--af-c-beep-once)
- Added **AF-C beep once** to **Beep options**, enabled by default. Only the first focus confirmation beeps while half-pressing the shutter button or holding AF-ON. Verified on a Z 7 II. [Guide and on-camera screenshot](docs/afc-focus-feedback.md#english)
- [手动对焦距离](docs/focus-distance.md)跟随原厂距离条显示米数或 `∞`。开启自动旋转信息显示后，后屏竖拍时距离条和读数一起转正。照片 MF、AF-S、AF-C 转环、两侧竖拍和横竖切换均已通过 Z 7II 实机验证。
- [Manual focus distance](docs/focus-distance.md#english) shows meters or `∞` above the stock focus scale. With Auto rotate info display enabled, the scale and readout rotate together on the rear monitor. Photo MF, AF-S, and AF-C ring updates, both portrait orientations, and switching between portrait and landscape were verified on a Z 7II.
- [照片 3D LUT](docs/3d-lut.md) 的 Y3D4 载入使用域 0 优先的双缓冲与主侧成组解包。同卡同表的菜单载入实测由 2.948 秒缩短至 2.719 秒。
- [Photo 3D LUTs](docs/3d-lut.md#english) now load Y3D4 with double buffering, preferred domain 0 transfers, and batched unpacking on the main processor. The same LUT loaded from the same card through the menu in 2.719 s, down from 2.948 s.
- [导出日志](docs/firmware-version.md#导出日志--export-log) 新增双 E6 原厂异常记录。相机无响应时，可在重新开机后导出已保存的记录。副 E6 需使用 1.70-r5 和本版配对模块。
- [Export log](docs/firmware-version.md#导出日志--export-log) now includes saved crash reports from both EXPEED 6 processors. If the camera freezes, export after restarting. Reports from the second processor require host 1.70-r5 and both module files from this release.
- 照片拍摄菜单新增[主体识别 AF 防遮挡](docs/subject-af-shield.md)，默认关闭。在 `1.70-r5` 上开启后，AF-S 和 AF-C 可核对主体内的测距点。改进[宽区域鸟类 AF-C](docs/bird-af.md) 在半按、AF-ON 和拍摄期间的鸟头复核，减少退回大框的情况。
- Added [Subject AF occlusion guard](docs/subject-af-shield.md#english) to the Photo Shooting Menu, off by default. When enabled on host `1.70-r5`, AF-S and AF-C compare phase samples within the subject. [Wide-area bird AF-C](docs/bird-af.md#english) now checks the head during half-press, AF-ON and capture to reduce fallback to the full area box.
- [照片 3D LUT](docs/3d-lut.md) 的 L 槽改用中性基底，共用取景与 JPEG 的 sRGB 灰阶标定。双 EXPEED 6 四核并行，实测四张全尺寸 JPEG 平均套色约 0.965 秒。修复连续切换大配方后仍使用上一配方的问题。
- [Windows 转换器](releases/cube-to-lut.exe) 固定使用原配方 100% 强度，新增 Y3D3 无损压缩。超出两种压缩格式的容量时，自动生成 48 MiB 的 Y3D4 未压缩表。请同时更新主、副模块，建议用新版转换器重新导出并成对替换文件。
- [Photo 3D LUTs](docs/3d-lut.md#english) now use a neutral L-slot base and shared sRGB gray calibration for live view and JPEGs. Four cores across two EXPEED 6 processors averaged 0.965 s for LUT processing on four full-size JPEGs. Fixed large LUT switches reverting to the previous recipe.
- The [Windows converter](releases/cube-to-lut.exe) uses 100% strength and adds lossless Y3D3 support. When neither compressed format fits, it automatically writes a 48 MiB uncompressed Y3D4 table. Update both camera modules together. We recommend re-exporting both files with the new converter.
- 修复 1080/100p、120p 等不支持 RAW 的规格仍挂接 RAW 中断的问题。 [RAW 视频录制](docs/movie-raw.md)
- Fixed RAW interrupt hooks remaining active in unsupported formats such as 1080/100p and 120p. [RAW video recording](docs/movie-raw.md#english)
- 加快从全屏按 **W** 进入四宫格的速度，支持在连拍组内任意一张放大和缩小。已通过 Z 7 II 实机验证。 [连拍分组回放](docs/burst-playback.md)
- The four-image grid opens faster when pressing **W** from full-frame playback. Zoom works on any shot in a burst. Verified on a Z 7 II. [Burst playback](docs/burst-playback.md#english)
- 加快按保护状态和拍摄日期筛选的速度，支持继续叠加评级条件。已通过 Z 7 II 实机验证。 [筛选的播放](docs/filtered-playback.md)
- Faster filtering by protection status and shooting date, with support for combining these criteria with ratings. Verified on a Z 7 II. [Filtered playback](docs/filtered-playback.md)

## v0.38.0

- 新增[照片 3D LUT](docs/3d-lut.md)。在「设定优化校准」中选择 L01–L16，以「标准」为基础预览，双 EXPEED 6 在 JPEG 编码前执行完整 256³ 查表。套色期间后屏显示「正在应用 3D LUT...」，完成后自动消失。用 [Windows 转换器](releases/cube-to-lut.exe) 将 `.cube` 转成同名 `.LUT` 和 `.Y3D`，一起放入模块卡根目录的 `LUT/`。
- Added [photo 3D LUTs](docs/3d-lut.md#english). Choose L01–L16 in Set Picture Control for a Standard-based preview and a full 256³ lookup on both EXPEED 6 processors before JPEG encoding. The camera displays “Applying 3D LUT...” during processing and clears the message automatically. Use the [Windows converter](releases/cube-to-lut.exe) to create matching `.LUT` and `.Y3D` files from a Cube and place both in `LUT/` on the module card.
- 新增[连拍分组回放](docs/burst-playback.md)。缩略图用首张和张数代表整组。全屏时，副选择器左右切组、上下查看组内照片。分组索引保存在加载模块的卡上，重启后自动恢复。
- Added [burst playback](docs/burst-playback.md#english). Each burst appears as one thumbnail with a shot count. In full frame, tilt the sub-selector left or right to change groups and up or down to browse shots within a group. The camera restores groups from the module card after a restart.
- 照片 f2 自定义控制新增上、下、左、右和 OK。每颗键可单独分配「按下」或「按住转拨盘」的功能，自定义在照片取景中生效。实机截图展示了完整的按键总览和所选按键的机身位置。 [照片 f2 按钮自定义及实机截图](docs/f2-custom-controls.md#v0380)
- Photo f2 Custom controls adds the four multi-selector directions and OK. Assign each button a Press or Hold + turn command dials function for photo live view. On-camera screenshots show the full overview and the highlighted control on the camera diagram. [Photo f2 Custom controls and screenshots](docs/f2-custom-controls.md#v0380)
- 修复照片竖拍时红色低电量图标错位、遮挡 ISO 栏的问题。已在 Z 7 II 实机验证。 [后屏竖拍界面](docs/portrait-ui.md#v0380)
- Fixed the red low-battery warning overlapping the ISO display in portrait photo live view. Verified on a Z 7 II. [Portrait display](docs/portrait-ui.md#v0380)
- 修复从 U1、U2、U3 返回普通档时，U 档的释放模式覆盖原设置的问题。AUTO、P、S、A、M 之间切换仍沿用机身行为。已在 Z 7 II 实机验证。 [释放模式](docs/user-settings.md#v0380)
- Fixed release mode carrying over from U1, U2, or U3 when returning to a regular mode. Switching between AUTO, P, S, A, and M still follows the camera’s native behavior. Verified on a Z 7 II. [Release mode](docs/user-settings.md#v0380)

## v0.37.0

- 照片拍摄菜单新增「自动拍摄」。支持按主体大小或画面运动自动对焦并连拍，开启后取景显示「A」图标。手动半按、全按或按 AF-ON 时优先响应用户操作。已在 Z 7 II 实机确认 AF-C 可自动启动对焦。 [自动拍摄](docs/auto-capture.md)
- Added Auto capture to the Photo Shooting Menu. It focuses and shoots bursts based on subject size or motion and shows an A icon in live view when enabled. Physical shutter and AF-ON presses take priority. Verified that Auto capture starts AF-C on a Z 7 II. [Auto capture](docs/auto-capture.md#english)
- 修复首次截图可能失败，以及菜单或照片回放截图失败、带有取景残留对焦框的问题。取景截图保留主体识别框及其原始颜色。已在 Z 7 II 实机验证组合模块开机后首次按 Fn1、取景黄色识别框、菜单和照片回放截图。 [屏幕截图](docs/screen-capture.md#v0370)
- Fixed first-use screen capture failures and issues that caused menu or photo playback captures to fail or retain live-view focus boxes. Live-view captures preserve subject detection box colors. Verified the first Fn1 capture after startup with the combined module, yellow live-view boxes, and menu and photo playback captures on a Z 7 II. [Screen capture](docs/screen-capture.md#v0370)
- 修复启用 RAW 视频录制后，照片模式开机拍照可能卡死的问题。修复拍照后切回录像模式时漏录 ZRV 的问题。已通过 Z 7 II 实机验证。 [RAW 视频录制](docs/movie-raw.md#v0370)
- Fixed a possible freeze when taking a photo after powering on in photo mode with RAW video recording enabled. Fixed missing ZRV files after taking a photo and returning to movie mode. Verified on a Z 7 II. [RAW video recording](docs/movie-raw.md#v0370)
- 鸟类 AF 更新了联合检测和鸟眼模型，加入飞鸟跨帧跟随与停栖小鸟补检。宽区域 AF-S 和 AF-C 会校正鸟头的小幅移动，AF-C 连拍时额外复核鸟头位置。支持主体设为「鸟类」的 C1／C2。 [鸟类 AF 与回放对比](docs/bird-af.md#v0370)
- Bird AF updates the joint detector and eye model, adds multi-frame tracking for flying birds, and checks for small perched birds. Wide-area AF-S and AF-C correct small head movements. AF-C also rechecks the head position during bursts. This also applies to C1/C2 set to **Birds**. [Bird AF and replay results](docs/bird-af.md#v0370)
- U1、U2、U3 可分别保存单张、低速连拍 L、高速连拍 H、高速连拍（延长）和自拍。释放模式保存在模块加载卡上。已通过 Z 7 II 实机验证。 [U 档释放模式](docs/user-settings.md#释放模式)
- U1, U2, and U3 each save Single frame, Continuous L, Continuous H, Continuous H (extended), or Self-timer on the module card. Verified on a Z 7 II. [U-mode release settings](docs/user-settings.md#release-mode)
- 修复 RAW 存主卡、JPEG 存副卡时，像素变化拍摄无法开始的问题。已通过 Z 7 II 实机验证。 [像素变化拍摄](docs/pixel-shift.md#v0370)
- Fixed pixel shift shooting failing to start with RAW on the primary card and JPEG on the secondary card. Verified on a Z 7 II. [Pixel shift shooting](docs/pixel-shift.md#v0370)
- 增强人脸识别更新了头脸联合模型和独立人眼模型。偏暗时自动调整补检输入亮度，宽区域内可随人物的小幅移动校正补检框和眼点。保留原厂识别结果。 [增强人脸识别与回放对比](docs/enhanced-face-detection.md#回放对比--replay-comparison)
- Enhanced face detection now uses a retrained joint head and face model and a separate eye model. It brightens dark inputs for detection and adjusts supplemental boxes and eye points for small movements in wide-area AF. Stock results keep priority. [Enhanced face detection and replay results](docs/enhanced-face-detection.md#english)
- 修复部分转接镜头在照片取景中显示正确焦距后跳回 `0mm` 或反复跳字的问题。已通过 Z 7 II 实机验证。 [焦距显示](docs/focal-length.md#v0370)
- Fixed focal length reverting to `0mm` or flickering in photo live view with some adapted lenses. Verified on a Z 7 II. [Focal length display](docs/focal-length.md#v0370)
- 赞美 [tylermcm](https://github.com/tylermcm) 贡献「自动拍摄」。 [PR #15](https://github.com/JKWTCN/z7ii-extensions/pull/15)
- Thanks to [tylermcm](https://github.com/tylermcm) for contributing Auto capture. [PR #15](https://github.com/JKWTCN/z7ii-extensions/pull/15)

## v0.36.0

- 修复部分 NP3 预设因自定义曲线轻微回落而无法在风味灵活颜色 B 槽中显示的问题。新增 `R7-KodarkG200.NP3` 校准，原始预设无需修改。 [风味灵活颜色](docs/flexible-color.md#v0360)
- Fixed an issue that hid NP3 presets with slight dips in their custom curves from Flexible Color B slots. Added calibration for `R7-KodarkG200.NP3`. The original preset works unchanged. [Flexible Color](docs/flexible-color.md#v0360)
- 鸟类 AF 改用重新训练的联合模型识别鸟身、鸟头和远处的小鸟，独立鸟眼模型将眼点交给相机原有的选眼功能。支持照片模式的自动区域、宽区域及主体设为「鸟类」的 C1／C2。 [鸟类 AF](docs/bird-af.md#v0360-鸟眼定位--bird-eye-localization)
- Bird AF uses a retrained model to locate bird bodies, heads and distant birds together. A separate eye model supplies eye positions to the camera’s own eye selection system. This works in photo auto-area and wide-area AF, including C1/C2 with **Birds** selected. [Bird AF](docs/bird-af.md#v0360-鸟眼定位--bird-eye-localization)
- 增强人脸识别针对侧脸、背影、遮挡和小人头重新训练。副 E6 双核运行人脸与人头联合模型，主 E6 独立补眼。只有一只眼可见时，可通过镜像复核补交眼点。修复 AF-S 和 AF-C 下人物补检未触发的问题，导出日志可查看模型耗时和单眼补交帧数。 [增强人脸识别](docs/enhanced-face-detection.md#v0360)
- Retrained **Enhanced face detection** for profiles, rear views, occlusion and small heads. Both cores of the second EXPEED 6 run the joint face and head model. The main processor can confirm a single visible eye using a mirrored crop. Fixed missed supplemental detection in AF-S and AF-C. Exported logs include model timings and single-eye submission counts. [Enhanced face detection](docs/enhanced-face-detection.md#english)
- 修复视频取景中切换 P、A、M 曝光模式后重新对焦时，RAW 图标偶尔显示不完整的问题。 [RAW 取景图标](docs/movie-raw.md#取景图标--live-view-icon)
- Fixed an issue that could leave the RAW icon partially visible after refocusing in movie live view following a switch between P, A, and M exposure modes. [RAW live view icon](docs/movie-raw.md#取景图标--live-view-icon)
- 修复使用电子取景器时，波形图在对焦后偶尔跳回原厂直方图的问题。 [曝光图表](docs/histogram-horizon.md#v0360)
- Fixed an issue where the viewfinder could switch from the waveform to the camera’s histogram after focusing. [Exposure graph](docs/histogram-horizon.md#v0360)
- 陷阱对焦、预拍摄、像素变化拍摄、构图辅助和星光视图可按 `?` 查看机内帮助，支持简体中文、繁体中文和英文。已实机验证繁体帮助显示和滚动。 [菜单帮助](docs/menu-help.md#机内帮助)
- Added on-camera `?` help for Trap focus, Pre-capture, Pixel shift shooting, Composition reference, and Starlight view in Simplified Chinese, Traditional Chinese, and English. Traditional Chinese display and scrolling were verified on camera. [On-camera help](docs/menu-help.md#on-camera-help)
- 预拍摄、陷阱对焦、像素变化拍摄等菜单的右侧数值改用原厂样式的图片，合成图片不可用时回退到短文字。 [菜单右侧数值](docs/menu-help.md#菜单右侧数值)
- Menu values for Pre-capture, Trap focus, Pixel shift shooting, and other settings now use Nikon-style pictures, with a short text fallback when a composed picture is unavailable. [Menu values](docs/menu-help.md#menu-values)
- 修复预拍摄在 a6「触发 AF」设为「快门/AF-ON 按钮」时丢失半按对焦的问题。已通过 Z 7 II 实机验证。 [预拍摄](docs/jpeg-pre-capture.md#v0360)
- Fixed loss of shutter half-press autofocus during pre-capture when a6 was set to **Shutter/AF-ON**. Verified on a Z 7 II. [Pre-capture](docs/jpeg-pre-capture.md#v0360)
- 修复开始预拍摄时，取景中的预拍图标偶尔消失的问题。已通过 Z 7 II 实机验证。 [照片拍摄状态图标](docs/photo-capture-status.md#v0360)
- Fixed an issue where the pre-capture icon could disappear in live view when buffering started. Verified on a Z 7 II. [Photo capture status icons](docs/photo-capture-status.md#v0360)
- 鸟类、飞机、车辆、外接识别的独立 AF 区域和对象跟踪支持 U1、U2、U3 分别保存。修复从视频切回照片后丢失扩展 AF 选项的问题。已实机验证。 [U 档扩展设置](docs/user-settings.md#v0360)
- Standalone Bird, Aircraft, Vehicle, and USB recognition AF areas and Subject tracking can be saved separately to U1, U2, and U3. Fixed loss of the extended AF area when returning to photo mode. Verified on a Z 7 II. [U-mode extension settings](docs/user-settings.md#v0360)
- 修复开机进入视频取景或退出菜单后，Open Gate 偶尔退回 1080/25p 的问题。修复连续分段录制时从第二段起可能退出 OG 的问题。已通过 Z 7 II 实机验证。 [Open Gate 视频](docs/movie-open-gate.md#v0360)
- Fixed intermittent fallback to 1080/25p when entering movie live view after power-on or returning from a menu. Fixed a separate issue that could drop Open Gate from the second clip onward when recording consecutive clips. Both fixes were verified on a Z 7 II. [Open Gate video](docs/movie-open-gate.md#v0360)
- 赞美 [tylermcm](https://github.com/tylermcm) 贡献「菜单帮助」和「原厂风格菜单数值图片」。 [PR #14](https://github.com/JKWTCN/z7ii-extensions/pull/14) · [PR #16](https://github.com/JKWTCN/z7ii-extensions/pull/16)
- Thanks to [tylermcm](https://github.com/tylermcm) for contributing Menu help and Nikon-style menu value pictures. [PR #14](https://github.com/JKWTCN/z7ii-extensions/pull/14) · [PR #16](https://github.com/JKWTCN/z7ii-extensions/pull/16)

## v0.35.0

- 照片和视频拍摄菜单的扩展设置可随 U1、U2、U3 保存。每个项目在加载卡上使用独立 CFG。 [U 档扩展设置](docs/user-settings.md)
- Photo and movie extension settings can now follow U1, U2, and U3. Each extension uses a separate CFG on the module card.  [U-mode extension settings](docs/user-settings.md#english)
- 新增 3:2 Open Gate MP4 的机内回放，支持 2058×1372 和 2070×1380 的 25p 影片及其 AAC 音轨。已在 Z 7 II 上确认当前 OG 档位的画面和声音正常。 [Open Gate 回放](docs/movie-open-gate.md#机内回放)
- Added in-camera playback of 3:2 Open Gate MP4 movies at 2058×1372 or 2070×1380, both at 25p, with AAC audio. Picture and sound for the current OG recording mode were verified on a Z 7 II. [Open Gate playback](docs/movie-open-gate.md#in-camera-playback)
- 修复安装电池手柄后，开启电量百分比却显示 `0%` 或原厂电量条的问题。后屏显示当前供电槽的百分比，保留原厂 A／B 标记。已通过 Z 7 II 实机验证。 [电量百分比显示与实机照片](docs/battery-percent.md#battery-grip--手柄电量)
- Fixed incorrect battery percentage display with a battery grip attached. The rear LCD shows the active battery's percentage alongside the native A or B label. Verified on a Z 7 II. [Battery percentage display and on-camera photos](docs/battery-percent.md#battery-grip--手柄电量)
- 新增 RAW 内录取景图标。启用时显示白色，首帧写入后自动变红，停录后恢复白色。已通过 Z 7 II 实机验证。 [RAW 取景图标与实机照片](docs/movie-raw.md#取景图标--live-view-icon)
- Added a RAW recording icon to movie live view. It appears in white when RAW is enabled, turns red after the first RAW frame is written, and returns to white when recording stops. Verified on a Z 7 II. [RAW live view icon and on-camera photos](docs/movie-raw.md#取景图标--live-view-icon)
- 修复照片回放中从闪光拍摄数据页切到优化校准数据页时卡死的问题。已在 Z 7 II 实机确认信息切页、左右换图和电影菜单子页进出正常。
- Fixed a freeze when switching from Flash Data to Picture Control Data during photo playback. Information-page navigation, photo browsing, and movie submenus were verified on a Z 7 II.
- 原厂「蜂鸣音选项」新增「对焦提示音」，可选「仅 AF-S」「仅 AF-C」或「全部」。已通过 Z 7 II 实机验证。 [使用说明与菜单截图](docs/afc-focus-feedback.md#对焦提示音--focus-beep)
- Added **Focus beep** to the camera's **Beep options**, with AF-S only, AF-C only, or both. Verified on a Z 7 II. [Guide and on-camera screenshots](docs/afc-focus-feedback.md#english)

## v0.34.0

- 「增强人脸识别」现支持「宽区域 AF（L－人物）」和主体识别设为「人物」的 C1／C2。人头和眼睛补检受当前对焦框限制，移动或调整对焦框后会丢弃旧结果。 [增强人脸识别](docs/enhanced-face-detection.md)
- **Enhanced face detection** now supports **Wide-area AF (L-people)** and C1/C2 with **Subject detection** set to **People**. Supplemental head and eye candidates are limited to the active focus area. Moving or resizing the area discards results from the previous area. [Enhanced face detection](docs/enhanced-face-detection.md#english)
- 新增「屏幕截图」。在 f2 自定义控制中分配按键，单按可保存菜单、实时取景或回放信息。在设定菜单可选择 JPEG、BMP，或同时保存两种格式。默认仅保存 JPEG。JPEG 使用原厂照片编号，可在机内回放和放大。 [屏幕截图](docs/screen-capture.md)
- Added **Screen capture**. Assign a button in f2 Custom controls and press it once to save a menu, live view, or playback information. Choose JPEG, BMP, or both in the Setup Menu. JPEG is selected by default, uses the camera’s photo numbering, and supports in-camera playback and zoom. [Screen capture](docs/screen-capture.md#english)
- 新增「星光视图」，可在照片拍摄菜单开启，在暗光下提亮照片实时取景的暗部。 [星光视图](docs/starlight-view.md)
- Added **Starlight view** in the Photo Shooting Menu to lift shadows in low-light photo live view. [Starlight view](docs/starlight-view.md#english)
- 赞美 [tylermcm](https://github.com/tylermcm) 贡献「屏幕截图」和「星光视图」。 [PR #13](https://github.com/JKWTCN/z7ii-extensions/pull/13) · [PR #12](https://github.com/JKWTCN/z7ii-extensions/pull/12)
- Thanks to [tylermcm](https://github.com/tylermcm) for contributing Screen capture and Starlight view. [PR #13](https://github.com/JKWTCN/z7ii-extensions/pull/13) · [PR #12](https://github.com/JKWTCN/z7ii-extensions/pull/12)

## v0.33.2

- 修复 FX 4K 视频慢门再次开录时快门可能回到 1/30 秒、片头先暗后亮的问题。开录时沿用取景时选定的慢门曝光。[视频慢门](docs/movie-slow-shutter.md#v0332)
- 缩短片头第一张画面的停留时间，改善 MP4／AAC 封装兼容性。若遇到异常，请在停录后、下次开录前[导出日志](docs/firmware-version.md#导出日志--export-log)。
- 修复从 FAT32 SD 卡加载模块后无法保存设置或导出日志的问题。已在 Z 7II 上通过实机复测。FAT32 使用 `Z72EXT/`，exFAT 仍使用 `EXTENSIONS/`。[配置目录与迁移](docs/quick-start.md#配置目录)
- 修复照片后屏自定义 DISP 开启水平仪时，切换到「静音拍摄」后静音图标消失的问题。静音图标跟随当前预设的「其他信息」开关。 [自定义 DISP 页面](docs/custom-disp.md#v0332)
- 新增照片拍摄菜单「增强人脸识别」。首次使用为 ON。支持在人像自动区域 AF 中补充人头和眼睛候选，可在菜单关闭。[增强人脸识别](docs/enhanced-face-detection.md)
- FX 4K recording now keeps the slow shutter speed selected in live view. This fixes a return to 1/30 s on subsequent takes and a dark start followed by a jump in brightness. [Movie slow shutter](docs/movie-slow-shutter.md#v0332)
- Reduced the initial frame hold and improved MP4/AAC compatibility. If a problem occurs, [export the log](docs/firmware-version.md#导出日志--export-log) after stopping and before the next take.
- Fixed an issue that prevented the camera from saving settings or exporting logs when it loaded the module from a FAT32 SD card. Verified on a Z 7II. FAT32 cards now use `Z72EXT/`. The exFAT folder remains `EXTENSIONS/`. [Settings and migration](docs/quick-start.md#settings-folder)
- Fixed a missing Silent photography icon on custom photo DISP pages when the virtual horizon was enabled. The icon follows the current preset’s Other information setting. [Custom DISP pages](docs/custom-disp.md#v0332)
- Added **Enhanced face detection** to the Photo Shooting Menu. It starts ON on first use and can supplement head and eye candidates in Auto-area AF (people).  [Enhanced face detection](docs/enhanced-face-detection.md#english)

## v0.33.1

- 修复 C1/C2 放大区域框换色时，取景画面可能出现彩线的问题。已通过 Z 7 II 实机验证。「导出日志」保留了区域框诊断信息。[自定义宽区域 AF](docs/custom-wide-area-af.md#v0331) · [导出日志](docs/firmware-version.md#导出日志--export-log)
- 修复进入实时取景后，照片 f2 自定义控制可能导致「视频慢门 (M)」无法切换到 ON 的问题。[视频慢门](docs/movie-slow-shutter.md#v0331)
- 修复波形图与 Open Gate 的冲突。现在可以按任意顺序启用两者，同时保留 Open Gate 录像时的编码元数据重读功能。[曝光图表](docs/histogram-horizon.md#v0331) · [Open Gate 视频](docs/movie-open-gate.md#v0331)
- 修复照片后屏息屏唤醒后自定义 DISP 可能回到第一页的问题。已在 Z 7 II 上确认唤醒后仍显示极简页。[自定义 DISP 页面](docs/custom-disp.md#v0331)
- 主核组合模块构建时自动检查 Inline Hook 冲突，发现入口或跳板重叠、直接读取被改写的指令等问题时报告地址和源码位置并停止构建。[构建检查](docs/inline-hook-checks.md)
- Fixed colored lines that could appear in live view when an enlarged C1/C2 focus-area box changed color. Verified on a Z 7 II. **Export log** includes diagnostics for the focus-area box. [Custom wide-area AF](docs/custom-wide-area-af.md#english) · [Export log](docs/firmware-version.md#导出日志--export-log)
- Fixed an issue where photo f2 Custom controls could prevent **Extended shutter speeds (mode M)** from switching on after entering live view. [Movie slow shutter](docs/movie-slow-shutter.md#v0331)
- Fixed a conflict between Waveform and Open Gate. Either can now be enabled first, and Open Gate can still retry reads of invalid encoder metadata during recording. [Exposure graph](docs/histogram-horizon.md#v0331) · [Open Gate](docs/movie-open-gate.md#v0331)
- Fixed an issue that could reset Custom DISP to the first page when the rear monitor woke up in photo mode. Verified on a Z 7 II with the Minimal page selected. [Custom DISP pages](docs/custom-disp.md#v0331)
- Main module builds now check for inline hook conflicts. Overlapping sites or branch islands and direct reads of patched instructions stop the build with the affected addresses and source locations. [Build checks](docs/inline-hook-checks.md#english)

## v0.33.0

- 修正 Type A 水平仪的俯仰方向。向下压镜头时中央短线上移，向上抬镜头时短线下移。 [水平仪样式](docs/virtual-horizon.md)
- 新增照片 AF-C 合焦反馈。合焦时对焦框变绿，开启蜂鸣音时播放一次原厂提示音。已通过 Z 7 II 实机验收。 [使用说明与实机照片](docs/afc-focus-feedback.md)
- 修复 C1/C2 放大对焦区域后，取景中可能不显示区域框和主体框的问题。已在 Z 7 II 实机复验。 [自定义宽区域 AF](docs/custom-wide-area-af.md)
- 优化双 E6 鸟类 AF 的取帧和派工。副 E6 推理期间，主 E6 可以预先保留下一帧。搜索和重捕获的最短采样间隔为 32 ms。 [鸟类 AF 实机对照](docs/bird-af.md#v0330)
- 新增「曝光图表」。照片取景、视频待机和录制时可在直方图和亮度波形图之间选择，已通过 Z 7 II 实机验收。 [使用说明与实机照片](docs/histogram-horizon.md)
- 照片 f2 新增播放、释放模式和删除键的自定义分配。Fn1／Fn2 原厂选项直接按「按下」和「按住转拨盘」分组，保存后返回总览，机身图随焦点高亮。已通过 Z 7 II 实机验收。 [使用说明与实机照片](docs/f2-custom-controls.md)
- 修复 Open Gate 录制时下方的横向色带及 H.264 输出异常引起的停录。保留 FX 3:2 读出，成片为 2058 × 1372、25p，去除右侧和底部补边。另修复慢动作档位的原厂菜单事件表结束标记遗漏问题。 [Open Gate 视频](docs/movie-open-gate.md)
- 修复录制中短暂的传感器时序偏差可能导致视频慢门退出的问题。「导出日志」增加慢门退出原因、时序重试和设置恢复状态。 [视频慢门](docs/movie-slow-shutter.md#v0330)
- 修复 FX 4K 慢门 MP4 长录后视频轨可能被压短的问题。FX 4K 30p、1/4 秒实机录满 29:59，成片音视频轨等长。 [视频慢门](docs/movie-slow-shutter.md#v0330)
- Corrected the Type A virtual horizon pitch direction. The center marks move up when the lens tilts down and down when it tilts up. [Virtual horizon style](docs/virtual-horizon.md#english)
- Added focus confirmation in photo AF-C. The focus box turns green, and the camera plays its focus-confirmation tone when the beep is enabled. Verified on a Z 7 II. [Instructions and on-camera photo](docs/afc-focus-feedback.md#english)
- Fixed an issue where the focus-area and subject boxes could disappear in live view when enlarging the C1/C2 focus area. Verified on a Z 7 II. [Custom wide-area AF](docs/custom-wide-area-af.md#english)
- Improved capture and dispatch for dual EXPEED 6 Bird AF. The main processor can queue the next frame while the second processor runs inference. The minimum capture interval during search and reacquisition is 32 ms. [Bird AF on-camera comparison](docs/bird-af.md#v0330)
- Added Exposure graph. Choose a histogram or luma waveform for photo live view, movie standby, and recording. Verified on a Z 7 II. [Instructions and on-camera photo](docs/histogram-horizon.md)
- Added the playback, release mode, and delete buttons to photo f2 Custom controls. Stock Fn1/Fn2 assignments appear in the Press and Hold + turn command dials groups. Saving returns to the overview, where the camera diagram highlights the selected button. Verified on a Z 7 II. [Instructions and on-camera photos](docs/f2-custom-controls.md#english)
- Fixed Open Gate horizontal banding during recording and a stop caused by invalid H.264 output metadata. FX 3:2 readout is retained, with padding removed from the right and bottom of the 2058 × 1372, 25p output. Also fixed missing menu event terminators for slow-motion presets. [Open Gate video](docs/movie-open-gate.md#english)
- Fixed an issue where a brief sensor timing mismatch could disengage slow shutter during recording. **Export log** now reports the reason, timing retries, and settings restoration status. [Movie slow shutter](docs/movie-slow-shutter.md#v0330)
- Fixed shortened video playback after a long FX 4K slow-shutter MP4 recording. An on-camera test at FX 4K 30p and 1/4 s reached the 29:59 recording limit and produced matching audio and video track durations. [Movie slow shutter](docs/movie-slow-shutter.md#v0330)

## v0.32.0

- 发布 `1.70-r5` 宿主,增加对另外一颗 e6 的控制.
- 鸟类 AF 结合鸟身置信度和位置筛选鸟头候选，减少背景误框和锁偏。已通过离线回放验证。 [鸟类 AF](docs/bird-af.md)
- 鸟类 AF 可在 `1.70-r5` 上使用副 E6 进行鸟身和头眼检测。CFexpress 实机对照中，平均单次推理从 110.2 ms 降至 35.9 ms。 [双 E6 鸟类 AF](docs/bird-af.md#v0320-双-expeed-6--dual-expeed-6)
- 鸟类 AF 训练集增加火烈鸟,家朱雀,环嘴鸥,美洲金翅雀.
- 飞机和车辆识别与鸟类共用一份 `Z72SLV.BIN`，按当前 AF 模式在副 E6 上推理。三个模型的主副侧同帧输出一致。车辆已通过 CFexpress 实机验证，飞机的副侧推理已通过离线回放。 [飞机 AF](docs/aircraft-af.md) · [车辆 AF](docs/vehicle-af.md)
- 修复 C1/C2 对焦区域设为 40×40 时取景出现色线的问题。已在 Z 7 II 上验证，半按和松开快门时均无色线。 [自定义宽区域 AF](docs/custom-wide-area-af.md)
- 修复竖拍时照片 i 菜单的 AF 区域选择页无法左右移动的问题。两种竖持姿势下的左右选择和 OK 确认均已通过实机验证。 [后屏竖拍界面](docs/portrait-ui.md#v0320)
- 设定菜单新增「水平仪样式」，可选中央双轴 Type A、边缘标尺 Type B 或原厂 Type C，右侧显示当前字母。三种样式均已通过 Z 7 II 实机验收。 [使用说明与实机照片](docs/virtual-horizon.md)
- 修复 FX 4K 慢门 MP4 因 AAC 批次裁剪而提前中断的问题。FX 4K 30p、1/4 秒实机连续录制 10 分 23 秒，音画齐尾。符合条件的录像卡按实际写入量判断容量停录，单段上限仍为 29:59。 [视频慢门](docs/movie-slow-shutter.md)
- Released host firmware `1.70-r5`, adding support for controlling the second EXPEED 6 processor.
- Bird AF uses body confidence and position to screen head candidates, reducing background detections and misplaced locks in offline replay. [Bird AF](docs/bird-af.md#english)
- Bird AF can use the second EXPEED 6 on `1.70-r5` for bird-body detection and head localization. In a CFexpress on-camera comparison, average inference time fell from 110.2 ms to 35.9 ms. [Dual EXPEED 6 Bird AF](docs/bird-af.md#v0320-双-expeed-6--dual-expeed-6)
- Added flamingos, House Finches, Ring-billed Gulls, and American Goldfinches to the Bird AF training set.
- Aircraft and Vehicle AF share one `Z72SLV.BIN` with Bird AF. The second EXPEED 6 runs the model for the selected AF mode. All three models matched their main-processor outputs on the same frames. Vehicle offload was verified on-camera with CFexpress, and aircraft offload was verified in offline replay. [Aircraft AF](docs/aircraft-af.md#english) · [Vehicle AF](docs/vehicle-af.md#english)
- Fixed colored lines in live view when the C1/C2 focus area is set to 40 × 40. On a Z 7 II, no colored lines appeared when half-pressing or releasing the shutter button. [Custom wide-area AF](docs/custom-wide-area-af.md#english)
- Fixed left/right navigation in the portrait photo i-menu AF-area picker. Selection and OK confirmation were verified on a Z 7II in both portrait orientations. [Portrait display](docs/portrait-ui.md#v0320)
- Added **Virtual horizon style** to the Setup Menu with a central Type A display, edge scales in Type B, and the Z 7II display in Type C. The active letter appears on the right. All three styles were verified on a Z 7II. [Guide and on-camera photos](docs/virtual-horizon.md#english)
- Fixed premature stops when an AAC batch exceeded the audio allowance in FX 4K slow-shutter MP4 recording. An on-camera test at FX 4K 30p and 1/4 s recorded for 10 minutes 23 seconds with matching audio and video durations. Eligible cards use bytes written to determine when to stop for capacity. The 29:59 clip limit still applies. [Movie slow shutter](docs/movie-slow-shutter.md#english)

## v0.31.0

- 修复从照片切到视频后，按 DISP 切页可能导致相机卡死的问题。已通过 Z 7II 实机验证。 [自定义 DISP 页面](docs/custom-disp.md)
- 修复 Open Gate 进出 i 菜单或主菜单时退回 1080/25 的问题。将电子减震由开启切到关闭后，仍可录制 2070×1380、25p。已通过 Z 7II 实机验证。 [Open Gate 视频](docs/movie-open-gate.md)
- 视频拍摄菜单新增「提升视频码率」，支持八个原厂高画质规格。1080p60 运动样片从 50.11 提升至 62.45 Mbps，增幅 24.6%。 [提升视频码率](docs/movie-bitrate.md)
- 新增 USB 外接识别。ZBridge 在 Android 手机上本地识鸟，相机执行对焦。照片 AF-S／AF-C 支持宽区域、自动区域、C1／C2 和 f2 快捷切换，USB 图标和识别已通过 Z 7II 实机验证。 [USB 外接识别与下载](docs/usb-external-af.md)
- 补齐照片模式下 f2「设定优化校准」的风味灵活颜色 B 槽。按住指定按钮转动拨盘即可选择配方，与照片 i 菜单共用选择。已通过 Z 7II 实机验证。 [风味灵活颜色](docs/flexible-color.md)
- Fixed a camera freeze that could occur when pressing DISP after switching from photo to movie mode. Verified on a Z 7II. [Custom DISP pages](docs/custom-disp.md)
- Fixed Open Gate falling back to 1080/25 when opening or leaving the i menu or main menu. Turning off Electronic VR preserves 2070 × 1380 at 25p recording. Verified on a Z 7II. [Open Gate video](docs/movie-open-gate.md#english)
- Added **Increase video bitrate** to the Movie Shooting Menu for eight stock high-quality modes. On-camera 1080p60 motion clips averaged 50.11 Mbps with OFF and 62.45 Mbps with ON, a 24.6% increase. [Increase video bitrate](docs/movie-bitrate.md#english)
- Added USB external recognition. ZBridge detects birds on Android and the camera handles autofocus. Photo AF-S and AF-C support wide-area, auto-area, C1/C2, and f2 shortcuts. The USB icons and recognition were verified on a Z 7II. [USB external recognition and download](docs/usb-external-af.md#english)
- Flexible Color B slots are now available through the photo f2 **Set Picture Control** shortcut. Hold the assigned button and rotate a command dial to select a preset. The shortcut and photo i menu share the selection. Verified on a Z 7II. [Flexible Color](docs/flexible-color.md#english)

## v0.30.0

- 组合模块迁移到重构后的功能框架。各功能设置保存在实际加载 `Z72APP.BIN` 的卡的 `EXTENSIONS/` 目录。从旧版升级后，原先只保存在 `Z72APP.CFG` 的选项需重新设置。可保留旧文件用于回退。 [升级说明](docs/quick-start.md#复制模块)
- 照片拍摄功能集中在「照片拍摄菜单」底部、原厂「静音拍摄」之后。电量百分比显示和焦距显示在设定菜单中分别提供独立开关。 [菜单入口](docs/quick-start.md#菜单入口)
- 照片 AF-S／AF-C 新增飞机和车辆识别，均支持自动区域、宽区域、C1／C2 和 f2 快捷切换。鸟类 AF 改为整帧粗检加鸟头定位的两级模型。 [飞机 AF](docs/aircraft-af.md) · [车辆 AF](docs/vehicle-af.md) · [鸟类 AF](docs/bird-af.md)
- 照片取景新增像素变化拍摄、预拍摄和陷阱对焦的状态图标。 [实机画面](docs/photo-capture-status.md)
- 修复 i 菜单和拨轮选择 Open Gate 时的确认和刷新，以及与风味灵活颜色共用回调的问题。改进视频慢门的开录与录制切换，降低 FX 1080p 25p 一秒慢门录像的画面延迟。 [Open Gate 视频](docs/movie-open-gate.md) · [视频慢门](docs/movie-slow-shutter.md)
- 修复 FX 4K 慢门 MP4 停录时丢失尾帧、视频轨过早结束的问题。FX 4K 30p、一秒快门和 AAC 音频实机录制 6 分 43 秒，音画齐尾。 [视频慢门](docs/movie-slow-shutter.md)
- 扩大的宽区域 AF 以轮廓显示。像素变化拍摄在机身支持时临时启用防抖，自动标定支持 RAW／JPEG 分卡。 [自定义宽区域 AF](docs/custom-wide-area-af.md) · [位移标定](docs/IBIS-calibration.md)
- 设定菜单新增「导出日志」，在加载卡保存编号日志，包含启动和录像诊断。 [导出日志](docs/firmware-version.md#导出日志--export-log)
- The combined module now uses the refactored feature framework. Each feature stores its settings under `EXTENSIONS/` on the card that loaded `Z72APP.BIN`. After updating, reapply settings that existed only in `Z72APP.CFG`. Keep the old file for rollback. [Quick Start](docs/quick-start.md#copy-the-module)
- Photo shooting extensions appear at the bottom of the Photo Shooting Menu, after **Silent photography**. Battery percentage display and Focal length display have their own entries in the Setup Menu. [Menu locations](docs/quick-start.md#menu-locations)
- Photo AF-S and AF-C add aircraft and vehicle detection in auto-area, wide-area, and C1/C2 modes, with f2 shortcuts. Bird AF now uses a full-frame search followed by bird-head localization. [Aircraft AF](docs/aircraft-af.md#english) · [Vehicle AF](docs/vehicle-af.md#english) · [Bird AF](docs/bird-af.md#english)
- Photo live view shows status icons for pixel shift, pre-capture, and trap focus. [On-camera examples](docs/photo-capture-status.md)
- Fixed Open Gate confirmation and refresh in the i menu and command-dial picker, including a callback conflict with Flexible Color. Improved slow-shutter recording transitions and reduced image latency at one second in FX 1080p at 25p. [Open Gate](docs/movie-open-gate.md#english) · [Movie slow shutter](docs/movie-slow-shutter.md#english)
- Fixed dropped tail frames and shortened video playback after stopping FX 4K slow-shutter MP4 recording. An on-camera test at FX 4K 30p with a one-second shutter and AAC audio produced matching video and audio durations of 6 minutes 43 seconds. [Movie slow shutter](docs/movie-slow-shutter.md#english)
- Enlarged wide-area AF frames use outlines. Pixel shift temporarily enables vibration reduction where supported, and automatic calibration supports RAW and JPEG routed to separate cards. [Custom wide-area AF](docs/custom-wide-area-af.md#english) · [Calibration](docs/IBIS-calibration.md#why-calibrate)
- **Export log** in the Setup Menu saves numbered startup and movie diagnostics to the module card. [Export log](docs/firmware-version.md#导出日志--export-log)

## v0.29.0

- 新增 Open Gate 视频。在 FX 视频模式下机内录制 2070×1380、25p、3:2 视频。可从原厂「画面尺寸／帧频」菜单选择 **OG 25**。目前 i 菜单和波轮选择有 bug。 [Open Gate 视频](docs/movie-open-gate.md)
- 鸟类 AF 改用单级鸟头识别。取景时跟随已识别的鸟头，跟丢后重新搜索。支持照片 AF-S／AF-C 和 AF-ON。[鸟类 AF](docs/bird-af.md)
- 修复视频慢门在开录时延迟生效的问题。慢门曝光可在取景中预览，录制时可用主指令拨盘换档。改进开录、停录和关机时的计时交接。[视频慢门](docs/movie-slow-shutter.md)
- 构图辅助新增「开机自动开启」，默认 OFF。开启后每次开机进入照片后屏取景时自动显示所选参考图，无需绑定快捷键，仍可手动隐藏。设置独立保存在 `EXTENSIONS/REFBOOT.CFG`。[构图辅助](docs/composition-reference.md)
- 构图辅助不透明度由五档细化为十二档：10%～100%、每 10% 一档，另保留 25% 和 75%。旧配置保持原效果，PNG 透明区域继续保留。两项功能均已通过实机验证。
- 修复 Parsek NEFX 读取 TIFF 目录位于 RAW 数据之后的 Z7 II 原片时报错的问题。[Parsek NEFX](tools/parsek_nefx/README.md)
- Added Open Gate for in-camera 2070×1380, 25p, 3:2 recording in FX movie mode. Select **OG 25** from the stock Frame size/frame rate menu. Selection through the i menu or command dial has known issues. [Open Gate video](docs/movie-open-gate.md#english)
- Fixed delayed slow-shutter activation at the start of movie recording. Live view previews slow shutter, and the main command dial can change shutter speed during recording. Improved timing handoffs at start, stop, and shutdown. [Movie slow shutter](docs/movie-slow-shutter.md#english)
- Added **Enable at startup** to Composition reference, defaulting to OFF. When enabled, the selected reference appears automatically in photo rear-screen live view on each startup, without assigning a shortcut. It can still be hidden manually. The switch is saved separately in `EXTENSIONS/REFBOOT.CFG`. [Composition reference](docs/composition-reference.md#english)
- Expanded reference opacity from five to twelve levels: 10% to 100% in 10% steps, plus 25% and 75%. Existing settings retain their original effect, and PNG transparency is preserved. Both features passed on-camera testing.
- Bird AF uses a single-stage bird-head detector and follows the detected head in live view. It resumes the search when the target is lost. Supports photo AF-S/AF-C and AF-ON. [Bird AF](docs/bird-af.md#english)
- Fixed a Parsek NEFX error when reading Z7 II files whose TIFF directories follow the RAW image data. [Parsek NEFX](tools/parsek_nefx/README.md)

## v0.28.1

- 鸟类 AF 增加了更多鸟类的识别，增加支持照片 AF-S，可在待机取景时显示识别框，并通过 AF-ON 单次对焦。适用于「自动区域 AF（鸟）」「宽区域 AF（鸟）」及启用鸟类识别的 C1／C2。[鸟类 AF](docs/bird-af.md)
- 修复开机时九宫格恢复慢的问题。模块读取设置后立即应用保存的网格样式，并在显示空闲时补刷已画出的网格。
- 修复照片竖拍时即时取景预览指示遮挡快门速度的问题。
- 修复自定义 DISP 隐藏剩余可拍摄张数后仍显示空括号的问题。极简页和构图页的隐藏效果，以及切回标准页后的恢复。
- 预拍摄与「旋转至倒置方向」的开关状态在确认后立即更新。像素变化拍摄单组结束后自动显示关闭，浏览器相册在菜单停留期间自动刷新服务状态。
- Bird AF now recognizes more bird species and supports AF-S in photo mode. Detection boxes appear in live view, and pressing AF-ON focuses once. This applies to **Auto-area AF (birds)**, **Wide-area AF (birds)**, and C1/C2 presets set to Birds. [Bird AF](docs/bird-af.md#english)
- Fixed delayed restoration of the 3×3 framing grid at startup. The module applies the saved style as soon as settings are read and refreshes the grid already on screen when the display is idle.
- Fixed the live view preview indicator overlapping the shutter speed in portrait photo mode.
- Fixed empty brackets after Custom DISP hides the remaining shot count. On-camera testing confirmed that the count and its brackets disappear on the **Minimal** and **Composition** pages and reappear when switching back to **Standard**.
- Pre-capture and Rotate inverted show the new switch state as soon as a choice is confirmed. Pixel shift shows Off when a single set ends, and Browser gallery refreshes its service status while the menu is open.

## v0.28.0

- `1.70-r4` 宿主支持从 SD 或 CFexpress Type B 加载模块，双卡均已就绪且有模块时优先 SD。宿主支持最大 4 MiB 模块文件和 12 MiB 镜像与 BSS。
- `Z72APP.CFG` 和配套文件跟随实际加载模块的卡，继续兼容已有正式配置。「自定义固件版本」显示宿主版本和 `BIN: SD` 或 `BIN: CFB`。加载及设置卡切换已通过实机验证。
- 照片 AF-C 新增「宽区域 AF（鸟）」和「自动区域 AF（鸟）」，支持取景时显示识别框、AF-ON 对焦及 f2 AF 区域快捷键。自定义宽区域 C1／C2 可选择鸟类识别并独立调整对焦区域大小。鸟类专属设置保存在 `EXTENSIONS/BIRD.CFG`。[鸟类 AF](docs/bird-af.md)
- Host `1.70-r4` loads modules from SD or CFexpress Type B, with SD taking priority when both cards are ready and have a module. The host supports module files up to 4 MiB and image plus BSS up to 12 MiB.
- `Z72APP.CFG` and companion files follow the loaded module’s card, using the existing configuration format. **Custom firmware version** shows the host revision and `BIN: SD` or `BIN: CFB`. Module loading and settings card selection passed on-camera testing.
- Photo AF-C adds **Wide-area AF (birds)** and **Auto-area AF (birds)**, with live-view detection boxes, AF-ON focusing, and f2 AF-area shortcuts. The resizable C1/C2 presets also support bird detection. Bird-specific settings are stored in `EXTENSIONS/BIRD.CFG`. [Bird AF](docs/bird-af.md#english)

## v0.27.0

- 视频拍摄菜单新增「扩展快门速度范围(M 模式)」。支持 FX 1080p 24p／25p 和 FX 4K 24p／25p／30p，最长 1 秒。
- Added **Extended shutter speeds (mode M)** to the Movie shooting menu. Supported FX modes are 1080p at 24p or 25p and 4K at 24p, 25p, or 30p, with exposures up to one second.

## v0.26.1

- 照片后屏的自定义 DISP 网格在眼感切换完成、渲染器空闲后刷新，减少网格更新对取景和后屏／取景器切换的影响。
- 修复像素变化拍摄的负数位移指令编码，改善 32 张自动标定的 RAW 配准和逐帧补测。
- 修复机身「视频文件类型」设为 MP4 时，单录 RAW 视频未保存音频、导出 CinemaDNG 时缺少 WAV 的问题。
- Custom DISP refreshes the photo rear-LCD grid once the eye-sensor display switch is complete and the renderer is idle, reducing interference with live view and LCD/EVF switching.
- Corrected signed pixel-shift commands and improved RAW registration and per-frame fallback for 32-shot calibration.
- Fixed missing WAV exports from ZRV-only recordings when the camera's Movie file type is set to MP4.

## v0.26.0

- 新增陷阱对焦，使用原厂合焦结果自动释放快门。支持半按快门、AF-ON、任一按钮或持续检测，以及每次拍摄 1／2／3／4／5／10／20 张。
- 陷阱对焦的开关、启动方式和张数随 SD 模块设置保存，初始为 OFF。
- 照片后屏的自定义 DISP 支持各预设独立选择取景网格，右栏显示当前样式。修复开启水平仪后快门类型、白平衡和防抖图标缺失的问题。
- Added trap focus, which releases the shutter when the camera confirms focus. Choose shutter half-press, AF-ON, either button, or continuous detection, with 1, 2, 3, 4, 5, 10, or 20 shots per trigger.
- The trap focus switch, start mode, and shot count are saved with the SD module settings. Trap focus defaults to off.
- Photo rear-LCD Custom DISP presets can select independent framing-grid styles. The grid row shows the current selection. Restored shutter type, white balance, and vibration reduction icons when the virtual horizon is enabled.

## v0.1.0-preview.54

- 机内合成新增全尺寸 JPEG 和 16 位线性 DNG。16 张实机测试耗时约为 JPEG 4 分钟、DNG 8 分钟。
- 合成进度页新增「请不要退出此界面」提示。
- 恢复自定义水平仪页上焦距左侧的防抖图标。
- 预拍摄新增 RAW＋JPEG 类型，首次默认 JPEG。类型、时长及启动方式保存到 SD 模块设置。半按或 AF-ON 启动后，全按沿用同一次原厂 H+。
- 打开预拍摄时自动切换到静音拍摄和 H+，关闭后在连拍及写卡结束时恢复原设置。
- Added full-resolution JPEG and 16-bit linear DNG output to in-camera merge. A 16-shot camera test took about 4 minutes for JPEG and 8 minutes for DNG.
- Added a reminder to stay on the merge progress screen.
- Restored the vibration reduction icon beside the focal length on Custom DISP horizon pages.
- Added RAW+JPEG as a pre-capture type, with JPEG as the initial default. Type, duration and start control are saved in the SD module settings. Fully pressing the shutter continues the H+ burst started by half-press or AF-ON.
- Enabling pre-capture switches to silent photography and H+. Turning it off restores the previous settings after the burst and writes finish.

## v0.1.0-preview.53

- 加入 4／8／16／32 张机内自动位移标定，按档位保存并自动应用，逐轮导出实测偏差和 D7 指令。
- Added in-camera calibration for all four shot counts, with individual profiles applied automatically and per-round CSV logs for measured errors and D7 commands.
