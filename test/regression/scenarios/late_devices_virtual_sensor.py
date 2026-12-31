"""late_devices_retry with a PSVT that uses a virtual sensor.

VR1 = SEN3. VR1 is no zone in sysfs, so thermald must wait for SEN3.
"""

import gddv
from platforms import ppcc, rapl

PLATFORM = {
    "zones": ["SEN3"],
    # For thermald's zone for the virtual sensor
    "cdevs": ["intel_powerclamp"],
    "initial_temps": {"SEN3": 35},
    "rapl": rapl(),
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "vsct": {"VR1.D0": [("\\_SB_.SEN3", 1000, 1000)]},
        "vspt": {"VR1.D0": [(0, 1)]},
        "psvt": {"broken": [
            gddv.psv(gddv.TCPU, "\\_SB_.VR1", 50, limit="MIN")]},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Default", gddv.IETM, "PSVT", "broken")],
    },
    "autostart": False,
}


def run(g):
    g.unload_module()
    g.start_thermald()
    g.wait_until(lambda: not g.thermald_running(), 30,
                 "thermald to exit when no zone can be created")

    g.start_thermald()
    g.wait_ready()
    g.hold(g.thermald_running, 3, "thermald exited without new devices")
    g.load_module()
    g.wait_until(lambda: not g.thermald_running(), 10,
                 "thermald to exit when the devices appeared")

    g.start_thermald()
    g.wait_ready()
    g.hold(g.thermald_running, 3, "thermald gave up again")
    g.set_temp("SEN3", 60)
    g.wait_until(lambda: g.pl1("mmio") <= 15, 60,
                 lambda: "VR1 hot: throttled (PL1 %.1f W)" % g.pl1("mmio"))
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s after SIGTERM" % status)
