# license:BSD-3-Clause
"""Windows SPIKE 3 key handoff test. Run with Python 3.11+, cryptography and the path to VPMU.exe."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def test_handoff(executable):
    with tempfile.TemporaryDirectory(prefix="VPMU test ") as tmp:
        root = Path(tmp)
        home = root / "VPMU"
        home.mkdir()
        card = root / "synthetic.sdcard-secure.raw.zip"
        card.touch()
        (home / "spike3-tools.txt").write_text(f"{sys.executable}\n{root}\n", encoding="utf-8")
        (root / "spike_extract_win.py").write_text(
            "pending = []\nstub_symlink = None\ndef guard_materialize_state(se): pass\n")
        (root / "spike_extract.py").write_text("""
from contextlib import nullcontext
from pathlib import Path
import sys

def raw_image_path(path, raw_cache):
    cache = Path(raw_cache)
    cache.write_bytes(cache.read_bytes() + b'x' if cache.exists() else b'x')
    return nullcontext(cache)

def extract_kiki_spike3(raw, dest, key):
    assert 'ac bd be ca' not in ' '.join(sys.argv)
    if key != bytes.fromhex('acbdbeca'):
        raise SystemExit('wrong key')
    assert raw.read_bytes() == b'xx'
    Path(dest).mkdir()
""")
        for data, expected in [(b"", b"No key supplied"), (b"bad!\n", b"two hexadecimal"),
                               (b"1122\nac bd be ca\n", b"Extracted SPIKE 3")]:
            run = subprocess.run([executable, "--build", card, "--key-file", "-", "--out", root / "out"],
                                 input=data, capture_output=True, timeout=30,
                                 env=dict(os.environ, LOCALAPPDATA=tmp))
            output = run.stdout + run.stderr
            assert expected in output, output
            assert b"ac bd be ca" not in output
            assert run.returncode == 1  # Empty extractor output must fail filesystem validation.
            assert not list((home / "images").glob("*.tmp"))


def test_card_release(executable):
    with tempfile.TemporaryDirectory(prefix="VPMU card test ") as tmp:
        root = Path(tmp)
        home = root / "VPMU"
        home.mkdir()
        (home / "spike3-tools.txt").write_text(f"{sys.executable}\n{root}\n", encoding="utf-8")
        (root / "spike_extract_win.py").write_text(
            "pending = []\nstub_symlink = None\n"
            "def guard_materialize_state(se): pass\n"
            "def extended_path(path): return path\n")
        game = b"a made-up Star Wars 0.98.0 game"
        (root / "spike_extract.py").write_text(
            "from contextlib import nullcontext\n"
            "from pathlib import Path\n"
            "def raw_image_path(path, raw_cache):\n"
            "    return nullcontext(Path(path))\n"
            "def extract_kiki_spike3(raw, dest, key):\n"
            "    if key != bytes.fromhex('acbdbeca'):\n"
            "        raise SystemExit('wrong key')\n"
            "    print('extractor: rootfs and games written')\n"
            "    d = Path(dest)\n"
            "    (d / 'lib').mkdir(parents=True)\n"
            "    (d / 'lib' / 'ld-linux-aarch64.so.1').write_bytes(b'loader')\n"
            "    (d / 'games' / 'star_wars_2025_le').mkdir(parents=True)\n"
            f"    (d / 'games' / 'star_wars_2025_le' / 'game').write_bytes({game!r})\n",
            encoding="utf-8")
        card = root / "star_wars_2025_le-0_98_0_spike3.Release.64G.sdcard-secure.raw.zip"
        card.touch()
        out = root / "out"
        run = subprocess.run([executable, "--build", card, "--key-file", "-", "--out", out],
                             input=b"acbdbeca\n", capture_output=True, timeout=60,
                             env=dict(os.environ, LOCALAPPDATA=tmp))
        output = run.stdout + run.stderr
        assert run.returncode == 0, output
        assert b"extractor: rootfs and games written" in output, output
        assert hashlib.sha256(game).hexdigest().encode() in output, output
        assert b"Built SPIKE 3 swars_098h ROM set" in output, output
        assert (out / "swars_098h.zip").exists()
        assert not list((home / "images").glob("*.tmp"))
        unknown = root / "star_wars_2025_le-0_99_0_spike3.Release.64G.sdcard-secure.raw.zip"
        unknown.touch()
        run = subprocess.run([executable, "--build", unknown, "--key-file", "-", "--out", root / "out2"],
                             input=b"acbdbeca\n", capture_output=True, timeout=60,
                             env=dict(os.environ, LOCALAPPDATA=tmp))
        output = run.stdout + run.stderr
        assert run.returncode == 1, output
        assert b"Unknown SPIKE 3 game or unverified executable version" in output, output
        assert hashlib.sha256(game).hexdigest().encode() in output, output


if __name__ == "__main__":
    test_handoff(sys.argv[1])
    test_card_release(sys.argv[1])
