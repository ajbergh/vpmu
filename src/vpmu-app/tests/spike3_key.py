# license:BSD-3-Clause
"""Windows SPIKE 3 key handling test. Run with the path to VPMU.exe."""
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
        # Native extraction no longer reads spike3-tools.txt or invokes Python.
        for data, expected in [(b"", b"No key supplied"), (b"bad!\n", b"two hexadecimal"),
                               (b"ac bd be ca\n", b"cannot open card archive")]:
            run = subprocess.run([executable, "--build", card, "--key-file", "-", "--out", root / "out"],
                                 input=data, capture_output=True, timeout=60,
                                 env=dict(os.environ, LOCALAPPDATA=tmp))
            output = run.stdout + run.stderr
            assert expected in output, output
            assert b"ac bd be ca" not in output
            assert run.returncode == 1
            assert not list((home / "images").glob("*.tmp"))


if __name__ == "__main__":
    test_handoff(sys.argv[1])
