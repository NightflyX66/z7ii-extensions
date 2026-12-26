# 车辆 AF / Vehicle AF

在照片 AF-S 或 AF-C 下，从 **照片拍摄菜单 → AF 区域模式** 或 **i 菜单 → AF 区域模式** 选择「自动区域 AF（车辆）」或「宽区域 AF（车辆）」。需要调整宽区域尺寸时，在「照片拍摄菜单 → 自定义宽区域 AF → C1／C2 → 主体识别」中选择「车辆」。指令拨盘和 f2 AF 区域快捷键也可调用车辆区域。在宽区域模式中，车辆中心须位于搜索范围内。

取景时黄色框标出模型检测到的车辆。半按快门或按 AF-ON 时，相机使用车辆中心附近的候选对焦。独立区域选择保存在加载模块的卡上的 `EXTENSIONS/CARAF.CFG`。

使用副 E6 推理的条件及操作见[双 EXPEED 6 安装与构建](bird-af.md#v0320-双-expeed-6--dual-expeed-6)。

## English

In photo AF-S or AF-C, choose **Auto-area AF (vehicles)** or **Wide-area AF (vehicles)** from **Photo Shooting Menu → AF-area mode** or the **i** menu. For a resizable region, set **Photo Shooting Menu → Custom wide-area AF → C1/C2 → Subject detection** to **Vehicles**. You can also use the command dial or an f2 AF-area shortcut. Wide-area AF uses candidates whose centers are inside the selected region.

The yellow box shows the detected vehicle in live view. Half-press the shutter-release button or press AF-ON to focus near its center. The dedicated AF area selection is saved in `EXTENSIONS/CARAF.CFG` on the module card.

To run detection on the second processor, see [dual EXPEED 6 setup and build instructions](bird-af.md#v0320-双-expeed-6--dual-expeed-6).

## v0.45.0

车辆 AF 使用全幅 S4 双尺度模型。每帧输入为 384×256 灰度图。模型在 P3（48×32）和 P4（24×16）两张网格上查找目标，将 P4 分数加上偏移量后，在所选 AF 区域内选出最高分候选。随附权重的 Q9 偏移量为 −42，检出门限为 −363。 [PR #64](https://github.com/JKWTCN/z7ii-extensions/pull/64)

Vehicle AF uses a full-frame S4 model with two detection grids, P3 (48×32) and P4 (24×16). For each 384×256 grayscale frame, the model adjusts the P4 score before selecting the highest-scoring candidate in the AF area. The bundled weights use a Q9 offset of −42 and a detection threshold of −363.

Z 7 II 实机验证通过（`1.70-r5`，副核独立区 15 MiB）。下表取自同一次开机的最后一份 `[vehicle_af_perf]` 累计记录。所有完成的请求均有副核计时，另有 1 次取消，未出现超时或主核回退。

Verified on a Z 7 II running `1.70-r5` with a 15 MiB secondary memory window. The final cumulative `[vehicle_af_perf]` snapshot includes timing for every completed request. One additional request was cancelled. There were no timeouts or local fallbacks.

| 完成请求 / Completed | 副核推理均值 / Mean inference | 副核推理峰值 / Peak inference | 往返均值 / Mean round trip | 往返峰值 / Peak round trip |
| ---: | ---: | ---: | ---: | ---: |
| 750 | 42.45 ms | 42.59 ms | 51.64 ms | 100.19 ms |

## 训练 / Training

从公开数据集训练和评估候选模型。 Train and evaluate candidates using public datasets. [训练指南 / Training guide](af-model-training.md)

## v0.30.0 离线评估 / Offline evaluation

v0.30.0 使用 384×256 灰度输入、8 像素输出步长和 Q9 定点分数门槛 −619。每帧评估最高分候选。中心命中和框召回以有车帧为分母，要求候选通过门槛，并分别满足候选中心落在标注框内或框的 IoU ≥ 0.50。误报率以无车帧为分母。两组有车测试集绝大多数标注框长边超过 128 像素，远处小车的表现仍需更多样本。以下数字衡量单帧模型识别，实机追焦与合焦另行验收。

The model takes 384×256 grayscale frames with an 8-pixel output stride and a Q9 score threshold of −619. Each frame contributes its highest-scoring candidate. A center hit requires a score at or above the threshold and a center inside the annotated box. Box recall also uses the threshold and requires IoU ≥ 0.50. False positives are measured on vehicle-free frames. Most annotated vehicles in both positive test splits span more than 128 pixels along the longest box edge. More samples are needed to assess small or distant vehicles.

| 数据划分 / Split                | 帧数 / Frames | 中心命中 / Center hit | 框召回 / Box recall | 误报率 / False positives |
| ------------------------------- | ------------: | --------------------: | ------------------: | -----------------------: |
| 校准 / Calibration              |         1,800 |                88.61% |              86.72% |                       — |
| 校准 / Calibration              |         1,000 |                83.50% |              81.40% |                       — |
| 校准 / Calibration · 无车      |         1,800 |                    — |                  — |      1.00%（18 / 1,800） |
| 留出测试 / Held-out test        |        14,939 |                90.92% |              89.72% |                       — |
| 留出测试 / Held-out test        |         8,041 |                83.99% |              81.63% |                       — |
| 留出测试 / Held-out test ·无车 |         3,519 |                    — |                  — |      1.39%（49 / 3,519） |

## v0.41.0

更新车辆 Q9 权重和门限。[权重提交 #29（7ac2ea6）](https://github.com/JKWTCN/z7ii-extensions/pull/29)

Updated the Vehicle AF weights and detection gate.

表中两版使用同一批 384 × 256 灰度图和各自的阈值，运行定点 C 推理。框召回按候选框与标注的 IoU ≥ 0.50 统计。

Both versions use the same 384 × 256 grayscale inputs, fixed-point C inference and their own thresholds. Box recall measures proposals with IoU ≥ 0.50.

| 指标 / Metric | v0.40.0 | v0.41.0 #29 |
|---|---:|---:|
| CompCars 框召回 / CompCars box recall | 13,405/14,939（89.73%） | 14,536/14,939（97.30%） |
| CompCars 中心命中 / CompCars center hits | 13,583/14,939（90.92%） | 14,818/14,939（99.19%） |
| Stanford Cars 框召回 / Stanford Cars box recall | 6,563/8,041（81.62%） | 7,594/8,041（94.44%） |
| Stanford Cars 中心命中 / Stanford Cars center hits | 6,754/8,041（83.99%） | 7,890/8,041（98.12%） |
| MBAOD 无车帧误报 / False positives on MBAOD vehicle-free frames | 49/3,519（1.39%） | 33/3,519（0.94%） |
| FGVC 飞机图上的车辆出框 / Vehicle detections on FGVC aircraft images | 825/3,333（24.75%） | 1,142/3,333（34.26%） |

FGVC 飞机图没有车辆标注，统计出现车辆候选框的比例。MBAOD 是车辆检测使用的背景测试集。

FGVC aircraft images have no vehicle labels. That row counts frames on which Vehicle AF produced a box. MBAOD is the vehicle detector's background test set.

实机在 Z 7 II 的 1.70-r5 宿主上从 CFexpress 加载配对模块。192 次副 E6 回包都有计时，零超时，另有一次取消。副 E6 推理平均 14.04 ms、峰值 14.08 ms；请求往返平均 29.94 ms、峰值 89.29 ms。车辆的主侧推理、副侧推理和往返分别记录在 `[vehicle_af_perf]` 的 `local_*`、`slave_*` 和 `peer_*`，单位为微秒。

On a Z 7 II with host 1.70-r5 and both modules on CFexpress, all 192 second-processor replies carried timings. There were zero timeouts and one cancellation. Inference averaged 14.04 ms and peaked at 14.08 ms. Round trips averaged 29.94 ms and peaked at 89.29 ms. The `[vehicle_af_perf]` section reports main-processor inference, second-processor inference and round-trip time in microseconds.

## 实机画面 / On-camera examples

以下照片记录相机对着屏幕上的赛车画面取景时的识别框。 / These photos show live-view detections while the camera was pointed at racing footage on a screen.

| 取景示例 / Live-view example                                                                        | 取景示例 / Live-view example                                                                        |
| --------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------- |
| ![侧向赛车 / Race car from the side](images/vehicle-af/gt-race-side.jpg)                            | ![正面赛车 / Race car head-on](images/vehicle-af/gt-race-front.jpg)                                 |
| ![多辆方程式赛车迎面驶来 / Oncoming pack of formula cars](images/vehicle-af/formula-pack-front.jpg) | ![从后方取景的方程式赛车 / Formula cars seen from behind](images/vehicle-af/formula-pack-rear.jpg)  |
| ![部分遮挡的赛车 / Partly obscured race car](images/vehicle-af/partly-obscured-race-car.jpg)        | ![赛事转播中的多辆赛车 / Several cars in a race broadcast](images/vehicle-af/formula-broadcast.jpg) |

## 版本更新 / Version history

### v0.32.0

- 可在 `1.70-r5` 上使用副 E6 识别车辆，与鸟类和飞机共用一份 `Z72SLV.BIN`。CFexpress 实机记录了 90 次副侧请求、27 次检出，平均往返 34.6 ms，最长 303 ms，主侧回退、超时和取消均为 0。ARM 回放的 30 组同帧、同区域对照中，两侧的检出结果和框坐标一致。
- Host firmware `1.70-r5` supports vehicle detection on the second EXPEED 6, using the same `Z72SLV.BIN` as Bird and Aircraft AF. A CFexpress on-camera run recorded 90 requests and 27 detections. Round-trip time averaged 34.6 ms and peaked at 303 ms, with zero local fallbacks, timeouts, or cancellations. ARM replay produced identical detections and box coordinates in 30 matched frame-and-region cases.

### v0.30.0

- 照片 AF-S／AF-C 新增车辆识别，支持自动区域、宽区域、C1／C2 和 f2 AF 区域快捷切换。
- Added vehicle detection in photo AF-S and AF-C, with auto-area, wide-area, C1/C2, and f2 AF-area shortcuts.
