# 飞机 AF / Aircraft AF

在照片 AF-S 或 AF-C 下，从 **照片拍摄菜单 → AF 区域模式** 或 **i 菜单 → AF 区域模式** 选择「自动区域 AF（飞机）」或「宽区域 AF（飞机）」。宽区域 AF 要求识别目标的中心位于当前区域内。需要自定义区域大小时，在「照片拍摄菜单 → 自定义宽区域 AF → C1／C2 → 主体识别」中选择「飞机」。这些区域也可通过指令拨盘和 f2 AF 区域快捷键调用。

取景时黄色框标出模型检测到的飞机。半按快门或按 AF-ON 时，相机使用飞机中心附近的候选对焦。独立区域选择保存在加载模块的卡上的 `EXTENSIONS/AIRDEV.CFG`。

使用副 E6 推理的条件及操作见[双 EXPEED 6 安装与构建](bird-af.md#v0320-双-expeed-6--dual-expeed-6)。

## English

In photo AF-S or AF-C, choose **Auto-area AF (aircraft)** or **Wide-area AF (aircraft)** from **Photo Shooting Menu → AF-area mode** or the **i** menu. Wide-area AF uses candidates whose centers are inside the selected area. For a resizable search area, set **Photo Shooting Menu → Custom wide-area AF → C1/C2 → Subject detection** to **Aircraft**. The aircraft modes also support command-dial selection and f2 AF-area shortcuts.

The yellow box shows the aircraft detected in live view. Half-press the shutter-release button or press AF-ON to focus near its center. The dedicated AF area selection is stored in `EXTENSIONS/AIRDEV.CFG` on the module card.

To run detection on the second processor, see [dual EXPEED 6 setup and build instructions](bird-af.md#v0320-双-expeed-6--dual-expeed-6).

## v0.45.0

飞机 AF 使用全幅 S4 双尺度模型。每帧输入为 384×256 灰度图。模型在 P3（48×32）和 P4（24×16）两张网格上查找目标，将 P4 分数加上偏移量后，在所选 AF 区域内选出最高分候选。随附权重的 Q9 偏移量为 +179，检出门限为 −98。 [PR #63](https://github.com/JKWTCN/z7ii-extensions/pull/63)

Aircraft AF uses a full-frame S4 model with two detection grids, P3 (48×32) and P4 (24×16). For each 384×256 grayscale frame, the model adjusts the P4 score before selecting the highest-scoring candidate in the AF area. The bundled weights use a Q9 offset of +179 and a detection threshold of −98.

Z 7 II 实机验证通过（`1.70-r5`，副核独立区 15 MiB）。下表取自同一次开机的最后一份 `[aircraft_af_perf]` 累计记录。所有完成的请求均有副核计时，另有 1 次取消，未出现超时或主核回退。

Verified on a Z 7 II running `1.70-r5` with a 15 MiB secondary memory window. The final cumulative `[aircraft_af_perf]` snapshot includes timing for every completed request. One additional request was cancelled. There were no timeouts or local fallbacks.

| 完成请求 / Completed | 副核推理均值 / Mean inference | 副核推理峰值 / Peak inference | 往返均值 / Mean round trip | 往返峰值 / Peak round trip |
| ---: | ---: | ---: | ---: | ---: |
| 899 | 42.25 ms | 42.40 ms | 50.57 ms | 100.40 ms |

## 训练 / Training

从公开数据集训练和评估候选模型。 Train and evaluate candidates using public datasets. [训练指南 / Training guide](af-model-training.md)

## v0.30.0 离线评估 / Offline evaluation

v0.30.0 使用 384×256 灰度输入、8 像素输出步长和 Q9 定点分数门槛 −495。验证集用于校准门槛，测试集用于留出评估。每帧评估最高分候选。框召回和中心命中率均以正例帧为分母，要求分数达门槛，并分别满足 IoU ≥ 0.50 或候选中心落在标注框内。误报率以无飞机帧为分母。AP50 根据候选分数排序计算。以下数字衡量单帧模型识别，实机追焦与合焦另行验收。

The model takes 384×256 grayscale frames with an 8-pixel output stride and a Q9 score threshold of −495. Validation calibrates the threshold and testing uses held-out frames. Each frame contributes its highest-scoring candidate. Box recall requires a score at or above the threshold and IoU ≥ 0.50. Center hit rate requires a score at or above the threshold and a center inside an annotated box. False-positive rate is measured on aircraft-free frames. AP50 ranks candidates by score. These results measure offline single-frame detection.

| 数据划分 / Split         | 正例 / Positive | 无飞机 / Negative | 框召回 / Box recall | 中心命中 / Center hit | 误报率 / False positives |   AP50 |
| ------------------------ | --------------: | ----------------: | ------------------: | --------------------: | -----------------------: | -----: |
| 验证 / Validation        |           4,748 |             6,163 |              38.16% |                45.49% |                    4.98% | 50.74% |
| 留出测试 / Held-out test |           4,168 |             2,850 |              40.95% |                45.80% |                    4.74% | 61.99% |

留出测试中，飞机标注框长边小于 8 像素的 117 帧没有有效框，长边至少 16 像素的 3,975 帧框召回为 42.82%。这里的尺寸以 384×256 输入为准。

In the held-out test, none of the 117 frames with aircraft smaller than 8 pixels along the longest box edge had a qualifying box. Recall was 42.82% on 3,975 frames where that edge was at least 16 pixels in the 384×256 input.

## v0.41.0

更新飞机 Q9 权重和门限，另与早期 #27（82541db）比较。[权重提交 #27（c1fe583）](https://github.com/JKWTCN/z7ii-extensions/pull/27)

Updated Aircraft AF weights and the detection gate. The table also includes the earlier #27 revision (82541db).

表中两版使用同一批 384 × 256 灰度图和各自的阈值，运行定点 C 推理。框召回按候选框与标注的 IoU ≥ 0.50 统计。

Both versions use the same 384 × 256 grayscale inputs, fixed-point C inference and their own thresholds. Box recall measures proposals with IoU ≥ 0.50.

| 指标 / Metric | v0.40.0 | 前版 #27 / Prior #27 | v0.41.0 #27 |
|---|---:|---:|---:|
| 总体框召回 / Overall box recall | 1,707/4,168（40.95%） | 2,431/4,168（58.33%） | 2,620/4,168（62.86%） |
| 总体中心命中 / Overall center hits | 1,909/4,168（45.80%） | 2,694/4,168（64.64%） | 3,004/4,168（72.07%） |
| 无飞机帧误报 / False positives on aircraft-free frames | 135/2,850（4.74%） | 151/2,850（5.30%） | 120/2,850（4.21%） |
| FGVC 框召回 / FGVC box recall | 1,590/3,333（47.70%） | 2,329/3,333（69.88%） | 2,505/3,333（75.16%） |
| MBAOD 框召回 / MBAOD box recall | 117/708（16.53%） | 102/708（14.41%） | 115/708（16.24%） |
| MBAOD 小于 16 px 框召回 / MBAOD box recall below 16 px | 5/66（7.58%） | 5/66（7.58%） | 1/66（1.52%） |
| KI4Flight 框召回 / KI4Flight box recall | 0/127（0.00%） | 0/127（0.00%） | 0/127（0.00%） |

总体取 FGVC-Aircraft、MBAOD 和 KI4Flight 的测试分区。小目标按缩到 384×256 后标注框的长边分组。框位置按机内检测函数返回的 Q16 坐标计算。

Overall results combine the FGVC-Aircraft, MBAOD and KI4Flight test splits. Size groups use the longest side of the resized label. MBAOD box hits below 16 px fell from five to one.

实机在 Z 7 II 的 1.70-r5 宿主上从 CFexpress 加载配对模块。360 次副 E6 回包都有计时，零超时。副 E6 推理平均 14.17 ms、峰值 14.22 ms；请求往返平均 30.02 ms、峰值 59.96 ms。飞机的主侧推理、副侧推理和往返分别记录在 `[aircraft_af_perf]` 的 `local_*`、`slave_*` 和 `peer_*`，单位为微秒。

On a Z 7 II with host 1.70-r5 and both modules on CFexpress, all 360 second-processor replies carried timings, with zero timeouts. Inference averaged 14.17 ms and peaked at 14.22 ms. Round trips averaged 30.02 ms and peaked at 59.96 ms. The `[aircraft_af_perf]` section reports main-processor inference, second-processor inference and round-trip time in microseconds.

## 实机画面 / On-camera examples

以下照片展示 AF 区域菜单和相机对着屏幕上的飞机画面取景时的识别框。 / The photos show the AF-area menu and the camera detecting aircraft shown on a screen.

![i 菜单中的宽区域 AF（飞机） / Wide-area AF (aircraft) in the i menu](images/aircraft-af/i-menu.jpg)

| 取景示例 / Live-view example                                                                    | 取景示例 / Live-view example                                                                                                  |
| ----------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- |
| ![大型运输机 / Transport aircraft](images/aircraft-af/transport-aircraft.jpg)                   | ![客机 / Passenger jet](images/aircraft-af/passenger-jet.jpg)                                                                 |
| ![远处飞机编队 / Distant aircraft formation](images/aircraft-af/distant-aircraft-formation.jpg) | ![宽区域内的编队与红色搜索边框 / Aircraft formation in the red wide-area outline](images/aircraft-af/wide-area-formation.jpg) |

## 版本更新 / Version history

### v0.32.0

- 可在 `1.70-r5` 上使用副 E6 识别飞机，与鸟类和车辆共用一份 `Z72SLV.BIN`。ARM 回放的 30 组同帧、同区域对照中有 16 组检出，主副侧的检出结果和框坐标全部一致。飞机的副侧推理仍待实机确认。
- Host firmware `1.70-r5` supports aircraft detection on the second EXPEED 6. Aircraft, Bird, and Vehicle AF share one `Z72SLV.BIN`. ARM replay found 16 detections in 30 matched frame-and-region cases, with identical detections and box coordinates on both processors. On-camera verification of aircraft offload is pending.

### v0.30.0

- 照片 AF-S／AF-C 新增飞机识别，支持自动区域、宽区域、C1／C2 和 f2 AF 区域快捷切换。
- Added aircraft detection in photo AF-S and AF-C, with auto-area, wide-area, C1/C2, and f2 AF-area shortcuts.
