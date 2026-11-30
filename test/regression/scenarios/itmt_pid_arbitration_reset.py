"""ITMT PID, a target switch while two sensors limit the same PL1: the
reset of the old target's zones must clear both limits, so that the
new target's trip can limit PL1.

Condition sets: power slider "power-saver" (25) selects "ItmB", an ITMT
target on TCPU at 60 C (PL1 down to 20 W); anything else selects
"ItmA", SEN2 -> PL1 down to 25 W and SEN3 -> down to 15 W at 60 C.

  1. balanced, ItmA: SEN2 and SEN3 65 C: 15 W.
  2. power-saver, ItmB, then SEN2 and SEN3 45 C: PL1 back to 35 W.
  3. TCPU 65 C: the ItmB trip limits PL1 to 20 W.
"""

import gddv
from platforms import ITMT_PID_ON, ppcc, rapl

PLATFORM = {
    "zones": ["TCPU", "SEN2", "SEN3"],
    "initial_temps": {"TCPU": 45, "SEN2": 45, "SEN3": 45},
    "rapl": rapl(),
    "power_profile": "balanced",
    "thermald_args": ["--adaptive"],
    "conf_files": {"itmt-pid.xml": ITMT_PID_ON},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "apct": [
            (2, [gddv.cond(gddv.POWER_SLIDER, gddv.EQUAL, 25)]),
            (1, [gddv.cond(gddv.DEFAULT)]),
        ],
        "apat": [gddv.action(1, "ItmA", gddv.IETM, "ITMT", "IETM.D0"),
                 gddv.action(2, "ItmB", gddv.IETM, "ITMT", "IETM.D1")],
        "itmt": {"IETM.D0": [("\\_SB_.SEN2", 60, 25000, "MAX"),
                             ("\\_SB_.SEN3", 60, 15000, "MAX")],
                 "IETM.D1": [(gddv.TCPU, 60, 20000, "MAX")]},
        "idsp": [gddv.ITMT_UUID],
    },
}


def pl1(g):
    return g.pl1("mmio")


def run(g):
    g.wait_ready()
    g.wait_log("Target Name:ItmA")
    g.wait_until(lambda: abs(pl1(g) - 35) < 0.01, 30, "PL1 35 W at start")
    g.set_temp("SEN2", 65)
    g.set_temp("SEN3", 65)
    g.wait_until(lambda: abs(pl1(g) - 15) < 0.01, 90,
                 lambda: "ItmA, SEN2 and SEN3 hot: PL1 15 W (is %.2f W)"
                 % pl1(g))

    g.set_power_profile("power-saver")
    g.wait_log("Target Name:ItmB")
    g.set_temp("SEN2", 45)
    g.set_temp("SEN3", 45)
    g.wait_until(lambda: abs(pl1(g) - 35) < 0.01, 90,
                 lambda: "ItmB, the old sensors cool: PL1 35 W (is %.2f W)"
                 % pl1(g))

    g.set_temp("TCPU", 65)
    g.wait_until(lambda: abs(pl1(g) - 20) < 0.01, 90,
                 lambda: "ItmB, TCPU hot: PL1 20 W (is %.2f W)" % pl1(g))
    g.check(g.stop_thermald() == 0, "exit status")
