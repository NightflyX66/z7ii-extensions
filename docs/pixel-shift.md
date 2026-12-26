# 像素变化拍摄 / Pixel shift shooting

[中文](#中文) · [English](#english)

## 合成路线 / Merge options

```mermaid
flowchart TD
    nef["一组 4／8／16／32 张 NEF<br/>A series of 4, 8, 16 or 32 NEFs"]
    nef --> camera["机内合成 / In-camera merge<br/>TIF · NEFX · JPEG · DNG · DNG Fast · DNG Adaptive"]
    nef --> parsek["Parsek NEFX · Windows<br/>NEFX"]
    nef --> nx["尼康工坊 / NX Studio<br/>NEFX"]
```

## 中文

在 Nikon Z 7II C 1.70 上，像素变化拍摄通过机身防抖机构逐张移动传感器。相机把一组 4、8、16 或 32 张 14 位未压缩 NEF 保存到 `DCIM`。[合成路线](#合成路线--merge-options)

### 相机设置

1. 使用三脚架和静止主体。若机身允许通过菜单控制防抖，模块会在拍摄组内临时打开已关闭的防抖，并在拍摄结束后恢复。
2. 将照片影像区域设为 FX，NEF（RAW）尺寸设为 L。每组拍摄期间，模块会启用静音拍摄，并将 NEF 设为 14 位未压缩，拍摄结束后恢复原来的设置。
3. 在照片拍摄菜单底部的「静音拍摄」之后打开「像素变化拍摄」，选择模式与张数，然后返回取景。全按一次快门后松开，等待相机完成整组拍摄、传感器回中和存卡。

单卡记录时，每帧保存一张 NEF。自 v0.37.0 起，双卡可分存 NEF 和 JPEG。将图像品质设为 **RAW＋JPEG**，在「副插槽功能」选择 **RAW 主卡、JPEG 副卡**。以 CFexpress Type B 为主插槽时，NEF 存入 CFexpress，JPEG 存入 SD。两张卡都写完后才拍下一帧。

| 设置             | 选项                                      | 默认 |
| ---------------- | ----------------------------------------- | ---- |
| 像素变化拍摄模式 | 开启（连续）、开启（单组）、关闭          | 关闭 |
| 拍摄张数         | 4 张、8 张、16 张、32 张                  | 4 张 |
| 开始拍摄延迟     | 关闭、1 秒、2 秒、3 秒、5 秒、10 秒       | 10 秒 |
| 拍摄间隔         | 0 秒、1 秒、2 秒、3 秒、5 秒、10 秒、关闭 | 0 秒 |

拍摄组未能完成时，取景画面会显示原因，持续十秒。其中的数字为出错的那一张。

| 提示 | 处理方法 |
| --- | --- |
| 未开始拍摄：照相机未准备完成 | 检查上述设置，等待写卡结束后重试 |
| 第 7/16 张：照相机未准备完成 | 照相机未能准备好下一张，请重拍整组 |
| 第 7/16 张：传感器未就位 | 多次尝试后传感器仍未到位，请重拍整组 |
| 第 7/16 张：未能保存 | 照片未拍摄或未写入，请检查存储卡剩余空间 |
| 照片已保存，但未能编组 | 照片都在卡上，但无法列为照片组，可在电脑上合成 |
| 拍摄设置恢复失败 | 检查静音拍摄、释放模式、NEF 记录和减震设置 |

「开启（连续）」下，每次全按快门启动一组。「开启（单组）」仅启动一组，结束后自动关闭。拍摄间隔设为「0 秒」或「关闭」时，等上一张写卡完成并且传感器移到下一位置后立即拍摄。连续模式开关、张数、延迟和间隔保存在加载模块的卡上的 `EXTENSIONS/PIXELDEV.CFG` 中，开机时恢复。单组模式每次开机后可重新启用。

启用后，取景会显示当前张数。 [照片拍摄状态图标](photo-capture-status.md)

### 机内合成

在 **照片拍摄菜单 → 像素变化拍摄 → 机内合成** 选择照片组。相机先扫描 SD 卡，再扫描 CFexpress Type B 卡槽，每页显示最多六组。同一组的全部 NEF 须存放在同一张卡上。按 OK 或点选缩略图，然后选择 **TIF、NEFX、JPEG、DNG、DNG advanced: fast 或 DNG advanced: adaptive**。选中某个格式后按机身的 `?` 键，可查看该格式的说明。

| 输出格式 | 原片要求 | 结果 |
| --- | --- | --- |
| TIF | 14 位未压缩 NEF，也可读取早期的 14 位无损压缩照片组 | 16 位 RGB TIFF，写入可用的 EXIF，并在有适用镜头参数时校正横向色差 |
| NEFX | 14 位未压缩 NEF | 可在尼康工坊继续显影和导出的合成文件 |
| JPEG | 14 位未压缩或早期 14 位无损压缩 NEF | 全尺寸 8 位 sRGB JPEG，保留可用的 EXIF 和方向 |
| DNG | 14 位未压缩或早期 14 位无损压缩 NEF | 未压缩的 16 位线性 RGB DNG，保留拍摄白平衡供后期调整 |
| DNG advanced: fast | 14 位未压缩或无损压缩 NEF | 亚像素整体对齐，输出线性 DNG |
| DNG advanced: adaptive | 14 位未压缩或无损压缩 NEF | 使用局部位移和运动判断合成，输出线性 DNG |

TIF、NEFX、JPEG 和普通 DNG 会检查每张原片的位置，再按预定位移合成。4 张和 8 张输出 8256 × 5504，16 张和 32 张输出 16512 × 11008。完成后，文件保存在原片所在卡根目录的 `Synthesis` 文件夹。进度条下方显示百分比和「取消」按钮。需要取消时，按 OK 或点按该按钮，也可以按 MENU 或点右上角的返回键。打开其他菜单页、回放或拍摄同样会停止合成。未完成的文件会被删除。输出 TIF、NEFX、JPEG 或 DNG 时，若显示「已保存，部分照片位置有误」，表示文件已保存，但部分照片与预定位置不符，画面可能出现重影。下方数字为位置正确的张数和总张数。

如需记录本次合成耗时，请在待机或开始下一次合成前，选择「设定菜单 → [导出日志](firmware-version.md#导出日志--export-log)」。完成、取消或失败后均不会自动写入日志。双卡使用时，日志保存在加载模块的卡上，成品保存在原片所在卡上。

自 v0.44.0 起，使用 `1.70-r5` 宿主并按[安装说明](quick-start.md#复制模块)复制完整卡载包，六种格式均可使用双 E6。普通格式由两核分摊配准探测、RAW 解码与累加，副 E6 负责色差校正和成片处理。高级 DNG 的两核分别配准部分原片，并交替计算完整条带。主 E6 统一读写卡。副 E6 不可用时，合成可以走兼容路径。 [单 E6 与双 E6 实机数据](#单-e6-与双-e6-实机合成对照--single-and-dual-e6-camera-timings)

2026-12-01 的 16 张实机测试中，输出 JPEG 约 **4 分钟**，输出 DNG 约 **8 分钟**。

在「照片拍摄菜单 → 像素变化拍摄 → 位移标定」中可分别设置「X 半格位移」和「Y 半格位移」，默认值分别为 11 和 9，设置保存在加载模块的卡上的 `EXTENSIONS/PIXELDEV.CFG` 中。16 张和 32 张模式会使用半格位移。[标定指南](IBIS-calibration.md)

从 `v0.1.0-preview.53` 起，**位移标定**可为 4、8、16、32 张分别自动标定。每次拍摄优先读取当前档位的有效标定表。[机内自动标定和 CSV 核对](IBIS-calibration.md#机内自动标定)

### 用 Parsek NEFX 在电脑上合成

Windows 上可用 Parsek NEFX 的图形界面，或通过命令行把 4、8、16 或 32 张 FX 大尺寸 14 位 NEF 合成为 NEFX。支持未压缩和无损压缩原片，可选择参考原片并启用横向色差矫正。[下载 Windows x64 图形界面](../releases/parsek-nefx-gui.exe) · [SHA-256 校验](../releases/SHA256SUMS) · [使用说明、构建方法和截图](../tools/parsek_nefx/README.md)

### 在尼康工坊中合并

1. 在尼康工坊打开一组完整的 NEF，点击工具栏的 **像素变化合并**。选择「生成 1 个图像」时，4 张和 8 张合成输出 8256 × 5504，16 张和 32 张合成输出 16512 × 11008。
2. 在 **保存** 中选择目标位置并开始合并。合成后的 NEFX 可用于后续调整和导出。[尼康工坊像素变化合并说明](https://www.nikonimglib.com/nxstdo/onlinehelp/cn/merge_pixel_shift_pictures_53.html)

## English

Pixel shift shooting on the Nikon Z 7II C 1.70 moves the sensor between exposures using in-body vibration reduction. The camera saves a series of 4, 8, 16 or 32 uncompressed 14-bit NEFs in `DCIM`. [Merge options](#合成路线--merge-options)

### Camera setup

1. Use a tripod and a static subject. On bodies with menu-controlled vibration reduction, the module temporarily enables it for the series if it was off and restores it afterward.
2. Select FX image area and L NEF (RAW) size. The module enables silent photography and records uncompressed 14-bit NEFs during each series. It restores your settings after capture.
3. At the bottom of the Photo Shooting Menu, scroll past **Silent photography** to **Pixel shift shooting**, then choose the mode and shot count. Return to live view, press the shutter-release button fully once, and release it. Wait for the camera to finish the series, recenter the sensor and write the files.

Single-card recording saves one NEF per exposure. Starting with v0.37.0, you can split NEF and JPEG across two cards. Set image quality to **RAW+JPEG** and select **RAW primary – JPEG secondary** for **Secondary slot function**. With CFexpress Type B set as the primary slot, NEFs go to CFexpress and JPEGs go to SD. The next exposure starts after both cards finish writing.

| Setting          | Choices                               | Default |
| ---------------- | ------------------------------------- | ------- |
| Pixel shift mode | On (continuous), On (single set), Off | Off     |
| Number of shots  | 4, 8, 16, 32                          | 4       |
| Start delay      | Off, 1 s, 2 s, 3 s, 5 s, 10 s         | 10 s    |
| Shot interval    | 0 s, 1 s, 2 s, 3 s, 5 s, 10 s, Off    | 0 s     |

If a series stops before it is complete, live view shows the reason for ten seconds. The number is the shot that failed.

| Message | What to do |
| --- | --- |
| Not started: camera busy | Check the settings above, wait for the card to finish writing and try again |
| Shot 7/16: camera busy | The camera was not ready for the next shot. Shoot the series again |
| Shot 7/16: sensor error | The sensor did not reach its position after several attempts. Shoot the series again |
| Shot 7/16: not saved | The picture was not taken or not written. Check the space on the card |
| Saved, photos not grouped | All the pictures are on the card, but the camera cannot list them as a series. Merge them on a computer |
| Restore settings failed | Check silent photography, release mode, NEF recording and vibration reduction |

In continuous mode, each full press starts one series. Single-set mode turns itself off when the series ends. With the interval set to **0 s** or **Off**, the next shot starts as soon as the previous file write completes and the sensor settles at its next position. The continuous-mode switch, shot count, delay and interval are restored from `EXTENSIONS/PIXELDEV.CFG` on the card that loads the module. Single-set mode can be armed again after power-up.

### In-camera merge

Go to **Photo Shooting Menu → Pixel shift shooting → In-camera merge** and select a series. The camera scans the SD slot first, then the CFexpress Type B slot, and shows up to six series per page. All NEFs in a series must be on the same card. Press OK or tap a thumbnail, then select **TIF, NEFX, JPEG, DNG, DNG advanced: fast, or DNG advanced: adaptive**. With a format highlighted, press the camera's `?` button to read about it.

| Output | Source NEFs | Result |
| --- | --- | --- |
| TIF | 14-bit uncompressed or a 14-bit lossless compressed series from an earlier version | 16-bit RGB TIFF with available EXIF and lateral chromatic aberration correction when applicable lens data is available |
| NEFX | 14-bit uncompressed | A merged file that NX Studio can develop and export |
| JPEG | 14-bit uncompressed or a 14-bit lossless compressed series from an earlier version | Full-resolution 8-bit sRGB JPEG with available EXIF and orientation |
| DNG | 14-bit uncompressed or a 14-bit lossless compressed series from an earlier version | Uncompressed 16-bit linear RGB DNG with the as-shot white balance available for editing |
| DNG advanced: fast | 14-bit uncompressed or lossless compressed NEF | Linear DNG with global subpixel alignment |
| DNG advanced: adaptive | 14-bit uncompressed or lossless compressed NEF | Linear DNG with local alignment and motion-aware merging |

TIF, NEFX, JPEG and standard DNG check where each original was taken and merge it at its planned position. With 4 or 8 shots it produces an 8256 × 5504 image, and with 16 or 32 shots it produces a 16512 × 11008 image. The result is saved in `Synthesis` at the root of the card holding the originals. The percentage and a **Cancel** button appear below the progress bar. Press OK or tap the button to cancel. MENU and the back button in the top-right corner also cancel, and so does opening another menu page, playback or shooting. The unfinished file is deleted. With TIF, NEFX, JPEG and DNG, **Saved, some frames misplaced** means that the file was saved, but some shots do not match their planned position and the picture may show double edges. The numbers below give the shots in place and the shots in the series. A series whose shots differ in ISO, shutter speed, aperture, focal length or lens is not merged.

To record merge times, choose **Setup Menu → [Export log](firmware-version.md#导出日志--export-log)** before standby or the next merge. A completed, cancelled or failed merge does not create a log automatically. With two cards, the log goes to the module card and the merged picture goes to the card containing the originals.

On-camera merge of a four-shot series took **74.411 seconds** for TIF and **75.011 seconds** for NEFX.

In the December 1, 2026 camera test, merging 16 shots took about **4 minutes** for JPEG and **8 minutes** for DNG.

In **Photo Shooting Menu → Pixel shift shooting → Shift calibration**, set **X half-step** and **Y half-step** separately. The defaults are 11 and 9. The module card's `EXTENSIONS/PIXELDEV.CFG` stores both values, which are used for 16- and 32-shot series. [Calibration guide](IBIS-calibration.md#why-calibrate)

From `v0.1.0-preview.53`, **Shift calibration** can automatically calibrate each of the four shot counts. Each series uses the active profile for its shot count when available. [In-camera calibration and CSV review](IBIS-calibration.md#in-camera-automatic-calibration)

### Merge on a computer with Parsek NEFX

The Windows GUI and command-line tool accept 4, 8, 16 or 32 full-size, 14-bit FX NEFs in either uncompressed or lossless compressed format. You can choose a reference frame and enable lateral chromatic aberration correction. [Download the Windows x64 GUI](../releases/parsek-nefx-gui.exe) · [SHA-256](../releases/SHA256SUMS) · [Usage, build instructions, and screenshot](../tools/parsek_nefx/README.md)

### Merge in NX Studio

1. Open a complete NEF series in NX Studio and select **Pixel shift merge** in the toolbar. With **Generate one image** selected, 4- and 8-shot series produce 8256 × 5504 images, while 16- and 32-shot series produce 16512 × 11008 images.
2. Choose a destination and start the merge. The resulting NEFX is ready for editing and export. [NX Studio Pixel Shift Merge help](https://www.nikonimglib.com/nxstdo/onlinehelp/en/merge_pixel_shift_pictures_53.html)

## 单 E6 与双 E6 实机合成对照 / Single and dual E6 camera timings

测试在 Z 7 II 上使用同组 4 张原片（DSC_8943–8946），按格式比较合成开始到保存完成的实机耗时。两种双 E6 构建都使用副 E6。v0.44.0 的 TIF 和 NEFX 数据来自保留 LCD 布局的组合构建，其余来自双 E6 完整流水线组合构建。每个表格单元对应一次实测。

The camera timings use the same four Z 7 II originals (DSC_8943–8946). Each time runs from the start of merging to a successful save. Both dual-E6 builds use the second processor. The v0.44.0 TIF and NEFX runs used the combined build that retains the LCD layout. The other v0.44.0 runs used the full-pipeline build. Each entry is a single camera run.

| 格式 / Format | 旧双 E6 / Earlier dual E6 | v0.44.0 双 E6 / Dual E6 | 耗时缩短 / Time saved |
| --- | ---: | ---: | ---: |
| TIF | 86.888 s | 75.013 s | 11.875 s (13.7%) |
| NEFX | 78.014 s | 64.400 s | 13.614 s (17.5%) |
| JPEG | 84.465 s | 69.300 s | 15.165 s (18.0%) |
| 普通 DNG / Standard DNG | 74.871 s | 63.156 s | 11.715 s (15.6%) |
| DNG advanced: fast | 190.052 s | 164.767 s | 25.285 s (13.3%) |
| DNG advanced: adaptive | 452.318 s | 331.121 s | 121.197 s (26.8%) |

同组原片的 v0.17 **单 E6 NEFX** 用时 **77.206 秒**，v0.44.0 **双 E6 NEFX** 用时 **64.400 秒**，少 **12.806 秒（16.6%）**。这是两版实现的端到端时间对照。JPEG 两次都成功保存，实机日志报告的文件大小分别为 1,795,306 和 2,505,668 字节。

The **single-E6 NEFX** run on v0.17 took **77.206 s** with the same originals. The **dual-E6 NEFX** run on v0.44.0 took **64.400 s**, saving **12.806 s (16.6%)** across the two implementations. Both JPEG runs saved successfully. The camera logs record file sizes of 1,795,306 and 2,505,668 bytes.

## 组前延时实机对照 / Start-delay camera test

同一台 Z 7II 按 **2 秒 → 10 秒 → 2 秒**拍了三组。24 张原片都是 1/8 秒、28 mm、f/2.8、ISO 64、FX/L 14 位 NEF。每组把相同的四个位置拍两轮，位移通过原始 Bayer 绿色平面的多区域配准计算。

Three eight-shot series were recorded on the same Z 7II using **2 s → 10 s → 2 s** start delays. All 24 originals were FX/L 14-bit NEFs at 1/8 s, 28 mm, f/2.8 and ISO 64. Each series captured the same four sensor positions twice. Displacements came from registration across multiple regions of the RAW green planes.

| 延时 / Delay | 第 1、5 张相差 / Frames 1 and 5 | 前四张最大误差 / First four | 后四张最大误差 / Last four |
| --- | ---: | ---: | ---: |
| 2 秒，第一次 / 2 s, first run | 0.11–0.14 px | 0.17–0.21 px | 约 / about 0.08 px |
| **10 秒 / 10 s** | **约 / about 0.03 px** | **0.07–0.11 px** | 0.06–0.08 px |
| 2 秒，第三次 / 2 s, third run | 约 / about 0.07 px | 0.12–0.13 px | 0.07–0.09 px |

第 1、5 张使用同一个中心目标。最大误差是每个半组以自身首张为参考，三个角点测得的二维位移与理想位置之间的最大距离。10 秒组的两个中心最接近。拍摄顺序中也观察到小幅画面漂移，现有数据无法确定改善来自机身振动衰减还是其他位置变化。

Frames 1 and 5 shared the same center target. Maximum error is the largest distance between the measured and ideal corner shifts, using the first frame of each four-shot set as its reference. The 10-second series had the closest pair of center frames. The images also drifted slightly over the course of the test, leaving the physical cause of the difference unresolved.

![三组测试首张原片的机内预览 / In-camera previews of the first frame from each test series](images/pixel-shift/start-delay-2-10-2.jpg)

从左至右依次为 2 秒（`DSC_9264`）、10 秒（`DSC_9272`）和 2 秒（`DSC_9280`）。From left to right, the frames show 2 s (`DSC_9264`), 10 s (`DSC_9272`), and 2 s (`DSC_9280`).

### 较早的 2 秒和 10 秒样本 / Earlier 2- and 10-second samples

较早的两组 2 秒样本为四合一原片，延时来自拍摄记录。另两组 10 秒样本分别取自早期八张测试的第 5–8 张，每组以所列第一张为参考。向右、向下为正，单位是原图像素。各组的焦距、快门或场景有差异，表中数值可作实拍参考。

The photographer recorded a 2-second delay for the two earlier four-shot sets. The additional 10-second samples use frames 5–8 from each of two earlier eight-shot tests. Shifts are relative to the first listed frame, in original image pixels, with right and down positive. Focal length, shutter speed, or scene varies across these samples.

| 延时 / Delay | 原片 / NEFs | 焦距与快门 / Focal length and shutter | 第 2 张 / Frame 2 | 第 3 张 / Frame 3 | 第 4 张 / Frame 4 | 最大误差 / Max. error |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| 2 s | `DSC_9220–9223` | 68 mm · 1/25 s | (−1.15, −0.06) | (−1.18, +0.90) | (−0.13, +0.91) | 约 / about 0.21 px |
| 2 s | `DSC_9224–9227` | 75 mm · 1/20 s | (−1.05, −0.03) | (−1.01, +0.93) | (+0.03, +0.93) | 约 / about 0.08 px |
| 10 s | `DSC_9250–9253` | 28 mm · 1/25 s | (−1.03, +0.01) | (−0.99, +0.98) | (+0.08, +0.99) | 0.08–0.09 px |
| 10 s | `DSC_9259–9262` | 28 mm · 1/4 s | (−1.08, 0.00) | (−1.08, +1.06) | (+0.01, +1.08) | 0.10–0.12 px |

![较早两组 2 秒测试的首张原片 / First frames from the two earlier 2-second tests](images/pixel-shift/start-delay-earlier-2s.jpg)

左为 `DSC_9220`，右为 `DSC_9224`。`DSC_9220` is on the left and `DSC_9224` is on the right.

![较早两组 10 秒样本的参考帧 / Reference frames from the two earlier 10-second samples](images/pixel-shift/start-delay-earlier-10s.jpg)

左为 `DSC_9250`，右为 `DSC_9259`。`DSC_9250` is on the left and `DSC_9259` is on the right.

后续的四组交替延时、X=11／10、时序实拍和两轮拍摄顺序对照，见[16 张实拍数据](pixel-shift-measurements.md)。[Sixteen-shot measurements](pixel-shift-measurements.md) cover the subsequent delay, X calibration, timing and capture-order comparisons.

## 机内合成界面 / In-camera merge screens

![像素变化拍摄菜单中的机内合成入口 / In-camera merge under Pixel shift shooting](images/pixel-shift/camera-pixel-shift-menu.jpg)

![机内合成照片组六宫格 / Six-thumbnail series picker](images/pixel-shift/camera-merge-groups.jpg)

![选择 TIF 或 NEFX 输出 / TIF and NEFX output choices](images/pixel-shift/camera-merge-format.jpg)

![合成结果已保存到存储卡 / Merge saved to the memory card](images/pixel-shift/camera-merge-saved.jpg)

![v0.44.0 机内输出格式列表，包含快速和自适应高级 DNG / v0.44.0 in-camera output list with fast and adaptive advanced DNG](images/pixel-shift/v0440-output-formats.png)

## 尼康工坊示例 / NX Studio examples

### 4 张 / 4 shots

尼康工坊识别 DSC_8006 至 DSC_8009 为一组，合并结果为 8256 × 5504。NX Studio groups DSC_8006 through DSC_8009 and merges them into an 8256 × 5504 image.

![4 张源片与合成文件的 PIXEL 标记 / Four source NEFs and their merged NEFX with the PIXEL badge](images/pixel-shift/nx-4-series.png)

![4 张合成照片 / Four-shot merge](images/pixel-shift/nx-4-merged.png)

### 8 张 / 8 shots

DSC_8019 至 DSC_8026 合成为 8256 × 5504 的 NEFX。DSC_8019 through DSC_8026 merge into an 8256 × 5504 NEFX.

![8 张源片和选中的合成 NEFX / Eight source NEFs and the selected merge](images/pixel-shift/nx-8-series.png)

![8 张合成照片 / Eight-shot merge](images/pixel-shift/nx-8-merged.png)

## 版本更新 / Version history

### v0.45.0

- 双 EXPEED 6 可调用各自的第二个核心参与合成。减少重复读取原片，修复 JPEG、NEFX 输出和自适应 DNG 配准数据的缓存同步问题。 [PR #57](https://github.com/JKWTCN/z7ii-extensions/pull/57)
- Both EXPEED 6 processors can use their second core for merging. Reduced repeated reads of the originals and fixed cache synchronization for JPEG and NEFX output and adaptive DNG alignment data.
- 六种格式均有独立帮助页。缩略图下方显示文件名和张数，例如 `DSC_8943 (4)`。进度页显示百分比和「取消」按钮。 [PR #66](https://github.com/JKWTCN/z7ii-extensions/pull/66)
- Each of the six formats has its own help page. Thumbnails show the filename and shot count, including the underscore in names such as `DSC_8943 (4)`. The progress screen shows a percentage and a **Cancel** button.

Z 7 II 实机已验证文件名显示。一次 4 张 JPEG 合成用时 **30.706 秒**，成功保存 5,504 行图像，回退条带数为 0。该数据仅代表本次测试。

The filename display was verified on a Z 7 II. One four-shot JPEG merge took **30.706 seconds** and saved all 5,504 rows with no fallback bands. This timing applies to that run only.

### v0.44.0

- 机内合成新增 DNG advanced: fast 和 DNG advanced: adaptive，六种输出格式均可使用双 E6。 [实机合成对照](#单-e6-与双-e6-实机合成对照--single-and-dual-e6-camera-timings)
- In-camera merge adds DNG advanced: fast and DNG advanced: adaptive. All six formats can use both EXPEED 6 processors. [Camera timings](#单-e6-与双-e6-实机合成对照--single-and-dual-e6-camera-timings)

### v0.37.0

- 修复普通像素变化拍摄在设为 RAW 主卡、JPEG 副卡时无法开始的问题。已通过 Z 7 II 实机验证。
- Fixed an issue that prevented regular pixel shift shooting from starting when NEFs were assigned to the primary card and JPEGs to the secondary card. Verified on a Z 7 II.

### v0.28.1

- 单组拍摄结束自动关闭时，已打开的像素变化拍摄菜单会同步显示 OFF。已通过实机验证。
- If the Pixel shift shooting menu is open when a single set finishes, it updates to OFF automatically. Verified on camera.

### v0.1.0-preview.54

- 新增全尺寸 JPEG 和未压缩 16 位线性 DNG。合成期间在进度百分比下方显示「请不要退出此界面」。
- Added full-resolution JPEG and uncompressed 16-bit linear DNG. The progress screen asks you to stay on the screen until the merge finishes.

### v0.1.0-preview.53

- 加入 4／8／16／32 张机内自动位移标定，按档位保存并自动应用，逐轮导出实测偏差和 D7 指令。
- Added in-camera calibration for all four shot counts, with individual profiles applied automatically and per-round CSV logs for measured errors and D7 commands.

### v0.1.0-preview.48

- 像素变化拍摄的默认组前延时从 2 秒改为 10 秒。已保存在 `Z72APP.CFG` 中的延时继续使用原值。
- The default pixel shift start delay is now 10 seconds. The module continues to use any delay already saved in `Z72APP.CFG`.
- 16 张模式按 X 分列拍摄，同一列相邻 Y 位置的拍摄间隔更短。NEF 和机内合成使用标准网格帧号。[实拍对照](pixel-shift-measurements.md)
- Sixteen-shot series now capture by X column, bringing neighboring Y positions closer together in time. NEFs and in-camera merging use the standard grid frame numbers. [Camera measurements](pixel-shift-measurements.md)

### v0.1.0-preview.46

- 每组像素变化拍摄开拍前自动切换到单张释放，组末恢复原释放模式。使用旧版时，请在拍摄前手动选择单张释放。
- The module switches to single-frame release before each series and restores the previous release mode afterward. On earlier versions, select single-frame release before shooting.
- 开拍前退出自拍释放，并保留原连拍子模式，拍摄结束后恢复原设置。
- Clears self-timer mode before a series and preserves the selected continuous-release subtype for restoration afterward.

### v0.1.0-preview.42

- 开启 FTP 自动发送后，像素变化拍摄的照片可在写卡完成时加入发送队列。
- With FTP auto send enabled, pixel shift photos can enter the upload queue after saving.

### v0.1.0-preview.41

- 机内合成期间刷新菜单待机计时。显示「已保存到存储卡」和返回照片组时都会重新计时。返回后按相机设定的菜单待机时长计时。
- The module keeps the menu awake during a merge. The menu standby timer restarts when the camera shows **Saved to memory card** and again when you return to the series picker. The picker follows the configured menu standby delay.

### v0.1.0-preview.40

- 加入机内 TIF／NEFX 合成、X／Y 半格位移校准和 Parsek NEFX 桌面工具。每组拍摄自动开启静音拍摄并固定输出 14 位未压缩 NEF。
- Added in-camera TIF and NEFX merging, X and Y half-step calibration, and the Parsek NEFX desktop tool. Each series automatically uses silent photography and records uncompressed 14-bit NEFs.
- 机内可从 SD 或 CFexpress Type B 选组并对齐原片，输出到原卡的 Synthesis 目录。4／8 张输出 8256 × 5504，16／32 张输出 16512 × 11008。TIF 为 16 位 RGB，支持读取早期的 14 位无损压缩照片组。
- The camera can select a series from SD or CFexpress Type B, align the frames, and save the merge to Synthesis on the source card. Four- and eight-shot series produce 8256 × 5504. Sixteen- and 32-shot series produce 16512 × 11008. TIF output is 16-bit RGB and supports earlier lossless-compressed 14-bit series.

### v0.1.0-preview.32

- 发布 Windows 图形版 NEFX 修复工具，可批量修复尼康工坊从早期无损压缩原片合成时沿用的压缩标记。
- Released a Windows GUI for batch repair of compression tags inherited by NX Studio merges from earlier lossless-compressed originals.
- 可多选或拖入已合成的 NEFX 和文件夹，输出带 _NX_compatible 后缀的副本。
- Select or drag in merged NEFX files and folders to create repaired copies with an _NX_compatible suffix.

### v0.1.0-preview.23

- 首次发布像素变化拍摄，支持 4、8、16 或 32 张一组，在 NEF 中记录分组信息供尼康工坊合并。
- Added pixel shift shooting in 4-, 8-, 16-, and 32-shot series, with grouping information written to the NEFs for merging in NX Studio.
- 拍摄支持单组与连续组、启动延迟和拍摄间隔。原片支持 14 位未压缩和无损压缩。Windows 启动器和 Python 脚本可修复尼康工坊合成时沿用的压缩标记。
- Added single-set and continuous modes, start delays, and shot intervals. Originals support uncompressed and lossless-compressed 14-bit NEF. A Windows launcher and Python script can repair compression tags carried over by NX Studio.
