"""Interval checks on a fake monotonic clock, through build/clock_intervals.

    make -C test/unit && pytest test/unit/test_clock_intervals.py
"""

import os
import subprocess

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, "build", "clock_intervals")


@pytest.mark.parametrize("check", ["sampling_period", "condition_time"])
def test_clock_intervals(check):
    p = subprocess.run([BIN, check], capture_output=True, timeout=30)
    assert p.returncode == 0, p.stderr.decode(errors="replace")[-3000:]
