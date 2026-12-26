# 取景区域

**照片拍摄菜单 → 取景区域**为后屏（LCD）和电子取景器（EVF）的照片实时取景提供居中遮幅。

- **取景区域**可以选择 **原厂**（默认），或 **1:1、5:4、4:3、16:9、2:1、2.39:1、65:24 XPAN**。选择「原厂」时，右侧状态显示 `3:2`，实际取景沿用原厂「选择影像区域」。
- **图片裁切**从 v0.42.0 起提供。默认 **OFF**，画幅只用于取景遮幅。设为 **ON** 时，JPEG 主图按取景画幅裁切，NEF 保留原始 RAW 像素并写入可重置的 XMP 裁切框。Lightroom 可套用或重置此裁切。
- 从 v0.45.0 起，开启「图片裁切」时，JPG 和 NEF 的内嵌缩略图、小预览和大预览也采用相同的居中裁切。机内回放使用裁后的预览。缩略图沿用 160 × 120 画布，裁后构图居中显示。

进入任一子菜单时会聚焦当前选项。按 OK 保存，右侧状态随之刷新。返回或取消时保留原设置。图片裁切适用于原厂 FX 或 16:9 影像区域下的 JPEG L、NEF L，需使用 `1.70-r5` 宿主及同一卡上的配对主、副模块。

画幅与开关分别保存为 `XPANVIEW.CFG` 和 `XPANCROP.CFG`，位于加载 `Z72APP.BIN` 的卡上的 `EXTENSIONS/`（exFAT）或 `Z72EXT/`（FAT32）。同一卡上已保存的画幅设置可继续使用。

## 实机截图

### 菜单 / Menus

设置页截图中，「取景区域」为原厂 `3:2`，「图片裁切」已手动开启。 The settings screenshot shows Nikon's original `3:2` framing with Image crop enabled.

| 照片拍摄菜单 / Photo Shooting Menu | 取景区域设置 / Viewfinder area settings |
| --- | --- |
| <img src="images/viewfinder-area/shooting-menu-v0420.png" alt="照片拍摄菜单中的取景区域 / Viewfinder area highlighted in the Photo Shooting Menu" width="350"> | <img src="images/viewfinder-area/crop-settings.png" alt="取景区域显示 3:2，图片裁切显示 ON / Viewfinder area reads 3:2 and Image crop is set to ON" width="350"> |

**取景区域选项 / Viewfinder area options**

<img src="images/viewfinder-area/ratio-menu-v0420.png" alt="取景区域的原厂选项及七种画幅 / Viewfinder area list with Original selected and seven ratios" width="350">

### 取景画幅 / Framing ratios

| 画幅 / Ratio | 画幅 / Ratio |
| --- | --- |
| **1:1**<br><img src="images/viewfinder-area/1-1.png" alt="1:1 正方形取景遮幅 / 1:1 square framing mask" width="350"> | **5:4**<br><img src="images/viewfinder-area/5-4.png" alt="5:4 取景遮幅 / 5:4 framing mask" width="350"> |
| **4:3**<br><img src="images/viewfinder-area/4-3.png" alt="4:3 取景遮幅 / 4:3 framing mask" width="350"> | **16:9**<br><img src="images/viewfinder-area/16-9.png" alt="16:9 取景遮幅 / 16:9 framing mask" width="350"> |
| **2:1**<br><img src="images/viewfinder-area/2-1.png" alt="2:1 取景遮幅 / 2:1 framing mask" width="350"> | **2.39:1**<br><img src="images/viewfinder-area/2-39-1.png" alt="2.39:1 取景遮幅 / 2.39:1 framing mask" width="350"> |

**65:24 XPAN**

<img src="images/viewfinder-area/65-24-xpan.png" alt="65:24 XPAN 取景遮幅 / 65:24 XPAN framing mask" width="700">

## English

**Photo Shooting Menu → Viewfinder area** adds a centered framing mask to photo live view on the rear monitor and EVF.

- **Viewfinder area** offers **Original** (default), **1:1, 5:4, 4:3, 16:9, 2:1, 2.39:1, and 65:24 XPAN**. The right-hand value reads `3:2` for Original, and Nikon's **Choose image area** governs the framing.
- **Image crop** was added in v0.42.0 and defaults to **OFF**, limiting the framing mask to live view. With the switch **ON**, the main JPEG matches the selected framing. The NEF retains the original RAW pixels and carries a reversible XMP crop that Lightroom can apply or reset.
- Starting in v0.45.0, **Image crop** also applies the same centered crop to thumbnails and both embedded previews in JPG and NEF files. Camera playback uses the cropped previews. Thumbnails center the cropped image on the standard 160 × 120 canvas.

Each submenu opens on the saved selection. Press OK to save and refresh the value. Back and Cancel keep the previous selection. Image crop supports JPEG Large and NEF Large with Nikon FX or 16:9 image area. It requires host firmware `1.70-r5` and matching main and companion modules on the same card.

The framing selection and switch are saved in `XPANVIEW.CFG` and `XPANCROP.CFG` on the card that loaded `Z72APP.BIN`, under `EXTENSIONS/` on exFAT or `Z72EXT/` on FAT32. Existing framing settings on that card carry over.

See the [camera screenshots](#实机截图).
