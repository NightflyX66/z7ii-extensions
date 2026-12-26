# AF-area shortcuts / AF 区域快捷切换

In the **Custom Setting Menu → f2 Custom controls**, select Fn1, Fn2, AF-ON, the sub-selector center, movie-record in photo mode, playback, release mode, delete, any multi-selector direction or OK. The **Press** section offers these area shortcuts.

- **AF-area mode** assigns one fixed area. Press the button once to select it.
- **AF-area mode + AF-ON** recalls one area and starts autofocus while you hold the button. Release it to restore the previous area. All 13 listed controls, including the rear AF-ON button, support this role.
- **Cycle AF-area mode** advances to the next checked area on each press. Holding the button does not repeat the action. The area stays selected after release.

### AF-area mode + AF-ON

1. Select **Fn2 → AF-area mode + AF-ON** or **AF-ON button → AF-area mode + AF-ON**. Press Right or OK and choose **Wide-area AF (L)**. Confirm with OK. Each button can recall a different area.
2. Select **AF-C**, **Single-point AF** and **Photo shooting menu → AF Detection options → Birds**. Use Single-point for a perched bird.
3. For a bird in flight, hold the assigned button. Wide L activates the shared bird detector and the camera receives AF-ON. Use the shutter button to take pictures. Release the button to return to Single-point. Birds stays selected for the next compatible area.

The focus mode stays unchanged. Use AF-C for continuous focusing. In AF-S the camera follows its normal single-servo behavior. An unavailable area, MF or a tap released before the change takes effect will not start AF. Restoring the previous area does not restore a previous subject lock. A new menu or dial selection takes priority.

The shortcut leaves the shutter switches alone. It releases only its own AF-ON command. If the rear button keeps its standard AF-ON assignment, it can maintain focus independently of Fn2. Half-press AF may continue if enabled. A burst can delay restoration until the camera accepts area changes. The shortcut is inactive with Trap focus or Pre-capture enabled, Auto capture armed, or another capture feature in control.

Assigning this role to AF-ON replaces the original role. Choose **AF-ON** again in f2 to restore the original behavior. An existing Fn2 assignment works without reconfiguration. Use one temporary area at a time.

For troubleshooting, **Setup → Export log** includes `[af_area_hold]`. The one-based `button` is 1 for Fn1, 2 for Fn2 or 3 for AF-ON. The cumulative counters `requests`, `accepted` and `releases` track requests to the native controller, observed AF drive activations and completed releases. The Fn source contributes bit 1 (value 2) to `start_mask` and clears it in `stop_mask`. Other sources may remain active. Acceptance does not indicate subject lock or focus accuracy.

### Cycle AF-area mode

1. Highlight **Cycle AF-area mode** and press Right or OK. Each button has its own list. All areas start checked on an unassigned button.
2. Use Up and Down to highlight an area. Press Right or OK to toggle its checkmark. Keep at least one area checked.
3. Select **Done** at the top and press OK to replace the previous assignment. Press Left to leave without changing it.

For example, check only **Single-point AF**, **Wide-area AF (L)** and **Auto-area AF** on Fn1. Starting at Single-point, three presses select Wide L, Auto-area and Single-point in turn. Fn2 can have a different list.

The cycle follows the order shown in the area list, starting after the current area even when it is unchecked. It skips areas unavailable in the current focus mode. Pinpoint requires AF-S. Dynamic-area and Subject tracking require AF-C. If no other checked area is available, nothing changes.

### AF 区域模式 + AF-ON

在「自定义设定菜单 → f2 自定义控制」中选择 Fn1，进入「AF 区域模式 + AF-ON」，选择「宽区域 AF（L）」并按 OK 确认。包括机身 AF-ON 在内的 13 颗按键均可单独设置。要恢复原来的后键对焦功能，请在 f2 中重新选择「AF-ON」。原有的 Fn2 快捷设置继续有效。

例如，拍摄停栖的鸟时使用 AF-C 和单点 AF，并在照片拍摄菜单中选择鸟类识别。拍摄飞鸟时按住 Fn1，临时启用宽区域 AF（L）和鸟类识别并启动自动对焦。按快门拍摄，松开 Fn1 恢复单点 AF。识别偏好保留。连拍时可能要等相机允许更改区域后才恢复。手动选择的区域优先。

对焦模式保持不变，连续对焦请用 AF-C。MF 或目标区域不可用时不启动对焦。此功能不模拟快门。保留原厂功能的机身 AF-ON 键可独立保持对焦。陷阱对焦、预拍摄已启用或自动拍摄已布防时，此快捷功能不生效。

