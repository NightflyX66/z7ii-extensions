# Z7II Extensions 安装指南与快速问答 / Installation Guide and Quick Q&A

[简体中文](#简体中文) · [English](#english)

## 简体中文

### 安装步骤

1. **确认宿主版本。** 这个卡载包需要 Z 7 II 已安装 `1.70-r5` 宿主。首次安装、仍使用尼康原厂固件或宿主早于 r5，请先按[图文指南](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/quick-start.md#刷入宿主固件)安装 r5。已经装好 r5，直接从下一步开始。
2. **解压并核对文件。** 从 [GitHub Releases](https://github.com/JKWTCN/z7ii-extensions/releases) 下载卡载包，用包内的 `SHA256SUMS` 核对文件。
3. **复制到卡上。** 等待相机写卡结束，关机并取出电池。备份卡上的同名文件，再将同一个包里的 `Z72APP.BIN`、`Z72MAIN.BIN`、`Z72SLV.BIN` 和 `Z72SMAIN.BIN` 一起复制到**同一张卡的根目录**。使用风味灵活颜色时，同时复制 `Z72NPCAL.BIN`。自定义快门音文件按需复制。
4. **开机确认。** 装回卡和电池，开机后打开「设定菜单 → 自定义固件版本」，核对宿主版本、模块版本和加载卡。

### 快速问答

**每次更新都要刷机吗？** 已经安装 `1.70-r5` 时，更新卡上的四个 BIN 即可。

**为什么没有显示扩展菜单，或者显示的还是旧版本？** 先检查四个 BIN 是否来自同一个版本、是否都在同一张卡的根目录。两张卡都可用且都有 `Z72APP.BIN` 时，相机会优先从 SD 卡加载。版本页的 `BIN: SD` 表示 SD 卡，`BIN: CFB` 表示 CFexpress／XQD 卡。

**设置和日志保存在哪里？** 保存在实际加载模块的那张卡上。exFAT 卡使用 `EXTENSIONS/`，FAT32 卡使用 `Z72EXT/`。更新时保留这个目录。

**怎么退回上一个版本？** 等待写卡结束，关机并取出电池。移走这次安装的四个 BIN，再把备份的上一版文件恢复到卡根目录。

## English

### Installation

1. **Check the host firmware.** This card package requires host firmware `1.70-r5` on the Z 7 II. If this is your first installation, your camera still runs Nikon firmware, or your host is older than r5, follow the [illustrated guide](https://github.com/JKWTCN/z7ii-extensions/blob/main/docs/quick-start.md#install-the-host-firmware) to install r5 first. If r5 is already installed, start with the next step.
2. **Extract and verify the files.** Download the card package from [GitHub Releases](https://github.com/JKWTCN/z7ii-extensions/releases) and verify the files with the included `SHA256SUMS`.
3. **Copy the files to the card.** Wait for card activity to stop, turn off the camera, and remove the battery. Back up existing files with the same names. Copy `Z72APP.BIN`, `Z72MAIN.BIN`, `Z72SLV.BIN`, and `Z72SMAIN.BIN` from the same package to the **root of the same card**. Include `Z72NPCAL.BIN` if you use Flexible Color. Copy any custom shutter sounds you want to use.
4. **Check the installation.** Reinsert the card and battery, turn on the camera, and open **Setup Menu → Custom firmware version** to check the host firmware, module version, and active card.

### Quick Q&A

**Do I need to flash the firmware for every update?** If `1.70-r5` is already installed, just update the four BIN files on the card.

**Why is the extension menu missing or the version still old?** Check that all four BIN files come from the same release and are in the root of the same card. When both cards are ready and contain `Z72APP.BIN`, the camera loads from SD first. On the version screen, `BIN: SD` means SD and `BIN: CFB` means CFexpress or XQD.

**Where are settings and logs stored?** They stay on the card that loaded the module, in `EXTENSIONS/` on exFAT cards or `Z72EXT/` on FAT32 cards. Keep that folder when updating.

**How do I go back to the previous version?** Wait for card activity to stop, turn off the camera, and remove the battery. Remove the four BIN files you just installed and restore the previous files from your backup to the card root.
