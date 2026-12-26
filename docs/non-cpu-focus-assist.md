# 非 CPU 镜头合焦辅助 / Non-CPU lens focus assist

在 Z 7II 的「照片拍摄菜单 → 非 CPU 镜头合焦辅助 → 合焦辅助」选择 ON 或 OFF，默认 ON。装上没有 CPU 触点的镜头后，使用后屏或电子取景器正常倍率的照片取景。

同一菜单里的「电子测距」默认 ON。合焦辅助开启时，可用它控制近／远箭头和原厂合焦绿框。关闭电子测距后，仍可使用清晰度条。

1. 将单个对焦框放在有纹理的目标上。清晰度条随对焦框移动。原厂未显示对焦框时，使用屏幕中央的小青色框。
2. 保持构图，缓慢转动对焦环。条越长，框内的画面相对越清晰。对焦框在中央附近且相位数据可靠时，箭头会提示旋转方向。「尼康 (N)」下，右箭头提示往远调，左箭头提示往近调。「反向 (R)」交换两个提示方向。
3. 前焦时箭头提示往远调，后焦时提示往近调。机身确认合焦时，居中的原厂对焦框可显示绿色。相位信号不足或对焦框偏离中央时，测距提示隐藏。需要精确确认焦点时，用放大取景复核。

开启「照片拍摄菜单 → 陷阱对焦」后，非 CPU 镜头也可用电子测距的合焦确认触发快门。沿用陷阱对焦的启动方式和拍摄张数。拍完一组后，相位测距须确认离焦至少 150 毫秒，再次合焦才会触发下一组。关闭电子测距会停止这条触发路径。

在「对焦环旋向」选择「尼康 (N)」或「反向 (R)」。也可在照片模式的「f2 自定义控制」中分配「切换对焦旋向（长按）」，例如分配给 Fn1。正常倍率取景中按住约 0.6 秒切换一次。切换后约 2 秒内显示带逆时针箭头的 N 或带顺时针箭头的 R。打开「常显旋向提示」可在合焦辅助启用期间持续显示。

