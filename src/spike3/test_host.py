# license:BSD-3-Clause
"""Windows x64 library smoke test. Use an empty working directory with roms/<set>.zip (or roms/<set>) or SPIKE3_IMAGES."""
import ctypes as c
import os
from pathlib import Path
import sys
import time


class Config(c.Structure):
    # PinmameConfig in libpinmame.h
    _fields_ = [('format', c.c_int), ('rate', c.c_int), ('path', c.c_char * 512),
                ('hooks', c.c_void_p * 12)]


def main(dll, game, images=None):
    rest = {'acdr_087h': [23, 24, 79], 'tfmt_100h': [24], 'fallout_080': [14],
            'pokemon_087h': [71, 72], 'twdr_093h': []}[game]
    rest += [15, 16, 17, 18, 19, 20, 11, 12]
    lib = c.CDLL(dll)
    nv = Path('nvram', game + '.nv')
    if nv.exists():
        raise SystemExit('Use a fresh test directory to avoid changing existing saves')
    for folder in ('roms', 'nvram', 'cfg'):
        Path(folder).mkdir(exist_ok=True)
    config = Config(0, 44100, os.fsencode(str(Path.cwd()) + os.sep))
    hooks = []
    frames = pictures = second_frames = second_pictures = 0
    samples = audible = 0
    ptr = c.c_void_p
    integer = c.c_int

    def hook(slot, result, *args):
        def register(fn):
            hooks.append(c.CFUNCTYPE(result, *args, ptr)(fn))
            config.hooks[slot] = c.cast(hooks[-1], ptr)
        return register

    @hook(2, None, integer, ptr, c.POINTER(integer))
    def display(index, data, layout, user):
        nonlocal frames, pictures, second_frames, second_pictures
        frames += 1
        if index == 0 and data and layout[4:6] == [1280, 720]:
            size = layout[4] * layout[5] * (layout[6] // 8)
            if any(c.cast(data, c.POINTER(c.c_ubyte))[0:size:8191]):
                pictures += 1
        if index == 1:
            second_frames += 1
            if data and layout[4:6] == [800, 480]:
                size = layout[4] * layout[5] * (layout[6] // 8)
                if any(c.cast(data, c.POINTER(c.c_ubyte))[0:size:8191]):
                    second_pictures += 1

    @hook(3, integer, c.POINTER(integer))
    def audio_info(info, user):
        return info[6]

    @hook(4, integer, ptr, integer)
    def audio(data, count, user):
        nonlocal samples, audible
        samples += count
        if data and any(abs(x) > 50 for x in c.cast(data, c.POINTER(c.c_short))[0:count:7]):
            audible += 1
        return count

    lib.PinmameSetConfig(c.byref(config))
    if images:
        lib.PinmameSetSpike3Images(os.fsencode(images))
    lib.PinmameSetHandleKeyboard(0)
    lib.PinmameSetHandleMechanics(0)
    if not lib.PinmameIsGameRomsetAvailable(game.encode()) or lib.PinmameRun(game.encode()):
        raise SystemExit('Check set ID, build options and extracted image path')
    start = time.monotonic()
    served = armed = lamps = cabinet = False
    second = -1
    try:
        while time.monotonic() - start < 100 and samples < 44100 * 48:
            time.sleep(.008)
            if not lib.PinmameIsRunning():
                continue
            t = samples / 44100
            if int(t) != second:
                second = int(t)
                lamps |= any(lib.PinmameGetLamp(i) for i in range(1, 404))
                if game.startswith('acdr_'):
                    cabinet |= any(lib.PinmameGetLamp(i) for i in range(1500, 1932))
                if second % 5 == 0:
                    print(f'{second}s guest, {time.monotonic()-start:.2f}s wall, {pictures} pictures')
            if t >= 15 and not pictures and not audible:
                print("No picture or sound after 15 seconds")
                break
            if t < 1:
                continue
            for switch in rest:
                lib.PinmameSetSwitch(switch, int(not served or switch != 15))
            for switch, a, b in [(1011, 19, 19.25), (1009, 20, 20.25), (96, 22, 26),
                                 (93, 28, 28.8), (9, 31, 31.5)]:
                lib.PinmameSetSwitch(switch, int(a <= t < b and (switch != 96 or t % 1 < .8)))
            served |= t > 28 and bool(lib.PinmameGetSolenoid(1))
            armed |= bool(lib.PinmameGetSolenoid(33))
            if served:
                lib.PinmameSetSwitch(22, 1)
    finally:
        lib.PinmameStop()
    saved = nv.stat().st_size if nv.exists() else 0
    print(f'{frames=} {pictures=} {second_frames=} {second_pictures=} '
          f'{samples=} {audible=} {lamps=} {cabinet=} {served=} {armed=} {saved=}')
    dual = game.startswith('fallout_')
    if not all((samples >= 44100 * 48, pictures, audible, lamps, served, armed, saved,
                not dual or (second_frames and second_pictures),
                not game.startswith('acdr_') or cabinet)):
        raise SystemExit(1)


if __name__ == '__main__':
    main(*sys.argv[1:])
