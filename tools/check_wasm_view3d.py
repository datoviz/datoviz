#!/usr/bin/env python3
"""Compare the stage 3D-4 WASM wrappers with the native library.

1. Runs tools/wasm_view3d_probe.mjs on the built WASM module (or reads --report).
2. Replays every recorded op script on the native library through the generated ctypes
   bindings and compares each sampled 3D view state and 3D axes selection, the factory style,
   the return status of every style and tick call, and the emitted DRP2 frames of the style and
   tick cases.
3. Compares the wasm32 layout of the probed records with the host C layout (compiled from the
   same table, src/wasm/scene_api_layout.h) and with the generated ctypes structures.

Usage: python3 tools/check_wasm_view3d.py [--report probe.json] [--out result.json]
Set DATOVIZ_LIBRARY to choose the native library (default build/src/libdatoviz.so).
"""

from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
os.environ.setdefault("DATOVIZ_LIBRARY", str(ROOT / "build/src/libdatoviz.so"))
sys.path.insert(0, str(ROOT))

import datoviz._ctypes as dvz  # noqa: E402

# Tolerances: same float32 engine code, different libm/SIMD between x86-64 and wasm32.
STATE_ATOL = 2e-4
OUTWARD_ATOL = 1e-4
ANGLE_ATOL_DEG = 0.01
EDGE_ATOL_PX = 1e-2


def num(value):
    """Op scripts encode non-finite numbers as strings because JSON has neither."""
    return {"nan": math.nan, "inf": math.inf, "-inf": -math.inf}.get(value, value) if isinstance(value, str) else value


def wasm_caps() -> dvz.DvzCapabilitySnapshot:
    """The probe's capability snapshot: _wasm_capability_snapshot() then set_capabilities()."""
    caps = dvz.DvzCapabilitySnapshot()
    caps.struct_size = ctypes.sizeof(caps)
    caps.max_buffer_size = 256 * 1024 * 1024
    caps.max_texture_dimension_2d = 4096
    caps.max_bind_groups = 4
    caps.max_vertex_buffers = 8
    caps.max_color_attachments = 8
    caps.render_target_format_rgba16float = True
    caps.render_target_format_r16float = True
    caps.supports_render_target_sampling = True
    caps.max_color_sample_count = 8
    caps.max_depth_sample_count = 8
    caps.shader_format_wgsl = True
    caps.supports_readback = True
    caps.supports_color_blending = True
    caps.min_texture_copy_bytes_per_row_alignment = 256
    caps.max_readback_size = caps.max_buffer_size
    caps.texture_format_r32uint = True
    caps.texture_format_rg32uint = True
    caps.render_target_format_r32uint = True
    caps.render_target_format_rg32uint = True
    caps.query_profile_u32_r32 = True
    caps.query_profile_u64_rg32 = True
    caps.query_profile_u64_2xr32 = True
    return caps


