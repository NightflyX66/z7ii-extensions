"""Build the cumulative camera acceptance image from the migrated features."""

import argparse
from pathlib import Path
import tempfile
import zlib

if __package__:
    from .tools import inline_hooks, module, wifi_aux
else:
    from tools import inline_hooks, module, wifi_aux

EXTENSIONS = Path(__file__).resolve().parent
SDK = EXTENSIONS / "sdk"
SDK_INCLUDE_DIRS = (SDK / "abi", SDK / "core", SDK / "menu", SDK / "movie", SDK / "settings",
                    SDK / "playback", SDK / "display", SDK / "network", SDK / "storage")
CORE = (
    "core/startup.c",
    "core/features.c",
    "core/card_peer.c",
    "core/photo_capture_hooks.c",
    "core/subject_af.c",
    "core/subject_af_face.c",
    "core/subject_af_peer.c",
    "core/nef_file.c",
    "core/reference_files.c",
    "core/inline_call.c",
    "core/shutter_input.c",
    "display/display_packets.c",
    "display/color_publisher.c",
    "display/frame_producers.c",
    "display/focus_feedback.c",
    "display/live_frame.c",
    "display/graphics.c",
    "display/lcd_orientation.c",
    "menu/playback_menu.c",
    "menu/playback_i.c",
    "menu/setup_switch.c",
    "playback/playback.c",
    "menu/feature_labels.c",
    "menu/value_pictures.c",
    "menu/value_picture_codec.c",
    "menu/menu_input.c",
    "menu/raw_input.c",
    "menu/menu_font.c",
    "menu/movie_menu.c",
    "menu/my_menu.c",
    "menu/photo_menu.c",
    "menu/photo_af.c",
    "menu/photo_af_dial.c",
    "display/photo_af_hud.c",
    "display/photo_status.c",
    "display/lcd_presets.c",
    "menu/i_menu.c",
    "menu/photo_af_i.c",
    "menu/f2_menu.c",
    "menu/movie_options.c",
    "movie/movie_ui.c",
    "movie/movie_capture.c",
    "settings/extension_settings.c",
    "settings/user_settings.c",
    "network/wireless.c",
    "network/wifi_idle.c",
    "core/runtime.c",
)
# Keep accepted features here and add only the group currently under camera test.
FEATURES = {
    "z72_iso_double_click": ("iso_double_click/iso.c", "iso_double_click/menu.c"),
    "z72_movie_limit": ("movie_limit/movie_limit.c",),
    "z72_movie_rotation": ("movie_rotation/movie_rotation.c",),
    "z72_movie_raw": ("movie_raw/record.c", "movie_raw/menu.c", "movie_raw/settings.c"),
    "z72_slow_shutter": (
        "movie_slow_shutter/movie_slow_shutter.c",
        "movie_slow_shutter/menu.c",
        "movie_slow_shutter/settings.c",
    ),
    "z72_open_gate": ("movie_open_gate/movie_open_gate.c",),
    "z72_open_gate_playback": ("movie_open_gate/playback.c",),
    "z72_movie_bitrate": ("movie_bitrate/bitrate.c", "movie_bitrate/settings.c"),
    "z72_inverted_playback": ("inverted_playback/rotation.c", "inverted_playback/menu.c", "inverted_playback/draw.c"),
    "z72_burst_playback": ("burst_playback/burst.c",),
    "z72_filtered_playback": ("filtered_playback/catalog.c", "filtered_playback/menu.c", "filtered_playback/settings.c"),
    "z72_portrait_display": ("portrait_display/layout.c", "portrait_display/draw.c",
                             "portrait_display/input.c", "portrait_display/menu.c"),
    "z72_flexible_color": (
        "flexible_color/catalog.c", "flexible_color/menu.c", "flexible_color/render.c", "live_lut/isp_peer.c",
        "flexible_color/shooting_menu.c", "flexible_color/lut_menu.c", "live_lut/full_master.c",
    ),
    "z72_film_simulation": ("flexible_color/film_menu.c", "live_lut/master_grain.c"),
    "z72_soft_glow": ("flexible_color/glow_menu.c",),
    "z72_starlight_view": ("starlight_view/boost.c", "starlight_view/menu.c"),
    "z72_pixel_merge": ("pixel_merge/job.c", "pixel_merge/gallery.c", "pixel_merge/menu.c", "pixel_merge/output.c"),
    "z72_release_mode": ("release_mode/settings.c",),
    "z72_shoulder_countdown": ("shoulder_countdown/countdown.c",),
    "z72_pixel_shift": ("pixel_shift/capture.c", "pixel_shift/menu.c", "pixel_shift/nef.c", "pixel_shift/settings.c"),
    "z72_pre_capture": ("pre_capture/capture.c", "pre_capture/menu.c"),
    "z72_custom_disp": ("custom_disp/cycle.c", "custom_disp/menu.c", "custom_disp/settings.c"),
    # The EVF Setup row shares the display editor and live hooks with z72_custom_disp.
    "z72_custom_evf": (),
    "z72_photo_highlights": ("photo_highlights/display.c", "photo_highlights/menu.c", "photo_highlights/settings.c"),
    "z72_focal_length": ("focal_length/display.c", "focal_length/menu.c"),
    "z72_focus_distance": ("focus_distance/display.c",),
    "z72_framing_grid": ("framing_grid/grid.c", "framing_grid/menu.c"),
    "z72_histogram_horizon": ("histogram_horizon/histogram.c", "histogram_horizon/rotation.c",
                              "histogram_horizon/waveform.c", "histogram_horizon/menu.c"),
    "z72_new_horizon": ("new_horizon/display.c", "new_horizon/menu.c"),
    "z72_firmware_info": ("firmware_info/menu.c",),
    "z72_screenshots": ("screenshots/capture.c", "screenshots/viewport.c",
                        "screenshots/storage.c", "screenshots/menu.c", "screenshots/jpeg.c"),
    "z72_diagnostics": ("diagnostics/export.c", "diagnostics/boot.c"),
    "z72_shutter_sound": ("shutter_sound/audio.c", "shutter_sound/settings.c", "shutter_sound/menu.c"),
    "z72_trap_focus": ("trap_focus/capture.c", "trap_focus/settings.c", "trap_focus/menu.c"),
    "z72_non_cpu_focus": ("non_cpu_focus/menu.c", "non_cpu_focus/meter.c",
                          "non_cpu_focus/phase.c", "non_cpu_focus/rangefinder.c", "non_cpu_focus/ring.c"),
    "z72_afc_feedback": ("afc_feedback/feedback.c", "afc_feedback/menu.c"),
    "z72_subject_boxes": ("subject_boxes/display.c", "subject_boxes/settings.c"),
    "z72_af_area_shortcut": ("af_area_shortcut/hold.c", "af_area_shortcut/input.c", "af_area_shortcut/menu.c", "af_area_shortcut/settings.c"),
    "z72_f2_controls": ("f2_controls/controls.c", "f2_controls/native_input.c", "f2_controls/native_menu.c"),
    "z72_photo_xpan": ("photo_xpan/xpan.c", "photo_xpan/menu.c", "photo_xpan/jpeg.c",
                       "photo_xpan/jpeg_playback.c", "photo_xpan/nef_xmp.c"),
    "z72_composition_reference": (
        "composition_reference/overlay.c", "composition_reference/menu.c",
        "composition_reference/picker.c", "composition_reference/settings.c",
    ),
    "z72_wifi_settings": ("wifi_settings/radio.c", "wifi_settings/menu.c", "wifi_settings/settings.c"),
    "z72_ftp_upload": ("ftp_upload/service.c", "ftp_upload/settings.c", "ftp_upload/menu.c",
                      "ftp_upload/grid.c", "ftp_upload/grid_catalog.c", "ftp_upload/keyboard.c"),
    "z72_browser_gallery": ("browser_gallery/service.c", "browser_gallery/preview.c",
                            "browser_gallery/settings.c", "browser_gallery/menu.c"),
    "z72_subject_tracking": ("subject_tracking/tracking.c",),
    # Reacquisition consumes the live session published by subject_tracking.
    "z72_tracking_reacquire": ("tracking_reacquire/reacquire.c", "tracking_reacquire/menu.c"),
    "z72_people_af": ("people_af/people.c", "people_af/menu.c"),
    "z72_pet_af": ("pet_af/pet.c", "pet_af/menu.c"),
    "z72_subject_shield": ("subject_shield/menu.c",),
    "z72_custom_wide_af": ("custom_wide_af/presets.c", "custom_wide_af/geometry.c",
                           "custom_wide_af/display.c", "custom_wide_af/menu.c"),
    "z72_af_detection": ("custom_wide_af/detection.c",),
    "z72_bird_af": ("bird_af/areas.c", "bird_af/bird_af.c"),
    "z72_aircraft_af": ("aircraft_af/areas.c", "aircraft_af/detector.c"),
    "z72_vehicle_af": ("vehicle_af/areas.c", "vehicle_af/detect.c"),
    "z72_usb_af": ("usb_af/areas.c", "usb_af/ptp.c"),
    "z72_battery_percent": ("battery_percent/menu.c", "battery_percent/display.c"),
    "z72_control_panel_battery": ("control_panel_battery/menu.c", "control_panel_battery/panel.c"),
    "z72_photo_orientation": ("photo_orientation/photo_file.c", "photo_orientation/peer_write.c"),
    # Fires through the trap focus release engine; watches subject AF recognition jobs.
    "z72_auto_capture": ("auto_capture/capture.c", "auto_capture/settings.c", "auto_capture/menu.c"),
}
AUXILIARY = {
    "z72_wifi_settings": ("wifi_settings/auxiliary.c", None, ()),
    "z72_ftp_upload": ("ftp_upload/auxiliary.c", "z72_aux_ftp", ("ftp_request", "ftp_result", "ftp_payload")),
    "z72_browser_gallery": ("browser_gallery/auxiliary.c", "z72_aux_browser_gallery",
                            ("gallery_control", "gallery_request", "gallery_response", "gallery_state",
                             "gallery_data", "gallery_upload")),
}
SLAVE_MODELS = (
    ("BIRD", "bird_af/slave.c", "z72_bird_af_infer"),
    ("AIRCRAFT", "aircraft_af/detector.c", "z72_aircraft_af_infer"),
    ("VEHICLE", "vehicle_af/detect.c", "z72_vehicle_af_infer"),
    ("PEOPLE", "people_af/slave.c", "z72_people_af_infer"),
    ("PET", "pet_af/head.c", "z72_pet_af_infer"),
)

