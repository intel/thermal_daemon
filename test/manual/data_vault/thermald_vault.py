#!/usr/bin/python3
"""Export, edit, build and install Intel DTT data vaults for thermald.

thermald reads the data vault (GDDV) from the firmware, or, if present,
from /lib/firmware/intel/dtt/dtt_data_vault_<crc32 of the DMI sys_vendor,
product_family, product_name and product_sku>.bin, which then replaces
the firmware's vault. This tool turns a vault into JSON and back, so the
tables can be edited and tried without changing the firmware:

    thermald_vault.py export -o mine.json             # this machine's vault
    thermald_vault.py show mine.json                   # readable summary
    ...edit mine.json...
    thermald_vault.py diff mine.json edited.json
    thermald_vault.py check edited.json                # thermald's parser
    sudo thermald_vault.py install edited.json --restart
    sudo thermald_vault.py uninstall --restart         # back to firmware
    sudo thermald_vault.py set-oem 0 3                 # try Oem0 = 3
    sudo thermald_vault.py clear-oem

export reads the vault from sysfs (root) or a file, build writes one.
VAULT and DESC arguments take either a vault (.bin) or a JSON
description. See README.txt and examples/ for the JSON format.

A vault file is only used when thermald-features.xml has
DataVaultFromFileSystem 1 (the default), and must be owned by root and
not writable by others; install takes care of that.
"""

import argparse
import base64
import difflib
import glob
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import dtt_vault as dv  # noqa: E402

GDDV_DUMP = os.path.join(HERE, "..", "..", "unit", "build", "gddv_dump")
FEATURES = "/etc/thermald/thermald-features.xml"


def sysfs_vault():
    paths = sorted(glob.glob("/sys/bus/platform/devices/*/data_vault"))
    if not paths:
        sys.exit("no data_vault in sysfs (is int3400_thermal loaded?)")
    return paths[0]


