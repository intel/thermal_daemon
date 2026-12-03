"""Dynamic AP sub-policies declared in /shared/export/dynamic-idsp.

Top-level AP stays on a single DEFAULT target (PL1PowerLimit 30 W, a
conflicting lower-priority PL2PowerLimit 50 W, NotifyPlatform 5, and
PSVT IETM.D0 with SEN2 trip at 70 C).

Three dynamic-idsp sub-policies derive from the AP base UUID:
  1. PL2 AP Policy: sets PL2PowerLimit (70 W on AC + performance slider,
     60 W on AC + balanced slider, 45 W on battery) — switches independently
     while the top-level target stays unchanged, and overrides top-level PL2
     on conflict.
  2. ITM AP Policy: installs ITMT "itm_perf" (SEN2 >= 55 C -> 18 W) on AC,
     and has no match on battery (top-level 70 C PSVT takes back over).
  3. EPO AP Policy: unsupported EPOT action — skipped without errors.

Checks:
  1. On AC (balanced): PL1 = 30 W (top-level), PL2 = 60 W (sub-policy
     overrides 50 W), IMOK(5) written once, and SEN2 = 60 C triggers ITMT
     throttling (<= 18 W).
  2. While SEN2 = 60 C is actively throttling PL1 <= 18 W, switch power
     profile to performance so ONLY PL2 AP Policy changes (60 W -> 70 W):
     thermal zones are NOT torn down or reinstalled, no target-change carry
     is triggered, and the active <= 18 W PL1 throttle stays undisturbed.
  3. Switch to battery while top-level AP target stays unchanged:
     PL2 switches independently to 45 W, IMOK(5) is NOT re-written,
     SEN2 = 60 C stays unthrottled (stale ITMT cleared), and SEN2 = 75 C
     triggers the top-level 70 C PSVT.
  4. SIGTERM: both MMIO PL1 and PL2 are restored to their power-on limits.
"""

import gddv
from platforms import POWER_ON_PL1_W, ppcc, rapl

PL2_UUID = "F27632DA-005B-45B7-8DC7-206229D42705"
ITM_UUID = "96468E72-220E-4A6E-AA8E-664D80E364FA"
EPO_UUID = "40A83A1E-CA49-42FA-BE45-32BF2863AC45"

PLATFORM = {
    "zones": ["SEN2"],
    "initial_temps": {"SEN2": 35},
    "rapl": rapl(pl2_uw=50000000),
    "upower": {"on_battery": False},
    "power_profile": "balanced",
    "gddv": {
        "ppcc": {"TCPU.D0": ppcc(10, 35)},
        "psvt": {"IETM.D0": [gddv.psv(gddv.TCPU, "\\_SB_.SEN2", 70,
                                      limit="MIN")]},
        "itmt": {"itm_perf": [("\\_SB_.IETM.SEN2", 55, 18000, 30000)]},
        "idsp": [gddv.AP_UUID, gddv.ITMT_UUID],
        "apct": [
            (1, [gddv.cond(gddv.DEFAULT)]),
        ],
        "apat": [
            gddv.action(1, "Base", gddv.TCPU, "PL1PowerLimit", 30000),
            gddv.action(1, "Base", gddv.TCPU, "PL2PowerLimit", 50000),
            gddv.action(1, "Base", gddv.IETM, "NotifyPlatform", 5),
            gddv.action(1, "Base", gddv.IETM, "PSVT", "IETM.D0"),
        ],
        "dynamic_policies": [
            {
                "uuid": PL2_UUID,
                "name": "PL2 AP Policy",
                "apct": [
                    (2, [gddv.cond(gddv.POWER_SOURCE, gddv.EQUAL, 1)]),
                    (3, [gddv.cond(gddv.POWER_SLIDER, gddv.EQUAL, 100)]),
                    (1, [gddv.cond(gddv.DEFAULT)]),
                ],
                "apat": [
                    gddv.action(1, "AC_PL2", gddv.TCPU, "PL2PowerLimit", 60000),
                    gddv.action(2, "DC_PL2", gddv.TCPU, "PL2PowerLimit", 45000),
                    gddv.action(3, "AC_PERF_PL2", gddv.TCPU, "PL2PowerLimit", 70000),
                ],
            },
            {
                "uuid": ITM_UUID,
                "name": "ITM AP Policy",
                "apct": [
                    (1, [gddv.cond(gddv.POWER_SOURCE, gddv.EQUAL, 0)]),
                ],
                "apat": [
                    gddv.action(1, "Perf_ITM", gddv.IETM, "ITMT", "ITM_PERF"),
                ],
            },
            {
                "uuid": EPO_UUID,
                "name": "EPO AP Policy",
                "apct": [(1, [gddv.cond(gddv.DEFAULT)])],
                "apat": [gddv.action(1, "EPO_1", gddv.IETM, "EPOT", "epo_1")],
            },
        ],
    },
}


