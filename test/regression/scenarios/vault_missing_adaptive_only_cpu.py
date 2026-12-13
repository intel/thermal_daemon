"""No data vault (no IETM device) on a CPU that thermald supports only in
adaptive mode (Panther Lake L, 6:0xcc), started with --adaptive.

Adaptive mode fails, the default engine refuses this CPU, and there is no
thermal-conf.xml for the platform, so thermald must exit with
EXIT_UNSUPPORTED (2). thermald.service has SuccessExitStatus=2, so systemd
doesn't restart it or mark the system degraded. See
vault_corrupt_adaptive_only_cpu.
"""

from platforms import rapl

PLATFORM = {
    "cpu_model": 0xcc,
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(),
}


def run(g):
    g.wait_until(lambda: not g.thermald_running(), 40,
                 "thermald to give up on this platform")
    log = g.log()
    g.check(g.proc.returncode == 2, "exit status %s, expected 2 "
            "(EXIT_UNSUPPORTED)" % g.proc.returncode)
    g.check("--adaptive option failed on this platform" in log,
            "adaptive failure not reported")
    g.check("supported only in adaptive performance mode" in log,
            "adaptive-only CPU not reported")
    for bad in ("Segmentation", "terminate called", "Aborted"):
        g.check(bad not in log, "thermald log contains %r" % bad)
