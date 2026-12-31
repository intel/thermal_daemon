"""A device appears after adaptive mode installed a part of its table.

SEN2 and RAPL are there from the start, SEN3 appears later. thermald must
start again and throttle for SEN3 too. SENX never appears and must not
matter.
"""

import gddv
from platforms import ppcc, rapl

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"IETM.D0": [
            gddv.psv(gddv.TCPU, "\\_SB_." + zone, 50, limit="MIN")
            for zone in ("SEN2", "SEN3", "SENX")]},
    },
}


def run(g):
    g.wait_until(lambda: g.pl1("mmio") == 35, 20,
                 lambda: "PL1 at the PPCC maximum (is %.1f W)" % g.pl1("mmio"))
    g.hold(g.thermald_running, 4, "thermald exited without new devices")

    g.add_zone("SEN3", 35)
    g.wait_until(lambda: not g.thermald_running(), 10,
                 "thermald to exit when SEN3 appeared")
    g.check(g.proc.returncode == 1, "exit status %s, expected 1"
            % g.proc.returncode)

    g.start_thermald()
    g.wait_until(lambda: g.pl1("mmio") == 35, 20,
                 lambda: "PL1 at the PPCC maximum (is %.1f W)" % g.pl1("mmio"))
    g.set_temp("SEN3", 60)
    g.wait_until(lambda: g.pl1("mmio") <= 15, 60,
                 lambda: "SEN3 hot: throttled (PL1 %.1f W)" % g.pl1("mmio"))
    g.set_temp("SEN3", 35)
    g.hold(g.thermald_running, 4, "thermald restarts without new devices")
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s after SIGTERM" % status)
