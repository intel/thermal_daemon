"""Desktop with an unlocked boot PL1 above INT_MAX uW (4090 W) and a RAPL
max power of 95 W, no DTT tables, default engine.

  1. CPU over its passive trip: PL1 is throttled below 95 W.
  2. CPU cool again: PL1 goes back to the boot 4090 W, not to 95 W.
  3. SIGTERM: PL1 is still 4090 W.
"""

PLATFORM = {
    "zones": ["x86_pkg_temp"],
    "initial_temps": {"x86_pkg_temp": 50},
    "rapl": {"pl1_uw": 4090000000, "max_uw": 95000000,
             "demand_uw": 120000000},
    "coretemp": {"max_c": 80, "crit_c": 100},
    "thermald_args": ["--ignore-cpuid-check"],
}

BOOT_W = 4090


def run(g):
    g.wait_ready()
    g.check(g.pl1("msr") == BOOT_W, "boot PL1 %.1f W" % g.pl1("msr"))
    g.set_temp("x86_pkg_temp", 95)
    g.wait_until(lambda: g.pl1("msr") < 95, 60,
                 lambda: "throttled below 95 W (PL1 %.1f W)" % g.pl1("msr"))
    g.set_temp("x86_pkg_temp", 70)
    g.wait_until(lambda: g.pl1("msr") == BOOT_W, 120,
                 lambda: "PL1 back to the boot %d W (is %.1f W)"
                 % (BOOT_W, g.pl1("msr")))
    g.check(g.stop_thermald() == 0, "exit status")
    g.check(g.pl1("msr") == BOOT_W,
            "PL1 after exit %.1f W, expected %d W" % (g.pl1("msr"), BOOT_W))
