"""Exercise the standalone commands and check the app embeds the same binaries."""

import json
import os
from pathlib import Path
import plistlib
import random
import re
import shutil
import signal
import struct
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
APP = HERE.parents[1] / "artifacts/macos/Z7II Tools.app"
BIN = APP.parent / "bin"


def command(name, *args, success=True, language="en"):
    result = subprocess.run([BIN / name, *args], text=True, capture_output=True, timeout=180,
                            env={**os.environ, "Z7II_TOOLS_LANG": language})
    if result.returncode != (0 if success else 1):
        raise AssertionError(f"{name} returned {result.returncode}\n{result.stdout}\n{result.stderr}")
    return result.stdout + result.stderr


def ifd(entries):
    return (struct.pack("<H", len(entries)) +
            b"".join(struct.pack("<HHII", *entry) for entry in sorted(entries)) + bytes(4))


def fields(data, offset):
    count, = struct.unpack_from("<H", data, offset)
    return {tag: value for tag, _, _, value in
            struct.iter_unpack("<HHII", data[offset + 2:offset + 2 + count * 12])}


def make_nef(path):
    # Full-size packed 14-bit Bayer strip and the minimal Z 7II directories
    # required for decoding, alignment, writing NEFX and checking its tags.
    width, height = 8288, 5520
    stride = width * 14 // 8
    header = bytearray(4096)

    def put(offset, payload):
        header[offset:offset + len(payload)] = payload

    put(0, b"II*\0\x08\0\0\0")
    put(8, ifd([(0x10F, 2, 18, 96), (0x110, 2, 12, 116), (0x112, 3, 1, 1),
                (0x14A, 4, 2, 128), (0x8769, 4, 1, 512)]))
    put(96, b"NIKON CORPORATION\0")
    put(116, b"NIKON Z 7_2\0")
    put(128, struct.pack("<II", 144, 192))
    put(144, ifd([(0xFE, 4, 1, 1)]))
    put(192, ifd([
        (0xFE, 4, 1, 0), (0x100, 4, 1, width), (0x101, 4, 1, height), (0x102, 3, 1, 14),
        (0x103, 3, 1, 34713), (0x106, 3, 1, 32803), (0x111, 4, 1, len(header)),
        (0x115, 3, 1, 1), (0x116, 4, 1, height), (0x117, 4, 1, stride * height),
        (0x11C, 3, 1, 1), (0x828D, 3, 2, 0x20002), (0x828E, 1, 4, 0x2010100),
    ]))
    put(512, ifd([(0x829A, 5, 1, 608), (0x829D, 5, 1, 616), (0x8827, 3, 1, 100),
                  (0x927C, 7, 192, 1024)]))
    put(608, struct.pack("<IIII", 1, 125, 4, 1))
    put(1024, b"Nikon\0\x02\x11\0\0II*\0\x08\0\0\0")
    put(1042, ifd([(0x0C, 5, 2, 150), (0x11, 4, 1, 90), (0x45, 3, 4, 118), (0x93, 3, 1, 10)]))
    put(1124, ifd([]))
    put(1152, struct.pack("<HHHH", 16, 8, 8256, 5504))
    put(1184, struct.pack("<IIII", 2, 1, 3, 2))
    tile = random.Random(42).randbytes(stride * 120)
    with path.open("wb") as f:
        f.write(header)
        for _ in range(height // 120):
            f.write(tile)


class MacTools(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="Z 7II 测试 ")
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_bundle(self):
        subprocess.run(["codesign", "--verify", "--strict", "--deep", APP], check=True)
        for tool in ("build-master", "cube-to-lut", "parsek-nefx", "ibis-nefx-repair", "zrv-cinemadng"):
            with self.subTest(tool=tool):
                self.assertIn("Usage:", command(tool, "--help"))
                self.assertTrue((BIN / tool).read_bytes() == (APP / "Contents/Helpers" / tool).read_bytes())

    def test_camera_update(self):
        resources = APP / "Contents/Resources/Card"
        release = HERE.parents[1] / "releases/latest"
        version = (release / "VERSION").read_text().strip()
        info = plistlib.loads((APP / "Contents/Info.plist").read_bytes())
        self.assertEqual("v" + info["CFBundleShortVersionString"], version)
        for name in ("VERSION", "SHA256SUMS", "Z72APP.BIN", "Z72MAIN.BIN", "Z72SLV.BIN", "Z72SMAIN.BIN", "Z72NPCAL.BIN"):
            self.assertEqual((resources / name).read_bytes(), (release / name).read_bytes())
        tester = self.root / "check-updates"
        subprocess.run(["xcrun", "swiftc", "-module-cache-path", APP.parents[1] / "macos-build/modules",
                        HERE / "CameraUpdate.swift", HERE / "Localization.swift",
                        HERE / "tests/CameraUpdateTests.swift", "-o", tester], check=True)
        subprocess.run([tester, self.root, resources, version], check=True)

    def test_file_selection_and_movie_preview(self):
        clip = self.root / "Sample.ZRV"
        movie = clip.with_suffix(".MOV")
        make_segment(clip, 1)
        make_segment(clip.with_suffix(".Z00"), 2, missing=True)
        make_movie(movie, 3)
        info = command("zrv-cinemadng", "--info", "--movie", movie, clip)
        (self.root / "clip.json").write_text(info)
        tester = self.root / "check-inputs"
        subprocess.run(["xcrun", "swiftc", "-module-cache-path", APP.parents[1] / "macos-build/modules",
                        HERE / "Tool.swift", HERE / "Localization.swift", HERE / "tests/main.swift", "-o", tester], check=True)
        subprocess.run([tester, self.root], check=True)

    def test_localization(self):
        resources = APP / "Contents/Resources/zh-Hans.lproj"
        strings = json.loads(subprocess.check_output(
            ["plutil", "-convert", "json", "-o", "-", resources / "Localizable.strings"]))
        keys = {key for path in HERE.glob("*.swift")
                for key in re.findall(r'\btr\("([^"]+)"', path.read_text())}
        self.assertEqual(keys, set(strings))
        for key, value in strings.items():
            self.assertTrue(value)
            self.assertEqual(key.count("%@"), len(re.findall(r"%(?:\d+\$)?@", value)), key)

        # Use a minimal bundle so Foundation resolves language preferences
        # exactly as in the app, without changing the user's defaults.
        contents = self.root / "LanguageTest.app/Contents"
        tester = contents / "MacOS/LanguageTest"
        tester.parent.mkdir(parents=True)
        shutil.copytree(resources, contents / "Resources/zh-Hans.lproj")
        info = plistlib.loads((APP / "Contents/Info.plist").read_bytes())
        info.update(CFBundleIdentifier="local.z7ii.language-test", CFBundleExecutable=tester.name)
        (contents / "Info.plist").write_bytes(plistlib.dumps(info))
        subprocess.run(["xcrun", "swiftc", "-module-cache-path", APP.parents[1] / "macos-build/modules",
                        HERE / "Tool.swift", HERE / "Localization.swift", HERE / "tests/LanguageTests.swift",
                        "-o", tester], check=True)
        for system, selection, expected in [("en", "system", "en"), ("zh-Hans", "system", "zh-Hans"),
                                             ("en", "zh-Hans", "zh-Hans"), ("zh-Hans", "en", "en")]:
            subprocess.run([tester, expected, "-AppleLanguages", f"({system})",
                            "-interfaceLanguage", selection], check=True)

    def test_chinese_messages(self):
        def chinese(name, *args, success=True):
            return command(name, *args, language="zh-Hans", success=success)

        invalid = self.root / "原厂.bin"
        invalid.write_bytes(b"invalid")
        self.assertIn("原厂固件校验失败", chinese("build-master", invalid, self.root / "host.bin", success=False))
        self.assertIn("已导出", chinese("cube-to-lut", HERE / "Identity.cube", self.root / "Pair.LUT"))
        self.assertIn("请选择", chinese("parsek-nefx", "--calculate-only", invalid, success=False))
        self.assertIn("文件夹中没有可处理的 NEFX", chinese("ibis-nefx-repair", self.root, success=False))
        clip = self.root / "视频.ZRV"
        make_segment(clip, 1)
        self.assertEqual(json.loads(chinese("zrv-cinemadng", "--info", clip))["frames"], 1)
        self.assertIn("已保存", chinese("zrv-cinemadng", "-o", self.root, clip))

    def test_merge_and_repair(self):
        frames = [self.root / f"DSC_{i}.NEF" for i in range(4)]
        make_nef(frames[0])
        # Identical exposures have a known alignment and can share disk space.
        for other in frames[1:]:
            os.link(frames[0], other)
        log = command("parsek-nefx", "--calculate-only", *frames[:2])
        self.assertIn("Aligned 2/2", log)
        self.assertIn("correlation 1.0000", log)
        output = self.root / "Merge.NEFX"
        self.assertFalse(output.exists())
        command("parsek-nefx", "--reference-motion", "--correct-ca", "-o", output, *frames)
        with output.open("rb") as f:
            header = f.read(8192)
        sensor = fields(header, 192)
        self.assertEqual((sensor[256], sensor[257]), (8256, 5504))
        self.assertEqual(output.stat().st_size, sensor[0x111] + 8256 * 5504 * 21 // 4)
        self.assertIn("Already compatible", command("ibis-nefx-repair", output))
        note = fields(header, 512)[0x927C] + 18
        # Reproduce the legacy NX Studio tag on our generated test file.
        tag = header.index(struct.pack("<HHII", 0x93, 3, 1, 10), note) + 8
        with output.open("r+b") as f:
            f.seek(tag)
            f.write(b"\x03")
        command("ibis-nefx-repair", self.root)
        copy = self.root / "Merge_NX_compatible.NEFX"
        with copy.open("rb") as f:
            self.assertEqual(f.read(len(header)), header)
        self.assertEqual(copy.stat().st_size, output.stat().st_size)
        with output.open("rb") as f:
            f.seek(tag)
            self.assertEqual(f.read(1), b"\x03")
        command("ibis-nefx-repair", output, success=False)

    def test_firmware_validation(self):
        stock = self.root / "Z7_2_0170.bin"
        output = self.root / "Host.bin"
        report = self.root / "Host.bin.json"
        stock.write_bytes(b"wrong size")
        command("build-master", stock, output, success=False)
        with stock.open("wb") as f:
            f.truncate(48_494_024)  # correct size, wrong digest
        command("build-master", stock, output, success=False)
        self.assertFalse(output.exists() or report.exists())
        report.write_bytes(b"keep")
        command("build-master", stock, output, success=False)
        self.assertEqual(report.read_bytes(), b"keep")
        self.assertFalse(output.exists())

    def test_lut_pair(self):
        source = HERE / "Identity.cube"
        preview = self.root / "Test 01.LUT"
        companion = preview.with_suffix(".Y3D")
        command("cube-to-lut", source, preview)
        small, large = preview.read_bytes(), companion.read_bytes()
        self.assertEqual(small[:4], b"ISP1")
        self.assertEqual(large[:4], b"Y3D2")
        self.assertEqual(struct.unpack_from("<II", large, 8), (256, len(large) - 16))
        digest = 2166136261
        for byte in small + large[16:]:
            digest = ((digest ^ byte) * 16777619) & 0xFFFFFFFF
        self.assertEqual(struct.unpack_from("<I", large, 4)[0], digest)
        preview.unlink()
        command("cube-to-lut", source, preview, success=False)
        self.assertEqual(companion.read_bytes(), large)
        self.assertFalse(preview.exists())
        command("cube-to-lut", source, self.root / "Bad.name.LUT", success=False)

    def test_segmented_video(self):
        source = self.root / "Clip.ZRV"
        movie = source.with_suffix(".MOV")
        make_segment(source, 1)
        make_segment(source.with_suffix(".Z00"), 2, missing=True)
        make_movie(movie, 3)
        tool = "zrv-cinemadng"
        sync = ["--movie", movie]
        info = json.loads(command(tool, "--info", *sync, source))
        self.assertEqual((info["parts"], info["frames"], info["dropped"]), (2, 2, 1))
        self.assertEqual(info["movie"], dict(frames=3, sync=1, timeouts=1, unknown=0))
        args = ["-o", self.root, source]
        command(tool, "--black-level", "4095", *args, success=False)
        command(tool, *args)
        seq = self.root / "Clip_CinemaDNG"
        with (seq / "Clip_000001.dng").open("rb") as f:
            data = f.read(4096)
        tags = fields(data, 8)
        self.assertEqual((tags[256], tags[257], tags[274], tags[50714]), (2070, 1166, 6, 310))
        self.assertEqual(struct.unpack_from("<HH", data, tags[273]), (0x123, 0x456))
        with (seq / "Clip_000002.dng").open("rb") as f:
            f.seek(tags[273])
            self.assertEqual(struct.unpack("<HH", f.read(4)), (0x123, 0x456))
        self.assertEqual((seq / "Clip.wav").stat().st_size, 44 + 2 * 1920 * 4)
        self.assertTrue((seq / "Clip_dropped_frames.csv").is_file())
        command(tool, *args, success=False)
        command(tool, "--details", *args)
        command(tool, "--details", *args)
        self.assertTrue((self.root / "Clip_frame_details_2.csv").is_file())
        command(tool, "--report", *args)
        self.assertTrue((self.root / "Clip_dropped_frames.csv").is_file())
        command(tool, *sync, "--missing", "black", "--black-level", "240", *args)
        synced = self.root / "Clip_CinemaDNG_MOV"
        self.assertEqual(len(list(synced.glob("*.csv"))), 3)
        self.assertEqual((synced / "Clip.wav").stat().st_size, 44 + 3 * 1920 * 4)
        for i, expected in enumerate([240, 0x123, 240], 1):
            with (synced / f"Clip_{i:06d}.dng").open("rb") as f:
                f.seek(tags[273])
                self.assertEqual(struct.unpack("<H", f.read(2))[0], expected)

    def test_cancel(self):
        source = self.root / "Cancel.ZRV"
        make_segment(source, 1, missing=True)
        # Repeat a small timeout record to keep the exporter busy until interrupted.
        data = source.read_bytes()
        with source.open("wb") as f:
            f.write(data[:4096])
            for i in range(1, 65):
                frame = bytearray(data[4096:8192])
                struct.pack_into("<I", frame, 12, i)
                f.write(frame)
        with subprocess.Popen([BIN / "zrv-cinemadng", "-o", self.root, source],
                              stderr=subprocess.PIPE, text=True) as task:
            self.assertEqual(task.stderr.readline().strip(), "Frames 0/64")
            task.send_signal(signal.SIGINT)
            self.assertEqual(task.wait(timeout=20), 1)
        self.assertEqual(list(self.root.iterdir()), [source])


def make_segment(path, ordinal, missing=False):
    """One ZRV13 frame, PCM, orientation and a movie frame map."""
    def block(tag, *words):
        return (tag + struct.pack(f"<{len(words)}I", *words)).ljust(64, b"\0")

    with path.open("wb") as f:
        f.write(block(b"ZRS1", 13, 0x01700072, 64, 2070, 1166, 3120, 12, 25, 1,
                      0x02010100, 2070, 1166))
        f.write(struct.pack("<II4sI4sI", 0, 1, b"ZMS1", 37, b"ZOR1", 6))
        f.seek(4096)
        size = 0 if missing else 3120 * 1166
        f.write(block(b"ZFR1", 64, size, ordinal, 0x54900000, 0, 0, 0,
                      int.from_bytes(b"ZBL1", "little"), 310, 1, 0, 0, 0, 0, 3 if missing else 2))
        if not missing:
            f.write(b"\x23\x61\x45")
        offset = 4096 + ((size + 64 + 4095) // 4096) * 4096
        f.seek(offset)
        f.write(block(b"ZAV1", 64, 8192, 0, 1, 0, 1920, 0, 48000, 2, 16))
        f.write(struct.pack("<III", 1, 2, 1))
        f.write(bytes([ordinal]) * (1920 * 4))
        f.write(struct.pack("<I", ordinal + 1))
        f.seek(offset + 8192)
        f.write(block(b"ZEND", 64, 2, 1, 1, 0, 0, 0, 0, 0, 0, 2, 2))


def make_movie(path, frames):
    # Only the video track metadata is needed to check the time mapping.
    def atom(tag, body):
        return struct.pack(">I4s", 8 + len(body), tag) + body

    clock = bytes(12) + struct.pack(">II", 25, frames)
    table = (atom(b"stsd", struct.pack(">III4s", 0, 1, 8, b"avc1")) +
             atom(b"stts", struct.pack(">IIII", 0, 1, frames, 1)) +
             atom(b"stsz", struct.pack(">III", 0, 0, frames)))
    media = (atom(b"hdlr", bytes(8) + b"vide") + atom(b"mdhd", clock) +
             atom(b"minf", atom(b"stbl", table)))
    path.write_bytes(atom(b"moov", atom(b"mvhd", clock) + atom(b"trak", atom(b"mdia", media))))


if __name__ == "__main__":
    unittest.main(verbosity=2)
