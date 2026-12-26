# Open Gate 视频

Open Gate 在 Nikon Z 7II C 1.70 的 FX 视频模式下提供 **2058 × 1372、3:2** 的机内录像。**1372P** 图标右下角显示帧率，可选 **25、30、50**。30 档实际为 29.97 fps。

## 选择 1372P 档位

1. 切换到视频模式。在「视频拍摄菜单 → 选择影像区域」选 **FX**。
2. 关闭扩展里的 RAW 视频和视频慢门。这两项功能与 Open Gate 共用视频处理资源，切换前先退出当前录像。
3. 打开「视频拍摄菜单 → 画面尺寸／帧频」，在列表末尾选 **2058×1372；25p、30p 或 50p**。按 **OK** 确认，返回取景。

![画面尺寸／帧频菜单中，1372P 25 紧接在原厂慢动作档位之后](images/movie-open-gate/frame-size-1372p-25.png)

![继续向下滚动，1372P 30 和 1372P 50 紧接在 25 档之后](images/movie-open-gate/frame-size-1372p-30-50.png)

下图为早期版本的视频拍摄菜单。

![视频拍摄菜单的画面尺寸／帧频显示 OG 25](images/movie-open-gate/video-menu.jpg)

也可在 i 菜单高亮「画面尺寸／帧频」，用指令拨盘选择所需的 **1372P** 档位后按 **OK**。打开 i 子页时，从最后一个原厂帧率向右进入 1372P 档位。重新进入页面会定位到当前档位。

## 取景与录制

后屏显示所选的 **1372P** 档位后，用机身录像键开始或停止录制。三个档位的高画质录像均支持[提升视频码率](movie-bitrate.md)。

档位保存在加载卡上的 `EXTENSIONS/OPENGATE.CFG`。开机进入兼容的视频取景后会恢复上次选择。要退出 Open Gate，在「画面尺寸／帧频」选择原厂档位。

### 50p 录制

v0.39.3 修复录制取景和成片的固定竖向错位。

![待机取景右上角显示 OG 25](images/movie-open-gate/live-view.jpg)

![录制中同时显示 REC、红框与 OG 25](images/movie-open-gate/recording.jpg)

## 机内回放

从 v0.39.3 起，相机可直接播放 **2058×1372** 的 **25p、29.97p 和 50p Open Gate MOV**，包括 48 kHz 双声道 PCM 音轨。**2058×1372 和 2070×1380 的 25p MP4** 可播放原有的 48 kHz 双声道 AAC 音轨。按回放键，选中影片，再按 **OK** 起播。播放中按 **X** 可调高音量。

缺少 Nikon 预览数据的影片会显示灰底 **OG 3:2** 封面。起播后显示影片画面，卡上的原文件保持原样。

## English

Open Gate adds in-camera **2058 × 1372, 3:2** recording in FX movie mode on the Nikon Z 7II C 1.70. The lower-right corner of the **1372P** icon shows **25, 30, or 50**. The 30 setting records at 29.97 fps.

1. Enter movie mode and select **FX** in the Movie Shooting Menu.
2. Stop recording and turn off RAW video and movie slow shutter before switching to Open Gate.
3. Under **Movie Shooting Menu → Frame size/frame rate**, choose 25p, 30p, or 50p from the 2058×1372 group at the end of the list.

In the **i** menu, highlight **Frame size and rate/Image quality**, turn the command dial to the desired **1372P** rate, and press **OK**. On its settings page, move right from the last stock frame rate to reach the 1372P choices. Reopening the page highlights the selected rate.

