"""Thermal devices that appear after thermald started (boot race).

At boot, drivers such as proc_thermal and intel_rapl_msr can probe after
thermald has read the thermal sysfs. The PSVT then gets no zone. Here the
test module (SEN2 and RAPL) is loaded only after adaptive mode gave up:
thermald must write the missing devices to ignore_adaptive and run in
non-adaptive mode, however long the devices take. When they are there and
udev is idle, it must exit, and the restart must run adaptive mode and set
PL1 to the PPCC maximum. An uevent of another device right after the start
must not change that.
"""

import os
import subprocess

import gddv
from platforms import base_vault, pl1max_target, rapl

FLAG = "/var/run/thermald/ignore_adaptive"
UDEV_QUEUE = "/run/udev/queue"
PPCC_MAX_W = 35

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": base_vault(apct=[(1, [gddv.cond(gddv.DEFAULT)])],
                       apat=pl1max_target(1, "Default", PPCC_MAX_W)),
    "autostart": False,
}


def trigger_uevent():
    with open("/sys/class/net/lo/uevent", "w") as f:
        f.write("change")


def wait_exit(g, what):
    g.wait_until(lambda: not g.thermald_running(), 30, what)
    g.check(g.proc.returncode == 1, "exit status %s, expected 1"
            % g.proc.returncode)


def run(g):
    g.unload_module()
    g.start_thermald()
    g.wait_log("thd_engine_thread begin")
    trigger_uevent()
    wait_exit(g, "thermald to exit when no zone can be created")
    with open(FLAG) as f:
        entries = f.read()
    g.check(entries == "rapl zone:SEN2\n", "%s contains %r" % (FLAG, entries))

    # Second start, as systemd would restart it: non-adaptive mode, for
    # many poll intervals
    g.start_thermald()
    g.wait_ready()
    g.hold(g.thermald_running, 8, "thermald exited without new devices")
    g.check("--adaptive option failed" in g.log(),
            "restart didn't fall back to non-adaptive mode")

    # The devices appear while udev is busy: others may follow
    subprocess.run(["udevadm", "control", "--stop-exec-queue"], check=True)
    trigger_uevent()
    g.wait_until(lambda: os.path.exists(UDEV_QUEUE), 10, "a busy udev")
    g.load_module()
    g.hold(g.thermald_running, 4, "thermald didn't wait for udev")
    subprocess.run(["udevadm", "control", "--start-exec-queue"], check=True)
    wait_exit(g, "thermald to exit when the devices appeared")
    g.check(not os.path.exists(FLAG), "%s still exists" % FLAG)

    # Third start: adaptive mode
    g.start_thermald()
    g.wait_until(lambda: g.pl1("mmio") == PPCC_MAX_W, 20,
                 lambda: "MMIO PL1 at the PPCC maximum %d W (is %.1f W)"
                 % (PPCC_MAX_W, g.pl1("mmio")))
    g.check(g.log().count("--adaptive option failed") == 1,
            "thermald fell back to non-adaptive mode again")
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s after SIGTERM" % status)
