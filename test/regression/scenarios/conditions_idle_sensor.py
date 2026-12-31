"""Sensors that the firmware starts only when their alert temperature
(auxiliary trip 1) is set. On an ASUS ExpertBook B7402FEA SEN1 reads 0 C
until then, so the targets of its performance modes were never used.

odvp0 is the performance mode. Condition sets, first match wins:

    Oem0 == 2 AND SEN1 >= 65 C   -> "Performance"  28 W
    Oem0 == 0 AND SEN1 >= 60 C   -> "Balanced"     20 W
    Oem0 == 1 AND SEN1 >= 50 C   -> "Whisper"      12 W
    default                      -> "Faster"       35 W

SEN1 and SEN3 are idle, SEN2 isn't. thermald must set the alert of SEN1 to
the lowest temperature of its conditions, and leave SEN3, which no
condition uses, alone.
"""

import glob

import gddv
from platforms import idle_psvt, pl1max_target, ppcc, rapl

TARGETS_W = {"Performance": 28, "Balanced": 20, "Whisper": 12, "Faster": 35}
UNSET = -274000


def mode(oem0, celsius):
    return [gddv.cond(gddv.OEM0, gddv.EQUAL, oem0),
            gddv.temp_cond("\\_SB_.PC00.LPCB.EC0_.SEN1",
                           gddv.GREATER_OR_EQUAL, celsius)]


PLATFORM = {
    "zones": ["SEN2"],
    "idle_zones": ["SEN1", "SEN3"],
    "initial_temps": {"SEN1": 40, "SEN2": 35, "SEN3": 35},
    "rapl": rapl(),
    "odvp": [1, 0],
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [
            (1, mode(2, 65)),
            (2, mode(0, 60)),
            (3, mode(1, 50)),
            (4, [gddv.cond(gddv.DEFAULT)]),
        ],
        "apat": (pl1max_target(1, "Performance", TARGETS_W["Performance"])
                 + pl1max_target(2, "Balanced", TARGETS_W["Balanced"])
                 + pl1max_target(3, "Whisper", TARGETS_W["Whisper"])
                 + pl1max_target(4, "Faster", TARGETS_W["Faster"])),
    },
}


def alert(zone):
    for path in glob.glob("/sys/class/thermal/thermal_zone*/type"):
        with open(path) as f:
            if f.read().strip() != zone:
                continue
        with open(path[:-len("type")] + "trip_point_1_temp") as f:
            return int(f.read())
    raise KeyError(zone)


def expect_target(g, name, timeout=20):
    watts = TARGETS_W[name]
    g.wait_until(lambda: g.pl1("mmio") == watts, timeout,
                 lambda: "target %s: MMIO PL1 %d W (is %.1f W)"
                 % (name, watts, g.pl1("mmio")))


def run(g):
    g.wait_ready()
    expect_target(g, "Faster")
    g.check(alert("SEN1") == 50000,
            "SEN1 alert is %d, not 50000" % alert("SEN1"))
    g.check(alert("SEN3") == UNSET, "SEN3 alert was set")

    g.set_temp("SEN1", 55)
    expect_target(g, "Whisper")

    g.set_temp("SEN1", 40)
    expect_target(g, "Faster")
