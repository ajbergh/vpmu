# license:BSD-3-Clause
"""Default Spike 3 regression runner.

Runs the thread-context test (spike3_test_threads), the JIT translate-ahead test (spike3_test_jit), the LCD readback test
(spike3_test_lcd), the audio HLE test (spike3_test_audio), the device-output decoder test
(spike3_test_outputs), and then the full
five-set test_host.py suite, each in a fresh temporary working directory:

    python src/spike3/test_suite.py --dll build/installer/plugin/Release/vpmu64.dll \
        --roms D:\\VPinballX-10.9.0\\PinMAME\\roms

The DLL path defaults to the usual Release build output when found, and the test
executables default to spike3_test_threads/spike3_test_jit/spike3_test_lcd/spike3_test_audio/spike3_test_outputs beside it. Set SPIKE3_ROMS to avoid
passing --roms on every run; set SPIKE3_ANGLE/SPIKE3_FFMPEG as for test_host.py.
"""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

GAMES = ['acdr_087h', 'tfmt_100h', 'pokemon_087h', 'twdr_093h', 'fallout_080']
REPO = Path(__file__).resolve().parents[2]
HOST_TEST = Path(__file__).resolve().with_name('test_host.py')


def default_dll():
    names = ['vpmu64.dll', 'libvpmu.so', 'libvpmu.dylib']
    roots = [REPO / 'build' / 'installer' / 'plugin' / 'Release', REPO / 'build' / 'Release']
    for root in roots:
        for name in names:
            candidate = root / name
            if candidate.is_file():
                return candidate
    raise SystemExit('Pass --dll <path to vpmu64.dll/libvpmu.so> (built plugin library not found)')


def default_audio(dll):
    name = 'spike3_test_audio.exe' if os.name == 'nt' else 'spike3_test_audio'
    return dll.parent / name


def default_lcd(dll):
    name = 'spike3_test_lcd.exe' if os.name == 'nt' else 'spike3_test_lcd'
    return dll.parent / name


def default_threads(dll):
    name = 'spike3_test_threads.exe' if os.name == 'nt' else 'spike3_test_threads'
    return dll.parent / name


def default_jit(dll):
    name = 'spike3_test_jit.exe' if os.name == 'nt' else 'spike3_test_jit'
    return dll.parent / name


def default_outputs(dll):
    name = 'spike3_test_outputs.exe' if os.name == 'nt' else 'spike3_test_outputs'
    return dll.parent / name


