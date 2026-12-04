"""OEM conditions can be simulated through D-Bus (SetOemCondition,
ClearOemConditions), e.g. to try a vault's OEM thermal mode targets.

The firmware gives odvp0 = 0 and odvp6 = 0. Condition sets, first match
wins:
    Oem0 == 3                -> target 2 "performance", PL1MAX 25 W
    OEM condition 0x1000 (odvp6) == 1 -> target 3 "quiet", PL1MAX 15 W
    Default                  -> target 1 "normal", PL1MAX 30 W

  1. At start: "normal", 30 W.
  2. SetOemCondition(0, 3): "performance", 25 W.
  3. SetOemCondition(0, 0), then thermald_vault.py set-oem 6 1 (the
     manual tool, through gdbus): "quiet", 15 W.
  4. ClearOemConditions(): the firmware's values again, "normal", 30 W.
  5. An index above the OEM range is rejected.
"""

import os
import subprocess

import dbus

import gddv
from dbus_fuzz_platform import FEATURES_DBUS
from platforms import idle_psvt, pl1max_target, ppcc, rapl

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "dbus": True,
    "odvp": [0, 0, 0, 0, 0, 0, 0],
    "thermald_args": ["--adaptive", "--dbus-enable"],
    "conf_files": {"thermald-features.xml": FEATURES_DBUS},
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"IETM.D0": idle_psvt()},
        "apct": [
            (2, [gddv.cond(gddv.OEM0, gddv.EQUAL, 3)]),
            (3, [gddv.cond(0x1000, gddv.EQUAL, 1)]),
            (1, [gddv.cond(gddv.DEFAULT)]),
        ],
        "apat": (pl1max_target(1, "normal", 30)
                 + pl1max_target(2, "performance", 25)
                 + pl1max_target(3, "quiet", 15)),
    },
}


def pl1_is(g, watts, what):
    g.wait_until(lambda: g.pl1("mmio") == watts, 20,
                 lambda: "%s: PL1 %d W (is %.1f W)"
                 % (what, watts, g.pl1("mmio")))


def run(g):
    g.wait_ready()
    pl1_is(g, 30, "normal at start")

    g.thermald_call("SetOemCondition", dbus.UInt32(0), dbus.Int32(3))
    pl1_is(g, 25, "performance with Oem0 simulated as 3")
    g.check("OEM condition odvp0 simulated as 3" in g.log(),
            "simulation not logged")

    g.thermald_call("SetOemCondition", dbus.UInt32(0), dbus.Int32(0))
    tool = os.path.join(g.repo, "test", "manual", "data_vault",
                        "thermald_vault.py")
    r = subprocess.run([tool, "set-oem", "6", "1"], capture_output=True,
                       text=True, env=dict(os.environ,
                                           DBUS_SYSTEM_BUS_ADDRESS=g.bus_address))
    g.check(r.returncode == 0, "thermald_vault.py set-oem: %s%s"
            % (r.stdout, r.stderr))
    pl1_is(g, 15, "quiet with odvp6 simulated as 1")

    g.thermald_call("ClearOemConditions")
    pl1_is(g, 30, "normal after ClearOemConditions")

    try:
        g.thermald_call("SetOemCondition", dbus.UInt32(5000), dbus.Int32(1))
        g.check(False, "SetOemCondition accepted index 5000")
    except dbus.DBusException as e:
        g.check("InvalidArgs" in e.get_dbus_name(),
                "unexpected error %s" % e.get_dbus_name())
    g.check(g.thermald_running(), "thermald exited")
    g.check(g.stop_thermald() == 0, "exit status")
