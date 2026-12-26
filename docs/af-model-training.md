# AF 模型训练 / AF model training

从公开数据集训练鸟类、飞机、车辆和人物 AF 候选模型。以下命令在仓库根目录运行。自行下载所选任务的数据集，按表中结构解包，并把 `path/to/datasets` 换成你的数据根目录。每次实验使用新的 `artifacts/` 输出目录。

Train AF candidate models using datasets you download yourself. Run the commands from the repository root, arrange the datasets for your chosen task as shown below, and replace `path/to/datasets` with your data directory. Use a fresh output directory under `artifacts/` for each experiment.

## v0.45.0 鸟类和人物两阶段 AF / Two-stage bird and people AF

两套工具均按「准备数据 → 训练第一阶段 → 训练第二阶段 → 导出定点权重」运行。导出命令会写入对应插件的权重头文件。仅试验导出时，可将 `--out-dir` 指向实验目录。 [PR #65](https://github.com/JKWTCN/z7ii-extensions/pull/65)

Both pipelines prepare data, train the two stages in order, then export fixed-point weights. The examples write C headers into the plugin directories. To inspect an export separately, point `--out-dir` to your experiment directory.

- **鸟类 / Birds** — 使用 CUB-200-2011 和至少一组跨域负样本。第一阶段定位鸟身、鸟头和小鸟，第二阶段细化鸟头与眼点。 [数据与命令 / Training and export](../tools/bird_twostage/README.md)
- **人物 / People** — 使用 WIDER FACE、RetinaFace 标注、CrowdHuman 和跨域负样本。两阶段流程从 `CrowdHuman/Images/` 读取解压后的图片。 [数据与命令 / Training and export](../tools/people_twostage/README.md)

两套工具 README 末尾的编译命令生成主、副功能镜像。要在 Z 7 II 上试用新权重，请按[卡载模块构建步骤](../README.md#卡载模块)生成完整的四文件组合。

The build commands in the training guides produce the two feature images. To test new weights on a Z 7 II, follow the [card module build steps](../README.en.md#card-modules) to package all four BIN files.

## 环境 / Environment

使用 Python 3.12 和适合你的设备的 PyTorch。全帧鸟类检测、缩放微调和人物眼点训练使用 CUDA。鸟类视频预处理需要 PATH 中的 `7z`。定点回放需要 LLVM Clang。

Use Python 3.12 and a PyTorch build for your device. Full-frame bird detection, scale fine-tuning, and human eye training require CUDA. Put `7z` on PATH for bird video preparation and LLVM Clang on PATH for fixed-point replay. [PyTorch installation](https://pytorch.org/get-started/locally/)

```powershell
python -m pip install numpy opencv-python scipy pyyaml
```

## 数据集 / Datasets

各路径以数据根目录为起点。使用前请查看数据集的使用条款。 Paths are relative to the data directory. Check each dataset's terms before use.

| 数据集 / Dataset                                                                                                                                  | 目录和标注 / Expected layout                                                                                                                                                                                                                                 |
| ------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| [CUB-200-2011](https://www.vision.caltech.edu/datasets/cub_200_2011/)                                                                              | `CUB_200_2011/` 下的 `images/`、`parts/part_locs.txt`、`images.txt`、`bounding_boxes.txt` 和 `train_test_split.txt`                                                                                                                              |
| [GBDD-1433-2023](https://github.com/yangyangtiaoguo/GBDD-1433-2023)                                                                                | `GBDD1433-2023/annotaions/*.json`、`GBDD1433-2023/images_mhx/images_mhx/`                                                                                                                                                                                |
| [FBD-SV-2024](https://www.nature.com/articles/s41597-025-04872-6)                                                                                  | `FBD-SV-2024/` 下的 `videos/train/`、`videos/val/` 和 `VID/labels.rar`                                                                                                                                                                               |
| [MBAOD](https://data.mendeley.com/datasets/zfc8hndczp/1)                                                                                           | `MBAOD/Annotations/COCO/<split>/_annotations.coco.json` 和 `MBAOD/Images/<split>/`。分区为 `Train - V1 - Clean`、`Valid`、`Test - Clean`。验证图片目录拼作 `Vaild`。 The validation image folder is spelled `Vaild`.                           |
| [FGVC-Aircraft 2013b](https://www.robots.ox.ac.uk/~vgg/data/fgvc-aircraft/)                                                                        | `fgvc-aircraft-2013b/data/` 下的 `images/`、`images_box.txt` 和 `images_{train,val,test}.txt`                                                                                                                                                        |
| [KI4Flight](https://doi.org/10.5281/zenodo.14258778)                                                                                               | `KI4Flight_public_dataset/boundingboxes.json` 及 JSON 中的相对图片路径。 Keep the relative image paths listed in the JSON.                                                                                                                                 |
| [CompCars](https://mmlab.ie.cuhk.edu.hk/datasets/comp_cars/)                                                                                       | `CompCars/data/` 下的 web-nature `image/`、`label/` 和 `train_test_split/classification/test.txt`                                                                                                                                                    |
| [Stanford Cars 镜像 / Mirror](https://www.kaggle.com/datasets/rickyyyyyyy/torchvision-stanford-cars)                                               | `StanfordCars/` 下的 `cars_train/`、`cars_test/`、`devkit/cars_train_annos.mat`、`devkit/cars_test_annos.mat`。如只有 `cars_test_annos_withlabels.mat`，复制到最后一个位置。 Copy `cars_test_annos_withlabels.mat` to the last path if needed. |
| [CrowdHuman](https://www.crowdhuman.org/)                                                                                                          | `CrowdHuman/` 下的 `annotation_{train,val}.odgt`、`CrowdHuman_train*.zip`、`CrowdHuman_val*.zip`。保留 ZIP。 Leave the images in their ZIP archives.                                                                                                 |
| [WIDER FACE](http://shuoyang1213.me/WIDERFACE/) 与 [RetinaFace 标注 / Labels](https://www.dropbox.com/s/7j70r3eepe4r2g/retinaface_gt_v1.1.zip?dl=0) | `WIDER_train/images/`、`WIDER_val/images/`、`retinaface_gt_v1.1/train/label.txt`。人脸验证读 `retinaface_gt_v1.1/val/label.txt` 或 `wider_face_split/wider_face_val_bbx_gt.txt`。                                                                  |

## 鸟类 / Birds

使用 CUB、GBDD、FBD 和 MBAOD。从头训练 S4 鸟身、鸟头和小鸟检测，再使用 `scale.py` 把带标注的鸟裁块缩放到五个尺寸区间并合成到 MBAOD 训练背景。标注随裁剪、缩放和偏移一起更新。合成帧监督小鸟分支，原图继续监督联合模型。先用校准分区确定门限，再回放留出数据。

Train the S4 detector with CUB, GBDD, FBD, and MBAOD. The scale augmenter composites labeled bird crops in five size bands onto MBAOD training backgrounds, transforming the labels with the crops. Synthetic frames supervise the small-bird branch. Calibration selects thresholds before held-out replay.

```powershell
$data = 'path/to/datasets'
$run = 'artifacts/bird-training'
$t = 'tools/bird_cascade'
python -B "$t/joint_data.py" $data "$run/cache"
python -B "$t/joint_data.py" $data "$run/cache" --video
python -B "$t/train_fine.py" "$run/cache" "$run/base"
python -B "$t/train_scale.py" float "$run/cache" "$run/scale" "$run/base/joint.pt"
python -B "$t/train_scale.py" qat "$run/cache" "$run/scale" "$run/base/joint.pt"
python -B "$t/validate_joint.py" "$run/cache" "$run/scale"
```

鸟眼使用 CUB 眼点和上面校准后的检测器。若只做鸟眼，可在以下两个命令中省略 `--joint`，使用仓库自带的旧级联检测器。 Bird eye training uses CUB landmarks. To train only the eye model, omit `--joint` from both commands to use the repository's legacy cascade.

```powershell
python -B "$t/train_eye.py" prepare "$data/CUB_200_2011" "$run/eye" --joint "$run/scale"
python -B "$t/train_eye.py" fit "$run/eye" --qat-epochs 3
python -B "$t/validate_eye.py" "$data/CUB_200_2011" "$run/eye" --joint "$run/scale" --header "$run/eye/calibrated_eye.h"
```

## 飞机与车辆 / Aircraft and vehicles

v0.45.0 的飞机和车辆 AF 分别使用独立的全幅 S4 模型。两者都从 384×256 灰度帧生成 P3（48×32）和 P4（24×16）两组候选框，在所选 AF 区域内比较校准后的分数。训练时先用浮点权重，再做量化感知微调。导出前分别校准 P4 分数偏移和检出门限。

In v0.45.0, Aircraft and Vehicle AF use separate full-frame S4 models. Each model evaluates a 384×256 grayscale frame on two grids, P3 (48×32) and P4 (24×16), and compares calibrated scores within the selected AF area. Each pipeline trains in floating point, fine-tunes with quantization and calibrates the P4 score offset and detection threshold.

- **飞机 / Aircraft** — FGVC-Aircraft、KI4Flight、MBAOD。 [数据与命令 / Training and export](../tools/aircraft_af/README.md) · [PR #63](https://github.com/JKWTCN/z7ii-extensions/pull/63)
- **车辆 / Vehicles** — CompCars、Stanford Cars、MBAOD。 [数据与命令 / Training and export](../tools/vehicle_detector/README.md) · [PR #64](https://github.com/JKWTCN/z7ii-extensions/pull/64)

两套工具的 `export.py` 示例会覆盖对应插件的 Q9 权重头文件。要保留随附权重，请将 `--out` 指向实验目录。

The `export.py` examples overwrite the plugin’s Q9 weight header. To keep the bundled weights, point `--out` to a file in your experiment directory.

## 宠物（猫狗）/ Pets (cats and dogs)

v0.45.0 使用 Gen4 V8 两阶段统一模型。推理源码、权重和旧版训练工具见[模型说明](../tools/pet_af/README.md)。 [Gen4 camera setup and results](enhanced-animal-detection.md#english)

旧版猫狗训练工具沿用鸟类粗检网络 `Detector(False)`，支持整身框（`--target body`）与头部框（`--target head`）独立训练。公开数据源覆盖 Oxford-IIIT Pet、Stanford Dogs、Tsinghua Dogs（GitHub）以及用于正样本和负背景校准的 COCO 2017。 [宠物训练 / Pets](../tools/pet_af/README.md)

## 人物 / People

使用 CrowdHuman 训练独立人头模型，使用 WIDER FACE 训练独立人脸和眼点模型，眼点需要 RetinaFace 关键点。脚本内包含裁切、翻转和曝光增强。这里的输出用于独立模型的离线比较。发布版使用另行训练并经低照度校准的联合头脸 FPN。

Train standalone heads with CrowdHuman and standalone faces and eyes with WIDER FACE. Eye training needs RetinaFace landmarks. The scripts include crop, mirror, and exposure augmentation. These outputs are for standalone offline comparisons. The release uses a separately trained joint head-and-face FPN with low-light calibration.

```powershell
$data = 'path/to/datasets'
$run = 'artifacts/people-training'
python -B tools/head_af_train.py "$data/CrowdHuman" "$run/head"
python -B tools/face_af_wider.py $data "$run/face"
python -B tools/portrait_af/train_eyes.py $data "$run/eyes"
```