在设定菜单中导出日志后，可查看 `[af_area_hold]`。按键编号 1、2、3 分别代表 Fn1、Fn2、AF-ON。`requests`、`accepted`、`releases` 分别统计请求次数、控制器启动对焦的次数及释放次数。启动对焦不代表已经合焦。

### 循环切换 AF 区域模式

在 **自定义设定菜单 → f2 自定义控制** 中选择 Fn1、Fn2、AF-ON、辅助选择器中央、录像键、播放键、释放模式键、删除键、四个方向按钮或 OK。在「按下」中选择「AF 区域模式」可直接切换到固定区域，选择「循环切换 AF 区域模式」则每按一次切换到下一个勾选的区域。按住不会连续切换，松开后保持新区域。

1. 选中「循环切换 AF 区域模式」并按右键或 OK。每颗按键单独设置，初次分配时默认全选。
2. 按上下键移动光标，按右键或 OK 勾选或取消勾选。至少保留一个区域。
3. 选择顶部的「完成」并按 OK 保存。按左键退出可保留原分配。

按下按钮后，从当前区域开始按列表顺序循环，自动跳过当前对焦模式不可用的区域。微点 AF 仅用于 AF-S，动态区域 AF 和主体跟踪仅用于 AF-C。若没有其他可用选项则保持原区域。

### Available areas / 可选区域

