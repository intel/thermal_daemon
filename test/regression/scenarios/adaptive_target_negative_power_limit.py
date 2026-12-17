"""An adaptive target with a negative power limit (PL1PowerLimit -5000 mW)
is ignored.

Without the check, -5000 * 1000 was written to constraint_0_power_limit_uw
as an unsigned value, about 4290 W.

  1. thermald logs that the value is invalid.
  2. No PL1 write above the PPCC maximum (35 W), PL1 stays at 35 W.
"""

import gddv
from platforms import idle_psvt, ppcc, rapl

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Negative", gddv.IETM, "PSVT", "IETM.D0"),
                 gddv.action(1, "Negative", gddv.TCPU, "PL1PowerLimit",
                             -5000)],
    },
}


def run(g):
    g.wait_ready()
    g.wait_log("Invalid value for target PL1PowerLimit: -5000", 20)
    g.hold(lambda: g.pl1("mmio") == 35, 5,
           lambda: "PL1 left 35 W (%.1f W)" % g.pl1("mmio"))
    high = [w for w in g.rapl_writes() if w["attr"] == "constraint_0_power"
            and w["value"] > 35000000 and w["domain"] == "mmio"]
    g.check(not high, "PL1 written above the PPCC maximum: %s" % high)