def load(path):
    """A description from a JSON file or a vault, and its vault bytes."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:2] == b"\xe5\x1f":
        return dv.describe(data), data
    desc = json.loads(data)
    return desc, dv.build(desc)


def write_json(desc, out):
    text = json.dumps(desc, indent=1) + "\n"
    if out in (None, "-"):
        sys.stdout.write(text)
    else:
        with open(out, "w") as f:
            f.write(text)


def cmd_export(a):
    path = a.vault or sysfs_vault()
    if a.vault is None and a.installed:
        path = dv.firmware_path(dv.dmi_values())
    with open(path, "rb") as f:
        data = f.read()
    write_json(dv.describe(data, comment=a.comment or "exported from " + path),
               a.output)


def cmd_build(a):
    desc, data = load(a.desc)
    with open(a.output, "wb") as f:
        f.write(data)
    print("%s: %d items, %d bytes" % (a.output, len(desc["items"]), len(data)))


def entries_of(d):
    return [t for t in dv.TABLES if t in d]


def short_key(key):
    return key.replace("/participants/", "").replace("/shared/", "")


def fmt_limit(v):
    return "%s mW" % v if isinstance(v, int) else str(v)


def condition_label(cid):
    """Names for the numeric condition IDs (src/thd_gddv.h ranges)."""
    if not isinstance(cid, int):
        return cid
    if 0x1000 <= cid < 0x2000:
        return "Oem(odvp%d)" % (cid - 0x1000 + 6)
    if 0x2000 <= cid < 0x10000:
        return "SwOem%d" % (cid - 0x2000)
    return cid


def cmd_show(a):
    desc, _ = load(a.desc)
    items = desc["items"]
    by = {}
    for d in items:
        for t in entries_of(d):
            by.setdefault(t, []).append(d)
    raw = sum(1 for d in items if "raw" in d)
    print("%d items: %s, %d other (raw)" % (
        len(items), ", ".join("%d %s" % (len(v), k) for k, v in
                              sorted(by.items())), raw))
    names = {}
    for d in by.get("apat", []):
        for e in d["apat"]["entries"]:
            names[e["target_id"]] = e["name"]
    for d in by.get("ppcc", []):
        for lim in d["ppcc"]["limits"]:
            print("PPCC %s PL%d %d-%d mW, step %d mW, time window %d-%d ms"
                  % (short_key(d["key"]), lim["index"] + 1, lim["pl_min"],
                     lim["pl_max"], lim["step"], lim["time_window_min"],
                     lim["time_window_max"]))
    for d in by.get("apct", []):
        print("APCT (first match wins):")
        for s in d["apct"]["sets"]:
            conds = []
            real = [c for c in s["conditions"]
                    if c["condition"] not in ("Invalid", 0, "Default")]
            for c in real or s["conditions"][:1]:
                c = dict(c, condition=condition_label(c["condition"]))
                dev = c.get("device", "")
                conds.append("%s%s %s %s%s" % (
                    c["condition"], "(%s)" % dev if dev else "",
                    c["comparison"], c["argument"],
                    " " + str(c["operation"]) if c.get("operation") not in
                    (None, "AND") else ""))
            print("  target %s %-20s if %s" % (
                s["target"], names.get(s["target"], ""), " and ".join(conds)))
    for d in by.get("apat", []):
        print("APAT:")
        for e in d["apat"]["entries"]:
            print("  %3d %-20s %-24s %-14s %s" % (
                e["target_id"], e["name"], e["participant"], e["code"],
                e["argument"]))
    for d in by.get("psvt", []):
        print("PSVT %s:" % short_key(d["key"]))
        for e in d["psvt"]["entries"]:
            print("  %-22s -> %-24s %5.1f C  limit %-10s period %4.1f s  "
                  "step %d mW x %d/%d" % (
                      e["source"], e["target"], e["temperature_c"],
                      fmt_limit(e["limit"]), e["sample_period"] / 10,
                      e["step_size"], e["limit_coeff"], e["unlimit_coeff"]))
    for t in ("itmt", "itmt3"):
        for d in by.get(t, []):
            print("%s %s:" % (t.upper(), short_key(d["key"])))
            for e in d[t]["entries"]:
                print("  %-30s %5.1f C  PL1 %s-%s" % (
                    e["target"], e["trip_c"], e["pl1_min"], e["pl1_max"]))
    for d in by.get("vsct", []):
        print("VSCT %s: %s" % (short_key(d["key"]), ", ".join(
            "%s x %.3f" % (e["target"], e["coeff"] / 1000)
            for e in d["vsct"]["entries"])))
    for d in by.get("vspt", []):
        print("VSPT %s: %s" % (short_key(d["key"]), ", ".join(
            "%.1f C: %.1f s" % (e["temperature_c"], e["sample_period"] / 10)
            for e in d["vspt"]["entries"])))
    for d in by.get("idsp", []):
        print("IDSP: %s" % ", ".join(d["idsp"]))
    if by.get("trippoint"):
        print("%d trip points (show --trips to list)" % len(by["trippoint"]))
        if a.trips:
            for d in by["trippoint"]:
                print("  %-40s %5.1f C" % (short_key(d["key"]),
                                          d["trippoint"]["temperature_c"]))


def item_text(d):
    return json.dumps(d, indent=1, sort_keys=True).splitlines()


def cmd_diff(a):
    da, _ = load(a.a)
    db, _ = load(a.b)
    ia = {d.get("key", d.get("key_hex")): d for d in da["items"]}
    ib = {d.get("key", d.get("key_hex")): d for d in db["items"]}
    changed = 0
    for k in list(ia) + [k for k in ib if k not in ia]:
        if ia.get(k) == ib.get(k):
            continue
        changed += 1
        if k not in ib:
            print("- %s (removed)" % k)
        elif k not in ia:
            print("+ %s (added)" % k)
        else:
            print("~ %s" % k)
            for line in difflib.unified_diff(item_text(ia[k]),
                                             item_text(ib[k]), lineterm="",
                                             n=1):
                if not line.startswith(("---", "+++")):
                    print("    " + line)
    print("%d item%s differ" % (changed, "" if changed == 1 else "s"))
    return 1 if changed else 0


def cmd_check(a):
    desc, data = load(a.desc)
    ok = True
    if len(data) > 512 * 1024:
        print("vault is %d bytes, thermald reads at most 512 KB" % len(data))
        ok = False
    if not os.path.exists(GDDV_DUMP):
        print("build %s first (make -C test/unit) to parse with thermald's "
              "parser" % os.path.relpath(GDDV_DUMP))
        return 0 if ok else 1
    tmp = "/tmp/thermald_vault_check.bin"
    with open(tmp, "wb") as f:
        f.write(data)
    r = subprocess.run([GDDV_DUMP, tmp], capture_output=True, text=True)
    os.unlink(tmp)
    try:
        parsed = json.loads(r.stdout)
    except ValueError:
        print("thermald's parser failed:\n" + r.stdout + r.stderr)
        return 1
    if parsed.get("status") != "ok":
        print("thermald's parser: %s" % parsed.get("status"))
        return 1
    counts = {k: len(v) for k, v in parsed.items() if isinstance(v, (list, dict))}
    print("thermald parses it: %s" % ", ".join(
        "%s %d" % kv for kv in sorted(counts.items())))
    return 0 if ok else 1


def cmd_name(a):
    dmi = dv.dmi_values(a.dmi)
    for f in dv.DMI_FIELDS:
        print("%-15s %-50s crc32 %d" % (f, repr(dmi[f]), dv.thd_crc32(dmi[f])))
    print(dv.firmware_path(dmi))


def restart():
    r = subprocess.run(["systemctl", "restart", "thermald"])
    print("thermald restarted" if r.returncode == 0 else
          "systemctl restart thermald failed")


def features_note():
    try:
        with open(FEATURES) as f:
            text = f.read()
    except OSError:
        return
    import re
    m = re.search(r"<DataVaultFromFileSystem>\s*(\d)\s*<", text)
    if m and m.group(1) == "0":
        print("note: %s has DataVaultFromFileSystem 0: thermald ignores the "
              "file" % FEATURES)


def thermald_call(method, *args):
    cmd = ["gdbus", "call", "--system", "--dest", "org.freedesktop.thermald",
           "--object-path", "/org/freedesktop/thermald", "--method",
           "org.freedesktop.thermald." + method] + list(args)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        sys.exit("%s failed: %s\n(needs root, thermald --dbus-enable and "
                 "DbusControl 1 in %s)" % (method, r.stderr.strip(), FEATURES))


def cmd_set_oem(a):
    thermald_call("SetOemCondition", "uint32 %d" % a.index, "int32 %d" % a.value)
    print("odvp%d simulated as %d; thermald re-evaluates the conditions "
          "within its poll interval" % (a.index, a.value))


def cmd_clear_oem(a):
    thermald_call("ClearOemConditions")
    print("OEM conditions read from the firmware again")


def cmd_install(a):
    desc, data = load(a.desc)
    path = dv.firmware_path(dv.dmi_values())
    if os.geteuid() != 0:
        sys.exit("run as root to write %s" % path)
    os.makedirs(os.path.dirname(path), exist_ok=True)
    tmp = path + ".new"
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW,
                 0o644)
    with os.fdopen(fd, "wb") as f:
        f.write(data)
    os.chown(tmp, 0, 0)
    os.chmod(tmp, 0o644)
    os.replace(tmp, path)
    print("installed %s (%d bytes)" % (path, len(data)))
    features_note()
    if a.restart:
        restart()


def cmd_uninstall(a):
    path = dv.firmware_path(dv.dmi_values())
    if not os.path.exists(path):
        print("%s: not installed" % path)
        return
    if os.geteuid() != 0:
        sys.exit("run as root to remove %s" % path)
    os.unlink(path)
    print("removed %s: thermald uses the firmware's vault again" % path)
    if a.restart:
        restart()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("export", help="vault -> JSON description")
    p.add_argument("vault", nargs="?", help="vault file (default: sysfs)")
    p.add_argument("--installed", action="store_true",
                   help="the vault installed in /lib/firmware")
    p.add_argument("-o", "--output", help="JSON file (default: stdout)")
    p.add_argument("--comment")
    p.set_defaults(fn=cmd_export)
    p = sub.add_parser("build", help="JSON description -> vault")
    p.add_argument("desc")
    p.add_argument("-o", "--output", required=True)
    p.set_defaults(fn=cmd_build)
    p = sub.add_parser("show", help="readable summary")
    p.add_argument("desc")
    p.add_argument("--trips", action="store_true", help="list trip points")
    p.set_defaults(fn=cmd_show)
    p = sub.add_parser("diff", help="items that differ")
    p.add_argument("a")
    p.add_argument("b")
    p.set_defaults(fn=cmd_diff)
    p = sub.add_parser("check", help="parse with thermald's parser")
    p.add_argument("desc")
    p.set_defaults(fn=cmd_check)
    p = sub.add_parser("name", help="the /lib/firmware file name thermald "
                       "uses on this machine")
    p.add_argument("--dmi", default="/sys/class/dmi/id")
    p.set_defaults(fn=cmd_name)
    p = sub.add_parser("set-oem", help="simulate an OEM variable (odvpN) "
                       "in the running thermald (D-Bus)")
    p.add_argument("index", type=int, help="0-5: Oem0-Oem5, 6 and up: OEM "
                   "conditions from 0x1000")
    p.add_argument("value", type=int)
    p.set_defaults(fn=cmd_set_oem)
    p = sub.add_parser("clear-oem", help="use the firmware's OEM variables "
                       "again")
    p.set_defaults(fn=cmd_clear_oem)
    p = sub.add_parser("install", help="install as this machine's vault")
    p.add_argument("desc")
    p.add_argument("--restart", action="store_true")
    p.set_defaults(fn=cmd_install)
    p = sub.add_parser("uninstall", help="remove the installed vault")
    p.add_argument("--restart", action="store_true")
    p.set_defaults(fn=cmd_uninstall)
    a = ap.parse_args()
    try:
        sys.exit(a.fn(a) or 0)
    except dv.VaultError as e:
        sys.exit("error: %s" % e)


if __name__ == "__main__":
    main()
