# 胶片模拟 / Film simulation

简体中文 | [English](#english)

v0.41.0 在「照片拍摄菜单 → 胶片模拟」加入胶片颗粒。使用 `1.70-r5` 宿主，按[安装说明](quick-start.md#复制模块)复制完整卡载包。

在「胶片颗粒」中选择 ON。使用原厂优化校准也能加颗粒，无需选择 L 槽。使用 JPEG 或 NEF+JPEG 拍摄时，颗粒加在 JPEG 主图上。开关默认关闭，三个档位保存在模块加载卡上。

从 v0.45.0 起，相机会将胶片颗粒同步到新拍独立 JPG 的缩略图、小预览和大预览，包括 NEF+JPEG 中的 JPG。相机按预览与主图的尺寸比例调整预览颗粒的粗细和强度，减少回放放大时的观感落差。

从 v0.42.0 起，开启胶片颗粒会把连拍切为单张。自拍保留原有延时，每次只拍一张。胶片颗粒、3D LUT 和[柔光](soft-glow.md)均停用后，相机在拍摄空闲时恢复原来的连拍档位和自拍张数。

| 参数 | 作用 | 默认 |
| --- | --- | --- |
| 颗粒强度 | 1–3 档，数值越大越明显 | 2 |
| 颗粒粗细 | 1–3 档，数值越大，颗粒的空间尺寸越大 | 1 |
| 中间调偏向 | 1 覆盖较宽的亮度范围，3 更集中在中间调 | 2 |

拍摄时，单独加颗粒显示「胶片模拟中...」。同时应用 3D LUT 时，先套色再加颗粒，显示「3D LUT + 胶片模拟中…」。两种效果都在 JPEG 压缩前处理。

## 实机截图

| 照片拍摄菜单 / Photo Shooting Menu | 胶片模拟设置 / Film simulation settings |
| --- | --- |
| <img src="images/film-simulation/shooting-menu.png" alt="胶片模拟菜单项，右侧显示 ON / Film simulation enabled in the Photo Shooting Menu" width="350"> | <img src="images/film-simulation/settings.png" alt="胶片颗粒开关、强度、粗细和中间调偏向 / Film grain switch, strength, coarseness, and mid-tone bias" width="350"> |

| 仅胶片模拟 / Film simulation only | 3D LUT + 胶片模拟 / 3D LUT + Film simulation |
| --- | --- |
| <img src="images/film-simulation/grain-processing.png" alt="拍摄时显示胶片模拟中 / Film simulation processing notice" width="350"> | <img src="images/film-simulation/lut-and-grain-processing.png" alt="拍摄时显示 3D LUT + 胶片模拟中 / Combined 3D LUT and film simulation notice" width="350"> |

## English

v0.41.0 adds **Film simulation** to the Photo Shooting Menu. Use host `1.70-r5` and follow the [installation guide](quick-start.md#copy-the-module) to copy the complete card package.

Set **Film grain** to ON. Grain works with stock Picture Controls and L slots. It applies to the main JPEG in JPEG or NEF+JPEG capture. Film grain is off by default. The module saves the three adjustments on its loading card.

Starting with v0.45.0, film grain also appears in the thumbnail and both embedded previews of newly captured JPEGs, including the JPEG in NEF+JPEG capture. The camera scales preview grain size and strength based on the preview and main image dimensions for a smoother transition when zooming in.

Starting in v0.42.0, turning on film grain switches continuous release to single frame. The self-timer keeps its delay and takes one photo per countdown. When film grain, 3D LUTs, and [Soft glow](soft-glow.md#english) are all off, the camera restores the previous continuous release speed and self-timer shot count once capture is idle.

| Setting | Effect | Default |
| --- | --- | --- |
| Grain strength | Levels 1–3 make grain progressively more visible | 2 |
| Coarseness | Levels 1–3 increase grain size | 1 |
| Mid-tone bias | Level 1 spreads grain across more tones and level 3 concentrates it in the midtones | 2 |

The camera displays **Film simulation...** for grain alone and **3D LUT + Film simulation...** when both effects run. The camera applies the LUT first, adds grain, and then compresses the JPEG.

See the [camera screenshots](#实机截图).
