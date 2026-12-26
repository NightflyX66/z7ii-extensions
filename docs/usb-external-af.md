# USB 外接识别 / USB external recognition

[中文](#中文) · [English](#english) · [实机图片 / Camera photos](#实机图片--camera-photos)

## 识别与对焦 / Detection and focus

```mermaid
flowchart TD
    live["Z 7II · 相机取景 / Camera live view"] -->|USB · 取景帧 / Frames| phone["ZBridge · 手机本地识鸟 / On-phone bird detection"]
    phone -->|USB · 目标框 / Subject box| box["Z 7II · 按 AF 区域筛选目标 / Filter by AF area"]
    box -->|半按快门或 AF-ON / Half-press or AF-ON| focus["Z 7II · 执行对焦 / Autofocus"]
```

## 中文

照片 AF-S／AF-C 支持「宽区域 AF（外接）」和「自动区域 AF（外接）」。ZBridge 在 Android 手机上本地识鸟，通过 USB 把目标框传回相机，由相机执行对焦。宽区域只采用中心落在当前对焦框内的目标，自动区域搜索整幅取景画面。

### 连接与拍摄

1. 在 Z 7 II 上按[快速开始](quick-start.md#复制模块)安装当前标准卡载包。手机需为 Android 7.0 或更新版本。 [下载 ZBridge APK](https://github.com/JKWTCN/ZBridge/releases)
2. 在相机上选择照片 AF-S 或 AF-C，将 USB 模式设为 MTP/PTP。在照片拍摄菜单或 i 菜单的「AF 区域模式」选择带 USB 插头图标的外接选项。闭合边框表示宽区域，四角边框表示自动区域。
3. 用支持 OTG 的数据线连接手机和相机。在 ZBridge 的「USB 外接识别」卡片点「开始 USB 识别」，允许应用访问 USB 设备，并将应用保持在前台。下方蓝牙遥控卡片的「相机未连接」表示蓝牙状态，USB 识别可以独立运行。
4. 手机与相机取景会显示识别框。半按快门或按 AF-ON 启动对焦。结束时在 ZBridge 点「停止 USB 识别」。

可用波轮或 [f2 AF 区域快捷切换](af-area-shortcut.md) 选择外接区域。要自定义搜索框大小，在「照片拍摄菜单 → 自定义宽区域 AF → C1 或 C2 → 主体识别」选「外接识别」，再启用对应预设。 [C1／C2 设置](custom-wide-area-af.md)

独立外接区域的选择保存在本次模块加载卡的 `EXTENSIONS/USBAF.CFG`。C1／C2 预设和 f2 绑定分别由同卡的 `WIDEAF.CFG` 与 `AFAREA.CFG` 管理。

## English

**Wide-area AF (external)** and **Auto-area AF (external)** are available in photo AF-S and AF-C. ZBridge detects birds on the Android phone and sends the subject box back over USB. The camera handles autofocus. Wide-area AF uses detections whose centers fall inside the current focus area. Auto-area AF searches the full live-view frame. [Detection and focus flowchart](#识别与对焦--detection-and-focus)

### Connect and shoot

1. Follow the [Quick Start guide](quick-start.md#copy-the-module) to install the current standard card package on the Nikon Z 7 II. The phone requires Android 7.0 or later. [Download the ZBridge v1.0 APK](https://github.com/JKWTCN/ZBridge/releases/tag/v1.0)
2. Select photo AF-S or AF-C and set the camera's USB mode to MTP/PTP. Under **AF-area mode** in the Photo Shooting Menu or the i menu, select an external option marked with a USB plug. A closed frame indicates wide-area AF. Four corner marks indicate auto-area AF.
3. Connect the phone and camera with a USB OTG data cable. Start USB recognition in ZBridge, grant USB device access, and keep the app in the foreground. The Bluetooth remote-control card below it reports Bluetooth status. USB recognition runs independently.
4. The phone and camera show the detected subject box. Half-press the shutter button or press AF-ON to focus. Tap the stop button in ZBridge when finished.

The command dials and [f2 AF-area shortcuts](af-area-shortcut.md) can select the external AF areas. For a resizable focus area, set **Photo Shooting Menu → Custom wide-area AF → C1 or C2 → Subject detection** to **External recognition**, then select that preset. [C1/C2 setup](custom-wide-area-af.md#english)

The dedicated external AF selection is stored in `EXTENSIONS/USBAF.CFG` on the card that loaded the module. C1/C2 presets and f2 assignments use `WIDEAF.CFG` and `AFAREA.CFG` on the same card.

## 实机图片 / Camera photos

USB 图标和外接识别已于 2026-12-08 在 Z 7II 实机上验证。照片展示 AF-C 自动区域的连接和识别。

The USB icons and external recognition were verified on a Z 7II on December 8, 2026. The photos show setup and detection with AF-C auto-area.

**相机 i 菜单中的外接区域 / External AF choices in the camera's i menu**

![照片 AF-C 的 i 菜单最后两格显示 USB 插头 / The last two AF-C i-menu tiles show USB plugs](images/usb-external-af/camera-i-menu.jpg)

| 启动 USB 外接识别 / Start USB recognition | 手机上的识别框 / Detection on the phone |
| ----------------------------------------- | --------------------------------------- |
|                                           |                                         |

**USB OTG 实机连接与相机取景 / USB OTG connection and camera live view**

| 相机和手机经 USB 有线连接 / Camera and phone connected by USB | 相机取景中的 USB 插头图标和识别框 / USB icon and subject box in camera live view |
| ------------------------------------------------------------- | -------------------------------------------------------------------------------- |
|                                                               |                                                                                  |

## 版本更新 / Version history

### v0.31.0

- 新增 USB 外接识别。ZBridge 在 Android 手机上本地识鸟，由相机执行对焦。照片 AF-S／AF-C 支持宽区域、自动区域、C1／C2 和 f2 快捷切换。USB 图标和外接识别已通过 Z 7II 实机验证。
- Added USB external recognition. ZBridge detects birds on an Android phone and the camera handles autofocus. Photo AF-S and AF-C support wide-area, auto-area, C1/C2, and f2 shortcuts. The USB icons and external recognition were verified on a Z 7II.
