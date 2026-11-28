"""Read, describe and write Intel DTT data vaults (GDDV) as JSON.

A data vault holds key/value items, e.g. "/shared/tables/psvt/open". The
tables thermald uses are decoded into editable JSON (PSVT, ITMT, APCT,
APAT, APPC, PPCC, VSCT, VSPT, IDSP, trip points, _TRT); every other item
is kept as raw bytes. Each item is checked when it is read: if encoding
its decoded form doesn't give the same bytes, it stays raw. So
describe() followed by build() gives back every item unchanged, and
editing one table changes only that table.

    import dtt_vault
    desc = dtt_vault.describe(open("vault.bin", "rb").read())
    ...edit desc["items"]...
    open("new.bin", "wb").write(dtt_vault.build(desc))

The vault written is an uncompressed version 1 vault with all items in
the order read, which thermald reads like the original (version 2
vaults, compressed or with nested segments, are flattened).

Units in the JSON: temperatures in degrees C (one decimal: thermald
stores deci-Kelvin), power in mW, PSVT sample periods in 0.1 s, PPCC
time windows in ms. A PSVT limit is "MAX", "MIN", a number (mW), or a
string holding the number, as the vault stored it. A value stored with
another type than number or string (e.g. zero padding where thermald
skips a field) appears as {"type": T, "value": V}.
"""

import base64
import lzma
import struct
import uuid

FORMAT = "thermald-dtt-vault/1"

SIGNATURE = 0x1FE5
ITEM_SIGNATURE = 0xA0D8
COMPRESSED = 0x40000000
V1_HEADER = struct.pack("<HHII", SIGNATURE, 12, 0x01000000, 0)

T_U64 = 4
T_STR = 8

# enum adaptive_condition (src/thd_gddv.h), index = condition ID
CONDITIONS = [
    "Invalid", "Default", "Orientation", "Proximity", "Motion", "Dock",
    "Workload", "Cooling_mode", "Power_source", "Aggregate_power_percentage",
    "Lid_state", "Platform_type", "Platform_SKU", "Utilisation", "TDP",
    "Duty_cycle", "Power", "Temperature", "Display_orientation", "Oem0",
    "Oem1", "Oem2", "Oem3", "Oem4", "Oem5", "PMAX", "PSRC", "ARTG", "CTYP",
    "PROP", "Unk1", "Unk2", "Battery_state", "Battery_rate",
    "Battery_remaining", "Battery_voltage", "PBSS", "Battery_cycles",
    "Battery_last_full", "Power_personality", "Battery_design_capacity",
    "Screen_state", "AVOL", "ACUR", "AP01", "AP02", "AP10", "Time",
    "Temperature_without_hysteresis", "Mixed_reality", "User_presence",
    "RBHF", "VBNL", "CMPP", "Battery_percentage", "Battery_count",
    "Power_slider", "OS_Type"]
COMPARISONS = {1: "EQUAL", 2: "LESSER_OR_EQUAL", 3: "GREATER_OR_EQUAL",
               4: "NOT_EQUAL"}
OPERATIONS = {1: "AND", 2: "FOR"}


class VaultError(Exception):
    pass


def name_of(table, value):
    if isinstance(table, list):
        return table[value] if 0 < value < len(table) else value
    return table.get(value, value)


def value_of(table, name):
    if isinstance(name, int):
        return name
    if isinstance(table, list):
        if name in table:
            return table.index(name)
    else:
        for k, v in table.items():
            if v == name:
                return k
    raise VaultError("unknown name %r" % name)


def dk_to_c(dk):
    return round((dk - 2732) / 10, 1)


def c_to_dk(c):
    return int(round(c * 10)) + 2732


# Container: header, segments, items


def read_items(data):
    """All key/value items of a vault, in the order thermald reads them:
    a list of dicts (key, key_flags, value_type, value)."""
    items, segments = [], []
    _read_segment(data, items, segments, 0)
    return items, segments


