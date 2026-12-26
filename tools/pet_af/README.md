# 猫狗识别模型 / Pet AF models

## v0.45.0 · Gen4 V8

机内使用 [#61](https://github.com/JKWTCN/z7ii-extensions/pull/61) 的统一猫狗模型。副 E6 的[两阶段推理](../../extensions/plugins/pet_af/pet_twostage_infer.h)使用[第一阶段权重](../../extensions/plugins/pet_af/pet_twostage_s1_weights.h)和[第二阶段权重](../../extensions/plugins/pet_af/pet_twostage_s2_weights.h)。菜单、配置迁移和实机数据见[增强动物识别](../../docs/enhanced-animal-detection.md)。

The camera uses one Gen4 V8 model for cats and dogs. The training scripts and Gen3 measurements below cover earlier models. [Camera setup and results](../../docs/enhanced-animal-detection.md#english)

## v0.44.0 · Gen3 串联模型（`gen3_cascade_s8_w16`）

**Gen3 串联**模型用于从尼康 Z 7II 的 `384×256` 灰度取景帧中检测猫（含野生猫科）或狗（含深色毛发、长嘴与毛遮眼犬种），输出头部/眼部对焦点与框信息。全部网络以纯整数定点数（**零浮点、零 `libm`、零堆分配、零 `__aeabi_*`**）运行在单一 `pet_af` 从核插件内，菜单提供英文三选一开关 **`Enhanced animal detection` → `OFF` / `Cat` / `Dog`**（`PETMODE.CFG` 保存 `0/1/2`），并保留副核 → 主控 → `Z72DGxxx.LOG` 的 Q9 遥测通道。

Gen3 的菜单和权重对应 v0.44.0。下文中的猫、狗分档和分数门限仅适用于旧版。

## 一、实现方式与架构

菜单选定物种后，主控通过 `mailbox->request.source_tick` 透传模式（`1 = Cat`、`2 = Dog`），**零 mailbox 布局扩张**：

1. **Stage 1 — `body_v4_felid_kd`（8,036 参数，`5ch` 输入）**
   - 在完整 `384×256` 灰度帧上粗检宠物全身框。
   - 命中 `>= -760` 且宽高 `>= 16` 后，外扩 **`+28%` 边距并保持 `3:2` 等比**，通过**无除法 LUT 缩放**（`pet_crop_resize_roi`，消除每帧 `98,304` 次软除法）裁剪放大回 `384×256` ROI。
2. **Stage 2 — 物种专精 `8ch S8` 宽头部网络（各 17,544 参数，`2.63 M MACs`）**
   - **`Cat (1)`**：`head_cat_s8_w16_kd`（训练含 `Oxford-IIIT Pet`、`CatFLW`、`CAT Dataset`、`AnimalWeb` 32 种野生猫科、`AP-10K` 侧面猫科，配 `2× OpenImages V7` 难负样本与 `55k` 教师蒸馏）。
   - **`Dog (2)`**：`head_dog_s8_w16_v2`（训练含 `Tsinghua Dogs`、`Oxford-IIIT Pet`、`DogFLW`、`AnimalWeb` 41 种犬科、`AP-10K` 犬科，并对暗毛 `Q0–25`、`17` 个难犬种与 `OpenImages V7` 难负样本加权 `2×` 与 `55k` 教师蒸馏）。
3. **Stage 3 — 物种专精眼部网络（各 14,402 参数，`36ch / 8bk`）**
   - 仅在 `head_best >= -800` 时对 `32×32` 头部裁剪运行子像素眼部热力图：
     - **`Cat (1)`**：`eye_w36b8_cat`（FLW `4.02 px / 70.10% both≤5px`）
     - **`Dog (2)`**：`eye_w36b8_dog`（FLW `5.71 px / 56.90% both≤5px`）

### 关键底层实现（`extensions/plugins/pet_af/`）

- **像素级 8 通道 S8 特征（`pet_s8_input()`）**：对每个 `8×8` 像素块提取 4 个 `4×4` 子块均值 `q0..q3`（减 `512`）、像素级局部对比度 `4*(hi-lo)`、水平/垂直梯度以及相对块内最小值的亮差；ARM 4 字节对齐时走 `usada8` / `usub8` / `sel` SIMD 路径，并**零 `memcpy` 直写 `hw_in`**。
- **纯整数加速卷积（`pet_fast_conv.h`）**：
  - `pet_fast_conv_pw_tiled`：L1D 分块 1×1 点卷积（外层 4 输出通道复用权重块）。
  - `pet_fast_conv_dw`：`zero[72]` 支持最高 `72ch` 的 3×3 深度卷积，采用前置步进滑窗 + `smlabb`/`smlatt` 双通道累加 + `usat #13` / `pkhbt lsl #16` 打包写回。
- **互斥生命周期超级 `union BSS`（`super_ws`）**：`roi_frame` 与 `fine_a/b` 复用、`hw_in` 与 `deep_a` 复用、Stage 3 眼部工作区复用同一段静态缓冲，实测 **`sizeof(super_ws) = 179,712 B`（`175.5 KiB`）**。
- **机内门限与几何策略（`head.c` / `pet.c` / `pet_af_cascade_v2.h`）**：
  - `PET_BODY_DISPLAY_GATE_Q9 = -760`
  - `PET_HEAD_DISPLAY_CAT_Q9 = -900`（峰值猫甜点，兼顾小猫/小小猫）
  - `PET_HEAD_DISPLAY_DOG_Q9 = -740`（实机验证甜点）
  - `PET_EYE_STAGE_GATE_Q9 = -800`
  - `PET_EYE_LOCK_TEST_Q9 = 200`
  - `pet_eye_geometry_ok()`：对称眼距校验 `[0.08, 0.90] * anchor_side_px`。
  - `clamp_box()`：将贴边头框按中心对称夹紧到 `[0..383] × [0..255]`，最小头框放宽至 `12×12`。

## 二、当前模型性能（识别率 / 召回率 / 量化与真机表现）

### 1. 离线 QAT Q9 指标

| 模块 / 模型 | 参数量 | `VAL AP50`（分源） | `TEST AP50` | `FLW` AP50 | `Recall@50`（标定门限） | `iou_med` |
|---|---:|---|---:|---:|---|---:|
| **`body_v4_felid_kd`** | 8,036 | `0.6560`（`ap10k_felid 0.6000`、`oxford 0.7073`、`stanford 0.7151`、`tsinghua 0.7778`） | — | — | — | `0.640` |
| **`head_cat_s8_w16_kd`** | 17,544 | `0.3408`（`oxford 0.6887`、`cat_ds 0.4718`、`aw_felid 0.0696`、`ap10k_felid 0.0460`） | **`0.4356`** | **`0.6263`** | **`55.52%`** @`-702` / **`61.21%`** @`-734` | **`0.6253`** |
| **`head_dog_s8_w16_v2`** | 17,544 | `0.3394`（`oxford 0.5207`、`tsinghua 0.5105`、`aw_canid 0.0410`、`ap10k_canid 0.0584`） | **`0.1527`** | **`0.6326`** | **`34.05%`** @`-562` / **`43.10%`** @`-603` | **`0.6326`** |
| **`eye_w36b8_cat` / `dog`** | 14,402 | — | — | — | 猫 `4.02 px`（`70.10% ≤5px`） / 狗 `5.71 px`（`56.90% ≤5px`） | — |

- **暗毛/深浅色均衡（`FPR 10%` 同口径）**：
  - **猫 (`CatFLW @ -702`)**：暗毛 `Q0–25` 召回 **`59.2%`**，浅毛 `Q75–100` 召回 **`50.0%`**（`gap = -9.15 pp`）。
  - **狗 (`DogFLW @ -562`)**：暗毛 `Q0–25` 召回 **`37.9%`**，浅毛 `Q75–100` 召回 **`43.1%`**（`gap = +5.17 pp`）。
- **C11 vs PyTorch QAT 一致性校验**（5 帧极端/随机输入）：
  - `pet_s8_input`：**`0 mismatches`**
  - 端到端 `max_abs_diff = 2`（Q9 LSB）、`top_cell = 5/5`、猫 `peak_diff = 0`、狗 `peak_diff ≤ 1`。
  - ARM Cortex-A7 编译（`-Wall -Wextra -Werror`）：**0 警告、0 错误、0 未定义符号**。

### 2. Z 7II 真机实测表现（`24–70mm f/4 @ 50–70mm`，`AF-S + AF-C`）

全程 `master=none / slave=none / peer_timeouts=0`、`dbg_reports` 与 `slave_runs` 100% 一一对应：

| 档位 | 运行帧数 | `slave_avg` / `max` | `dbg_head_pass` | `valid_heads` | `dbg_eye_ran` / `lock` | `confirmed` / `applied` | `peer_cancelled` |
|---|---:|---:|---:|---:|---:|---:|---:|
| **`mode=dog`** (`-740`, `Z72DG022`) | 928 | **`37.4 / 57.1 ms`** | **`144 (15.5%)`** | **`144 / 144 (100.0%)`** | **`144 / 3`**（`max=+376`） | **`50 / 51`** | `125 (13.5%)` |
| **`mode=cat`** (`-780` 采样, `023−022`) | 336 | **`34.9 ms`** | `15 (4.5%)` | **`15 / 15 (100.0%)`** | `11 / 0` | `4 / 6` | `77 (22.9%)` |

*（注：上表猫档数据采自 `-780` 门限下，直方图 `ge_m900=41`；**Gen3 最终默认已将猫门限放宽至 `-900`、`eye_stage` 放宽至 `-800`**，以进一步释放小猫/小小猫的召回与眼部触发。）*

## 三、副处理器遥测（`reply->work` → `Z72DGxxx.LOG`）

复用 64 字节共享 mailbox 中 `PET` 的 `reply->work`（`Z72_PET_WORK_TAG = 0x32544550u`，定义于 `extensions/sdk/core/subject_af_peer.h`）：

- `rows`：`[15:0]` = `int16_t body_q9`，`[31:16]` = `int16_t head_q9`
- `assisted`：`[15:0]` = `int16_t eye_l_q9`，`[31:16]` = `int16_t eye_r_q9`
- `core_mask`：`bit0` `body_pass`、`bit1` `head_pass`、`bit2` `eye_ran`、`bit3` `eye_lock`、`bit4` `geom_ok`、`bit6..5` `state`
- `target`：`[15:0]` = `cx`，`[31:16]` = `cy`

导出日志 `[pet_af]` 段标识为 **`model=gen3_cascade_s8_w16`**，包含 `mode=cat/dog/off`、头部 Q9 直方图（`ge_m900` / `m840` / `m800` / `m720` / `m600`）与峰值快照。

## 四、总结与文件清单

- **核心总结**：Gen3 串联通过 **像素级 `8ch S8` 特征 + `17.5k` 物种专精宽头 + `55k` 教师蒸馏 + `2×` 难负样本/暗毛加权**，同时解决了深色毛发识别偏弱、长嘴/毛遮眼犬种与野生猫科覆盖不足的问题；配合 **`super_ws` 互斥 `union BSS`、无除法 LUT ROI 裁剪、ARM SIMD `pet_s8_input` 与 `pet_fast_conv`**，在真机 Z 7II 上稳定跑出 **`34.9–37.4 ms`**、**`100%` 有效框通过率**与零超时。
- **机内源码与权重（`extensions/plugins/pet_af/`）**：
  - `head.c`、`pet.c`、`pet.h`、`menu.c`、`pet_af_cascade_v2.h`、`pet_fast_conv.h`
  - `body_v4_felid_kd_weights.h`、`head_cat_s8_w16_kd_weights.h`、`head_dog_s8_w16_v2_weights.h`、`eye_w36b8_cat_weights.h`、`eye_w36b8_dog_weights.h`

## 五、数据集许可说明

- `Oxford-IIIT Pet`：`CC BY-SA 4.0`
- `COCO 2017`：`CC BY 4.0`（标注）
- `Stanford Dogs` / `Tsinghua Dogs` / `CAT Dataset` / `AnimalWeb` / `Open Images V7` / `AP-10K`：见各自来源条款
- `CatFLW` / `DogFLW`：**`CC BY-NC 4.0`**（仅限非商业研究；仓库不包含原始图像）