def build_wireless(directory):
    plugins = EXTENSIONS / "plugins"
    units = [unit for name, unit in AUXILIARY.items() if name in FEATURES]
    clients = [client for _, client, _ in units if client]
    registry = directory / "aux_registry.c"
    declarations = "".join(
        f'extern const struct z72_aux_network_client {client};\n' for client in clients)
    entries = "".join(f"&{client}, " for client in clients)
    registry.write_text('#include "wireless_aux.h"\n' + declarations +
                        f'const struct z72_aux_network_client *const z72_aux_clients[] = '
                        f'{{{entries}0}};\n', encoding="ascii")
    image, report = wifi_aux.build(SDK / "network/wireless_aux.c", *(plugins / path for path, _, _ in units),
                                   registry, sdk_dir=SDK, include_dirs=(SDK / "abi", SDK / "network", SDK / "storage"))
    (directory / "wireless_aux_blob.h").write_text(wifi_aux.header(image, report), encoding="ascii")
    exports = "".join(f'#define Z72_AUX_{name.upper()} {report["symbols"][name]}u\n'
                      for _, _, names in units for name in names)
    (directory / "wireless_offsets.h").write_text(exports, encoding="ascii")

def build(*, defines=("Z72_BIRD_S4",)):
    sources = [SDK / name for name in CORE]
    sources.extend(EXTENSIONS / "plugins" / name for files in FEATURES.values() for name in files)
    if "z72_photo_xpan" in FEATURES:
        defines = (*defines, "Z72_PHOTO_XPAN")
    with tempfile.TemporaryDirectory(prefix="z72-feature-registry-") as temp:
        directory = Path(temp)
        if "z72_open_gate_playback" in FEATURES:
            preview = (EXTENSIONS / "plugins/movie_open_gate/playback_preview.udta").read_bytes()
            rows = (", ".join(f"0x{value:02x}" for value in preview[i:i + 16])
                    for i in range(0, len(preview), 16))
            (directory / "open_gate_playback_preview.h").write_text(
                "static const unsigned char preview_data[] = {\n    " + ",\n    ".join(rows) + "\n};\n",
                encoding="ascii")
        build_wireless(directory)
        favorite_keys = [zlib.crc32(name.encode("ascii")) | 0x80000000 for name in FEATURES]
        if len(set(favorite_keys)) != len(favorite_keys):
            raise ValueError("My Menu feature key collision")
        keys = ", ".join(f"{key:#010x}u" for key in favorite_keys)
        (directory / "feature_registry.h").write_text(
            f"#define Z72_FEATURE_COUNT {len(FEATURES)}u\n"
            f"#define Z72_FEATURE_MENU_KEYS {{{keys}}}\n", encoding="ascii")
        declarations = "".join(f'extern __attribute__((visibility("hidden"))) '
                               f'const struct z72_feature {name};\n' for name in FEATURES)
        entries = ", ".join(f"&{name}" for name in FEATURES)
        registry = directory / "registry.c"
        registry.write_text('#include "features.h"\n' + declarations +
                            f'const struct z72_feature *const z72_feature_registry[] = '
                            f'{{{entries}}};\n', encoding="ascii")
        return module.build(*sources, registry, sdk_dir=SDK, include_dirs=(*SDK_INCLUDE_DIRS, directory),
                            defines=(f"Z72_MENU_EXTRA_ROWS={len(FEATURES)}", *defines),
                            check_sources=inline_hooks.check)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--slave-output", type=Path, help="Build the matching R5 subject AF companion")
    args = parser.parse_args()
    if args.slave_output and args.output.resolve() == args.slave_output.resolve():
        parser.error("--output and --slave-output must be distinct")
    try:
        image, report = build()
    except inline_hooks.HookConflict as error:
        parser.exit(1, f"error: {error}\n")
    if args.slave_output:
        slave, slave_report = build_slave()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open("xb") as output:
        output.write(image)
    print(f"{args.output} ({len(image)} bytes, BSS {report['bss_bytes']} bytes)")
    print("Features:", ", ".join(FEATURES))
    if args.slave_output:
        args.slave_output.parent.mkdir(parents=True, exist_ok=True)
        with args.slave_output.open("xb") as output:
            output.write(slave)
        print(f"{args.slave_output} ({len(slave)} bytes, BSS {slave_report['bss_bytes']} bytes)")


