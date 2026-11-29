"""A condition that must hold for a time counts boot time, not wall clock time.

The "Battery" set matches once thermald has been on battery for 10 s
(APCT FOR, >= 10 s). Setting the wall clock must neither stretch nor cut
those 10 s.

    on battery for >= 10 s  -> "Battery"    20 W
    default                 -> "AC"         30 W

  1. On AC: "AC".
  2. On battery; once thermald started counting, wall clock set back
     3600 s: "Battery" within 30 s.
  3. On AC: "AC". On battery; once thermald started counting, wall
     clock set forward 3600 s: still "AC" for 5 s, then "Battery".
"""

import re

import gddv
from platforms import idle_psvt, pl1max_target, ppcc, rapl

ON_BATTERY = gddv.cond(gddv.POWER_SOURCE, gddv.EQUAL, 1)

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "upower": {"on_battery": False},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [
            (2, [gddv.for_time(ON_BATTERY, 10), gddv.cond(gddv.DEFAULT)]),
            (1, [gddv.cond(gddv.DEFAULT)]),
        ],
        "apat": pl1max_target(1, "AC", 30) + pl1max_target(2, "Battery", 20),
    },
}


def pl1_is(g, watts, what, timeout):
    g.wait_until(lambda: g.pl1("mmio") == watts, timeout,
                 lambda: "%s: MMIO PL1 %d W (is %.1f W)"
                 % (what, watts, g.pl1("mmio")))


def on_battery_counting(g):
    """Go on battery and wait until thermald counts the time on it."""
    started = len(re.findall(r"time condition matched [1-9]", g.log()))
    g.set_on_battery(True)
    g.wait_until(lambda: len(re.findall(r"time condition matched [1-9]",
                                        g.log())) > started, 10,
                 "thermald counting the time on battery")


def run(g):
    g.wait_ready()
    pl1_is(g, 30, "target AC", 20)

    on_battery_counting(g)
    g.step_wall_clock(-3600)
    pl1_is(g, 20, "target Battery after the clock was set back", 30)

    g.set_on_battery(False)
    pl1_is(g, 30, "target AC", 20)
    on_battery_counting(g)
    g.step_wall_clock(3600)
    g.hold(lambda: g.pl1("mmio") == 30, 5,
           lambda: "target AC within 10 s on battery, after the clock was "
           "set forward: MMIO PL1 %.1f W" % g.pl1("mmio"))
    pl1_is(g, 20, "target Battery", 30)
