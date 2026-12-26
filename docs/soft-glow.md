# 柔光 / Soft glow

简体中文 | [English](#english)

v0.42.0 在「照片拍摄菜单 → 柔光」新增独立的柔光设置。使用 `1.70-r5` 宿主，按[安装说明](quick-start.md#复制模块)复制完整卡载包。

| 设置 | 选项 |
| --- | --- |
| 模式 | **关闭**为默认。**黑柔**在高光边缘产生较收敛的光晕，保留较多暗部对比。**白柔**的光晕更宽，对中间调的影响更明显。 |
| 强度 | **弱／中／强**适用于两种模式，默认是**中**。切换模式或关闭柔光时会保留强度设置。 |

柔光用于 JPEG 主图，包括 NEF+JPEG 中的 JPEG。黑柔和白柔均可搭配原厂优化校准独立使用。组合拍摄时，JPEG 主图依次处理柔光、3D LUT 和胶片颗粒。 [胶片模拟](film-simulation.md)

从 v0.45.0 起，相机会将黑柔和白柔同步到新拍独立 JPG 的缩略图、小预览和大预览，包括 NEF+JPEG 中的 JPG。柔光半径按预览尺寸缩放。启用 3D LUT 时，副 E6 在预览套色后加柔光。

开启柔光时，相机会把连拍切为单张。自拍保留原来的倒计时，每次拍一张。关闭柔光、3D LUT 和胶片颗粒后，相机会在拍摄空闲时恢复原来的连拍档位和自拍张数。

模式和强度保存在加载模块的卡上，分别使用 `EXTENSIONS/FILMGLOW.CFG` 和 `EXTENSIONS/GLOWLV.CFG`。FAT32 卡使用 `Z72EXT/`。

## 实机截图 / Camera screenshots

| 照片拍摄菜单 / Photo Shooting Menu | 柔光设置 / Soft glow settings |
| --- | --- |
| <img src="images/soft-glow/shooting-menu.png" alt="照片拍摄菜单中的柔光，当前为 OFF / Soft glow set to OFF in the Photo Shooting Menu" width="350"> | <img src="images/soft-glow/settings.png" alt="柔光设置中的模式和强度 / Mode and Strength in Soft glow settings" width="350"> |

| 模式 / Mode | 强度 / Strength |
| --- | --- |
| <img src="images/soft-glow/mode.png" alt="关闭、黑柔和白柔选项 / Off, Black mist, and White mist options" width="350"> | <img src="images/soft-glow/strength.png" alt="弱、中、强选项，当前选中中 / Weak, Medium, and Strong options with Medium selected" width="350"> |

**拍摄处理提示 / Processing notice**

<img src="images/soft-glow/processing.png" alt="拍摄后屏幕显示柔光中 / Soft glow processing notice after capture" width="350">

## English

v0.42.0 adds a standalone **Soft glow** entry to the Photo Shooting Menu. Use host `1.70-r5` and follow the [installation guide](quick-start.md#copy-the-module) to copy the complete card package.

| Setting | Choices |
| --- | --- |
| **Mode** | **Off** is the default. **Black mist** gives highlights a more contained glow and retains more shadow contrast. **White mist** spreads the glow farther and lifts more midtones. |
| **Strength** | **Weak**, **Medium**, or **Strong** for either mode. The default is **Medium**. The camera retains this setting when you change modes or turn Soft glow off. |

Soft glow applies to the main JPEG in JPEG and NEF+JPEG shooting. Both modes work independently with stock Picture Controls. For the main JPEG, the camera applies Soft glow first, then the 3D LUT and film grain. [Film simulation](film-simulation.md#english)

Starting with v0.45.0, Black mist and White mist also appear in the thumbnail and both embedded previews of newly captured JPEGs, including the JPEG in NEF+JPEG capture. The glow radius scales with preview size. With a 3D LUT enabled, the second EXPEED 6 applies glow to previews after color grading.

Enabling Soft glow switches continuous release to single frame. The self-timer keeps its delay and takes one photo per countdown. Once Soft glow, 3D LUTs, and film grain are all off, the camera restores the previous continuous release speed and self-timer shot count when capture is idle.

The module saves mode and strength on its loading card in `EXTENSIONS/FILMGLOW.CFG` and `EXTENSIONS/GLOWLV.CFG`. FAT32 cards use `Z72EXT/`.

See the [camera screenshots](#实机截图--camera-screenshots).
