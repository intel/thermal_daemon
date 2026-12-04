"""A data vault installed in /lib/firmware/intel/dtt replaces the
firmware's, and removing it brings the firmware's back.

The firmware vault (ACPI GDDV) has one target, "firmware", PL1MAX 30 W.
test/manual/data_vault/thermald_vault.py installs examples/
04_power_source_targets.json, whose target on AC is "ac", PL1MAX 28 W,
under the name thermald computes from DMI.

  1. With the file, thermald loads the vault from it: target "ac",
     PL1 28 W; on battery, target "battery", PL1 15 W.
  2. thermald_vault.py uninstall, restart: target "firmware", PL1 30 W.
"""

import os
import subprocess

import gddv
from platforms import idle_psvt, pl1max_target, ppcc, rapl

PLATFORM = {
    "zones": ["SEN1"],
    "initial_temps": {"SEN1": 35},
    "rapl": rapl(),
    "upower": {"on_battery": False},
    "autostart": False,
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"IETM.D0": idle_psvt("SEN1")},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": pl1max_target(1, "firmware", 30),
    },
}


def tool(g, *args):
    path = os.path.join(g.repo, "test", "manual", "data_vault",
                        "thermald_vault.py")
    r = subprocess.run([path] + list(args), capture_output=True, text=True)
    g.check(r.returncode == 0, "thermald_vault.py %s: %s%s"
            % (" ".join(args), r.stdout, r.stderr))
    return r.stdout


def run(g):
    example = os.path.join(g.repo, "test", "manual", "data_vault",
                           "examples", "04_power_source_targets.json")
    out = tool(g, "install", example)
    path = out.split()[1]
    st = os.stat(path)
    g.check(st.st_uid == 0 and st.st_mode & 0o777 == 0o644,
            "%s: owner %d mode %o" % (path, st.st_uid, st.st_mode & 0o777))

    g.start_thermald()
    g.wait_ready()
    g.wait_log("set_int3400 target ac")
    log = g.log()
    g.check("Look for File name:%s" % path in log,
            "thermald looks for another file name than thermald_vault.py")
    g.check("Loading data vault from a file" in log, "vault file not loaded")
    g.wait_until(lambda: g.pl1("mmio") == 28, 20,
                 lambda: "target ac: PL1 28 W (is %.1f W)" % g.pl1("mmio"))
    g.set_on_battery(True)
    g.wait_until(lambda: g.pl1("mmio") == 15, 20,
                 lambda: "target battery: PL1 15 W (is %.1f W)"
                 % g.pl1("mmio"))
    g.check(g.stop_thermald() == 0, "exit status")

    tool(g, "uninstall")
    g.check(not os.path.exists(path), "%s still there" % path)
    g.set_on_battery(False)
    mark = len(g.log())
    g.start_thermald()
    g.wait_ready()
    g.wait_until(lambda: "set_int3400 target IETM.D0" in g.log()[mark:]
                 or g.pl1("mmio") == 30, 20, "firmware target")
    g.check("Loading data vault from a file" not in g.log()[mark:],
            "vault file still loaded after uninstall")
    g.wait_until(lambda: g.pl1("mmio") == 30, 20,
                 lambda: "target firmware: PL1 30 W (is %.1f W)"
                 % g.pl1("mmio"))
    g.check(g.stop_thermald() == 0, "exit status")
