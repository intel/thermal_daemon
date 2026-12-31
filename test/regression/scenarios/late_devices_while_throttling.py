"""The awaited zone appears while the default engine throttles the CPU.

Adaptive mode doesn't use intel_pstate. The default engine must release it
before it exits, or the CPU stays slow. With --exclusive-control it must
also give the zones back to the kernel, each with its own governor, and
cope with the new zone, which it never took over.
"""

import gddv
from platforms import ppcc

PLATFORM = {
    "zones": ["x86_pkg_temp"],
    "cdevs": ["FAN1"],
    "initial_temps": {"x86_pkg_temp": 50},
    "coretemp": {"max_c": 80, "crit_c": 100},
    "intel_pstate": True,
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc()},
        "psvt": {"fan": [gddv.psv("\\_SB_.FAN1", "\\_SB_.SEN3", 50)]},
        "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
        "apat": [gddv.action(1, "Default", gddv.IETM, "PSVT", "fan")],
    },
    "thermald_args": ["--adaptive", "--exclusive-control"],
    "autostart": False,
}


def run(g):
    # Not all zones have the same governor
    policies = g.zone_policies()
    first = sorted(policies)[0][0]
    with open("/sys/class/thermal/%s/policy" % first, "w") as f:
        f.write("bang_bang")
    policies = g.zone_policies()
    g.check(len(set(policies.values())) > 1, "governors: %s" % policies)

    g.start_thermald()
    g.wait_until(lambda: not g.thermald_running(), 30,
                 "thermald to exit when no zone can be created")
    g.check(g.zone_policies() == policies, "zones after giving up: %s, "
            "before: %s" % (g.zone_policies(), policies))

    g.start_thermald()
    g.wait_ready()
    g.set_temp("x86_pkg_temp", 95)
    g.wait_until(lambda: g.pstate() < 100, 60,
                 "the default engine to throttle with intel_pstate")

    g.add_zone("SEN3", 35)
    g.wait_until(lambda: not g.thermald_running(), 10,
                 "thermald to exit when SEN3 appeared")
    g.check(g.proc.returncode == 1, "exit status %s, expected 1"
            % g.proc.returncode)
    g.check(g.pstate() == 100, "max_perf_pct is still %d" % g.pstate())
    after = {k: v for k, v in g.zone_policies().items() if k[1] != "SEN3"}
    g.check(after == policies, "zones after the exit: %s, before: %s"
            % (after, policies))