def _read_segment(buf, items, segments, depth):
    if depth > 30:
        raise VaultError("too many nested segments")
    if len(buf) < 12:
        raise VaultError("truncated header")
    sig, hsize, version, flags = struct.unpack_from("<HHII", buf)
    if sig != SIGNATURE:
        raise VaultError("bad signature 0x%04x" % sig)
    major = version >> 24
    if major not in (1, 2) or hsize < 12 or hsize > len(buf):
        raise VaultError("unsupported header (version %08x)" % version)
    seg = {"version": major}
    if major == 2 and hsize >= 12 + 32 + 64:
        seg["segment"] = buf[12:44].split(b"\0")[0].decode("latin-1")
        seg["comment"] = buf[44:108].split(b"\0")[0].decode("latin-1")
    if major == 2 and flags & COMPRESSED:
        seg["compressed"] = True
        segments.append(seg)
        payload = lzma.decompress(buf[hsize:], format=lzma.FORMAT_ALONE)
        header = bytearray(buf[:hsize])
        struct.pack_into("<I", header, 8, flags & ~COMPRESSED)
        _read_segment(bytes(header) + payload, items, segments, depth + 1)
        return len(buf)
    segments.append(seg)
    offset = hsize
    # As cthd_gddv::parse_gddv(): stop when no more than a header is left
    while offset + hsize < len(buf):
        if major == 2:
            sig = struct.unpack_from("<H", buf, offset)[0]
            if sig == SIGNATURE:
                offset += _read_segment(buf[offset:], items, segments,
                                        depth + 1)
                continue
            if sig != ITEM_SIGNATURE:
                raise VaultError("unknown item signature 0x%04x" % sig)
            offset += 2
        offset = _read_item(buf, offset, items)
    return offset


def _read_item(buf, offset, items):
    flags, klen = struct.unpack_from("<II", buf, offset)
    offset += 8
    key = buf[offset:offset + klen]
    offset += klen
    vtype, vlen = struct.unpack_from("<II", buf, offset)
    offset += 8
    value = buf[offset:offset + vlen]
    if len(value) != vlen:
        raise VaultError("truncated item")
    offset += vlen
    items.append({"key": key, "key_flags": flags, "value_type": vtype,
                  "value": value})
    return offset


def write_items(items):
    out = bytearray(V1_HEADER)
    for it in items:
        out += struct.pack("<II", it["key_flags"], len(it["key"])) + it["key"]
        out += struct.pack("<II", it["value_type"], len(it["value"]))
        out += it["value"]
    return bytes(out)


# Typed value streams: (4, u64) and (8, NUL terminated string)


def tokens(buf):
    out, off = [], 0
    while off < len(buf):
        if off + 12 > len(buf):
            raise VaultError("truncated token")
        t, v = struct.unpack_from("<IQ", buf, off)
        off += 12
        if t == T_U64:
            out.append(v)
        elif t == T_STR:
            raw = buf[off:off + v]
            if len(raw) != v or not raw.endswith(b"\0") or b"\0" in raw[:-1]:
                raise VaultError("string not representable")
            out.append(raw[:-1].decode("latin-1"))
            off += v
        else:
            # e.g. 12 zero bytes where thermald skips a value: keep as is
            out.append({"type": t, "value": v})
    return out


def untokens(values):
    out = bytearray()
    for v in values:
        if isinstance(v, str):
            raw = v.encode("latin-1") + b"\0"
            out += struct.pack("<IQ", T_STR, len(raw)) + raw
        elif isinstance(v, int) and not isinstance(v, bool):
            out += struct.pack("<IQ", T_U64, v)
        elif isinstance(v, dict) and set(v) == {"type", "value"}:
            out += struct.pack("<IQ", v["type"], v["value"])
        else:
            raise VaultError("bad value %r" % (v,))
    return bytes(out)


def need(cond, what):
    if not cond:
        raise VaultError(what)


# Tables


def dec_psvt(b):
    t = tokens(b)
    need(t and isinstance(t[0], int), "psvt version")
    entries, rest = [], t[1:]
    need(len(rest) % 12 == 0, "psvt length")
    for i in range(0, len(rest), 12):
        (src, dst, prio, period, temp, domain, knob, limit, step, lc, uc,
         reserved) = rest[i:i + 12]
        need(isinstance(src, str) and isinstance(dst, str), "psvt names")
        e = {"source": src, "target": dst, "priority": prio,
             "sample_period": period, "temperature_c": dk_to_c(temp),
             "domain": domain, "control_knob": knob, "limit": limit,
             "step_size": step, "limit_coeff": lc, "unlimit_coeff": uc}
        if reserved:
            e["reserved"] = reserved
        entries.append(e)
    return {"version": t[0], "entries": entries}


def enc_psvt(d):
    v = [d["version"]]
    for e in d["entries"]:
        v += [e["source"], e["target"], e["priority"], e["sample_period"],
              c_to_dk(e["temperature_c"]), e["domain"], e["control_knob"],
              e["limit"], e["step_size"], e["limit_coeff"],
              e["unlimit_coeff"], e.get("reserved", 0)]
    return untokens(v)