The module saves the choice in `EXTENSIONS/OPENGATE.CFG` on the card that loaded it and restores it when compatible movie live view starts. Use the movie-record button as usual once the 1372P icon appears. All three rates support the [bitrate boost](movie-bitrate.md#english) in high quality.

### Recording at 50p

v0.39.3 corrects stationary vertical seams in recording live view and the resulting video. The seams did not recur in the updated horizontal-pan tests. One R12 clip had three intermittent repeated frames, which did not recur in the follow-up recording. Neither R12 camera test had to wait for a free encoder slot. Wake-up on encoder buffer release was verified in firmware replay.

### In-camera playback

Starting with v0.39.3, the camera can play **2058×1372 Open Gate MOV files at 25p, 29.97p, and 50p**, including 48 kHz stereo PCM audio. It also plays **2058×1372 and 2070×1380 MP4 files at 25p** with 48 kHz stereo AAC audio. Press the playback button, select the movie, then press **OK**. Press **X** during playback to raise the volume.

Movies without Nikon preview data show a gray **OG 3:2** thumbnail. The recorded picture appears when playback starts. The original file on the card stays intact.

## 版本更新 / Version history

### v0.44.0

- 修复 Open Gate 待机和录像中按快门拍照时的花屏，以及待机拍照后退回同帧率 1080p 的问题。拍照后保留所选的 1372P 档位。照片为 1920×1080（16:9），录像保持 2058×1372（3:2）。已通过 Z 7 II 实机验证。
- Fixed corrupted photos taken in Open Gate standby and during recording. Taking a photo in standby now preserves the selected 1372P setting. Photos use 1920×1080 (16:9) while video remains at 2058×1372 (3:2). Verified on a Z 7 II.

### v0.39.3

- 修复 50p 录制时的固定竖向错位。主 Raster 忙时由副 Raster 搬运；编码缓冲按原厂归还通知回收。实机确认副 Raster 接手正常。
- Corrected stationary vertical seams during 50p recording. The secondary Raster takes over when the primary is busy. Encoder buffers are recycled on native completion notifications. Secondary Raster fallback was verified on a Z 7 II.
- 修复 Open Gate MOV 机内回放。已在 Z 7 II 实机验证 29.97p 和 50p 影片的画面与声音。
- Fixed in-camera playback of Open Gate MOV files. Video and audio playback at 29.97p and 50p were verified on a Z 7 II.

### v0.39.2

- 新增 30p（29.97 fps）和 50p。三个档位在主菜单中连续排列，i 菜单重新进入时定位当前档位。图标使用 **1372P**，右下角显示帧率。
- Added 30p (29.97 fps) and 50p. All three rates are grouped in the Movie Shooting Menu, and the i menu highlights the current rate when reopened. The **1372P** icon shows the frame rate in the lower-right corner.
- Known issue at 50p. Horizontal pans during recording can show vertical seams in both live view and the recorded file with the bitrate boost on or off.

### v0.36.0

- 修复开机进入视频取景或退出菜单后，Open Gate 偶尔退回 1080/25p 的问题。修复连续分段录制时从第二段起可能退出 OG 的问题。已通过 Z 7 II 实机验证。
- Fixed intermittent fallback to 1080/25p when entering movie live view after power-on or returning from a menu. Fixed a separate issue that could drop Open Gate from the second clip onward when recording consecutive clips. Both fixes were verified on a Z 7 II.

### v0.35.0

- 新增机内回放。已在 Z 7 II 上确认 2058×1372、25p 样片的画面和声音正常。
- Added in-camera playback. Video and audio from a 2058×1372, 25p sample were verified on a Z 7 II.

### v0.33.1

- 修复先启用波形图时，Open Gate 无法重读异常编码元数据的问题。两项功能现在使用独立的跳板。已在 Z 7II 实机验证两种启用顺序。[曝光图表](histogram-horizon.md#v0331)
- Fixed a conflict that could prevent Open Gate from retrying invalid encoder metadata reads when Waveform was enabled first. The two hooks now use separate branch islands. Both activation orders were verified on a Z 7II. [Exposure graph](histogram-horizon.md#v0331)

### v0.33.0

- 保留 FX 3:2 读出，MP4 直接输出 ISP 的 2058 × 1372、25p 有效画面，去除右侧 12 列和底部 8 行补边。
- 修复录制时取景和原片下方的横向色带，以及 H.264 输出异常导致的停录。Z 7 II 使用 C 1.70-r5 连续录制 36.72 秒，918 帧均可解码。
- 修复复制慢动作档位的原厂菜单事件表时遗漏结束标记的问题。
- Open Gate keeps the FX 3:2 readout and records the full 2058 × 1372 active ISP image at 25p, removing the 12 padded columns on the right and 8 padded rows at the bottom.
- Fixed horizontal banding during recording in live view and recorded footage, and a recording stop caused by invalid H.264 output metadata. A Z 7 II running C 1.70-r5 recorded 36.72 seconds, and all 918 frames decoded.
- Fixed missing menu event terminators when copying the stock slow-motion presets.

### v0.31.0

- 修复进出 i 菜单或主菜单时退回 1080/25 的问题。电子减震由开启切到关闭后仍可录制 2070 × 1380、25p。已通过 Z 7II 实机验证。
- Fixed Open Gate falling back to 1080/25 when opening or leaving the i menu or main menu. Turning off Electronic VR preserves 2070 × 1380 at 25p recording. Verified on a Z 7II.

### v0.30.0

- 修复通过 i 菜单和指令拨盘选择 Open Gate 时的确认和刷新，以及与风味灵活颜色共用回调的问题。
- Fixed confirmation and refresh when selecting Open Gate with the i menu or command dial, including a callback conflict with Flexible Color.

### v0.29.0

- 新增 FX 下 2070 × 1380、25p、3:2 机内录像，可从原厂「画面尺寸／帧频」菜单选择 **OG 25**。该版本的 i 菜单和指令拨盘选择存在已知问题。
- Added in-camera 2070 × 1380, 25p, 3:2 recording in FX mode as **OG 25** in the stock Frame size/frame rate menu. This release had known issues with i-menu and command-dial selection.
