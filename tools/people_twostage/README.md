# 人物两阶段纯整数 AF 模型训练与导出工具

本目录提供 Z 7II 机内现行两阶段人物识别模型（`extensions/plugins/people_af/people_twostage_*`）的开源训练、数据准备与定点导出脚本，复用 `bird_twostage_conv.h` 纯 `int16` Q9 ARMv7 整数 SIMD 内核（副核 Cortex-A7 顺序执行全幅 S4 Stage 1 + Stage 2，空帧短路，真机实测搜索平均 `51 ms`）。

## 网络结构

- **Stage 1（`PeopleStage1S4`，21 层全幅 `96×64×4` S4 + RepDW + 双尺度 `P3/P4` 头脸检测）**：`s4_ch=16, p3_ch=24, p6_ch=96`，在 `P3 (48×32)` 与 `P4 (24×16)` 输出 12 通道（人头 `[0..4]`、人脸 `[5..9]`、保留 2 通道对齐 `bird_dot4`）；部署前在 CPU `float64` 下无损融合 RepDW。
- **Stage 2（`PeopleStage2Rect`，14 层单分支 `ConvNorm`，禁 RepDW）**：输入经机内一致暗光增益与 `pixel_unshuffle(2)` 处理的 `48×48` ROI，输出 `24×24×13`（导出 C 权重时末尾补零对齐至 16 通道：矩形人头精修 `[0..4]`、左眼 `[5..7]`、右眼 `[8..10]`、双眼解耦可见性 `[11..12]`）。

## 目录文件说明

- `q9_ops.py`：纯 `int16` Q9 算子、RepDW 融合、BN 折叠与防溢出审计、防移位软正则、权重重排。
- `model.py`：`PeopleStage1S4`、`PeopleStage2Rect`、与机内 `people.c` 逐位一致的两档暗光增益 `apply_portrait_gain_*`、零除法 `48×48` ROI 裁剪及逐位等价整数推理器 `FixedPeopleStage1Runner` / `FixedPeopleStage2Runner`。
- `prepare.py`：基于 `WIDER_train` / `WIDER_val` / `retinaface_gt_v1.1` / `CrowdHuman`（必选）及至少一套跨域负样本（`COCO2017`、`fgvc-aircraft-2013b`、`StanfordCars`、`CUB_200_2011`）的 64-bit `dHash+pHash` 去重数据准备。
- `train_stage1.py`：Stage 1 全幅 S4 双尺度 FP32 + 冻结 BN STE-QAT 训练。
- `train_stage2.py`：基于 Stage 1 定点输出与机内一致暗光增益挖掘 `48×48` ROI 并训练/QAT Stage 2 矩形头框与双眼精修网络。
- `export.py`：将 Stage 1 与 Stage 2 权重导出为纯 ASCII CRLF C 头文件 `people_twostage_stage1_weights.h` 与 `people_twostage_stage2_weights.h`（强制检查全层 `weight_shift ≥ 11` 与 32-bit 累加器 `< 100%`，并自动将 Stage 2 输出头由 13 通道补零对齐至 16 通道）。

## 复现与导出步骤

在仓库根目录运行（Python 3.12、PyTorch、NumPy、OpenCV）：

```powershell
$python = 'python'
$dataset = 'path/to/datasets'
$run = 'artifacts/people-twostage'

# 1. 准备去重数据集
& $python -B tools/people_twostage/prepare.py --dataset-root $dataset --out-dir "$run/data"

# 2. 训练 Stage 1（21 层全幅 S4 双尺度 + 冻结 BN STE-QAT）
& $python -B tools/people_twostage/train_stage1.py --data-dir "$run/data" --out-dir "$run/stage1" --epochs 48 --qat-epochs 6

# 3. 挖掘 48x48 ROI（含机内一致暗光增益）并训练 Stage 2（14 层单分支头+双眼 + 冻结 BN STE-QAT）
& $python -B tools/people_twostage/train_stage2.py --data-dir "$run/data" --stage1 "$run/stage1/stage1_best.pt" --out-dir "$run/stage2" --epochs 36 --qat-epochs 6

# 4. 导出定点权重头文件到插件目录
& $python -B tools/people_twostage/export.py --stage1 "$run/stage1/stage1_best.pt" --stage2 "$run/stage2/stage2_best.pt" --out-dir extensions/plugins/people_af
```

导出后可使用 LLVM 20 编译成对固件包验证：

```powershell
& $python -B extensions/build_modules.py --output artifacts/Z72APP.BIN --slave-output artifacts/Z72SLV.BIN
```
