#!/usr/bin/python3
"""Write the example descriptions in this directory (*.json).

The examples are synthetic: they follow the structure, key names and
conventions of real data vaults (participant names such as \\_SB_.IETM,
TCPU.D0 PPCC, /shared/export/apct ...) but no OEM's tables. Each one
shows one way to use the tables; README.txt in the parent directory
describes them.

    test/manual/data_vault/examples/make_examples.py

Run it after changing an example here, and commit the JSON with it.
"""

import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, ".."))
import dtt_vault as dv  # noqa: E402

IETM = "\\_SB_.IETM"
TCPU = "\\_SB_.PC00.TCPU"
TABLE = 7         # item value type of tables in real vaults
IETM_DOMAIN = 14
TCPU_DOMAIN = 9
ITMT_UUID = "6BD40D2D-98AA-A44B-1A92-D22BDE3117F1"     # ITMT v1, v2
ITMT3_UUID = "4215267F-F429-4776-9D84-D6C5992848A4"    # ITMT v3
ADAPTIVE_UUID = "63BE270F-1C11-48FD-A6F7-3AF253FF3E2D"


def sensor(name):
    return IETM + "." + name


def item(key, table, value):
    return {"key": key, "value_type": TABLE, table: value}


def ppcc(pl1_min=10000, pl1_max=28000, pl2_min=15000, pl2_max=64000):
    return item("/participants/TCPU.D0/ppcc", "ppcc", {
        "revision": 2, "limits": [
            {"index": 0, "pl_min": pl1_min, "pl_max": pl1_max,
             "time_window_min": 28000, "time_window_max": 32000,
             "step": 500},
            {"index": 1, "pl_min": pl2_min, "pl_max": pl2_max,
             "time_window_min": 0, "time_window_max": 0, "step": 500}]})


def psv(target, temperature_c, limit, period=100, step=250, limit_coeff=10,
        unlimit_coeff=20, priority=1):
    """A PSVT entry limiting TCPU: limit "MAX", "MIN" or mW."""
    return {"source": TCPU, "target": target, "priority": priority,
            "sample_period": period, "temperature_c": temperature_c,
            "domain": TCPU_DOMAIN, "control_knob": 65536, "limit": limit,
            "step_size": step, "limit_coeff": limit_coeff,
            "unlimit_coeff": unlimit_coeff}


def psvt(name, entries):
    """name None: the default table, IETM.D0."""
    key = ("/participants/IETM.D0/psvt" if name is None
           else "/shared/tables/psvt/" + name)
    return item(key, "psvt", {"version": 2, "entries": entries})


def itmt(name, entries):
    """entries: (sensor, trip C, PL1 min, PL1 max); MIN/MAX or mW."""
    return item("/shared/tables/itmt/" + name, "itmt", {
        "version": 1, "entries": [
            {"target": sensor(s), "trip_c": trip, "pl1_min": str(lo),
             "pl1_max": str(hi), "unused": "", "extra": [0]}
            for s, trip, lo, hi in entries]})


def itmt3(name, entries):
    return item("/shared/tables/itmt3/" + name, "itmt3", {
        "revision": 3, "entries": [
            {"target": sensor(s), "trip_c": trip, "pl1_min": str(lo),
             "pl1_max": str(hi)} for s, trip, lo, hi in entries]})


def idsp(*uuids):
    return item("/participants/IETM.D0/idsp", "idsp", list(uuids))


def cond(condition, argument, comparison="EQUAL", device=IETM,
         domain=IETM_DOMAIN):
    return {"condition": condition, "device": device, "domain": domain,
            "comparison": comparison, "argument": argument}


def temp(sensor_name, comparison, celsius):
    """Temperature condition: thermald compares deci-Kelvin."""
    return cond("Temperature", int(round(celsius * 10)) + 2732, comparison,
                sensor(sensor_name), 0)


def for_seconds(seconds):
    """Follows a condition whose operation is FOR: it must hold so long."""
    return cond("Time", seconds, "GREATER_OR_EQUAL")


def default():
    return cond("Default", 1, device="1", domain=1)


def apct(*sets):
    """sets: (target id, [conditions]); conditions of a set are ANDed,
    a condition followed by for_seconds() gets operation FOR. The first
    set that matches wins."""
    out = []
    for target, conds in sets:
        if conds[-1]["condition"] == "Time":
            # thermald reads an operation after a FOR timer: a timer can't
            # end a set (real vaults pad sets with Default conditions)
            conds = conds + [default()]
        cs = []
        for i, c in enumerate(conds):
            c = dict(c)
            if i < len(conds) - 1:
                c["operation"] = ("FOR" if conds[i + 1]["condition"] == "Time"
                                  else "AND")
            cs.append(c)
        out.append({"target": target, "conditions": cs})
    return item("/shared/export/apct", "apct", {"version": 2, "sets": out})


def action(target_id, name, participant, code, argument, domain):
    return {"target_id": target_id, "name": name, "participant": participant,
            "domain": domain, "code": code, "argument": str(argument)}


