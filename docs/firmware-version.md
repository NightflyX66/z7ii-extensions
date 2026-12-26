# 自定义固件版本 / Custom firmware version

在 Nikon Z 7II 的「设定菜单 → 自定义固件版本」查看模块版本和已安装的宿主固件版本。模块版本显示在第一行。使用 `1.70-r4` 或 `1.70-r5` 时，下一行的 `BIN: SD` 或 `BIN: CFB` 表示本次实际加载模块的卡。从 v0.33.2 起，这张卡的[配置目录](quick-start.md#配置目录)在 FAT32 上为 `Z72EXT/`，在 exFAT 上为 `EXTENSIONS/`。

Open **Setup Menu → Custom firmware version** on the Nikon Z 7II to see the module version and installed host firmware revision. On `1.70-r4` or `1.70-r5`, `BIN: SD` or `BIN: CFB` on the second line identifies the module card. Starting with v0.33.2, the [settings folder](quick-start.md#settings-folder) on that card is `Z72EXT/` for FAT32 and `EXTENSIONS/` for exFAT.

![相机显示 SD 模块版本和宿主固件版本 / Camera menu showing the SD module version and host firmware revision](images/host-firmware-version.jpg)

## 副 E6 按请求唤醒 / Second EXPEED 6 on-demand wake

从 v0.42.0 起，使用 `1.70-r5` 和同一卡上的配对主、副模块时，副 E6 的共享任务在空闲时等待请求。鸟类、飞机、车辆 AF、增强人脸识别、增强动物识别和照片 3D LUT 共用这条唤醒路径。更新当前组合时请按[安装说明](quick-start.md#复制模块)同步替换四个 BIN。Z 7 II 实机已验证自动待机恢复后的首次鸟类 AF 和 JPEG 3D LUT 出片。

Starting with v0.42.0, the second EXPEED 6's shared worker waits for requests when idle on host `1.70-r5` with matching modules on the same card. Bird, Aircraft, and Vehicle AF, Enhanced face detection, Enhanced animal detection, and photo 3D LUTs share this wake path. When updating the current package, follow the [installation guide](quick-start.md#copy-the-module) to copy all four BIN files together. Testing on a Z 7 II verified Bird AF on the first AF-ON press after standby and JPEG capture with a 3D LUT.

## 导出日志 / Export log

在设定菜单「自定义固件版本」下方选择「导出日志」。右侧显示保存结果。每次成功导出会在同一配置目录中新建一份 `Z72DGnnn.LOG`，其中包括版本、启动计时、对焦框和录像等诊断信息。

In the Setup Menu, select **Export log** below **Custom firmware version**. The result appears on the right. Each successful export creates a new `Z72DGnnn.LOG` in the same settings folder on the module card with version, startup timing, focus-area box diagnostics, and movie diagnostics.

在此分支中，模块启动时会扫描一次主配置目录，跳过不存在的 CFG 和 BAK 文件。若无法可靠地读取目录，则按原方式逐个尝试打开文件。`startup_cfg_ms` 是配置读取总耗时（包括扫描），其中 `startup_cfg_user_ms` 包括 U 档目录检查、读取和缓存生成。`startup_cfg_skipped` 只统计主目录中省去的文件打开次数。`startup_u_cached` 和 `startup_u_built` 分别标记读取和新建缓存的 U 档。U1、U2、U3 对应 1、2、4，多个档位的数值相加。

On this branch the module scans the top-level settings folder once at startup. When neither a CFG nor a BAK is listed for a setting, it can skip both opens. If the scan fails or the listing is ambiguous, the module tries the files as usual. `startup_cfg_ms` measures settings loading including directory scans. `startup_cfg_user_ms` is the part spent scanning, reading and building [U-mode summaries](user-settings.md#u-mode-startup-cache-on-this-branch). `startup_cfg_skipped` counts only top-level file opens avoided. These timings cover only part of the interval before the shooting display is ready.

`startup_u_cached` reports the slots loaded from a summary. `startup_u_built` reports the slots whose summaries were created or rebuilt. Add 1 for U1, 2 for U2 and 4 for U3. With U1 and U2 saved, the first startup should report 0 and 3. An unchanged restart should report 3 and 0. Both values can be zero if the card has no saved slots or the module used the original files without creating a summary.

v0.45.0 的[机内合成](pixel-shift.md#机内合成)仅在内存中保留最近一次任务的统计。若要保存，请在待机或下一次合成前手动导出。查看 `[pixel_merge]` 中的 `format`（格式）、`frames`（张数）、`elapsed_ms`（总耗时，毫秒）、`result`（结果）和 `output_path`（输出路径）。合成结束不会自动生成日志。

In v0.45.0, [in-camera merge](pixel-shift.md#in-camera-merge) keeps the latest statistics in memory. To save them, export manually before standby or the next merge. The `[pixel_merge]` section includes the format, frame count, elapsed time in milliseconds, result and output path. Finishing a merge does not create a log automatically.

从 v0.39.0 起，导出时还会检查两颗 EXPEED 6 已保存的异常记录。若相机无响应，请在重新开机后尽早导出。当前组合使用 `1.70-r5`，主、副模块从同一卡加载，副模块在启动时读取记录。 [标准包安装](quick-start.md#复制模块)

Starting with v0.39.0, **Export log** also checks for saved crash reports from both EXPEED 6 processors. If the camera freezes, export as soon as you can after restarting. The current package runs on `1.70-r5` and loads both modules from the same card. The second processor reads its report at startup. [Standard package installation](quick-start.md#copy-the-module)

查看 `Z72DGnnn.LOG` 末尾的 `[exception]`。Check the `[exception]` section at the end of `Z72DGnnn.LOG`.

| 字段 / Field | 同编号附件 / Matching file |
| --- | --- |
| `master` | `EXMASnnn.LOG` |
| `slave` | `EXSLAnnn.LOG` |

| 状态 / Status | 含义 | Meaning |
| --- | --- | --- |
| `present` | 已保存同编号附件 | A matching report was exported |
| `none` | 未检测到异常记录 | No report detected |
| `incomplete` | 记录不完整 | Partial crash report |
| `unavailable` | 无法读取副侧快照，请检查宿主及配对模块 | Second processor snapshot unavailable. Check the host and module pair |

从 v0.43.0 起，若不完整记录中有可读前缀，导出会将其保存为同编号附件。常规日志的 `master_partial_bytes` 或 `slave_partial_bytes` 记录附件的字节数。

Starting with v0.43.0, the readable prefix of an incomplete report is saved as a matching attachment when available. The main log records its size in `master_partial_bytes` or `slave_partial_bytes`.

导出不会清除记录。部分故障来不及保存，新记录也可能覆盖旧记录。请核对附件中的 UTC 时间，保留同编号文件。日志可能包含设备信息和内存内容，公开分享前请检查。

Exporting leaves saved reports intact. Some failures leave no report, and a later crash can overwrite an earlier one. Check the UTC timestamp in each report and keep files with the same number together. Review logs for device information and memory contents before sharing them publicly.

从 v0.45.0 起，`[dynamic_area_af]` 记录[动态区域 AF](photo-af-area.md) 的状态。`medium_selected` 为 1 表示已选 M。`prepare_hook` 和 `select_hook` 均为 1 时，两处辅助测距处理已就绪。`medium_prepare_frames` 和 `medium_select_frames` 分别统计准备和筛选阶段扩大范围的次数，`medium_display_frames` 统计辅助点绘制次数。绘制次数不能说明合焦率。

Starting with v0.45.0, `[dynamic_area_af]` reports [Dynamic-area AF](photo-af-area.md#english) status. A value of 1 for `medium_selected` means M is selected. Both `prepare_hook` and `select_hook` read 1 when ready. `medium_prepare_frames` and `medium_select_frames` count range expansions during preparation and selection. `medium_display_frames` counts assist-dot draws and does not measure focus accuracy.

从 v0.33.1 起，`[wide_af_bitmap]` 记录[自定义宽区域 AF](custom-wide-area-af.md) 的取景框绘制情况。C1 和 C2 共用本次开机的峰值和计数。若出现彩线，请在关机前导出日志。

Starting with v0.33.1, `[wide_af_bitmap]` reports how [custom wide-area AF](custom-wide-area-af.md#english) boxes are drawn. The peaks and counts cover both C1 and C2 since power-on. If colored lines appear, export the log before turning the camera off.

| 字段 / Field | 含义 | Meaning |
| --- | --- | --- |
| `bitmap_hook` | 0 等待安装，1 已就绪，2 安装条件不匹配 | 0 pending, 1 ready, 2 installation mismatch |
| `lcd_peak_bytes`、`evf_peak_bytes` | 后屏和电子取景器各自的放大框位图峰值，单位为字节 | Largest enlarged bitmap in bytes for the monitor and viewfinder, respectively |
| `large_draws` | 位图超过单槽容量的绘制次数 | Draws that needed more than one buffer slot |
| `bank_switches` | 模块额外触发的缓冲换组次数 | Extra buffer bank switches requested by the module |
| `fallbacks` | 可用容量不足时改用原厂框尺寸的次数 | Draws that reverted to the stock box size because the enlarged bitmap did not fit |

`[movie_slow_shutter]` 记录慢门录像和封尾状态。按实际写入量判断容量时，`storage_budget_mib` 和 `storage_used_mib` 分别记录容量预算和已用量，单位为 MiB。The `[movie_slow_shutter]` section reports slow-shutter recording and finalization status. When byte-based capacity checks are active, `storage_budget_mib` and `storage_used_mib` report the byte budget and usage in MiB. [视频慢门 / Movie slow shutter](movie-slow-shutter.md)

从 v0.33.2 起，`[movie_slow_shutter]` 中的 `clip_number` 用于区分本次开机后的不同录制。排查 4K 片头异常时，请在每段停录后、下一段开录前导出日志，并保留对应的原始视频。`carried` 记录是否沿用了取景慢门，`first_period_us` 是首张画面输入时测得的传感器周期（微秒），`start_repeats` 是首次曝光额外编码的样本数。

Starting with v0.33.2, `clip_number` in `[movie_slow_shutter]` distinguishes takes since power-on. For 4K startup issues, export a log after each take and before starting the next one. Keep the matching original video. `carried` reports whether recording kept the live-view slow shutter speed. `first_period_us` gives the sensor period in microseconds at the first video input. `start_repeats` counts extra encoded samples of the first exposure.

从 v0.33.0 起，慢门日志也记录设置读取与保存、时序重试和慢门退出原因。慢门异常时，请停录后在关机前导出。如果相机已经重启，导出的日志会记录本次开机的设置恢复状态。

Starting with v0.33.0, the slow-shutter section also reports settings load and save results, timing retries, and why slow shutter disengaged. If slow shutter behaves unexpectedly, export the log after recording and before turning the camera off. After a restart, the log reports settings restoration for the current session.

`[video_bitrate]` 记录当前档位、Hook 状态，以及最近一次原厂录像初始化使用的码率目标。The `[video_bitrate]` section reports the current setting, hook status, and targets from the most recent stock recording setup. [提升视频码率 / Increase video bitrate](movie-bitrate.md)

`[flexible_color]` 记录配方数量、已选 B 槽编号，以及选择器和 f2 拨盘的接入状态。The `[flexible_color]` section reports the preset count, selected B slot, and selector and f2 dial hook status. [风味灵活颜色 / Flexible Color](flexible-color.md)

`[shoulder_countdown]` 的 `state` 记录肩屏长曝光倒计时是否成功启用。`active` 表示曝光回调已安装。 [肩屏长曝光倒计时](shoulder-countdown.md)

The `state` field in `[shoulder_countdown]` reports whether the exposure countdown initialized. `active` means the exposure callbacks are installed. [Control-panel exposure countdown](shoulder-countdown.md#english)

`[control_panel_battery]` 的 `mode` 记录开关，`state` 记录运行状态。`active` 表示回调已安装，`unsupported host` 表示宿主不是 `1.70-r5`。`percent` 是肩屏读数，最高 99，0 表示没有有效读数。`shown` 为最近一帧提交的数字，0 表示该帧无数字，4294967295 表示帧仍在提交或已被丢弃。`no_room_now` 为 1 时，最近一帧的原厂显示未给电量数字留出位置。 [控制面板电量显示](control-panel-battery.md)

In `[control_panel_battery]`, `mode` records the switch and `state` records runtime status. `active` means the hooks are installed. `unsupported host` applies to hosts other than `1.70-r5`. `percent` is the panel reading, capped at 99, with 0 for an unavailable reading. `shown` records the last submitted number, with 0 for a frame without a number and 4294967295 for a pending or dropped frame. `no_room_now` is 1 when Nikon's last frame had no room for the digits. [Control panel battery %](control-panel-battery.md#english)

飞机与车辆的 `[aircraft_af_perf]` 和 `[vehicle_af_perf]` 把主 E6 推理、副 E6 推理及往返耗时分别记录为 `local_*`、`slave_*` 和 `peer_*`，单位为微秒。鸟类和人物继续使用 `[bird_eye]` 与 `[people_af]`。[飞机实机计时](aircraft-af.md#v0450) · [车辆实机计时](vehicle-af.md#v0450)

The `[aircraft_af_perf]` and `[vehicle_af_perf]` sections report main-processor inference, second-processor inference and complete round trips as `local_*`, `slave_*` and `peer_*`, in microseconds. Bird and People AF retain `[bird_eye]` and `[people_af]`. [Aircraft timing](aircraft-af.md#v0450) · [Vehicle timing](vehicle-af.md#v0450)

同一次开机内多次导出的计数会累计。比较两次导出时，分别对 `peer_runs` 和 `peer_hits` 取差值。`peer_hits` 统计副核返回候选框的次数，无法据此计算实际合焦率。

Counters accumulate across exports during the same session. Subtract the previous `peer_runs` and `peer_hits` values to measure an interval. Each hit means the secondary processor returned a candidate box. These counters cannot measure focus accuracy.

`[bird_eye]` 的 `model=bird_twostage` 表示鸟类两阶段模型。`peer_*` 和 `local_*` 的耗时分别表示副核往返和主核本地推理，单位为毫秒。`applied` 记录带有效眼点的检测结果，`eye_submitted` 记录提交给相机 AF 的眼点次数。两者在不同环节计数。v0.45.0 没有单独统计快速路径的触发次数。 [鸟类 AF 实机记录](bird-af.md#v0450)

In `[bird_eye]`, `model=bird_twostage` identifies the two-stage bird detector. The `peer_*` and `local_*` durations measure companion round trips and main-processor inference in milliseconds. `applied` counts detections with a valid eye point. `eye_submitted` counts eye points written to camera AF at a later stage. v0.45.0 does not count fast-path uses separately. [Bird AF camera results](bird-af.md#v0450)

v0.45.0 的 `[pet_af]` 使用 `model=gen4_twostage_s1v8_s2v8`，`mode=on/off` 表示导出时的增强开关。原厂已有候选时，`native_faces` 增加，跳过本次补检。`slave_*` 和 `peer_*` 的耗时分别表示副核推理和主副核往返，单位为微秒。

`valid_heads`、`confirmed` 和 `applied` 依次记录单帧有效候选、两帧确认和提交原厂 AF 的次数。`dbg_eye_ran` 和 `dbg_eye_lock` 记录眼部模型运行和锁定次数。眼部锁定后仍需通过确认和当前画面复核。比较同次开机的两份日志时，对各计数取差值。 [增强动物识别](enhanced-animal-detection.md)

In v0.45.0, `[pet_af]` reports `model=gen4_twostage_s1v8_s2v8` and the switch state at export as `mode=on/off`. When Nikon supplies a candidate, `native_faces` increases and the module skips that detection. The `slave_*` and `peer_*` durations measure inference and round trips in microseconds.

`valid_heads`, `confirmed` and `applied` count valid single-frame candidates, two-frame confirmations and submissions to Nikon AF. `dbg_eye_ran` and `dbg_eye_lock` count eye-stage runs and model eye locks. A lock still requires confirmation and a check against the current frame. Subtract successive counters within one session to measure an interval. [Enhanced animal detection](enhanced-animal-detection.md#english)

## 版本更新 / Version history

### v0.39.0

- 「导出日志」可导出双 EXPEED 6 已保存的异常记录。副 E6 的记录需要 `1.70-r5` 宿主和本版配对的主、副模块。
- **Export log** can export saved crash reports from both EXPEED 6 processors. Reports from the second processor require host `1.70-r5` and the matching main and secondary modules from this release.

### v0.33.2

- 修复 FAT32 卡无法导出日志的问题，日志改存到 `Z72EXT/`。视频慢门日志增加 `clip_number`，用于区分同次开机后的不同录制。
- Fixed log export on FAT32 cards by saving logs to `Z72EXT/`. Added `clip_number` to slow-shutter diagnostics to distinguish clips recorded during the same power-on session.

### v0.33.1

- 导出日志新增 `[wide_af_bitmap]`，记录 C1/C2 区域框的位图峰值和绘制计数。
- Added `[wide_af_bitmap]` to exported logs, with peak bitmap sizes and draw counters for C1/C2 focus-area boxes.

### v0.33.0

- 视频慢门日志增加设置读写结果、时序重试和慢门退出原因。
- Added settings load and save results, timing retries, and the reason slow shutter disengaged to the slow-shutter diagnostics.

### v0.32.0

- 识别 `1.70-r5` 双 E6 宿主并显示模块加载卡。
- Identifies the `1.70-r5` dual EXPEED 6 host and shows which card supplied the module.

### v0.30.0

- 设定菜单新增「导出日志」，将含有启动和录像诊断的编号日志保存到模块加载卡。
- Added **Export log** to the Setup Menu to save numbered startup and movie diagnostics to the module card.

### v0.28.0

- 识别发布的 `1.70-r4` 宿主并显示模块加载卡。
- Identifies the released `1.70-r4` host and shows which card supplied the module.

### v0.1.0-preview.35

- 新增宿主固件版本显示，可识别 `1.70-r1`、`1.70-r2` 和 `1.70-r3`。同期发布的宿主 `1.70-r3` 修复了首次启动时等待读卡灯熄灭后开机可能出现的取景异常。
- Added the installed host firmware revision with support for `1.70-r1`, `1.70-r2`, and `1.70-r3`. The separately released `1.70-r3` host fixed a first-boot live-view issue that could occur after waiting for the card-access lamp to turn off.

### v0.1.0-preview.26

- 首次在设定菜单加入「自定义固件版本」，显示 SD 模块版本、项目名称和目标固件。
- Added Custom firmware version to the Setup Menu, showing the SD module version, project name, and target firmware.
