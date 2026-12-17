"""PSVT step control, two sensors limiting the same PL1: a sensor reaching
its entry while the other one holds PL1 doesn't cut PL1 below that limit
because the power drawn reads a little below it.

PPCC: PL1 10-35 W. PSVT entries, step 500 mW, coefficients 10/10:
SEN2 50 C -> 20 W, SEN3 50 C -> 15 W.

  1. SEN3 55 C: PL1 15 W.
  2. Demand 14.8 W: the package power reads 0.2 W below PL1, as a load
     held at PL1 does.
  3. SEN2 55 C: its request starts from the 15 W in force, not from the
     14.8 W measured, so PL1 stays at 15 W.
"""

import gddv
from platforms import ppcc, rapl


def entry(sensor, limit):
    e = gddv.psv(gddv.TCPU, "\\_SB_." + sensor, 50, limit=limit, sample_period=10,
                 step_size=500, limit_coeff=10, unlimit_coeff=10)
    e["temperature_dk"] = 50 * 10 + 2732
    return e


PLATFORM = {
    "zones": ["SEN2", "SEN3"],
    "initial_temps": {"SEN2": 40, "SEN3": 40},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"IETM.D0": [entry("SEN2", 20000), entry("SEN3", 15000)]},
    },
}


def pl1(g):
    return g.pl1("mmio")


def run(g):
    g.wait_ready()
    g.wait_until(lambda: abs(pl1(g) - 35) < 0.01, 30,
                 lambda: "both cool: PL1 35 W (is %.2f W)" % pl1(g))
    g.set_temp("SEN3", 55)
    g.wait_until(lambda: abs(pl1(g) - 15) < 0.01, 30,
                 lambda: "SEN3 hot: PL1 15 W (is %.2f W)" % pl1(g))
    g.set_demand(14.8)
    g.hold(lambda: True, 4, "")     # package power settles at 14.8 W
    n = len(g.rapl_writes("mmio"))
    g.set_temp("SEN2", 55)
    g.hold(lambda: abs(pl1(g) - 15) < 0.01, 10,
           lambda: "SEN2 hot after SEN3: PL1 left 15 W (%.2f W)" % pl1(g))
    w = [x["value"] / 1e6 for x in g.rapl_writes("mmio")][n:]
    g.check(all(v >= 15 - 0.01 for v in w),
            "PL1 written below SEN3's 15 W: %s" % w)
    g.check(g.stop_thermald() == 0, "exit status")
