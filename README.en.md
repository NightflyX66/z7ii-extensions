<div align="center">

# Z7II Extensions

**Expanded autofocus, photography, video, and wireless transfer for the Nikon Z 7II**

English · [简体中文](README.md)

[Installation guide](docs/quick-start.md#english) · [Download](https://github.com/JKWTCN/z7ii-extensions/releases) · [Features](#features) · [FAQ](#faq) · [Reporting issues](#reporting-issues) · [Version history](Version.md) · [Building](#building)

</div>

**z8-ui fork · v0.45.0 · host 1.70-r5**

This branch keeps separate monitor and viewfinder pages, one shared [AF subject](docs/af-detection.md#english), separate area and subject icons, and the f2 area shortcuts. The download links and `releases/latest` contain the upstream release. To use the fork, [build from source](#building) and use the four files from `artifacts/card-release` together.

Z7II Extensions is an open-source project based on Nikon’s **C 1.70** firmware. At startup, the host firmware loads a native C module from a memory card. Once you install a compatible host, you can update the extensions by replacing files on the card. You can access the new features through the camera’s shooting menus, i menu, and custom controls.

> [!WARNING]
> **Flashing modified firmware can brick your camera.** Modified firmware and native modules can cause crashes, data loss, hardware damage, or startup failure that requires professional repair. On-camera testing cannot cover every camera or shooting condition.
>
> Back up your data, check the camera model and firmware version, verify file checksums, and make sure the battery has enough charge. Never interrupt a firmware update. Load only trusted modules. Proceed only if you understand and accept these risks. You use this project at your own risk and without warranty.

## Installation and updates

On a Mac, [build Z7II Tools and its five standalone commands](tools/macos/README.md) locally. The camera runs the extensions from the card. No desktop app has to stay open.

| Your current setup | What to do |
| --- | --- |
| First installation or host older than `1.70-r5` | Follow the [illustrated guide](docs/quick-start.md#install-the-host-firmware) to build and install the `1.70-r5` host from Nikon’s original C 1.70 update, then copy the module files. |
| Host `1.70-r5` already installed | Update all four BIN files on the card. |

[Download the standard card package](https://github.com/JKWTCN/z7ii-extensions/releases) · [Tool checksums](releases/SHA256SUMS)

### Copy the module files

1. Wait for card activity to stop. Turn off the camera, remove the battery, then remove the card. Always power down completely before replacing or removing modules.
2. Extract the ZIP and copy `Z72APP.BIN`, `Z72MAIN.BIN`, `Z72SLV.BIN`, and `Z72SMAIN.BIN` to the **root of the same card**. Use the included `SHA256SUMS` to verify the files. [Card file guide](docs/quick-start.md#copy-the-module)
3. Reinsert the card and battery. Wait for the card access lamp next to the **i** button to go out before turning on the camera.

| File                                        | Purpose                                                                                                                               |
| ------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------- |
| `Z72NPCAL.BIN` | Calibration file for [Flexible Color](docs/flexible-color.md#english). Place compatible NP3 presets in `CUSTOMPC/` on the same card. |
| `SHUTTER1.WAV` through `SHUTTER5.WAV`   | Five optional [shutter sound samples](docs/shutter-sound.md).                                                                          |

### Checking the module and host firmware versions

Open **Setup Menu → Custom firmware version**. The first line shows the module version. Look for `BIN: SD` or `BIN: CFB` to see which card supplied the module at startup. Check the host version on your own camera. The [version screen](docs/firmware-version.md) below is an example.

<img src="docs/images/host-firmware-version.jpg" alt="Custom firmware version screen showing the module version, source card, and host firmware version" width="460">

## Features

[Autofocus and subject detection](#autofocus-and-subject-detection) · [Photography](#photography) · [Live view and displays](#live-view-and-displays) · [Video](#video) · [Controls and menus](#controls-and-menus) · [Playback and transfer](#playback-and-transfer)

Follow the feature links for menu locations, supported modes, and on-camera test results. Some features work only in photo mode, on the rear monitor, or at specific video settings.

### Autofocus and subject detection

| Feature                                                                          | Description                                                                                                                                                          |
| -------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [Photo AF-area mode](docs/photo-af-area.md#english) | Choose the area and subject on separate i-menu rows. Wide-area S supports detection, and AF-C offers Dynamic-area S and M |
| [Bird AF](docs/bird-af.md#english)                                                | Detects birds in auto-area and wide-area AF. Falls back to the head when eye detection is uncertain                                                                  |
| [Enhanced face detection](docs/enhanced-face-detection.md#english)                | Supplements Nikon’s detection with head, face, and eye detection in people modes and C1/C2                                                                          |
| [Enhanced animal detection](docs/enhanced-animal-detection.md#english)            | One switch enables supplementary head and eye detection for cats and dogs. Nikon detection takes priority.                                                                        |
| [Subject AF occlusion guard](docs/subject-af-shield.md#english)                   | Compares phase samples within the subject in photo AF-S and AF-C to reduce interference from foreground objects. Off by default.                                     |
| [Aircraft AF](docs/aircraft-af.md#english)                                        | Aircraft detection in photo AF-S and AF-C, with auto-area, wide-area, C1/C2, and offline evaluation results                                                          |
| [Vehicle AF](docs/vehicle-af.md#english)                                          | Vehicle detection in photo AF-S and AF-C, with auto-area, wide-area, C1/C2, and offline evaluation results                                                           |
| [Multiple subject AF boxes](docs/subject-af-multiple-boxes.md#english)            | Shows multiple subjects and both detected eyes in photo Auto-area AF, Wide-area L, C1, and C2. An optional switch lets direction keys select a subject in wide areas |
| [Custom wide-area AF (C1/C2)](docs/custom-wide-area-af.md#english) | Set the size of each custom photo AF area |
| [AF Detection options](docs/af-detection.md#english) | Choose a shared subject for Wide S, L, C1, C2 and Auto-area in the Photo Shooting Menu or the two-row i menu |
| [Subject tracking](docs/subject-tracking.md#english)                              | Start tracking with a half-press or AF-ON in photo AF-C. The targeting reticle returns after power-up                                                                |
| [Reacquire after occlusion](docs/focus-improvements.md#reacquire-after-occlusion) | Helps reacquire a briefly occluded subject in photo AF-C. The Photo Shooting Menu switch is off by default.                                                          |
| [AF-C focus confirmation](docs/afc-focus-feedback.md#english)                     | The focus box turns green in photo AF-C. Choose AF-S only, AF-C only, or both. By default, AF-C beeps once per shutter half-press or AF-ON hold                      |
| [USB external recognition](docs/usb-external-af.md#english)                       | ZBridge detects birds locally via USB OTG in photo AF-S and AF-C, with wide-area, auto-area, and C1/C2 support                                                       |

### Photography

| Feature                                                               | Description                                                                                                                                                                                                           |
| --------------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [Pre-capture](docs/jpeg-pre-capture.md)                                | Half-press the shutter or press AF-ON to buffer 0.3, 0.5, 0.7, or 1 second of JPEG, RAW+JPEG, or RAW images before a full press                                                                                       |
| [Release mode](docs/user-settings.md#release-mode)                     | Remembers Single frame, Continuous L, H or H extended, or Self-timer and its delay across power cycles in AUTO, P, S, A, and M. |
| [Control-panel exposure countdown](docs/shoulder-countdown.md#english) | Automatically shows remaining seconds from 1″ to 30″ during standard timed exposures on host `1.70-r5`                                                                                                            |
| [Self-timer lamp](docs/self-timer-lamp.md#english)                     | Turn off the green countdown light without changing AF assist, red-eye reduction, or the self-timer beep. On by default.                                                                                          |
| [Trap focus](docs/trap-focus.md#english)                               | Releases on focus confirmation, with button or continuous detection and a selectable shot count. Non-CPU lenses can trigger it via the electronic rangefinder.                                                        |
| [Auto capture](docs/auto-capture.md#english)                           | Focus and shoot a burst based on subject size or motion direction and speed. Set the target area, shot count, and interval                                                                                            |
| [Pixel shift shooting](docs/pixel-shift.md#english)                    | Capture 4, 8, 16, or 32 uncompressed 14-bit NEFs using sensor shift. Merge in-camera or in NX Studio                                                                                                                  |
| [Advanced pixel-shift merge](docs/advanced-pixel-shift/README.md) | Fast and Adaptive DNG, with dual EXPEED 6 processing across all six in-camera merge formats |
| [Lens metadata](docs/advanced-pixel-shift/LENS_METADATA.md) | Fill photo lens brand completes blank LensMake fields in newly captured NEF and JPEG files from recognized lens models. Off by default |
| [Photo 3D LUTs](docs/3d-lut.md#english)                                | Use the [Windows converter](releases/cube-to-lut.exe) to create file pairs in `LUT/` on the module card. L01–L16 offer ISP preview, a full 256³ lookup for JPEGs, and adjustable base Picture Control and strength |
| [Film simulation](docs/film-simulation.md#english)                     | Add adjustable grain to JPEGs with stock Picture Controls or 3D LUTs                                                                                                                                                  |
| [Soft glow](docs/soft-glow.md#english)                                 | Add Black mist or White mist to JPEGs independently, with three strength settings                                                                                                                                     |
| [Skin softening](docs/skin-softening.md#english) | Soften skin in the main JPEG using face boxes from the current exposure, with Off, Low, Standard and High settings |
| [Flexible Color](docs/flexible-color.md#english)                       | Preview NP3 presets from the module card in the photo i menu. Dedicated B slots retain your selection across restarts                                                                                                 |
| [Silent shutter sound](docs/shutter-sound.md)                          | Play custom WAV files from the module card, with preview, five volume levels, and burst playback options                                                                                                              |

### Live view and displays

| Feature                                                          | Description                                                                                                                                                                                                                                                                                           |
| ---------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [Composition reference](docs/composition-reference.md#english)    | Choose from six thumbnails, edit and upload via a browser, and press a button for an adjustable-opacity overlay in photo live view                                                                                                                                                                    |
| [Viewfinder area](docs/viewfinder-area.md#english)                | Seven photo framing ratios on the rear monitor and EVF, including 65:24 XPAN. Optional Image crop crops the main JPEG and the embedded JPG and NEF previews. NEF retains its RAW pixels and a reversible crop.                                                                                                                                                     |
| [Starlight view](docs/starlight-view.md#english)                  | Lifts shadows in photo live view for low-light framing.                                                                                                                                                                                                                                               |
| [Photo shooting highlights](docs/photo-highlights.md)             | Independent photo highlight stripes on LCD and EVF, with two patterns and eight thresholds                                                                                                                                                                                                            |
| [Exposure graph and virtual horizon](docs/histogram-horizon.md)   | Histogram or luma waveform for photo live view, movie standby, and recording, with graph overlay on the photo virtual horizon page                                                                                                                                                                    |
| [Virtual horizon style](docs/virtual-horizon.md#english)          | Select the central Type A display, Type B edge scales, or the Z 7II Type C display in the Setup Menu                                                                                                                                                                                                  |
| [Framing grid](docs/framing-grid.md)                              | Off, 2×2, 3×3, 4×4, and Golden ratio, with persistent settings                                                                                                                                                                                                                                     |
| [Portrait display](docs/portrait-ui.md)                           | Photo and movie i menus rotate on the rear screen and in the EVF. Rear-screen shooting information, audio meters and the histogram also rotate                                                                                                                                                        |
| [Custom DISP pages](docs/custom-disp.md) | Four pages each for the monitor and viewfinder, with separate basic and detailed shooting info switches. The monitor also supports the native information display. |
| [Simple exposure comp display](docs/custom-disp.md#simple-exposure-comp-display) | Shows the value beside the ± icon, including `0.0Ev`. Photo and movie switches default to Off, preserving Nikon’s original display in each mode. |
| [Focal length display](docs/focal-length.md) | Shows the current focal length for manual zoom lenses that report it electronically. Custom photo pages include it in Detailed shooting info |
| [Manual focus distance](docs/focus-distance.md#english)           | Shows meters or `∞` above the stock focus scale, including focus-ring adjustments in MF, AF-S, and AF-C and rear-monitor portrait layouts                                                                                                                                                          |
| [Non-CPU lens focus assist](docs/non-cpu-focus-assist.md#english) | Shows sharpness within the focus point on the rear monitor and EVF. The electronic rangefinder is on by default and shows near or far arrows and a green focus box near the center. Supports Nikon and reversed ring directions, an f2 long-press shortcut, and an optional persistent N/R indicator. |
| [Battery percentage display](docs/battery-percent.md)             | Transparent-background percentage inside the rear-screen battery icon in photo and movie modes. The global switch defaults to off.                                                                                                                                                                    |
| [Control panel battery %](docs/control-panel-battery.md#english)  | Shows the battery percentage beside the battery icon on the control panel (top display) on host `1.70-r5`. Off by default.                                                                                                                                                                          |
| [Photo capture status icons](docs/photo-capture-status.md)        | Shows pixel shift, pre-capture, and trap focus status in live view                                                                                                                                                                                                                                    |

### Video

| Feature                                                      | Description                                                                                                        |
| ------------------------------------------------------------ | ------------------------------------------------------------------------------------------------------------------ |
| [Open Gate video](docs/movie-open-gate.md#english)            | In-camera 2058×1372, 3:2 FX video at 25, 29.97, or 50 fps. Select 1372P in the Movie Shooting Menu or the i menu. |
| [RAW video recording](docs/movie-raw.md#english)              | In-camera RAW12 ZRV, with optional simultaneous standard video recording, file splitting, and CinemaDNG export     |
| [Movie slow shutter](docs/movie-slow-shutter.md#english)      | Extends shutter speeds up to one second in movie mode M for supported FX 1080p and 4K settings                     |
| [Extended movie recording](docs/movie-recording-limit.md)     | Record beyond 29:59. On-camera testing reached 38:52 of continuous recording at 1080/60p                           |
| [Increase video bitrate](docs/movie-bitrate.md#english)       | The Movie Shooting Menu offers higher bitrates for eight stock high-quality modes and all three 1372P rates.       |
| [Automatic video orientation](docs/video-rotation.md#english) | Locks orientation when each MOV or MP4 file opens and writes it to the video track                                 |

### Controls and menus

| Feature                                                           | Description                                                                                                                                           |
| ----------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------- |
| [Photo f2 Custom controls](docs/f2-custom-controls.md#english)     | Assign functions to the multi-selector directions, OK, playback, release mode, and delete buttons. The camera diagram highlights the selected button. |
| [AF-area shortcuts](docs/af-area-shortcut.md) | All 13 photo controls support a fixed area, **Cycle AF-area mode** or **AF-area mode + AF-ON**. Hold the button to recall an area and focus, then release to restore the previous area |
| Double-press ISO shortcut                                         | Enable in the Setup Menu, then press ISO twice within 350 ms to switch between auto and manual ISO                                                    |
| [My Menu](docs/my-menu.md#english)                                 | Add, remove, and rank extension favorites in Nikon My Menu. The module card stores the list and its order.                                            |
| [U1, U2, and U3 extension settings](docs/user-settings.md#english) | Save and reset photo and movie extension settings per slot through the camera menus. Each extension has its own CFG on the module card.               |
| [Screen capture](docs/screen-capture.md#english)                   | Save menus, live view, or playback information as JPEG, BMP, or both with one assigned f2 button.                                                     |
| [Inertial menu scrolling](docs/menu-scroll.md#english)             | Enable **Elegant animation** in the Setup Menu to flick through vertical lists and tap to stop. Off by default.                                              |
| [Menu help and values](docs/menu-help.md#english)                  | Press `?` for help in the Photo Shooting and Setup menus. Some settings show their current values as Nikon-style pictures.                            |
| [Menu localization](docs/menu-localization.md)                     | English, Simplified Chinese, and Traditional Chinese labels for the extension settings                                                                |
| [Export log](docs/firmware-version.md#导出日志--export-log)        | Save startup, focus box, and recording diagnostics to the module card from the Setup Menu                                                             |

### Playback and transfer

| Feature                                                | Description                                                                                                                        |
| ------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------- |
| [Keep playback and menus on LCD](docs/lcd-hold.md#english) | Two Setup Menu switches keep playback or full menus on the LCD when you cover the eye sensor. Press `?` for help.                  |
| [Upside-down photo playback](docs/inverted-playback.md) | Automatically rotates JPG and NEF photos upright. The dedicated Playback Menu switch is on by default.                             |
| [Burst playback](docs/burst-playback.md#english)        | Group bursts in thumbnails, use the sub-selector to move between and within bursts in full frame, and keep groups across restarts. |
| [Filtered playback](docs/filtered-playback.md)          | Filter full-frame and thumbnail playback by protection, image type, rating, and date                                               |
| [Browser gallery](docs/browser-gallery.md#english)      | Browse CFexpress/XQD and SD photos, filter by card, rating, protection, or date, and download original JPG and NEF files           |
| [Android transfer](docs/android-transfer.md#english) | Send original JPEGs from the playback i menu or select a batch in the Setup Menu, then accept with system sharing on the phone |
| [FTP upload](docs/ftp-upload.md#english)                | Select photos and videos from both cards in one grid and batch upload with an optional 4 MiB send buffer                           |
| [Wi-Fi settings](docs/wifi-settings.md)                 | Select the operating region, toggle 80 MHz hotspot mode, connect to 5 GHz networks, or create a Wi-Fi 5 hotspot                    |

Choose the Wi-Fi region where you actually use the camera. On-camera tests do not establish regulatory compliance. Read the [Wi-Fi operating limits and risk notice](docs/wifi-settings.md#important-limits-and-risk-notice--使用限制与风险声明) before use.

## FAQ

### Why does the camera still show the old module version?

When both cards are ready and both contain `Z72APP.BIN`, the host gives **SD priority**. If you updated only the CFexpress card, check the version screen for `BIN: SD`. In testing, the module loaded faster from CFexpress. To load from that card, fully power down and move `Z72APP.BIN` off the SD card.

To temporarily disable extensions, fully power down and remove `Z72APP.BIN` from both cards. The host firmware stays on the camera.

### Where are settings and logs stored?

The camera uses **the card that supplied the module at startup** for settings and companion files. Changing the primary slot does not change this location. The camera creates the folder when you first save a setting or export a log.

| Card file system | Double-press ISO setting | Diagnostic log              |
| ---------------- | ------------------------ | --------------------------- |
| exFAT            | `EXTENSIONS/ISO.CFG`   | `EXTENSIONS/Z72DGnnn.LOG` |
| FAT32            | `Z72EXT/ISO.CFG`       | `Z72EXT/Z72DGnnn.LOG`     |

If your FAT32 card still has an old `EXTENSIONS/` folder or you previously used only `Z72APP.CFG`, back up your settings and follow the [migration instructions](docs/quick-start.md#settings-folder).

### Why does live view stutter during pre-capture, and why are some photos missing?

[Pre-capture](docs/jpeg-pre-capture.md) temporarily enables silent photography and Continuous H (extended). Live view may stutter or skip frames. The camera can list photos before it finishes writing them, so playback may briefly show “Cannot display this file.” Wait for card activity to stop and try again. **If the card cannot keep up, some frames may be lost.** When you turn off pre-capture, the camera restores your settings after the burst and card writes finish.

### What should I do before using pixel shift?

[Camera measurements](docs/pixel-shift-measurements.md) suggest that individual cameras can fall outside the target range of 0.5 ± 0.05 pixels for a half-pixel shift. Run [automatic calibration](docs/IBIS-calibration.md#why-calibrate) on your camera before first use and again before important shoots. Pixel shift temporarily selects single-frame release and enables silent photography and vibration reduction. Turning it off restores the previous settings.

Merge the images in-camera to TIF, NEFX, JPEG, or DNG. On a computer, you can also use [Parsek NEFX for Windows x64](releases/parsek-nefx-gui.exe) to create an NEFX file and export it from NX Studio.

### What are the video recording and playback limits?

- **Open Gate** uses FX. Stop recording, disable RAW video and movie slow shutter, then select a 1372P rate under **Frame size/frame rate**. The camera plays Open Gate MOV files at 25p, 29.97p, and 50p, and Open Gate MP4 files at 25p. [Recording at 50p](docs/movie-open-gate.md#recording-at-50p) · [In-camera playback](docs/movie-open-gate.md#in-camera-playback)
- **RAW video** depends on scene complexity and sustained card write speed. By default, the camera repeats the previous frame on timeout. Drag the first `.ZRV` segment into the [Windows converter](releases/ZRV-CinemaDNG.exe) to join the segments and export CinemaDNG.
- **Slow-shutter footage** may play too fast in-camera at 4K. At 1080p it plays at the intended speed. The camera also ignores orientation metadata during playback. Use an external player that supports [video orientation](docs/video-rotation.md#english).
- **Extended recording** can still stop if the camera overheats, and the camera may shut down. Review the [recording precautions](docs/movie-recording-limit.md) before shooting.

### How do I review photos taken with USB external recognition?

[USB external recognition](docs/usb-external-af.md#english) requires the [ZBridge Android app](https://github.com/JKWTCN/ZBridge). Wait for the camera to finish writing to the card, then disconnect USB to review the photos on the camera.

## Reporting issues

If you can still use the menus, select **Setup Menu → Export log** just below **Custom firmware version** before turning off the camera. Check the result on the right, then look for the new `Z72DGnnn.LOG` file in the settings folder on the module card.

If the camera freezes, export the log as soon as you can after restarting. Keep any `EXMASnnn.LOG` or `EXSLAnnn.LOG` files with the same number and check their UTC timestamps against the time of the failure.

When opening a [GitHub issue](https://github.com/JKWTCN/z7ii-extensions/issues), include the module and host versions, which card supplied the module, the shooting mode, steps to reproduce the problem, and what you expected and observed. Review any log before sharing it publicly. See the [log field guide](docs/firmware-version.md#导出日志--export-log).

## AF model training

Train bird, aircraft, vehicle, people, or pet models using public datasets and the included augmentation scripts. [AF model training](docs/af-model-training.md)

## Building

### Card modules

To build the combined module, use Python 3.12 with LLVM’s `clang` and `ld.lld` on your PATH. Use Clang with `#embed` support and choose an output file that does not already exist.

```powershell
python -B extensions/build_modules.py --output artifacts/release-modules/Z72APP.BIN --slave-output artifacts/release-modules/Z72SLV.BIN
python -B tools/build_ad_card_host.py --baseline releases/latest --modules-dir artifacts/release-modules --output-dir artifacts/card-release
```

Feature implementations are in `extensions/plugins/`. The module SDK, shared interfaces, and linker script are in `extensions/sdk/`. The loader source is in `host/`. [Build manifest](extensions/build_modules.py)

The first command builds the two feature images. The second generates both card entry points and writes the four BIN files, resources, and checksums to the standard card package directory. [Package layout](docs/card-installation.md#english)

### Host firmware

Download [build-master.exe](releases/build-master.exe) for the standalone Windows GUI ([SHA-256](releases/SHA256SUMS)). It builds the `1.70-r5` dual EXPEED 6 host and writes the complete update and a JSON verification report. It selects Chinese or English from the Windows display language. On-camera tests verified companion-module startup from SD and separately verified offload for Bird and Vehicle AF on CFexpress. Its Rust source is in `tools/build-master`.

Build the desktop application with Rust on Windows.

```powershell
Push-Location tools/build-master
cargo build --release
Pop-Location
```

Run `tools/build-master/target/release/build-master.exe`, select the original C 1.70 update package and a new output filename, then click **Build host firmware**. The Windows x64 MSVC build links the C runtime statically.

With Python 3.12 and LLVM `clang`, `ld.lld`, `llvm-objcopy`, and `llvm-nm`, `tools/build-master.py` builds the `1.70-r5` dual EXPEED 6 update from the original C 1.70 package and writes a JSON verification report.

```powershell
New-Item -ItemType Directory -Force artifacts | Out-Null
python -B tools/build-master.py --stock-package "path/to/original/Z7_2_0170.bin" --output artifacts/Z7_2_0170.bin
```

You can also run `tools/build.py` with the arguments in the example above.

Both scripts extract the two EXPEED 6 firmware members from the original package and verify the inputs, generated images, and complete output by SHA-256. They unpack the result again to verify every member. The fixed package header digest applies to the current `1.70-r5` build. Choose a new output filename and supply the original firmware package locally. The repository includes neither the original firmware nor a generated update package.

## License

[MIT](LICENSE) © 2026 JKWTCN. The supplemental menu glyphs for trap focus, silent shutter sound, filtered playback, and the browser gallery carry their own [font license](releases/menu-font-license.txt). The lens table of the advanced pixel-shift merge contains data derived from the Lensfun database under CC BY-SA 3.0; see [NOTICE](NOTICE).
