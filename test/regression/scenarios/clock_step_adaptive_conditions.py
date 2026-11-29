"""Condition tables are still evaluated after the wall clock is set back.

The adaptive engine checks its conditions once per poll interval. That
interval must not count wall clock time: set back an hour, a change of
the power source must still select its target.

    on battery      -> "Battery"    20 W
    default         -> "AC"         30 W

  1. On AC: "AC".
  2. Wall clock set back 3600 s, then on battery: "Battery" within 20 s.
"""

import gddv
from platforms import idle_psvt, pl1max_target, ppcc, rapl

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "upower": {"on_battery": False},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [
            (2, [gddv.cond(gddv.POWER_SOURCE, gddv.EQUAL, 1)]),
            (1, [gddv.cond(gddv.DEFAULT)]),
        ],
        "apat": pl1max_target(1, "AC", 30) + pl1max_target(2, "Battery", 20),
    },
}


def run(g):
    g.wait_ready()
    g.wait_until(lambda: g.pl1("mmio") == 30, 20,
                 lambda: "target AC: MMIO PL1 30 W (is %.1f W)" % g.pl1("mmio"))

    g.step_wall_clock(-3600)
    g.set_on_battery(True)
    g.wait_until(lambda: g.pl1("mmio") == 20, 20,
                 lambda: "target Battery after the clock step: MMIO PL1 20 W "
                 "(is %.1f W)" % g.pl1("mmio"))
