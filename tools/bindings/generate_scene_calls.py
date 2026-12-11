#!/usr/bin/env python3
"""Generate the scene-call codec from spec/bindings/scene_calls.yml and the bindings metadata.

Outputs (committed, checked with --check):
- src/scene/calls/scene_calls_generated.h / .c: per-call decode, validate, apply and re-encode
- datoviz/_scene_calls.py: Python encoder tables for datoviz.scene_calls.Recorder
- web/wasm/scene_call_ids.js: call id to name table (diagnostics only)

The wire format is field encoded: every scalar takes one 8-byte little-endian slot. Nothing in
the output depends on a C struct layout, so x86-64 and wasm32 produce and accept the same bytes.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[2]
SPEC = ROOT / "spec/bindings/scene_calls.yml"
API = ROOT / "build/bindings/datoviz_api.json"
OUT_H = ROOT / "src/scene/calls/scene_calls_generated.h"
OUT_C = ROOT / "src/scene/calls/scene_calls_generated.c"
OUT_PY = ROOT / "datoviz/_scene_calls.py"
OUT_JS = ROOT / "web/wasm/scene_call_ids.js"
SCENE_H = ROOT / "src/scene/core/_scene.h"

GENERATOR_VERSION = 2
SESSION_INFO_ID = 0xFFFF0001

INT_TYPES = {
    "uint8_t": ("u", 8), "unsigned char": ("u", 8),
    "uint16_t": ("u", 16), "unsigned short": ("u", 16),
    "uint32_t": ("u", 32), "unsigned int": ("u", 32),
    "uint64_t": ("u", 64), "unsigned long": ("u", 64), "unsigned long long": ("u", 64),
    "int8_t": ("i", 8), "signed char": ("i", 8),
    "int16_t": ("i", 16), "short": ("i", 16),
    "int32_t": ("i", 32), "int": ("i", 32),
    "int64_t": ("i", 64), "long": ("i", 64), "long long": ("i", 64),
}
C_INT_NAMES = {("u", 8): "uint8_t", ("u", 16): "uint16_t", ("u", 32): "uint32_t",
               ("u", 64): "uint64_t", ("i", 8): "int8_t", ("i", 16): "int16_t",
               ("i", 32): "int32_t", ("i", 64): "int64_t"}


class GenError(Exception):
    pass


def _strip(t: str) -> str:
    for word in ("const ", "struct ", "enum "):
        t = t.replace(word, "")
    return t.strip()


class Model:
    def __init__(self, spec: dict, api: dict):
        self.spec = spec
        self.api = api
        self.functions = {f["name"]: f for f in api["functions"]}
        self.records = {r["name"]: r for r in api["records"]}
        self.enums = {e["name"]: e for e in api["enums"]}
        self.typedefs = {t["name"]: t for t in api["typedefs"]}
        self.objects = spec["objects"]
        self.object_by_ctype = {c: name for name, o in self.objects.items() for c in o["c_types"]}
        self.struct_policy = spec.get("structs", {}) or {}
        self.flag_policy = spec.get("flags", {}) or {}
        info = spec.get("session_info") or []
        self.session_fields = [str(f[0]) for f in info]
        self.session_slots = sum(4 if f[0] == "digest" else 1 for f in info)
        if self.session_fields[:1] != ["digest"] or self.session_slots < 9:
            raise ValueError("session_info must start with the digest and declare every slot")
        self.flag_masks: dict[str, int] = {}
        self.structs: dict[str, list] = {}
        self.calls = []
        for entry in spec["calls"]:
            self.calls.append(self._call(entry))
        unused = sorted(set(self.flag_policy) - set(self.flag_masks))
        if unused:
            raise GenError(f"flags entries match no sent field or argument: {unused}")
        ids = [c["id"] for c in self.calls]
        if len(ids) != len(set(ids)):
            raise GenError("duplicate call ids")
        if any(i <= 0 or i >= 0xFFFF0000 for i in ids):
            raise GenError("call ids must be in [1, 0xFFFF0000)")

    # Types ------------------------------------------------------------------------------------

    def _resolve_typedef(self, name: str) -> str:
        seen = set()
        while name in self.typedefs and name not in self.enums and name not in self.records:
            if name in seen:
                break
            seen.add(name)
            t = self.typedefs[name]["type"]
            name = _strip(t.get("canonical") or t["qualtype"])
        return name

    def scalar(self, qual: str, canonical: str | None) -> dict | None:
        q = _strip(qual)
        if q in ("_Bool", "bool"):
            return {"kind": "bool", "c": "bool"}
        if q == "float":
            return {"kind": "f32", "c": "float"}
        if q == "double":
            return {"kind": "f64", "c": "double"}
        if q in self.enums:
            return self._enum(q)
        if q in INT_TYPES:
            s, bits = INT_TYPES[q]
            return {"kind": s, "bits": bits, "c": C_INT_NAMES[(s, bits)]}
        r = self._resolve_typedef(q)
        if r in self.enums:
            e = self._enum(r)
            e["c"] = q
            return e
        if r in INT_TYPES:
            s, bits = INT_TYPES[r]
            return {"kind": s, "bits": bits, "c": q}
        c = _strip(canonical or "")
        if c in INT_TYPES:
            s, bits = INT_TYPES[c]
            return {"kind": s, "bits": bits, "c": q}
        return None

    def _enum(self, name: str) -> dict:
        values = sorted({v["value"] for v in self.enums[name]["values"]
                         if not v["name"].endswith("_COUNT")})
        return {"kind": "enum", "c": name, "enum": name, "values": values}

    def struct(self, name: str) -> list:
        if name in self.structs:
            return self.structs[name]
        rec = self.records.get(name)
        if rec is None or rec.get("opaque"):
            raise GenError(f"struct {name} has no public layout")
        policy = self.struct_policy.get(name, {}) or {}
        must_null = set(policy.get("must_be_null", []))
        fields = []
        self.structs[name] = fields  # cycle guard
        for f in rec["fields"]:
            t = f["type"]
            fname = f["name"]
            qual, canon = t["qualtype"], t.get("canonical")
            if fname == "struct_size" and _strip(qual) in ("uint32_t", "unsigned int"):
                fields.append({"name": fname, "kind": "struct_size"})
                continue
            if "array_size" in t:
                el = self.scalar(t["element_type"], None)
                if el is None:
                    raise GenError(f"{name}.{fname}: unsupported array element {t['element_type']}")
                fields.append({"name": fname, "kind": "fixed", "n": t["array_size"], "el": el})
                continue
            stripped = _strip(qual)
            if qual.endswith("*"):
                base = stripped.rstrip("*").strip()
                if base == "char":
                    fields.append({"name": fname, "kind": "string", "nullable": True,
                                   "must_be_null": fname in must_null})
                    continue
                if base in self.object_by_ctype:
                    fields.append({"name": fname, "kind": "object",
                                   "object": self.object_by_ctype[base], "nullable": True,
                                   "c": base})
                    continue
                raise GenError(f"{name}.{fname}: unsupported pointer field {qual}")
            if stripped in self.records and not self.records[stripped].get("opaque"):
                self.struct(stripped)
                fields.append({"name": fname, "kind": "struct", "struct": stripped})
                continue
            s = self.scalar(qual, canon)
            if s is None:
                raise GenError(f"{name}.{fname}: unsupported field type {qual}")
            if fname.endswith("flags"):
                s = self._flags(f"{name}.{fname}", s)
            fields.append({"name": fname, **s})
        return fields

    def _flags(self, key: str, s: dict) -> dict:
        """Attach the known-bit mask of one `*flags` field or argument (spec `flags:`)."""
        if s.get("kind") != "u":
            raise GenError(f"{key}: flags must be an unsigned integer")
        policy = self.flag_policy.get(key)
        if policy is None:
            raise GenError(f"{key}: unclassified flags; add it to the `flags:` section")
        mask = 0
        if policy == "reserved":
            mask = 0
        elif isinstance(policy, dict) and "enum" in policy:
            name = policy["enum"]
            if name not in self.enums:
                raise GenError(f"{key}: unknown flag enum {name}")
            for v in self.enums[name]["values"]:
                mask |= int(v["value"])
        else:
            raise GenError(f"{key}: flags policy must be `reserved` or {{enum: Name}}")
        if mask >= (1 << s["bits"]):
            raise GenError(f"{key}: mask does not fit u{s['bits']}")
        self.flag_masks[key] = mask
        return {**s, "mask": mask}

    def ctor(self, struct: str) -> str | None:
        for f in self.functions.values():
            if not f["parameters"] and _strip(f["result"]["qualtype"]) == struct:
                return f["name"]
        return None

    # Calls ------------------------------------------------------------------------------------

    def _call(self, entry: dict) -> dict:
        name = entry["name"]
        fn = self.functions.get(name)
        if fn is None:
            raise GenError(f"{name}: not in datoviz_api.json")
        cls = entry["class"]
        strings = set(entry.get("strings", []))
        required = set(entry.get("required", []))
        arrays = entry.get("array", {}) or {}
        sarrays = entry.get("struct_array", {}) or {}
        vdata = entry.get("visual_data", {}) or {}
        params = []
        for p in fn["parameters"]:
            t = p["type"]
            pname, qual, canon = p["name"], t["qualtype"], t.get("canonical")
            stripped = _strip(qual)
            if "(" in qual:
                raise GenError(f"{name}.{pname}: callbacks are refused")
            if qual.endswith("*"):
                base = stripped.rstrip("*").strip()
                if base in self.object_by_ctype:
                    params.append({"name": pname, "kind": "object",
                                   "object": self.object_by_ctype[base], "nullable": False,
                                   "c": base, "const": qual.startswith("const")})
                elif base == "char":
                    if pname not in strings:
                        raise GenError(f"{name}.{pname}: const char* needs a strings entry")
                    params.append({"name": pname, "kind": "string", "nullable": False})
                elif base == "void":
                    if pname not in vdata:
                        raise GenError(f"{name}.{pname}: void* needs a visual_data entry")
                    v, a, c = vdata[pname]
                    params.append({"name": pname, "kind": "visual_data", "visual": v,
                                   "attr": a, "count": c})
                elif pname in sarrays:
                    self.struct(base)
                    params.append({"name": pname, "kind": "struct_array", "struct": base,
                                   "count": sarrays[pname]})
                elif pname in arrays:
                    el = self.scalar(base, _strip(canon or "").rstrip("*").strip())
                    if el is None:
                        raise GenError(f"{name}.{pname}: unsupported array element {base}")
                    params.append({"name": pname, "kind": "array", "el": el,
                                   "count": arrays[pname]})
                elif base in self.records and not self.records[base].get("opaque"):
                    self.struct(base)
                    params.append({"name": pname, "kind": "struct_ptr", "struct": base,
                                   "nullable": pname not in required})
                else:
                    raise GenError(f"{name}.{pname}: unsupported pointer parameter {qual}")
                continue
            if stripped in self.records and not self.records[stripped].get("opaque"):
                self.struct(stripped)
                params.append({"name": pname, "kind": "struct_value", "struct": stripped})
                continue
            s = self.scalar(qual, canon)
            if s is None:
                raise GenError(f"{name}.{pname}: unsupported parameter type {qual}")
            if pname.endswith("flags"):
                s = self._flags(f"{name}.{pname}", s)
            params.append({"name": pname, **s})
        res = _strip(fn["result"]["qualtype"])
        result = {"kind": "void"}
        if cls in ("create", "get_or_create", "bind_scene"):
            base = res.rstrip("*").strip()
            if base not in self.object_by_ctype:
                raise GenError(f"{name}: {cls} must return an object, not {res}")
            result = {"kind": "object", "object": self.object_by_ctype[base], "c": base}
        elif res == "DvzResult":
            result = {"kind": "result"}
        elif res in ("_Bool", "bool"):
            result = {"kind": "bool"}
        elif res != "void":
            raise GenError(f"{name}: unsupported result {res}")
        for p in params:
            for key in ("count",):
                if key in p and p[key] not in {q["name"] for q in params}:
                    raise GenError(f"{name}.{p['name']}: unknown count argument {p[key]}")
        if cls == "bind_scene" and params:
            raise GenError(f"{name}: bind_scene takes no parameters")
        group = entry["group"]
        if group not in self.spec["groups"]:
            raise GenError(f"{name}: unknown group {group}")
        # Wire order: a count argument moves just before the first argument sized by it, so the
        # decoder knows every size when it reads a span or a struct array.
        names = [q["name"] for q in params]
        wire: list[int] = []
        for i, q in enumerate(params):
            if i in wire:
                continue
            if "count" in q:
                j = names.index(q["count"])
                if j not in wire:
                    wire.append(j)
            wire.append(i)
        return {"name": name, "id": entry["id"], "class": cls, "group": group, "wire": wire,
                "group_bit": self.spec["groups"][group]["bit"], "view": bool(entry.get("view")),
                "visual_type": entry.get("visual_type"), "params": params, "result": result,
                "signature": [(p["name"], p["type"]["qualtype"]) for p in fn["parameters"]]
                + [("return", fn["result"]["qualtype"])]}


# C generation ------------------------------------------------------------------------------------


def _obj_enum(name: str) -> str:
    return f"DVZ_SC_OBJ_{name.upper()}"


def _rd_scalar(s: dict, dst: str, label: str) -> list[str]:
    k = s["kind"]
    if k == "bool":
        return [f"if (!_sc_rd_bool(r, &{dst}, \"{label}\")) return false;"]
    if k == "f32":
        return [f"if (!_sc_rd_f32(r, &{dst}, \"{label}\")) return false;"]
    if k == "f64":
        return [f"if (!_sc_rd_f64(r, &{dst}, \"{label}\")) return false;"]
    if k == "enum":
        return [
            "{",
            "    int64_t v = 0;",
            f"    if (!_sc_rd_enum(r, _sc_enum_{s['enum']}, DVZ_SC_COUNT(_sc_enum_{s['enum']}), &v, \"{label}\")) return false;",
            f"    {dst} = ({s['c']})v;",
            "}",
        ]
    if k == "u" and "mask" in s:
        return ["{", "    uint64_t v = 0;",
                f"    if (!_sc_rd_flags(r, {s['bits']}, 0x{s['mask']:x}u, &v, \"{label}\")) return false;",
                f"    {dst} = ({s['c']})v;", "}"]
    if k == "u":
        return ["{", "    uint64_t v = 0;",
                f"    if (!_sc_rd_uint(r, {s['bits']}, &v, \"{label}\")) return false;",
                f"    {dst} = ({s['c']})v;", "}"]
    if k == "i":
        return ["{", "    int64_t v = 0;",
                f"    if (!_sc_rd_int(r, {s['bits']}, &v, \"{label}\")) return false;",
                f"    {dst} = ({s['c']})v;", "}"]
    raise GenError(f"unknown scalar {k}")


def _wr_scalar(s: dict, src: str) -> str:
    k = s["kind"]
    if k == "bool":
        return f"_sc_wr_u64(w, ({src}) ? 1u : 0u);"
    if k == "f32":
        return f"_sc_wr_f32(w, {src});"
    if k == "f64":
        return f"_sc_wr_f64(w, {src});"
    if k in ("enum", "i"):
        return f"_sc_wr_i64(w, (int64_t)({src}));"
    return f"_sc_wr_u64(w, (uint64_t)({src}));"


def _wire_fields(fields: list) -> list:
    return [f for f in fields if f["kind"] != "struct_size"]


def gen_struct_codec(m: Model, name: str) -> tuple[list[str], list[str]]:
    fields = m.struct(name)
    wire = _wire_fields(fields)
    has_size = any(f["kind"] == "struct_size" for f in fields)
    ctor = m.ctor(name)
    proto = [
        f"static bool _sc_dec_fields_{name}(DvzScReader* r, {name}* out);",
        f"static void _sc_enc_fields_{name}(DvzScWriter* w, const {name}* in);",
        f"static void _sc_default_{name}({name}* out);",
    ]
    body = []
    body.append(f"static void _sc_default_{name}({name}* out)")
    body.append("{")
    if ctor:
        body.append(f"    *out = {ctor}();")
    else:
        body.append(f"    memset(out, 0, sizeof({name}));")
    if has_size:
        body.append(f"    out->struct_size = sizeof({name});")
    body.append("}")
    body.append("")
    body.append(f"static bool _sc_dec_fields_{name}(DvzScReader* r, {name}* out)")
    body.append("{")
    body.append("    uint32_t count = 0;")
    body.append(f"    if (!_sc_rd_struct_begin(r, {len(wire)}u, &count, \"{name}\")) return false;")
    for i, f in enumerate(wire):
        label = f"{name}.{f['name']}"
        body.append(f"    if (count > {i}u)")
        body.append("    {")
        lines = _dec_field(m, f, f"out->{f['name']}", label)
        body.extend("        " + ln for ln in lines)
        body.append("    }")
    if has_size:
        body.append(f"    out->struct_size = sizeof({name});")
    body.append("    return true;")
    body.append("}")
    body.append("")
    body.append(f"static void _sc_enc_fields_{name}(DvzScWriter* w, const {name}* in)")
    body.append("{")
    body.append(f"    _sc_wr_u64(w, {len(wire)}u);")
    for f in wire:
        body.extend("    " + ln for ln in _enc_field(m, f, f"in->{f['name']}"))
    body.append("}")
    body.append("")
    return proto, body


def _dec_field(m: Model, f: dict, dst: str, label: str) -> list[str]:
    k = f["kind"]
    if k == "fixed":
        out = [f"for (uint32_t i = 0; i < {f['n']}u; i++)", "{"]
        out += ["    " + ln for ln in _rd_scalar(f["el"], f"{dst}[i]", label)]
        out.append("}")
        return out
    if k == "struct":
        return [f"if (!_sc_dec_fields_{f['struct']}(r, &{dst})) return false;"]
    if k == "string":
        nn = "true" if f.get("must_be_null") else "false"
        return [f"if (!_sc_rd_string(r, &{dst}, true, {nn}, \"{label}\")) return false;"]
    if k == "object":
        return [
            "{",
            "    uint64_t id = 0;",
            "    void* ptr = NULL;",
            f"    if (!_sc_rd_object(r, {_obj_enum(f['object'])}, true, &id, &ptr, \"{label}\")) return false;",
            f"    {dst} = ({f['c']}*)ptr;",
            "}",
        ]
    return _rd_scalar(f, dst, label)


def _enc_field(m: Model, f: dict, src: str) -> list[str]:
    k = f["kind"]
    if k == "fixed":
        return [f"for (uint32_t i = 0; i < {f['n']}u; i++)", f"    {_wr_scalar(f['el'], src + '[i]')}"]
    if k == "struct":
        return [f"_sc_enc_fields_{f['struct']}(w, &{src});"]
    if k == "string":
        return [f"_sc_wr_string(w, {src});"]
    if k == "object":
        return [f"_sc_wr_object(w, {src});"]
    return [_wr_scalar(f, src)]


def gen_call(m: Model, c: dict) -> list[str]:
    n = c["name"]
    out = [f"static bool _sc_call_{n}(DvzScReader* r)", "{"]
    decl = []
    dec = []
    enc = []
    args = []
    free_lines = []
    params = c["params"]
    by_name = {p["name"]: p for p in params}
    if c["class"] in ("create", "get_or_create", "bind_scene"):
        obj = c["result"]["object"]
        vt = c["visual_type"] or "0"
        mode = {"create": "DVZ_SC_CREATE_NEW", "get_or_create": "DVZ_SC_CREATE_OR_EXISTING",
                "bind_scene": "DVZ_SC_CREATE_SCENE"}[c["class"]]
        decl.append("uint64_t created_id = 0;")
        dec.append(f"if (!_sc_rd_created(r, {_obj_enum(obj)}, (uint32_t)({vt}), {mode}, &created_id)) return false;")
        enc.append("_sc_wr_u64(w, created_id);")
    for p in [params[i] for i in c["wire"]]:
        pn = p["name"]
        k = p["kind"]
        label = f"{n}.{pn}"
        if k == "object":
            decl.append(f"{p['c']}* a_{pn} = NULL;")
            decl.append(f"uint64_t a_{pn}_id = 0;")
            dec.append("{")
            dec.append("    void* ptr = NULL;")
            dec.append(f"    if (!_sc_rd_object(r, {_obj_enum(p['object'])}, false, &a_{pn}_id, &ptr, \"{label}\")) return false;")
            dec.append(f"    a_{pn} = ({p['c']}*)ptr;")
            dec.append("}")
            enc.append(f"_sc_wr_u64(w, a_{pn}_id);")
            args.append(f"a_{pn}")
        elif k == "string":
            decl.append(f"const char* a_{pn} = NULL;")
            dec.append(f"if (!_sc_rd_string(r, &a_{pn}, false, false, \"{label}\")) return false;")
            enc.append(f"_sc_wr_string(w, a_{pn});")
            args.append(f"a_{pn}")
        elif k == "visual_data":
            decl.append(f"const void* a_{pn} = NULL;")
            decl.append(f"uint64_t a_{pn}_size = 0;")
            dec.append("{")
            dec.append("    uint64_t expected = 0;")
            dec.append(f"    if (!_sc_visual_data_size(r, a_{p['visual']}_id, a_{p['attr']}, (uint64_t)a_{p['count']}, &expected, \"{label}\")) return false;")
            dec.append(f"    if (!_sc_rd_span(r, expected, &a_{pn}, &a_{pn}_size, \"{label}\")) return false;")
            dec.append("}")
            enc.append(f"_sc_wr_span(w, a_{pn}, a_{pn}_size);")
            args.append(f"a_{pn}")
        elif k == "array":
            el = p["el"]
            size = {"u": el.get("bits", 32) // 8, "i": el.get("bits", 32) // 8, "f32": 4,
                    "f64": 8, "enum": 4, "bool": 1}[el["kind"]]
            decl.append(f"const {el['c']}* a_{pn} = NULL;")
            decl.append(f"uint64_t a_{pn}_size = 0;")
            dec.append("{")
            dec.append("    uint64_t expected = 0;")
            dec.append(f"    if (!_sc_mul_size(r, (uint64_t)a_{p['count']}, {size}u, &expected, \"{label}\")) return false;")
            dec.append("    const void* span = NULL;")
            dec.append(f"    if (!_sc_rd_span(r, expected, &span, &a_{pn}_size, \"{label}\")) return false;")
            dec.append(f"    a_{pn} = (const {el['c']}*)span;")
            dec.append("}")
            enc.append(f"_sc_wr_span(w, a_{pn}, a_{pn}_size);")
            args.append(f"a_{pn}")
        elif k == "struct_array":
            s = p["struct"]
            decl.append(f"{s}* a_{pn} = NULL;")
            dec.append("{")
            dec.append(f"    const uint64_t count = (uint64_t)a_{p['count']};")
            dec.append(f"    if (!_sc_check_array_count(r, count, \"{label}\")) return false;")
            dec.append("    if (count > 0)")
            dec.append("    {")
            dec.append(f"        a_{pn} = ({s}*)_sc_scratch(r, count * sizeof({s}));")
            dec.append(f"        if (a_{pn} == NULL) return _sc_fail(r, \"{label}: out of scratch memory\");")
            dec.append("        for (uint64_t i = 0; i < count; i++)")
            dec.append("        {")
            dec.append(f"            _sc_default_{s}(&a_{pn}[i]);")
            dec.append(f"            if (!_sc_dec_fields_{s}(r, &a_{pn}[i])) return false;")
            dec.append("        }")
            dec.append("    }")
            dec.append("}")
            enc.append(f"for (uint64_t i = 0; i < (uint64_t)a_{p['count']}; i++)")
            enc.append(f"    _sc_enc_fields_{s}(w, &a_{pn}[i]);")
            args.append(f"a_{pn}")
        elif k == "struct_ptr":
            s = p["struct"]
            decl.append(f"{s} a_{pn}_value;")
            decl.append(f"_sc_default_{s}(&a_{pn}_value);")
            decl.append(f"bool a_{pn}_present = false;")
            nullable = "true" if p["nullable"] else "false"
            dec.append(f"if (!_sc_rd_presence(r, {nullable}, &a_{pn}_present, \"{label}\")) return false;")
            dec.append(f"if (a_{pn}_present && !_sc_dec_fields_{s}(r, &a_{pn}_value)) return false;")
            enc.append(f"_sc_wr_u64(w, a_{pn}_present ? 1u : 0u);")
            enc.append(f"if (a_{pn}_present) _sc_enc_fields_{s}(w, &a_{pn}_value);")
            args.append(f"a_{pn}_present ? &a_{pn}_value : NULL")
        elif k == "struct_value":
            s = p["struct"]
            decl.append(f"{s} a_{pn};")
            decl.append(f"_sc_default_{s}(&a_{pn});")
            dec.append(f"if (!_sc_dec_fields_{s}(r, &a_{pn})) return false;")
            enc.append(f"_sc_enc_fields_{s}(w, &a_{pn});")
            args.append(f"a_{pn}")
        else:
            decl.append(f"{p['c']} a_{pn} = ({p['c']})0;")
            dec.extend(_rd_scalar(p, f"a_{pn}", label))
            enc.append(_wr_scalar(p, f"a_{pn}"))
            args.append(f"a_{pn}")
    args = [args[c["wire"].index(i)] for i in range(len(params))]
    out += ["    " + ln for ln in decl]
    out += ["    " + ln for ln in dec]
    out.append("    if (!_sc_rd_end(r, \"%s\")) return false;" % n)
    out.append("    if (r->mode == DVZ_SC_MODE_REENCODE)")
    out.append("    {")
    out.append("        DvzScWriter* w = r->writer;")
    out.append(f"        _sc_wr_record_begin(w, {c['id']}u);")
    out += ["        " + ln for ln in enc]
    out.append("        _sc_wr_record_end(w);")
    out.append("        return true;")
    out.append("    }")
    if c["class"] == "destroy":
        obj_param = next(p for p in params if p["kind"] == "object")
        out.append("    if (r->mode == DVZ_SC_MODE_VALIDATE)")
        out.append(f"        return _sc_mark_destroyed(r, a_{obj_param['name']}_id);")
    out.append("    if (r->mode != DVZ_SC_MODE_APPLY)")
    out.append("        return true;")
    call = f"{n}({', '.join(args)})"
    res = c["result"]["kind"]
    if c["class"] == "bind_scene":
        out.append("    return _sc_bind_scene(r, created_id);")
    elif res == "object":
        out.append(f"    void* result = (void*){call};")
        vt = c["visual_type"] or "0"
        out.append(f"    return _sc_bind_created(r, created_id, {_obj_enum(c['result']['object'])}, (uint32_t)({vt}), result, \"{n}\");")
    elif res == "result":
        out.append(f"    return _sc_check_call(r, {call} == DVZ_OK, \"{n}\");")
    elif res == "bool":
        out.append(f"    return _sc_check_call(r, {call}, \"{n}\");")
    else:
        out.append(f"    {call};")
        if c["class"] == "destroy":
            obj_param = next(p for p in params if p["kind"] == "object")
            out.append(f"    return _sc_mark_destroyed(r, a_{obj_param['name']}_id);")
        else:
            out.append("    return true;")
    if c["class"] == "destroy" and res != "void":
        raise GenError(f"{n}: destroy calls must return void")
    out.append("}")
    out.append("")
    # Validation-time destroy bookkeeping is handled by _sc_rd_end via the call class table.
    del by_name, free_lines
    return out


def schema_digest(spec_bytes: bytes, m: Model) -> bytes:
    h = hashlib.sha256()
    h.update(spec_bytes)
    h.update(f"generator={GENERATOR_VERSION}".encode())
    # Bind the digest to the exact signatures and struct layouts on the wire.
    h.update(json.dumps([[c["signature"], c["wire"]] for c in m.calls], sort_keys=True).encode())
    h.update(json.dumps({k: m.structs[k] for k in sorted(m.structs)}, sort_keys=True,
                        default=str).encode())
    # Known-bit masks of every flags field and argument (struct fields also carry them above).
    h.update(json.dumps(m.flag_masks, sort_keys=True).encode())
    return h.digest()


def gen_c(m: Model, digest: bytes) -> tuple[str, str]:
    hdr = [
        "/* Generated by tools/bindings/generate_scene_calls.py from spec/bindings/scene_calls.yml. */",
        "/* Do not edit. */",
        "",
        "#ifndef DVZ_HEADER_SCENE_CALLS_GENERATED",
        "#define DVZ_HEADER_SCENE_CALLS_GENERATED",
        "",
        "#include <stdbool.h>",
        "#include <stdint.h>",
        "",
        "#include \"calls_internal.h\"",
        "",
        f"#define DVZ_SC_GENERATOR_VERSION {GENERATOR_VERSION}",
        f"#define DVZ_SC_SESSION_INFO_ID 0x{SESSION_INFO_ID:08X}u",
        f"#define DVZ_SC_SESSION_SLOTS {m.session_slots}",
        f"#define DVZ_SC_CALL_COUNT {len(m.calls)}",
        "",
        "extern const uint8_t _dvz_sc_schema_digest[32];",
        "",
        "/* Static information about one allow-listed call. */",
        "typedef struct DvzScCallInfo",
        "{",
        "    uint32_t id;",
        "    const char* name;",
        "    DvzScCallClass call_class;",
        "    uint32_t group_bit;",
        "    bool view;",
        "} DvzScCallInfo;",
        "",
        "const DvzScCallInfo* _sc_call_info(uint32_t call_id);",
        "bool _sc_dispatch(DvzScReader* r, uint32_t call_id);",
        "bool _sc_encode_panel_set_domain(DvzScWriter* w, uint64_t panel_id, uint32_t dim, double min, double max);",
        "",
        "#endif",
        "",
    ]
    src = [
        "/* Generated by tools/bindings/generate_scene_calls.py from spec/bindings/scene_calls.yml. */",
        "/* Do not edit. */",
        "",
        "#include <string.h>",
        "",
        "#include \"datoviz/scene.h\"",
        "#include \"datoviz/scene/interaction.h\"",
        "#include \"core/_scene.h\"",
        "#include \"scene_calls_generated.h\"",
        "",
        "// NOLINTBEGIN",
        "",
        *[f"_Static_assert({_obj_enum(k)} == {v['code']}, \"scene-call object code {k}\");" for k, v in m.objects.items()],
        "",
        "const uint8_t _dvz_sc_schema_digest[32] = {" + ", ".join(f"0x{b:02x}" for b in digest) + "};",
        "",
    ]
    enums_used = set()
    for c in m.calls:
        for p in c["params"]:
            if p["kind"] == "enum":
                enums_used.add(p["enum"])
            if p["kind"] == "array" and p["el"]["kind"] == "enum":
                enums_used.add(p["el"]["enum"])
    for s, fields in m.structs.items():
        for f in fields:
            if f["kind"] == "enum":
                enums_used.add(f["enum"])
            if f["kind"] == "fixed" and f["el"]["kind"] == "enum":
                enums_used.add(f["el"]["enum"])
    for e in sorted(enums_used):
        vals = m._enum(e)["values"]
        src.append(f"static const int64_t _sc_enum_{e}[] = {{{', '.join(str(v) for v in vals)}}};")
    src.append("")
    protos, bodies = [], []
    for s in sorted(m.structs):
        p, b = gen_struct_codec(m, s)
        protos += p
        bodies += b
    src += protos + [""] + bodies
    for c in m.calls:
        src += gen_call(m, c)
    src.append("static const DvzScCallInfo _sc_calls[] = {")
    cls_enum = {"create": "DVZ_SC_CLASS_CREATE", "get_or_create": "DVZ_SC_CLASS_GET_OR_CREATE",
                "bind_scene": "DVZ_SC_CLASS_BIND_SCENE", "setter": "DVZ_SC_CLASS_SETTER",
                "data": "DVZ_SC_CLASS_DATA", "destroy": "DVZ_SC_CLASS_DESTROY"}
    for c in sorted(m.calls, key=lambda c: c["id"]):
        src.append(f"    {{{c['id']}u, \"{c['name']}\", {cls_enum[c['class']]}, {c['group_bit']}u, {'true' if c['view'] else 'false'}}},")
    src.append("};")
    src.append("")
    src.append("const DvzScCallInfo* _sc_call_info(uint32_t call_id)")
    src.append("{")
    src.append("    for (uint32_t i = 0; i < DVZ_SC_COUNT(_sc_calls); i++)")
    src.append("        if (_sc_calls[i].id == call_id)")
    src.append("            return &_sc_calls[i];")
    src.append("    return NULL;")
    src.append("}")
    src.append("")
    src.append("bool _sc_dispatch(DvzScReader* r, uint32_t call_id)")
    src.append("{")
    src.append("    switch (call_id)")
    src.append("    {")
    for c in sorted(m.calls, key=lambda c: c["id"]):
        src.append(f"    case {c['id']}u:")
        src.append(f"        return _sc_call_{c['name']}(r);")
    src.append("    default:")
    src.append("        return _sc_fail(r, \"unknown scene call id\");")
    src.append("    }")
    src.append("}")
    src.append("")
    dom = next(c for c in m.calls if c["name"] == "dvz_panel_set_domain")
    src.append("bool _sc_encode_panel_set_domain(DvzScWriter* w, uint64_t panel_id, uint32_t dim, double min, double max)")
    src.append("{")
    src.append(f"    _sc_wr_record_begin(w, {dom['id']}u);")
    src.append("    _sc_wr_u64(w, panel_id);")
    src.append("    _sc_wr_i64(w, (int64_t)dim);")
    src.append("    _sc_wr_f64(w, min);")
    src.append("    _sc_wr_f64(w, max);")
    src.append("    _sc_wr_record_end(w);")
    src.append("    return !w->failed;")
    src.append("}")
    src.append("")
    src.append("// NOLINTEND")
    src.append("")
    return "\n".join(hdr), "\n".join(src)


# Python and JavaScript --------------------------------------------------------------------------


def _py_scalar(s: dict) -> tuple:
    k = s["kind"]
    if k == "enum":
        return ("enum", tuple(s["values"]))
    if k == "u" and "mask" in s:
        return ("flags", s["bits"], s["mask"])
    if k in ("u", "i"):
        return (k, s["bits"])
    return (k,)


def _py_field(f: dict) -> tuple:
    k = f["kind"]
    if k == "fixed":
        return (f["name"], "fixed", f["n"], _py_scalar(f["el"]))
    if k == "struct":
        return (f["name"], "struct", f["struct"])
    if k == "string":
        return (f["name"], "string", bool(f.get("must_be_null")))
    if k == "object":
        return (f["name"], "object", f["object"])
    if k == "struct_size":
        return (f["name"], "struct_size")
    return (f["name"], "scalar", _py_scalar(f))


def _py_param(p: dict) -> tuple:
    k = p["kind"]
    if k == "object":
        return (p["name"], "object", p["object"])
    if k == "string":
        return (p["name"], "string")
    if k == "visual_data":
        return (p["name"], "visual_data", p["visual"], p["attr"], p["count"])
    if k == "array":
        el = p["el"]
        size = {"u": el.get("bits", 32) // 8, "i": el.get("bits", 32) // 8, "f32": 4, "f64": 8,
                "enum": 4, "bool": 1}[el["kind"]]
        return (p["name"], "array", p["count"], size)
    if k == "struct_array":
        return (p["name"], "struct_array", p["struct"], p["count"])
    if k == "struct_ptr":
        return (p["name"], "struct_ptr", p["struct"], p["nullable"])
    if k == "struct_value":
        return (p["name"], "struct_value", p["struct"])
    return (p["name"], "scalar", _py_scalar(p))


def _visual_type_values() -> dict:
    text = SCENE_H.read_text()
    return {k: int(v) for k, v in re.findall(r"(DVZ_VISUAL_TYPE_[A-Z0-9_]+)\s*=\s*(\d+)", text)}


def gen_py(m: Model, digest: bytes) -> str:
    vt = _visual_type_values()
    for c in m.calls:
        if c["visual_type"] and c["visual_type"] not in vt:
            raise GenError(f"{c['name']}: unknown visual type {c['visual_type']}")
    calls = {c["name"]: {"id": c["id"], "class": c["class"], "group": c["group"],
                         "subtype": vt.get(c["visual_type"] or "", 0),
                         "returns": c["result"]["kind"],
                         "view": c["view"], "result": c["result"].get("object"),
                         "params": [_py_param(p) for p in c["params"]],
                         "wire": c["wire"]} for c in m.calls}
    structs = {s: [_py_field(f) for f in fs] for s, fs in sorted(m.structs.items())}
    lines = [
        '"""Generated by tools/bindings/generate_scene_calls.py. Do not edit."""',
        "",
        "# fmt: off",
        f"SCHEMA = {m.spec['schema']!r}",
        f"GENERATOR_VERSION = {GENERATOR_VERSION}",
        f"SCHEMA_DIGEST = bytes.fromhex({digest.hex()!r})",
        f"SESSION_INFO_ID = 0x{SESSION_INFO_ID:08X}",
        f"SESSION_INFO_FIELDS = {tuple(m.session_fields)!r}",
        f"SESSION_INFO_SLOTS = {m.session_slots}",
        f"OBJECTS = {json.dumps({k: v['code'] for k, v in m.objects.items()})}",
        f"GROUPS = {json.dumps({k: v['bit'] for k, v in m.spec['groups'].items()})}",
        f"CAPABILITIES = {json.dumps({k: v['capability'] for k, v in m.spec['groups'].items()})}",
        f"LIMITS = {json.dumps(m.spec['limits'])}",
        f"FLAG_MASKS = {json.dumps(m.flag_masks, sort_keys=True)}",
        f"PURE = frozenset({sorted(m.spec['pure'])!r})",
        f"LOCAL_QUERY = frozenset({sorted(m.spec['local_query'])!r})",
        f"LIFECYCLE = frozenset({sorted(m.spec['lifecycle'])!r})",
        f"HOST_PREFIXES = {tuple(m.spec['host_prefixes'])!r}",
        f"CALLS = {calls!r}",
        f"STRUCTS = {structs!r}",
        "# fmt: on",
        "",
    ]
    return "\n".join(lines)


def gen_js(m: Model, digest: bytes) -> str:
    rows = ",\n".join(f"  {c['id']}: {json.dumps(c['name'])}" for c in sorted(m.calls, key=lambda c: c["id"]))
    return (
        "// Generated by tools/bindings/generate_scene_calls.py. Do not edit.\n"
        "// Scene-call id table, used for diagnostics only: the page never decodes call bodies.\n\n"
        f"export const DVZ_SCENE_CALLS_SCHEMA = {json.dumps(m.spec['schema'])};\n"
        f"export const DVZ_SCENE_CALLS_SCHEMA_DIGEST = {json.dumps(digest.hex())};\n"
        f"export const DVZ_SCENE_CALLS_GENERATOR_VERSION = {GENERATOR_VERSION};\n"
        f"export const DVZ_SCENE_CALLS_SESSION_INFO_SLOTS = {m.session_slots};\n"
        f"export const DVZ_SCENE_CALLS_GROUPS = Object.freeze({json.dumps({v['capability']: v['bit'] for v in m.spec['groups'].values()})});\n"
        f"export const DVZ_SCENE_CALL_NAMES = Object.freeze({{\n{rows},\n  {SESSION_INFO_ID}: \"SessionInfo\",\n}});\n"
    )


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--check", action="store_true", help="fail when generated files are stale")
    ap.add_argument("--trace", nargs="*", default=[],
                    help="JSON call-count traces whose dvz_* names must all be classified")
    args = ap.parse_args()
    spec_bytes = SPEC.read_bytes()
    spec = yaml.safe_load(spec_bytes)
    api = json.loads(API.read_text())
    try:
        m = Model(spec, api)
        for name in spec["pure"] + spec["local_query"] + spec["lifecycle"]:
            if name not in m.functions:
                raise GenError(f"{name}: listed but not in datoviz_api.json")
        digest = schema_digest(spec_bytes, m)
        h, c = gen_c(m, digest)
        outputs = {OUT_H: h, OUT_C: c, OUT_PY: gen_py(m, digest), OUT_JS: gen_js(m, digest)}
    except GenError as exc:
        print(f"scene calls: {exc}", file=sys.stderr)
        return 1
    known = {c["name"] for c in m.calls} | set(spec["pure"]) | set(spec["local_query"]) | set(spec["lifecycle"])
    for trace in args.trace:
        names = set(json.loads(Path(trace).read_text()))
        missing = sorted(n for n in names - known)
        if missing:
            print(f"scene calls: {trace}: unclassified {missing}", file=sys.stderr)
            return 1
    stale = []
    for path, text in outputs.items():
        if args.check:
            if not path.exists() or path.read_text() != text:
                stale.append(str(path.relative_to(ROOT)))
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
    if stale:
        print("scene calls: stale generated files (run tools/bindings/generate_scene_calls.py): "
              + ", ".join(stale), file=sys.stderr)
        return 1
    print(f"scene calls: {len(m.calls)} calls, {len(m.structs)} structs, digest {digest.hex()[:16]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
