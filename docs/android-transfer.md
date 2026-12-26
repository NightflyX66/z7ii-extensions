# 安卓互传 / Android transfer

[简体中文](#简体中文) · [English](#english)

## 简体中文

v0.45.0 起，Z 7 II 可以通过互传联盟协议向兼容的安卓手机发送 JPEG 原图。相机通过蓝牙发现附近接收设备，并通过 Wi‑Fi Direct 传输照片。接收确认由手机的系统互传界面处理。

### 理论兼容范围

以下品牌的部分手机有望接收相机发送的照片：小米、REDMI、OPPO、vivo、iQOO、一加、realme、荣耀、魅族、三星、联想、摩托罗拉、中兴、努比亚、华硕、ROG、黑鲨、海信和蔚来。这个范围依据厂商公布的跨品牌互传信息。 [小米互传](https://hyperos.mi.com/continuity/abilities/ab0001) · [荣耀跨品牌互传](https://iknow-dl.service.hihonor.com/ctkbfm/applet/simulator/zh-cn15884782/index.html) · [REDMI 支持说明](https://www.mi.com/tw/support/faq/details/KA-535849/) · [vivo 与 iQOO 互传](https://bbs.vivo.com.cn/newbbs/thread/32178725)

能否接收取决于具体机型、系统版本和地区版本。手机的系统互传需要在允许附近设备发现的模式下，兼容互传联盟的蓝牙发现和 Wi‑Fi Direct 接收流程。实机验证使用搭配 `C 1.70-r5` 的 Z 7 II，接收端仅测试了小米 14 Pro（HyperOS 4.0.2.0）。

### 发送步骤

1. 在手机上打开 WLAN、蓝牙和系统互传，并允许附近设备发现手机。小米手机可选择「所有人（10 分钟）」。
2. 单张发送时，在相机回放中打开 JPEG，按 **i** 并选择「发送到手机」。多张发送时，打开「设定菜单 → 安卓互传 → 选照片」，最多勾选 16 张 JPEG，确认后选择手机。
3. 在手机互传通知中点「接收」，等待保存完成。

| 查找附近的手机 | 选择手机（图中为 4F12） | 发送完成 |
| --- | --- | --- |
| ![相机在「发送到手机」页面查找附近设备](images/android-transfer/camera-search.png) | ![相机高亮显示找到的设备 4F12](images/android-transfer/camera-select.png) | ![相机提示发送完成](images/android-transfer/camera-sent.png) |

| 点按「接收」 | 正在接收照片 | 接收完成 |
| --- | --- | --- |
| ![小米互传提示收到来自 Nikon Z7II 的一张照片](images/android-transfer/phone-request.jpg) | ![小米互传正在接收一张 20.7 MB 的照片](images/android-transfer/phone-receiving.jpg) | ![小米互传通知显示来自 Nikon Z7II 的照片已接收完成](images/android-transfer/phone-received.jpg) |

传输时相机会保持唤醒。JPEG 原文件包含的字节会按原样传送，NEF+JPEG 可以发送其中的独立 JPEG。双侧模块就绪时，两个 EXPEED 6 可共同加密；副侧交接出错时，主侧会重新校验保留的明文，校验通过后继续发送。需要排查失败时，可以用设定菜单里的「导出日志」。

### 实机数据对比

同一台 Z 7 II 和小米 14 Pro，通过 5 GHz 信道 149 发送同一张 20,724,733 字节的 `DSC_7167.JPG`。手机计时从点「接收」到保存完成，相机计时指下载阶段。每行是一轮实测，收到的文件与卡上原图 SHA‑256 一致。

| 开发构建 | 手机接收 | 相机下载 | 副核处理的 TLS 记录 |
| --- | ---: | ---: | ---: |
| R17，单 E6 加密 | 41.959 秒 | 38.854 秒 | 0 |
| R25，双 E6 加密 | 17.730 秒 | 14.537 秒 | 632 |
| R28，副核读取共享明文并校验 | 16.061 秒 | 12.817 秒 | 632 |
| R29，优化 CRC-32 校验 | 17.872 秒 | 14.606 秒 | 632 |

R28 与 R29 的副核回退均为 0 次。两轮的 TCP 写入累计分别为 4.589 秒和 6.226 秒，实际耗时会随链路状态波动。R29 的 ARM 回放中，Cortex‑A7 计算 16 KiB CRC-32 的指令数由 163,850 条降至 77,840 条；上表的单次实机结果没有显示整图提速。

## English

Starting with v0.45.0, the Z 7 II can send original JPEGs to compatible Android phones using the Mutual Transfer Alliance protocol. The camera discovers nearby receivers over Bluetooth and transfers photos over Wi‑Fi Direct. The receiver confirms the transfer in the phone’s system sharing interface.

### Expected compatibility

Some phones from the following brands are potential receivers: Xiaomi, REDMI, OPPO, vivo, iQOO, OnePlus, realme, HONOR, Meizu, Samsung, Lenovo, Motorola, ZTE, nubia, ASUS, ROG, Black Shark, Hisense, and NIO. This list is based on cross-brand sharing information from the manufacturers. [Xiaomi Share](https://hyperos.mi.com/continuity/abilities/ab0001) · [HONOR cross-brand sharing](https://iknow-dl.service.hihonor.com/ctkbfm/applet/simulator/zh-cn15884782/index.html) · [REDMI support](https://www.mi.com/tw/support/faq/details/KA-535849/) · [vivo and iQOO sharing](https://bbs.vivo.com.cn/newbbs/thread/32178725)

Compatibility depends on the phone model, OS version, and regional firmware. With nearby discovery enabled, the phone’s system sharing must support Mutual Transfer Alliance Bluetooth discovery and Wi‑Fi Direct reception. Tests used a Z 7 II with `C 1.70-r5` and one receiving device, a Xiaomi 14 Pro running HyperOS 4.0.2.0.

### How to send

1. Enable Wi‑Fi, Bluetooth, and system sharing on your phone. Allow nearby devices to discover the phone. On a Xiaomi phone, select **Everyone (10 minutes)**.
2. For one photo, open a JPEG in camera playback, press **i**, and select **Send to phone**. For a batch, open **Setup Menu → Android transfer → Select photos**, select up to 16 JPEGs, confirm, and choose the phone.
3. Tap **Receive** on the phone and wait for the photos to be saved.

| Find nearby phones | Select the phone (4F12 here) | Transfer complete |
| --- | --- | --- |
| ![Z 7 II searching for phones](images/android-transfer/camera-search.png) | ![The camera highlights 4F12](images/android-transfer/camera-select.png) | ![Camera confirms the JPEG was sent](images/android-transfer/camera-sent.png) |

| Tap Receive | Receiving one photo | Saved on the phone |
| --- | --- | --- |
| ![Xiaomi Share asks to receive one photo from the Nikon Z7II](images/android-transfer/phone-request.jpg) | ![Xiaomi Share receiving a 20.7 MB photo](images/android-transfer/phone-receiving.jpg) | ![Xiaomi Share confirms receipt from the Nikon Z7II](images/android-transfer/phone-received.jpg) |

The camera stays awake during transfer. It sends the original JPEG bytes, including the separate JPEG from NEF+JPEG capture. With both modules ready, the two EXPEED 6 processors can share encryption work. If the secondary processor has a handoff error, the main processor checks the retained plaintext before continuing. Use **Export logs** in the Setup Menu to investigate failures.

### On-camera comparison

The same Z 7 II and Xiaomi 14 Pro sent the same 20,724,733-byte `DSC_7167.JPG` over 5 GHz channel 149. Phone time runs from accepting the transfer to saving the file. Camera time covers the download stage. Each row is one run. The received JPEG had the same SHA‑256 as the original on the card.

| Development build | Phone receive time | Camera download | Secondary TLS records |
| --- | ---: | ---: | ---: |
| R17, single E6 encryption | 41.959 s | 38.854 s | 0 |
| R25, dual E6 encryption | 17.730 s | 14.537 s | 632 |
| R28, secondary reads and checks shared plaintext | 16.061 s | 12.817 s | 632 |
| R29, faster CRC-32 | 17.872 s | 14.606 s | 632 |

Neither R28 nor R29 fell back to one processor in these runs. TCP writes totaled 4.589 s and 6.226 s, respectively, so transfer time can vary with link conditions. In ARM replay, R29 reduced the Cortex‑A7 instruction count for a 16 KiB CRC-32 calculation from 163,850 to 77,840. The individual camera runs above did not show a faster end-to-end transfer for R29.
