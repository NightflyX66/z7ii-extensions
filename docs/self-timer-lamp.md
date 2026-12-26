# 自拍指示灯 / Self-timer lamp

[English](#english)

菜单文字随机身语言自动切换。

| 机身语言 | 关闭自拍指示灯 | 恢复默认设置 |
| --- | --- | --- |
| 简体中文 | 照片拍摄菜单 → 自拍指示灯 → 禁用 | 启用 |
| 繁體中文 | 相片拍攝選單 → 自拍指示燈 → 停用 | 啟動 |

禁用后，自拍倒计时期间机身正面的绿灯将保持熄灭，包括最后两秒和多张自拍的拍摄间隔。

自拍提示音和 **c2 自拍** 中的延迟、拍摄张数及间隔不变。同一盏灯仍可用于防红眼和对焦。若要在半按快门对焦时也关闭绿灯，请另行关闭 **a11 内置 AF 辅助照明器**。

设置保存在模块加载卡的 `SELFLAMP.CFG` 中，可随 [U1、U2、U3](user-settings.md) 分别保存。倒计时开始后更改设置，将在下次倒计时时生效。选中该项目后，按机身的 `?` 键可查看帮助。

v0.45.0 新增的自拍指示灯开关已通过 Z 7 II 实机验证。C 1.70 模拟器回放还覆盖了 2、5、10 和 20 秒延迟、取消自拍和多张自拍。

## English

Choose **Photo Shooting Menu → Self-timer lamp → Disable** to keep the green front lamp dark throughout the countdown, including the final two seconds and the intervals between shots. **Enable** is the default and restores the usual lamp behavior.

The beep and the delay, shot count, and interval under [c2 Self-timer](https://onlinemanual.nikonimglib.com/z7II_z6II/en/09_menu_guide_05_c02.html) stay the same. The lamp can still light for red-eye reduction or while focusing. To keep it off during a half-press in low light as well, turn off [a11 Built-in AF-assist illuminator](https://onlinemanual.nikonimglib.com/z7II_z6II/en/09_menu_guide_05_a11.html) separately.

The module saves the setting in `SELFLAMP.CFG` on the card it loaded from. [U1, U2, and U3](user-settings.md#english) can each store a different value. Changes during a countdown take effect on the next countdown. Highlight the row and press `?` for help.

### Checks

The self-timer lamp switch introduced in v0.45.0 was verified on a Z 7 II. The C 1.70 emulator replay also covered delays of 2, 5, 10, and 20 seconds, cancellation and multi-shot sequences.

To check the lamp alone, use manual focus with flash off. Compare ON and OFF at 2 s and 10 s, then repeat with multiple shots. Check that the camera takes the same number of photos at the same intervals. Cancel a countdown and confirm that the next shot works normally.
