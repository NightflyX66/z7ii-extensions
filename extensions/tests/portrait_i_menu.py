# SPDX-License-Identifier: MIT
"""Run with Unicorn 2, the module toolchain and a local C 1.70 firmware file.

python -B extensions/tests/portrait_i_menu.py Z7_2_0170.bin
"""
from pathlib import Path
import struct
import sys

from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_MODE_THUMB
from unicorn.arm_const import (UC_CPU_ARM_CORTEX_A15, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
                               UC_ARM_REG_SP)

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from extensions import build_modules
from tools.build import BASE, extract_master

MODULE, STOP = 0x20000000, 0x30010000
APP, ROOTS, MENU, STATE = 0xb1821b18, 0xb202f728, 0xb1821a08, 0xb1821964
OUTPUT, MODE, TARGET = 0xb181d3a4, 0xb25519b8, 0xb1808bec
MESSAGE, RECT, TOUCH = 0xb3000000, 0xb3000040, 0xb3000080
REGISTRY, OSD = 0xb3002000, 0xb181d384
IMAGE, DESC, FONT, ORIGIN = 0xb3000200, 0xb3000300, 0xb3010000, 0xb3000400
LANDSCAPE, LEFT, RIGHT, INVERTED = 4, 1, 2, 3


def replay(firmware, packed, info, *, movie, evf):
    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB)
    cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_A15)
    for address, size in [(BASE, (len(firmware)+4095) & ~4095), (MODULE, 12 << 20),
                          (0xb1800000, 32 << 20), (0x30000000, 0x20000)]:
        cpu.mem_map(address, size)
    cpu.mem_write(BASE, firmware)
    src, dst, size = struct.unpack_from('<III', firmware, 0xc018)
    cpu.mem_write(dst, firmware[src-BASE:src-BASE+size])
    cpu.mem_write(MODULE, packed[64:64+info['image_bytes']])

    def read(address, size=4):
        return int.from_bytes(cpu.mem_read(address, size), 'little')

    def write(address, value, size=4):
        cpu.mem_write(address, value.to_bytes(size, 'little'))

    def symbol(name):
        return MODULE + info['symbols'][name] if isinstance(name, str) else name

    def call(name, arg=0):
        cpu.reg_write(UC_ARM_REG_R0, arg)
        cpu.reg_write(UC_ARM_REG_SP, STOP-16)
        cpu.reg_write(UC_ARM_REG_LR, STOP+1)
        cpu.emu_start(symbol(name) | 1, STOP, count=100000)
        assert cpu.reg_read(UC_ARM_REG_PC) == STOP
        return cpu.reg_read(UC_ARM_REG_R0)

    for offset in info['relocations']:
        write(MODULE+offset, MODULE+read(MODULE+offset))

    wakes, clears, paints, taps, rebuilds = [], [], [], [], []
    movie_events, directions = [], []
    images, matrices = [], []
    stock_nav = read(0x123be178) & ~1
    now, busy, blocked, enabled = 1000, 0, 0, 1
    frame_callback = None
    switch_during_rebuild = False

    def service(cpu, address, size, _):
        nonlocal frame_callback
        arg = cpu.reg_read(UC_ARM_REG_R0)
        result = 0
        if address == symbol('og_i_event') & ~1:
            assert movie and arg == 2
            movie_events.append(read(STATE, 2))
            return  # Run the registered movie handler around the native event.
        if address == stock_nav:
            directions.append(arg)
        elif address == symbol('cloud_i_notify') & ~1:
            assert not movie
        elif address == 0x104bd99e:
            assert arg == 0x1b
        elif address == 0x10634088:
            assert cpu.reg_read(UC_ARM_REG_R1) == 0x80
            wakes.append(now)
        elif address == 0x1062e59c:
            result = now
        elif address == 0x106355a0:
            result = busy
        elif address == 0x1061dd6c:
            assert arg == 0x2c
            result = blocked
        elif address == symbol('rotation_enabled') & ~1:
            result = enabled
        elif address == symbol('z72_photo_af_count') & ~1:
            result = 11  # Include the registered photo AF event handler.
        elif address == symbol('z72_inline_call_install') & ~1:
            # Use the actual live frame hook. Menu scrolling also has a
            # file-local frame_ready symbol in the linked module.
            assert read(arg) == 0x103e1dea
            frame_callback = cpu.reg_read(UC_ARM_REG_R1)
            result = 1
        elif address == symbol('z72_photo_af_i_prepare') & ~1:
            result = 1
        elif address == 0x105c0a18 and read(STATE+0x20):
            # The native event-2 controller calls its own update. Supply
            # its first synchronous graphics request instead of hardware.
            assert read(STATE+0x24) == 1
            rebuilds.append(read(STATE, 2))
            if switch_during_rebuild:
                select_display(not evf)
                write(sensor, INVERTED, 1)
                cpu.mem_write(RECT, stock_rect(0x116be3dc if evf else 0x116be3e4, not evf))
            cpu.reg_write(UC_ARM_REG_R0, MESSAGE)
            cpu.reg_write(UC_ARM_REG_PC, symbol('portrait_draw'))
            return
        elif address == 0x105a95f2:
            clears.append(struct.unpack('<4I', cpu.mem_read(arg, 16)))
        elif address == 0x1054ba98:
            command, payload = read(arg+16), read(arg+20)
            if command == 0x42010019:
                images.append(struct.unpack('<25I', cpu.mem_read(payload, 100)))
            elif command == 0x42010034:
                # Invoke the scoped font painter with a null bounds argument.
                sp = cpu.reg_read(UC_ARM_REG_SP)-8
                write(sp, 0)
                write(sp+4, cpu.reg_read(UC_ARM_REG_LR))
                cpu.reg_write(UC_ARM_REG_SP, sp)
                cpu.reg_write(UC_ARM_REG_LR, STOP+0x101)
                cpu.reg_write(UC_ARM_REG_R0, FONT)
                cpu.reg_write(UC_ARM_REG_R1, 0)
                cpu.reg_write(UC_ARM_REG_R2, ORIGIN)
                cpu.reg_write(UC_ARM_REG_R3, 0)
                cpu.reg_write(UC_ARM_REG_PC, read(read(FONT+0x45b4)+0x1c))
                return
            else:
                paints.append(struct.unpack('<4I', cpu.mem_read(payload, 16)))
        elif address == STOP+0x100:
            sp = cpu.reg_read(UC_ARM_REG_SP)
            cpu.reg_write(UC_ARM_REG_LR, read(sp+4))
            cpu.reg_write(UC_ARM_REG_SP, sp+8)
        elif address == 0x10781afc:
            matrices.append(struct.unpack('<7i', cpu.mem_read(arg+0x34, 28)))
        elif address == 0x1053d634:
            taps.append(struct.unpack('<hh', cpu.mem_read(arg+0x12, 4)))
        cpu.reg_write(UC_ARM_REG_R0, result)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    # Stub sibling features, the event queue, widget allocation and rasterization.
    for name in [stock_nav, 'og_i_event', 'cloud_i_notify', 'mf_observe_frame',
                 'waveform_observe_frame', 'screenshots_frame',
                 'rotation_enabled', 'z72_inline_call_install', 'z72_photo_af_count',
                 'z72_photo_af_i_prepare', 0x104d756e, 0x104bd99e, 0x10634030,
                 0x10634088, 0x1062e59c, 0x106355a0, 0x1061dd6c, 0x10631500, 0x104a9824,
                 0x105c13cc, 0x105c0a18, 0x105c180e, 0x106355ea, 0x105c111c, 0x10613a3c,
                 0x1060d03e, 0x1052833c, 0x105c07a2, 0x105c0d68, 0x1055257e, 0x1058b30a,
                 0x105c1bda, 0x105218ba, 0x105a95f2, 0x1054ba98, 0x105a8b16, 0x1053d634,
                 0x1060263a, 0x1063c7d4, 0x10781afc, 0x106b5be2, STOP+0x100]:
        address = symbol(name) & ~1
        cpu.hook_add(UC_HOOK_CODE, service, None, address, address)

    write(ROOTS, 0xb1821b1c)
    write(ROOTS+12, MENU)
    write(ROOTS+16, MENU)
    write(MENU, 0x1053cf67)
    assert call('portrait_input_ready') and call('z72_i_menu_prepare')
    call('portrait_input_install')
    call('z72_i_menu_publish')
    root = 0x3100 if movie else 0
    write(MODE, int(movie))
    write(APP, 3, 1)
    write(STATE, root)
    write(STATE+4, 0xb3001000)

    def select_display(finder):
        output = 4 if finder else 1
        write(OUTPUT, output)
        write(0xb181b484, output)
        write(0xb181da91, 2 if finder else 0, 1)
        write(0xb180854c, int(finder), 1)
        # Exercise the stock graphics task's current-slot lookup. The
        # scratch target has the same size but a different buffer.
        w, h = (1280, 960) if finder else (720, 480)
        write(OSD, 0xbd200000)
        write(TARGET+4, REGISTRY)
        for target in (1, 2):
            slot = REGISTRY+24*target
            write(slot, read(OSD) if target == 2 else 0xbe200000)
            write(slot+8, target, 1)
            write(slot+10, w, 2)
            write(slot+12, h, 2)
        write(TARGET, 2, 1)

    def stock_rect(address, finder):
        x, y, right, bottom = struct.unpack('<4h', cpu.mem_read(address, 8))
        return struct.pack('<4I', x, (960 if finder else 480)-bottom, right-x, bottom-y)

    def finder_widgets(direction):
        # A 96x32 icon in the first tile uses top-left image coordinates.
        write(MESSAGE+16, 0x42010019)
        write(MESSAGE+20, IMAGE)
        write(IMAGE, 1)
        write(IMAGE+20, 96 | 32 << 16)
        write(IMAGE+24, 292 | 770 << 16)
        assert call('portrait_draw', MESSAGE)
        icon = images.pop()
        x, y, angle = {LEFT: (238, 252, 270), RIGHT: (1010, 612, 90), INVERTED: (892, 158, 180)}[direction]
        w, h = (96, 32) if direction == INVERTED else (32, 96)
        assert (icon[6], icon[7], icon[16]) == (x | y << 16, (x+w) | (y+h) << 16, angle)

        # Text uses a bottom-left baseline. Supply the firmware's finder
        # title box, and check the font matrix and its restoration.
        write(MESSAGE+12, 0x106b5be3)
        write(MESSAGE+16, 0x42010034)
        write(MESSAGE+20, RECT)
        write(RECT, DESC)
        write(0xb1808c1c, FONT)
        write(FONT+0x45b4, 0x120687d4)
        write(DESC+0x94, FONT)
        write(DESC+0xac, 80 | 40 << 16)
        x, y, right, bottom = struct.unpack('<4H', cpu.mem_read(0x116be374, 8))
        cpu.mem_write(DESC+0x5e, struct.pack('<4H', x, 960-bottom, right, 960-y))
        matrix = struct.pack('<7i', 65536, 0, 600 << 16, 0, 65536, 220 << 16, 0)
        cpu.mem_write(FONT+0x34, matrix)
        assert call('portrait_draw', MESSAGE)
        expected = {LEFT: (0, 1, 300, -1, 0, 520, 0), RIGHT: (0, -1, 980, 1, 0, 440, 0),
                    INVERTED: (-1, 0, 680, 0, -1, 740, 0)}[direction]
        assert matrices.pop() == tuple(n*65536 for n in expected)
        assert read(FONT+0x45b4) == 0x120687d4 and cpu.mem_read(FONT+0x34, 28) == matrix
        cpu.mem_write(MESSAGE+12, struct.pack('<3I', 0x105a8b17, 0x42010013, RECT))
        if direction != INVERTED:
            cpu.mem_write(RECT, struct.pack('<4I', 522, 20, 478, 40))
            assert call('portrait_draw', MESSAGE)
            assert paints.pop() == ((18, 120, 40, 478) if direction == LEFT else (1222, 362, 40, 478))
            assert clears.pop() == (4 if direction == LEFT else 1210, 120, 66, 720)
        cpu.mem_write(RECT, backdrop)

    select_display(evf)
    route = 2 if evf else 0
    finder_clear = {LANDSCAPE: (280, 6, 720, 484), LEFT: (4, 120, 726, 720),
                    RIGHT: (550, 120, 726, 720), INVERTED: (280, 470, 720, 480)}
    left_grid = (71, 240, 219, 480) if evf else (61, 0, 219, 480)
    right_grid = (990, 240, 219, 480) if evf else (440, 0, 219, 480)
    write(0xb1807f08, 1)  # Select the firmware's byte-valued orientation source.
    sensor = 0xb1cf7a08
    write(sensor, 0, 1)
    cpu.mem_write(MESSAGE, struct.pack('<7I', 0, 0, 0, 0x105a8b17, 0x42010013, RECT, 0))
    backdrop = stock_rect(0x116be3e4 if evf else 0x116be3dc, evf)
    cpu.mem_write(RECT, backdrop)
    assert not call('portrait_draw', MESSAGE)  # Stock 6x2 grid.
    call(read(MENU+12))
    assert frame_callback
    assert call('menu_orientation') == LANDSCAPE

    def turn(orientation):
        nonlocal now
        now += 200
        write(sensor, orientation % 4, 1)
        scene = read(STATE, 2)
        previous = call('menu_orientation')
        count = len(wakes)
        call(frame_callback, 2-route)
        assert len(wakes) == count  # The inactive stream cannot request a rotation.
        call(frame_callback, route)
        call(frame_callback, route)
        assert len(wakes) == count+1 and call('menu_orientation') == previous
        count = len(rebuilds)
        call(0x104e63be)  # GuiMnu dispatch to the active app's update slot.
        assert len(rebuilds) == count+1 and call('menu_orientation') == orientation
        assert rebuilds[-1] == read(STATE, 2) == scene
        assert clears.pop() == (finder_clear[previous] if evf else (0, 0, 720, 480))
        now += 200
        call(frame_callback, route)
        call(0x104e63be)
        assert wakes[-1] == now-200 and len(rebuilds) == count+1

    if movie:
        # A simultaneous frame-size refresh wins this GUI pass. The next
        # frame must still deliver the pending turn without a second refresh.
        write(sensor, LEFT, 1)
        call(frame_callback, route)
        call('z72_movie_i_refresh_root')
        assert wakes == [now, now]
        call(0x104e63be)
        assert rebuilds == [root] and not clears and call('menu_orientation') == LANDSCAPE

    for direction in (LEFT, RIGHT):
        turn(direction)
        assert paints.pop() == (left_grid if direction == LEFT else right_grid)
        if evf:
            finder_widgets(direction)
        # Reflow the twelve native tile frames and tap their centres on LCD.
        write(TOUCH+9, 1, 1)
        for cell in range(12):
            tile = stock_rect((0x116be37c if evf else 0x116be314)+8*cell, evf)
            cpu.mem_write(RECT, tile)
            assert call('portrait_draw', MESSAGE)
            left, bottom, width, height = paints.pop()
            row, col = divmod(cell, 4)
            pad = 4 if cell % 6 == 0 else 3
            span = 113 if cell % 6 in (0, 5) else 114
            u, v = 120*col+pad, 440+73*row+4-cell//6
            if direction == LEFT:
                expected = (left_grid[0]+659-v-66, left_grid[1]+480-u-span)
            else:
                expected = (right_grid[0]+v-440, right_grid[1]+u)
            assert (left, bottom) == expected and (width, height) == (66, span)
            if evf:
                continue
            # The outer frames are one pixel narrower on the outside.
            x = left+(32 if direction == LEFT else 33)
            y = 480-bottom-span+(60-pad) if direction == LEFT else 479-bottom-(60-pad)
            cpu.mem_write(TOUCH+0x12, struct.pack('<hh', round(x*1024/720), round(y*682/480)))
            call(read(0xb181da00), TOUCH)
            tx, ty = taps.pop()
            mapped = (round(tx*720/1024), round(ty*480/682))
            assert mapped == (60+120*(cell % 6), 317+72*(cell // 6)), (direction, cell, mapped)
        cpu.mem_write(RECT, backdrop)
        write(0xb203250c, 12)
        write(0xb1824568, 3)
        call(read(0xb18241e4), 1 if direction == LEFT else 0)
        assert read(0xb2032510) == 4  # Right wraps to the next portrait row.

    turn(INVERTED)
    assert paints.pop() == ((280, 750, 720, 146) if evf else (0, 280, 720, 146))
    if evf:
        finder_widgets(INVERTED)
    turn(LANDSCAPE)
    assert not paints and not clears
    write(APP, 4, 1)
    write(STATE, root | 2, 2)
    turn(LEFT)  # Command dial
    assert paints.pop() == left_grid
    if evf:
        # Let the firmware convert the stock dial strip into EVF coordinates.
        cpu.reg_write(UC_ARM_REG_R1, RECT)
        assert not call(0x105434b0, 0x116cf7b0)
        cpu.mem_write(RECT, stock_rect(RECT, True))
        assert call('portrait_draw', MESSAGE)
        assert paints.pop() == clears.pop() == (290, 120, 236, 720)
    if movie:
        write(STATE, 0x3301, 2)  # Frame size/frame rate
        write(0xb20327b4, 0x3f, 1)
        write(0xb1824270+0x70, 0 if evf else 0xb2bc6e3c)
        write(0xb1824270+0x74, 0xb2bc7454 if evf else 0)
    else:
        write(STATE, 0x1601, 2)  # AF-area mode
    # Rotate a settings tile, then send its centre and all four directions
    # through the installed touch and navigation callbacks.
    cpu.mem_write(RECT, struct.pack('<4I', 400 if evf else 120, 370 if evf else 360, 120, 60))
    turn(RIGHT)
    if evf:
        assert clears.pop() == (290, 120, 236, 720)  # Old dial strip on exit.
    assert paints.pop() == ((850, 240, 60, 120) if evf else (295, 80, 60, 80))
    point = (round(325*1024/720), round(359*682/480))
    cpu.mem_write(TOUCH+0x12, struct.pack('<hh', *point))
    call(read(0xb181da00), TOUCH)
    tx, ty = taps.pop()
    if evf:
        assert (tx, ty) == point
    else:
        assert (round(tx*720/1024), round(ty*480/682)) == (181, 90)
    for key in range(4):
        call(read(0xb18241e4), key)
    assert directions == [2, 3, 1, 0]
    if not movie:
        assert call('z72_photo_i_setting_direction', 0) == 2
    cpu.mem_write(RECT, backdrop)
    write(STATE, root, 2)
    write(sensor, 1, 1)
    count = len(rebuilds)
    for address, value in [(OUTPUT, 1 if evf else 4), (MODE, 2), (0xb181dabc, 1), (0xb1828174, 1),
                           (STATE+0x30, 1), (STATE+4, 0), (sensor, 4), (APP, 0)]:
        old = read(address)
        write(address, value)
        call(frame_callback, route)
        call(read(MENU+0x1c))
        assert len(rebuilds) == count and wakes[-1] != now
        write(address, old)
    for busy, blocked, enabled in [(1, 0, 1), (0, 1, 1), (0, 0, 0)]:
        call(0x104e63be)
        assert len(rebuilds) == count and not clears
    busy, blocked, enabled = 0, 0, 1
    # The user turns back before the GUI receives the notification.
    call(frame_callback, route)
    assert wakes[-1] == now
    write(sensor, RIGHT, 1)
    call(0x104e63be)
    assert len(rebuilds) == count and not clears
    write(sensor, LEFT, 1)
    # A rebuild that only reaches a scratch surface must not change input mapping.
    write(TARGET, 1, 1)
    call(0x104e63be)
    write(TARGET, 2, 1)
    assert len(rebuilds) == count+1 and not clears
    assert call('portrait_draw', MESSAGE) and call('menu_orientation') == RIGHT
    assert paints.pop() == right_grid
    # The eye sensor can change the requested display before the GUI
    # switches. Do not carry a key map over before the new surface paints.
    write(OUTPUT, 1 if evf else 4)
    assert not call('menu_orientation')
    assert not call('portrait_draw', MESSAGE)  # Still on the previous surface.
    call(frame_callback, 2-route)
    call(0x104e63be)
    assert not clears and len(rebuilds) == count+1
    select_display(not evf)
    cpu.mem_write(RECT, stock_rect(0x116be3dc if evf else 0x116be3e4, not evf))
    assert call('portrait_draw', MESSAGE) and call('menu_orientation') == LEFT
    assert paints.pop() == ((61, 0, 219, 480) if evf else (71, 240, 219, 480))
    select_display(evf)
    cpu.mem_write(RECT, backdrop)
    write(sensor, RIGHT, 1)
    assert call('portrait_draw', MESSAGE) and call('menu_orientation') == RIGHT
    assert paints.pop() == right_grid
    turn(LEFT)
    # Switch after staging RIGHT, before the first widget. The new
    # display must use its current sensor reading and keep its own OSD.
    write(sensor, RIGHT, 1)
    switch_during_rebuild = True
    call(0x104e63be)
    switch_during_rebuild = False
    assert not clears and call('menu_orientation') == INVERTED
    assert paints.pop() == ((0, 280, 720, 146) if evf else (280, 750, 720, 146))
    select_display(evf)
    cpu.mem_write(RECT, backdrop)
    # Reopen during an indeterminate reading with portrait live info.
    call('reset_menu_layout')
    call('z72_lcd_publish_orientation', RIGHT)
    write(sensor, 4, 1)
    assert call('portrait_draw', MESSAGE) == int(not evf)
    assert call('menu_orientation') == (LANDSCAPE if evf else RIGHT)
    enabled = 0
    write(sensor, LEFT, 1)
    assert not call('portrait_draw', MESSAGE) and not call('menu_orientation')
    enabled = 1
    if evf:
        write(APP, 0, 1)
        assert not call('portrait_draw', MESSAGE) and not call('menu_orientation')
    if movie:
        assert movie_events == rebuilds

    # Exercise the C 1.70 OK handler, app switch and display-change events.
    # Substitute the camera's widget allocation and first drawing packet.
    children = {10: call(0x105b5650), 1: call(0x1058c544), 14: call(0x106589ec)}
    for app, address in children.items():
        write(ROOTS+4*app, address)
        write(address, 0x1053cf67)
    events, keys, pickers, shortcuts = [], [], [], []
    editor_dirty = False

    def submenu_service(cpu, address, size, _):
        nonlocal editor_dirty
        arg = cpu.reg_read(UC_ARM_REG_R0)
        app = read(APP, 1)
        result = 0
        if address == 0x1060262a:
            write(arg+4, 0)  # Enabled tile
        elif address == 0x10602086:
            result = read(0xb2032c6c, 2)
        elif address == 0x10606f1c:
            pickers.append(arg)
        elif address == 0x105b64c6:
            shortcuts.append(arg)
        elif address == 0x104e61a8:
            write(STATE+4, 0)  # Parent releases its widget pool on close.
        elif address == 0x104e63dc:
            assert arg == 2 and app in children
            events.append(app)
            return  # Run the active app's real event handler.
        elif address == 0x10635d04:
            assert arg == 0xb203237c
            editor_dirty = True
        elif address == 0x104e619a and app == 7:
            pass  # Split-screen zoom
        elif address == 0x106ddf4e and not editor_dirty:
            pass  # The WB editor skips clean widgets in its ordinary update.
        elif address in (0x104e619a, 0x10592886, 0x106ddf4e):
            # WB and device info reopen, Picture Control and the WB editor repaint in place.
            assert app in children
            editor_dirty = False
            cpu.reg_write(UC_ARM_REG_R0, MESSAGE)
            cpu.reg_write(UC_ARM_REG_PC, symbol('portrait_draw'))
            return
        elif address in (0x105b5806, 0x105915ba, 0x10658f74):
            keys.append(arg)
        elif address == 0x106f34bc:
            result = 3  # Selected WB item when the event saves the cursor.
        cpu.reg_write(UC_ARM_REG_R0, result)
        cpu.reg_write(UC_ARM_REG_PC, cpu.reg_read(UC_ARM_REG_LR))

    for name in [0x1060262a, 0x10602086, 0x10613c72, 0x10606f1c, 0x105c1214,
                 0x10636b82, 0x1062e624, 0x105b64c6, 0x10635d04,
                 0x1061e59c, 0x104e61a8, 0x10585992, 0x10635bcc, 0x106b8f8c, 0x104e619a,
                 0x104e63dc, 0x104a96f8, 0x10635c6c, 0x106f34bc, 0x106f03b0,
                 0x105b56a8, 0x105b5d4a, 0x106ddf4e, 0x10592886, 0x1058c6d8, 0x10658b52,
                 0x105b5806, 0x105915ba, 0x10658f74, 'cloud_picture_key']:
        address = symbol(name) & ~1
        cpu.hook_add(UC_HOOK_CODE, submenu_service, None, address, address)

    write(APP, 3, 1)
    write(STATE, root)
    write(0xb20327b4, 2 if movie else 1, 1)
    write(0xb182456c if movie else 0xb1824568, 0)
    write(0xb1823d30, 0x100012)  # WB entered from shooting.
    # Check every assignable choice. Full MENU shortcuts and split-screen
    # zoom leave the i overlay. All other choices use its inline picker.
    separate = {0x13: 10, 0x14: 10, 0x15: 1, 7: 14, 0x4b: 14, 0x4c: 14}
    choices = []
    table, count = (read(0xb1846e20), 28) if movie else (0xb1828d78, 40)
    for i in range(count):
        item = read(table+20*i)
        write(0xb2032c6c, item, 2)
        scene = call(0x106020ec)
        assert scene != 0x51
        if scene in separate:
            choices.append((item, separate[scene]))
            continue
        call(0x105c2192)
        if scene in (0x32, 0x39, 0x3a, 0x47, 0x48, 0x49, 0x4a):
            assert shortcuts.pop() == 0x20008
        elif scene == 0x36:
            assert read(APP, 1) == 7 and not call('menu_app_active')
            write(APP, 3, 1)
        else:
            assert pickers.pop() == scene and read(APP, 1) == 3
    assert len(choices) == (3 if movie else 4)

    tile = struct.pack('<4I', 400 if evf else 120, 370 if evf else 360, 120, 60)
    expected = {LEFT: (370, 600, 60, 120) if evf else (246, 320, 40, 80),
                RIGHT: (850, 240, 60, 120) if evf else (434, 80, 40, 80),
                INVERTED: (760, 530, 120, 60) if evf else (480, 60, 120, 60)}
    def turn_submenu(app, orientation):
        nonlocal now, blocked
        previous = call('menu_orientation')
        clears.clear()
        now += 200
        write(sensor, orientation % 4, 1)
        write(0xb181c52c, 1)
        call(frame_callback, route)
        assert wakes[-1] != now
        write(0xb181c52c, 0)
        call(frame_callback, route)
        assert wakes[-1] == now
        blocked = 1
        call(0x104e63be)
        assert not events and not clears and call('menu_orientation') == previous
        blocked = 0
        call(0x104e63be)
        assert events.pop() == read(APP, 1) == app
        assert call('menu_orientation') == orientation
        footprint = {LEFT: (6, 120, 484, 720), RIGHT: (790, 120, 484, 720),
                     INVERTED: (280, 470, 720, 484), LANDSCAPE: (280, 6, 720, 484)}
        assert clears == [footprint[previous] if evf else (0, 0, 720, 480)], clears
        assert paints == ([] if orientation == LANDSCAPE else [expected[orientation]]), paints
        paints.clear()

    def wb_details():
        # The eye sensor changes the surface while WB is open. Use the
        # native WB title bounds and keep keys stock until the new paint.
        for finder, direction in [(not evf, RIGHT), (evf, LEFT)]:
            write(OUTPUT, 4 if finder else 1)
            call(read(children[10]+0x14), 2)
            assert keys.pop() == 2 and not call('menu_orientation')
            select_display(finder)
            write(sensor, direction, 1)
            cpu.mem_write(RECT, stock_rect(0x118ac090 if finder else 0x118ac088, finder))
            assert call('portrait_draw', MESSAGE) and call('menu_orientation') == direction
            if finder:
                assert paints.pop() == (156 if direction == LEFT else 1084, 210, 40, 540)
            else:
                assert paints.pop() == (104 if direction == LEFT else 590, 60, 26, 360)
        cpu.mem_write(RECT, tile)
        # The three lists save and restore their cursor. The two editor
        # states keep their existing widgets when the display is unchanged.
        write(0xb1823de4, int(evf), 1)
        write(0xb1823df4, 1)
        for page, direction in enumerate((RIGHT, LEFT, RIGHT, LEFT, RIGHT), 1):
            write(0xb1823d18, page, 1)
            turn_submenu(10, direction)
            assert read(0xb1823d18, 1) == page
        write(0xb1823d18, 0, 1)
        write(0xb1823df4, 0)

    for item, app in choices:
        for opening in (LEFT, RIGHT, LANDSCAPE):
            call('reset_menu_layout')
            write(STATE+4, 0xb3001000)
            write(sensor, opening % 4, 1)
            cpu.mem_write(RECT, backdrop)
            call('portrait_draw', MESSAGE)
            paints.clear()
            cpu.mem_write(RECT, tile)
            write(0xb2032c6c, item, 2)
            write(sensor, 4, 1)  # Indeterminate at handoff. Keep the painted grid's layout.
            call(0x105c2192)
            assert read(APP, 1) == app and not read(STATE+4)
            assert call('menu_orientation') == opening
            assert paints == ([] if opening == LANDSCAPE else [expected[opening]]), paints
            paints.clear()
            if app == 10 and opening == LEFT:
                wb_details()
            for orientation in (LEFT, RIGHT, INVERTED, LANDSCAPE):
                if call('menu_orientation') != orientation:
                    turn_submenu(app, orientation)
                for key in range(2, 6):
                    call(read(children[app]+0x14), key)
                assert keys == {LEFT: [4, 5, 3, 2], RIGHT: [5, 4, 2, 3],
                                INVERTED: [3, 2, 5, 4], LANDSCAPE: [2, 3, 4, 5]}[orientation]
                keys.clear()
                if orientation in (LEFT, RIGHT):
                    x, y = (265, 120) if orientation == LEFT else (454, 359)
                    point = (round(x*1024/720), round(y*682/480))
                    cpu.mem_write(TOUCH+0x12, struct.pack('<hh', *point))
                    call(read(0xb181da00), TOUCH)
                    tx, ty = taps.pop()
                    if evf:
                        assert (tx, ty) == point
                    else:
                        assert (round(tx*720/1024), round(ty*480/682)) == (181, 91)
                    if app == 10:
                        cpu.mem_write(RECT, stock_rect(0xb1823cc8 if evf else 0xb1823c68, evf))
                        assert call('portrait_draw', MESSAGE)
                        if evf:
                            assert paints.pop() == (6 if orientation == LEFT else 1234, 210, 40, 540)
                        else:
                            assert paints.pop() == ((10, 15, 27, 360) if orientation == LEFT else (683, 105, 27, 360))
                        cpu.mem_write(RECT, tile)
            if app == 10:
                assert read(0xb1823d24) == 3  # WB cursor saved by the native event.
            write(APP, 3, 1)
            write(STATE+4, 0xb3001000)
            call(read(MENU+12))
            write(APP, app, 1)  # Direct access outside the i menu remains stock.
            write(sensor, LEFT, 1)
            call(0x104e63be)
            assert not events and not call('portrait_draw', MESSAGE)
            write(APP, 3, 1)
    print('PASS', 'EVF' if evf else 'LCD', 'movie' if movie else 'photo',
          'i-menu rotation, input, display guards,', count, 'choices and', len(choices), 'separate screens')


if __name__ == '__main__':
    firmware = extract_master(Path(sys.argv[1]).read_bytes())
    module, info = build_modules.build()
    for movie in (True, False):
        for evf in (True, False):
            replay(firmware, module, info, movie=movie, evf=evf)