class NativeCase:
    """Native replay of one recorded WASM op script."""

    def __init__(self) -> None:
        self.scene = None
        self.figure = None
        self.panel = None
        self.router = None
        self.gestures = None
        self.controllers: dict[str, object] = {}
        self.axes = None
        self.size = (0, 0)
        self.samples: list[dict] = []

    def run(self, ops: list[dict]) -> list[dict]:
        try:
            for index, op in enumerate(ops):
                getattr(self, f"op_{op['op']}")(index, op)
        finally:
            if self.gestures is not None:
                dvz.dvz_pointer_gesture_handler_destroy(self.gestures)
            if self.router is not None:
                dvz.dvz_input_router_destroy(self.router)
            if self.scene is not None:
                dvz.dvz_scene_destroy(self.scene)
        return self.samples

    def op_scene(self, _i: int, op: dict) -> None:
        self.size = (op["w"], op["h"])
        self.scene = dvz.dvz_scene()
        self.router = dvz.dvz_input_router()
        self.figure = dvz.dvz_figure(self.scene, op["w"], op["h"], 0)
        self.panel = dvz.dvz_panel_full(self.figure)
        assert self.scene and self.router and self.figure and self.panel

    def op_camera(self, _i: int, op: dict) -> None:
        desc = dvz.dvz_camera_desc()
        for k in range(3):
            desc.view.eye[k] = op["eye"][k]
            desc.view.target[k] = op["target"][k]
        desc.projection.fov_y = op["fov"]
        desc.projection.near_clip = op["near"]
        desc.projection.far_clip = op["far"]
        assert dvz.dvz_panel_set_camera_desc(self.panel, ctypes.byref(desc)) == 0

    def op_controller(self, _i: int, op: dict) -> None:
        make = {"panzoom": dvz.dvz_panzoom, "arcball": dvz.dvz_arcball, "turntable": dvz.dvz_turntable}
        self.controllers[op["id"]] = make[op["kind"]](self.scene, None)
        assert self.controllers[op["id"]]

    def op_turntable(self, _i: int, op: dict) -> None:
        desc = dvz.dvz_turntable_desc()
        for k in range(3):
            desc.initial_view.eye[k] = op["eye"][k]
            desc.initial_view.target[k] = op["target"][k]
            desc.initial_view.up[k] = op["up"][k]
        self.controllers[op["id"]] = dvz.dvz_turntable(self.scene, ctypes.byref(desc))
        assert self.controllers[op["id"]]

    def op_arcball_initial(self, _i: int, op: dict) -> None:
        arcball = dvz.dvz_controller_arcball(self.controllers[op["id"]])
        dvz.dvz_arcball_initial(arcball, (ctypes.c_float * 3)(*op["angles"]))

    def op_bind(self, _i: int, op: dict) -> None:
        # Same sequence as dvz_wasm_api_panel_bind_controller().
        assert dvz.dvz_panel_bind_controller(self.panel, self.controllers[op["id"]], op["dims"]) == 0
        assert dvz.dvz_panel_connect_input(self.panel, self.router) == 0
        if self.gestures is None:
            self.gestures = dvz.dvz_pointer_gesture_handler(self.router)
            assert self.gestures

    def _window(self) -> tuple[float, float]:
        resize = dvz.DvzInputResizeEvent()
        if dvz.dvz_input_router_last_resize(self.router, ctypes.byref(resize)):
            return float(resize.window_width), float(resize.window_height)
        return float(self.size[0]), float(self.size[1])

    def op_pointer(self, _i: int, op: dict) -> None:
        w, h = self._window()
        t_ns = int(op["t_ms"] * 1_000_000) if op["t_ms"] > 0 else 0
        dvz.dvz_pointer_emit_position(
            self.router, op["type"], op["x"], op["y"], w, h, op["button"], 0, 1.0, t_ns, None)

    def op_wheel(self, _i: int, op: dict) -> None:
        w, h = self._window()
        t_ns = int(op["t_ms"] * 1_000_000) if op["t_ms"] > 0 else 0
        dvz.dvz_pointer_emit_wheel(self.router, op["x"], op["y"], w, h, op["dx"], op["dy"], 0, 1.0, t_ns, None)

    def op_data_box(self, _i: int, op: dict) -> None:
        box = dvz.dvz_panel_data_box3d_desc()
        for k in range(3):
            box.limits[k][0], box.limits[k][1] = op["limits"][k]
            box.box_aspect[k] = op["aspect"][k]
        assert dvz.dvz_panel_set_data_box3d(self.panel, ctypes.byref(box)) == 0

    def op_axes3d(self, _i: int, _op: dict) -> None:
        self.axes = dvz.dvz_panel_axes3d(self.panel)
        assert self.axes

    def op_label(self, _i: int, op: dict) -> None:
        assert dvz.dvz_axes3d_set_label(self.axes, op["dim"], op["text"].encode()) == 0

    def op_emit(self, index: int, op: dict) -> None:
        # Same emission config as the WASM module (_wasm_emit_config in scene_api_packets.c).
        cfg = dvz.dvz_frame_plan_emit_config()
        cfg.shader_format = dvz.DVZ_SCENE_SHADER_FORMAT_WGSL
        cfg.color_pipeline = dvz.dvz_figure_color_pipeline(self.figure)
        cfg.external_color_target = True
        cfg.color_target_id = 0
        cfg.color_target_format = dvz.DVZ_FORMAT_R8G8B8A8_UNORM
        cfg.target_width, cfg.target_height = self.size
        cfg.device_scale_x = cfg.device_scale_y = 1.0
        artifact = dvz.dvz_figure_emit_frame(self.figure, ctypes.byref(wasm_caps()), None, ctypes.byref(cfg))
        assert artifact, "native emit failed"
        if op.get("frame"):
            # Same serialization as dvz_wasm_api_emit(): dvz_scene_frame_artifact_json().
            text = dvz.dvz_scene_frame_artifact_json(artifact, b"wasm_api_scene")
            assert text, "native frame JSON failed"
            commands = json.loads(ctypes.string_at(text).decode())["commands"]
            dvz.dvz_drp2_stream_json_destroy(ctypes.cast(text, ctypes.c_char_p))
            self.samples.append({"op": index, "kind": "frame", "status": 1, "commands": commands})
        dvz.dvz_scene_frame_artifact_destroy(artifact)

    def _result(self, index: int, op: dict, ret: int) -> None:
        self.samples.append({"op": index, "kind": "result", "status": 0 if ret == 0 else -1})

    def op_style_factory(self, index: int, _op: dict) -> None:
        st = dvz.dvz_axes3d_style()
        colors = [c for row in st.pane_color for c in row] + list(st.grid_color) + list(st.axis_color)
        lengths = [st.grid_width_px, st.axis_width_px, st.tick_length_px, st.tick_width_px,
                   st.tick_label_size_px, st.tick_label_gap_px, st.axis_label_size_px, st.axis_label_gap_px]
        dash = st.grid_dash
        values = lengths + [dash.offset_px] + list(dash.pattern_px[:dash.count])
        self.samples.append({
            "op": index, "kind": "style_factory", "status": 1, "ret": len(values),
            "colors": colors, "values": values, "words": [dash.count, dash.cap]})

    def op_style(self, index: int, op: dict) -> None:
        if op.get("wasm_only"):
            return
        st = dvz.dvz_axes3d_style()
        colors, values = op["colors"], [num(v) for v in op["values"]]
        for i in range(3):
            for k in range(4):
                st.pane_color[i][k] = colors[4 * i + k]
        for k in range(4):
            st.grid_color[k] = colors[12 + k]
            st.axis_color[k] = colors[16 + k]
        (st.grid_width_px, st.axis_width_px, st.tick_length_px, st.tick_width_px, st.tick_label_size_px,
         st.tick_label_gap_px, st.axis_label_size_px, st.axis_label_gap_px) = values[:8]
        st.grid_dash.offset_px = values[8]
        st.grid_dash.count = op["dash_count"]
        pattern = values[9:]
        for k in range(min(len(pattern), len(st.grid_dash.pattern_px))):
            st.grid_dash.pattern_px[k] = pattern[k]
        st.grid_dash.cap = op["dash_cap"]
        self._result(index, op, dvz.dvz_axes3d_set_style(self.axes, ctypes.byref(st)))

    def op_style_reset(self, index: int, op: dict) -> None:
        self._result(index, op, dvz.dvz_axes3d_set_style(self.axes, None))

    def op_tick_policy(self, index: int, op: dict) -> None:
        policy = dvz.dvz_axis_tick_policy()
        policy.target_count = op["target"]
        policy.min_pixel_spacing = num(op["spacing"])
        self._result(index, op, dvz.dvz_axes3d_set_tick_policy(self.axes, op["dim"], ctypes.byref(policy)))

    def op_tick_policy_reset(self, index: int, op: dict) -> None:
        self._result(index, op, dvz.dvz_axes3d_set_tick_policy(self.axes, op["dim"], None))

    def op_ticks(self, index: int, op: dict) -> None:
        values = op["values"]
        count = op.get("count", len(values) if values is not None else 0)
        ticks = dvz.DvzAxisTicks()
        ticks.struct_size = ctypes.sizeof(ticks)
        ticks.count = count
        keep = []
        if values is not None:
            arr = (ctypes.c_double * max(1, len(values)))(*[num(v) for v in values])
            keep.append(arr)
            ticks.values = ctypes.cast(arr, ctypes.POINTER(ctypes.c_double))
        if op["labels"] is not None:
            labels = (ctypes.c_char_p * len(op["labels"]))(*[None if t is None else t.encode() for t in op["labels"]])
            keep.append(labels)
            ticks.labels = ctypes.cast(labels, type(ticks.labels))
        self._result(index, op, dvz.dvz_axes3d_set_ticks(self.axes, op["dim"], ctypes.byref(ticks)))

    def op_ticks_clear(self, index: int, op: dict) -> None:
        self._result(index, op, dvz.dvz_axes3d_set_ticks(self.axes, op["dim"], None))

    def op_state(self, index: int, _op: dict) -> None:
        state = dvz.DvzPanelView3DState()
        state.struct_size = ctypes.sizeof(state)
        assert dvz.dvz_panel_view3d_state(self.panel, ctypes.byref(state))
        values = list(state.view.eye) + list(state.view.target) + list(state.view.up)
        p = state.projection
        values += [float(p.type), p.fov_y, p.near_clip, p.far_clip, p.ortho_height]
        for m in (state.model_matrix, state.view_matrix, state.projection_matrix):
            values += [m[c][r] for c in range(4) for r in range(4)]
        self.samples.append({
            "op": index, "kind": "state", "status": 1 if state.enabled else 0,
            "values": values, "revision": int(state.revision)})

    def op_selection(self, index: int, _op: dict) -> None:
        for dim in range(3):
            s = dvz.DvzAxes3DSelection()
            s.struct_size = ctypes.sizeof(s)
            ok = dvz.dvz_axes3d_selection(self.axes, dim, ctypes.byref(s))
            sample = {"op": index, "kind": "selection", "dim": dim, "status": 1 if ok else 0}
            if ok:
                sample.update({
                    "sel_status": s.status, "far_side": s.far_side, "tick_edge": s.tick_edge,
                    "outward_px": list(s.outward_px), "edge_length_px": s.edge_length_px,
                    "label_angle_deg": s.label_angle_deg, "tick_target": s.tick_target,
                    "labels_hidden": int(s.labels_hidden), "culled_labels": s.culled_labels,
                    "flags": s.flags, "camera_revision": int(s.camera_revision)})
            self.samples.append(sample)


