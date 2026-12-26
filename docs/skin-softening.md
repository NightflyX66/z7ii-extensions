# 皮肤柔和 / Skin softening

[简体中文](#简体中文) · [English](#english)

## 简体中文

v0.45.0 在「照片拍摄菜单 → 皮肤柔和」提供关闭、低、标准、高四档，默认关闭。适用于横拍 FX 3:2 L 的 JPEG 主图，包括 NEF+JPEG 中的独立 JPG。使用 `1.70-r5` 宿主，并按安装说明复制同一包的主、副模块。 [安装说明](quick-start.md#复制模块)

相机会根据本次曝光的有效人脸框对脸部皮肤做局部柔化，每张最多处理三个脸框。主、副 E6 都能在各自编码 JPEG 主图前处理，普通连拍可以继续使用。缺少可用的同张脸框时，该张直接编码。多人脸或较大的脸部区域会增加耗时。

档位保存在加载卡的 `EXTENSIONS/SKINSFT.CFG`。FAT32 卡使用 `Z72EXT/SKINSFT.CFG`。可从「设定菜单 → 导出日志」查看主、副 E6 的磨皮用时和跳过统计。日志中 `filter_us` 以微秒计，覆盖滤镜处理与缓存同步。

Z 7 II 实拍中，标准档以约 5 张／秒连拍 12 张，主 E6 处理 5 张，副 E6 处理 7 张，全部生效。这组样片每张有一至三张脸，滤镜用时为每张 0.125–0.611 秒。

## English

In v0.45.0, **Photo Shooting Menu → Skin softening** offers Off, Low, Standard, and High. It is off by default. It works on landscape FX 3:2 L JPEGs, including the separate JPEG in NEF+JPEG capture. Use host firmware `1.70-r5` and install the matching main and secondary modules from the same package. [Installation guide](quick-start.md#copy-the-module)

The camera softens skin within up to three valid face boxes from the current exposure. Either EXPEED 6 processor can apply the filter before encoding the main JPEG. Continuous release stays available. Frames without a usable face box go straight to encoding. Larger faces and multiple faces add processing time.

The setting is saved in `EXTENSIONS/SKINSFT.CFG` on the module card, or `Z72EXT/SKINSFT.CFG` on FAT32. Use **Setup Menu → Export log** to see timing and skip counts for each processor. The `filter_us` field measures filtering and cache synchronization in microseconds.

In a Z 7 II test at Standard, all 12 frames in a burst at about 5 fps received skin softening. The main EXPEED 6 processed five frames and the secondary processed seven. The frames contained one to three faces and took 0.125–0.611 seconds each to filter.
