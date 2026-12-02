"""itmt-pid-<product name>-<sku>.xml is used before
itmt-pid-<product name>.xml and itmt-pid.xml.

The VM's DMI SKU is set to 0E1C. itmt-pid.xml has Enable 0, the product
file Enable 1 and Kp 60, the product and SKU file Enable 1 and Kp 90.
thermald is restarted after writing them.

  1. thermald uses the product and SKU file: the ITMT PID is on, with
     Kp 90.
  2. Without the SKU file, after a restart: the product file, Kp 60.
"""

import os

import gddv
from platforms import ppcc, rapl

PLATFORM = {
    "zones": ["TCPU"],
    "initial_temps": {"TCPU": 45},
    "rapl": rapl(),
    "smbios": "type=1,sku=0E1C",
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


def config(kp):
    return "<ItmtPid><Enable>1</Enable><Kp>%d</Kp></ItmtPid>\n" % kp


def dmi(name):
    with open("/sys/class/dmi/id/" + name) as f:
        return f.read().strip().replace(" ", "-")


def install(path, text):
    with open(path, "w") as f:
        f.write(text)
    os.chmod(path, 0o644)


def restart(g):
    g.check(g.stop_thermald() == 0, "exit status")
    start = len(g.log())
    g.start_thermald()
    g.wait_until(lambda: "set_int3400 ITMT target" in g.log()[start:]
                 and "ZONE DUMP END" in
                 g.log()[start:].split("set_int3400 ITMT target", 1)[-1],
                 30, "ITMT target set up")
    return g.log()[start:]


def run(g):
    g.wait_ready()
    g.check(dmi("product_sku") == "0E1C", "VM SKU is %r, not 0E1C" % dmi("product_sku"))
    product = "/etc/thermald/itmt-pid-%s.xml" % dmi("product_name")
    sku = "/etc/thermald/itmt-pid-%s-0E1C.xml" % dmi("product_name")
    install(product, config(60))
    install(sku, config(90))

    log = restart(g)
    g.check("ITMT PID: using %s for this product" % sku in log,
            "product and SKU file not used: %s" % sku)
    g.check("%s: ITMT PID enabled, Kp 90" % sku in log, "SKU file settings not applied")
    g.check("pid valid" in log, "no PID on the ITMT trip")

    os.unlink(sku)
    log = restart(g)
    g.check("ITMT PID: using %s for this product" % product in log,
            "without the SKU file, product file not used: %s" % product)
    g.check("%s: ITMT PID enabled, Kp 60" % product in log, "product file settings not applied")
    g.check(g.stop_thermald() == 0, "exit status")