def compare_case(case: dict, native: list[dict]) -> dict:
    wasm = case["samples"]
    out = {"name": case["name"], "samples": len(wasm), "mismatches": [], "info": {}}
    if len(wasm) != len(native):
        out["mismatches"].append(f"sample count {len(wasm)} != {len(native)}")
        return out
    max_state = 0.0
    max_outward = max_angle = max_edge = 0.0
    revision_equal = True
    culled_diff = 0
    frames = frames_identical = results = 0
    for w, n in zip(wasm, native):
        where = f"op {w['op']} {w['kind']}" + (f" dim {w['dim']}" if "dim" in w else "")
        if w["kind"] != n["kind"]:
            out["mismatches"].append(f"{where}: sample kind {w['kind']} != {n['kind']}")
            continue
        if w["status"] != n["status"]:
            out["mismatches"].append(f"{where}: status {w['status']} != {n['status']}")
            continue
        if w["kind"] == "result":
            results += 1
        elif w["kind"] == "style_factory":
            for key in ("ret", "colors", "values", "words"):
                if w[key] != n[key]:
                    out["mismatches"].append(f"{where}: factory {key} {w[key]} != {n[key]}")
        elif w["kind"] == "frame":
            # Same op sequence and serializer: the DRP2 command lists must be identical,
            # resource IDs and uploaded bytes included.
            frames += 1
            if w["commands"] == n["commands"]:
                frames_identical += 1
            else:
                diffs = [i for i, (a, b) in enumerate(zip(w["commands"], n["commands"])) if a != b]
                out["mismatches"].append(
                    f"{where}: frame differs ({len(w['commands'])} vs {len(n['commands'])} commands, "
                    f"first differing command {diffs[:1]})")
        elif w["kind"] == "state":
            diff = max(abs(a - b) for a, b in zip(w["values"], n["values"]))
            max_state = max(max_state, diff)
            if diff > STATE_ATOL * max(1.0, max(abs(b) for b in n["values"])):
                out["mismatches"].append(f"{where}: state differs by {diff:g}")
            revision_equal &= w["revision"] == n["revision"]
        elif w["status"] == 1:
            for key in ("sel_status", "far_side", "tick_edge", "tick_target", "labels_hidden", "flags"):
                if w[key] != n[key]:
                    out["mismatches"].append(f"{where}: {key} {w[key]} != {n[key]}")
            o = max(abs(a - b) for a, b in zip(w["outward_px"], n["outward_px"]))
            a = abs(w["label_angle_deg"] - n["label_angle_deg"])
            e = abs(w["edge_length_px"] - n["edge_length_px"])
            max_outward, max_angle, max_edge = max(max_outward, o), max(max_angle, a), max(max_edge, e)
            if o > OUTWARD_ATOL or a > ANGLE_ATOL_DEG or e > EDGE_ATOL_PX:
                out["mismatches"].append(f"{where}: outward {o:g}, angle {a:g} deg, edge {e:g} px")
            revision_equal &= w["camera_revision"] == n["camera_revision"]
            culled_diff += int(w["culled_labels"] != n["culled_labels"])
    out["info"] = {
        "max_state_abs_diff": max_state, "max_outward_diff": max_outward,
        "max_label_angle_diff_deg": max_angle, "max_edge_length_diff_px": max_edge,
        "revisions_identical": revision_equal, "culled_label_count_differences": culled_diff}
    if frames or results:
        out["info"].update({"frames": frames, "frames_identical": frames_identical, "call_results": results})
    return out


