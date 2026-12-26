# AF Detection options / AF 主体识别选项

## 中文

本分支将照片 AF 区域与主体识别分开。先在 **照片拍摄菜单 → AF 主体识别选项** 选择人物、动物、鸟类、车辆、飞机、外接识别或关闭，再用 **AF 区域模式**、i 菜单、指令拨盘或 [f2 快捷键](af-area-shortcut.md) 选择区域。主菜单的 ON/OFF 表示是否启用了识别。进入子菜单可以查看当前主体。

- 宽区域 AF（S、L）、[C1／C2](custom-wide-area-af.md) 和自动区域 AF 共用同一项识别设置。切换到其他区域时会保留设置。关闭识别仍可使用自动对焦。
- 微点 AF 仅适用于 AF-S。动态区域 AF 和[主体跟踪](subject-tracking.md)仅适用于 AF-C。跟踪使用原厂跟踪框。可在[照片 i 菜单](photo-af-area.md)上排选区域，下排修改共用的主体。
- 每次选择一种主体。外接识别需要兼容的外部识别程序。视频 AF 不受影响。
- 选择「动物」后，可在「[增强动物识别](enhanced-animal-detection.md)」同时启用猫狗补检。关闭时仍保留原厂动物识别。

照片取景时，后屏和取景器上方的 AF 区域图标以及 i 菜单中的图标始终显示区域。自定义宽区域显示 C1 或 C2。识别生效时，区域右侧另有一个图标，分别表示人物、动物、鸟类、飞机、车辆或外接识别。它表示当前启用的识别类型。关闭识别、切换到不支持识别的区域或进入主体跟踪时，该图标消失。使用自定义显示页时，请启用「详细拍摄信息」。

配置目录中的 `AFDETECT.CFG` 保存当前选择并支持 U1／U2／U3。首次运行时会尝试从当前区域和旧设置恢复主体。原来的 C1／C2 尺寸与按键分配仍可使用。旧快捷键中带主体的宽区域或自动区域会映射到对应的基础区域。

## English

This fork separates the **AF-area mode** from the subject. In the **Photo Shooting Menu**, scroll to **AF Detection options**, immediately below **Custom wide-area AF**. Choose **People**, **Animals**, **Birds**, **Vehicles**, **Airplanes**, **External recognition**, or **OFF**. The parent row shows whether detection is enabled. Open it to see the selected subject.

The lower row of the [photo i menu](photo-af-area.md#english) edits the same preference. For example, select **Birds** once, then switch between **Wide-area AF (L)** and **Auto-area AF**. Choosing Single-point AF suspends detection. Returning to either compatible area resumes Birds. **OFF** keeps autofocus available. The selector supports one class at a time. [External recognition](usb-external-af.md#english) uses a separate recognition client.

### Reading the indicators

The AF-area tile in the i menu and the area icon at the top of the monitor and viewfinder show the selected area, including **C1** and **C2**. When detection is active, a separate symbol appears immediately to the right of the area in live view. A head, paw, bird, airplane, car or USB plug identifies the enabled detector. This symbol can be visible before a subject enters the frame.

With **OFF**, an incompatible area or Subject tracking, the area appears alone. On custom display pages, enable **Detailed shooting info** to see both indicators. The i-menu tile always shows just the area.

The photo menu lists these areas in order. The i menu and command dials skip unavailable choices. [f2 shortcuts](af-area-shortcut.md) store the area and respect the current focus mode when pressed.

| AF-area mode | Focus modes | Uses the selected subject |
| --- | --- | --- |
| Pinpoint AF | AF-S | No |
| Single-point AF | AF-S and AF-C | No |
| Dynamic-area AF (S) | AF-C | No |
| Dynamic-area AF (M) | AF-C | No |
| Wide-area AF (S) | AF-S and AF-C | Yes |
| Wide-area AF (L) | AF-S and AF-C | Yes |
| [Wide-area AF (C1)](custom-wide-area-af.md#english) | AF-S and AF-C | Yes |
| [Wide-area AF (C2)](custom-wide-area-af.md#english) | AF-S and AF-C | Yes |
| [Subject tracking](subject-tracking.md#english) | AF-C | Uses the native tracking reticle |
| Auto-area AF | AF-S and AF-C | Yes |

The camera's other availability rules still apply. The detection setting applies only to photos. **Enhanced face detection** controls additional assistance for People. With **Animals** selected, [Enhanced animal detection](enhanced-animal-detection.md#english) can now assist with both cats and dogs. The default **Off** keeps Nikon animal detection active. Existing Cat and Dog settings both map to On.

### Saved settings

- Confirming a choice saves `AFDETECT.CFG` in the [configuration directory](quick-start.md#settings-folder). U1, U2 and U3 use the existing extension profile system. The stored codes are 0 for OFF, 1 for People, 2 for Animals, 3 for Birds, 4 for Airplanes, 5 for Vehicles and 6 for External recognition. Code 7 requests import from the older settings.
- Without an explicit selection the module tries to recover the subject of the current wide or auto area from the active C1/C2 preset, the matching detector configuration or the native subtype. Other areas start with OFF. Confirm a subject to keep the same preference across restarts regardless of the initial area.
- Width, height and preset selection still use `WIDEAF.CFG`. Changing size preserves the old per-preset subject bits. The new shared setting takes precedence.
- Old button targets with embedded subjects resolve to Wide-area AF (L) or Auto-area AF. Loading an assignment preserves its original file. Reassigning the button stores the new area.

### Verification on this branch

QEMU loaded the two loaders and both feature modules on development host 1.70-r5. With a temporary virtual card, the photo menu exposed all ten area names and seven subject choices. A saved Birds setting survived startup. Moving to Vehicles and pressing Left preserved Birds. Confirming OFF updated the parent row and selected OFF on reopening.

A separate ARM test in QEMU checked the AF-S and AF-C lists, legacy assignments and subject transitions with simulated camera services. The virtual lens reported MF in live view. The [on-camera test of Cycle AF-area mode](af-area-shortcut.md) confirmed that a custom button can cycle areas on a Z 7 II. Autofocus performance and subject detection accuracy remain unverified.
