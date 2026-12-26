# 鸟类两阶段纯整数 AF 模型训练与导出工具

本目录提供 Z 7II 机内现行两阶段鸟类识别模型（`extensions/plugins/bird_af/bird_twostage_*`）的开源训练、数据准备与定点导出脚本，复用 `bird_twostage_conv.h` 纯 `int16` Q9 ARMv7 整数 SIMD 内核（副核 Cortex-A7 顺序执行 Stage 1 + Stage 2，空帧短路，真机实测平均 `34.5 ms`）。

## 网络结构

- **Stage 1（`BirdStage1`，19 层，8ch S8 + RepDW + `P3=20` + `fpn_p3_smooth` + `P6=96`）**：输入 `48×32×8` Q9 方向/暗斑特征，输出 `48×32×12`（鸟身 `[0..4]`、鸟头 `[5..8]`、小鸟 `[9..11]`），训练时使用 RepDW 多分支，部署前在 CPU `float64` 下无损融合为标准 `ConvNorm`。
- **Stage 2（`BirdStage2`，15 层单分支 `ConvNorm`，禁 RepDW）**：输入 `48×48` 灰度 ROI（经 `pixel_unshuffle(2)` -> `24×24×4`），输出 `24×24×8`（鸟头精修 `[0..3]`、鸟眼定位与可见性 `[4..7]`）。

## 目录文件说明

- `q9_ops.py`：纯 `int16` Q9 算子、RepDW 融合、BN 折叠与防溢出审计、防移位软正则、权重重排。
- `model.py`：`BirdStage1`、`BirdStage2`、零除法 `48×48` ROI 裁剪及逐位等价整数推理器 `FixedBirdStage1Runner` / `FixedBirdStage2Runner`。
- `prepare.py`：基于 `CUB_200_2011`（必选）及至少一套跨域负样本集（`COCO2017` / `fgvc-aircraft-2013b` / `StanfordCars` / `WIDER_train`，以及可选 `nabirds`）的 64-bit `dHash+pHash` 去重数据准备。
- `train_stage1.py`：Stage 1 多域 FP32 + 冻结 BN STE-QAT 训练。
- `train_stage2.py`：基于 Stage 1 定点输出挖掘难负例 `48×48` ROI 并训练/QAT Stage 2 鸟头与鸟眼精修网络。
- `export.py`：将 Stage 1 与 Stage 2 权重导出为纯 ASCII CRLF C 头文件 `bird_twostage_stage1_weights.h` 与 `bird_twostage_stage2_weights.h`（强制检查全层 `weight_shift ≥ 11` 与 32-bit 累加器 `< 100%`）。

## 复现与导出步骤

在仓库根目录运行（Python 3.12、PyTorch、NumPy、OpenCV）：

```powershell
$python = 'python'
$dataset = 'path/to/datasets'
$run = 'artifacts/bird-twostage'

# 1. 准备去重数据集
& $python -B tools/bird_twostage/prepare.py --dataset-root $dataset --out-dir "$run/data"

# 2. 训练 Stage 1（19 层 8ch S8 RepDW + 冻结 BN STE-QAT）
& $python -B tools/bird_twostage/train_stage1.py --data-dir "$run/data" --out-dir "$run/stage1" --epochs 38 --qat-epochs 6

# 3. 挖掘 48x48 ROI 并训练 Stage 2（15 层单分支鸟头+鸟眼 + 冻结 BN STE-QAT）
& $python -B tools/bird_twostage/train_stage2.py --data-dir "$run/data" --stage1 "$run/stage1/stage1_best.pt" --out-dir "$run/stage2" --epochs 32 --qat-epochs 6

# 4. 导出定点权重头文件到插件目录
& $python -B tools/bird_twostage/export.py --stage1 "$run/stage1/stage1_best.pt" --stage2 "$run/stage2/stage2_best.pt" --out-dir extensions/plugins/bird_af
```

导出后可使用 LLVM 20 编译成对固件包验证：

```powershell
& $python -B extensions/build_modules.py --output artifacts/Z72APP.BIN --slave-output artifacts/Z72SLV.BIN
```
