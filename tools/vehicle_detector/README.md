# Z 7II 车辆检测模型（全幅 S4 双尺度 P3/P4）

模型用于从尼康 Z 7II 的 `384×256` 灰度取景帧中检测机动车辆（轿车、卡车、巴士、摩托车、火车等）并输出中心坐标、框宽高与 Q9 置信分数。采用 24 层全幅 S4（`96×64×4` pixel-unshuffle）+ RepDW 骨干 + 双尺度 `P3`（`48×32`, `4–240 px`）/ `P4`（`24×16`, `64–420 px`，含 `p4_ctx`）+ 宽范围 `[-0.5, +1.5]` 中心偏移结构，复用 `extensions/plugins/bird_af/bird_twostage_conv.h` 纯 `int16` Q9 ARMv7 整数 SIMD 内核（`37,168` 参数 / `74.4 KB`、`5.77M` MACs、`288.0 KiB` 静态 union BSS，Unicorn Cortex-A7 `11.65M` 指令/帧）。

## 目录文件说明

- `q9_ops.py`：纯 `int16` Q9 定点算子、RepDW 重参数化融合（CPU `float64` 验证）、BN 折叠与防溢出审计、防移位软正则及 `bird_twostage_conv.h` 权重打包工具。
- `model.py`：`VehicleS4Dual` 模型定义、宽偏移整数 LUT 解码器及逐位等价的 `FixedVehicleRunner`。
- `prepare.py`：多域零泄漏数据准备脚本（64-bit `dHash+pHash` + 水平翻转去重、OpenImages V7 34-MID 车辆/零部件黑名单与 `IsDepiction`/`IsGroupOf`/`IsInside` 过滤、COCO 排除 `bicycle`/`boat`/`iscrowd` 出负池、FGVC 20px 版权条双哈希、MBAOD `.rf.` 隔离；排除含地面汽车标注的 `KI4Flight`）。
- `train.py`：FP32 训练（像素级 2×2 Mosaic + 非天空小车羽化合成 + 1.25× P3 加权双尺度 Focal/GIoU + 24 层折叠权重防移位正则 + 定点分域难负例挖掘）+ 冻结 BN 低学习率 STE-QAT + `cross_cal_neg` 独立标定 `p4_off` 与 `gate`。
- `export.py`：将训练好的 `.pt` 权重导出为纯 ASCII CRLF C 头文件 `extensions/plugins/vehicle_af/vehicle_weights.h`（强制校验全层 `weight_shift ≥ 11`、`|w| ≤ 32767`、32-bit 累加器 `< 100%`）。

## 环境与数据集

在仓库根目录运行，需要 Python 3.12、PyTorch（建议 CUDA）、NumPy、OpenCV、SciPy 与 PyYAML（使用 OpenImages V7 时）。

核心必选数据集（放置于 `<dataset-root>` 下）：
- `CompCars/data/`（web-nature `image/`、`label/`、`train_test_split/classification/test.txt`）
- `StanfordCars/`（`cars_train/`、`cars_test/`、`devkit/cars_{train,test}_annos.mat`）
- `MBAOD/`（`Train - V1 - Clean` / `Valid`（图片目录拼写 `Vaild`））

可选扩展数据集（检测到目录存在时自动纳入多域训练与跨域负样本校准）：
- `COCO2017/`、`openimages-v7-person-vehicle-animal-yolo/`、`openimages-v7-bird-airplane-yolo/`、`fgvc-aircraft-2013b/`、`CUB_200_2011/`

## 复现与导出步骤

```powershell
$python = 'python'
$dataset = 'path/to/datasets'
$run = 'artifacts/vehicle-s4-dual'

# 1. 准备零泄漏多域缓存（写入 $run/data）
& $python -B tools/vehicle_detector/prepare.py --dataset-root $dataset --out-dir "$run/data"

# 2. 训练 FP32 + 冻结 BN STE-QAT 并自动在 cross_cal_neg 标定 p4_off 与 gate
& $python -B tools/vehicle_detector/train.py --data-dir "$run/data" --out-dir "$run/run" --epochs 60 --qat-epochs 8

# 3. 导出定点权重头文件到插件目录（自动执行防溢出与 shift>=11 静态审计）
& $python -B tools/vehicle_detector/export.py --ckpt "$run/run/winner.pt" --out extensions/plugins/vehicle_af/vehicle_weights.h
```

如需单独微调工作点，可在导出时通过 `--gate` 与 `--p4-off` 覆盖标定值。

## 构建固件校验

使用 LLVM 20 编译主、副核功能镜像。请选择尚不存在的输出文件。实机加载前，请按[发布仓库的卡载模块构建步骤](https://github.com/JKWTCN/z7ii-extensions/blob/main/README.md#卡载模块)将镜像打包成配套的四个 BIN 文件。

```powershell
& $python -B extensions/build_modules.py --output artifacts/release-modules/Z72APP.BIN --slave-output artifacts/release-modules/Z72SLV.BIN
```

交付权重已完成 Host C11 逐位一致校验与 Unicorn Cortex-A7/A9 仿真一致校验。v0.45.0 已在 Z 7II（1.70-r5、15 MiB 副核）上验证车辆识别。副核完成 750 次推理，平均耗时 42.45 ms，主副核平均往返 51.64 ms，未发生超时或主核回退。
