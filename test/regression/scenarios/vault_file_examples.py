"""Every example in test/manual/data_vault/examples loads in thermald
from /lib/firmware and selects the target it describes.

For each example: thermald_vault.py install, start thermald, check the
vault came from the file and the expected target (or the default PSVT)
was installed, stop thermald.
"""

import glob
import os
import subprocess

import gddv
from platforms import idle_psvt, pl1max_target, ppcc, rapl

# Example -> log line of the target thermald must select at start
EXPECT = {
    "01_default_psvt": "IETM.D0 found",
    "02_psvt_interpolation": "IETM.D0 found",
    "03_lid_targets": "set_int3400 target open",
    "04_power_source_targets": "set_int3400 target ac",
    "05_power_slider_targets": "set_int3400 target balanced",
    "06_oem_mode_itmt": "set_int3400 ITMT target optimized",
    "07_itmt3": "set_int3400 ITMT target default",
    "08_temperature_timer": "set_int3400 target normal",
    "09_virtual_sensor": "Found virtual sensor [VS1.D0]",
    "10_notify_platform": "NotifyPlatform 2 (target ac)",
}

PLATFORM = {
    "zones": ["SEN1", "SEN2", "SEN3"],
    "initial_temps": {"SEN1": 35, "SEN2": 35, "SEN3": 35},
    "cdevs": ["intel_powerclamp"],      # virtual sensor zones need it
    "rapl": rapl(),
    "switches": ["lid"],
    "upower": {"on_battery": False},
    "power_profile": "balanced",
    "autostart": False,
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": pl1max_target(1, "firmware", 30),
    },
}


def run(g):
    here = os.path.join(g.repo, "test", "manual", "data_vault")
    examples = sorted(glob.glob(os.path.join(here, "examples", "*.json")))
    names = [os.path.basename(e)[:-5] for e in examples]
    g.check(sorted(names) == sorted(EXPECT),
            "examples and EXPECT differ: %s" % sorted(set(names) ^ set(EXPECT)))
    for path, name in zip(examples, names):
        r = subprocess.run([os.path.join(here, "thermald_vault.py"),
                            "install", path], capture_output=True, text=True)
        g.check(r.returncode == 0, "%s: install failed: %s" % (name, r.stderr))
        mark = len(g.log()) if g.proc else 0
        g.start_thermald()
        g.wait_until(lambda: EXPECT[name] in g.log()[mark:], 20,
                     lambda: "%s: log line %r" % (name, EXPECT[name]))
        log = g.log()[mark:]
        g.check("Loading data vault from a file" in log,
                "%s: not loaded from the file" % name)
        g.check(g.stop_thermald() == 0, "%s: exit status" % name)
    subprocess.run([os.path.join(here, "thermald_vault.py"), "uninstall"],
                   capture_output=True)
