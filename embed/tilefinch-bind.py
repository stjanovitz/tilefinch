"""Generate C, JavaScript and TypeScript for a small fixed-record device protocol."""
import argparse
import hashlib
import json
from pathlib import Path
import re

TYPES = {"bool": ("bool", 1), "i32": ("int32_t", 4), "u32": ("uint32_t", 4),
         "f64": ("double", 8)}


def unique(pairs):
    d = dict(pairs)
    if len(d) != len(pairs):
        raise ValueError("duplicate key")
    return d


def record(obj):
    if not isinstance(obj, dict) or len(obj) > 16:
        raise ValueError("expected up to 16 fields")
    for name, kind in obj.items():
        if not re.fullmatch("[a-z][a-zA-Z0-9]{0,31}", name) or kind not in TYPES:
            raise ValueError("expected a field name and bool/i32/u32/f64")
    return obj


def ts(fields):
    return "{ " + "; ".join(k + (": boolean" if v == "bool" else ": number")
                             for k, v in fields.items()) + " }"


def codec(lines, tag, fields, read):
    # Byte copies avoid alignment, aliasing and target byte order assumptions.
    typename = "tf_" + tag
    body = " ".join(f"{TYPES[t][0]} f_{k};" for k, t in fields.items())
    n = 4 + sum(TYPES[t][1] for t in fields.values())
    lines.append("typedef struct { " + (body or "unsigned char unused;") + " } " + typename + ";")
    lines.append(f"enum {{ {typename}_size = {n} }};")
    if read:
        lines += [f"static inline bool {typename}_decode(TilefinchBridgeValue in, {typename} *out) {{",
                  f"    if (!out || !in.data || in.format != TILEFINCH_BRIDGE_BYTES || in.size != {n}) return false;",
                  "    const uint8_t *p = (const uint8_t *)in.data;",
                  "    if (memcmp(p, tf_protocol, 4)) return false;",
                  f"    {typename} value = {{0}};"]
    else:
        lines += [f"static inline bool {typename}_encode({typename} value, uint8_t p[{n}]) {{",
                  "    (void)value; memcpy(p, tf_protocol, 4);"]
    pos = 4
    for k, t in fields.items():
        width = TYPES[t][1]
        field = "value.f_" + k
        if t == "bool":
            if read:
                lines += [f"    if (p[{pos}] > 1) return false;", f"    {field} = p[{pos}] != 0;"]
            else:
                lines.append(f"    p[{pos}] = {field};")
        else:
            lines.append(f"    {{ uint{width*8}_t bits = 0;")
            if read:
                lines += [f"      for (unsigned i=0; i<{width}; ++i) bits |= (uint{width*8}_t)p[{pos}+i] << (8*i);",
                          f"      memcpy(&{field}, &bits, {width});"]
            if t == "f64":
                lines.append(f"      if (!isfinite({field})) return false;")
            if not read:
                lines += [f"      memcpy(&bits, &{field}, {width});",
                          f"      for (unsigned i=0; i<{width}; ++i) p[{pos}+i] = (uint8_t)(bits >> (8*i));"]
            lines.append("    }")
        pos += width
    if read:
        lines.append("    *out = value;")
    lines.append("    return true;\n}")


def generate(schema, folder):
    if not isinstance(schema, dict) or not schema or len(schema) > 32:
        raise ValueError("expected 1-32 services")
    spec = json.dumps(schema, separators=(",", ":"))
    token = hashlib.sha256(spec.encode()).digest()[:4]
    h = ["#pragma once", "#include <tilefinch/bridge.h>", "#include <string.h>",
         "#include <math.h>", "typedef char tf_double_width[sizeof(double)==8 ? 1 : -1];",
         "static const uint8_t tf_protocol[] = {" + ",".join(map(str, token)) + "};"]
    d = ["interface TilefinchDevice {"]
    groups = {"method": [], "event": []}
    for name, service in schema.items():
        if not re.fullmatch("[a-z][a-zA-Z0-9]{0,31}", name) or name in ("then", "constructor"):
            raise ValueError("expected a lower camelCase service name")
        if not isinstance(service, dict):
            raise ValueError("expected service object")
        if set(service) == {"request", "reply"}:
            groups["method"].append(name)
            req, reply = record(service["request"]), record(service["reply"])
            codec(h, name+"_request", req, True)
            codec(h, name+"_reply", reply, False)
            d.append(f"  {name}(value: {ts(req)}): Promise<{ts(reply)}>;")
            # Service names cannot contain underscores. Keep them in the same
            # position in every identifier, with distinct type and verb suffixes.
            h += [f"static inline bool tf_{name}_respond(TilefinchView *v, uint64_t id, tf_{name}_reply value) {{",
                  f"    uint8_t p[tf_{name}_reply_size];",
                  f"    if (!tf_{name}_reply_encode(value,p)) return false;",
                  "    TilefinchBridgeValue data = {TILEFINCH_BRIDGE_BYTES,p,sizeof p};",
                  "    return tilefinch_bridge_resolve(v,id,data);", "}"]
        elif list(service) in (["event"], ["state"]):
            groups["event"].append(name)
            mode, fields = next(iter(service.items()))
            codec(h, name+"_value", record(fields), False)
            send = "publish" if mode == "state" else "emit"
            d.append(f"  {name}(listener: (value: {ts(fields)}) => void): () => void;")
            h += [f"static inline bool tf_{name}_send(TilefinchView *v, uint64_t doc, tf_{name}_value value) {{",
                  f"    uint8_t p[tf_{name}_value_size];",
                  f"    if (!tf_{name}_value_encode(value,p)) return false;",
                  "    TilefinchBridgeValue data = {TILEFINCH_BRIDGE_BYTES,p,sizeof p};",
                  f'    return tilefinch_bridge_{send}(v,doc,"{name}",data);', "}"]
        else:
            raise ValueError(f"{name}: expected request/reply, event or state")
    h += ["static inline bool tf_device_config(TilefinchBridgeConfig *c) {",
          "    if (!tilefinch_bridge_config_init(c)) return false;"]
    for group, names in groups.items():
        if names:
            h += [f"    static const char *const {group}s[] = {{" + ",".join(map(json.dumps, names)) + "};",
                  f"    c->{group}s = {group}s; c->{group}_count = {len(names)};"]
    h += ["    return true;", "}"]
    d += ["}", "declare const Device: TilefinchDevice;", "declare var DeviceMock: TilefinchDevice;"]
    source = Path(__file__).with_name("device.js").read_text(encoding="utf-8")
    folder.mkdir(parents=True, exist_ok=True)
    for ext, text in [("h", "\n".join(h)), ("d.ts", "\n".join(d)),
                      ("js", source.replace("/*SPEC*/", spec).replace("/*TAG*/", str(list(token))))]:
        (folder / ("device." + ext)).write_text(text + "\n", encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("schema", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    try:
        if args.schema.stat().st_size > 65536:
            raise ValueError("schema exceeds 64 KiB")
        generate(json.loads(args.schema.read_text(encoding="utf-8"), object_pairs_hook=unique), args.out)
    except (OSError, ValueError, TypeError, RecursionError) as error:
        parser.error(str(error))