def link_roms(work, roms):
    target = work / 'roms'
    if os.name == 'nt':
        result = subprocess.run(
            ['cmd', '/c', 'mklink', '/J', str(target), str(roms)],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if result.returncode != 0:
            raise SystemExit(f'Could not link ROM directory {roms} into {work}')
    else:
        os.symlink(roms, target, target_is_directory=True)


def remove_work(work, linked_roms):
    if linked_roms:
        link = work / 'roms'
        try:
            # A directory junction/symlink must be removed without recursing into its target.
            if os.name == 'nt':
                os.rmdir(link)
            else:
                link.unlink()
        except OSError:
            pass
    shutil.rmtree(work, ignore_errors=True)


def main(argv=None):
    parser = argparse.ArgumentParser(description='Run spike3_test_threads, spike3_test_jit, spike3_test_lcd, spike3_test_audio, spike3_test_outputs and the full test_host.py suite')
    parser.add_argument('--dll', default=None, help='path to vpmu64.dll / libvpmu.so')
    parser.add_argument('--threads', default=None, help='path to spike3_test_threads executable')
    parser.add_argument('--jit', default=None, help='path to spike3_test_jit executable')
    parser.add_argument('--lcd', default=None, help='path to spike3_test_lcd executable')
    parser.add_argument('--audio', default=None, help='path to spike3_test_audio executable')
    parser.add_argument('--outputs', default=None, help='path to spike3_test_outputs executable')
    parser.add_argument('--roms', default=os.environ.get('SPIKE3_ROMS'),
                        help='directory holding <set>.zip ROM sets (or set SPIKE3_ROMS)')
    parser.add_argument('--images', default=None,
                        help='optional extracted SPIKE3_IMAGES directory passed to test_host.py')
    parser.add_argument('--keep', action='store_true', help='keep temporary test directories')
    parser.add_argument('games', nargs='*', default=GAMES, help='sets to test (default: all five)')
    args = parser.parse_args(argv)

    dll = (Path(args.dll) if args.dll else default_dll()).resolve()
    if not dll.is_file():
        raise SystemExit(f'Plugin library not found: {dll}')
    threads = Path(args.threads) if args.threads else default_threads(dll)
    if not threads.is_file():
        raise SystemExit(f'Thread test not found: {threads} (build the spike3_test_threads target)')
    jit = Path(args.jit) if args.jit else default_jit(dll)
    if not jit.is_file():
        raise SystemExit(f'JIT test not found: {jit} (build the spike3_test_jit target)')
    lcd = Path(args.lcd) if args.lcd else default_lcd(dll)
    if not lcd.is_file():
        raise SystemExit(f'LCD test not found: {lcd} (build the spike3_test_lcd target)')
    audio = Path(args.audio) if args.audio else default_audio(dll)
    if not audio.is_file():
        raise SystemExit(f'Audio test not found: {audio} (build the spike3_test_audio target)')
    outputs = Path(args.outputs) if args.outputs else default_outputs(dll)
    if not outputs.is_file():
        raise SystemExit(f'Outputs test not found: {outputs} (build the spike3_test_outputs target)')
    roms = Path(args.roms).resolve() if args.roms else None
    if roms and not roms.is_dir():
        raise SystemExit(f'ROM directory not found: {roms}')
    if not roms and not args.images and not os.environ.get('SPIKE3_IMAGES'):
        raise SystemExit('Pass --roms <dir> or set SPIKE3_ROMS/SPIKE3_IMAGES')
    images = Path(args.images).resolve() if args.images else None
    games = args.games or GAMES

    env = os.environ.copy()
    results = []

    print(f'=== spike3_test_threads ===', flush=True)
    threads_result = subprocess.run([str(threads)], env=env)
    results.append(('spike3_test_threads', threads_result.returncode))
    print(f'=== spike3_test_threads rc={threads_result.returncode} ===', flush=True)

    print(f'=== spike3_test_jit ===', flush=True)
    jit_result = subprocess.run([str(jit)], env=env)
    results.append(('spike3_test_jit', jit_result.returncode))
    print(f'=== spike3_test_jit rc={jit_result.returncode} ===', flush=True)

    print(f'=== spike3_test_lcd ===', flush=True)
    lcd_result = subprocess.run([str(lcd)], env=env)
    results.append(('spike3_test_lcd', lcd_result.returncode))
    print(f'=== spike3_test_lcd rc={lcd_result.returncode} ===', flush=True)

    print(f'=== spike3_test_audio ===', flush=True)
    audio_result = subprocess.run([str(audio)], env=env)
    results.append(('spike3_test_audio', audio_result.returncode))
    print(f'=== spike3_test_audio rc={audio_result.returncode} ===', flush=True)

    print(f'=== spike3_test_outputs ===', flush=True)
    outputs_result = subprocess.run([str(outputs)], env=env)
    results.append(('spike3_test_outputs', outputs_result.returncode))
    print(f'=== spike3_test_outputs rc={outputs_result.returncode} ===', flush=True)

    for game in games:
        work = Path(tempfile.mkdtemp(prefix=f'vpmu-spike3-{game}-'))
        linked = False
        try:
            if roms:
                link_roms(work, roms)
                linked = True
            cmd = [sys.executable, str(HOST_TEST), str(dll), game]
            if images:
                cmd.append(str(images))
            print(f'=== {game} ===', flush=True)
            start = time.monotonic()
            result = subprocess.run(cmd, cwd=work, env=env)
            elapsed = time.monotonic() - start
            results.append((game, result.returncode))
            print(f'=== {game} rc={result.returncode} wall={elapsed:.0f}s ===', flush=True)
        finally:
            if not args.keep:
                remove_work(work, linked)
            else:
                print(f'kept test directory: {work}', flush=True)

    failed = [name for name, rc in results if rc != 0]
    print('=== summary ===', flush=True)
    for name, rc in results:
        print(f'{name}: {"PASS" if rc == 0 else "FAIL"} (rc={rc})', flush=True)
    if failed:
        print(f'FAILED: {", ".join(failed)}', flush=True)
        return 1
    print(f'PASS: {len(results)} test groups', flush=True)
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
