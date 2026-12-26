# Z7II Tools for macOS

[简体中文](#简体中文) · English

Each of the five tabs runs a Rust command that also works directly from the terminal. The app and commands work offline. The [camera host and card modules](../../README.en.md#installation-and-updates) run independently of the Mac.

| Tab | Command | When to use it |
| --- | --- | --- |
| Camera Update | `build-master` | Build host `1.70-r5` for first installation or an upgrade from an older host. The tab also copies and verifies the bundled card modules. |
| Photo LUT | `cube-to-lut` | Prepare an SDR Cube for the [camera’s photo LUT slots](../../docs/3d-lut.md#english). Keep the resulting .LUT and .Y3D together. |
| Parsek NEFX | `parsek-nefx` | [Merge pixel-shift photos](../../docs/pixel-shift.md#english) on the Mac or check alignment. In-camera merging is also available. |
| CinemaDNG | `zrv-cinemadng` | Turn [RAW video](../../docs/movie-raw.md#english) into numbered DNGs and any available audio for editing. Standard MOV/MP4 recordings can be used directly. |
| NEFX Repair | `ibis-nefx-repair` | Fix a compression tag in affected older NX Studio merges. Compatible files are skipped. Originals are preserved. |

## Build and try locally

Use a Mac with macOS 13 or newer, Xcode Command Line Tools and current stable Rust. The build targets the local architecture. Cargo downloads missing dependencies on the first build. From the repository root, run

```sh
tools/macos/build.sh
open "artifacts/macos/Z7II Tools.app"
```

The app is ad-hoc signed for local testing. It contains its own copies of the five commands. The standalone executables in `artifacts/macos/bin/` also work without the app. Use `tools/macos/build.sh --cli-only` to build just those executables. The build leaves `releases/` untouched.

The app follows the macOS language preference by default. Choose **Language / 语言 → 简体中文** or **English** to switch without restarting. The app remembers your choice. System dialogs follow macOS. Format names, file names and command options stay unchanged.

Press **⌘1** through **⌘5** to switch tools. Each tab keeps its files, settings and results while the window is open. Drop files on the tab’s work area or press **⌘O** to choose them. For a camera-free trial, choose **Photo LUT**, open [Identity.cube](Identity.cube), select an empty destination folder and click **Create LUT Pair**. Expect `Identity.LUT` and `Identity.Y3D`.

## Camera Update

**Modified firmware can brick a camera.** Read the [project warnings and illustrated instructions](../../docs/quick-start.md#english), back up your photos and settings, confirm the camera is a Nikon Z 7II, and fully charge the battery. The Mac prepares files. The camera performs the firmware update.

Check **Setup Menu → Custom firmware version** on the camera first. For `1.70-r5`, go straight to step 2. The standard card package requires `1.70-r5`.

1. **Host firmware** — For a first installation or a host upgrade, choose Nikon’s original `Z7_2_0170.bin` and a separate output folder on the Mac. Click **Build Host Firmware**. The app keeps the verification report on the Mac. Use **Copy to Card…** to copy the verified BIN to a camera-formatted card in a reader. Eject it, use the camera’s primary slot, and follow **Setup Menu → Firmware version**. Never interrupt the update. After it finishes, power off and move the update BIN off the card before step 2.
2. **Card modules** — Use **Copy to Card…** to install all four BIN files in the root of the same card. [Standard card package instructions](../../docs/quick-start.md#copy-the-module)

Select the top level of a writable exFAT or FAT32 card. Review the volume name and file list before confirming. The app moves existing affected modules to a new `Z7II Backup …` folder on that card and checks SHA-256 after copying. It leaves photos and settings alone. Existing firmware BINs must be moved off the card manually. **Save to Folder…** exports modules locally without replacing existing files.

The app bundles the standard card package from `releases/latest` at build time. The version is shown in the tab. Rebuild after updating the checkout to get newer modules. The app does not include a Nikon firmware package or check for updates online.

## Command line and automation

Each command accepts `--help` and runs without dialogs. Pass paths as separate arguments, including paths with spaces. Use the exit status to detect success (zero) or failure (nonzero). Existing outputs are preserved. For a batch repair, some copies can succeed before another input fails. Check the per-file log before retrying. Some format diagnostics and CSV headers from the original tools are in Chinese.

Set these paths in a shell at the repository root. The first example works with the included sample.

```sh
bin="$PWD/artifacts/macos/bin"
out="$(mktemp -d)"
"$bin/cube-to-lut" tools/macos/Identity.cube "$out/Identity.LUT"
```

### Host firmware

Supply the original Nikon Z 7II C 1.70 BIN locally. The builder checks the input, reopens the generated package, verifies its members and writes a JSON report next to the output. The builder only writes files. **Flashing modified firmware can brick the camera.** A successful build does not establish camera compatibility. See the [installation warnings](../../docs/quick-start.md#english).

```sh
"$bin/build-master" "/path/to/original/Z7_2_0170.bin" "$out/Z7_2_0170.bin"
cat "$out/Z7_2_0170.bin.json"
```

### Pixel shift and repair

The first frame is the reference. Alignment alone accepts 2–32 NEFs. Merging accepts 4, 8, 16 or 32 full-size 14-bit FX NEFs with matching exposure and orientation. The GUI enables lateral chromatic aberration correction by default. Pass `--correct-ca` to enable it on the command line. Add `--reference-motion` to favor the reference frame in moving areas.

```sh
"$bin/parsek-nefx" --calculate-only -- a.NEF b.NEF
"$bin/parsek-nefx" --correct-ca -o "$out/Merge.NEFX" -- a.NEF b.NEF c.NEF d.NEF
"$bin/ibis-nefx-repair" "Old merge.NEFX" "Folder of older merges"
```

Repair scans the selected folder’s immediate children, skips existing repair copies and writes `*_NX_compatible.NEFX` alongside each affected original.

### RAW video

Choose the first `.ZRV` to join numbered segments, or a `.Z00` etc. to process one segment. `--info` prints JSON to stdout without exporting. The GUI checks for a matching MOV or MP4 beside the first segment. The CLI uses the source timeline unless you specify `--movie`. A synchronized export requires the recorded frame map and a matching video with the same base name.

```sh
"$bin/zrv-cinemadng" --info Clip.ZRV
"$bin/zrv-cinemadng" --info --movie Clip.MOV Clip.ZRV
"$bin/zrv-cinemadng" -o "$out" Clip.ZRV
"$bin/zrv-cinemadng" -o "$out" --movie Clip.MOV --missing black --black-level 256 Clip.ZRV
"$bin/zrv-cinemadng" -o "$out" --details Clip.ZRV
"$bin/zrv-cinemadng" -o "$out" --report --movie Clip.MOV Clip.ZRV
```

By default, exports use the clip’s black level (fallback 256) and timeout policy. Overrides accept `0–4094` and `previous` or `black`. The output folder is `Clip_CinemaDNG` or `Clip_CinemaDNG_MOV`. Standalone reports use numbered names when needed. Send SIGINT to cancel a video export and allow staging cleanup.

## Local tests

After the full build, run `python3 -B tools/macos/test.py` with Python 3.9 or newer. Tests use temporary files, including full-size synthetic NEFs and a two-segment ZRV recording with audio and MOV timing metadata. They also check the app signature, the standalone binaries against their bundled copies, and Swift input selection. Allow about 600 MiB of temporary disk space.

To test with original firmware, set `Z7II_STOCK_FIRMWARE` to the local BIN path and run

```sh
cargo test --release --locked --manifest-path tools/build-master/Cargo.toml \
  --target-dir artifacts/macos-build/rust --test dual_host -- --ignored
```

If Terminal cannot access the original file, choose it in **Camera Update → Host firmware**. Use an empty output directory and inspect the report. The expected package digest is in [dual_host.rs](../build-master/tests/dual_host.rs).

## 简体中文

在 macOS 13 或更高版本上安装 Xcode 命令行工具和稳定版 Rust。从仓库根目录运行 `tools/macos/build.sh`，打开 `artifacts/macos/Z7II Tools.app`。构建脚本会为应用及内置工具进行本地临时签名（ad hoc）。

应用默认跟随 macOS 的语言设置。可在菜单栏选择 **Language / 语言 → 简体中文** 或 **English**，切换后立即生效并自动保存。系统对话框跟随 macOS。按 **⌘1–⌘5** 可在相机更新、照片 LUT、Parsek 合成、CinemaDNG 导出和 NEFX 修复之间切换。

**刷入修改版固件有变砖风险。** 请先备份数据、充满电并阅读[快速开始](../../docs/quick-start.md#简体中文)。正常拍摄无需连接 Mac。

1. **宿主固件**　首次安装或升级宿主时，打开「相机更新」，选择尼康原厂 `Z7_2_0170.bin` 和 Mac 上的另一个输出文件夹。点击「生成宿主固件」，通过校验后点击「复制到存储卡…」，核对目标卡和文件列表。写入后推出存储卡，插入相机主插槽，按「设定菜单 → 固件版本」中的提示操作。升级完成后关机并从卡中移走升级文件。
2. **卡上模块**　已有 r5 宿主时直接从这一步开始。使用「复制到存储卡…」将四个 BIN 一起复制到同一张卡的根目录。 [标准包安装说明](../../docs/quick-start.md#复制模块)

无需连接相机即可试用「照片 LUT」。选择 [Identity.cube](Identity.cube) 和一个空文件夹，点击「生成 LUT 文件组」，确认已生成同名的 .LUT 和 .Y3D 文件。

只需命令行时运行 `tools/macos/build.sh --cli-only`。五个独立程序位于 `artifacts/macos/bin/`，均支持 `--help`。可参考[命令行示例](#command-line-and-automation)。
