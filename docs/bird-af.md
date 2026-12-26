# 鸟类 AF / Bird AF

## 中文

1. 在照片模式选择 **AF-S** 或 **AF-C**。打开 **i 菜单 → [AF 区域模式](photo-af-area.md)**，上排选自动区域或宽区域 S、L、C1、C2，下排选鸟类，按 OK 确认。
2. 自动区域会在取景画面内搜索鸟类。宽区域只在红色区域框内搜索。要独立调节宽高，在「照片拍摄菜单 → 自定义宽区域 AF」中配置 C1 或 C2，将「主体识别」设为「鸟类」，再调节「对焦区域大小」。
3. 取景时出现黄色识别框，按 **AF-ON** 对鸟类目标对焦。AF-S 单次对焦，AF-C 连续对焦。也可以在 f2「自定义控制」里将鸟类 AF 区域分配给现有的 AF 区域快捷键。

鸟类 AF 先寻找鸟身和鸟头，再在鸟头附近定位眼睛。眼点置信度不足或超出对焦区域时沿用鸟头位置。识别框随取景更新，跟丢后重新搜索。目标过小、被遮挡或移出宽区域时，识别框可能消失。

独立鸟类区域保存在模块加载卡上的 `EXTENSIONS/BIRDDEV.CFG`。C1／C2 的尺寸和主体保存在 `EXTENSIONS/WIDEAF.CFG`，f2 分配保存在 `EXTENSIONS/AFAREA.CFG`。

## English

