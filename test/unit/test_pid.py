from pathlib import Path
import subprocess


def test_pid_elapsed_time():
    subprocess.run([Path(__file__).parent / "build" / "pid_clock"], check=True)


def test_pid_zone_reset():
    subprocess.run([Path(__file__).parent / "build" / "pid_device"], check=True)


def test_pid_band_release():
    subprocess.run([Path(__file__).parent / "build" / "pid_device", "band-release"], check=True)


def test_large_pid_delta():
    subprocess.run([Path(__file__).parent / "build" / "pid_device", "large-delta"], check=True)


def test_pid_product_file_name():
    subprocess.run([Path(__file__).parent / "build" / "pid_product"], check=True)


def test_pid_cut_gap():
    subprocess.run([Path(__file__).parent / "build" / "pid_device", "cut-gap"], check=True)