def dec_apct(b):
    t = tokens(b)
    need(t and t[0] in (1, 2), "apct version")
    version, off, sets = t[0], 1, []
    while off < len(t):
        target = t[off]
        off += 1
        conds = []
        if version == 2:
            count = t[off]
            off += 1
            need(count <= 128, "apct count")
            n = count
        else:
            n = 10
        for i in range(n):
            if version == 2:
                cid, dev, dom, cmp_, arg = t[off:off + 5]
                need(isinstance(dev, str), "apct device")
                off += 5
                c = {"condition": name_of(CONDITIONS, cid), "device": dev,
                     "domain": dom, "comparison": name_of(COMPARISONS, cmp_),
                     "argument": arg}
            else:
                cid, cmp_, arg = t[off:off + 3]
                off += 3
                c = {"condition": name_of(CONDITIONS, cid),
                     "comparison": name_of(COMPARISONS, cmp_),
                     "argument": arg}
            if i < n - 1:
                c["operation"] = name_of(OPERATIONS, t[off])
                off += 1
            conds.append(c)
        need(off <= len(t), "apct length")
        sets.append({"target": target, "conditions": conds})
    return {"version": version, "sets": sets}


def enc_apct(d):
    v = [d["version"]]
    for s in d["sets"]:
        conds = s["conditions"]
        v.append(s["target"])
        if d["version"] == 2:
            v.append(len(conds))
        else:
            need(len(conds) == 10, "APCT version 1 has 10 conditions per set")
        for i, c in enumerate(conds):
            if c.get("operation") == "FOR":
                # thermald reads the Time condition after FOR and then one
                # more operation: the timer can't end the set
                need(i + 2 < len(conds), "target %s: a FOR timer must be "
                     "followed by a Time condition and one more condition"
                     % s["target"])
            v.append(value_of(CONDITIONS, c["condition"]))
            if d["version"] == 2:
                v += [c["device"], c.get("domain", 0)]
            v += [value_of(COMPARISONS, c["comparison"]), c["argument"]]
            if i < len(conds) - 1:
                v.append(value_of(OPERATIONS, c.get("operation", "AND")))
    return untokens(v)


def dec_apat(b):
    t = tokens(b)
    need(t and t[0] == 2 and (len(t) - 1) % 6 == 0, "apat")
    keys = ("target_id", "name", "participant", "domain", "code", "argument")
    return {"version": 2, "entries": [dict(zip(keys, t[i:i + 6]))
                                      for i in range(1, len(t), 6)]}


def enc_apat(d):
    v = [d["version"]]
    for e in d["entries"]:
        v += [e["target_id"], e["name"], e["participant"], e["domain"],
              e["code"], e["argument"]]
    return untokens(v)


def dec_appc(b):
    t = tokens(b)
    need(t and (len(t) - 1) % 5 == 0, "appc")
    keys = ("condition", "name", "participant", "domain", "type")
    return {"version": t[0], "entries": [dict(zip(keys, t[i:i + 5]))
                                         for i in range(1, len(t), 5)]}


def enc_appc(d):
    v = [d["version"]]
    for e in d["entries"]:
        v += [e["condition"], e["name"], e["participant"], e["domain"],
              e["type"]]
    return untokens(v)


def dec_ppcc(b):
    t = tokens(b)
    need(t and all(isinstance(x, int) for x in t)
         and (len(t) - 1) % 6 == 0, "ppcc")
    keys = ("index", "pl_min", "pl_max", "time_window_min",
            "time_window_max", "step")
    return {"revision": t[0], "limits": [dict(zip(keys, t[i:i + 6]))
                                         for i in range(1, len(t), 6)]}


def enc_ppcc(d):
    v = [d["revision"]]
    for e in d["limits"]:
        v += [e["index"], e["pl_min"], e["pl_max"], e["time_window_min"],
              e["time_window_max"], e["step"]]
    return untokens(v)


