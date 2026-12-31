"""late_devices_retry on a CPU that thermald supports only in adaptive mode
(Panther Lake L, 6:0xcc).

There is no non-adaptive mode to wait in. thermald must keep running
without controlling anything, instead of exiting with EXIT_UNSUPPORTED, and
must not poll: the wait has no time limit. When the devices appear it must
exit, and the restart must run adaptive mode.

While it waits, the kernel must control the zones: adaptive mode must give
them back when it gives up, and with --exclusive-control they must not be
taken over again. A D-Bus Reinit must not start the default engine, which
doesn't support this CPU.
"""

import gddv
from platforms import base_vault, pl1max_target, rapl

FEATURES = open(__file__.rsplit("/test/", 1)[0]
                + "/data/thermald-features.xml").read()
PPCC_MAX_W = 35

PLATFORM = {
    "cpu_model": 0xcc,
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
    "gddv": base_vault(apct=[(1, [gddv.cond(gddv.DEFAULT)])],
                       apat=pl1max_target(1, "Default", PPCC_MAX_W)),
    "dbus": True,
    "thermald_args": ["--adaptive", "--exclusive-control", "--dbus-enable"],
    "conf_files": {"thermald-features.xml": FEATURES.replace(
        "<DbusControl> 0 </DbusControl>", "<DbusControl> 1 </DbusControl>")},
    "autostart": False,
}


def run(g):
    g.unload_module()
    policies = g.zone_policies()
    g.check(policies and "user_space" not in policies.values(),
            "zones before the start: %s" % policies)
    g.start_thermald()
    g.wait_until(lambda: not g.thermald_running(), 30,
                 "thermald to exit when no zone can be created")

    g.start_thermald()
    g.wait_log("waiting for its devices")
    g.wait_ready()
    g.check(g.zone_policies() == policies, "zones while waiting: %s, before: "
            "%s" % (g.zone_policies(), policies))
    g.hold(g.thermald_running, 2, "thermald exited without new devices")
    wakeups = g.log().count("poll exit")
    g.hold(g.thermald_running, 6, "thermald exited without new devices")
    polls = g.log().count("poll exit") - wakeups
    g.check(polls <= 1, "%d wakeups in 6 s while waiting" % polls)

    engines = g.log().count("thd_engine_thread begin")
    g.reinit()
    g.wait_log("Reinit: still waiting")
    g.check(g.log().count("thd_engine_thread begin") == engines,
            "Reinit started the default engine")

    g.load_module()
    g.wait_until(lambda: not g.thermald_running(), 10,
                 "thermald to exit when the devices appeared")
    g.check(g.proc.returncode == 1, "exit status %s, expected 1"
            % g.proc.returncode)

    g.start_thermald()
    g.wait_until(lambda: g.pl1("mmio") == PPCC_MAX_W, 20,
                 lambda: "MMIO PL1 at the PPCC maximum %d W (is %.1f W)"
                 % (PPCC_MAX_W, g.pl1("mmio")))
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s after SIGTERM" % status)