The ten area choices use the shared [AF Detection options](af-detection.md#english) setting. Choose a subject there or in the [two-row photo i menu](photo-af-area.md#english). Wide S, L, C1, C2 and Auto-area use it. Other areas suspend detection and preserve your choice.

十个区域选项共用[AF 主体识别选项](af-detection.md)。也可在[照片 i 菜单](photo-af-area.md)下排选择主体。宽区域 S、L、C1、C2 和自动区域沿用该设定。其他区域暂停识别，保留原选择。

| AF area / 区域 | Choices / 选项 |
| --- | --- |
| Pinpoint / 微点 | Pinpoint AF / 微点 AF |
| Single-point / 单点 | Single-point AF / 单点 AF |
| Dynamic-area / 动态区域 | [S, M (AF-C) / S、M（仅 AF-C）](photo-af-area.md) |
| Wide-area / 宽区域 | S and L / S、L |
| Custom wide-area / 自定义宽区域 | [C1, C2 / C1、C2](custom-wide-area-af.md) |
| Subject tracking / 主体跟踪 | [Subject tracking in photo AF-C / 照片 AF-C 主体跟踪](subject-tracking.md) |
| Auto-area / 自动区域 | Auto-area AF / 自动区域 AF |

- Shortcuts are **unassigned by default**. Each button can select a different target.
- The assignment row shows `--` until configured. Both single-area roles show the chosen area icon. A cycle shows a checkmark. The Custom controls overview shows the corresponding icon and name.
- The scrolling assignment list preserves the original functions, submenus, and help actions. Choose **None**, or **Default function** for an added button, to clear the shortcut. Assigning another function also replaces it. Leaving the area submenu without confirming preserves the previous choice.
- Only **AF-area mode + AF-ON** starts autofocus. Assigning either of the other shortcuts to AF-ON replaces its normal AF-ON action.
- The shortcut applies to photo live view on LCD and EVF. Menus, playback, the information display, magnified view, and movie mode retain their native button handling. Native AF availability rules still apply, including the focus-mode restrictions for pinpoint and dynamic-area AF.

- 各按键默认均**未分配**，可分别指定不同区域。
- 未分配时列表右侧显示 `--`。固定区域显示所选区域的图标，循环切换显示勾选标记。自定义控制总览显示对应图标和名称。
- 列表保留原厂功能、子菜单和帮助入口，右侧滚动条提示列表位置。选择「无」或新增按键的「原厂功能」可取消快捷功能。重新分配其他原厂功能后，新分配生效。进入区域子页后直接返回不会更改设置。
- 只有「AF 区域模式 + AF-ON」会启动自动对焦。把 AF-ON 改为其他区域快捷功能后，该键不再执行原来的 AF-ON 动作。
- 适用于照片 LCD 和取景器取景。菜单、回放、参数信息页、放大取景及视频保留原厂按键行为。继续遵守原厂 AF 区域可用性规则，包括微点及动态区域与对焦模式之间的限制。

On the module card, `EXTENSIONS/AFAREA.CFG` stores the original five button assignments, `EXTENSIONS/AFKEYS.CFG` stores the playback, release mode, and delete assignments, and `EXTENSIONS/AFNAV.CFG` stores the multi-selector and OK assignments added in v0.38.0.

原有五颗键的分配保存在加载卡的 `EXTENSIONS/AFAREA.CFG`，播放键、释放模式键和删除键的分配保存在 `EXTENSIONS/AFKEYS.CFG`。v0.38.0 新增的方向按钮和 OK 的分配保存在 `EXTENSIONS/AFNAV.CFG`。

`AFHOLD.CFG` stores the area for **AF-area mode + AF-ON** as one stable area ID per f2 control. Zero means unassigned. The temporary area change leaves the saved C1, C2 and Subject tracking selections intact.

「AF 区域模式 + AF-ON」使用独立的 `AFHOLD.CFG`，每颗按键保存一个区域编号，零表示未分配。临时切换不会覆盖已保存的 C1、C2 或主体跟踪选择。

The cycle lists use `AFCYCLE.CFG` in the [settings folder](quick-start.md#settings-folder). Each button has a separate mask keyed by the existing area IDs. Zero means unassigned. The fixed-area files keep their previous format. Reassigning a button through f2 replaces its previous function, including any previous cycle for that button.

Older fixed targets and cycle lists can include several subject variants of the same area. They resolve to one Wide L or Auto-area entry on this branch. Check the shared subject before using a shortcut.

循环列表保存在[配置目录](quick-start.md#配置目录)中的 `AFCYCLE.CFG`。每颗按键单独保存，零表示未分配。固定区域配置文件沿用原格式。旧配置中带不同主体的同一区域合并为宽区域 L 或自动区域，使用共用的主体设置。重新分配按键将替换该键原来的功能。

## AF-area mode + AF-ON verification / AF 区域模式 + AF-ON 验证

On December 25, 2026, the tester confirmed that **AF-area mode + AF-ON** worked on both Fn2 and the rear AF-ON button on a Nikon Z 7 II with fork build `v0.43.0+lab.4` and host `1.70-r5`. Holding either button recalled the assigned area and started autofocus without a shutter half-press. Animal detection also activated. Releasing the button restored the previous area.

In QEMU, the f2 menu retained Wide-area AF (L) when the rear button assignment was reopened. An isolated ARM test exercised the Nikon AF controller routines with simulated camera services. It checked the press and release of all 13 controls, 113 area combinations in AF-S and AF-C, and independent assignments for Fn2 and AF-ON.

2026 年 12 月 25 日，测试者在 Nikon Z 7 II 实机上使用本分支的 `v0.43.0+lab.4` 模块和 `1.70-r5` 主机固件，确认 Fn2 和机背 AF-ON 键都能使用「AF 区域模式 + AF-ON」。按住任一按键即可切换至指定区域并启动自动对焦，无需半按快门。动物识别也能启动。松开按键后恢复原来的区域。

在 QEMU 中重新打开 f2 的 AF-ON 键设置时，仍选中「宽区域 AF（L）」。独立的 ARM 测试在模拟相机服务的环境中运行尼康的自动对焦控制程序，验证了 13 颗按键的按下与松开、AF-S 和 AF-C 下共 113 种区域组合，以及 Fn2 和 AF-ON 键各自独立的设置。

## Cycle AF-area mode verification / 循环切换 AF 区域模式验证

循环切换功能已在 Z 7 II 实机验证。 Cycle AF-area mode was verified on a Nikon Z 7 II.


On December 23, 2026, the tester confirmed that **Cycle AF-area mode** worked on a Nikon Z 7 II with fork build `v0.42.0+lab.6` and host `1.70-r5`.

In QEMU, the f2 menu loaded a saved list, updated checkmarks on both pages and retained the edited list after **Done**. A separate ARM test with simulated camera services checked all 512 possible selection masks in AF-S and AF-C, including the empty mask that the menu prevents users from saving.

2026 年 12 月 23 日，测试者确认 **循环切换 AF 区域模式** 在 Nikon Z 7 II 实机上工作正常，使用本分支的 `v0.42.0+lab.6` 模块和 `1.70-r5` 主机固件。

QEMU 验证了 f2 菜单读取已保存的列表、两页勾选标记的更新，以及选择「完成」后重新打开列表时保留更改。独立的 ARM 测试使用模拟的相机服务，在 AF-S 和 AF-C 下分别检查了全部 512 种组合，包括菜单不允许保存的空列表。

| Fn2 分配 / Fn2 assignment | AF 区域勾选 / AF-area checklist |
| --- | --- |
| ![Fn2 已分配「循环切换 AF 区域模式」 / Fn2 assigned to Cycle AF-area mode](images/af-area-shortcut/cycle-assignment-fn2.png) | ![循环列表分别显示宽区域 L、宽区域 L－人物和宽区域 L－动物 / The cycle list shows separate Wide-area L, L-people and L-animals entries](images/af-area-shortcut/cycle-area-checklist.png) |

## Earlier fixed-area shortcut verification / 原有固定区域快捷键验证

**Hardware verified.** On November 13, 2026, the user confirmed the 50,140-byte complete combined module passed camera testing. The six photographs below show English and Simplified Chinese overviews, button assignment lists, and AF-area choices. Fn1 is assigned Single-point AF and Fn2 shows Wide-area AF (L); the overview retains its title and camera diagram while displaying the assigned name and icon.

**已实机验证。** 2026-11-13，用户确认 50,140 字节完整组合模块通过实机验证。以下六张照片展示英文和简体中文的自定义控制总览、按键分配列表及区域选择子页。Fn1 分配为单点 AF，Fn2 显示宽区域 AF（L）；总览中的名称、图标、标题和相机示意图均正常显示。

![Hardware-verified English Custom controls overview / 已实机验证的英文自定义控制总览](images/z7ii-af-area-shortcut-overview-en.jpg)

![Hardware-verified English button assignment and area icon / 已实机验证的英文按键分配及区域图标](images/z7ii-af-area-shortcut-assignment-en.jpg)

![Hardware-verified English AF-area choices / 已实机验证的英文 AF 区域选择](images/z7ii-af-area-shortcut-areas-en.jpg)

![Hardware-verified Chinese Custom controls overview / 已实机验证的中文自定义控制总览](images/z7ii-af-area-shortcut-overview-zh-cn.jpg)

![Hardware-verified Chinese button assignment and area icon / 已实机验证的中文按键分配及区域图标](images/z7ii-af-area-shortcut-assignment-zh-cn.jpg)

![Hardware-verified Chinese AF-area choices / 已实机验证的中文 AF 区域选择](images/z7ii-af-area-shortcut-areas-zh-cn.jpg)

Local checks cover five buttons and ten targets, press/hold/release behavior, native availability, LCD/EVF context isolation, original assignments and submenus, configuration migration, scrolling, and ten button-switch round trips. The assigned name is substituted only when its native text widget is drawn; the module delegates to the original text renderer without starting another whole-window render. The public-source build for that verification matched the hardware-tested module byte for byte.

本地检查覆盖五个按键与十个目标、按下／按住／松开行为、原厂区域限制、LCD／取景器上下文、原厂功能与子菜单、配置迁移、滚动及十次按钮往返。区域名称只在原厂文字控件正常绘制时替换，并继续调用原厂文字绘制函数，不额外启动整窗重绘。当时的发布源码构建结果与实机测试模块逐字节一致。

## 版本更新 / Version history

### v0.33.0

- 播放键、释放模式键和删除键也可分配 AF 区域快捷切换。 [照片 f2 按钮自定义](f2-custom-controls.md)
- AF-area shortcuts can now be assigned to the playback, release mode, and delete buttons. [Photo f2 Custom controls](f2-custom-controls.md#english)

### v0.1.0-preview.51

- 修复 f2 的 AF 区域快捷切换在部分右键输入下无法打开区域选择子菜单的问题。已在 Z 7 II 上确认可正常打开区域选择二级菜单。
- Restored access to the AF-area shortcut target submenu from the alternate Right input in f2. The area selection submenu opened normally in Z 7 II testing.

### v0.1.0-preview.33

- f2 的同一个按键可以在 AF 区域快捷切换和构图辅助之间重新分配。自定义控制总览显示当前分配的功能。
- An f2 button can be reassigned between an AF-area shortcut and Composition reference. The Custom controls overview shows the active assignment.

### v0.1.0-preview.22

- AF 区域快捷切换新增照片 AF-C 的「主体跟踪」。
- Added Subject tracking in photo AF-C as an AF-area shortcut target.

### v0.1.0-preview.21

- AF 区域快捷切换新增宽区域 AF（C1/C2）。
- Added Wide-area AF (C1/C2) as shortcut targets.

### v0.1.0-preview.11

- 首次在 f2「自定义控制」中加入 AF 区域快捷切换。五个按键可分别指定区域，按一下切换。
- Added AF-area shortcuts to f2 Custom controls. Each of the five buttons can select its assigned area with one press.
- 按键分配随 SD 设置保存，原有功能与帮助入口继续可用。已分配的区域在列表和总览中显示名称或图标。
- Assignments are saved with the SD module settings, and native functions and help remain accessible. The assignment list and overview show the selected area name or icon.