def dec_itmt(b):
    t = tokens(b)
    need(t and t[0] in (1, 2), "itmt version")
    version, off, entries = t[0], 1, []
    extra_n = 1 if version == 1 else 4
    while off < len(t):
        target, trip, lo, hi = t[off:off + 4]
        need(isinstance(target, str) and isinstance(trip, int), "itmt entry")
        off += 4
        e = {"target": target, "trip_c": dk_to_c(trip), "pl1_min": lo,
             "pl1_max": hi}
        if off < len(t):
            e["unused"] = t[off]
            e["extra"] = t[off + 1:off + 1 + extra_n]
            need(len(e["extra"]) == extra_n, "itmt length")
            off += 1 + extra_n
        entries.append(e)
    return {"version": version, "entries": entries}


def enc_itmt(d):
    v = [d["version"]]
    for e in d["entries"]:
        v += [e["target"], c_to_dk(e["trip_c"]), e["pl1_min"], e["pl1_max"]]
        if "unused" in e:
            v += [e["unused"]] + e["extra"]
    return untokens(v)


ITMT3_ENTRY = struct.Struct("<64sQQ64s64s88s")


def cstr(raw):
    s = raw.split(b"\0")[0]
    need(raw[len(s):].strip(b"\0") == b"", "itmt3 field has data after NUL")
    return s.decode("latin-1")


def dec_itmt3(b):
    need(len(b) >= 12 and (len(b) - 12) % ITMT3_ENTRY.size == 0, "itmt3")
    reserved, revision = struct.unpack_from("<IQ", b)
    entries = []
    for off in range(12, len(b), ITMT3_ENTRY.size):
        target, temp, r1, lo, hi, r2 = ITMT3_ENTRY.unpack_from(b, off)
        e = {"target": cstr(target), "trip_c": dk_to_c(temp),
             "pl1_min": cstr(lo), "pl1_max": cstr(hi)}
        if r1:
            e["reserved_1"] = r1
        if r2.strip(b"\0"):
            e["reserved_2"] = r2.hex()
        entries.append(e)
    d = {"revision": revision, "entries": entries}
    if reserved:
        d["reserved"] = reserved
    return d


def enc_itmt3(d):
    out = struct.pack("<IQ", d.get("reserved", 0), d["revision"])
    for e in d["entries"]:
        out += ITMT3_ENTRY.pack(
            e["target"].encode("latin-1"), c_to_dk(e["trip_c"]),
            e.get("reserved_1", 0), e["pl1_min"].encode("latin-1"),
            e["pl1_max"].encode("latin-1"),
            bytes.fromhex(e.get("reserved_2", "")))
    return out


def dec_vsct(b):
    t = tokens(b)
    need(t and (len(t) - 1) % 7 == 0, "vsct")
    keys = ("target", "domain_type", "coeff_type", "coeff", "operation",
            "alpha", "trigger_point")
    return {"version": t[0], "entries": [dict(zip(keys, t[i:i + 7]))
                                         for i in range(1, len(t), 7)]}


def enc_vsct(d):
    v = [d["version"]]
    for e in d["entries"]:
        v += [e["target"], e["domain_type"], e["coeff_type"], e["coeff"],
              e["operation"], e["alpha"], e["trigger_point"]]
    return untokens(v)


def dec_vspt(b):
    t = tokens(b)
    need(t and (len(t) - 1) % 2 == 0, "vspt")
    return {"version": t[0],
            "entries": [{"temperature_c": dk_to_c(t[i]),
                         "sample_period": t[i + 1]}
                        for i in range(1, len(t), 2)]}


def enc_vspt(d):
    v = [d["version"]]
    for e in d["entries"]:
        v += [c_to_dk(e["temperature_c"]), e["sample_period"]]
    return untokens(v)


def dec_idsp(b):
    out, off = [], 0
    while off < len(b):
        typ, length = struct.unpack_from("<IQ", b, off)
        need(typ == 7 and length == 16, "idsp entry")
        out.append(str(uuid.UUID(bytes_le=bytes(b[off + 12:off + 28]))).upper())
        off += 28
    return out


def enc_idsp(d):
    return b"".join(struct.pack("<IQ", 7, 16) + uuid.UUID(u).bytes_le
                    for u in d)


def dec_trippoint(b):
    need(len(b) == 4, "trip point size")
    return {"temperature_c": dk_to_c(struct.unpack("<i", b)[0])}


def enc_trippoint(d):
    return struct.pack("<i", c_to_dk(d["temperature_c"]))


def dec_trt(b):
    t = tokens(b)
    need(len(t) % 8 == 0, "trt")
    keys = ("source", "target", "priority", "sample_rate", "reserved0",
            "reserved1", "reserved2", "reserved3")
    return [dict(zip(keys, t[i:i + 8])) for i in range(0, len(t), 8)]


