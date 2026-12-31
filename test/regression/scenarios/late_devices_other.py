"""Devices appear after adaptive mode gave up, but not those it needs.

The PSVT needs SENX, which never appears. SEN2 and RAPL do, more than once.
thermald must stay in non-adaptive mode: restarting for each new device
would end in systemd's start limit.

When the user empties ignore_adaptive to disable adaptive mode, thermald
must stay in non-adaptive mode even if SENX then appears.
"""

import os

import gddv
from platforms import ppcc, rapl

FLAG = "/var/run/thermald/ignore_adaptive"

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"broken": [gddv.psv(gddv.TCPU, "\\_SB_.SENX", 50)]},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Broken", gddv.IETM, "PSVT", "broken")],
    },
    "autostart": False,
}


def run(g):
    g.unload_module()
    g.start_thermald()
    g.wait_until(lambda: not g.thermald_running(), 30,
                 "thermald to exit when no zone can be created")

    g.start_thermald()
    g.wait_ready()
    for _ in range(2):
        g.load_module()
        g.hold(g.thermald_running, 4, "thermald exited for another device")
        g.unload_module()
    g.check(os.path.exists(FLAG), "%s was removed" % FLAG)
    g.load_module()

    open(FLAG, "w").close()
    g.add_zone("SENX", 35)
    g.hold(g.thermald_running, 4, "adaptive mode was enabled again")
    g.check(os.path.exists(FLAG), "%s was removed" % FLAG)
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s after SIGTERM" % status)
