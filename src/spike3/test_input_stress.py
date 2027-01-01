# license:BSD-3-Clause
"""Host-side input stress test for Spike 3.

Run in a fresh working directory containing roms/<set>.zip (or set SPIKE3_IMAGES),
like test_host.py:

    python src/spike3/test_input_stress.py /path/to/vpmu64.dll acdr_087h

While the game is running it toggles several switches concurrently, including
zero-duration closed->open pulses between I/O ticks, then verifies from the
opt-in SPIKE3_INPUT_TRACE log that:
  - every captured edge is present, in order, for each switch;
  - every edge reached the machine's presented state in order (no drops);
  - every I/O tick's switch-matrix snapshot is internally consistent and the
    tracked switches settle to the expected final state.
"""
import ctypes as c
import os
from pathlib import Path
import sys
import threading
import time


class Config(c.Structure):
    _fields_ = [('format', c.c_int), ('rate', c.c_int), ('path', c.c_char * 512),
                ('hooks', c.c_void_p * 12)]


STRESS_SWITCHES = [7, 8, 9, 10]  # Left/Right Slingshot, Left/Right Flipper Button on AC/DC


def exchange(n):
    flip = [12, 10, 11, 9, 24, 14, 23, 13]
    for k in range(8):
        if n == flip[k]:
            return 88 + k
        if n == 88 + k:
            return flip[k]
    return n


def sw2m(n):
    if 0 <= n <= 104:
        return exchange(n)
    if 1001 <= n <= 1020:
        return n - 896
    if n == 1024:
        return 125
    if n == 105:
        return 126
    return 127