1. In photo mode, select **AF-S** or **AF-C**. Open **i menu → [AF-area mode](photo-af-area.md#english)**. Select Auto-area or Wide-area S, L, C1 or C2 in the top row, select Birds in the bottom row and press OK.
2. Auto-area AF searches the live view for birds. Wide-area AF searches within the red area. To set the width and height independently, open **Photo Shooting Menu → Custom wide-area AF**, choose C1 or C2, set **Subject detection** to **Birds**, and adjust **Focus area size**.
3. The yellow detection box appears in live view. Press **AF-ON** to focus on the detected bird. AF-S focuses once and AF-C focuses continuously. You can also assign the bird AF areas to the existing AF-area shortcuts under f2 **Custom controls**.

Bird AF finds the body and head, then looks for an eye near the head. It keeps the head position when the eye confidence is low or the eye falls outside the focus area. The box follows the target in live view, and the camera resumes searching if it loses the target. Small, obscured, or out-of-area targets may lose the box.

The dedicated bird AF area is saved in `EXTENSIONS/BIRDDEV.CFG` on the module card. C1/C2 dimensions and subject choices use `EXTENSIONS/WIDEAF.CFG`. f2 mappings use `EXTENSIONS/AFAREA.CFG`.

## 训练 / Training

鸟身、鸟头、小鸟与鸟眼的公开数据训练流程，包含小目标缩放合成与定点回放。 Public-data training for bird bodies, heads, small birds, and eyes. [训练指南 / Training guide](af-model-training.md)

## v0.45.0

[PR #58](https://github.com/JKWTCN/z7ii-extensions/pull/58) 改进了鸟头跟随和眼点定位，无需额外开启。完整检测找到鸟头后，下一帧会先在预测位置附近查找鸟头和眼睛。置信度不足时，同一帧立即恢复完整检测。局部检测成功后，下一帧仍会做完整检测，避免长时间沿用旧位置。

局部图像通过双线性插值缩放至 48 × 48 像素。切换识别模式、改变搜索区域或副核收到的两帧采集时间相隔超过 150 ms 时，模块会重置跟随状态。

After a full detection locates the bird’s head, Bird AF checks the predicted head and eye region first on the next frame. Low confidence triggers a full search on that same frame. A successful local check is always followed by a full search on the next frame. No extra setting is needed.

The detector uses bilinear interpolation to resize the crop to 48 × 48 pixels. Tracking resets when the detection mode or search region changes, or when the capture timestamps of successive frames sent to the second processor are more than 150 ms apart.

### 正式参数与实机记录 / Release settings and camera results

| 调度参数 / Scheduling interval | v0.45.0 |
| --- | ---: |
| 常规采集 / Regular capture | 65 ms |
| 鸟类搜索 / Bird search | 32 ms |
| 主核轮询副核结果 / Companion reply polling | 5 ms |

Z 7 II 实机验证通过。采用上述参数时，305 次副核请求平均往返 31.16 ms，最长 55 ms，未记录超时或主核回退。向相机 AF 提交了 83 次眼点。调度间隔和往返耗时都不能直接表示镜头合焦时间，实际清晰度请放大照片检查。

Verified on a Z 7 II. With these settings, 305 companion requests averaged 31.16 ms per round trip and peaked at 55 ms. There were no timeouts or local fallbacks. The module submitted 83 eye points to camera AF. Lens focus time and image sharpness require separate checks.

## v0.43.0

鸟类 AF 改用两阶段纯整数模型，在同一帧先寻找鸟身、鸟头和小鸟，再在候选区域内定位可见鸟眼。模型按当前帧复核候选。在 `1.70-r5` 上，副 EXPEED 6 完成两阶段推理并回传眼点，主模块将符合条件的候选交给相机 AF。请按[安装说明](quick-start.md#复制模块)在同一卡根目录更新四个 BIN。没有可用副模块时，由主模块本地推理。

Bird AF uses a two-stage integer model to locate the body, head, or small bird and refine the visible eye in the same frame. On host `1.70-r5`, the second EXPEED 6 runs both stages and returns the eye point. The main module submits eligible candidates to camera AF. Follow the [installation guide](quick-start.md#copy-the-module) to copy all four BIN files to the root of the same card. The main module runs inference locally when the companion is unavailable.

Z 7 II 真机日志在 `[bird_eye]` 显示 `model=bird_twostage`，记录了 717 次副核往返，平均 34.51 ms，最长 83 ms，零超时。这里的耗时包含主、副核通信。

The Z 7 II log reports `model=bird_twostage` in `[bird_eye]`. It recorded 717 companion round trips, averaging 34.51 ms and peaking at 83 ms, with zero timeouts. These timings include communication between processors.

感谢 nie-yuki 贡献两阶段模型。 Thanks to nie-yuki for contributing the two-stage model. [PR #45](https://github.com/JKWTCN/z7ii-extensions/pull/45)

## v0.41.0

更新 S4 联合检测和独立鸟眼权重。[权重提交 #32（aa53c2f）](https://github.com/JKWTCN/z7ii-extensions/pull/32)

Updated the S4 joint detector and standalone eye weights.

表中两版使用同一批 384 × 256 灰度图和各自的阈值，运行定点 C 推理。框召回按候选框与标注的 IoU ≥ 0.50 统计。

Both versions use the same 384 × 256 grayscale inputs, fixed-point C inference and their own thresholds. Box recall measures proposals with IoU ≥ 0.50.

| 指标 / Metric | v0.40.0 | v0.41.0 #32 |
|---|---:|---:|
| CUB 鸟身框 IoU ≥ 0.50 / CUB body IoU ≥ 0.50 | 926/5,794（15.98%） | 1,571/5,794（27.11%） |
| CUB 鸟头命中 / CUB head hits | 3,107/5,785（53.71%） | 3,288/5,785（56.84%） |
| CUB 鸟头出框但偏离容差 / CUB head detections outside tolerance | 872/5,785（15.07%） | 1,021/5,785（17.65%） |
| CUB 整图眼点误差 ≤ 3 px / CUB full-frame eye error ≤ 3 px | 1,476/5,623（26.25%） | 1,705/5,623（30.32%） |
| CUB 整图眼点误差 ≤ 5 px / CUB full-frame eye error ≤ 5 px | 2,094/5,623（37.24%） | 2,260/5,623（40.19%） |
| CUB 固定标注头部裁剪的眼点误差 ≤ 3 px / CUB annotated head crop eye error ≤ 3 px | 864/5,622（15.37%） | 1,064/5,622（18.93%） |
| GBDD 候选点落进鸟框 / GBDD point inside bird box | 3,359/5,175（64.91%） | 3,486/5,175（67.36%） |
| GBDD 鸟身框 IoU ≥ 0.50 / GBDD body IoU ≥ 0.50 | 1,437/5,175（27.77%） | 1,472/5,175（28.44%） |
| MBAOD 无鸟标注帧出框 / Detections on MBAOD frames without bird labels | 287/3,048（9.42%） | 229/3,048（7.51%） |

鸟头容差取 5 px 与标注头尺寸 35% 中较大者。整图眼点以单帧选框定位，鸟眼通过分数及位移门限时使用鸟眼点。单独的固定裁剪以同一人工标注头部位置输入两版鸟眼。回放只评估单帧选点。GBDD 有 5 张本地图无法解码，两个版本共用余下的样本。

Head hits use the greater of 5 px or 35% of the labeled head size. Full-frame eye scoring uses the eye point when it passes the score and displacement gates, and the single-frame proposal otherwise. The fixed crops use the same labeled head locations.

实机 `[bird_eye]` 记录了 654 次副 E6 双核运行，平均往返 68.57 ms，峰值 133 ms，零超时。193 次鸟眼定位平均 6.47 ms。

The on-camera `[bird_eye]` log recorded 654 dual-core runs on the second processor. Round trips averaged 68.57 ms and peaked at 133 ms, with zero timeouts. Eye localization averaged 6.47 ms across 193 runs.

## v0.40.0

鸟身、鸟头和小鸟联合模型使用全量训练数据及缩放增强重新训练。副 EXPEED 6 会比较多路运动候选，用相邻帧的位置和运动证据复核选点，并抑制持续停在同一位置且缺少运动支持的低置信度输出。使用 `1.70-r5` 时请一起更新主、副模块。鸟类区域继续使用 `BIRDDEV.CFG`。

The joint body, head and small-bird detector was retrained on the full training set with scale augmentation. The second EXPEED 6 compares motion candidates across neighboring frames and suppresses persistent low-confidence points without motion support. Update both modules together on `1.70-r5`. Bird-area settings continue to use `BIRDDEV.CFG`.

| 同批留出回放 / Matched held-out replay | 样本 / Samples | v0.39.4 | v0.40.0 |
| --- | ---: | ---: | ---: |
| FBD-SV-2024 副核小鸟命中 / Small-bird hits on the second E6 path | 3,737 | 967 | 1,034 |
| FBD-SV-2024 500 ms 内首捕 / Tracks acquired within 500 ms | 106 | 57 | 63 |
| FBD-SV-2024 无鸟帧触发 / Triggers on frames without bird labels ↓ | 823 | 4 | 4 |
| FBD-SV-2024 有鸟帧框外误选 / Off-box selections on bird frames ↓ | 3,892 | 171 | 112 |
| CUB 鸟身框 IoU ≥ 0.5 / Body box IoU ≥ 0.5 | 5,794 | 813 | 921 |
| GBDD 鸟身框 IoU ≥ 0.5 / Body box IoU ≥ 0.5 | 5,175 | 1,040 | 1,432 |
| MBAOD 鸟身框 IoU ≥ 0.5 / Body box IoU ≥ 0.5 | 471 | 73 | 73 |
| CUB 鸟头命中 / Head hits | 5,785 | 3,349 | 3,120 |
| MBAOD 小鸟命中 / Small-bird hits | 173 | 53 | 10 |
| MBAOD 无鸟标注图触发 / Triggers on images without bird labels ↓ | 2,987 | 604 | 194 |

FBD 统计 83 段视频的副核逐帧结果，500 ms 从小鸟在标注中首次出现起算。静态图统计单帧选点和最高分鸟身框。Z 7II 实机验证中，副核双核完成 361 次推理，零超时，整帧平均 68 ms。首捕和 IoU 表格来自离线回放。

FBD measures frame-by-frame output from the second processor across 83 clips, with acquisition timed from the first annotated frame of each small bird. Still-image metrics measure single-frame selections and the highest-scoring body box. On a Z 7II, the second E6 completed 361 dual-core runs with zero timeouts and a mean end-to-end processing time of 68 ms per frame. The acquisition and IoU figures come from offline replay.

## v0.39.0

照片拍摄菜单新增[主体识别 AF 防遮挡](subject-af-shield.md)，默认关闭。在 `1.70-r5` 上开启后，AF-S 与 AF-C 会核对主体内部的测距格，降低前景枝条干扰对焦的机会。

宽区域 AF-C（含鸟类 C1／C2）从按住 AF-ON 或半按快门开始复核鸟头，在全按拍摄时继续复核。两次识别之间，推理缓存繁忙时可从当前画面局部搜索，轻微模糊时会检查纹理相关性。这项复核独立于防遮挡开关。离开区域或匹配失败时仍可能退回大框。

在双鸟图片翻拍测试中，两轮照片分别有 2/5 和 12/12 记录了小框。曝光间隔中位数分别为 710 和 330 毫秒。两轮条件不同，记录小框不代表照片一定合焦。

[Subject AF occlusion guard](subject-af-shield.md#english) is off by default in the Photo Shooting Menu. When enabled on host `1.70-r5`, AF-S and AF-C compare phase samples within the subject to help reduce interference from foreground objects such as branches.

Wide-area AF-C for birds, including C1/C2, now checks the head while you hold AF-ON, half-press the shutter or take a picture. Between detections, it can search a small region of the current image and check texture under mild blur. These checks remain active when the guard is off. If the bird leaves the area or matching fails, the full area box can return.

In two runs photographing a two-bird image on a screen, 2 of 5 shots and 12 of 12 shots recorded a small box. Median exposure intervals differed at 710 and 330 ms. The box records the AF area and does not establish image sharpness.

## v0.37.0

### 宽区域对焦与小鸟识别 / Wide-area focus and small birds

在照片模式下选择 **宽区域 AF（鸟）**，或将 C1／C2 的主体设为「鸟类」。按住 **AF-ON** 或半按快门时，当前区域内的识别框可以继续更新。**AF-S 和 AF-C** 会对照当前画面复核最近 190 毫秒内的鸟头位置，并校正轻微移动。相机已选中主体时，保留原厂选择。使用 `1.70-r5` 时，如果相机仍按整个宽区域测距，扩展会优先尝试鸟眼或鸟头位置的有效测距点。

**AF-C 连拍**时，持续全按快门会启用额外的鸟头复核。两次识别之间，扩展会在当前画面中重新查找鸟头。超过 190 毫秒不再沿用旧眼点，超过 650 毫秒停止使用原始鸟头图案。目标移出区域、匹配失败或未能重新识别时，仍可能退回宽区域大框。自动区域 AF 的时限不变。

使用 `1.70-r5` 和配对的主、副模块时，副 E6 结合最近几帧的运动和外观判断飞鸟位置。远离原轨迹的新位置需要再次确认，以减少识别框跳到背景上的情况。没有稳定目标时，模块还会检查停栖小鸟，连续两帧通过复核才补框。无需切换模式。原厂已选中眼睛时显示眼框，眼点不可靠时可退回主体框。绿框本身不能证明鸟眼清晰，请放大查看照片。

In photo mode, choose **Wide-area AF (birds)** or set C1/C2 subject detection to **Birds**. The box can keep updating while you hold **AF-ON** or half-press the shutter. **AF-S and AF-C** check head positions up to 190 ms old against the current image and correct small movements. The camera’s own subject selection takes priority. On `1.70-r5`, if the camera is still focusing across the whole area, the extension favors a valid phase-detection point at the bird’s eye or head.

During an **AF-C burst**, holding the shutter fully down enables an extra check for the bird’s head between detections. The extension stops reusing the eye position after 190 ms and discards the original head pattern after 650 ms. The full area box may reappear if the bird leaves the area, the pattern no longer matches, or the camera loses the subject. Auto-area AF keeps its previous time limits.

With matching main and companion modules on `1.70-r5`, the second EXPEED 6 uses motion and appearance across frames to follow flying birds. It checks large jumps again to reduce switches to the background. When there is no stable target, it also checks for small perched birds and requires two consecutive frames before showing a new candidate. No mode switch is needed. The camera may switch from an eye box to a subject box if the eye becomes hard to locate. Zoom in on the photo to check eye sharpness.

### 与 v0.36.0 的单帧对比 / Single-frame comparison with v0.36.0

同一批图像按 384 × 256 灰度输入回放，比较联合检测、单帧选点和眼点定位。未检出也计入分母。↓ 表示越少越好。鸟头命中增加了 243 张，偏出头部容差的候选也增加了 122 张。极小航拍目标仍有漏检。

Both models processed the same 384 × 256 grayscale inputs. These counts include misses and cover the single-frame detector, point selection, and eye localization. Lower is better for rows marked ↓. There were 243 more head hits and 122 more candidates outside the head tolerance. Very small birds in aerial images remain difficult.

| 单帧指标 / Single-frame metric | 样本 / Images | v0.36.0 | v0.37.0 |
|---|---:|---:|---:|
| CUB 鸟头命中 / Head hits | 5,785 | 3,102 (53.62%) | 3,345 (57.82%) |
| CUB 有候选但偏出头部容差 / Candidates outside head tolerance ↓ | 5,785 | 649 | 771 |
| CUB 候选点距可见眼 ≤ 3 像素 / Point within 3 px of a visible eye | 5,623 | 1,476 (26.25%) | 1,542 (27.42%) |
| Open Images + COCO 鸟框内命中 / Points inside bird boxes | 718 | 271 | 315 |
| 同两组飞机图出现候选 / Aircraft images with a candidate ↓ | 855 | 191 | 138 |
| MBAOD 航拍鸟框内命中 / Aerial bird hits | 471 | 150 | 163 |
| 其中鸟框长边均 ≤ 28 像素 / Subset with all birds ≤ 28 px on the long side | 136 | 44 | 40 |

这组对比不含跨帧补选、原厂选眼和镜头动作。部分样本用于过往开发评估。另在 83 段飞鸟视频上逐帧回放，启用跨帧处理后，3,892 个有鸟帧中有 1,016 帧命中，823 个无鸟标注帧中有 4 帧出现候选。以上数据衡量候选位置，不能换算成连拍合焦率。

The comparison excludes multi-frame recovery, camera eye selection, and lens movement. Some samples were used in earlier evaluations. In a separate replay of 83 flight clips with multi-frame processing enabled, candidates landed inside a bird box in 1,016 of 3,892 frames with birds. Candidates also appeared in 4 of 823 frames without a bird annotation. These figures measure candidate placement and do not predict burst focus accuracy.

### 实机记录与日志 / Camera results and logs

Z 7II 宽区域 AF-S 测试中，拍摄屏幕上的鸟图得到 7 组 NEF 和直出 JPEG。每组记录的对焦区域一致，其中 2 组记录了 228 × 228 的原厂眼框，另 5 组记录了主体框。该测试使用精简验证模块。组合模块可在「设定菜单 → [导出日志](firmware-version.md#导出日志--export-log)」的 `[bird_eye]` 段查看 `model=bird_s4_perch` 和整帧平均处理时间 `frame_avg_ms`，不含镜头合焦时间。

In a Z 7II wide-area AF-S test using a bird image on a screen, all seven NEF/JPEG pairs recorded matching focus areas. Two pairs recorded a native 228 × 228 eye box and five recorded a subject box. This test used a reduced module build. In the combined build, choose **Setup Menu → [Export log](firmware-version.md#导出日志--export-log)** and check `[bird_eye]` for `model=bird_s4_perch` and `frame_avg_ms`. The latter measures average frame processing time and excludes lens focusing time.

## v0.36.0 鸟眼定位 / Bird eye localization

鸟眼定位在上述鸟类 AF 模式下自动生效。使用 `1.70-r5` 和配对模块时，副 EXPEED 6 的两个核心通过同一个模型识别鸟身、鸟头和远处的小鸟。主 EXPEED 6 在同一帧的鸟头附近独立定位鸟眼，将眼点和主体框分别交给相机。相机选中眼睛时显示原厂眼框。转头或遮挡时，识别框可能退回鸟头，也可能短暂偏离眼睛。

v0.36.0 的日志标识为 `model=bird_s4_refresh`。`[bird_eye]` 中的 `joint_avg_ms`、`avg_ms` 和 `frame_avg_ms` 分别为联合检测、鸟眼和整帧处理的平均毫秒数，不含镜头合焦时间。

Eye detection works automatically in the Bird AF modes above. On `1.70-r5` with matching modules, both cores of the second EXPEED 6 run a single model for bird bodies, heads and distant birds. The main EXPEED 6 runs a separate eye model on the head region of the same frame. The camera receives the subject box and eye position separately and shows its native eye box when it selects an eye. If the bird turns away or the eye becomes obscured, the box may return to the head or briefly move off the eye.

The v0.36.0 log identifies the model as `model=bird_s4_refresh` in `[bird_eye]`. The fields `joint_avg_ms`, `avg_ms` and `frame_avg_ms` give average times in milliseconds for joint detection, eye localization and full-frame processing, respectively. They exclude lens focusing time.

### 与 v0.35.0 发布版对比 / Comparison with v0.35.0

同一批图片分别用 v0.35.0 发布版和 v0.36.0 的定点模型做全画面单帧回放。新版在 CUB 上多命中 492 张鸟头，飞机图上少产生 193 次候选。Open Images、COCO 和 MBAOD 的有鸟画面中，候选点落在鸟框内的比例下降。

Both versions processed the same images using full-frame, single-image fixed-point inference. The new version hit 492 more heads on CUB and produced 193 fewer candidates on aircraft images. On Open Images, COCO and MBAOD, a smaller share of bird images had a candidate inside a bird box.

| 指标 / Metric | 图数 / Images | v0.35.0 | v0.36.0 | 变化（百分点） / Change (pp) |
| --- | ---: | ---: | ---: | ---: |
| CUB 鸟头命中 / Head hit | 5,785 | 2,610 (45.12%) | 3,102 (53.62%) | +8.50 |
| CUB 候选点距可见眼 ≤ 3 像素 / Point within 3 px of a visible eye | 5,623 | 510 (9.07%) | 1,476 (26.25%) | +17.18 |
| Open Images 鸟框内命中 / Point inside a bird box | 593 | 295 (49.75%) | 246 (41.48%) | -8.26 |
| COCO 鸟框内命中 / Point inside a bird box | 125 | 27 (21.60%) | 25 (20.00%) | -1.60 |
| MBAOD 鸟框内命中 / Point inside a bird box | 471 | 206 (43.74%) | 150 (31.85%) | -11.89 |
| 其中小鸟画面 / Small birds only (MBAOD subset) | 136 | 34 (25.00%) | 44 (32.35%) | +7.35 |
| 飞机图出现候选 ↓ / Candidate on aircraft images ↓ | 855 | 384 (44.91%) | 191 (22.34%) | -22.57 |
| MBAOD 未标鸟画面出现候选 ↓ / Candidate without a bird label ↓ | 2,987 | 942 (31.54%) | 619 (20.72%) | -10.81 |

表中为命中或触发的图数及占比，漏检也计入分母。↓ 表示越低越好。变化按原始计数计算。画面为 384×256 像素。鸟头命中要求主体中心距标注头部中心不超过 5 像素和头部标注尺寸 35% 中的较大值。鸟框内命中按主体中心落在任一标注鸟框内计算。小鸟子集的所有鸟框长边均不超过 28 像素。飞机图来自 Open Images 和 COCO，有飞机标注且无鸟类标注。

v0.35.0 没有独立鸟眼模型，眼距按主体中心计算。v0.36.0 在眼点通过单帧检查时用眼点，否则沿用主体中心。新版仅用主体中心就有 1,388 张落在眼睛 3 像素内，加入眼点后净增 88 张。部分图片曾用于开发评估。这组数据衡量候选位置，未模拟跨帧跟踪、原厂选眼或镜头合焦。

Counts and percentages include missed detections in the denominator. Lower is better for ↓. Changes use unrounded rates. At 384×256 pixels, a head hit places the subject center within 5 pixels or 35% of the labeled head size, whichever is larger. A bird-box hit places that center inside any labeled bird box. In the small-bird subset, no bird box exceeds 28 pixels on its longer side. Aircraft images from Open Images and COCO have aircraft labels and no bird labels.

For the eye-distance row, v0.35.0 used the subject center because it had no separate eye model. v0.36.0 used the eye point if it passed the single-frame checks and the subject center otherwise. The new subject center alone scored 1,388 hits. Eye refinement added 88 net hits. Some images were previously used in development evaluations. These results measure candidate positions and exclude tracking, native eye selection and lens focusing.

## v0.32.0 双 EXPEED 6 / Dual EXPEED 6

在 `1.70-r5` 宿主上，按[安装说明](quick-start.md#复制模块)将完整卡载包放在同一张卡的根目录。副 E6 按当前 AF 模式执行鸟身和鸟头、飞机或车辆检测。主 E6 负责鸟眼定位、取帧、跟踪、显示和提交原厂 AF。使用 `1.70-r4` 或仅加载主模块时，全部检测均由主 E6 执行。 [飞机 AF](aircraft-af.md) · [车辆 AF](vehicle-af.md)

On host `1.70-r5`, follow the [installation guide](quick-start.md#copy-the-module) to copy the complete package to the root of the same card. The second EXPEED 6 runs bird-body and head detection, aircraft detection, or vehicle detection according to the selected AF mode. The main processor localizes bird eyes, captures frames, tracks the subject, displays the box, and submits results to the camera's autofocus. On `1.70-r4` or when only the main module loads, the main processor runs all stages. [Aircraft AF](aircraft-af.md#english) · [Vehicle AF](vehicle-af.md#english)

从源码生成配对模块 / Build both modules from source

```powershell
python -B extensions/build_modules.py --output artifacts/Z72APP.BIN --slave-output artifacts/Z72SLV.BIN
```

## 实机画面 / On-camera examples

以下四张照片记录了早期版本对着屏幕上的鸟图取景时显示的识别框。黄色框表示识别位置，宽区域画面中的红色框表示搜索范围。

These four photos show live-view detection boxes from an earlier version while the camera was pointed at bird images on a screen. Yellow marks the detection, and red marks the wide-area search region.

| 自动区域 AF（鸟） / Auto-area AF (birds)                                                                          | 自动区域 AF（鸟） / Auto-area AF (birds)                                                                                 |
| ----------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------ |
| ![冠羽鸟的头部出现黄色识别框 / Yellow detection box on a crested bird](images/bird-af/auto-area-crested-bird.png) | ![岩石上鸟的眼部附近出现黄色框 / Yellow box near the eye of a bird on a rock](images/bird-af/auto-area-bird-on-rock.png) |

| 宽区域 AF（鸟） / Wide-area AF (birds)                                                                                                                       | 宽区域 AF（鸟） / Wide-area AF (birds)                                                                                                                     |
| ------------------------------------------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| ![绿底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a green background](images/bird-af/wide-area-green-background.png) | ![蓝底画面里的红色搜索区域及黄色识别框 / Red search area and yellow detection box against a blue background](images/bird-af/wide-area-blue-background.png) |

| 小鸟近景 / Small bird close-up | 黄色鸟头识别框 / Yellow bird-head box |
| --- | --- |
| ![鸟头附近有黄色识别框，外侧是红色宽区域框 / Yellow detection box near the bird’s head inside the red wide-area frame](images/bird-af/z72s0032.png) | ![黄色识别框覆盖鸟头和眼睛 / Yellow detection box covering the bird’s head and eye](images/bird-af/z72s0033.png) |

| 枝叶间的鸟 / Bird among branches | 船边的鸟 / Bird by a boat |
| --- | --- |
| ![自动区域 AF 下，枝叶间的鸟头出现红框 / Red box on a bird’s head among branches in auto-area AF](images/bird-af/z72s0034.png) | ![宽区域 AF 下，船边的鸟出现黄色识别框 / Yellow detection box on a bird by a boat in wide-area AF](images/bird-af/z72s0035.png) |

## 版本更新 / Version history

### v0.39.0

- 宽区域鸟类 AF-C 在半按快门、按住 AF-ON 和拍摄期间持续复核鸟头，减少退回大框的情况。此项改进无需开启[主体识别 AF 防遮挡](subject-af-shield.md)。[实测数据](#v0381)
- Wide-area bird AF-C now rechecks the head during shutter half-press, AF-ON and capture to reduce fallback to the full area box. This works even with [Subject AF occlusion guard](subject-af-shield.md#english) off. [Test results](#v0381)

### v0.37.0 宽区域与跟随 / Wide-area AF and tracking

- 宽区域 AF-S 和 AF-C 支持鸟头位移校正和测距选点，AF-C 连拍时额外复核鸟头。副 E6 增加飞鸟跟随与停栖小鸟补检。 [使用说明和数据](#v0370)
- Wide-area AF-S and AF-C correct small head movements and prioritize valid focus points. AF-C also rechecks the head during bursts. The companion adds flight tracking and checks for perched birds. [Usage and results](#v0370)

### v0.36.0

- 更新鸟身、鸟头与远距离小鸟联合检测模型。自动区域、宽区域和设为鸟类的 C1／C2 新增独立鸟眼定位和原厂选眼。 [运行方式与日志](#v0360-鸟眼定位--bird-eye-localization)
- Updated the joint detector for bird bodies, heads and distant birds. Auto-area, wide-area and C1/C2 set to Birds now support a separate eye model and native eye selection. [Operation and timing logs](#v0360-鸟眼定位--bird-eye-localization)

### v0.33.0

- 主侧取到帧后用事件唤醒鸟类推理任务。R5 的副 E6 推理期间，主 E6 最多预留一帧待处理。搜索和重捕获时的最短采样间隔为 32 ms，已有有效跟踪时为 65 ms。
- The main processor signals the Bird AF task when a frame is ready. On R5, it can queue one frame while the second EXPEED 6 runs inference. The minimum capture interval is 32 ms during search and reacquisition and 65 ms while a track is valid.

同机位实机对照使用同一份优化主模块，开机恢复宽区域 AF（鸟）。安装副模块后，AF 候选所用的源帧明显更新。本次首框在主侧回退时较早，两轮首次记录到按住 AF-ON 时的对焦状态不同。

The on-camera comparison used the same optimized main module and camera position, with Wide-area AF (birds) restored at startup. The companion delivered AF candidates from more recent frames. The first box appeared earlier in the main-only run. The focus states differed when AF-ON was first recorded.

| 指标 / Metric                                                             | 装副模块 / With companion | 主模块单独运行 / Main only |
| ------------------------------------------------------------------------- | ------------------------: | -------------------------: |
| 派工到推理结果，平均 / Mean dispatch-to-result time                       |          38.1 ms（50 次） |          100.3 ms（29 次） |
| `0x203` AF 候选源帧帧龄，中位数 / Median source-frame age at AF handoff |                    101 ms |                     365 ms |
| 恢复鸟类区域到首框提交 / Bird-area restore to first box submission        |                    571 ms |                     229 ms |
| 首个记录到按住 AF-ON 的作业到首候选 / First AF-ON job to first candidate  |                    196 ms |                     198 ms |

这组数据比较副侧推理与主侧回退。屏幕刷新和镜头合焦需要另行测量。

The results compare companion inference with main-processor fallback. Screen refresh and lens focus acquisition require separate measurements.

### v0.32.0

- 鸟类 AF 结合鸟身置信度和位置筛选鸟头候选，减少背景误框和锁偏。已通过离线回放验证。使用 `1.70-r5` 宿主时，可用副 E6 进行鸟身和头眼检测。[安装与构建](#v0320-双-expeed-6--dual-expeed-6)
- Bird AF uses body confidence and position to screen head candidates, reducing background detections and misplaced locks in offline replay. Host firmware `1.70-r5` supports bird-body and head detection on the second EXPEED 6. [Setup and build](#v0320-双-expeed-6--dual-expeed-6)
- 训练集新增火烈鸟、家朱雀、环嘴鸥和美洲金翅雀。
- Added flamingos, House Finches, Ring-billed Gulls, and American Goldfinches to the training set.

#### 双 E6 验证 / Dual EXPEED 6 verification

鸟眼专用副模块在 CFexpress 实机两轮的平均推理耗时分别为主 E6 **110.2 ms**（75 次）和副 E6 **35.9 ms**（507 次）。从首框所用的源帧到提交，分别为 182 ms 和 113 ms。从首个合格取景作业到提交首框分别为 1.892 秒和 6.202 秒。后屏流畅度未直接测量。三模型共用副模块在 ARM 回放的 65 组鸟眼帧和区域中复现了相同的主副侧输出。

In two on-camera CFexpress runs with the bird-only companion, inference averaged **110.2 ms** on the main EXPEED 6 (75 requests) and **35.9 ms** on the second (507 requests). Submitting the first box took 182 ms and 113 ms from its source frame, respectively. From the first eligible live-view job, it took 1.892 s and 6.202 s, respectively. The tests did not measure screen smoothness directly. The shared companion matched the main processor's output across 65 bird frame-and-region cases in ARM replay.

### v0.30.0

- 改用整帧粗检加鸟头定位的两级模型。
- Switched to a two-stage model that searches the full frame for candidate birds and then localizes the head.

#### 离线定位 / Offline localization

以 384×256 灰度图进行单帧定点回放，使用发布模型的鸟头分数门槛 −425（Q9）。1 以候选点落在任一鸟身标注框内为命中。2 以候选点到标注鸟头中心的距离不超过 5 像素与头部标注跨度 35% 中的较大值为命中。3 无鸟帧统计误框。以下结果来自小规模样本，衡量单帧定位，实机追焦和镜头合焦另行验收。

The fixed-point replay used single 384×256 grayscale frames and the shipped Q9 head threshold of −425. On 1, a hit is a candidate point inside any annotated bird box. On 2, a hit is within the greater of 5 pixels or 35% of the annotated head span from the center. 3 measures false detections on bird-free frames. These small samples measure offline localization.

| 数据集 / Dataset              | 帧数 / Frames |  命中 / Hits | 错框或误报 / Wrong or false | 无输出 / No candidate |
| ----------------------------- | ------------: | -----------: | --------------------------: | --------------------: |
| 1 留出 / Holdout              |           128 | 83（64.84%） |                           6 |                    39 |
| 2 留出 / Holdout              |            24 | 11（45.83%） |                           5 |                     8 |
| 3 Test Clean 无鸟 / Bird-free |            32 |           — |                10（31.25%） |                    22 |

### v0.29.0

- 改用单级鸟头识别。取景时跟随已识别的鸟头，跟丢后重新搜索。支持照片 AF-S／AF-C 和 AF-ON。
- Switched to a single-stage bird-head detector. It tracks the detected head in live view and resumes searching when the target is lost. Supports photo AF-S, AF-C, and AF-ON.

### v0.28.2

#### 定位测试 / Localization results

固定点模型在 1,447 张 CUB 留出图上定位到 755 个带标注的鸟头，另有 489 张出框但落在标注容差外。在 FBD 留出的 823 个无鸟帧上，34 帧出现误框。阈值只用训练划分选定。

The fixed-point model correctly localized 755 heads on 1,447 held-out CUB images. On 489 other images, the accepted box was outside the annotation tolerance. It also produced false boxes on 34 of 823 held-out FBD frames without birds. The confidence threshold was selected on the training split.

跟随回放使用相机采集的灰度取景帧，模拟亮度变化、连续位移和遮挡。跟随器在目标移出后撤框，收到新的检测结果后重新建立跟随。实际合焦取决于相机的对焦结果。

Tracking replay applied brightness changes, motion, and occlusion to a grayscale frame captured by the camera. The tracker cleared the box when the target disappeared and resumed tracking after a new detection. Actual focus depends on the camera's autofocus result.

### v0.28.1

- 扩大可识别的鸟类范围，并新增照片 AF-S 支持。待机取景可显示识别框，按 AF-ON 可单次对焦。适用于自动区域、宽区域及设为鸟类的 C1／C2。
- Expanded the range of recognized birds and added photo AF-S support. Live view shows detection boxes, and AF-ON focuses once. This applies to auto-area, wide-area, and C1/C2 presets set to Birds.

### v0.28.0

- 照片 AF-C 新增宽区域和自动区域鸟类识别，支持取景识别框、AF-ON、C1／C2 和 f2 AF 区域快捷切换。
- Added wide-area and auto-area bird detection in photo AF-C, with live-view detection boxes, AF-ON focusing, C1/C2 presets, and f2 AF-area shortcuts.
