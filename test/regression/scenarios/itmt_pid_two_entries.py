"""ITMT PID, two entries on one PL1: a hot sensor must get its cut even
while another entry with a lower PL1 floor is active.

PPCC: PL1 10-35 W, load above it. ITMT entries at 60 C (59.5 C as
thermald reads the table): SEN2 -> PL1 down to 25 W, SEN3 -> down to
15 W. SetPointOffset 0 puts the PID set point at the trip, so SEN3 at
its trip asks for no change and PL1 stays at 35 W.

  1. SEN3 at its trip, until its PID has run.
  2. SEN2 75 C: PL1 should be at most 25 W after 30 s. SEN2 alone
     brings it to 25 W in about 12 s.
"""

import gddv
from platforms import ppcc, rapl

CONFIG = """<?xml version="1.0"?>
<ItmtPid>
	<Enable>1</Enable>
	<SetPointOffset>0</SetPointOffset>
</ItmtPid>
"""

PLATFORM = {
    "zones": ["SEN2", "SEN3"],
    "initial_temps": {"SEN2": 45, "SEN3": 45},
    "rapl": rapl(),
    "thermald_args": ["--adaptive"],
    "conf_files": {"itmt-pid.xml": CONFIG},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Itmt", gddv.IETM, "ITMT", "IETM.D0")],
        "itmt": {"IETM.D0": [("\\_SB_.SEN2", 60, 25000, "MAX"),
                             ("\\_SB_.SEN3", 60, 15000, "MAX")]},
        "idsp": [gddv.ITMT_UUID],
    },
}


def run(g):
    g.wait_ready()
    g.wait_until(lambda: g.pl1("mmio") == 35, 30, "initial PL1")
    g.set_temp("SEN3", 59.5)
    g.wait_log("set_pt:59500 temp:59500", 15)
    g.set_temp("SEN2", 75)
    g.hold(lambda: True, 30, "")
    pl1 = g.pl1("mmio")
    g.check(pl1 <= 25.001,
            "SEN2 15 C over its trip for 30 s: PL1 %.3f W, above SEN2's"
            " 25 W floor (SEN2 alone: 25 W)" % pl1)