def target(target_id, name, psvt_name=None, itmt_name=None, pl1max=None,
           pl1min=None, pl2=None, extra=()):
    """APAT entries of one target."""
    out = []
    if psvt_name:
        out.append(action(target_id, name, IETM, "PSVT", psvt_name,
                          IETM_DOMAIN))
    if itmt_name:
        out.append(action(target_id, name, IETM, "ITMT", itmt_name,
                          IETM_DOMAIN))
    for code, value in (("PL1MAX", pl1max), ("PL1MIN", pl1min),
                        ("PL2PowerLimit", pl2)):
        if value is not None:
            out.append(action(target_id, name, TCPU, code, value,
                              TCPU_DOMAIN))
    out += list(extra)
    return out


def apat(*targets):
    return item("/shared/export/apat", "apat", {
        "version": 2, "entries": [e for t in targets for e in t]})


def vsct(name, entries):
    """Virtual sensor name = sum of coeff (1/1000) x sensor."""
    return item("/participants/%s.D0/vsct" % name, "vsct", {
        "version": 1, "entries": [
            {"target": sensor(s), "domain_type": 0, "coeff_type": 0,
             "coeff": coeff, "operation": 0, "alpha": 1000,
             "trigger_point": 0} for s, coeff in entries]})


def vspt(name, entries):
    """(temperature C, polling period s)."""
    return item("/participants/%s.D0/vspt" % name, "vspt", {
        "version": 1, "entries": [
            {"temperature_c": c, "sample_period": int(s * 10)}
            for c, s in entries]})


def idle_psvt(name=None):
    """A PSVT that doesn't limit in normal use (SEN1 at 95 C, TCPU at
    100 C)."""
    return psvt(name, [psv(sensor("SEN1"), 95, "MIN"), psv(TCPU, 100, "MIN")])