def run(g):
    g.wait_ready()
    g.wait_log("set_int3400 ITMT target ITM_PERF")
    g.check("skipped (no supported actions)" in g.log(),
            "EPO sub-policy should be skipped at init")

    g.wait_until(lambda: g.pl1("mmio") == 30 and g.pl2("mmio") == 60, 20,
                 lambda: "AC: expected PL1 30 W / PL2 60 W, got %.1f / %.1f W"
                 % (g.pl1("mmio"), g.pl2("mmio")))
    g.wait_until(lambda: g.imok_values() == [5], 20,
                 lambda: "AC: expected single IMOK(5), got %s" % g.imok_values())

    # Dynamic ITMT (55 C -> 18 W) overrides top-level PSVT (70 C)
    g.set_temp("SEN2", 60)
    g.wait_until(lambda: g.pl1("mmio") <= 18, 40,
                 lambda: "SEN2 60 C: expected ITMT PL1 <= 18 W, got %.1f W"
                 % g.pl1("mmio"))

    # Switch ONLY the PL2 sub-policy (60 W -> 70 W) while ITM_PERF is actively
    # throttling PL1: zones must not be torn down/reinstalled, no carry must
    # fire, and no PL1 write above 18 W may occur during or after the switch.
    n_pl1_writes = len(g.rapl_writes("mmio"))
    g.set_power_profile("performance")
    g.wait_until(lambda: g.pl2("mmio") == 70, 20,
                 lambda: "AC perf: expected PL2 70 W, got %.1f W"
                 % g.pl2("mmio"))
    g.hold(lambda: g.pl1("mmio") <= 18, 6,
           lambda: "PL2-only sub-policy change disturbed ITMT PL1 (%.1f W)"
           % g.pl1("mmio"))
    pl1_during = [w["value"] / 1e6
                  for w in g.rapl_writes("mmio")[n_pl1_writes:]
                  if w["ret"] == 0]
    g.check(all(w <= 18 for w in pl1_during),
            "PL2-only sub-policy change wrote PL1 > 18 W: %s" % pl1_during)
    log = g.log()
    g.check(log.count("set_int3400 ITMT target ITM_PERF") == 1,
            "PL2-only sub-policy change should not reinstall ITM_PERF")
    g.check("target change: keep" not in log,
            "PL2-only sub-policy change should not trigger target-change carry")

    g.set_temp("SEN2", 35)
    g.wait_until(lambda: g.pl1("mmio") >= 30, 40,
                 lambda: "SEN2 35 C: expected ITMT release >= 30 W, got %.1f W"
                 % g.pl1("mmio"))

    # Switch to battery: top-level AP target stays at 1, PL2 switches to 45 W,
    # NotifyPlatform is NOT re-sent, and ITM sub-policy yields to top-level 70 C PSVT.
    g.set_on_battery(True)
    g.wait_until(lambda: g.pl2("mmio") == 45, 20,
                 lambda: "DC: expected PL2 45 W, got %.1f W" % g.pl2("mmio"))
    g.check(g.imok_values() == [5],
            "DC: unrelated sub-policy switch should not re-write IMOK, got %s"
            % g.imok_values())

    # SEN2 = 60 C must NOT trip (ITMT cleared); SEN2 = 75 C MUST trip (70 C PSVT active)
    g.set_temp("SEN2", 60)
    g.hold(lambda: g.pl1("mmio") >= 30, 8,
           lambda: "DC SEN2 60 C: stale ITMT throttled PL1 to %.1f W"
           % g.pl1("mmio"))
    g.set_temp("SEN2", 75)
    g.wait_until(lambda: g.pl1("mmio") < 30, 40,
                 lambda: "DC SEN2 75 C: top-level 70 C PSVT did not throttle (PL1 %.1f W)"
                 % g.pl1("mmio"))

    # Stop thermald and verify both PL1 and PL2 are restored to power-on limits
    status = g.stop_thermald()
    g.check(status == 0, "exit status %s" % status)
    g.check(g.pl1("mmio") == POWER_ON_PL1_W,
            "MMIO PL1 after exit %.1f W, expected %d W"
            % (g.pl1("mmio"), POWER_ON_PL1_W))
    g.check(g.pl2("mmio") == 50,
            "MMIO PL2 after exit %.1f W, expected 50 W" % g.pl2("mmio"))
