"""ITMT PID, two sensors limiting the same PL1: the sensor whose entry
owns the limit must not release PL1 while the other sensor is still
above its own trip.

PPCC: PL1 10-35 W. ITMT entries at 60 C (set point 59.5 C, off below
58 C): SEN3 -> PL1 down to 15 W, SEN2 -> down to 25 W. Kp is high so
that a release in the hysteresis band is fast.

  1. SEN3 65 C: 15 W. SEN2 65 C as well: 15 W stays.
  2. SEN3 58.5 C: below its set point but still on, so SEN3 releases
     PL1. SEN2 is still 5 C over its trip, so PL1 must not go above
     25 W.
  3. SEN2 45 C: SEN3 releases PL1 to 35 W.
"""

import gddv
from platforms import ppcc, rapl

ITMT_PID_FAST = """<?xml version="1.0"?>
<ItmtPid>
	<Enable>1</Enable>
	<Kp>1000</Kp>
	<ScaleWithRange>0</ScaleWithRange>
</ItmtPid>
"""

PLATFORM = {
    "zones": ["SEN2", "SEN3"],
    "initial_temps": {"SEN2": 45, "SEN3": 45},
    "rapl": rapl(),
    "thermald_args": ["--adaptive"],
    "conf_files": {"itmt-pid.xml": ITMT_PID_FAST},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Itmt", gddv.IETM, "ITMT", "IETM.D0")],
        "itmt": {"IETM.D0": [("\\_SB_.SEN2", 60, 25000, "MAX"),
                             ("\\_SB_.SEN3", 60, 15000, "MAX")]},
        "idsp": [gddv.ITMT_UUID],
    },
}


def pl1(g):
    return g.pl1("mmio")


def run(g):
    g.wait_ready()
    g.wait_log("set_int3400 ITMT target IETM.D0")
    g.wait_until(lambda: abs(pl1(g) - 35) < 0.01, 30, "PL1 35 W at start")
    g.set_temp("SEN3", 65)
    g.wait_until(lambda: abs(pl1(g) - 15) < 0.01, 90,
                 lambda: "SEN3 hot: PL1 15 W (is %.2f W)" % pl1(g))
    g.set_temp("SEN2", 65)
    g.hold(lambda: abs(pl1(g) - 15) < 0.01, 10,
           lambda: "SEN2 hot as well: PL1 left 15 W (%.2f W)" % pl1(g))

    g.set_temp("SEN3", 58.5)
    g.hold(lambda: pl1(g) <= 25.01, 40,
           lambda: "SEN3 releasing, SEN2 5 C over its trip: PL1 %.2f W, "
           "above SEN2's 25 W" % pl1(g))

    g.set_temp("SEN2", 45)
    g.wait_until(lambda: abs(pl1(g) - 35) < 0.01, 90,
                 lambda: "SEN2 cool: SEN3 releases PL1 to 35 W (is %.2f W)"
                 % pl1(g))
    g.check(g.stop_thermald() == 0, "exit status")