def enc_trt(d):
    v = []
    for e in d:
        v += [e["source"], e["target"], e["priority"], e["sample_rate"],
              e["reserved0"], e["reserved1"], e["reserved2"], e["reserved3"]]
    return untokens(v)


TABLES = {
    "psvt": (dec_psvt, enc_psvt), "apct": (dec_apct, enc_apct),
    "apat": (dec_apat, enc_apat), "appc": (dec_appc, enc_appc),
    "ppcc": (dec_ppcc, enc_ppcc), "itmt": (dec_itmt, enc_itmt),
    "itmt3": (dec_itmt3, enc_itmt3), "vsct": (dec_vsct, enc_vsct),
    "vspt": (dec_vspt, enc_vspt), "idsp": (dec_idsp, enc_idsp),
    "trippoint": (dec_trippoint, enc_trippoint), "_trt": (dec_trt, enc_trt),
}


def table_type(key):
    """The table a key holds for thermald (cthd_gddv::parse_gddv_key)."""
    parts = key.strip("/").split("/")
    if len(parts) >= 3 and parts[0] == "participants":
        t = parts[2]
    elif len(parts) >= 3 and parts[0] == "shared":
        t = parts[2]
    else:
        return None
    if t.startswith("itmt3"):
        return "itmt3"
    return t if t in TABLES else None


# Description (JSON) <-> items


def describe_item(it):
    d = {}
    raw_key = it["key"]
    if raw_key.endswith(b"\0") and b"\0" not in raw_key[:-1]:
        d["key"] = raw_key[:-1].decode("latin-1")
    else:
        d["key_hex"] = raw_key.hex()
    if it["key_flags"]:
        d["key_flags"] = it["key_flags"]
    d["value_type"] = it["value_type"]
    t = table_type(d["key"]) if "key" in d else None
    if t:
        dec, enc = TABLES[t]
        try:
            table = dec(it["value"])
            if enc(table) == it["value"]:
                d[t] = table
                return d
        except (VaultError, struct.error, ValueError, IndexError,
                UnicodeError, lzma.LZMAError):
            pass
    d["raw"] = base64.b64encode(it["value"]).decode()
    return d


def item_of(d):
    if "key" in d:
        key = d["key"].encode("latin-1") + b"\0"
    else:
        key = bytes.fromhex(d["key_hex"])
    tables = [t for t in TABLES if t in d]
    if "raw" in d:
        need(not tables, "item %r has raw and a table" % d.get("key"))
        value = base64.b64decode(d["raw"])
    else:
        need(len(tables) == 1, "item %r needs one table or raw" % d.get("key"))
        value = TABLES[tables[0]][1](d[tables[0]])
    return {"key": key, "key_flags": d.get("key_flags", 0),
            "value_type": d.get("value_type", 0), "value": value}


def describe(data, comment=None):
    items, segments = read_items(data)
    desc = {"format": FORMAT}
    if comment:
        desc["comment"] = comment
    desc["source_segments"] = segments
    desc["items"] = [describe_item(it) for it in items]
    return desc


def build(desc):
    if desc.get("format") != FORMAT:
        raise VaultError("not a %s description" % FORMAT)
    return write_items([item_of(d) for d in desc["items"]])


# The file name thermald looks for (cthd_gddv::format_dv_filename)

FIRMWARE_DIR = "/lib/firmware/intel/dtt"
DMI_FIELDS = ("sys_vendor", "product_family", "product_name", "product_sku")


def thd_crc32(text):
    """cthd_gddv::crc32(): initial 0, no final xor, each byte xored as a
    signed char."""
    crc = 0
    for b in text.encode("utf-8", "surrogateescape"):
        crc ^= (b - 256 if b >= 128 else b) & 0xFFFFFFFF
        for _ in range(8):
            crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
    return crc


def dmi_values(root="/sys/class/dmi/id"):
    out = {}
    for f in DMI_FIELDS:
        with open("%s/%s" % (root, f), errors="surrogateescape") as fh:
            line = fh.readline()
        if not line:
            raise VaultError("%s/%s is empty: thermald can't name the "
                             "file" % (root, f))
        out[f] = line.rstrip("\n")
    return out


def firmware_path(dmi):
    return "%s/dtt_data_vault_%s.bin" % (
        FIRMWARE_DIR, "_".join(str(thd_crc32(dmi[f])) for f in DMI_FIELDS))