def ctypes_layout() -> list[dict]:
    records = []
    for name in ("DvzPanelDataBox3D", "DvzAxes3DStyle", "DvzAxes3DSelection", "DvzStrokeDash", "DvzPanelView3DState"):
        cls = getattr(dvz, name)
        fields = []
        for field_name, _ in cls._fields_:
            if field_name.startswith("_ctypes_padding"):
                continue
            desc = getattr(cls, field_name)
            fields.append({"name": field_name, "offset": desc.offset, "size": desc.size})
        records.append({"name": name, "size": ctypes.sizeof(cls), "align": ctypes.alignment(cls), "fields": fields})
    return records


def host_layout(tmp: Path) -> dict:
    exe = tmp / "wasm_layout_probe_native"
    subprocess.run(
        ["cc", "-std=c11", "-Wall", "-Werror", f"-I{ROOT / 'include'}",
         str(ROOT / "tools/wasm_layout_probe_native.c"), "-o", str(exe)], check=True)
    return json.loads(subprocess.run([str(exe)], check=True, capture_output=True, text=True).stdout)


def compare_layouts(wasm: list[dict], host: list[dict], cty: list[dict]) -> list[str]:
    problems = []
    if [r["name"] for r in wasm] != [r["name"] for r in host]:
        return ["wasm and host record lists differ"]
    cty_by_name = {r["name"]: r for r in cty}
    for w, h in zip(wasm, host):
        c = cty_by_name[w["name"]]
        for label, other in (("host C", h), ("ctypes", c)):
            if (w["size"], w["align"]) != (other["size"], other["align"]):
                problems.append(f"{w['name']}: wasm32 size/align {w['size']}/{w['align']} != {label} {other['size']}/{other['align']}")
            if w["fields"] != other["fields"]:
                problems.append(f"{w['name']}: wasm32 fields differ from {label}: {w['fields']} vs {other['fields']}")
    return problems


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--report", type=Path, help="existing wasm_view3d_probe.mjs JSON report")
    parser.add_argument("--module", type=Path, help="WASM module passed to the probe")
    parser.add_argument("--out", type=Path, help="write the comparison result as JSON")
    args = parser.parse_args(argv)

    with tempfile.TemporaryDirectory() as tmpdir:
        tmp = Path(tmpdir)
        report_path = args.report
        if report_path is None:
            report_path = tmp / "probe.json"
            cmd = ["node", str(ROOT / "tools/wasm_view3d_probe.mjs"), "--out", str(report_path)]
            if args.module:
                cmd += ["--module", str(args.module)]
            subprocess.run(cmd, check=True)
        report = json.loads(report_path.read_text())
        host = host_layout(tmp)

    problems: list[str] = []
    if report["failures"] != 0:
        problems.append(f"WASM probe reported {report['failures']} failed checks")
    cases = [compare_case(case, NativeCase().run(case["ops"])) for case in report["cases"]]
    for case in cases:
        problems += [f"{case['name']}: {m}" for m in case["mismatches"]]
    cty = ctypes_layout()
    layout_problems = compare_layouts(report["layout"]["records"], host["records"], cty)
    problems += layout_problems

    result = {
        "schema": "datoviz.check_wasm_view3d.v1",
        "native_library": os.environ["DATOVIZ_LIBRARY"],
        "wasm_checks": {"total": len(report["checks"]), "failed": report["failures"]},
        "cases": cases,
        "drag400": next((c.get("summary") for c in report["cases"] if c["name"] == "drag400"), None),
        "layout": {
            "records": [
                {"name": w["name"], "size": w["size"], "align": w["align"], "fields": len(w["fields"])}
                for w in report["layout"]["records"]],
            "wasm32_equals_host_c_and_ctypes": not layout_problems,
            "host_pointer_size": host["pointer_size"],
        },
        "problems": problems,
        "ok": not problems,
    }
    if args.out:
        args.out.write_text(json.dumps(result, indent=2) + "\n")
    for case in cases:
        status = "OK" if not case["mismatches"] else f"{len(case['mismatches'])} mismatches"
        print(f"{case['name']}: {case['samples']} samples vs native, {status}; {case['info']}")
    for record in result["layout"]["records"]:
        print(f"layout {record['name']}: size {record['size']} align {record['align']} fields {record['fields']}")
    for problem in problems[:40]:
        print(f"PROBLEM {problem}")
    print("check_wasm_view3d: OK" if not problems else f"check_wasm_view3d: {len(problems)} problems")
    return 0 if not problems else 1


if __name__ == "__main__":
    sys.exit(main())
