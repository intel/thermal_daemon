"""itmt-pid-<product name>.xml is used instead of itmt-pid.xml.

itmt-pid.xml has Enable 0. The VM's DMI product name gives the product
file name, spaces replaced by "-"; that file has Enable 1 and Kp 60.
thermald is restarted after writing it.

  1. thermald uses the product file: the ITMT PID is on, with Kp 60.
  2. TCPU 65 C: the PID limits PL1.
"""

import os

import gddv
from platforms import ppcc, rapl

PLATFORM = {
    "zones": ["TCPU"],
    "initial_temps": {"TCPU": 45},
    "rapl": rapl(),
    "thermald_args": ["--adaptive"],
    "conf_files": {"itmt-pid.xml": "<ItmtPid><Enable>0</Enable></ItmtPid>"},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Itmt", gddv.IETM, "ITMT", "IETM.D0")],
        "itmt": {"IETM.D0": [(gddv.TCPU, 60, 25000, "MAX")]},
        "idsp": [gddv.ITMT_UUID],
    },
}

PRODUCT_CONFIG = """<?xml version="1.0"?>
<ItmtPid>
	<Enable>1</Enable>
	<Kp>60</Kp>
</ItmtPid>
"""


def product_file():
    with open("/sys/class/dmi/id/product_name") as f:
        name = f.read().strip()
    return "/etc/thermald/itmt-pid-%s.xml" % name.replace(" ", "-")


def run(g):
    g.wait_ready()
    g.check(g.stop_thermald() == 0, "exit status")
    path = product_file()
    with open(path, "w") as f:
        f.write(PRODUCT_CONFIG)
    os.chmod(path, 0o644)
    start = len(g.log())
    g.start_thermald()

    def log():
        return g.log()[start:]
    g.wait_until(lambda: "ZONE DUMP END" in log().split("set_int3400 ITMT target", 1)[-1]
                 and "set_int3400 ITMT target" in log(), 30, "ITMT target set up")
    g.check("ITMT PID: using %s for this product" % path in log(),
            "product file not used: %s" % path)
    g.check("%s: ITMT PID enabled, Kp 60" % path in log(),
            "product file settings not applied")
    g.check("itmt-pid.xml: ITMT PID disabled" not in log(),
            "itmt-pid.xml read although the product file is present")
    g.check("pid valid" in log(), "no PID on the ITMT trip")

    g.set_temp("TCPU", 65)
    g.wait_until(lambda: g.pl1("mmio") < 35, 60,
                 lambda: "TCPU 65 C: PL1 not limited (%.1f W)" % g.pl1("mmio"))
    g.check("Set pid(" in g.log()[start:], "PL1 not set by the PID")
    g.check(g.stop_thermald() == 0, "exit status")
