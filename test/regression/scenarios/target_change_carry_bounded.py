"""A limit carried over a target change is held for at most 60 s, also
while the sensor stays at the trip that limited it.

Condition sets: on battery "Bat", a PSVT target with PL1MAX 15 W: SEN2
at 40 C, a MAX entry (full limit, the PPCC minimum 10 W, at 41 C), step
250 mW, coefficients 10/20 (5 W released per 1 s). On AC "Ac", an ITMT
target with PL1MAX 30 W: SEN2 at 44 C, PL1 down to 15 W. PPCC: PL1
10-35 W.

  1. On battery, SEN2 41 C: PL1 limited to 10 W.
  2. AC: the target changes to Ac. SEN2 stays at 41 C, at the old trip
     but below the new one: PL1 held at 10 W for a while, then released
     to 30 W within the 60 s hold and the release time.
  3. SEN2 46 C: the Ac ITMT trip limits PL1 again.
"""

import gddv
from platforms import ITMT_PID_ON, pl1max_target, ppcc, rapl


def entry(celsius):
    e = gddv.psv(gddv.TCPU, "\\_SB_.SEN2", celsius, limit="MAX", sample_period=10,
                 step_size=250, limit_coeff=10, unlimit_coeff=20)
    e["temperature_dk"] = celsius * 10 + 2732
    return e


PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "upower": {"on_battery": True},
    "thermald_args": ["--adaptive"],
    "conf_files": {"itmt-pid.xml": ITMT_PID_ON},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"bat": [entry(40)]},
        "apct": [(2, [gddv.cond(gddv.POWER_SOURCE, gddv.EQUAL, 1)]),
                 (1, [gddv.cond(gddv.DEFAULT)])],
        "apat": (pl1max_target(2, "Bat", 15, psvt="bat")
                 + [gddv.action(1, "Ac", gddv.IETM, "ITMT", "IETM.D0"),
                    gddv.action(1, "Ac", gddv.TCPU, "PL1MAX", 30000)]),
        "itmt": {"IETM.D0": [("\\_SB_.SEN2", 44, 15000, "MAX")]},
        "idsp": [gddv.ITMT_UUID],
    },
}


def pl1(g):
    return g.pl1("mmio")


def run(g):
    g.wait_ready()
    g.wait_log("Target Name:Bat")
    g.wait_until(lambda: pl1(g) == 15, 30, lambda: "battery: PL1 15 W (is %.1f W)" % pl1(g))
    g.set_temp("SEN2", 41)
    g.wait_until(lambda: pl1(g) == 10, 60,
                 lambda: "battery, SEN2 41 C: PL1 10 W (is %.1f W)" % pl1(g))

    g.set_on_battery(False)
    g.wait_log("Target Name:Ac")
    g.check("target change: keep" in g.log(), "limit not carried over the target change")
    g.hold(lambda: pl1(g) <= 10.01, 20,
           lambda: "AC, SEN2 41 C: PL1 released at once to %.1f W" % pl1(g))
    g.wait_until(lambda: pl1(g) == 30, 70,
                 lambda: "AC, SEN2 41 C, below the 44 C ITMT trip: PL1 still %.1f W, "
                 "not released to 30 W" % pl1(g))
    g.wait_log("carried over the target change released", timeout=10)

    g.set_temp("SEN2", 46)
    g.wait_until(lambda: pl1(g) < 30, 60,
                 lambda: "AC, SEN2 46 C: ITMT trip doesn't limit (PL1 %.1f W)" % pl1(g))
    g.check(g.stop_thermald() == 0, "exit status")
