"""An itmt-pid-<product name>.xml that can't be parsed turns the ITMT PID
off; itmt-pid.xml, with Enable 1, is not used instead.

  1. thermald warns about the product file, and the ITMT trip has no PID.
  2. TCPU 65 C: the default controller limits PL1.
"""

import os

import gddv
from platforms import ppcc, rapl

PLATFORM = {
    "zones": ["TCPU"],
    "initial_temps": {"TCPU": 45},
    "rapl": rapl(),
    "thermald_args": ["--adaptive"],
    "conf_files": {"itmt-pid.xml": "<ItmtPid><Enable>1</Enable></ItmtPid>"},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Itmt", gddv.IETM, "ITMT", "IETM.D0")],
        "itmt": {"IETM.D0": [(gddv.TCPU, 60, 25000, "MAX")]},
        "idsp": [gddv.ITMT_UUID],
    },
}

def product_file():
    with open("/sys/class/dmi/id/product_name") as f:
        name = f.read().strip()
    return "/etc/thermald/itmt-pid-%s.xml" % name.replace(" ", "-")




def run(g):
    g.wait_ready()
    g.check(g.stop_thermald() == 0, "exit status")
    path = product_file()
    with open(path, "w") as f:
        f.write("<ItmtPid><Enable>1</Enable>")
    os.chmod(path, 0o644)
    start = len(g.log())
    g.start_thermald()

    def log():
        return g.log()[start:]
    g.wait_until(lambda: "set_int3400 ITMT target" in log()
                 and "ZONE DUMP END" in log().split("set_int3400 ITMT target", 1)[-1],
                 30, "ITMT target set up")
    g.check("%s: could not parse, ITMT PID disabled" % path in log(),
            "no warning for the broken product file")
    g.check("itmt-pid.xml: ITMT PID enabled" not in log(),
            "itmt-pid.xml used although the product file is present")
    g.check("pid valid" not in log(), "the ITMT trip has a PID")

    g.set_temp("TCPU", 65)
    g.wait_until(lambda: g.pl1("mmio") < 35, 60,
                 lambda: "TCPU 65 C: PL1 not limited (%.1f W)" % g.pl1("mmio"))
    g.check("Set pid(" not in log(), "PL1 set by a PID")
    g.check(g.stop_thermald() == 0, "exit status")