EXAMPLES = {
    "01_default_psvt": (
        "Only the default PSVT (IETM.D0) and the PPCC: no condition or "
        "target tables. thermald installs the default PSVT. The skin "
        "sensor SEN1 is limited from 45 C: step control from PL1 max, "
        "reaching PL1 min 1 C above (a last MAX entry).",
        [ppcc(), psvt(None, [psv(sensor("SEN1"), 45, "MAX"),
                             psv(TCPU, 100, "MIN")])]),
    "02_psvt_interpolation": (
        "Several entries on one sensor: thermald interpolates the limit "
        "between them (47 C: 22 W) and steps PL1 by step size x limit or "
        "unlimit coefficient per sample period (10 s).",
        [ppcc(), psvt(None, [psv(sensor("SEN2"), 44, 28000),
                             psv(sensor("SEN2"), 46, 24000),
                             psv(sensor("SEN2"), 48, 20000),
                             psv(sensor("SEN2"), 50, 17000)])]),
    "03_lid_targets": (
        "Targets by lid state (lid switch input device): lid closed "
        "selects 'closed' (lower limits, skin trip 40 C), otherwise "
        "'open' (45 C).",
        [ppcc(), idle_psvt(),
         psvt("closed", [psv(sensor("SEN1"), 40, "MAX")]),
         psvt("open", [psv(sensor("SEN1"), 45, "MAX")]),
         apct((1, [cond("Lid_state", 0)]), (2, [default()])),
         apat(target(1, "closed", "closed", pl1max=15000, pl2=30000),
              target(2, "open", "open", pl1max=28000, pl2=64000))]),
    "04_power_source_targets": (
        "Targets by power source (UPower): on battery 'battery' (PL1 at "
        "most 15 W), on AC 'ac' (28 W).",
        [ppcc(), idle_psvt(),
         psvt("battery", [psv(sensor("SEN1"), 42, "MAX")]),
         psvt("ac", [psv(sensor("SEN1"), 46, "MAX")]),
         apct((1, [cond("Power_source", 1)]), (2, [default()])),
         apat(target(1, "battery", "battery", pl1max=15000),
              target(2, "ac", "ac", pl1max=28000))]),
    "05_power_slider_targets": (
        "Targets by the power slider (power-profiles-daemon: 25 "
        "power-saver, 75 balanced, 100 performance), each with its PL1 "
        "range.",
        [ppcc(), idle_psvt(),
         psvt("quiet", [psv(sensor("SEN1"), 40, "MAX")]),
         psvt("balanced", [psv(sensor("SEN1"), 45, "MAX")]),
         psvt("perf", [psv(sensor("SEN1"), 48, "MAX")]),
         apct((1, [cond("Power_slider", 25)]),
              (3, [cond("Power_slider", 100)]),
              (2, [default()])),
         apat(target(1, "power-saver", "quiet", pl1max=12000, pl1min=10000),
              target(2, "balanced", "balanced", pl1max=20000, pl1min=12000),
              target(3, "performance", "perf", pl1max=28000,
                     pl1min=15000))]),
    "06_oem_mode_itmt": (
        "OEM thermal modes through Oem0 (ACPI ODVP0, set by the firmware "
        "or OEM software): 0 'optimized', 3 'performance', each an ITMT "
        "table on the skin sensor. IDSP lists the ITMT UUID, which "
        "thermald requires for ITMT tables. Try it with "
        "thermald_vault.py set-oem 0 3.",
        [ppcc(), idle_psvt(), idsp(ADAPTIVE_UUID, ITMT_UUID),
         itmt("optimized", [("SEN1", 44, 12000, "MAX"),
                            ("SEN2", 85, 10000, "MAX")]),
         itmt("performance", [("SEN1", 47, 15000, "MAX"),
                              ("SEN2", 85, 10000, "MAX")]),
         apct((3, [cond("Oem0", 3)]), (1, [default()])),
         apat(target(1, "optimized", itmt_name="optimized", pl1max=20000,
                     pl1min=12000),
              target(3, "performance", itmt_name="performance",
                     pl1max=28000, pl1min=15000))]),
    "07_itmt3": (
        "An ITMT version 3 table (IDSP lists the ITMT3 UUID), as newer "
        "vaults have.",
        [ppcc(), idle_psvt(), idsp(ADAPTIVE_UUID, ITMT3_UUID),
         itmt3("default", [("SEN1", 45, 12000, "MAX"),
                           ("SEN3", 90, 10000, "MAX")]),
         apct((1, [default()])),
         apat(target(1, "default", itmt_name="default", pl1max=28000))]),
    "08_temperature_timer": (
        "A target selected by temperature held for some time: 'sustained' "
        "once SEN3 has been at or above 45 C for 60 s (operation FOR, "
        "then a Time condition), back to 'normal' below 43 C.",
        [ppcc(), idle_psvt(),
         psvt("normal", [psv(sensor("SEN1"), 46, "MAX")]),
         psvt("sustained", [psv(sensor("SEN1"), 43, "MAX")]),
         apct((2, [temp("SEN3", "GREATER_OR_EQUAL", 45), for_seconds(60)]),
              (1, [temp("SEN3", "LESSER_OR_EQUAL", 43)]),
              (1, [default()])),
         apat(target(1, "normal", "normal", pl1max=28000),
              target(2, "sustained", "sustained", pl1max=20000))]),
    "09_virtual_sensor": (
        "A virtual sensor VS1 = 0.6 x SEN1 + 0.4 x SEN2, polled every 2 s "
        "(VSCT, VSPT), used by a PSVT entry like any sensor.",
        [ppcc(), vsct("VS1", [("SEN1", 600), ("SEN2", 400)]),
         vspt("VS1", [(0, 2)]),
         psvt(None, [psv(IETM + ".VS1", 44, "MAX"), psv(TCPU, 100, "MIN")])]),
    "11_oem_variable_modes": (
        "Modes selected by an OEM variable from the OEM condition range: "
        "condition 0x1004 is odvp10 (0x1000 is odvp6). odvp10 1 'quiet', "
        "2 'balanced', 3-4 'performance', which on battery is "
        "'performance_battery'; otherwise 'default'. Try it with "
        "thermald_vault.py set-oem 10 <value>.",
        [ppcc(), idle_psvt(),
         psvt("quiet", [psv(sensor("SEN1"), 40, "MAX")]),
         psvt("balanced", [psv(sensor("SEN1"), 44, "MAX")]),
         psvt("performance", [psv(sensor("SEN1"), 47, "MAX")]),
         apct((1, [cond(0x1004, 1)]),
              (2, [cond(0x1004, 2)]),
              (4, [cond(0x1004, 3, "GREATER_OR_EQUAL"),
                   cond(0x1004, 4, "LESSER_OR_EQUAL"),
                   cond("Power_source", 1)]),
              (3, [cond(0x1004, 3, "GREATER_OR_EQUAL"),
                   cond(0x1004, 4, "LESSER_OR_EQUAL")]),
              (5, [default()])),
         apat(target(1, "quiet", "quiet", pl1max=12000, pl1min=10000),
              target(2, "balanced", "balanced", pl1max=20000, pl1min=12000),
              target(3, "performance", "performance", pl1max=28000,
                     pl1min=15000),
              target(4, "performance_battery", "performance", pl1max=20000,
                     pl1min=12000),
              target(5, "default", "IETM.D0", pl1max=20000))]),
    "10_notify_platform": (
        "A target that tells the firmware about the selected mode "
        "(NotifyPlatform: IETM.IMOK(argument)); thermald also answers "
        "keep-alive requests with this value while it is active.",
        [ppcc(), idle_psvt(),
         apct((1, [cond("Power_source", 1)]), (2, [default()])),
         apat(target(1, "battery", "IETM.D0", pl1max=15000, extra=[
             action(1, "battery", IETM, "NotifyPlatform", 1, IETM_DOMAIN)]),
              target(2, "ac", "IETM.D0", pl1max=28000, extra=[
                  action(2, "ac", IETM, "NotifyPlatform", 2,
                         IETM_DOMAIN)]))]),
}


def main():
    for name, (comment, items) in EXAMPLES.items():
        desc = {"format": dv.FORMAT, "comment": comment, "items": items}
        dv.build(desc)                      # fails on an invalid example
        with open(os.path.join(HERE, name + ".json"), "w") as f:
            f.write(json.dumps(desc, indent=1) + "\n")
        print("%s.json: %d items" % (name, len(items)))


if __name__ == "__main__":
    main()
