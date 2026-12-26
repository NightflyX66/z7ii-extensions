# SPDX-License-Identifier: MIT
"""Replay the photo f2 text widgets with Unicorn 2 and the C 1.70 fonts.

Run python -B extensions/tests/f2_grid_text.py Z7_2_0170.bin with the module
build tools on PATH. The original camera update is read only.
"""
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_A15, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP)

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from extensions import build_modules
from tools.build import BASE, extract_master

MODULE, STOP, PAGE = 0x20000000, 0x300fff00, 0xb2bbb7d4
TITLE, DESCRIPTION = 0x30020000, 0x30020200


def replay(firmware):
    packed, info = build_modules.build()
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A15)
    for base, size in [(BASE, (len(firmware)+4095) & ~4095), (MODULE, 12 << 20),
                       (0xb1800000, 32 << 20), (0x30000000, 1 << 20), (0x40000000, 64 << 20)]:
        cpu.mem_map(base, size)
    cpu.mem_write(BASE, firmware)
    src, dst, size = struct.unpack_from('<III', firmware, 0xc018)
    cpu.mem_write(dst, firmware[src-BASE:src-BASE+size])
    cpu.mem_write(MODULE, packed[64:64+info['image_bytes']])

    def symbol(name):
        return MODULE + info['symbols'][name]

    def read(address, size=4):
        return int.from_bytes(cpu.mem_read(address, size), 'little')

    def write(address, value, size=4):
        cpu.mem_write(address, value.to_bytes(size, 'little'))

    def rect(address):
        return struct.unpack('<4H', cpu.mem_read(address, 8))

    def call(address, *args, stop=STOP):
        for i, value in enumerate(args):
            cpu.reg_write(UC_ARM_REG_R0+i, value)
        cpu.reg_write(UC_ARM_REG_SP, STOP-256)
        cpu.reg_write(UC_ARM_REG_LR, STOP+1)
        cpu.emu_start(address | 1, stop, count=4000000)
        assert cpu.reg_read(UC_ARM_REG_PC) == stop, hex(address)

    for offset in info['relocations']:
        write(MODULE+offset, MODULE+read(MODULE+offset))

    # Run the firmware's font workers synchronously instead of dispatching
    # them through the camera OS. Stop just before rasterization.
    workers = {0x106b5bea: 0x106b5c20, 0x106b5c9c: 0x106b5de0, 0x106b5e78: 0x106b5ec8,
               0x106b5f04: 0x106b62be, 0x106b67b6: 0x106b67ee, 0x106b6882: 0x106b68ba}
    heap = 0x40000000
    allocations = {}
    clears, draws = [], []

    def service(cpu, address, size, _):
        nonlocal heap
        if address in workers:
            cpu.reg_write(UC_ARM_REG_PC, workers[address] | 1)
            return
        a, b = cpu.reg_read(UC_ARM_REG_R0), cpu.reg_read(UC_ARM_REG_R1)
        result = 0
        if address in (0x1034fe30, 0x1056a434, 0x1056a43c):
            length = b if address == 0x1056a43c else a
            result = heap
            allocations[result] = length
            heap += (length+31) & ~15
            if address == 0x1056a43c and a:
                cpu.mem_write(result, bytes(cpu.mem_read(a, min(length, allocations[a]))))
        elif address == 0x10643cf8:
            result = 1  # Graphics handle
        elif address == 0x10739c46:
            result = 720 | (480 << 16)
        elif address == 0x106b7476:
            # Inline flash symbol. Only the PNG dimensions are needed.
            width, height = struct.unpack('>II', cpu.mem_read(read(a)+16, 8))
            write(b, width | (height << 16))
            result = 1
        elif address == 0x10635cee:
            result = {0x86a: TITLE, 0x86b: DESCRIPTION}.get(a, 0)
        elif address in (0x1074c548, 0x1074c3cc):
            clears.append(rect(a))
        elif address == 0x1073a6d0:
            layout = read(a+0x60)
            left, bottom, right, top = rect(layout+0x62)
            text = bytes(cpu.mem_read(read(layout+0x70), read(layout+0x28))).decode('utf-16le')
            draws.append(((left, 480-top, right, 480-bottom), read(layout+0xb0, 2),
                          read(layout+0xb2, 2), text))
            result = 1
        cpu.reg_write(UC_ARM_REG_R0, result)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    for address in [*workers, 0x1034fe30, 0x1056a434, 0x1056a43c, 0x10643cf8, 0x10739c46,
                    0x106b7476, 0x10635cee, 0x1074c548, 0x1074c3cc, 0x1073a6d0,
                    # Locks, free, display context, grid icons and property reads.
                    0x10739984, 0x10739988, 0x1034fe7e, 0x1056a438, 0x106449ae,
                    0x1056a100, 0x10739c3a, 0x1063464e, 0x1063c7d4]:
        cpu.hook_add(UC_HOOK_CODE, service, None, address, address)

    call(0x106349f0, stop=0x10634aba)  # Language, font, palette and icon tables
    write(0xb1810764, 0x1073a607)  # Text measurement callback
    call(symbol('z72_f2_extend'), symbol('controls'))
    write(symbol('added'), 1)
    write(symbol('actions'), symbol('z72_fn_action'))
    call(symbol('z72_f2_install'))
    write(PAGE+0x24, 0x30000200)
    write(PAGE+0x16, 5, 2)  # Movie record button
    for i, widget in enumerate((TITLE, DESCRIPTION)):
        call(0x106391ec, PAGE, symbol('root_widgets')+32*(i+2), widget)
        assert read(widget+0x66, 2) == 40  # Stock line advance
    call(symbol('af_menu_summary'), PAGE)
    assert 56 <= rect(TITLE+16)[1] < rect(TITLE+16)[3] <= rect(DESCRIPTION+16)[1]
    assert rect(DESCRIPTION+16)[3] <= 166  # Camera diagram

    def paint(widget, label, language):
        write(0xb1810790, language)
        call(0x106361cc, widget, label)
        clears.clear()
        draws.clear()
        call(read(widget+0x4c), widget, 0)
        bounds = rect(widget+16)
        assert clears and all(area == bounds for area in clears)
        (area, width, height, text), = draws
        assert read(widget+8) == label, (language, hex(label), text)
        assert area == bounds and area[2] < 378  # First button tile
        assert 0 < width <= area[2]-area[0] and 0 < height <= area[3]-area[1], text
        offsets = read(0x116bd130+4*language)+4*label
        start = read(0x116bd1c0+4*language)+read(offsets)
        original = bytes(cpu.mem_read(start, read(offsets+4)-read(offsets))).decode('utf-16le')
        assert text.replace('\n', '') == original or text.replace('\n', ' ') == original, text
        return text

    assert paint(TITLE, 0x70b, 8) == '视频录制按钮'
    assert paint(DESCRIPTION, 0x7fe, 8) == '即时取景信息\n显示关闭'
    write(PAGE+0x16, 7, 2)  # Lens Fn2
    assert paint(TITLE, 0x7d7, 8) == '镜头Fn2按钮'
    assert paint(DESCRIPTION, 0x513, 8) == '亮部重点测光'
    assert paint(DESCRIPTION, 0x7fe, 1) == 'Live view info\ndisplay off'

    # Both labels wrap in French. Repainting the title must still use its
    # own text after the assignment has been measured and drawn.
    title = paint(TITLE, 0x70b, 3)
    assert '\n' in title and '\n' in paint(DESCRIPTION, 0x7fe, 3)
    call(read(TITLE+0x4c), TITLE, 0)
    assert draws[-1][-1] == title

    titles = [read(0x109582f4+20*i+4) for i in range(9)]
    labels = {read(0x1095860c+12*i+4) for i in range(47)} - {0}
    labels.update(read(0x11824624+28*i) for i in range(10))
    labels.update([0x4c8, 0x4c9, 0x4ca, 0x4cb, 0x70e, 0x70f, 0x43c, 0x1ac])
    for language in range(36):
        for widget, ids in [(TITLE, titles), (DESCRIPTION, sorted(labels))]:
            for label in ids:
                paint(widget, label, language)
    print('PASS photo f2 label wrapping and redraw across 36 language slots')


if __name__ == '__main__':
    replay(extract_master(Path(sys.argv[1]).read_bytes()))
