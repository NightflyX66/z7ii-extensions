# 风味灵活颜色 / Flexible Color for the Z 7II

简体中文 | [English](#english)

如需使用 `.cube`，请查看[照片 3D LUT 和 L 槽](3d-lut.md)。B 槽继续从 `CUSTOMPC/` 读取 NP3。

在照片 i 菜单的「设定优化校准」中，可直接选用模块加载卡上的兼容 NP3。B 插槽从 B‑1 开始编号，与机内 C 插槽独立，最多显示 99 份预设。模块从加载卡根目录的 `CUSTOMPC` 读取预设，目录缺失时会自动创建。支持使用 ASCII 文件名和预设名称的 0310 灵活色彩配方、无自定义曲线的 0310 创意优化校准 Red 文件，以及从 v0.39.3 起机身兼容的 0300 NP3。0300 和 Red 由相机原厂路径处理。

用方向键、触摸或波轮浏览时可直接预览。确认后，照片 i 菜单显示当前 B 编号，选择保存在模块加载卡上的 `EXTENSIONS/COLORDEV.CFG`。开机优先读取并核对上次的 NP3，在取景条件就绪时提前恢复。保存的预设找不到时会重新扫描目录。

从 v0.31.0 起，也可在照片模式下通过「f2 自定义控制」为 Fn1、Fn2 或录像按钮分配「设定优化校准」。回到取景后，按住指定按钮转动指令拨盘。B 槽排在原厂档位和机内 C 槽之后。松开按钮并回到取景后会保存选择，照片 i 菜单会显示同一份配方。

v0.39.1 起，取景顶部显示实际的 B 槽编号，例如 `B-13`。切回原厂优化校准时恢复对应图标。

从 v0.39.2 起，也可按实体 MENU，进入「照片拍摄菜单 → 设定优化校准」选择 B 槽。父菜单右侧显示已确认的槽号，再次进入会定位到该槽。此处与照片 i 菜单共用选择。[实机界面](3d-lut.md#v0392)

## 实拍对比

SD 卡根目录 `CUSTOMPC` 版已于 2026-11-27 通过 Z 7II 实机验证。以下是加入 SD 卡校准前的首轮对照。

2026-11-27 实机拍摄的 12 组照片覆盖本轮提供的全部 NP3。每行左侧为 Z 7II 直出 JPEG，右侧为 NX Studio 用同次曝光的 NEF 套用原始 NP3 后的显影结果。配对按机身曝光计数和优化校准名称核对。Kodachrome 一行使用原厂创意优化校准 Red，另外 11 行使用扩展的灵活色彩路径。

![实拍对比 1/2，DSC_9165 至 DSC_9170，左侧为机内 JPEG，右侧为 NX Studio 显影](images/z7ii-flexible-color-nx-studio.jpg)

![实拍对比 2/2，DSC_9171 至 DSC_9176，左侧为机内 JPEG，右侧为 NX Studio 显影](images/z7ii-flexible-color-nx-studio-2.jpg)

图中的平均 ΔE76 在 720×480 缩图的平坦区域计算。在这个场景里，AirGreen_Gunji 的直出偏橙最明显（27.47），USAFilmBW_Vincent 的直出暗部更深（15.18）。

ARM 模拟验证了启动直读、提前恢复和补发表的重试条件。六份配方的解析和色表生成指令数减少约 85%–87%，RGB 和色度表与优化前逐字节一致。

## 校准文件

将 `Z72NPCAL.BIN` 放到加载卡根目录，与 `Z72APP.BIN` 放在一起。原始 NP3 放在 `CUSTOMPC`，复制后完整关机再开机。相机按 NP3 的字节长度和内容指纹匹配校准，重命名文件或调整 B 槽顺序也能匹配。修改 NP3 内容后，使用新内容重新拟合对应记录。

[标准卡载包下载与校验](quick-start.md#复制模块)

[v0.36.0 校准库](#v0360)新增 G200，共 113 条记录。此前批次的实拍对照见 [v0.30.0 批量校准](#np3-batch-v0300)。

每条记录在 0310 灵活色彩配方的通用 RGB 曲线和配对色度表上叠加修正，应用于取景和机内 JPEG。校准文件缺失、校验失败或没有对应记录时，相机采用该预设的常规渲染。Kodachrome 继续使用原厂 Red。更新校准只需替换 `Z72NPCAL.BIN` 并重新开机。

`tools/np3_calibrate.py fit` 使用本地 NX Studio、NP3 研究工具和 Z 7II 模型样本，将同次曝光的 JPEG 与显影结果拟合为 JSON 和校准文件。`tools/np3_calibrate.py pack calibration.json Z72NPCAL.BIN` 可将调整后的 JSON 重新打包。JSON 中按原始文件内容记录校准，`rgb` 为三通道各九个 RGB 修正节点，`cpxs` 为六行各四个循环色度修正节点。

## 算法差异

下表比较 0310 灵活色彩配方的机内渲染与 NX Studio 对同次曝光 NEF 的显影结果。[尼康 NX Studio 灵活色彩说明](https://nikonimglib.com/nxstdo/onlinehelp/en/the_picture_controls_flexible_color_23.html)

| 环节       | 风味灵活颜色（Z 7II 扩展）                                                                                                                   | NX Studio 灵活色彩                                                                       |
| ---------- | -------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------- |
| 处理路径   | 以机身 Auto 优化校准为底色，按 NP3 生成 RGB 曲线和配对色度系数，交由原厂 ISP 处理取景和照片 JPEG。取景与成片的 RGB 曲线各用 65 点和 129 点。 | 用尼康桌面 RAW 显影管线处理 NEF，在同一显影流程内执行完整配方。                          |
| 基础调整   | 用响应表近似反差、高光、阴影、白色、黑色和饱和度。锐化与清晰度沿用机内底色的设置。                                                           | 原生执行配方的基础调整，锐化、中等锐化和清晰度分别参与显影。                             |
| 八色混色   | 按像素色相近似八个色域的色相、饱和度和亮度调整。相邻色域共用色度表，强调整的作用范围和幅度可能偏离参考。                                     | 按八个色域执行原生的色相、色度和亮度映射，输出随像素颜色改变。                           |
| 三段调色   | 把暗部、中间调、高光的色相、饱和度和亮度，以及混合与平衡，折算到早期 RGB 曲线。按亮度加权，低色度区域的强染色仍可能偏黄、偏红或偏蓝。        | 在原生调色阶段分配三个亮度区间的染色和亮度，混合控制区间重叠，平衡调整暗部和高光的占比。 |
| 自定义曲线 | 将 257 个采样点映射为单调不减的 RGB 表，保留配方黑位和高光端点，再用中性灰阶近似补偿亮度。强色偏时，亮度和饱和度仍可能一起变化。         | 对照实验显示，自定义曲线通过混色之后的亮度曲线作用于显影结果。                           |
| 配方与输出 | 同一套通用算法处理兼容的灵活色彩配方。原始 NEF 传感器数据保留，软件效果随取景和 JPEG 输出，NX Studio 显影 NEF 时可手动套用原始 NP3。         | 可在显影时重新选择和编辑完整配方，并输出显影后的图像。                                   |

## English

For Cube files, see [Photo 3D LUTs and L slots](3d-lut.md#english). B slots continue to read NP3 files from `CUSTOMPC/`.

Photo **i → Set Picture Control** displays compatible presets from the module’s card as B slots, numbered independently of the camera’s C slots. The module supports up to 99 presets. Use ASCII filenames and preset names under `CUSTOMPC` at the root of the card that loads the module. The module creates the folder if it is missing. It accepts Flexible Color NP3 version 0310 and version 0310 Creative Picture Control Red files with no custom curve. Since v0.39.3, it also accepts version 0300 NP3 files that the camera supports. Version 0300 presets and Red use the camera’s native processing.

Browse with the multi selector, touch screen, or command dial to preview presets. The module saves your choice in `EXTENSIONS/COLORDEV.CFG` on the card that loaded it. On startup it checks the last selected NP3 and restores it once live view is ready. If it cannot find the saved preset, it rescans the directory.

Starting with v0.31.0, you can assign **Set Picture Control** to Fn1, Fn2, or the movie-record button under **f2 Custom controls** in photo mode. In live view, hold the assigned button and rotate a command dial. B slots follow the stock Picture Controls and the camera's C slots. Release the button to return to live view and save your selection. The photo i menu shows the same preset.

In v0.39.1, photo live view shows the active B-slot number, such as `B-13`. Selecting a Nikon Picture Control restores its stock icon.

Starting with v0.39.2, B slots are also available under **MENU → Photo Shooting Menu → Set Picture Control**. The parent menu shows the confirmed slot number, and reopening the list highlights it. Both menus share the same selection. [Camera screenshot](3d-lut.md#v0392)

### Camera JPEG and NX Studio comparison

The SD-root `CUSTOMPC` build was verified on a Nikon Z 7II on November 27, 2026. The following comparisons are from the first round, before SD calibration was added.

The [two comparison sheets above](#实拍对比) show 12 matched exposures from November 27, 2026, covering every supplied preset. Each row shows the camera JPEG on the left and the same exposure's NEF developed in NX Studio with the original NP3 on the right. Matching was verified using the Nikon exposure count and Picture Control name. Kodachrome uses the camera's native Creative Picture Control Red. The other 11 presets use the extension's Flexible Color path.

Mean ΔE76 is calculated over flat areas in the 720×480 comparisons. In this scene, the AirGreen_Gunji JPEG has the strongest orange cast (27.47), and USAFilmBW_Vincent has darker shadows (15.18).

ARM emulation verified direct startup reads, early restoration, and retry conditions. Parsing and table generation executed 85%–87% fewer instructions across six presets and produced byte-identical RGB and chroma tables.

### Calibration file

Put `Z72NPCAL.BIN` beside `Z72APP.BIN` at the root of the card that loads the module and keep the original presets in `CUSTOMPC`. Fully power the camera off and on. The module matches each preset by file length and content fingerprint. Renaming or reordering the files preserves the match. If you edit a preset, fit a new record for its updated content.

[Download and verify the standard card package](quick-start.md#copy-the-module)

The [v0.36.0 calibration file](#v0360) adds G200 for a total of 113 records. See [v0.30.0 batch calibration](#np3-batch-v0300) for the earlier comparisons.

Each record adjusts a version 0310 Flexible Color preset's standard RGB and paired chroma tables for live view and camera JPEGs. The module uses the standard rendering if the calibration file is missing or fails validation or if the preset has no matching record. Kodachrome uses the camera's native Red processing. To update the calibration, replace `Z72NPCAL.BIN` and power-cycle the camera.

Use `tools/np3_calibrate.py fit` with a local NX Studio installation, the NP3 research tools, and Z 7II model fixtures to generate a JSON report and calibration file from matched captures. Use `tools/np3_calibrate.py pack calibration.json Z72NPCAL.BIN` to rebuild the calibration file from an edited report.

### Algorithm differences

The table compares how the camera and NX Studio render version 0310 Flexible Color presets from the same exposure.

| Stage              | Z 7II Flexible Color extension                                                                                                                                                                | NX Studio Flexible Color                                                                                                        |
| ------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------- |
| Rendering          | Generates RGB curves and paired chroma coefficients from each NP3 and applies them through the camera ISP over the Auto Picture Control base. Uses 65 RGB nodes for preview and 129 for JPEG. | Develops the NEF with Nikon’s desktop RAW pipeline and applies the complete preset during development.                         |
| Basic adjustments  | Approximates contrast, highlights, shadows, whites, blacks, and saturation with response tables. Sharpening and clarity follow the camera base settings.                                      | Applies the preset’s native basic adjustments, including separate sharpening, mid-range sharpening, and clarity.               |
| Eight-color mixing | Approximates hue, saturation, and brightness by pixel hue using shared chroma tables. Strong changes may differ in range and strength.                                                        | Applies native hue, chroma, and brightness mapping across eight color ranges.                                                   |
| Three-way grading  | Maps shadow, midtone, and highlight adjustments into luminance-weighted early RGB curves. Strong tints can differ, especially in low-chroma areas.                                            | Grades shadows, midtones, and highlights in its native grading stage. Blending controls overlap, and balance shifts the ranges. |
| Custom curve       | Maps 257 samples to nondecreasing RGB curves, preserves the preset endpoints, and approximates brightness using a neutral ramp.                                                        | Controlled comparisons indicate that the custom curve operates on luminance after color mixing.                                 |
| Output             | Uses a shared algorithm for compatible presets. The effect appears in preview and camera JPEGs. The original NEF sensor data is retained.                                                     | Reapplies and permits editing the full preset when developing the NEF.                                                          |

## 版本更新 / Version history

### v0.44.0

NP3 校准库新增 `PORTRA-400.NP3` R2，共 116 条记录。将原始 NP3 放在模块加载卡的 `CUSTOMPC` 中。Z 7 II 在同一暖光场景复拍，每张机内 JPEG 均与同次曝光的 NEF 在 NX Studio 中套用原始 NP3 后的显影结果对照。 [校准库](../extensions/plugins/flexible_color/calibration/Z72NPCAL.BIN)

The NP3 calibration library adds `PORTRA-400.NP3` R2, bringing the total to 116 records. Keep the original NP3 in `CUSTOMPC` on the module card. The Z 7 II retest used the same warm-lit scene. Each camera JPEG was compared with its matching NEF developed in NX Studio with the original NP3. [Calibration library](../extensions/plugins/flexible_color/calibration/Z72NPCAL.BIN)

| 实拍 / Capture | 平均 / Mean ΔE76 | 第 95 百分位 / 95th percentile ΔE76 |
| --- | ---: | ---: |
| 校准前 / Before calibration · DSC_7056、DSC_7057 | 14.74 | 21.92 |
| R1 · DSC_7058 | 6.09 | 10.64 |
| R2 · DSC_7059 | 3.77 | 6.43 |

### v0.42.0

[NP3 校准库](../extensions/plugins/flexible_color/calibration/Z72NPCAL.BIN)新增 `filmic_fabio.NP3` 和 `vitalityfilm.NP3`（机内显示 `mangofilm`），共 115 条记录。复拍时每张机内 JPEG 均与同次曝光的 NEF 在 NX Studio 中套用原始 NP3 后的显影结果对照。

The [NP3 calibration library](../extensions/plugins/flexible_color/calibration/Z72NPCAL.BIN) adds `filmic_fabio.NP3` and `vitalityfilm.NP3` (shown as `mangofilm` on the camera), bringing the total to 115 records. Each Z 7 II JPEG was compared with the NEF from the same exposure developed in NX Studio using the original preset.

| NP3 | 原拍 → 复拍 / Before → retest | 平均 / Mean ΔE76 | 第 95 百分位 / 95th percentile ΔE76 |
| --- | --- | ---: | ---: |
| `filmic_fabio.NP3` | DSC_6989 → DSC_6992 | 8.69 → 2.67 | 14.20 → 5.07 |
| `vitalityfilm.NP3` | DSC_6990 → DSC_6991 | 6.52 → 3.71 | 12.40 → 8.20 |

### v0.39.3

机身兼容的 0300 NP3 可以直接放在加载卡的 `CUSTOMPC` 中，从 B 槽选用。相机沿用原厂参数和自定义曲线，机内 C 槽保持独立。0310 灵活色彩新增对非全范围输入曲线的支持，保留原采样位置和端点。已在 Z 7II 实机确认 0300 的 `KODAK TRI-X 400` 和 `FUJI PROVIA 100F` 均可显示、选用、取景和直出，`filmic_fabio.NP3` 和原有 C 槽也通过回归。

Copy camera-compatible version 0300 NP3 files to `CUSTOMPC` on the module card and select them from B slots. The camera applies the original Picture Control parameters and custom curves while leaving its C slots independent. Version 0310 Flexible Color presets now support custom curves with limited input ranges, preserving their sample positions and endpoints. On-camera tests on a Z 7II verified selection, live view, and camera JPEGs for `KODAK TRI-X 400` and `FUJI PROVIA 100F`, as well as continued operation of `filmic_fabio.NP3` and the existing C slots.

### v0.39.2

- 照片拍摄菜单支持选择 B 槽，显示当前槽号并在重新进入时定位到该槽。已通过 Z 7II 实机验证。 [实机界面](3d-lut.md#v0392)
- B slots can be selected from the Photo Shooting Menu. The current slot is shown in the parent menu and highlighted when you reopen the list. Verified on a Z 7II. [Camera screenshot](3d-lut.md#v0392)

### v0.39.1

- 照片取景顶部显示当前风味灵活色彩的 B 槽编号。
- Photo live view shows the active Flexible Color B-slot number.

![风味灵活色彩实机取景显示 B-13 / Flexible Color B-13 in live view](images/z7ii-flexible-color-b-slot-live-view.png)

### v0.36.0

部分 NP3 的自定义曲线在暗部略有回落，旧版会跳过整个预设。现在可以直接使用 `R7-KodarkG200.NP3` 这类文件。模块在生成色表时平滑处理小幅回落，原始 NP3 保持不变。15 位采样值相对之前最高点的回落超过 64，或黑位高于白位时，模块仍会跳过该预设。

使用 G200 时，请将 v0.36.0 的 `Z72APP.BIN` 和[校准文件](../extensions/plugins/flexible_color/calibration/Z72NPCAL.BIN)放在同一张卡的根目录，将原始 NP3 放在该卡的 `CUSTOMPC` 中，完整关机后再开机。新增的 [G200 校准参数](../extensions/plugins/flexible_color/calibration/calibration.json)来自两次实拍。已在 Z 7II 上确认可以选用该预设拍照，第二轮校准的色彩效果尚待复拍确认。

Earlier versions skipped presets such as `R7-KodarkG200.NP3` when their custom curves dipped slightly in the shadows. The module now smooths small dips when building the RGB tables and leaves the NP3 unchanged. It still skips a curve if a 15-bit sample falls more than 64 below the previous peak or if the black endpoint exceeds the white endpoint.

For G200, place the v0.36.0 `Z72APP.BIN` and the [calibration file](../extensions/plugins/flexible_color/calibration/Z72NPCAL.BIN) at the root of the same card. Put the original NP3 in `CUSTOMPC` on that card and power-cycle the camera. We verified preset selection and capture on a Z 7II and used two exposures to derive the new [G200 coefficients](../extensions/plugins/flexible_color/calibration/calibration.json). The revised calibration still awaits a follow-up capture.

#### G200 校准前后实拍 / G200 camera comparison

上排为未校准的 `DSC_5726`，下排为第一次校准（R1）后的 `DSC_5727`。左列是 Z 7II 机内 JPEG，右列是尼康工坊（NX Studio）对同次曝光的 NEF 应用原始 G200 预设后的显影结果。两次拍摄均使用 28 mm、1/2 秒、f/2.8、ISO 64。

在 720 × 480 图像中未参与拟合的平坦区域，实测平均 ΔE76 从 **14.34 降至 6.21**，降幅约 **57%**。墙面的蓝偏明显减轻，仍比参考图略偏绿。图中展示的是 R1 复拍，校准库中的第二轮参数（R2）尚待复拍验证。

The top row shows `DSC_5726` before calibration. The bottom row shows `DSC_5727` after the first calibration (R1). Each row pairs the Z 7II JPEG on the left with the same exposure’s NEF developed in NX Studio using the original G200 preset on the right. Both shots used 28 mm, 1/2 s, f/2.8, and ISO 64.

Mean ΔE76 in flat, held-out areas at 720 × 480 fell from **14.34 to 6.21**, about **57%**. The blue cast on the wall diminished, though the wall still looks slightly greener than the reference. The comparison shows R1. The updated R2 coefficients in the calibration file still await a camera retest.

![G200 校准前和 R1 复拍，左为机内 JPEG，右为同次曝光的 NX Studio 显影 / G200 before and after R1 calibration, camera JPEG at left and NX Studio at right](images/z7ii-flexible-color-v0360-g200-comparison.jpg)

<a id="np3-batch-v0300"></a>

### v0.30.0 · NP3 批量校准 / NP3 batch calibration

本次新增 101 份 NP3 校准，保留原有 11 条，共 112 条。校准文件按实际大小读取。照片 i 菜单的 B 槽一次最多显示 99 个预设，可在 `CUSTOMPC` 中轮换预设并继续使用同一份校准文件。

This update adds 101 NP3 calibrations and retains the previous 11, for 112 records in one file. The reader uses the file size to load the records. The photo i menu displays up to 99 B slots at a time. Keep the same calibration file when rotating presets in `CUSTOMPC`.

将支持 112 条记录的 v0.30.0 模块和本批校准文件放到加载卡根目录，然后完整关机再开机。 / Copy the updated v0.30.0 module and this calibration file to the root of the module’s card, then fully power the camera off and on.

#### Z 7 II 校准后实拍 / Z 7 II camera retest

2026-12-07 的复拍覆盖全部 101 份新增校准。两轮拍摄均使用 28 mm、1/30 秒、f/2.8、ISO 64。每张机内 JPEG 与同次曝光的 NEF 按快门计数和优化校准名称配对，再用尼康工坊（NX Studio）将对应的原始 NP3 应用于 NEF。两轮分别与各自的显影结果对照，在 720 × 480 图像的平坦留出区域测量 ΔE76，各预设等权平均。

本场景的实拍平均 ΔE76 从 **6.80 降到 3.20**，降幅约 **53%**，101 份预设均有改善。额外拍摄的 AUTO 对照为 **2.49**。

The December 7, 2026 retest covers all 101 newly calibrated presets. Both rounds used 28 mm, 1/30 s, f/2.8, and ISO 64. Each camera JPEG was paired with its NEF by Nikon exposure count and Picture Control name. NX Studio developed each NEF with its original NP3. For each round, we measured ΔE76 against that round’s NX Studio renders in flat held-out areas at 720 × 480 and weighted presets equally.

In this scene, the measured mean fell from **6.80 to 3.20**, about **53%**, with lower error for all 101 presets. The additional AUTO control measured **2.49**.

![101 份 NP3 校准前后实拍色差 / Measured color error before and after calibration for 101 presets](images/z7ii-flexible-color-v0300-delta-e76.png)

下图左侧是校准后机内 JPEG，右侧是同次曝光的尼康工坊显影。图中箭头为各预设校准前后的实测平均 ΔE76。 / Each row shows the calibrated camera JPEG at left and the NX Studio render from the same exposure at right. The arrows show measured mean ΔE76 before and after calibration.

![校准后实拍对照，左为机内 JPEG，右为尼康工坊 / Calibrated camera JPEG versus NX Studio](images/z7ii-flexible-color-v0300-comparison-05.jpg)

全部实拍对照 / All comparison sheets · [DSC_2905–DSC_2916](images/z7ii-flexible-color-v0300-comparison-01.jpg) · [DSC_2917–DSC_2928](images/z7ii-flexible-color-v0300-comparison-02.jpg) · [DSC_2929–DSC_2940](images/z7ii-flexible-color-v0300-comparison-03.jpg) · [DSC_2941–DSC_2952](images/z7ii-flexible-color-v0300-comparison-04.jpg) · [DSC_2953–DSC_2965](images/z7ii-flexible-color-v0300-comparison-05.jpg) · [DSC_2966–DSC_2977](images/z7ii-flexible-color-v0300-comparison-06.jpg) · [DSC_2978–DSC_2989](images/z7ii-flexible-color-v0300-comparison-07.jpg) · [DSC_2990–DSC_3001](images/z7ii-flexible-color-v0300-comparison-08.jpg) · [DSC_3002–DSC_3007](images/z7ii-flexible-color-v0300-comparison-09.jpg)

<details>
<summary>101 份新增校准的 NP3 与实测结果 / All 101 newly calibrated presets and measurements</summary>

| NP3 文件 / File             | 校准前 / Before | 校准后 / After | 平均 ΔE76 / Mean ΔE76 |
| --------------------------- | --------------- | -------------- | ----------------------: |
| `AirDay.NP3`              | DSC_2804        | DSC_2957       |            6.95 → 4.28 |
| `AirGreen Gunji.NP3`      | DSC_2821        | DSC_2958       |           14.16 → 5.62 |
| `At Dusk Woo.NP3`         | DSC_2822        | DSC_2905       |            6.97 → 2.47 |
| `BleachBlue Aparupa.NP3`  | DSC_2823        | DSC_2906       |           10.52 → 5.50 |
| `BleachBypass 01a.NP3`    | DSC_2811        | DSC_2907       |            7.49 → 2.73 |
| `BlueHour Luna.NP3`       | DSC_2824        | DSC_2908       |            4.93 → 4.14 |
| `BlueM LUIZCLAS.NP3`      | DSC_2825        | DSC_2909       |            7.40 → 3.05 |
| `BohoLook EmilieH.NP3`    | DSC_2826        | DSC_2910       |            9.29 → 4.57 |
| `BritFilmBW Vincent.NP3`  | DSC_2827        | DSC_2911       |           16.19 → 7.98 |
| `CalmBreeze Dondre.NP3`   | DSC_2828        | DSC_2912       |            7.35 → 2.59 |
| `Cineblue BrandonW.NP3`   | DSC_2830        | DSC_2913       |            7.86 → 3.81 |
| `CineM LUIZCLAS.NP3`      | DSC_2829        | DSC_2914       |            5.26 → 2.65 |
| `CloudyForest Y2.NP3`     | DSC_2831        | DSC_2915       |            4.57 → 3.05 |
| `ClrMode Bu 01a.NP3`      | DSC_2812        | DSC_2916       |           10.29 → 3.90 |
| `ClrMode Bu 01b.NP3`      | DSC_2813        | DSC_2917       |           10.20 → 4.46 |
| `ClrMode Gn 01a.NP3`      | DSC_2814        | DSC_2918       |            4.01 → 2.55 |
| `ClrMode Gn 01b.NP3`      | DSC_2815        | DSC_2919       |            3.06 → 2.46 |
| `ClrMode TealOr 01a.NP3`  | DSC_2816        | DSC_2920       |            4.71 → 2.44 |
| `ClrMode TealOr 01b.NP3`  | DSC_2817        | DSC_2921       |            4.84 → 3.35 |
| `ClrMode Ye 01a.NP3`      | DSC_2818        | DSC_2922       |            3.28 → 2.81 |
| `ClrMode Ye 01b.NP3`      | DSC_2819        | DSC_2923       |            6.35 → 2.84 |
| `ClrPortrait Tsakai.NP3`  | DSC_2832        | DSC_2924       |            7.99 → 3.64 |
| `ColorSplash Gilmar.NP3`  | DSC_2833        | DSC_2925       |            6.35 → 2.94 |
| `CozyAutumn Leno.NP3`     | DSC_2834        | DSC_2926       |            7.35 → 3.15 |
| `DawnHues Leno.NP3`       | DSC_2836        | DSC_2927       |            7.29 → 3.64 |
| `DGFilmLook DannyG.NP3`   | DSC_2835        | DSC_2928       |            4.39 → 2.44 |
| `EmotionalB&W Wazika.NP3` | DSC_2837        | DSC_2929       |            7.98 → 3.49 |
| `EuroFilmBW Vincent.NP3`  | DSC_2838        | DSC_2930       |            5.41 → 3.33 |
| `Fern IanHanland.NP3`     | DSC_2839        | DSC_2931       |            7.17 → 3.54 |
| `FilmPop Leno.NP3`        | DSC_2840        | DSC_2932       |           11.39 → 3.98 |
| `FUJI-CC.NP3`             | DSC_2805        | DSC_2933       |            5.35 → 3.13 |
| `FUJI-NC.NP3`             | DSC_2806        | DSC_2934       |            3.62 → 2.84 |
| `Glow IanHarland.NP3`     | DSC_2841        | DSC_2935       |            8.29 → 3.47 |
| `GlowUp Preston.NP3`      | DSC_2842        | DSC_2936       |            4.66 → 2.33 |
| `GoldenDusk EmilieH.NP3`  | DSC_2843        | DSC_2937       |            6.17 → 3.04 |
| `GoldenHourGlow DAnn.NP3` | DSC_2844        | DSC_2938       |            9.18 → 3.73 |
| `GR-Nega.NP3`             | DSC_2807        | DSC_2939       |            4.48 → 2.81 |
| `Hassy X5.NP3`            | DSC_2808        | DSC_2940       |            8.40 → 4.43 |
| `HazyMemories Julia.NP3`  | DSC_2846        | DSC_2941       |            4.68 → 2.44 |
| `Hidamari Haruka.NP3`     | DSC_2847        | DSC_2942       |            8.17 → 3.50 |
| `Honey IanHarland.NP3`    | DSC_2848        | DSC_2943       |           10.18 → 3.66 |
| `HT Harmony HanaaT.NP3`   | DSC_2845        | DSC_2944       |            6.53 → 2.91 |
| `IndoorHarmony Julia.NP3` | DSC_2849        | DSC_2945       |            5.45 → 2.74 |
| `Kodak 5207.NP3`          | DSC_2809        | DSC_2946       |            5.86 → 3.88 |
| `Kota Green TAKASU.NP3`   | DSC_2850        | DSC_2947       |            7.36 → 2.81 |
| `Leica M.NP3`             | DSC_2810        | DSC_2948       |            9.32 → 3.16 |
| `MatteBlueGray tanco.NP3` | DSC_2853        | DSC_2949       |            4.90 → 2.83 |
| `MNightBlush Preston.NP3` | DSC_2851        | DSC_2950       |            6.04 → 3.86 |
| `MoistureGn HirokiN.NP3`  | DSC_2854        | DSC_2951       |            7.55 → 4.18 |
| `MoodyGr BrittanyK.NP3`   | DSC_2855        | DSC_2952       |            5.31 → 3.56 |
| `MoodyShadows Gilmar.NP3` | DSC_2856        | DSC_2953       |            6.02 → 2.36 |
| `MV Green Orange Woo.NP3` | DSC_2852        | DSC_2954       |            6.12 → 3.56 |
| `Nature Links.NP3`        | DSC_2857        | DSC_2955       |            7.41 → 3.76 |
| `Negative Bu 01a.NP3`     | DSC_2820        | DSC_2956       |            3.64 → 2.60 |
| `Negative Bu 01b.NP3`     | DSC_2893        | DSC_3004       |            3.85 → 2.44 |
| `Negative Cy 01a.NP3`     | DSC_2894        | DSC_3005       |            3.59 → 2.44 |
| `Negative CyBu 01a.NP3`   | DSC_2895        | DSC_3006       |            3.62 → 2.53 |
| `Negative CyBu 01b.NP3`   | DSC_2896        | DSC_2960       |            4.04 → 2.27 |
| `Negative GnCy 01a.NP3`   | DSC_2897        | DSC_2961       |            5.19 → 2.48 |
| `Negative GncY 01b.NP3`   | DSC_2898        | DSC_2962       |            6.69 → 2.52 |
| `Negative RdCy 01a.NP3`   | DSC_2899        | DSC_2963       |            4.94 → 2.83 |
| `Negative RdCy 01b.NP3`   | DSC_2900        | DSC_2964       |            6.43 → 2.54 |
| `Negative T 01a.NP3`      | DSC_2901        | DSC_2965       |            7.41 → 2.81 |
| `Negative T 01b.NP3`      | DSC_2902        | DSC_2966       |            5.58 → 2.46 |
| `Negative Ye 01a.NP3`     | DSC_2903        | DSC_2967       |            3.62 → 2.70 |
| `Negative Ye 01b.NP3`     | DSC_2904        | DSC_2968       |            3.72 → 3.16 |
| `Negative Ye 02a.NP3`     | DSC_2858        | DSC_2969       |            4.74 → 2.21 |
| `Negative Ye 02b.NP3`     | DSC_2859        | DSC_2970       |            3.94 → 2.61 |
| `Negative Ye 03a.NP3`     | DSC_2860        | DSC_2971       |            5.37 → 2.45 |
| `Negative Ye 03b.NP3`     | DSC_2861        | DSC_2972       |            3.99 → 2.68 |
| `Negative YeCy 01a.NP3`   | DSC_2862        | DSC_2973       |            6.82 → 3.20 |
| `Negative YeCy 02a.NP3`   | DSC_2863        | DSC_2974       |            6.76 → 2.79 |
| `Negative YeGn 01a.NP3`   | DSC_2864        | DSC_2975       |            6.06 → 2.92 |
| `Negative YeGn 01b.NP3`   | DSC_2865        | DSC_2976       |            5.76 → 2.92 |
| `NeonGlow  BrandonW.NP3`  | DSC_2866        | DSC_2977       |            8.91 → 5.52 |
| `NightsLike Dondre .NP3`  | DSC_2867        | DSC_2978       |            5.89 → 2.57 |
| `PainterlyLight DAnn.NP3` | DSC_2868        | DSC_2979       |            6.91 → 3.52 |
| `PastelNos TSakai.NP3`    | DSC_2869        | DSC_2980       |           13.73 → 2.38 |
| `PrimaryPop Gilmar.NP3`   | DSC_2870        | DSC_2981       |            5.20 → 3.02 |
| `PurpleM LUIZCLAS.NP3`    | DSC_2871        | DSC_2982       |            7.92 → 2.79 |
| `RedM LUIZCLAS.NP3`       | DSC_2872        | DSC_2983       |           14.03 → 2.90 |
| `SetouchiBlue Noci.NP3`   | DSC_2873        | DSC_2984       |            8.94 → 4.41 |
| `ShadeFall BrittanyK.NP3` | DSC_2874        | DSC_2985       |            5.73 → 2.91 |
| `SoftFilm Leno.NP3`       | DSC_2875        | DSC_2986       |            5.82 → 3.84 |
| `SunFilm.NP3`             | DSC_2876        | DSC_2987       |            5.32 → 3.10 |
| `SunkissedCool Julia.NP3` | DSC_2877        | DSC_2988       |            7.53 → 2.44 |
| `SunkissedWarm Julia.NP3` | DSC_2878        | DSC_2989       |            6.08 → 2.54 |
| `SunlightHappy DAnn.NP3`  | DSC_2879        | DSC_2990       |            6.47 → 2.95 |
| `SunmerShine Dondre.NP3`  | DSC_2880        | DSC_2991       |           11.74 → 4.16 |
| `SunsetGlow Mikan.NP3`    | DSC_2881        | DSC_2992       |           12.69 → 4.35 |
| `SunsetReset Baek.NP3`    | DSC_2882        | DSC_2993       |            6.76 → 2.67 |
| `T&O BrandonW.NP3`        | DSC_2883        | DSC_2994       |            6.88 → 2.57 |
| `TexturedDocmntry MS.NP3` | DSC_2884        | DSC_2995       |            3.45 → 2.38 |
| `Turquoise Blue Yuki.NP3` | DSC_2885        | DSC_2996       |            6.59 → 2.93 |
| `USAFilmBW Vincent.NP3`   | DSC_2886        | DSC_2997       |           10.56 → 3.40 |
| `VintageA BrittanyK.NP3`  | DSC_2887        | DSC_2998       |            6.07 → 2.91 |
| `VintageM TSakai.NP3`     | DSC_2888        | DSC_2999       |            8.89 → 2.72 |
| `VintageVibe Preston.NP3` | DSC_2889        | DSC_3000       |            3.70 → 2.33 |
| `WarmDimLight Luna.NP3`   | DSC_2890        | DSC_3001       |            9.21 → 3.97 |
| `WarmPortrait Y2.NP3`     | DSC_2891        | DSC_3002       |            7.79 → 3.01 |
| `WarmtonedPtt Wazika.NP3` | DSC_2892        | DSC_3003       |            5.95 → 3.01 |

</details>

### v0.1.0-preview.50

- 修复组合模块在视频档开机后对焦时偶发的卡顿和花屏，以及照片档启用 NP3 后切到视频档可能卡死的问题。风味灵活颜色在照片取景就绪后才初始化，B 槽仅在照片档显示，视频档使用原厂优化校准。组合模块已通过 Z 7II 实机验收。
- Fixed intermittent live-view lag and corruption when focusing after starting in movie mode, and a possible freeze when switching from a photo NP3 preset to movie mode. Flexible Color initializes once photo live view is ready. B slots are available in photo mode, and movie mode uses Nikon Picture Controls. The combined module passed testing on a Z 7II.

### v0.1.0-preview.47

- 新增按 NP3 内容匹配的独立校准，应用于取景和机内 JPEG。发布包附带 11 份预设的校准数据。把 `Z72NPCAL.BIN` 和 `Z72APP.BIN` 一起放在 SD 卡根目录，原始 NP3 放在 `CUSTOMPC`。
- Added individual NP3 color calibration for live view and camera JPEGs. This release includes corrections for 11 presets matched by file content. Copy `Z72NPCAL.BIN` and `Z72APP.BIN` to the root of the SD card and keep the original presets in `CUSTOMPC`.

**Z 7II 实机验证 / Z 7II hardware verification**

2026-11-27 在 Z 7II 上复测通过。本场景下，11 份校准预设的色差均下降，平均 ΔE76 从 **15.34** 降至 **5.35**，降低约 **65%**。`AirGreen_Gunji` 改善最大，从 **28.52** 降至 **7.94**。原厂对照中，Kodachrome 为 **3.22**，AUTO 为 **2.69**。

The Z 7II camera test passed on November 27, 2026. All 11 calibrated presets showed lower color error in this scene. Their mean ΔE76 fell from **15.34** to **5.35**, about **65%**. `AirGreen_Gunji` improved the most, from **28.52** to **7.94**. The native controls measured **3.22** for Kodachrome and **2.69** for AUTO.

两轮均按机身快门计数和优化校准名称配对。左侧是机内 JPEG，右侧是 NX Studio 显影的同次曝光 NEF。色差取 720 × 480 图像中的平坦留出区域。两张实拍对照图共展示 13 组，含 11 份校准预设和 2 组原厂对照。

Both rounds were matched by shutter count and Picture Control name. The plates show camera JPEGs on the left and NX Studio renders of the same exposures' NEFs on the right. Color error was measured in flat held-out regions of the 720 × 480 images. The plates include 13 pairs covering 11 calibrated presets and two native controls.

![11 份 NP3 校准前后的实拍平均 ΔE76 / Mean measured ΔE76 before and after calibration for 11 NP3 presets](images/z7ii-flexible-color-calibration-delta-e76.png)

![校准后实拍对照 1/2，机内 JPEG 与 NX Studio 显影 / Post-calibration comparison 1/2, camera JPEG versus NX Studio](images/z7ii-flexible-color-calibration-comparison-1.png)

![校准后实拍对照 2/2，机内 JPEG 与 NX Studio 显影 / Post-calibration comparison 2/2, camera JPEG versus NX Studio](images/z7ii-flexible-color-calibration-comparison-2.png)

### v0.1.0-preview.45

- 照片优化校准菜单加入 B 槽位，可从 SD 卡加载 Flexible Color 预设，关机后保存选择并在开机时恢复。机内 JPEG 与尼康工坊导出的实拍对比见上文。
- Added B slots to the photo Picture Control menu for Flexible Color presets loaded from SD. The module saves the selected preset and restores it at startup. The photos above compare camera JPEGs with NX Studio exports.
- B 槽最多显示 99 个预设，方向键、触屏和波轮支持实时预览。开机优先用索引恢复预设，也支持通过原厂处理路径使用兼容的 Red 配方。
- The B list supports up to 99 presets with live preview through the directional buttons, touch, or a command dial. Startup uses the saved index to restore the preset, and compatible Red recipes use the camera's native processing.
