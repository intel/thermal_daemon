"""Every example in test/manual/data_vault/examples loads in thermald
from /lib/firmware and selects the target it describes.

For each example: thermald_vault.py install, start thermald, check the
vault came from the file and the expected target (or the default PSVT)
was installed, run the example's STEPS, stop thermald. The OEM mode
examples are driven as a user would try them: thermald_vault.py set-oem
and clear-oem (D-Bus SetOemCondition, ClearOemConditions).
"""

import glob
import os
import subprocess

import gddv
from dbus_fuzz_platform import FEATURES_DBUS
from platforms import idle_psvt, pl1max_target, ppcc, rapl

# Example -> log line of the target thermald must select at start
# ("set_int3400 target" names the PSVT, "Target Name:" the target)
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
    "11_oem_variable_modes": "Target Name:default",
}

# Example -> [(thermald_vault.py arguments, or "battery", log line after)]
STEPS = {
    "06_oem_mode_itmt": [
        (["set-oem", "0", "3"], "set_int3400 ITMT target performance"),
        (["clear-oem"], "set_int3400 ITMT target optimized")],
    "11_oem_variable_modes": [
        (["set-oem", "10", "1"], "Target Name:quiet"),
        (["set-oem", "10", "2"], "Target Name:balanced"),
        (["set-oem", "10", "3"], "Target Name:performance"),
        ("battery", "Target Name:performance_battery"),
        (["clear-oem"], "Target Name:default")],
}

PLATFORM = {
    "zones": ["SEN1", "SEN2", "SEN3"],
    "initial_temps": {"SEN1": 35, "SEN2": 35, "SEN3": 35},
    "cdevs": ["intel_powerclamp"],      # virtual sensor zones need it
    "rapl": rapl(),
    "switches": ["lid"],
    "upower": {"on_battery": False},
    "power_profile": "balanced",
    "dbus": True,
    "thermald_args": ["--adaptive", "--dbus-enable"],
    "conf_files": {"thermald-features.xml": FEATURES_DBUS},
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
        for step, expect in STEPS.get(name, []):
            step_mark = len(g.log())
            if step == "battery":
                g.set_on_battery(True)
            else:
                r = subprocess.run(
                    [os.path.join(here, "thermald_vault.py")] + step,
                    capture_output=True, text=True,
                    env=dict(os.environ,
                             DBUS_SYSTEM_BUS_ADDRESS=g.bus_address))
                g.check(r.returncode == 0, "%s: thermald_vault.py %s: %s%s"
                        % (name, " ".join(step), r.stdout, r.stderr))
            g.wait_until(lambda: expect in g.log()[step_mark:], 20,
                         lambda: "%s: after %s, log line %r"
                         % (name, step, expect))
        g.set_on_battery(False)
        g.check(g.stop_thermald() == 0, "%s: exit status" % name)
    subprocess.run([os.path.join(here, "thermald_vault.py"), "uninstall"],
                   capture_output=True)
