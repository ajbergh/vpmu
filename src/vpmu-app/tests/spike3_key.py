# license:BSD-3-Clause
"""Windows SPIKE 3 key handoff test. Run with Python 3.11+, cryptography and the path to VPMU.exe."""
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


if __name__ == "__main__":
    test_handoff(sys.argv[1])
