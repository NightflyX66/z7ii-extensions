# 照片 3D LUT / Photo 3D LUTs

简体中文 | [English](#english)

在照片 i 菜单的「设定优化校准」中选择 L01–L16，启用照片 3D LUT。要退出 LUT，在同一个菜单里切回原厂优化校准或 B 槽。

从 v0.39.2 起，也可按实体 MENU，在「照片拍摄菜单 → 设定优化校准」选择 L 槽。父菜单右侧显示已确认的槽号，再次进入会定位到该槽。照片 i 菜单与此处共用选择。[实机界面](#v0392)

从 v0.39.3 起，选择 L 槽会把连拍切到单张 S。自拍沿用原来的倒计时，每次只拍一张。切回原厂优化校准或 B 槽后，相机会在拍摄空闲时恢复原来的低速连拍、高速连拍或高速连拍（延长）档位，以及 c2 自拍张数。待恢复的值保存在加载卡配置目录的 `LUTTIMER.CFG`，重启后仍可恢复。

**升级到 v0.39.4 时**，请同时替换主、副模块。已有的同名 `.LUT` 和 `.Y3D` 文件对可继续使用。若要保留 v0.39.0–v0.39.3 的基底和套色效果，请选择「中性」与 100% 强度。

## 转换和安装

1. 在「设定菜单 → 自定义固件版本」确认宿主为 `1.70-r5`。按[快速开始](quick-start.md)安装同一版本的主、副模块。
2. 在 Windows x64 打开 [cube-to-lut.exe](../releases/cube-to-lut.exe)，选择 2–65 阶 SDR 3D `.cube`。建议使用适合 sRGB 照片的配方。输出名用 1–19 个英文字母、数字、空格、短横线或下划线。
3. 点击「生成 .LUT + .Y3D」。转换器固定使用 100% 强度。将同名文件对复制到实际加载模块的卡根目录下的 `LUT/`，按文件名排序，最多显示 16 组。
4. 完整关机再开机，在照片 i 菜单或 v0.39.2 的照片拍摄菜单中进入「设定优化校准」并确认 L 槽。压缩表在后台预热，刚切换时拍摄可能耗时更长。看到「正在加载 Y3D4...」时，请等提示消失、取景恢复后再拍摄。

```text
/
├── Z72APP.BIN
├── Z72MAIN.BIN
├── Z72SLV.BIN
├── Z72SMAIN.BIN
└── LUT/
    ├── WARM.LUT
    ├── WARM.Y3D
    ├── COOL.LUT
    └── COOL.Y3D
```

![Z 7II 取景画面中央的「正在加载 Y3D4...」提示 / Y3D4 loading message centered in Z 7II live view](images/3d-lut/loading-y3d4.png)

## v0.38.0 与 v0.39.0 对比

| 项目 | v0.38.0 | v0.39.0 |
| --- | --- | --- |
| L 槽显色 | 以原厂「标准」为基础 | 保留「标准」的基础显色矩阵，使用独立中性基底，取景与 JPEG 共用 sRGB 灰阶标定 |
| 转换器 | 可选强度，输出 Y3D2（约 5.125 MiB） | 固定使用配方的 100% 强度，依次尝试 Y3D2、Y3D3（最多 8.625 MiB）和 Y3D4（48 MiB）。字典超限时仍可保留全部量化表项 |
| JPEG 查表 | 双 E6 分块查表，亮度和色度经双通道 DMA 写回 | 两侧按需预展开 64 MiB 表，配合四核分块调度、部分图像的原地缓存处理及内嵌图预处理 |
| 大配方载入和切换 | 读取 Y3D2 压缩表 | 压缩表后台预热。Y3D4 载入采用域 0 优先的双缓冲和主侧成组解包。修复连续切换大配方后仍套用上一配方的问题 |
| FX JPEG L 实机套色参考 | 1.396 秒平均值（2 张） | 0.965 秒平均值（4 张，Y3D2／Y3D3） |

两组 JPEG 数据均来自 Z 7II、1.70-r5、8256 × 5504，计时覆盖初始化、主图和内嵌图套色，排除后台预热、JPEG 编码和写卡。旧版数值取自 v0.38.0 文档所载 R16 开发版的 1.405 秒和 1.387 秒。两组样本的配方和拍摄条件未统一，适合作为实机耗时参考。

## 自动选择查表格式

三种格式的文件扩展名都是 `.Y3D`。转换器按下表顺序尝试，成功后显示所用格式。三种格式保留相同的 256³ 量化精度，无需手动选择。

| 格式 | 表数据大小 | 适用情况 |
|---|---:|---|
| Y3D2 | 5.125 MiB | 优先使用的单级差分字典 |
| Y3D3 | 最多 8.625 MiB | Y3D2 超限后尝试两级字典 |
| Y3D4 | 48 MiB | 两级字典也无法容纳时直接保存全部表项 |

Y3D4 在相机上分 64 个 768 KiB 数据块读取。双缓冲让读卡、优先经域 0 的核间搬运和展开重叠。两颗 EXPEED 6 各自校验内容，将每项 3 字节的输出展开到 64 MiB 对齐表，主侧每次展开四个表项。切换时菜单可能短暂无响应，请勿关机或拔卡。切回原厂优化校准后归还借用的缓冲。

## 拍摄时的提示

从 v0.41.0 起，同时开启[胶片颗粒](film-simulation.md)时，先套色再加颗粒，后屏显示「3D LUT + 胶片模拟中…」。

按下快门后，后屏中央会在 JPEG 套色期间显示「正在应用 3D LUT...」。查表完成后提示自动消失，无需按 OK。此时相机可能仍在编码或写卡，取卡前请等存储卡访问指示灯熄灭。

![Z 7II 拍摄后在取景画面中央显示「正在应用 3D LUT...」](images/3d-lut/applying.png)

## 全尺寸 JPEG 套色耗时

Z 7II、1.70-r5，FX JPEG L（8256 × 5504）。以下为发布前 Y3D2、Y3D3 实机日志，四张平均 **0.965 秒**。计时包含初始化、主图和内嵌图套色，不包含后台预热、原厂 JPEG 编码或写卡。实际速度随画面、图像尺寸、内存余量和处理器负载变化。

| 配方 | 套色耗时 | 平均 ΔE00 |
|---|---:|---:|
| Neutral 恒等表 | 960 ms | — |
| Kodak Portra 400 | 965 ms | 0.303 |
| Kodak Gold 200 | 978 ms | 0.287 |
| Teal Orange | 957 ms | 0.286 |

用同场景 Neutral 直出 JPEG 各色块的 RGB 中位数作为输入，在电脑上应用原始 Cube，与机内直出按 sRGB 转 Lab 后比较。每套彩色配方测 120 个色块，平均 ΔE00 为 **0.292**，360 个色块中 355 个低于 1。结果反映本组场景的配方还原误差，包含分次拍摄及 JPEG 量化差异，不能用作相机绝对色准或取景误差。

另一次实机测试中，两张未压缩 Portra 和一张 Wave 均通过 Y3D4 校验并完成套色。Portra 的 Y3D3 与 Y3D4 解码后全部 16,777,216 个表项逐项一致。这组测试没有记录 Y3D4 加载或套色用时。

## Y3D4 载入耗时对照

在 v0.39.0 开发阶段，两组测试构建使用同一张卡和同一份 48 MiB Wave 配方，各记录一次从菜单确认后的成功载入。v0.38.0 支持 Y3D2，这项测试从已有域 0 双缓冲的构建开始。

| 测量项 | 域 0 双缓冲 | 加入主侧成组解包 |
| --- | ---: | ---: |
| 整表载入 | 2,947.5 ms | 2,719.1 ms |
| 读卡 | 1,086.3 ms | 1,173.5 ms |
| 核间搬运 | 338.5 ms | 361.1 ms |
| 等待副侧接收槽 | 0.7 ms | 1.0 ms |
| 主侧展开与校验 | 1,750.9 ms | 1,409.2 ms |
| 副侧展开与校验 | 1,172.2 ms | 1,172.2 ms |
| 域 0 搬运块数 | 64 | 64 |
| CPU 复制块数 | 0 | 0 |

主侧成组解包使展开与校验耗时缩短 **341.7 ms（19.5%）**，整表载入缩短 **228.4 ms（7.7%）**。表中各阶段为累计耗时，流水线会让它们重叠。

## 预览和成片

取景顶部显示所选的 L 槽编号。从 v0.39.4 起，打开「照片拍摄菜单 → 3D LUT」调整以下设置。右侧显示当前值。

| 设置 | 用法 | 默认值 |
| --- | --- | --- |
| 取景预览 | 开启后在取景中近似预览所选风格和强度。关闭后，取景沿用所选的原厂基底，「中性」则用原厂「标准」取景。JPEG 仍按所选基底和强度套色。 | ON |
| 基础照片风格 | 选择 28 种原厂优化校准之一，或用列表末尾的「中性」沿用 v0.39.0–v0.39.3 的曲线。原厂的「自然」和扩展的「中性」是两个独立选项。 | 标准 |
| 强度 | 0% 到 100%，每 10% 一档。0% 只保留基础照片风格，100% 应用完整 LUT。 | 100% |

同一个 L 槽更换基础照片风格时，相机会保留已加载的 Y3D4 缓存，待新风格就绪后继续套色。「基础照片风格」与「强度」右侧的原厂滑块会随翻页移动。

![Z 7II 的 3D LUT 菜单，显示取景预览、基础照片风格和强度 / 3D LUT menu with all three settings](images/3d-lut/lut-settings.png)

<p>
<img src="images/3d-lut/base-picture-control.png" alt="基础照片风格列表的原厂滚动条 / Stock scrollbar in the Base Picture Control list" width="350">
<img src="images/3d-lut/lut-strength.png" alt="强度列表末页的原厂滚动条 / Stock scrollbar on the last page of the Strength list" width="350">
</p>

设置保存在加载卡的[配置目录](quick-start.md#配置目录)。取景预览、基础照片风格和强度分别使用 `LUTVIEW.CFG`、`LUTBASE.CFG` 和 `LUTSTR.CFG`，已有的取景预览设置会继续生效。

- 选择扩展的「中性」时，取景预览与 JPEG 共用这套曲线。中间调按约 +⅔ EV 的渲染增益拟合 sRGB 灰阶，高光逐渐收敛，快门、光圈和 ISO 沿用相机曝光设置。
- `.LUT` 是取景 ISP 的近似预览。强烈的局部色相变化和非单调曲线可能有明显偏差，建议用实拍 JPEG 判断效果。无需逐个拍色卡。
- `.Y3D` 保存 256³ 个 8 位 YCbCr 输入对应的结果。双 EXPEED 6 在静态 JPEG 编码前分块查表。无损压缩针对已量化的查表数据，JPEG 编码本身仍有损。高分辨率照片需要额外处理时间。
- 该功能面向照片 JPEG，拍摄 RAW + JPEG 时请用 JPEG 对照。不会把 LUT 烘焙进 NEF 原始像素，也不用于视频。
- 选择记录保存在加载卡的 `EXTENSIONS/COLORDEV.CFG` 和 `EXTENSIONS/LUT3D.CFG`。[NP3 的 B 槽](flexible-color.md)继续使用 `CUSTOMPC/`，L 槽只扫描根目录下的 `LUT/`。

## 遇到问题

- 用 v0.44.0 从 SD 冷启动后，可在第一次打开的优化校准卡片页等待后台初始化完成，再左右翻页。仍看不到 L 槽时，请检查宿主版本和配套的主、副模块，并确认加载卡根目录的 `LUT/` 文件夹中同时有同名的 `.LUT` 和 `.Y3D` 文件。
- 确认后退回原选择时，等相机处理完成再试。两个文件必须来自同一次转换，混搭或损坏会导致校验失败。
- 出现「未能加载 Y3D4」时，请确认主、副模块来自同一版本，等写卡完成后重新选择。Y3D4 需要两侧都有足够的图像池空间，无法在内存不足时回退到压缩表。拍摄时若副侧完整表不可用，该张 JPEG 会跳过查表。[转换器源码及构建](../tools/cube_to_lut/README.md)

## 技术实现与致谢

感谢 [Wonder Lantern Z30](https://github.com/WonderLantern/wonder-lantern-z30) 的开发者和参与实测的社区成员。以下研究帮助我们确定了 Z 7II 的处理方式。

- **取景与直出**。我们参考了 Z30 的 [Direct-ISP 和 64 MiB 预展开查表方案](https://github.com/WonderLantern/wonder-lantern-z30/blob/c347ad5acc3755b210b30b2067a0dbfc4fdee95f/README.md#L72)。Z 7II 从同一份 Cube 生成两份数据，取景时用 ISP 近似预览，拍照时在 JPEG 编码前执行完整的 256³ 查表。
- **分块查表**。我们沿用了 Z30 的 [128 × 8 像素分块方式](https://github.com/WonderLantern/wonder-lantern-z30/commit/7bfa428429871ae38fefdc82116c561d746ddf41)，让相邻行的像素尽量复用缓存。处理 NV16 格式的亮度和色度数据时，也参考了 [Issue #82 中关于 ARM 指令和访存开销的讨论](https://github.com/WonderLantern/wonder-lantern-z30/issues/82)。
- **原地处理**。参考 Z30 的 [WBWA 缓存映射研究](https://github.com/WonderLantern/wonder-lantern-z30/blob/c347ad5acc3755b210b30b2067a0dbfc4fdee95f/src/z30_extensions/features/photo/pipeline.py#L260-L349)，v0.39.0 在核验映射后[临时建立缓存窗口](../extensions/plugins/live_lut/jpeg_wbwa.h)，由编码任务处理原图，完成后恢复映射。

### 针对 Z 7II 的性能优化

- [转换器](../tools/cube_to_lut/src/fit.rs)按 32 个连续亮度值进行差分编码。Y3D2 表数据为 5.125 MiB，Y3D3 复用 8 字节子序列，最多 8.625 MiB。切换压缩配方时，主 E6 复用固定缓冲，校验或保存失败时可从副 E6 恢复旧表。
- 两侧按需借用图像池，各自预展开 64 MiB 完整表，主 E6 两核分担预热。退出 L 槽后归还借用的缓冲。Y3D2 和 Y3D3 无法取得完整表时使用无损压缩查表。
- **双 EXPEED 6 四核协作**。[副 E6 的 JPEG 任务](../extensions/plugins/live_lut/still_jpeg.c)按空闲情况把图像分块交给本地辅助核和[主 E6 的两个工作任务](../extensions/plugins/live_lut/full_master.c)。辅助核使用双缓冲，处理当前块时可以排入下一块。只有 JPEG 任务负责将结果写回原图。
- [双通道 DMA](../extensions/plugins/live_lut/jpeg_dma.h)分别搬运亮度与色度。编码任务在等待前处理不重叠的行，主 E6 可提前处理内嵌图。对齐的完整表路径使用 Thumb-2 四像素循环。

## English

With host `1.70-r5`, install matching main and secondary modules from the same release on the same card. Existing matching `.LUT` and `.Y3D` pairs still load. Choose Neutral and 100% strength to retain the rendering used in v0.39.0–v0.39.3. [Quick Start](quick-start.md#english)

1. Open the [Windows x64 converter](../releases/cube-to-lut.exe) and select an SDR 3D Cube of size 2–65 suitable for sRGB photos. Use 1–19 ASCII letters, digits, spaces, hyphens or underscores for the name.
2. Click **生成 .LUT + .Y3D**. Conversion uses 100% strength. Copy the pair to `LUT/` at the root of the module card and power-cycle the camera.
3. Choose L01–L16 under **Photo i → Set Picture Control**. Starting with v0.39.2, you can also use **MENU → Photo Shooting Menu → Set Picture Control**. The parent menu shows the active L-slot number, and reopening the list highlights that slot. Slots follow filename order. Compressed tables warm up in the background. Wait for the Y3D4 loading message to clear and live view to return before shooting. Select a Nikon Picture Control or B slot in **Set Picture Control** to exit the L slot. [View the Y3D4 loading screenshot](images/3d-lut/loading-y3d4.png).

Starting with v0.39.3, selecting an L slot switches continuous release to single frame (S). The self-timer keeps its delay and takes one shot per press. After you select a Nikon Picture Control or a B slot, the camera restores the previous continuous release setting (low, high, or high extended) and c2 self-timer shot count when shooting is idle. The module card stores pending settings in `LUTTIMER.CFG` for recovery after a restart.

All three formats use the `.Y3D` extension and preserve every quantized lookup entry. The converter tries Y3D2 (5.125 MiB), then Y3D3 (up to 8.625 MiB), then uncompressed Y3D4 (48 MiB). Y3D4 loads in 64 chunks of 768 KiB. Double buffering overlaps card reads, transfers that prefer domain 0, and unpacking. Each EXPEED 6 verifies the data and expands three-byte entries into a 64 MiB aligned table. The main processor unpacks four entries at a time. The menu may pause during loading. Leave the camera on and the card in place.

Starting with v0.41.0, enabling [film grain](film-simulation.md#english) alongside a LUT applies the LUT first, adds grain, and displays **3D LUT + Film simulation...**.

After you take a photo, **Applying 3D LUT...** appears in the center of the display while the camera applies the lookup to the JPEG. The message clears automatically. Encoding and writing may continue, so wait for the card access lamp to go out before removing the card. [View the camera screenshot](images/3d-lut/applying.png).

With the extension’s Neutral base selected, the ISP preview and JPEG use the same neutral curve. The sRGB gray response targets about +⅔ EV of rendering gain through the midtones and rolls off in the highlights. The camera keeps its shutter speed, aperture, and ISO settings.

The ISP preview uses the calibrated `.LUT` approximation. Strong color changes may look different in the final JPEG. The two EXPEED 6 processors use the `.Y3D` lookup for all 256³ 8-bit YCbCr inputs before JPEG encoding. The quantized table is compressed losslessly. JPEG encoding remains lossy. Processing takes extra time. NEF sensor data and video are unaffected.

### v0.38.0 and v0.39.0 compared

| Area | v0.38.0 | v0.39.0 |
| --- | --- | --- |
| L-slot rendering | Based on Nikon Standard | Retains the Standard base color matrix and uses a neutral base with shared sRGB gray calibration for live view and JPEGs |
| Converter | Adjustable strength, Y3D2 output (about 5.125 MiB) | Uses the recipe at 100% strength and tries Y3D2, Y3D3 (up to 8.625 MiB), then Y3D4 (48 MiB). All quantized entries are preserved when the compressed dictionaries fill |
| JPEG lookup | Tiled lookup on both E6s with dual-channel DMA writeback for luma and chroma | Pre-expands a 64 MiB table on each E6 when space permits, with four-core tile scheduling, in-place cached processing where possible, and early embedded-image processing |
| Loading and switching large recipes | Loads the compressed Y3D2 table | Warms compressed tables in the background. Y3D4 uses double buffering, preferred domain 0 transfers and batched main-side unpacking. Fixes an issue where switching large recipes could leave the previous LUT active |
| FX JPEG Large grading reference | 1.396 s average (2 shots) | 0.965 s average (4 shots, Y3D2/Y3D3) |

Both JPEG measurements used a Z 7II on host 1.70-r5 at 8256 × 5504. They cover setup and LUT processing for the main and embedded images, excluding background preparation, JPEG encoding and card writes. The earlier figure averages the two R16 development measurements published in the v0.38.0 manual, 1.405 s and 1.387 s. The recipes and shooting conditions varied between the two sets.

### Full-resolution JPEG processing time

Four pre-release Y3D2 and Y3D3 FX JPEG L shots (8256 × 5504) on a Z 7II with host 1.70-r5 averaged **0.965 s** for setup and grading of the main and embedded images. Background preparation, JPEG encoding and card writes are excluded. Actual times vary with scene, size, available memory and system load.

| Recipe | LUT processing | Mean ΔE00 |
|---|---:|---:|
| Neutral identity | 960 ms | — |
| Kodak Portra 400 | 965 ms | 0.303 |
| Kodak Gold 200 | 978 ms | 0.287 |
| Teal Orange | 957 ms | 0.286 |

We applied the original Cubes on a computer to median RGB samples from a matching Neutral JPEG. We compared those results in Lab with the in-camera JPEGs, assuming sRGB. Across 120 patches per color recipe, mean ΔE00 was **0.292**, with 355 of 360 patches below 1. This measures recipe agreement in this scene, including shot variation and JPEG quantization. It does not measure absolute camera or display accuracy.

In a separate camera test, Y3D4 verification and grading succeeded on two Portra shots and one Wave shot. All 16,777,216 Portra entries matched after decoding Y3D3 and Y3D4. That test did not measure Y3D4 loading or grading times.

### Y3D4 load-time comparison

During v0.39.0 development, each test build completed one measured menu load using the same card and the same 48 MiB Wave recipe. The baseline build already used domain 0 double buffering. Y3D4 was introduced after v0.38.0.

| Measurement | Domain 0 double buffering | With batched main-side unpacking |
| --- | ---: | ---: |
| Total load | 2,947.5 ms | 2,719.1 ms |
| Card reads | 1,086.3 ms | 1,173.5 ms |
| Inter-processor transfer | 338.5 ms | 361.1 ms |
| Wait for secondary receive slot | 0.7 ms | 1.0 ms |
| Main-side unpacking and verification | 1,750.9 ms | 1,409.2 ms |
| Secondary-side unpacking and verification | 1,172.2 ms | 1,172.2 ms |
| Blocks transferred through domain 0 | 64 | 64 |
| Blocks copied by the CPU | 0 | 0 |

Batched main-side unpacking saved **341.7 ms (19.5%)** in unpacking and verification and **228.4 ms (7.7%)** in total load time. Stage times are cumulative and can overlap.

### 3D LUT settings

The active L-slot number appears at the top of live view. In v0.39.4, open **Photo Shooting Menu → 3D LUT** to adjust these settings. The right column shows the current values.

| Setting | What it controls | Default |
| --- | --- | --- |
| Live preview | Shows an approximate preview at the selected strength. With preview off, live view uses the selected Nikon base or Nikon Standard for the extension’s Neutral base. JPEGs still use the selected base and strength. | On |
| Base Picture Control | Choose one of 28 built-in Nikon Picture Controls, or choose the extension’s Neutral curve at the bottom of the list for the v0.39.0–v0.39.3 rendering. | Standard |
| Strength | Choose 0%–100% in 10% steps. At 0%, the JPEG uses the selected base alone. At 100%, it uses the full LUT effect. | 100% |

Changing the base on the same L slot retains the loaded Y3D4 table in memory and resumes grading when the new base is ready. The Base Picture Control and Strength lists have stock scrollbars that show the current page. [Camera screenshots](#预览和成片)

The [settings folder](quick-start.md#settings-folder) on the module card stores these settings in `LUTVIEW.CFG`, `LUTBASE.CFG`, and `LUTSTR.CFG`. The existing Live preview setting carries over.

### Troubleshooting

With v0.44.0, you can wait for background initialization in the first Picture Control carousel opened after a cold boot from SD. If L slots are still missing, check the host version and both modules. Make sure the `LUT/` folder on the module card contains a `.LUT` and a `.Y3D` with the same base name. If selection fails, wait for processing to finish and verify both files came from the same export. If Y3D4 loading fails, check that both modules come from the same release, wait for card activity to stop and select the recipe again. Both image pools need enough free space. If the secondary table becomes unavailable at capture time, that JPEG skips grading. [NP3 B slots](flexible-color.md#english) still use `CUSTOMPC/`.

### Implementation and acknowledgements

We thank the [Wonder Lantern Z30](https://github.com/WonderLantern/wonder-lantern-z30) developers and community testers for sharing their research and measurements.

- **Preview and JPEG output.** We drew on the Z30's [Direct-ISP and 64 MiB precomputed lookup approaches](https://github.com/WonderLantern/wonder-lantern-z30/blob/c347ad5acc3755b210b30b2067a0dbfc4fdee95f/README.md#L72). The Z 7II uses two files from one Cube, one for an approximate ISP preview and the other for a full 256³ lookup before JPEG encoding.
- **Tiled lookup.** We adopted the Z30's [128 × 8 pixel tiles](https://github.com/WonderLantern/wonder-lantern-z30/commit/7bfa428429871ae38fefdc82116c561d746ddf41) to reuse cached data across neighboring rows. The [discussion of ARM instructions and memory traffic in Issue #82](https://github.com/WonderLantern/wonder-lantern-z30/issues/82) also informed our work on NV16 luma and chroma processing.
- **In-place processing.** Following the Z30’s [WBWA research](https://github.com/WonderLantern/wonder-lantern-z30/blob/c347ad5acc3755b210b30b2067a0dbfc4fdee95f/src/z30_extensions/features/photo/pipeline.py#L260-L349), the JPEG task [checks and temporarily maps image memory](../extensions/plugins/live_lut/jpeg_wbwa.h) and restores the mappings after grading.

#### Z 7II performance optimizations

- The [converter](../tools/cube_to_lut/src/fit.rs) encodes deltas for blocks of 32 luma values. Y3D2 uses 5.125 MiB. Y3D3 shares eight-byte sequences and uses up to 8.625 MiB. For compressed recipes the main E6 reuses a fixed buffer and can restore the previous table from the secondary E6 if validation or saving fails.
- Each E6 can borrow space from its image pool for a 64 MiB table. Both main E6 cores share preparation. Leaving L mode releases borrowed buffers. Only Y3D2 and Y3D3 can fall back to compressed lookup when a full table is unavailable.
- **Four cores across two EXPEED 6 processors.** The [secondary E6 JPEG task](../extensions/plugins/live_lut/still_jpeg.c) distributes tiles to a local helper and [two workers on the main E6](../extensions/plugins/live_lut/full_master.c) as they become available. Double buffering lets the helper queue a second tile while processing the first. Only the JPEG task writes results back to the original image.
- [Dual-channel DMA](../extensions/plugins/live_lut/jpeg_dma.h) moves luma and chroma while the JPEG task grades independent rows. Main E6 workers can process embedded previews early. The aligned direct lookup processes four pixels at a time in Thumb-2.

## 版本更新 / Version history

### v0.44.0

- 修复从 SD 冷启动后，首次在照片 i 菜单中按 **OK** 打开「设定优化校准」时可能看不到 L 槽的问题。后台初始化可在卡片页内完成，随后可直接用左右键翻到 L 槽。已通过 Z 7 II 实机验证。
- Fixed missing L slots when opening **Set Picture Control** with **OK** from the photo i menu for the first time after a cold boot from SD. Background initialization can finish while the carousel is open, and the left and right controls can then reach the L slots. Verified on a Z 7 II.

### v0.39.4

- 新增「照片拍摄菜单 → 3D LUT」设置页，可调整取景预览、基础照片风格和强度。基础照片风格默认「标准」，强度默认 100%。
- Added **Photo Shooting Menu → 3D LUT** with Live preview, Base Picture Control, and Strength. The defaults are Standard and 100% strength.
- 已在 Z 7II 实机验证两个子页的原厂滚动条，以及同一 L 槽更换基础风格时保留 Y3D4 缓存。 [实机菜单截图](#预览和成片)
- Verified both stock scrollbars and Y3D4 cache retention during same-slot base changes on a Z 7II. [Camera screenshots](#预览和成片)

### v0.39.3

- 照片 3D LUT 启用时限制为单张，自拍每次拍一张。退出 L 槽后恢复原来的连拍档位和 c2 自拍张数。已通过 Z 7 II 实机验证。
- Photo 3D LUTs limit shooting to one frame per press, including in self-timer mode. Leaving the L slot restores the previous continuous release setting and c2 self-timer shot count. Verified on a Z 7 II.

### v0.39.2

- 实体 MENU 的「照片拍摄菜单 → 设定优化校准」增加 B/L 槽。父菜单显示已确认的槽号，再次进入列表时自动滚动到该槽。已通过 Z 7II 实机验证。
- The Photo Shooting Menu’s **Set Picture Control** now lists B and L slots. The parent menu shows the confirmed slot number, and reopening the list scrolls to that slot. Verified on a Z 7II.

![Z 7II 照片拍摄菜单的设定优化校准列表，显示 B-13 并高亮 L01 Acros / Set Picture Control with B-13 visible and L01 Acros highlighted](images/3d-lut/picture-control-shooting-menu.png)

### v0.39.1

- 取景顶部显示实际 L 槽编号。照片拍摄菜单新增默认开启的「3D LUT 取景预览」。
- Photo live view shows the active L-slot number. The Photo Shooting Menu adds **3D LUT live preview**, enabled by default.

![3D LUT 实机取景显示 L01 / L01 in live view](images/3d-lut/l-slot-live-view.png)

![照片拍摄菜单的 3D LUT 取景预览显示 ON / 3D LUT live preview enabled](images/3d-lut/live-preview-menu.png)

### v0.39.0

- L01–L16 改用中性基底，取景预览与 JPEG 共用 sRGB 灰阶标定。改进双 E6 四核分块处理，修复了连续切换大型 LUT 后仍套用上一配方的问题。
- L01–L16 now use a neutral base with shared sRGB gray calibration for live view and JPEGs. Photo grading uses improved tile scheduling across four cores on the two EXPEED 6 processors. Fixed an issue where switching between large LUTs could leave the previous LUT active.
- Windows 转换器固定使用 100% 强度，新增 Y3D3 无损压缩。两种压缩格式都超出容量时，自动输出 48 MiB 的 Y3D4 未压缩表。
- The Windows converter now applies LUTs at 100% strength and supports lossless Y3D3 compression. If neither compressed format fits, it writes a 48 MiB uncompressed Y3D4 table.

### v0.38.0

- 首次支持照片 3D LUT。在「设定优化校准」中选择 L01–L16，以「标准」为基础预览，拍摄时在 JPEG 编码前执行完整的 256³ 查表。
- Added photo 3D LUTs. Select L01–L16 in Set Picture Control for a preview based on Standard. The camera applies the full 256³ lookup table before JPEG encoding.
