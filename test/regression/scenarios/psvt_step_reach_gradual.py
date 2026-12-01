"""PSVT step control: reaching an entry whose limit is below the power
drawn steps PL1 down to it, not to it at once, and a sensor toggling at
the entry in whole degrees doesn't swing PL1 by the whole limit.

PSVT for SEN2: one entry at 50 C, limit 20 W, step 250 mW, coefficients
10/20 (2.5 W cut, 5 W released per 1 s period). PPCC: PL1 10-35 W,
package power 35 W.

  1. SEN2 45 C: PL1 35 W.
  2. SEN2 50 C: PL1 steps down to 20 W, each write at most 2.5 W lower.
  3. SEN2 45 C, then (after PL1 is back at 35 W) 50 C for 2 s and 49 C,
     five times: no write is more than 2.5 W lower than the one before.
"""

import time

import gddv
from platforms import pl1max_target, ppcc, rapl


def entry(celsius):
    e = gddv.psv(gddv.TCPU, "\\_SB_.SEN2", celsius, limit=20000, sample_period=10,
                 step_size=250, limit_coeff=10, unlimit_coeff=20)
    e["temperature_dk"] = celsius * 10 + 2732
    return e


PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 45},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"reach": [entry(50)]},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": pl1max_target(1, "Reach", 35, psvt="reach"),
    },
}


def pl1(g):
    return g.pl1("mmio")


def drops(g, n):
    w = [x["value"] / 1e6 for x in g.rapl_writes("mmio")][n - 1 if n else 0:]
    return [round(a - b, 3) for a, b in zip(w, w[1:]) if a > b]


def run(g):
    g.wait_ready()
    g.wait_until(lambda: pl1(g) == 35, 30, lambda: "SEN2 45 C: PL1 35 W (is %.1f W)" % pl1(g))
    n = len(g.rapl_writes("mmio"))
    g.set_temp("SEN2", 50)
    g.wait_until(lambda: pl1(g) <= 20.01, 30, lambda: "SEN2 50 C: PL1 20 W (is %.1f W)" % pl1(g))
    d = drops(g, n)
    g.check(len(d) >= 5 and max(d) <= 2.55, "SEN2 50 C: not stepped down by 2.5 W: %s" % d)

    g.set_temp("SEN2", 45)
    g.wait_until(lambda: pl1(g) == 35, 60, lambda: "SEN2 45 C: PL1 35 W (is %.1f W)" % pl1(g))
    n = len(g.rapl_writes("mmio"))
    for _ in range(5):
        g.set_temp("SEN2", 50)
        time.sleep(2)
        g.set_temp("SEN2", 49)
        time.sleep(2)
    d = drops(g, n)
    g.check(d and max(d) <= 2.55, "SEN2 toggling at 50 C: cuts larger than 2.5 W: %s" % d)
    g.check(g.stop_thermald() == 0, "exit status")
