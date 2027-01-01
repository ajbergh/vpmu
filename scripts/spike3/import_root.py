# license:BSD-3-Clause
"""Identify a complete extracted Spike 3 root and make its self-contained ROM set.

    import_root.py <root> [--roms <roms dir>] [--link]

The ROM set is <set>.zip in the ROM directory, stored (not compressed) and ZIP64 when over 4 GB,
like Spike 2's sets: the extracted filesystem's files under their paths (games/<title>/..., lib/...,
usr/...). Internal links and junctions (lib64 -> lib, games/data -> games/<title>/data) are followed,
so the zip is self-contained; --link keeps the old directory junction instead.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import time
import zipfile


def long_path(path):
    if os.name != 'nt':
        return str(path)
    p = os.path.abspath(str(path))
    if p.startswith('\\\\?\\'):
        return p
    if p.startswith('\\\\'):
        return '\\\\?\\UNC\\' + p[2:]
    return '\\\\?\\' + p


def identify(root):
    catalog = Path(__file__).resolve().parents[2] / 'src/spike3/spike3_sets.inc'
    records = re.findall(r'^S3_SET\((\w+), "[^"]+", "\w+", "(\w+)", "[^"]+", "([a-f0-9]{64})",',
                         catalog.read_text(encoding='utf-8'), re.MULTILINE)
    digests = {}
    for name, folder, expected in records:
        game = root / 'games' / folder / 'game'
        if not game.is_file():
            continue
        if folder not in digests:
            with game.open('rb') as stream:
                digest = hashlib.sha256()
                for block in iter(lambda: stream.read(1024 * 1024), b''):
                    digest.update(block)
                digests[folder] = digest.hexdigest()
        if digests[folder] == expected:
            yield name


def collect(root):
    """Every regular file under root (links and junctions followed), plus empty directories."""
    files, empty_dirs = [], []

    def walk(host, rel, ancestors):
        try:
            with os.scandir(long_path(host)) as it:
                entries = sorted(it, key=lambda e: e.name.lower())
        except OSError:
            return
        any_entry = False
        for entry in entries:
            path = os.path.join(host, entry.name)
            lp = long_path(path)
            try:
                is_dir = os.path.isdir(lp)
                is_file = os.path.isfile(lp)
            except OSError:
                continue
            child = f'{rel}/{entry.name}' if rel else entry.name
            if is_dir:
                real = os.path.realpath(lp).lower()
                if real in ancestors:
                    continue
                walk(path, child, ancestors | {real})
                any_entry = True
            elif is_file:
                try:
                    files.append((child, path, os.path.getsize(lp)))
                except OSError:
                    continue
                any_entry = True
        if not any_entry and rel:
            empty_dirs.append(rel)

    walk(str(root), '', {os.path.realpath(long_path(root)).lower()})
    return files, empty_dirs


def store(zf, name, host):
    info = zipfile.ZipInfo(name, time.localtime(os.path.getmtime(long_path(host)))[:6])
    info.compress_type = zipfile.ZIP_STORED
    info.file_size = os.path.getsize(long_path(host))
    with open(long_path(host), 'rb') as src, zf.open(info, 'w') as dst:
        while True:
            block = src.read(1 << 22)
            if not block:
                break
            dst.write(block)


def build_zip(root, files, empty_dirs, target):
    target.parent.mkdir(parents=True, exist_ok=True)
    partial = target.with_name(target.name + '.partial')
    try:
        with zipfile.ZipFile(long_path(partial), 'w', zipfile.ZIP_STORED, allowZip64=True) as zf:
            for name in sorted(empty_dirs):
                info = zipfile.ZipInfo(name + '/', time.localtime()[:6])
                info.compress_type = zipfile.ZIP_STORED
                info.external_attr = 0o040755 << 16
                zf.writestr(info, b'')
            for name, host, _size in files:
                store(zf, name, host)
        os.replace(partial, target)
    except BaseException:
        try:
            os.remove(partial)
        except OSError:
            pass
        raise
    print(f'{target}: {len(files)} files, {target.stat().st_size / 2**30:.2f} GB')


def link_root(root, target):
    if os.name == 'nt':
        subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command',
                        '$ErrorActionPreference="Stop"; New-Item -ItemType Junction '
                        '-Path $env:S3_DEST -Target $env:S3_ROOT | Out-Null'],
                       env=dict(os.environ, S3_DEST=str(target), S3_ROOT=str(root)), check=True)
    else:
        target.symlink_to(root, target_is_directory=True)


def is_dir_link(path):
    try:
        return path.is_symlink() or (hasattr(path, 'is_junction') and path.is_junction())
    except OSError:
        return False


def unlink_dir_link(path):
    if os.name != 'nt':
        os.unlink(path)
        return
    import ctypes
    if not ctypes.windll.kernel32.RemoveDirectoryW(str(path)):
        raise OSError(ctypes.get_last_error(), f'Cannot remove the link {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--roms', type=Path, help='Create the ROM set here (zip by default)')
    parser.add_argument('--link', action='store_true', help='Create a directory junction/symlink instead of a zip')
    args = parser.parse_args()
    root = args.root.resolve(strict=True)
    sets = list(identify(root))
    if len(sets) != 1:
        parser.error('Expected exactly one known game executable under games/<title>/game')
    print(sets[0])
    if not args.roms:
        return
    roms = args.roms.resolve()
    roms.mkdir(parents=True, exist_ok=True)
    if args.link:
        target = roms / sets[0]
        if target.is_relative_to(root) or os.path.lexists(target):
            parser.error(f'Refusing a recursive link or existing destination: {target}')
        link_root(root, target)
        if not target.samefile(root):
            parser.error('Could not verify the new link')
        print(target)
        return
    target = roms / (sets[0] + '.zip')
    if os.path.lexists(target):
        parser.error(f'Existing destination: {target}')
    old_link = roms / sets[0]
    old_is_link = os.path.lexists(old_link) and is_dir_link(old_link)
    if os.path.lexists(old_link) and not old_is_link:
        parser.error(f'Existing folder {old_link}: remove it first, or use --link to keep a folder set')
    if old_is_link:
        same = os.path.realpath(long_path(old_link)).lower() == os.path.realpath(long_path(root)).lower()
        if not same:
            parser.error(f'Existing link {old_link} points elsewhere; remove it first')
    files, empty_dirs = collect(root)
    if not files:
        parser.error('The extracted root has no files')
    build_zip(root, files, empty_dirs, target)
    if old_is_link:
        unlink_dir_link(old_link)
        print(f'Replaced the link {old_link} with {target}')


if __name__ == '__main__':
    main()
