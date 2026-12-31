"""D-Bus Reinit while thermald waits for the devices of adaptive mode.

thermald must still notice them afterwards.
"""

import gddv
from platforms import base_vault, pl1max_target, rapl

FEATURES = open(__file__.rsplit("/test/", 1)[0]
                + "/data/thermald-features.xml").read()

PLATFORM = {
    "dbus": True,
    "thermald_args": ["--adaptive", "--dbus-enable"],
    "conf_files": {"thermald-features.xml": FEATURES.replace(
        "<DbusControl> 0 </DbusControl>", "<DbusControl> 1 </DbusControl>")},
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": base_vault(apct=[(1, [gddv.cond(gddv.DEFAULT)])],
                       apat=pl1max_target(1, "Default", 35)),
    "autostart": False,
}


def run(g):
    g.unload_module()
    g.start_thermald()
    g.wait_until(lambda: not g.thermald_running(), 30,
                 "thermald to exit when no zone can be created")

    g.start_thermald()
    g.wait_ready()
    # thermald gets its bus name in the main loop
    g.hold(g.thermald_running, 2, "thermald exited without new devices")
    threads = g.log().count("thd_engine_thread begin")
    g.reinit()
    g.wait_until(lambda: g.log().count("thd_engine_thread begin") > threads,
                 30, "a new engine after Reinit")
    g.hold(g.thermald_running, 3, "thermald exited without new devices")
    g.load_module()
    g.wait_until(lambda: not g.thermald_running(), 10,
                 "thermald to exit when the devices appeared")
    g.check(g.proc.returncode == 1, "exit status %s, expected 1"
            % g.proc.returncode)