def main(dll, game='acdr_087h', images=None):
    rest_map = {'acdr_087h': [23, 24, 79], 'tfmt_100h': [24], 'fallout_080': [14],
                'pokemon_087h': [71, 72], 'twdr_093h': []}
    if game not in rest_map:
        raise SystemExit(f'unknown set for this stress fixture: {game}')
    rest = rest_map[game] + [15, 16, 17, 18, 19, 20, 11, 12]

    lib = c.CDLL(dll)
    nv = Path('nvram', game + '.nv')
    if nv.exists():
        raise SystemExit('Use a fresh test directory to avoid changing existing saves')
    for folder in ('roms', 'nvram', 'cfg'):
        Path(folder).mkdir(exist_ok=True)
    trace_path = Path('input_trace.txt').resolve()
    if trace_path.exists():
        trace_path.unlink()
    os.environ['SPIKE3_INPUT_TRACE'] = str(trace_path)
    os.environ['SPIKE3_INPUT_TRACE_SWITCHES'] = ','.join(str(s) for s in STRESS_SWITCHES)

    config = Config(0, 44100, os.fsencode(str(Path.cwd()) + os.sep))
    hooks = []
    samples = 0
    ptr = c.c_void_p
    integer = c.c_int

    def hook(slot, result, *args):
        def register(fn):
            hooks.append(c.CFUNCTYPE(result, *args, ptr)(fn))
            config.hooks[slot] = c.cast(hooks[-1], ptr)
        return register

    @hook(2, None, integer, ptr, c.POINTER(integer))
    def display(index, data, layout, user):
        pass

    @hook(3, integer, c.POINTER(integer))
    def audio_info(info, user):
        return info[6]

    @hook(4, integer, ptr, integer)
    def audio(data, count, user):
        nonlocal samples
        samples += count
        return count

    lib.PinmameSetConfig(c.byref(config))
    if images:
        lib.PinmameSetSpike3Images(os.fsencode(images))
    lib.PinmameSetHandleKeyboard(0)
    lib.PinmameSetHandleMechanics(0)
    if not lib.PinmameIsGameRomsetAvailable(game.encode()) or lib.PinmameRun(game.encode()):
        raise SystemExit('Check set ID, build options and extracted image path')

    try:
        start = time.monotonic()
        ready = False
        while time.monotonic() - start < 90:
            time.sleep(.008)
            if not lib.PinmameIsRunning():
                continue
            t = samples / 44100
            if t < 1:
                continue
            for switch in rest:
                lib.PinmameSetSwitch(switch, 1)
            for switch, a, b in [(1011, 19, 19.25), (1009, 20, 20.25), (96, 22, 26),
                                 (93, 28, 28.8)]:
                lib.PinmameSetSwitch(switch, int(a <= t < b and (switch != 96 or t % 1 < .8)))
            if t >= 29.0:
                ready = True
                break
        if not ready:
            raise SystemExit('game did not reach gameplay time')

        initial = {sw: bool(lib.PinmameGetSwitch(sw)) for sw in STRESS_SWITCHES}
        expected = {}
        barrier = threading.Barrier(len(STRESS_SWITCHES))

        def worker(sw, initial_state):
            state = bool(initial_state)
            seq = []
            barrier.wait()
            for i in range(80):
                if i % 4 == 0:
                    # zero-duration pulse: opposite level, then immediately back
                    state = not state
                    lib.PinmameSetSwitch(sw, int(state))
                    seq.append(int(state))
                    state = not state
                    lib.PinmameSetSwitch(sw, int(state))
                    seq.append(int(state))
                else:
                    state = not state
                    lib.PinmameSetSwitch(sw, int(state))
                    seq.append(int(state))
                if i % 8 == 0:
                    time.sleep(.001)
            expected[sw] = seq

        threads = [threading.Thread(target=worker, args=(sw, initial[sw])) for sw in STRESS_SWITCHES]
        stress_start_t = samples / 44100
        for th in threads:
            th.start()
        for th in threads:
            th.join()
        stress_end_t = samples / 44100
        print(f'stress: {sum(len(v) for v in expected.values())} edges over guest '
              f'{stress_start_t:.2f}-{stress_end_t:.2f}s', flush=True)

        # Let the emulation replay every queued edge and settle to the final snapshot.
        settle_until = samples + int(44100 * 1.2)
        deadline = time.monotonic() + 15
        while samples < settle_until and time.monotonic() < deadline:
            time.sleep(.008)
    finally:
        lib.PinmameStop()

    if not trace_path.exists():
        raise SystemExit('input trace was not written')
    lines = trace_path.read_text().splitlines()
    edges, applied, ticks = [], [], []
    for line in lines:
        p = line.split()
        if not p:
            continue
        if p[0] == 'E':
            edges.append((int(p[1]), int(p[2]), int(p[3])))
        elif p[0] == 'A':
            applied.append((int(p[1]), int(p[2]), int(p[3])))
        elif p[0] == 'T':
            ticks.append((int(p[1]), int(p[2]), int(p[3]), p[4],
                          {int(x.split(':')[0]): (int(x.split(':')[1]), int(x.split(':')[2]))
                           for x in p[5:] if x.count(':') == 2}))

    ok = True

    def fail(msg):
        nonlocal ok
        ok = False
        print('FAIL:', msg)

    for sw in STRESS_SWITCHES:
        got_e = [closed for _, s, closed in edges if s == sw]
        got_a = [closed for _, s, closed in applied if s == sw]
        if got_e != expected.get(sw):
            fail(f'switch {sw}: captured edges differ from issued sequence '
                 f'(got {len(got_e)}, want {len(expected.get(sw, []))})')
        if got_a != expected.get(sw):
            fail(f'switch {sw}: applied edges differ from issued sequence '
                 f'(got {len(got_a)}, want {len(expected.get(sw, []))})')

    tracked_edges = [(wall, sw, closed) for wall, sw, closed in edges if sw in STRESS_SWITCHES]
    if not tracked_edges:
        fail('no stress edges in trace')
        first_wall = last_wall = 0
    else:
        first_wall = min(w for w, _, _ in tracked_edges)
        last_wall = max(w for w, _, _ in tracked_edges)

    stress_ticks = [t for t in ticks if first_wall and first_wall <= t[2]]
    if len(stress_ticks) < 5:
        fail(f'too few per-tick snapshots during stress/settle: {len(stress_ticks)}')
    during = [t for t in stress_ticks if t[2] <= last_wall]
    if len(during) < 2:
        fail(f'emulation did not tick while stress toggles were active: {len(during)} ticks')

    # Consistent per-tick snapshot: each tick reads one 16-byte matrix snapshot;
    # every tracked switch's live level must match that snapshot's bit, its
    # presented level must match the applied edge stream, and the final tick
    # must settle to the expected final state.
    if stress_ticks:
        applied_tracked = sorted((w, sw, closed) for w, sw, closed in applied if sw in STRESS_SWITCHES)
        pos = 0
        presented = {sw: int(initial[sw]) for sw in STRESS_SWITCHES}
        for tick, now_ns, wall, snap_hex, fields in stress_ticks:
            try:
                raw = bytes.fromhex(snap_hex)
            except ValueError:
                fail(f'tick {tick}: bad snapshot hex')
                break
            if len(raw) != 16:
                fail(f'tick {tick}: snapshot has {len(raw)} bytes, want 16')
                break
            while pos < len(applied_tracked) and applied_tracked[pos][0] <= wall:
                _, sw, closed = applied_tracked[pos]
                presented[sw] = closed
                pos += 1
            for sw in STRESS_SWITCHES:
                if sw not in fields:
                    fail(f'tick {tick}: missing tracked switch {sw}')
                    break
                live, pres = fields[sw]
                m = sw2m(sw) & 127
                snapshot_bit = (raw[m // 8] >> (m % 8)) & 1
                if live != snapshot_bit:
                    fail(f'tick {tick}: switch {sw} live {live} disagrees with snapshot bit {snapshot_bit}')
                    break
                if pres != presented[sw]:
                    fail(f'tick {tick}: switch {sw} presented {pres} disagrees with applied stream {presented[sw]}')
                    break
            if not ok:
                break
        final = stress_ticks[-1][4]
        for sw in STRESS_SWITCHES:
            want = expected[sw][-1]
            if final.get(sw) != (want, want):
                fail(f'final tick switch {sw}: live/presented {final.get(sw)} != final edge {want}')

    if ok:
        print(f'PASS: {len(tracked_edges)} tracked edges, {len(stress_ticks)} snapshots, '
              f'{len(during)} during stress; ordering, completeness and snapshots verified')
    else:
        raise SystemExit(1)


if __name__ == '__main__':
    main(*sys.argv[1:])
