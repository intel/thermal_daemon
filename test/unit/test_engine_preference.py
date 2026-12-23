"""The engine thread follows the user preference, through build/engine_preference.

    make -C test/unit && pytest test/unit/test_engine_preference.py
"""

import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, "build", "engine_preference")


def test_enabled_again_after_disable():
    p = subprocess.run([BIN], capture_output=True, timeout=30)
    assert p.returncode == 0, p.stderr.decode(errors="replace")[-3000:]
