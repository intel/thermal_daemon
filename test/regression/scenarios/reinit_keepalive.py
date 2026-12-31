"""D-Bus Reinit: thermald still receives uevents afterwards.

The old engine's uevent socket has to be closed, or the new engine can't
bind its own. Then it notices no keep-alive request of the firmware (see
keepalive_imok), among others.
"""

import time

import gddv
from platforms import idle_psvt, pl1max_target, ppcc, rapl

KALV = "\\_SB.IETM.KALV"
FEATURES = open(__file__.rsplit("/test/", 1)[0]
                + "/data/thermald-features.xml").read()

PLATFORM = {
    "dbus": True,
    "thermald_args": ["--adaptive", "--dbus-enable"],
    # The shipped default has D-Bus control disabled
    "conf_files": {"thermald-features.xml": FEATURES.replace(
        "<DbusControl> 0 </DbusControl>", "<DbusControl> 1 </DbusControl>")},
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": pl1max_target(1, "Default", 30),
    },
}


def run(g):
    g.wait_ready()
    for n in (1, 2, 3):
        g.wait_until(lambda: g.log().count("set_int3400 target") == n, 30,
                     "engine %d to apply its target" % n)
        time.sleep(1)
        g.acpi_eval(KALV)
        g.wait_until(lambda: g.imok_values() == [1] * n, 10,
                     lambda: "IMOK(1) for the keep-alive after %d Reinit, "
                     "got %s" % (n - 1, g.imok_values()))
        if n < 3:
            g.reinit()

    g.check("Invalid kobj_uevent handle" not in g.log(),
            "a new engine has no uevent socket")
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s" % status)
