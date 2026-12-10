from pathlib import Path
import subprocess

import pytest


BIN = Path(__file__).parent / "build" / "rapl_cdev"


def _make_rapl_dir(
    tmp_path: Path,
    max_power_uw,
    power_limit_uw: str = "4090000000",
    domain_name: str = "package-0",
    enabled: str = "1",
) -> Path:
    rapl = tmp_path / "intel-rapl:0"
    rapl.mkdir()
    (rapl / "name").write_text(f"{domain_name}\n")
    (rapl / "constraint_0_name").write_text("long_term\n")
    (rapl / "constraint_0_power_limit_uw").write_text(f"{power_limit_uw}\n")
    if max_power_uw is not None:
        (rapl / "constraint_0_max_power_uw").write_text(f"{max_power_uw}\n")
    (rapl / "constraint_0_time_window_us").write_text("7995392\n")
    (rapl / "constraint_1_name").write_text("short_term\n")
    (rapl / "constraint_1_power_limit_uw").write_text(f"{power_limit_uw}\n")
    (rapl / "constraint_1_time_window_us").write_text("2440\n")
    (rapl / "enabled").write_text(f"{enabled}\n")
    return rapl


def test_parse_ullong_value_and_sysfs_read(tmp_path):
    p = subprocess.run([BIN, tmp_path, "parse-ullong"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr


@pytest.mark.parametrize("domain_name", ["package-0", "dram"])
def test_high_boot_pl1_preserved_and_restored(tmp_path, domain_name):
    rapl = _make_rapl_dir(
        tmp_path,
        max_power_uw="95000000",
        power_limit_uw="4090000000",
        domain_name=domain_name,
    )
    p = subprocess.run([BIN, rapl, "high-boot-pl1"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    assert (rapl / "constraint_0_power_limit_uw").read_text().strip() == "4090000000"
    assert (rapl / "constraint_1_power_limit_uw").read_text().strip() == "4090000000"


def test_normal_boot_pl1_unchanged(tmp_path):
    rapl = _make_rapl_dir(
        tmp_path,
        max_power_uw="95000000",
        power_limit_uw="150000000",
    )
    p = subprocess.run([BIN, rapl, "normal-boot-pl1"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    assert (rapl / "constraint_0_power_limit_uw").read_text().strip() == "150000000"


@pytest.mark.parametrize(
    "max_power_uw,enabled",
    [
        ("4090000000", "1"),
        ("4090000000", "0"),
        ("0", "1"),
        ("0", "0"),
        (None, "1"),
        ("9223372036854775808", "1"),
    ],
)
def test_high_boot_pl1_dynamic_fallback(tmp_path, max_power_uw, enabled):
    rapl = _make_rapl_dir(
        tmp_path,
        max_power_uw=max_power_uw,
        power_limit_uw="4090000000",
        enabled=enabled,
    )
    p = subprocess.run([BIN, rapl, "dynamic-fallback"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr


@pytest.mark.parametrize("max_power_uw", ["4090000000", "95000000"])
def test_dptf_ppcc_with_high_max_power_uw(tmp_path, max_power_uw):
    rapl = _make_rapl_dir(
        tmp_path,
        max_power_uw=max_power_uw,
        power_limit_uw="4090000000",
    )
    ppcc = rapl / "ppcc"
    ppcc.mkdir()
    (ppcc / "power_limit_0_max_uw").write_text("45000000\n")
    (ppcc / "power_limit_0_min_uw").write_text("15000000\n")
    (ppcc / "power_limit_0_tmin_us").write_text("1000000\n")
    (ppcc / "power_limit_0_tmax_us").write_text("28000000\n")
    (ppcc / "power_limit_0_step_uw").write_text("500000\n")
    p = subprocess.run([BIN, rapl, "dptf-ppcc"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    assert (rapl / "constraint_0_power_limit_uw").read_text().strip() == "4090000000"
