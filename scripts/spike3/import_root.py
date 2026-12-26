# license:BSD-3-Clause
"""Identify a complete extracted Spike 3 root and optionally link it to a ROM directory."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess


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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--roms', type=Path, help='Create a directory link here. Default is identification only.')
    args = parser.parse_args()
    root = args.root.resolve(strict=True)
    sets = list(identify(root))
    if len(sets) != 1:
        parser.error('Expected exactly one known game executable under games/<title>/game')
    print(sets[0])
    if not args.roms:
        return
    target = args.roms.resolve() / sets[0]
    if target.is_relative_to(root) or os.path.lexists(target):
        parser.error(f'Refusing a recursive link or existing destination: {target}')
    target.parent.mkdir(parents=True, exist_ok=True)
    if os.name == 'nt':
        subprocess.run(['powershell.exe', '-NoProfile', '-NonInteractive', '-Command',
                        '$ErrorActionPreference="Stop"; New-Item -ItemType Junction '
                        '-Path $env:S3_DEST -Target $env:S3_ROOT | Out-Null'],
                       env=dict(os.environ, S3_DEST=str(target), S3_ROOT=str(root)), check=True)
    else:
        target.symlink_to(root, target_is_directory=True)
    if not target.samefile(root):
        parser.error('Could not verify the new link')
    print(target)


if __name__ == '__main__':
    main()