def build_slave(*, defines=("Z72_BIRD_S4",)):
    plugins = EXTENSIONS / "plugins"
    with tempfile.TemporaryDirectory(prefix="z72-slave-models-") as temp:
        registry = Path(temp) / "slave_models.c"
        declarations = "".join(f"extern z72_subject_af_infer {fn};\n" for _, _, fn in SLAVE_MODELS)
        entries = "".join(f"    [Z72_SUBJECT_AF_{model}]={fn},\n" for model, _, fn in SLAVE_MODELS)
        registry.write_text('#include "subject_af_peer.h"\n' + declarations +
                            "z72_subject_af_infer *const z72_subject_af_slave_models[Z72_SUBJECT_AF_MODEL_COUNT]={\n" +
                            entries + "};\n", encoding="ascii")
        isp_sources = ()
        if "z72_flexible_color" in FEATURES:
            isp_sources = (plugins / "live_lut/direct_isp_slave.c", plugins / "live_lut/still_jpeg.c")
            defines = (*defines, "Z72_ISP_SLAVE_SERVICE")
        if "z72_photo_xpan" in FEATURES:
            isp_sources += (plugins / "photo_xpan/jpeg_slave.c",)
            defines = (*defines, "Z72_PHOTO_XPAN")
        return module.build(SDK / "core/subject_af_slave.c", *(plugins / path for _, path, _ in SLAVE_MODELS),
                            registry, *isp_sources, slave=True, sdk_dir=SDK, include_dirs=(SDK / "core",),
                            defines=("Z72_SUBJECT_AF_SLAVE", *defines))


if __name__ == "__main__":
    main()
