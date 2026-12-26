# 播放和菜单保持 LCD 显示 / Keep playback and menus on LCD

简体中文 | [English](#english)

按机身的显示屏模式按钮选择 **自动显示开关**。打开 **设定菜单**，在自定义 LCD 和 EVF 拍摄显示下方找到以下两个开关。两项默认关闭。分别选择 **启用** 或 **禁用**，右侧显示 ON 或 OFF。

| 设定菜单 | 开启后的效果 |
| --- | --- |
| 播放时保持 LCD 显示 | 在后屏上播放照片或视频时，遮住眼感应器仍可继续在后屏上观看。拍摄后的自动图像查看保持原厂行为。 |
| 菜单中保持 LCD 显示 | 用 MENU 键打开的菜单停留在后屏上。此开关不影响 i 菜单。 |

播放时按 MENU 键，菜单显示由第二项控制。关闭菜单返回播放后，第一项重新生效。回到实时取景时，眼感应器照常切换显示。两项设置都不会强制把取景器中的画面切回后屏，也不改变其他显示屏模式。

两项设置保存在模块加载卡的 `EXTENSIONS/LCDHOLD.CFG` 中。FAT32 卡使用 `Z72EXT/LCDHOLD.CFG`。

![设定菜单中的回放和菜单 LCD 保持开关，两项均为 OFF / Keep playback on LCD and Keep menus on LCD, both shown OFF in the Setup Menu](images/lcd-hold/playback-and-menus.png)

## English

Press the monitor mode button to select **Automatic display switch**. In the **Setup Menu**, look just below the custom monitor and viewfinder shooting display settings. Both switches default to **OFF**. Choose **Enable** or **Disable** for each one. The row shows ON or OFF.

| Setup Menu | What happens when enabled |
| --- | --- |
| Keep playback on LCD | Covering the eye sensor leaves photos and movies playing on the rear LCD. Automatic image review after a shot is unchanged. |
| Keep menus on LCD | Full menus opened with the MENU button stay on the rear LCD. This switch leaves the i menu unchanged. |

If you press MENU during playback, **Keep menus on LCD** controls the display until you return to playback. Automatic switching resumes in live view. Neither switch moves a viewfinder image to the LCD or changes other monitor modes.

Both preferences are saved on the module card in `EXTENSIONS/LCDHOLD.CFG` or `Z72EXT/LCDHOLD.CFG` on FAT32.