从 v0.44.0 起，删除键、播放键和释放模式键也可分配此动作。三颗按键均已在 Z 7 II 实机确认可长按切换。 [照片 f2 按钮自定义](f2-custom-controls.md#v0440)

普通拍摄模式的合焦辅助和电子测距开关分别保存在加载 `Z72APP.BIN` 的卡上的 `EXTENSIONS/MFASSIST.CFG` 和 `EXTENSIONS/MFRANGE.CFG`，U1、U2、U3 可以各自保存开关。旋向、提示和按键分配由所有拍摄档共用，保存在同一卡的 `EXTENSIONS/MFRING.CFG`。FAT32 卡使用 `Z72EXT` 目录。 [U 档设置](user-settings.md)

## English

Open **Photo Shooting Menu → Non-CPU lens focus assist → Focus assist** to turn the feature on or off. It defaults to on. With a lens that has no CPU contacts, use the rear monitor or EVF in photo live view at normal magnification.

**Electronic rangefinder** in the same menu defaults to on. With focus assist enabled, it controls the near/far arrows and the camera's green focus point. The sharpness bar remains available when electronic rangefinding is off.

1. Place a single focus point on a textured subject. The sharpness bar follows the focus point. When the camera shows no focus point, use the small cyan box in the center.
2. Keep the framing steady and turn the focus ring slowly. A longer bar indicates higher relative sharpness within the box. When the focus point is near the center and the phase reading is reliable, the arrow indicates which way to turn the ring. With **Nikon (N)**, the right arrow means focus farther away and the left arrow means focus closer. **Reversed (R)** swaps the arrows.
3. Front focus calls for focusing farther away, and back focus calls for focusing closer. The camera can show its centered focus point in green when it confirms focus. Rangefinding indications disappear when the phase reading becomes unreliable or the focus point moves away from the center. Magnify live view to confirm critical focus.

Enable **Trap focus** in the Photo Shooting Menu to release the shutter when the electronic rangefinder confirms focus with a non-CPU lens. Trap focus uses its existing start mode and shot count. After each burst, the rangefinder must detect at least 150 ms of defocus before another confirmation can trigger a burst. Turning the electronic rangefinder off disables this trigger.

Choose **Nikon (N)** or **Reversed (R)** under **Focus ring direction**. You can also assign **Toggle focus direction (hold)** to a control such as Fn1 under photo **f2 Custom controls**. Hold it for about 0.6 seconds in live view to switch once. An N with a counterclockwise arrow or an R with a clockwise arrow appears for about two seconds. Enable **Always show direction** to keep it visible while focus assist is active.

Starting with v0.44.0, Delete, Playback, and Release mode also support this action. Long-press switching was verified on a Z 7 II for all three buttons. [Photo f2 Custom controls](f2-custom-controls.md#v0440)

In regular shooting modes, the focus assist and electronic rangefinder switches are stored in `EXTENSIONS/MFASSIST.CFG` and `EXTENSIONS/MFRANGE.CFG` on the card that loaded `Z72APP.BIN`. U1, U2, and U3 can each store their own switches. Ring direction, indicator preference, and button assignments are shared across shooting modes and saved to `EXTENSIONS/MFRING.CFG` on the same card. FAT32 cards use the `Z72EXT` folder. [User settings](user-settings.md#english)

## v0.43.0

EVF 合焦辅助、对焦环旋向切换、f2 长按快捷键和旋向提示已通过 Z 7 II 实机验证。 [Issue #33](https://github.com/JKWTCN/z7ii-extensions/issues/33)

EVF focus assist, reversible ring direction, the f2 long-press shortcut, and the direction indicator were verified on a Z 7 II. [Issue #33](https://github.com/JKWTCN/z7ii-extensions/issues/33)

| 尼康 (N) / Nikon (N) | 反向 (R) / Reversed (R) |
| --- | --- |
| ![清晰度条下方显示带逆时针箭头的 N / N with a counterclockwise arrow below the sharpness bar](images/non-cpu-focus-assist/nikon-direction.png) | ![清晰度条下方显示带顺时针箭头的 R / R with a clockwise arrow below the sharpness bar](images/non-cpu-focus-assist/reversed-direction.png) |

| 合焦辅助菜单 / Focus assist menu | Fn2 分配页面 / Fn2 assignment page |
| --- | --- |
| ![合焦辅助和常显旋向提示为 ON，旋向为 N / Focus assist and the persistent indicator are on, and ring direction is N](images/non-cpu-focus-assist/direction-menu.png) | ![Fn2 分配页选中切换对焦旋向（长按） / Toggle focus direction (hold) highlighted on the Fn2 assignment page](images/non-cpu-focus-assist/f2-direction-toggle.png) |

电子测距的前焦／后焦提示、合焦绿框和非 CPU 镜头陷阱对焦已通过 Z 7 II 实机验证。

The near and far arrows, green focus confirmation, and trap focus for non-CPU lenses were verified on a Z 7 II.

![Z 7 II 非 CPU 镜头合焦辅助菜单，「电子测距」为 ON / Z 7 II Non-CPU lens focus assist menu with Electronic rangefinder set to ON](images/non-cpu-focus-assist/electronic-rangefinder-on.png)

## 实机截图 / Camera screenshots

以下是尼康 (N) 旋向下的近焦、远焦和清晰度条示例。 These examples show the near and far arrows and the sharpness bar with the Nikon (N) direction.

左箭头提示往近处调焦。 The left arrow indicates closer focus.

![清晰度条左侧显示黄色左箭头 / A yellow left arrow beside the sharpness bar](images/non-cpu-focus-assist/focus-nearer.png)

右箭头提示往远处调焦。 The right arrow indicates farther focus.

![清晰度条右侧显示黄色右箭头 / A yellow right arrow beside the sharpness bar](images/non-cpu-focus-assist/focus-farther.png)

方向箭头隐藏时，仍可看清晰度条。 The sharpness bar remains visible when the direction arrow is hidden.

![取景画面上方显示清晰度条，方向箭头隐藏 / Sharpness bar at the top of live view with the direction arrow hidden](images/non-cpu-focus-assist/sharpness-only.png)
