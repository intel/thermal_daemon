"""Unit tests of test/manual/data_vault/dtt_vault.py: vault <-> JSON.

A vault turned into a description and back must give every item back
unchanged, and thermald's parser (build/gddv_dump) must read the same
tables from both. The examples must build and parse.

    make -C test/unit && pytest test/unit/test_dtt_vault.py
    THD_VAULT_DIR=/private/vaults pytest test/unit   # also real vaults
"""

import copy
import glob
import json
import os
import subprocess
import sys
import tempfile

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL_DIR = os.path.join(HERE, "..", "manual", "data_vault")
sys.path.insert(0, TOOL_DIR)
sys.path.insert(0, os.path.join(HERE, "..", "regression", "lib"))
import dtt_vault as dv  # noqa: E402
import gddv  # noqa: E402

DUMP = os.path.join(HERE, "build", "gddv_dump")
EXAMPLES = sorted(glob.glob(os.path.join(TOOL_DIR, "examples", "*.json")))
TEST_VAULT = os.path.join(TOOL_DIR, "test_data_vault.bin")


def thermald_parse(vault):
    if not os.path.exists(DUMP):
        pytest.skip("build gddv_dump first: make -C test/unit")
    with tempfile.NamedTemporaryFile(suffix=".bin") as f:
        f.write(vault)
        f.flush()
        out = subprocess.run([DUMP, f.name], capture_output=True,
                             text=True, timeout=30).stdout
    parsed = json.loads(out)
    assert parsed["status"] == "ok", out
    return parsed


def item_tuples(vault):
    return [(i["key"], i["key_flags"], i["value_type"], i["value"])
            for i in dv.read_items(vault)[0]]


def round_trip(vault):
    desc = json.loads(json.dumps(dv.describe(vault)))   # through JSON text
    rebuilt = dv.build(desc)
    assert item_tuples(rebuilt) == item_tuples(vault)
    assert thermald_parse(rebuilt) == thermald_parse(vault)
    return desc


def synthetic_vaults():
    p = gddv.psv
    return {
        "psvt_ppcc": gddv.encode({
            "ppcc": {"TCPU.D0": [10000, 35000, 28000, 32000, 500,
                                 15000, 64000, 0, 0, 500]},
            "psvt": {"IETM.D0": [p(gddv.TCPU, "\\_SB_.SEN2", 45, "MAX"),
                                 p(gddv.TCPU, "\\_SB_.SEN2", 50, 15000)]}}),
        "apct_apat_itmt": gddv.encode({
            "apct": [(2, [gddv.cond(gddv.POWER_SOURCE, gddv.EQUAL, 1)]),
                     (1, [gddv.cond(gddv.DEFAULT)])],
            "apat": [gddv.action(1, "AC", gddv.IETM, "PSVT", "IETM.D0"),
                     gddv.action(2, "DC", gddv.TCPU, "PL1MAX", 15000)],
            "itmt": {"IETM.D0": [(gddv.TCPU, 60, 25000, "MAX")]},
            "idsp": [gddv.ITMT_UUID]}),
        "virtual_sensor": gddv.encode({
            "vsct": {"VR1.D0": [("\\_SB_.SEN3", 500, 1000)]},
            "vspt": {"VR1.D0": [(0, 1), (50, 0.5)]}}),
    }


@pytest.mark.parametrize("name", sorted(synthetic_vaults()))
def test_round_trip_synthetic(name):
    round_trip(synthetic_vaults()[name])


def test_round_trip_test_data_vault():
    with open(TEST_VAULT, "rb") as f:
        desc = round_trip(f.read())
    assert any("itmt3" in d for d in desc["items"])


def test_tables_are_decoded():
    desc = dv.describe(synthetic_vaults()["apct_apat_itmt"])
    kinds = {next(t for t in dv.TABLES if t in d) for d in desc["items"]
             if "raw" not in d}
    assert kinds == {"apct", "apat", "itmt", "idsp"}
    apct = next(d["apct"] for d in desc["items"] if "apct" in d)
    assert apct["sets"][0]["conditions"][0]["condition"] == "Power_source"
    assert apct["sets"][0]["conditions"][0]["comparison"] == "EQUAL"


def test_edit_changes_only_that_item():
    vault = synthetic_vaults()["psvt_ppcc"]
    desc = dv.describe(vault)
    edited = copy.deepcopy(desc)
    psvt = next(d["psvt"] for d in edited["items"] if "psvt" in d)
    psvt["entries"][1]["temperature_c"] = 47
    psvt["entries"][1]["limit"] = 12000
    before, after = item_tuples(vault), item_tuples(dv.build(edited))
    assert [a != b for a, b in zip(before, after)] == [
        "psvt" in d for d in desc["items"]]
    entry = thermald_parse(dv.build(edited))["psvt"]["IETM.D0"][1]
    assert entry["temp"] == 47 * 10 + 2732 and entry["limit"] == "12000"


def test_unknown_items_stay_raw():
    vault = gddv.encode({
        "ppcc": {"TCPU.D0": [10000, 35000, 28000, 32000, 500,
                             0, 0, 0, 0, 0]},
        "raw": {"/features/test": b"\x01\x02\x03"}})
    desc = round_trip(vault)
    assert desc["items"][-1]["raw"] == "AQID"


@pytest.mark.parametrize("path", EXAMPLES,
                         ids=[os.path.basename(e) for e in EXAMPLES])
def test_example(path):
    with open(path) as f:
        desc = json.load(f)
    vault = dv.build(desc)
    thermald_parse(vault)
    assert dv.describe(vault)["items"] == desc["items"]


def test_for_timer_cannot_end_a_set():
    desc = {"format": dv.FORMAT, "items": [{
        "key": "/shared/export/apct", "value_type": 7, "apct": {
            "version": 2, "sets": [{"target": 1, "conditions": [
                {"condition": "Temperature", "device": "\\_SB_.IETM.SEN1",
                 "domain": 0, "comparison": "GREATER_OR_EQUAL",
                 "argument": 3182, "operation": "FOR"},
                {"condition": "Time", "device": "\\_SB_.IETM", "domain": 14,
                 "comparison": "GREATER_OR_EQUAL", "argument": 60}]}]}}]}
    with pytest.raises(dv.VaultError):
        dv.build(desc)


def test_firmware_file_name():
    # As thermald computed them in the VM (QEMU DMI, vault_file_override)
    assert dv.thd_crc32("QEMU") == 1530311647
    assert dv.thd_crc32("Standard PC (i440FX + PIIX, 1996)") == 675067699
    assert dv.thd_crc32("") == 0
    assert dv.firmware_path({
        "sys_vendor": "QEMU", "product_family": "",
        "product_name": "Standard PC (i440FX + PIIX, 1996)",
        "product_sku": ""}) == ("/lib/firmware/intel/dtt/"
                                "dtt_data_vault_1530311647_0_675067699_0.bin")


REAL = sorted(glob.glob(os.path.join(os.environ.get("THD_VAULT_DIR", "/none"),
                                     "*.bin")))


@pytest.mark.skipif(not REAL, reason="THD_VAULT_DIR not set")
@pytest.mark.parametrize("path", REAL or ["none"],
                         ids=[os.path.basename(r) for r in REAL] or ["none"])
def test_round_trip_real_vault(path):
    with open(path, "rb") as f:
        desc = round_trip(f.read())
    tables = [d["key"] for d in desc["items"]
              if "raw" in d and "key" in d and dv.table_type(d["key"])]
    assert not tables, "tables thermald uses left raw: %s" % tables
