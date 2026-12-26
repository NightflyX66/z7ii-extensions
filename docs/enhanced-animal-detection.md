# 增强动物识别 / Enhanced animal detection

[简体中文](#简体中文) · [English](#english)

## 简体中文

在「照片拍摄菜单 → **增强动物识别**」选择「开」，即可同时启用猫和狗的补检。v0.45.0 默认关闭。关闭后仍可使用原厂动物识别。使用 `1.70-r5` 宿主，将同一套 `Z72APP.BIN`、`Z72MAIN.BIN`、`Z72SLV.BIN` 和 `Z72SMAIN.BIN` 放在同一张卡的根目录。 [安装说明](quick-start.md#复制模块)

1. 在照片模式选择 AF-S 或 AF-C，打开 **i 菜单 → AF 区域模式**。
2. 上排选择自动区域或宽区域 S、L、C1、C2，下排选择「动物」，按 OK 确认。 [区域选择](photo-af-area.md)
3. 半按快门或按 AF-ON 对焦。原厂候选优先。没有候选时，副 E6 的 Gen4 V8 模型先定位头部，再检查双眼。锁定双眼时取两眼中点附近作为候选位置。主 E6 要求相同取景区域内的两次有效检测在 180 ms 内位置和大小相近，再平滑候选框并用当前画面复核。 [PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61)

开关保存在模块加载卡的 `EXTENSIONS/PETMODE.CFG`，FAT32 使用 `Z72EXT/PETMODE.CFG`。升级时原「猫」「狗」均读作「开」，原「关」保持关闭。若需降级后恢复原物种选择，请在重新保存开关前备份该文件。

### v0.45.0 实机记录

已在 Z 7 II 上验证。通过「设定菜单 → 导出日志」查看 `[pet_af]`。模型标识为 `gen4_twostage_s1v8_s2v8`，开启时为 `mode=on`。同次开机的计数累计，两份快照取最后一份。

副核完成 81 次推理，平均 22.66 ms，主副核平均往返 29.76 ms，超时 0 次。模型记录了 2 次眼部锁定和 2 个有效候选，连续两帧确认和提交给原厂 AF 均为 0 次。这组数据无法衡量实际合焦率。

### v0.44.0 实机记录

Gen3 使用独立的猫、狗模式。 [PR #48](https://github.com/JKWTCN/z7ii-extensions/pull/48)

| 模式 | 副核完成次数 | 平均副核推理 | 有效头框 | 两帧确认 / 提交 |
| --- | ---: | ---: | ---: | ---: |
| 猫 | 88 | 34.0 ms | 0 | 0 / 0 |
| 狗 | 48 | 34.8 ms | 2 | 0 / 0 |

猫狗两档均无副核超时。这组日志确认 Gen3 在实机运行，补框收益仍待专项验证。训练数据说明见 [模型资料](../tools/pet_af/README.md)。

### v0.43.0 实机记录

Z 7 II 日志确认猫、狗模式都提交过补检候选。狗模式触发 5 次模型眼锁，猫模式运行了眼部模型，尚未触发眼锁。

| 模式 | 副核响应 | 两帧确认 | 提交原厂 AF | 模型眼锁 |
| --- | ---: | ---: | ---: | ---: |
| 猫 | 963 | 7 | 3 | 0 |
| 狗 | 527 | 10 | 9 | 5 |

模型眼锁会把双眼中点作为头框中心。日志没有逐帧关联眼锁与提交结果，尚无法确认实际眼部合焦收益。实机记录未区分 R14 和 R14b，贴边收缩与小目标收益仍待专项验证。可通过「设定菜单 → 导出日志」查看 `[pet_af]` 段。

### v0.42.0 实机截图 / v0.42.0 camera screenshot

<img src="images/enhanced-animal-detection/shooting-menu.png" alt="照片拍摄菜单中的增强动物识别，当前设为 ON / Enhanced animal detection set to ON in the Photo Shooting Menu" width="480">

### v0.42.0 定点回放

在 #28 的 747 张 Oxford-IIIT Pet 头框验证图上，以 Q9 门槛 −616 比较原版回放和机内 ARM 实现。747 个分数逐张一致，过门槛的 251 个框坐标逐一一致。正确框要求 IoU ≥ 0.5。 [PR #28](https://github.com/JKWTCN/z7ii-extensions/pull/28) · [离线试跑](https://github.com/JKWTCN/z7ii-extensions/blob/6070254205f48f8d97e5172b027ec75cd0886025/tools/pet_af/RESULTS.md)

| 样本 | 过门槛 | 正确头框 | 召回率 |
| --- | ---: | ---: | ---: |
| 全部 747 张 | 251 | 151 | 20.21% |
| 猫 228 张 | 88 | 61 | 26.75% |
| 狗 519 张 | 163 | 90 | 17.34% |
| 头框长边 16 至不足 64 px，77 张 | 15 | 0 | 0.00% |
| 头框长边至少 64 px，670 张 | 236 | 151 | 22.54% |

### v0.42.0 实机计时

| 测试路径 | 次数 | 平均 | 最大 |
| --- | ---: | ---: | ---: |
| 初版主 E6 推理 | 216 | 43.22 ms | 166.17 ms |
| 副 E6 实际推理 | 295 | 15.32 ms | 39.03 ms |
| 副 E6 请求往返 | 295 | 28.45 ms | 73.22 ms |

Z 7 II 实机确认了副核推理与往返计时，295 次完成的请求中返回的头框为 0。补检带来的对焦收益仍待验证。设定菜单的「导出日志」在 `[pet_af]` 段记录 `slave_*` 推理计时、`peer_*` 往返计时、`valid_heads`、`confirmed` 和 `applied`。计时单位为微秒。

## English

Choose **Photo Shooting Menu → Enhanced animal detection → On** to enable supplementary detection for both cats and dogs. The default is Off. Nikon animal detection remains available when the enhancement is off. Use host `1.70-r5` and copy `Z72APP.BIN`, `Z72MAIN.BIN`, `Z72SLV.BIN` and `Z72SMAIN.BIN` from the same package to the root of one card. [Installation guide](quick-start.md#copy-the-module)

1. In photo mode, select AF-S or AF-C and open **i menu → AF-area mode**.
2. Select Auto-area or Wide-area S, L, C1 or C2 in the top row. Select Animals in the bottom row and press OK. [AF-area selection](photo-af-area.md#english)
3. Half-press the shutter-release button or press AF-ON. Nikon candidates take priority. When there are none, the Gen4 V8 model on the second EXPEED 6 locates the head and checks both eyes. An eye lock places the candidate near their midpoint. The main processor requires two detections with similar positions and sizes in the same area within 180 ms. It smooths the box and checks it against the current frame before submission. [PR #61](https://github.com/JKWTCN/z7ii-extensions/pull/61)

The module card stores the switch in `EXTENSIONS/PETMODE.CFG` or `Z72EXT/PETMODE.CFG` on FAT32. Existing Cat and Dog settings both load as On. Off stays off. To preserve a species selection for an older version, back up this file before saving the switch again.

### v0.45.0 camera results

Verified on a Z 7 II. Choose **Setup Menu → Export log** and look for `model=gen4_twostage_s1v8_s2v8` and `mode=on` in `[pet_af]` when enabled. Counters accumulate during a session. The figures below use the final snapshot.

The second processor completed 81 inferences with no timeouts. Inference averaged 22.66 ms and round trips averaged 29.76 ms. The model recorded two eye locks and two valid candidates. None passed two-frame confirmation or reached Nikon AF in this sample. These counters cannot establish focus accuracy.

### v0.44.0 camera results

The cat model completed 88 companion inferences, averaging 34.0 ms, with no valid head boxes. The dog model completed 48, averaging 34.8 ms, with two valid head boxes. Neither mode produced a confirmed candidate or a companion timeout in this sample. See the [model notes](../tools/pet_af/README.md) for training data.

Camera logs recorded three Cat submissions and nine Dog submissions to Nikon AF. The Dog model passed its eye-lock check five times, while the Cat model ran the eye stage without reaching the threshold. The eye check places the head-box center between the two eyes. These logs do not identify individual eye-lock submissions or verify focus on an eye. They also do not distinguish the exact R14 and R14b builds, so the edge-box and small-target changes still need specific verification. Use **Setup Menu → Export log** to read `[pet_af]`.

### v0.42.0 results

On the 747 Oxford-IIIT Pet validation images with head annotations, the earlier PR replay and the camera ARM implementation matched every Q9 score and every accepted box at the −616 threshold. They accepted 251 frames and localized 151 head boxes at IoU ≥ 0.5, for 20.21% recall. Recall was 26.75% for cats, 17.34% for dogs, and 0.00% for heads whose long side was 16 to under 64 pixels. [PR results](https://github.com/JKWTCN/z7ii-extensions/blob/6070254205f48f8d97e5172b027ec75cd0886025/tools/pet_af/RESULTS.md)

On a Z 7 II, the first build averaged 43.22 ms over 216 main-processor runs. The second processor averaged 15.32 ms for inference and 28.45 ms round trip over 295 completed requests. Those requests returned zero head candidates. On-camera focusing benefits remain unverified. **Export log** records separate inference and round-trip timings in microseconds and includes candidate validation, confirmation, and submission counts in `[pet_af]`.
