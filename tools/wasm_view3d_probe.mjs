#!/usr/bin/env node
// Stage 3D-4 WASM probe: turntable controller, 3D view state, DATA box and 3D axes wrappers.
//
// This drives the direct WASM object ABI (not the scene-call player). Each comparison case is a
// small op script run against the real WASM module; the script and every sampled value go to the
// JSON report so tools/check_wasm_view3d.py can replay the same script on the native library.
// Failure paths, diagnostics, payload invalidation, the wasm32 layout probe and the text atlas
// report are checked here directly.
//
// The style, tick-policy and explicit-tick cases also capture emitted DRP2 frames, so the native
// replay can compare the frame content these settings produce, not only the selection.
//
// Usage: node tools/wasm_view3d_probe.mjs [--module path] [--out report.json] [--stream-out frame.json]
//        [--style-stream-out frame.json]

import { writeFile } from "node:fs/promises";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const argValue = (name, fallback) => {
  const index = process.argv.indexOf(name);
  return index >= 0 && index + 1 < process.argv.length ? process.argv[index + 1] : fallback;
};
const modulePath = resolve(argValue("--module", join(root, "build-wasm-scene/wasm/datoviz_wasm_scene.mjs")));
const outPath = argValue("--out", null);
const streamOutPath = argValue("--stream-out", null);
const styleStreamOutPath = argValue("--style-stream-out", null);
let savedStream = null;
let savedStyleStream = null;

const DVZ_DIM_X = 0;
const DVZ_DIM_Y = 1;
const DVZ_DIM_Z = 2;
const DVZ_DIM_MASK_XY = 3;
const DVZ_DIM_MASK_XYZ = 7;
const DVZ_CONTROLLER_TYPE = { panzoom: 1, arcball: 2, turntable: 4 };
const DVZ_POINTER_EVENT_RELEASE = 0;
const DVZ_POINTER_EVENT_PRESS = 1;
const DVZ_POINTER_EVENT_MOVE = 2;
const DVZ_POINTER_BUTTON_LEFT = 1;
const VIEW3D_FLOATS = 62;
const SELECTION_WORDS = 13;
const DVZ_TEXT_ATLAS_BACKEND_MSDF = 3;
const STYLE_COLORS = 20;
const STYLE_VALUES = 9;
const STYLE_WORDS = 2;
const DVZ_SEGMENT_CAP_ROUND = 1;
const DVZ_SEGMENT_CAP_BUTT = 5;

// Non-finite numbers are strings in op scripts, because JSON has no NaN or infinity.
function num(value) {
  if (value === "nan") return Number.NaN;
  if (value === "inf") return Number.POSITIVE_INFINITY;
  if (value === "-inf") return Number.NEGATIVE_INFINITY;
  return value;
}

// Browser-like capability snapshot, as in tools/wasm_scene_smoke.mjs.
function setCapabilities(scene) {
  return Module._dvz_wasm_api_set_capabilities(scene, 4096, 4, 8, 256 * 1024 * 1024, 256, 8, 1, 8, 1);
}

let failures = 0;
const checks = [];
function check(condition, label, detail = undefined) {
  checks.push({ label, ok: Boolean(condition), ...(detail === undefined ? {} : { detail }) });
  if (!condition) {
    failures++;
    console.error(`FAIL ${label}${detail === undefined ? "" : `: ${JSON.stringify(detail)}`}`);
  }
}

const { default: createModule } = await import(pathToFileURL(modulePath).href);
const Module = await createModule({ locateFile: (path) => join(dirname(modulePath), path) });

function cstring(text) {
  const bytes = new TextEncoder().encode(`${text}\0`);
  const ptr = Module._malloc(bytes.length);
  Module.HEAPU8.set(bytes, ptr);
  return ptr;
}

function diagnostics(scene) {
  const count = Module._dvz_wasm_api_diagnostic_count(scene);
  const out = [];
  for (let i = 0; i < count; i++) out.push(Module.UTF8ToString(Module._dvz_wasm_api_diagnostic(scene, i)));
  return out;
}

function hasDiagnostic(scene, needle) {
  return diagnostics(scene).some((text) => text.includes(needle));
}

function viewState(panel) {
  const ptr = Module._malloc(VIEW3D_FLOATS * 4 + 8);
  try {
    const status = Module._dvz_wasm_api_panel_view3d_state(panel, ptr, VIEW3D_FLOATS, ptr + VIEW3D_FLOATS * 4);
    if (status < 0) return { status };
    const values = Array.from(new Float32Array(Module.HEAPU8.buffer, ptr, VIEW3D_FLOATS));
    const words = new Uint32Array(Module.HEAPU8.buffer, ptr + VIEW3D_FLOATS * 4, 2);
    return { status, values, revision: words[0] + words[1] * 2 ** 32 };
  } finally {
    Module._free(ptr);
  }
}

function dataBox(panel) {
  const ptr = Module._malloc(9 * 8);
  try {
    const status = Module._dvz_wasm_api_panel_data_box3d(panel, ptr, 9);
    return { status, values: status === 1 ? Array.from(new Float64Array(Module.HEAPU8.buffer, ptr, 9)) : null };
  } finally {
    Module._free(ptr);
  }
}

function selection(axes, dim) {
  const ptr = Module._malloc(SELECTION_WORDS * 4);
  try {
    const status = Module._dvz_wasm_api_axes3d_selection(axes, dim, ptr, SELECTION_WORDS);
    if (status !== 1) return { status };
    const w = new Uint32Array(Module.HEAPU8.buffer, ptr, SELECTION_WORDS);
    const f = new Float32Array(Module.HEAPU8.buffer, ptr, SELECTION_WORDS);
    return {
      status,
      sel_status: w[0], far_side: w[1], tick_edge: w[2], outward_px: [f[3], f[4]],
      edge_length_px: f[5], label_angle_deg: f[6], tick_target: w[7], labels_hidden: w[8],
      culled_labels: w[9], flags: w[10], camera_revision: w[11] + w[12] * 2 ** 32,
    };
  } finally {
    Module._free(ptr);
  }
}

function payloadSize(scene) {
  return Module._dvz_wasm_api_payload_size(scene);
}

function payloadText(scene) {
  const ptr = Module._dvz_wasm_api_payload_ptr(scene);
  const size = Module._dvz_wasm_api_payload_size(scene);
  return new TextDecoder().decode(Module.HEAPU8.slice(ptr, ptr + size));
}

// Read the factory style through dvz_wasm_api_axes3d_style().
function styleFactory() {
  const colors = Module._malloc(STYLE_COLORS);
  const values = Module._malloc(64 * 4);
  const words = Module._malloc(STYLE_WORDS * 4);
  try {
    const ret = Module._dvz_wasm_api_axes3d_style(colors, STYLE_COLORS, values, 64, words, STYLE_WORDS);
    if (ret < 0) return { ret };
    return {
      ret,
      colors: Array.from(Module.HEAPU8.slice(colors, colors + STYLE_COLORS)),
      values: Array.from(new Float32Array(Module.HEAPU8.buffer, values, ret)),
      words: Array.from(new Uint32Array(Module.HEAPU8.buffer, words, STYLE_WORDS)),
    };
  } finally {
    Module._free(colors);
    Module._free(values);
    Module._free(words);
  }
}

// Allocate a typed copy of an array in WASM memory; null stays a NULL pointer.
function heapArray(values, Type) {
  if (values === null || values === undefined) return 0;
  const ptr = Module._malloc(Math.max(1, values.length) * Type.BYTES_PER_ELEMENT);
  new Type(Module.HEAPU8.buffer, ptr, values.length).set(values.map(num));
  return ptr;
}

// Call a style op; explicit counts let refusal cases pass a payload of the wrong size.
function setStyle(axes, op) {
  const colors = heapArray(op.colors, Uint8Array);
  const values = heapArray(op.values, Float32Array);
  try {
    const colorCount = op.color_count ?? (op.colors ? op.colors.length : 0);
    const valueCount = op.value_count ?? (op.values ? op.values.length : 0);
    return Module._dvz_wasm_api_axes3d_set_style(axes, colors, colorCount, values, valueCount, op.dash_count, op.dash_cap);
  } finally {
    if (colors) Module._free(colors);
    if (values) Module._free(values);
  }
}

// Call an explicit-ticks op: values as doubles, labels as an array of C string pointers.
function setTicks(axes, op) {
  const values = heapArray(op.values, Float64Array);
  const strings = op.labels ? op.labels.map((text) => (text === null ? 0 : cstring(text))) : null;
  const labels = strings ? heapArray(strings, Uint32Array) : 0;
  try {
    return Module._dvz_wasm_api_axes3d_set_ticks(axes, op.dim, values, op.count ?? (op.values ? op.values.length : 0), labels);
  } finally {
    if (values) Module._free(values);
    if (labels) Module._free(labels);
    for (const ptr of strings ?? []) if (ptr) Module._free(ptr);
  }
}

// Op-script interpreter. Every op is JSON so the native replay runs the same sequence.
function runCase(name, ops) {
  const ctx = { scene: 0, figure: 0, panel: 0, controllers: {}, axes: 0, samples: [] };
  try {
    for (const [index, op] of ops.entries()) {
      switch (op.op) {
        case "scene":
          ctx.scene = Module._dvz_wasm_api_scene(op.w, op.h);
          check(setCapabilities(ctx.scene) === 0, `${name}: capabilities`);
          ctx.figure = Module._dvz_wasm_api_figure(ctx.scene, op.w, op.h);
          ctx.panel = Module._dvz_wasm_api_panel_full(ctx.figure);
          check(ctx.scene && ctx.figure && ctx.panel, `${name}: scene/figure/panel`);
          break;
        case "camera":
          check(Module._dvz_wasm_api_panel_set_camera(ctx.panel, ...op.eye, ...op.target, op.fov, op.near, op.far) === 0, `${name}#${index}: camera`);
          break;
        case "controller":
          ctx.controllers[op.id] = Module._dvz_wasm_api_controller(ctx.scene, DVZ_CONTROLLER_TYPE[op.kind]);
          check(ctx.controllers[op.id] !== 0, `${name}#${index}: ${op.kind} controller`);
          break;
        case "turntable":
          ctx.controllers[op.id] = Module._dvz_wasm_api_turntable(ctx.scene, ...op.eye, ...op.target, ...op.up);
          check(ctx.controllers[op.id] !== 0, `${name}#${index}: turntable with view`);
          break;
        case "arcball_initial":
          check(Module._dvz_wasm_api_arcball_initial(ctx.controllers[op.id], ...op.angles) === 0, `${name}#${index}: arcball initial`);
          break;
        case "bind":
          check(Module._dvz_wasm_api_panel_bind_controller(ctx.panel, ctx.controllers[op.id], op.dims) === 0, `${name}#${index}: bind ${op.id}`);
          break;
        case "pointer":
          check(Module._dvz_wasm_api_pointer(ctx.scene, op.type, op.x, op.y, op.button, 0, 1, op.t_ms) === 0, `${name}#${index}: pointer`);
          break;
        case "wheel":
          check(Module._dvz_wasm_api_wheel(ctx.scene, op.x, op.y, op.dx, op.dy, 0, 1, op.t_ms) === 0, `${name}#${index}: wheel`);
          break;
        case "data_box":
          check(Module._dvz_wasm_api_panel_set_data_box3d(ctx.panel, ...op.limits.flat(), ...op.aspect) === 0, `${name}#${index}: data box`);
          break;
        case "axes3d":
          ctx.axes = Module._dvz_wasm_api_panel_axes3d(ctx.panel);
          check(ctx.axes !== 0, `${name}#${index}: axes3d`);
          break;
        case "label": {
          const ptr = cstring(op.text);
          check(Module._dvz_wasm_api_axes3d_set_label(ctx.axes, op.dim, ptr) === 0, `${name}#${index}: label`);
          Module._free(ptr);
          break;
        }
        case "emit":
          check(Module._dvz_wasm_api_emit(ctx.scene, ctx.figure) === 0, `${name}#${index}: emit`, diagnostics(ctx.scene));
          if (op.save && savedStream === null) {
            savedStream = payloadText(ctx.scene);
          }
          if (op.save_style && savedStyleStream === null) savedStyleStream = payloadText(ctx.scene);
          if (op.frame) ctx.samples.push({ op: index, kind: "frame", status: 1, commands: JSON.parse(payloadText(ctx.scene)).commands });
          break;
        case "style_factory":
          ctx.samples.push({ op: index, kind: "style_factory", status: 1, ...styleFactory() });
          break;
        case "style":
        case "style_reset":
        case "tick_policy":
        case "tick_policy_reset":
        case "ticks":
        case "ticks_clear": {
          const calls = {
            style: () => setStyle(ctx.axes, op),
            style_reset: () => Module._dvz_wasm_api_axes3d_reset_style(ctx.axes),
            tick_policy: () => Module._dvz_wasm_api_axes3d_set_tick_policy(ctx.axes, op.dim, op.target, num(op.spacing)),
            tick_policy_reset: () => Module._dvz_wasm_api_axes3d_reset_tick_policy(ctx.axes, op.dim),
            ticks: () => setTicks(ctx.axes, op),
            ticks_clear: () => Module._dvz_wasm_api_axes3d_clear_ticks(ctx.axes, op.dim),
          };
          const ret = calls[op.op]();
          const label = `${name}#${index}: ${op.op}${op.what ? ` (${op.what})` : ""}`;
          check(ret === op.expect, label, { ret, diagnostics: diagnostics(ctx.scene) });
          if (op.expect !== 0) check(hasDiagnostic(ctx.scene, op.diag), `${label}: diagnostic "${op.diag}"`, diagnostics(ctx.scene));
          else check(diagnostics(ctx.scene).length === 0, `${label}: no diagnostic`, diagnostics(ctx.scene));
          // Wrapper-only refusals (payload shape) have no native counterpart to replay.
          if (!op.wasm_only) ctx.samples.push({ op: index, kind: "result", status: ret === 0 ? 0 : -1 });
          break;
        }
        case "state":
          ctx.samples.push({ op: index, kind: "state", ...viewState(ctx.panel) });
          break;
        case "selection":
          for (const dim of [DVZ_DIM_X, DVZ_DIM_Y, DVZ_DIM_Z]) {
            ctx.samples.push({ op: index, kind: "selection", dim, ...selection(ctx.axes, dim) });
          }
          break;
        default:
          throw new Error(`unknown op ${op.op}`);
      }
    }
    return { name, ops, samples: ctx.samples };
  } finally {
    if (ctx.scene) Module._dvz_wasm_api_scene_destroy(ctx.scene);
  }
}

function drag(ops, x0, y0, moves, t0) {
  let t = t0;
  ops.push({ op: "pointer", type: DVZ_POINTER_EVENT_PRESS, x: x0, y: y0, button: DVZ_POINTER_BUTTON_LEFT, t_ms: t });
  let x = x0;
  let y = y0;
  for (const [dx, dy] of moves) {
    x += dx;
    y += dy;
    t += 16;
    ops.push({ op: "pointer", type: DVZ_POINTER_EVENT_MOVE, x, y, button: DVZ_POINTER_BUTTON_LEFT, t_ms: t });
  }
  t += 16;
  ops.push({ op: "pointer", type: DVZ_POINTER_EVENT_RELEASE, x, y, button: DVZ_POINTER_BUTTON_LEFT, t_ms: t });
  return t;
}

// Same box, aspect and camera as the native axes3d GPU test fixture (src/scene/tests/axes3d_gpu.c).
const W = 1000;
const H = 750;
const LIMITS = [[-3, 3], [-2, 2], [-1, 1.5]];
const ASPECT = [2, 2, 1.4];
const DIST = 5.2;
const VIEWS = [
  ["default", -60, 28], ["front_right", 30, 20], ["back_left", 140, 25], ["back_right", 220, 35],
  ["below", -50, -30], ["below_back", 160, -45], ["edge_on", -45, 0], ["face_on_x", 0, 8],
  ["steep_top", -30, 80], ["steep_below", 120, -78], ["horizon_above", 30, 3],
  ["horizon_below", 30, -3], ["cardinal_a", 89.5, 25], ["cardinal_b", 90.5, 25],
];
const TARGET = ASPECT.map((a) => Math.fround(0.5 * a));
function eyeFor(azDeg, elDeg) {
  const az = (azDeg * Math.PI) / 180;
  const el = (elDeg * Math.PI) / 180;
  return [
    Math.fround(TARGET[0] + Math.fround(DIST * Math.cos(el) * Math.cos(az))),
    Math.fround(TARGET[1] + Math.fround(DIST * Math.cos(el) * Math.sin(az))),
    Math.fround(TARGET[2] + Math.fround(DIST * Math.sin(el))),
  ];
}
const CAMERA = { op: "camera", eye: eyeFor(-60, 28), target: TARGET, fov: 0.62, near: 0.05, far: 100 };
const BOX_SETUP = [
  { op: "data_box", limits: LIMITS, aspect: ASPECT },
  { op: "axes3d" },
  { op: "label", dim: DVZ_DIM_X, text: "X axis" },
  { op: "label", dim: DVZ_DIM_Y, text: "Y axis" },
  { op: "label", dim: DVZ_DIM_Z, text: "Z value" },
];

const cases = [];

// 1. Default turntable: creation, bind, drag, wheel.
{
  const ops = [{ op: "scene", w: 800, h: 600 }, { op: "controller", kind: "turntable", id: "tt" }, { op: "bind", id: "tt", dims: DVZ_DIM_MASK_XYZ }, { op: "state" }];
  drag(ops, 400, 300, [[6, 0], [6, 2], [6, 2], [6, 2]], 100);
  ops.push({ op: "state" });
  ops.push({ op: "wheel", x: 400, y: 300, dx: 0, dy: 1, t_ms: 400 });
  ops.push({ op: "state" });
  cases.push(runCase("default_turntable", ops));
}

// 2. Z-up turntable with an initial view: drag in both directions.
{
  const ops = [{ op: "scene", w: W, h: H }, CAMERA, { op: "turntable", id: "tt", eye: eyeFor(-60, 28), target: TARGET, up: [0, 0, 1] }, { op: "bind", id: "tt", dims: DVZ_DIM_MASK_XYZ }, { op: "state" }];
  drag(ops, 500, 375, [[-12, 0], [-12, -6], [-12, -6], [-12, -6]], 100);
  ops.push({ op: "state" });
  drag(ops, 300, 300, [[20, 10], [20, 10]], 500);
  ops.push({ op: "state" });
  cases.push(runCase("zup_turntable", ops));
}

// 3. Controller switch on one panel: arcball, then turntable, then arcball again.
{
  const ops = [
    { op: "scene", w: 800, h: 600 },
    { op: "controller", kind: "arcball", id: "ab" },
    { op: "bind", id: "ab", dims: DVZ_DIM_MASK_XYZ },
    { op: "arcball_initial", id: "ab", angles: [0.45, -0.65, 0.2] },
    { op: "state" },
    { op: "turntable", id: "tt", eye: [3, 2, 4], target: [0, 0, 0], up: [0, 1, 0] },
    { op: "bind", id: "tt", dims: DVZ_DIM_MASK_XYZ },
    { op: "state" },
  ];
  drag(ops, 400, 300, [[10, 0], [10, 4]], 100);
  ops.push({ op: "state" });
  ops.push({ op: "bind", id: "ab", dims: DVZ_DIM_MASK_XYZ });
  ops.push({ op: "state" });
  cases.push(runCase("controller_switch", ops));
}

// 4. The 14 prototype orientations (perspective) through turntable poses with 3D axes.
{
  const ops = [{ op: "scene", w: W, h: H }, CAMERA, ...BOX_SETUP];
  VIEWS.forEach(([viewName, az, el]) => {
    const id = `tt_${viewName}`;
    ops.push({ op: "turntable", id, eye: eyeFor(az, el), target: TARGET, up: [0, 0, 1] });
    ops.push({ op: "bind", id, dims: DVZ_DIM_MASK_XYZ });
    ops.push({ op: "emit", save: viewName === "default" });
    ops.push({ op: "state" });
    ops.push({ op: "selection" });
  });
  cases.push(runCase("orientations14", ops));
}

// 5. 400 synthetic drag frames: one pointer move and one emitted frame each.
{
  const ops = [{ op: "scene", w: W, h: H }, CAMERA, ...BOX_SETUP, { op: "turntable", id: "tt", eye: eyeFor(-60, 28), target: TARGET, up: [0, 0, 1] }, { op: "bind", id: "tt", dims: DVZ_DIM_MASK_XYZ }, { op: "emit" }, { op: "state" }, { op: "selection" }];
  let x = 500;
  let y = 375;
  let t = 100;
  ops.push({ op: "pointer", type: DVZ_POINTER_EVENT_PRESS, x, y, button: DVZ_POINTER_BUTTON_LEFT, t_ms: t });
  for (let i = 0; i < 400; i++) {
    x -= 1.5;
    y += i < 200 ? 0.6 : -0.6;
    t += 16;
    ops.push({ op: "pointer", type: DVZ_POINTER_EVENT_MOVE, x, y, button: DVZ_POINTER_BUTTON_LEFT, t_ms: t });
    ops.push({ op: "emit" });
    ops.push({ op: "state" });
    ops.push({ op: "selection" });
  }
  ops.push({ op: "pointer", type: DVZ_POINTER_EVENT_RELEASE, x, y, button: DVZ_POINTER_BUTTON_LEFT, t_ms: t + 16 });
  ops.push({ op: "state" });
  cases.push(runCase("drag400", ops));
}

// 6. Style, tick policy and explicit ticks on all three axes, with refusals. Frames are captured
// so the native replay compares the content they produce.
const FACTORY = styleFactory();
const FACTORY_STYLE = { op: "style", what: "factory values", colors: FACTORY.colors, values: FACTORY.values, dash_count: FACTORY.words?.[0], dash_cap: FACTORY.words?.[1], expect: 0 };
const CUSTOM_COLORS = [229, 200, 200, 128, 210, 230, 210, 255, 220, 220, 245, 255, 200, 40, 40, 255, 10, 60, 160, 255];
const CUSTOM_LENGTHS = [1.5, 2.0, 8.0, 1.6, 15.0, 6.0, 18.0, 12.0];
const CUSTOM_STYLE = { op: "style", what: "custom with dash", colors: CUSTOM_COLORS, values: [...CUSTOM_LENGTHS, 2.0, 6.0, 3.0, 1.0, 3.0], dash_count: 4, dash_cap: DVZ_SEGMENT_CAP_ROUND, expect: 0 };
const styleWith = (what, patch, diag, wasmOnly = false) => ({ ...CUSTOM_STYLE, what, expect: -1, diag, ...(wasmOnly ? { wasm_only: true } : {}), ...patch });
const withLength = (i, v) => [...CUSTOM_LENGTHS.slice(0, i), v, ...CUSTOM_LENGTHS.slice(i + 1), 2.0, 6.0, 3.0, 1.0, 3.0];
const LONG_LABEL = "L".repeat(200);
const TICKS_X = { op: "ticks", what: "x values and labels", dim: DVZ_DIM_X, values: [-2.5, 0, 1.25, 2.75], labels: ["lo", "zero", "mid", "hi"], expect: 0 };
const TICKS_Y = { op: "ticks", what: "y values, formatted labels, one value outside the box", dim: DVZ_DIM_Y, values: [-1.5, 0.5, 1.5, 5.0], labels: null, expect: 0 };
const TICKS_Z = { op: "ticks", what: "z values, a NULL label entry and a truncated long label", dim: DVZ_DIM_Z, values: [-1, 0.25, 1.5], labels: ["bottom", null, LONG_LABEL], expect: 0 };
{
  const ops = [
    { op: "scene", w: W, h: H }, CAMERA, ...BOX_SETUP,
    { op: "turntable", id: "tt", eye: eyeFor(-60, 28), target: TARGET, up: [0, 0, 1] }, { op: "bind", id: "tt", dims: DVZ_DIM_MASK_XYZ },
    { op: "emit", frame: true, tag: "baseline" }, { op: "selection" },
    { op: "style_factory" },
    FACTORY_STYLE,
    { op: "emit", frame: true, tag: "factory_style" }, { op: "selection" },
    CUSTOM_STYLE,
    { op: "emit", frame: true, tag: "custom_style" }, { op: "selection" },
    { op: "emit", frame: true, tag: "custom_style_idle" },
    styleWith("negative grid width", { values: withLength(0, -1) }, "WASM 3D axes style refused"),
    styleWith("zero tick label size", { values: withLength(4, 0) }, "WASM 3D axes style refused"),
    styleWith("odd dash pattern over capacity", { values: [...CUSTOM_LENGTHS, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9], dash_count: 9 }, "WASM 3D axes style refused"),
    styleWith("negative dash entry", { values: [...CUSTOM_LENGTHS, 0, 4, -1] , dash_count: 2 }, "WASM 3D axes style refused"),
    styleWith("non-finite axis width", { values: withLength(1, "nan") }, "invalid WASM 3D axes style"),
    styleWith("infinite tick length", { values: withLength(2, "inf") }, "invalid WASM 3D axes style"),
    styleWith("unknown dash cap", { dash_cap: 6 }, "invalid WASM 3D axes style"),
    styleWith("17 dash entries", { values: [...CUSTOM_LENGTHS, 0, ...Array(17).fill(2)], dash_count: 17 }, "invalid WASM 3D axes style"),
    styleWith("float count not 9 + dash count", { value_count: 12 }, "invalid WASM 3D axes style", true),
    styleWith("16 color bytes", { color_count: 16 }, "invalid WASM 3D axes style", true),
    styleWith("NULL colors", { colors: null, color_count: 20 }, "invalid WASM 3D axes style", true),
    styleWith("NULL floats", { values: null, value_count: 13 }, "invalid WASM 3D axes style", true),
    { op: "emit", frame: true, tag: "after_style_refusals" }, { op: "selection" },
    FACTORY_STYLE,
    { op: "emit", frame: true, tag: "factory_after_custom" },
    CUSTOM_STYLE,
    { op: "emit", frame: true, tag: "custom_again" },
    { op: "style_reset", what: "factory", expect: 0 },
    { op: "emit", frame: true, tag: "reset_after_custom" },
    CUSTOM_STYLE,
    { op: "emit", frame: true, tag: "custom_restored" }, { op: "selection" },
    { op: "tick_policy", what: "x 3 ticks", dim: DVZ_DIM_X, target: 3, spacing: 45, expect: 0 },
    { op: "tick_policy", what: "y 12 ticks at 20 px", dim: DVZ_DIM_Y, target: 12, spacing: 20, expect: 0 },
    { op: "tick_policy", what: "z 2 ticks at 80 px", dim: DVZ_DIM_Z, target: 2, spacing: 80, expect: 0 },
    { op: "emit", frame: true, tag: "tick_policy" }, { op: "selection" },
    { op: "emit", frame: true, tag: "tick_policy_idle" },
    { op: "tick_policy", what: "target 1", dim: DVZ_DIM_X, target: 1, spacing: 45, expect: -1, diag: "WASM 3D axes tick policy refused" },
    { op: "tick_policy", what: "target 65", dim: DVZ_DIM_Y, target: 65, spacing: 45, expect: -1, diag: "WASM 3D axes tick policy refused" },
    { op: "tick_policy", what: "zero spacing", dim: DVZ_DIM_Z, target: 4, spacing: 0, expect: -1, diag: "WASM 3D axes tick policy refused" },
    { op: "tick_policy", what: "negative spacing", dim: DVZ_DIM_Z, target: 4, spacing: -5, expect: -1, diag: "WASM 3D axes tick policy refused" },
    { op: "tick_policy", what: "non-finite spacing", dim: DVZ_DIM_X, target: 4, spacing: "nan", expect: -1, diag: "invalid WASM 3D axes tick policy" },
    { op: "tick_policy", what: "invalid dimension", dim: 3, target: 4, spacing: 45, expect: -1, diag: "invalid WASM 3D axes tick policy" },
    { op: "tick_policy_reset", what: "invalid dimension", dim: 9, expect: -1, diag: "invalid WASM 3D axes tick policy" },
    { op: "emit", frame: true, tag: "after_tick_policy_refusals" }, { op: "selection" },
    { op: "tick_policy", what: "x explicit default values", dim: DVZ_DIM_X, target: 6, spacing: 45, expect: 0 },
    { op: "tick_policy_reset", what: "y", dim: DVZ_DIM_Y, expect: 0 },
    { op: "emit", frame: true, tag: "tick_policy_defaults" }, { op: "selection" },
    TICKS_X, TICKS_Y, TICKS_Z,
    { op: "emit", frame: true, tag: "explicit_ticks" }, { op: "selection" },
    { op: "emit", frame: true, tag: "explicit_ticks_idle" },
    { op: "ticks", what: "65 values", dim: DVZ_DIM_X, values: Array.from({ length: 65 }, (_, i) => i / 32 - 1), labels: null, expect: -1, diag: "invalid WASM 3D axes ticks" },
    { op: "ticks", what: "non-finite value", dim: DVZ_DIM_Y, values: [0, "nan", 1], labels: null, expect: -1, diag: "invalid WASM 3D axes ticks" },
    { op: "ticks", what: "infinite value", dim: DVZ_DIM_Y, values: [0, "-inf"], labels: ["a", "b"], expect: -1, diag: "invalid WASM 3D axes ticks" },
    { op: "ticks", what: "NULL values with count 3", dim: DVZ_DIM_Z, values: null, count: 3, labels: null, expect: -1, diag: "invalid WASM 3D axes ticks" },
    { op: "ticks", what: "invalid dimension", dim: 5, values: [0], labels: null, expect: -1, diag: "invalid WASM 3D axes ticks" },
    { op: "ticks_clear", what: "invalid dimension", dim: 4, expect: -1, diag: "invalid WASM 3D axes ticks" },
    { op: "emit", frame: true, tag: "after_ticks_refusals" }, { op: "selection" },
    { op: "ticks", what: "y explicit empty", dim: DVZ_DIM_Y, values: [], labels: null, expect: 0 },
    { op: "emit", frame: true, tag: "y_no_ticks" }, { op: "selection" },
  ];
  // A short drag with explicit ticks and a custom style: the axes follow the camera.
  const t = drag(ops, 500, 375, [[-14, 3], [-14, 3], [-14, 3], [-14, 3], [-14, 3], [-14, 3]], 2000);
  ops.push({ op: "emit", frame: true, tag: "after_drag" }, { op: "state" }, { op: "selection" });
  ops.push(
    { op: "ticks_clear", what: "x", dim: DVZ_DIM_X, expect: 0 },
    { op: "ticks_clear", what: "y", dim: DVZ_DIM_Y, expect: 0 },
    { op: "ticks_clear", what: "z", dim: DVZ_DIM_Z, expect: 0 },
    { op: "tick_policy_reset", what: "x", dim: DVZ_DIM_X, expect: 0 },
    { op: "tick_policy_reset", what: "z", dim: DVZ_DIM_Z, expect: 0 },
    { op: "style_reset", what: "factory", expect: 0 },
    { op: "emit", frame: true, tag: "all_reset" }, { op: "state" }, { op: "selection" },
  );
  check(t > 2000, "style_ticks: drag script built");
  cases.push(runCase("style_ticks", ops));
}

// 7. Style and ticks set before the first frame of a fresh scene; the saved frame is a complete
// DRP2 stream for stream validation.
{
  const ops = [
    { op: "scene", w: W, h: H }, CAMERA, ...BOX_SETUP,
    CUSTOM_STYLE,
    { op: "tick_policy", what: "z 4 ticks", dim: DVZ_DIM_Z, target: 4, spacing: 30, expect: 0 },
    TICKS_X, TICKS_Y,
    { op: "turntable", id: "tt", eye: eyeFor(30, 20), target: TARGET, up: [0, 0, 1] }, { op: "bind", id: "tt", dims: DVZ_DIM_MASK_XYZ },
    { op: "emit", frame: true, save_style: true, tag: "first_frame" }, { op: "state" }, { op: "selection" },
  ];
  cases.push(runCase("style_ticks_first_frame", ops));
}

// WASM-only assertions on the recorded samples.
const byName = Object.fromEntries(cases.map((c) => [c.name, c]));
const states = (c) => c.samples.filter((s) => s.kind === "state");
{
  const s = states(byName.default_turntable);
  check(s.every((x) => x.status === 1), "default turntable: view state readable with a 3D view");
  check(Math.abs(s[0].values[2] - 3) < 1e-5 && Math.abs(s[0].values[30 + 14] + 3) < 1e-4, "default turntable: eye (0, 0, 3), view z -3", s[0].values.slice(0, 3));
  check(s[1].revision > s[0].revision && s[2].revision > s[1].revision, "default turntable: drag and wheel advance the view revision");
  check(s[1].values[0] !== s[0].values[0], "default turntable: drag moves the eye");
  const d0 = Math.hypot(...s[1].values.slice(0, 3));
  const d1 = Math.hypot(...s[2].values.slice(0, 3));
  check(Math.abs(d0 - 3) < 1e-4 && d1 < d0, "default turntable: orbit keeps distance, wheel dollies in", [d0, d1]);
}
{
  const s = states(byName.zup_turntable);
  check(s.every((x) => x.status === 1 && x.values[8] > 0.8), "z-up turntable: camera up stays close to +z");
  check(s.every((x, i) => i === 0 || x.revision > s[i - 1].revision), "z-up turntable: every drag advances the revision");
  for (const x of s) {
    const r = Math.hypot(x.values[0] - TARGET[0], x.values[1] - TARGET[1], x.values[2] - TARGET[2]);
    check(Math.abs(r - DIST) < 1e-3, "z-up turntable: orbit keeps the eye distance", r);
  }
}
{
  const sels = byName.orientations14.samples.filter((s) => s.kind === "selection");
  check(sels.length === 42 && sels.every((s) => s.status === 1 && s.sel_status === 0), "orientations: 42 selections prepared with status ok");
  const xs = sels.filter((s) => s.dim === DVZ_DIM_X);
  check(xs.every((s, i) => i === 0 || s.camera_revision > xs[i - 1].camera_revision), "orientations: every view prepares from a new camera revision");
}
{
  const c = byName.drag400;
  const xs = c.samples.filter((s) => s.kind === "selection" && s.dim === DVZ_DIM_X);
  // A frame is stale when the camera moved but the axes were prepared from an older camera.
  const st = states(c);
  let stale = 0;
  let moved = 0;
  let belowThreshold = 0;
  for (let i = 1; i < xs.length; i++) {
    const viewAdvanced = st[i].revision > st[i - 1].revision;
    const axesAdvanced = xs[i].camera_revision > xs[i - 1].camera_revision;
    if (viewAdvanced) moved++;
    else belowThreshold++;
    if (viewAdvanced && !axesAdvanced) stale++;
  }
  const keys = new Set(c.samples.filter((s) => s.kind === "selection").map((s) => `${s.dim}:${s.far_side}:${s.tick_edge}`));
  c.summary = { frames: xs.length - 1, camera_moved_frames: moved, frames_before_drag_threshold: belowThreshold, stale_frames: stale, distinct_far_side_tick_edge_keys: keys.size };
  check(xs.length === 401 && stale === 0, "drag400: 0 stale axes frames in 400 drag frames", c.summary);
  check(moved >= 390 && belowThreshold <= 10, "drag400: the camera moves on every frame after the drag threshold", c.summary);
  check(keys.size > 3, "drag400: the drag crosses far-side or tick-edge changes", c.summary);
}

// Style and tick assertions on the WASM side; tools/check_wasm_view3d.py compares them with native.
{
  const c = byName.style_ticks;
  const frameAt = Object.fromEntries(c.samples.filter((s) => s.kind === "frame").map((s) => [c.ops[s.op].tag, s.commands]));
  const selAfter = (tag) => {
    const opIndex = c.samples.find((s) => s.kind === "frame" && c.ops[s.op].tag === tag).op;
    return c.samples.filter((s) => s.kind === "selection" && s.op === opIndex + 1);
  };
  const writes = (cmds) => cmds.filter((x) => x.cmd === "WriteBuffer" || x.cmd === "WriteTexture");
  const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
  // Encoder, pass, command buffer and submission IDs are per frame; renumber them by first use.
  const TRANSIENT = new Set(["encoder_id", "pass_id", "command_buffer_id", "command_buffer_ids", "submission_id"]);
  const normalized = (cmds) => {
    const ids = new Map();
    const id = (v) => {
      if (!ids.has(String(v))) ids.set(String(v), ids.size);
      return `t${ids.get(String(v))}`;
    };
    return cmds.map((x) => {
      const y = { ...x };
      for (const key of Object.keys(y)) if (TRANSIENT.has(key)) y[key] = Array.isArray(y[key]) ? y[key].map(id) : id(y[key]);
      if (x.cmd === "BeginCommandEncoder" || x.cmd === "BeginRenderPass") y.id = id(x.id);
      return y;
    });
  };
  const uniform = new Set(frameAt.baseline.filter((x) => x.cmd === "CreateBuffer" && x.usage.includes("UNIFORM")).map((x) => x.id));

  check(FACTORY.ret === STYLE_VALUES && FACTORY.words[0] === 0 && FACTORY.words[1] === DVZ_SEGMENT_CAP_BUTT, "style factory: 9 floats, solid grid, butt cap", FACTORY);
  const factorySample = c.samples.find((s) => s.kind === "style_factory");
  check(factorySample && same(factorySample.colors, FACTORY.colors) && same(factorySample.values, FACTORY.values), "style factory is stable across calls");
  // The grid path starts with dash cap 0; the factory style sets BUTT on the solid grid, which
  // only changes that material word (native does the same). Geometry and colors must match.
  const geometry = (cmds) => writes(cmds).filter((x) => !uniform.has(x.buffer_id));
  check(geometry(frameAt.factory_style).length > 0 && geometry(frameAt.factory_style).every((w) => geometry(frameAt.baseline).some((b) => same(b, w))), "factory style rewrites the axes geometry and colors with the baseline bytes", geometry(frameAt.factory_style).length);
  // Switching between a solid and a dashed grid recreates the dash resources under new IDs, so
  // these two checks compare the uploaded bytes in order, without resource IDs.
  const content = (cmds) => writes(cmds).map((x) => [x.cmd, x.offset, x.size, x.data]);
  check(same(content(frameAt.factory_after_custom), content(frameAt.reset_after_custom)), "factory values through the flat ABI equal the native NULL default", content(frameAt.reset_after_custom).length);
  check(same(content(frameAt.custom_again), content(frameAt.custom_style)), "re-applying the custom style reproduces its bytes", content(frameAt.custom_style).length);
  check(!writes(frameAt.custom_style).every((w) => writes(frameAt.baseline).some((b) => same(b, w))), "custom style changes the emitted axes data");
  const sCustom = selAfter("custom_style");
  check(sCustom.every((s) => s.status === 1 && (s.flags & 1) === 1), "translucent pane color is pre-blended and reported", sCustom.map((s) => s.flags));
  check(same(normalized(frameAt.after_style_refusals), normalized(frameAt.custom_style_idle)), "style refusals leave the emitted frame unchanged");
  check(same(selAfter("after_style_refusals").map((s) => s.flags), sCustom.map((s) => s.flags)), "style refusals keep the selection flags");

  const sPolicy = selAfter("tick_policy");
  check(sPolicy[0].tick_target <= 3 && sPolicy[2].tick_target === 2 && sPolicy[1].tick_target > 6, "tick policy sets the per-axis tick target", sPolicy.map((s) => s.tick_target));
  check(same(normalized(frameAt.after_tick_policy_refusals), normalized(frameAt.tick_policy_idle)), "tick policy refusals leave the emitted frame unchanged");
  check(same(selAfter("after_tick_policy_refusals").map((s) => s.tick_target), sPolicy.map((s) => s.tick_target)), "tick policy refusals keep the tick targets");
  const sBase = selAfter("baseline");
  check(same(selAfter("tick_policy_defaults").map((s) => s.tick_target).slice(0, 2), sBase.map((s) => s.tick_target).slice(0, 2)), "explicit default policy and reset equal the default tick targets", [selAfter("tick_policy_defaults").map((s) => s.tick_target), sBase.map((s) => s.tick_target)]);

  check(!same(writes(frameAt.explicit_ticks), []), "explicit ticks rebuild the axes");
  check(same(normalized(frameAt.after_ticks_refusals), normalized(frameAt.explicit_ticks_idle)), "tick refusals leave the emitted frame unchanged");
  check(writes(frameAt.y_no_ticks).length > 0, "an explicit empty tick list rebuilds the axes");

  const sDrag = selAfter("after_drag");
  check(sDrag.every((s, i) => s.camera_revision > selAfter("y_no_ticks")[i].camera_revision), "drag with custom style and explicit ticks prepares from a newer camera");
  const sReset = selAfter("all_reset");
  check(sReset.every((s) => s.status === 1 && (s.flags & 1) === 0), "style reset drops the pre-blended pane flag", sReset.map((s) => s.flags));

  const first = byName.style_ticks_first_frame;
  const firstSel = first.samples.filter((s) => s.kind === "selection");
  check(firstSel.length === 3 && firstSel.every((s) => s.status === 1 && s.sel_status === 0 && (s.flags & 1) === 1), "style and ticks set before the first frame apply to it", firstSel.map((s) => [s.sel_status, s.flags, s.tick_target]));
  check(savedStyleStream !== null, "first styled frame saved");
}

// Lifecycle, events, payload invalidation, refusals and diagnostics (WASM only).
const failurePaths = {};
{
  const scene = Module._dvz_wasm_api_scene(640, 480);
  check(setCapabilities(scene) === 0, "failure scene capabilities");
  const figure = Module._dvz_wasm_api_figure(scene, 640, 480);
  const panel2d = Module._dvz_wasm_api_panel_full(figure);
  const figure3 = Module._dvz_wasm_api_figure(scene, 640, 480);
  const panel3d = Module._dvz_wasm_api_panel_full(figure3);
  const NaN32 = Number.NaN;

  const bad = Module._dvz_wasm_api_turntable(scene, NaN32, 0, 3, 0, 0, 0, 0, 1, 0);
  check(bad === 0 && hasDiagnostic(scene, "invalid WASM turntable view"), "refuse non-finite turntable view");
  const badType = Module._dvz_wasm_api_controller(scene, 3);
  check(badType === 0 && hasDiagnostic(scene, "unsupported WASM controller type"), "fly stays outside the generic WASM controller switch");

  const tt = Module._dvz_wasm_api_controller(scene, DVZ_CONTROLLER_TYPE.turntable);
  check(tt !== 0 && diagnostics(scene).length === 0, "default turntable creation clears diagnostics");
  check(Module._dvz_wasm_api_panel_bind_controller(panel3d, tt, DVZ_DIM_MASK_XY) === -1 && hasDiagnostic(scene, "WASM panel bind controller failed"), "refuse turntable bind without XYZ");
  check(Module._dvz_wasm_api_arcball_initial(tt, 0, 0, 0) === -1 && hasDiagnostic(scene, "WASM controller is not an arcball"), "refuse arcball initial on turntable");

  const out = Module._malloc(VIEW3D_FLOATS * 4);
  check(Module._dvz_wasm_api_panel_view3d_state(panel2d, out, VIEW3D_FLOATS, 0) === 0, "2D panel reports no 3D view (0), as natively");
  check(Module._dvz_wasm_api_panel_view3d_state(panel2d, out, VIEW3D_FLOATS - 1, 0) === -1 && hasDiagnostic(scene, "invalid WASM 3D view state output"), "refuse short view state output");
  check(Module._dvz_wasm_api_panel_view3d_state(panel2d, 0, VIEW3D_FLOATS, 0) === -1, "refuse NULL view state output");
  check(Module._dvz_wasm_api_panel_view3d_state(0, out, VIEW3D_FLOATS, 0) === -1, "refuse NULL panel handle");
  Module._free(out);

  check(Module._dvz_wasm_api_panel_set_data_box3d(panel2d, 0, 1, 0, 1, 0, 1, 1, 1, 1) === -1 && hasDiagnostic(scene, "WASM 3D DATA box refused"), "refuse data box on a 2D panel");
  check(Module._dvz_wasm_api_panel_axes3d(panel2d) === 0 && hasDiagnostic(scene, "WASM 3D axes refused"), "refuse 3D axes on a 2D panel");

  check(Module._dvz_wasm_api_panel_bind_controller(panel3d, tt, DVZ_DIM_MASK_XYZ) === 0, "bind default turntable");
  check(Module._dvz_wasm_api_panel_axes3d(panel3d) === 0 && hasDiagnostic(scene, "WASM 3D axes refused"), "refuse 3D axes without a data box");
  check(dataBox(panel3d).status === 0, "no data box before set");
  check(Module._dvz_wasm_api_panel_set_data_box3d(panel3d, -2, 5, 10, 14, -0.5, 30, 1, 1, 1) === 0, "set data box");
  const box0 = dataBox(panel3d);
  check(box0.status === 1 && JSON.stringify(box0.values) === JSON.stringify([-2, 5, 10, 14, -0.5, 30, 1, 1, 1]), "data box round trip", box0);
  check(Module._dvz_wasm_api_panel_set_data_box3d(panel3d, 5, -2, 10, 14, -0.5, 30, 1, 1, 1) === -1 && hasDiagnostic(scene, "WASM 3D DATA box refused"), "refuse reversed limits");
  check(Module._dvz_wasm_api_panel_set_data_box3d(panel3d, -2, 5, 10, 14, -0.5, 30, 0, 1, 1) === -1, "refuse zero box aspect");
  check(Module._dvz_wasm_api_panel_set_data_box3d(panel3d, -2, Number.POSITIVE_INFINITY, 10, 14, -0.5, 30, 1, 1, 1) === -1 && hasDiagnostic(scene, "invalid WASM 3D DATA box"), "refuse non-finite limits");
  check(JSON.stringify(dataBox(panel3d).values) === JSON.stringify(box0.values), "refusals leave the data box unchanged");
  const box9 = Module._malloc(8 * 8);
  check(Module._dvz_wasm_api_panel_data_box3d(panel3d, box9, 8) === -1, "refuse short data box output");
  Module._free(box9);

  const axes = Module._dvz_wasm_api_panel_axes3d(panel3d);
  check(axes !== 0, "create 3D axes");
  const axesAgain = Module._dvz_wasm_api_panel_axes3d(panel3d);
  check(axesAgain !== 0 && axesAgain !== axes, "second axes3d handle borrows the same panel-owned axes");
  check(selection(axes, DVZ_DIM_X).status === 0, "no selection before the first frame");
  check(Module._dvz_wasm_api_axes3d_set_parts(axes, 3, 7) === -1 && hasDiagnostic(scene, "invalid WASM 3D axes parts"), "refuse parts on an invalid dimension");
  check(Module._dvz_wasm_api_axes3d_set_parts(axes, DVZ_DIM_X, 8) === -1, "refuse unknown part bits");
  check(Module._dvz_wasm_api_axes3d_set_label(axes, 7, 0) === -1 && hasDiagnostic(scene, "invalid WASM 3D axes label dimension"), "refuse label on an invalid dimension");
  check(Module._dvz_wasm_api_axes3d_set_label(axes, DVZ_DIM_Z, 0) === 0, "NULL label clears the label");
  const zLabel = cstring("height");
  check(Module._dvz_wasm_api_axes3d_set_label(axesAgain, DVZ_DIM_Z, zLabel) === 0, "set label through the second handle");
  Module._free(zLabel);
  check(Module._dvz_wasm_api_axes3d_set_parts(axes, DVZ_DIM_Y, 1) === 0, "set parts");
  check(Module._dvz_wasm_api_axes3d_selection(axes, DVZ_DIM_X, 0, SELECTION_WORDS) === -1, "refuse NULL selection output");
  check(Module._dvz_wasm_api_axes3d_set_visible(0, 1) === -1, "refuse NULL axes handle");

  check(Module._dvz_wasm_api_emit(scene, figure3) === 0, "emit 3D axes frame", diagnostics(scene));
  const size0 = payloadSize(scene);
  const sel0 = selection(axes, DVZ_DIM_X);
  check(sel0.status === 1 && sel0.sel_status === 0, "selection after the first frame", sel0);

  // Text: the axes request MSDF; the module reports the realized atlas backend.
  const atlasCount = Module._dvz_wasm_api_text_atlases(scene, 0, 0);
  const atlasPtr = Module._malloc(Math.max(1, atlasCount) * 20);
  Module._dvz_wasm_api_text_atlases(scene, atlasPtr, atlasCount);
  const atlases = [];
  for (let i = 0; i < atlasCount; i++) atlases.push(Array.from(new Uint32Array(Module.HEAPU8.buffer, atlasPtr + 20 * i, 5)));
  Module._free(atlasPtr);
  failurePaths.text_atlases = atlases;
  check(atlases.some((a) => a[1] === DVZ_TEXT_ATLAS_BACKEND_MSDF), "axes3d text requests an MSDF atlas; the realized backend is reported", atlases);

  // Events: a pointer press invalidates the payload; the drag updates the next frame's axes.
  Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_PRESS, 320, 240, DVZ_POINTER_BUTTON_LEFT, 0, 1, 1000);
  check(payloadSize(scene) === 0, "pointer press invalidates the payload", size0);
  // The first move past the threshold starts the drag; later moves orbit.
  Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_MOVE, 340, 245, DVZ_POINTER_BUTTON_LEFT, 0, 1, 1016);
  Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_MOVE, 360, 250, DVZ_POINTER_BUTTON_LEFT, 0, 1, 1032);
  Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_RELEASE, 360, 250, DVZ_POINTER_BUTTON_LEFT, 0, 1, 1048);
  check(Module._dvz_wasm_api_emit(scene, figure3) === 0, "emit after drag");
  const sel1 = selection(axes, DVZ_DIM_X);
  check(sel1.camera_revision > sel0.camera_revision, "drag prepares the axes from a newer camera revision", [sel0.camera_revision, sel1.camera_revision]);

  // Visibility and clearing the box: the axes stop drawing, retained state stays valid.
  check(Module._dvz_wasm_api_axes3d_set_visible(axes, 0) === 0 && Module._dvz_wasm_api_emit(scene, figure3) === 0, "hide axes and emit");
  check(Module._dvz_wasm_api_axes3d_set_visible(axes, 1) === 0, "show axes");
  check(Module._dvz_wasm_api_panel_clear_data_box3d(panel3d) === 0 && dataBox(panel3d).status === 0, "clear data box");
  check(Module._dvz_wasm_api_emit(scene, figure3) === 0, "emit after clearing the box", diagnostics(scene));
  const sel2 = selection(axes, DVZ_DIM_X);
  failurePaths.selection_after_clear = sel2;
  check(sel2.status === 0 || sel2.sel_status === 3, "cleared box reports no data box or no selection", sel2);

  // Panzoom and arcball behave as before beside the new controller.
  const pz = Module._dvz_wasm_api_controller(scene, DVZ_CONTROLLER_TYPE.panzoom);
  check(Module._dvz_wasm_api_panel_bind_controller(panel2d, pz, DVZ_DIM_MASK_XY) === 0, "panzoom still binds on a 2D panel");
  check(Module._dvz_wasm_api_emit(scene, figure) === 0, "2D panzoom frame still emits");

  // Layout probe refusals.
  check(Module._dvz_wasm_api_layout_probe(99, 0, 0) === -1 && Module._dvz_wasm_api_layout_probe_name(99, -1) === 0, "layout probe refuses an unknown record");
  check(Module._dvz_wasm_api_layout_probe(0, Module._malloc(4), 1) === -1, "layout probe refuses a short output");

  Module._dvz_wasm_api_scene_destroy(scene);
  // Lifecycle: a fresh scene after destruction starts clean.
  const scene2 = Module._dvz_wasm_api_scene(320, 240);
  check(scene2 !== 0 && diagnostics(scene2).length === 0, "new scene after destroy starts clean");
  Module._dvz_wasm_api_scene_destroy(scene2);
}

// Style and tick wrappers: handle and output refusals, lifecycle with a cleared box (WASM only).
{
  const scene = Module._dvz_wasm_api_scene(640, 480);
  check(setCapabilities(scene) === 0, "style failure scene capabilities");
  const figure = Module._dvz_wasm_api_figure(scene, 640, 480);
  const panel = Module._dvz_wasm_api_panel_full(figure);
  const tt = Module._dvz_wasm_api_controller(scene, DVZ_CONTROLLER_TYPE.turntable);
  check(Module._dvz_wasm_api_panel_bind_controller(panel, tt, DVZ_DIM_MASK_XYZ) === 0, "style failure scene: bind turntable");
  check(Module._dvz_wasm_api_panel_set_data_box3d(panel, -1, 1, -1, 1, -1, 1, 1, 1, 1) === 0, "style failure scene: data box");
  const axes = Module._dvz_wasm_api_panel_axes3d(panel);
  check(axes !== 0, "style failure scene: axes");

  const nullHandle = [
    ["set_style", () => setStyle(0, CUSTOM_STYLE)],
    ["reset_style", () => Module._dvz_wasm_api_axes3d_reset_style(0)],
    ["set_tick_policy", () => Module._dvz_wasm_api_axes3d_set_tick_policy(0, DVZ_DIM_X, 4, 30)],
    ["reset_tick_policy", () => Module._dvz_wasm_api_axes3d_reset_tick_policy(0, DVZ_DIM_X)],
    ["set_ticks", () => setTicks(0, TICKS_X)],
    ["clear_ticks", () => Module._dvz_wasm_api_axes3d_clear_ticks(0, DVZ_DIM_X)],
  ];
  for (const [label, call] of nullHandle) check(call() === -1, `refuse NULL axes handle: ${label}`);

  const colors = Module._malloc(STYLE_COLORS);
  const values = Module._malloc(STYLE_VALUES * 4);
  const words = Module._malloc(STYLE_WORDS * 4);
  check(Module._dvz_wasm_api_axes3d_style(colors, STYLE_COLORS - 1, values, STYLE_VALUES, words, STYLE_WORDS) === -1, "style factory refuses a short color output");
  check(Module._dvz_wasm_api_axes3d_style(colors, STYLE_COLORS, values, STYLE_VALUES - 1, words, STYLE_WORDS) === -1, "style factory refuses a short float output");
  check(Module._dvz_wasm_api_axes3d_style(colors, STYLE_COLORS, values, STYLE_VALUES, words, STYLE_WORDS - 1) === -1, "style factory refuses a short word output");
  check(Module._dvz_wasm_api_axes3d_style(0, STYLE_COLORS, values, STYLE_VALUES, words, STYLE_WORDS) === -1, "style factory refuses a NULL output");
  check(Module._dvz_wasm_api_axes3d_style(colors, STYLE_COLORS, values, STYLE_VALUES, words, STYLE_WORDS) === STYLE_VALUES, "style factory writes into exact-size outputs");
  Module._free(colors);
  Module._free(values);
  Module._free(words);

  check(Module._dvz_wasm_api_emit(scene, figure) === 0, "style failure scene: first frame");
  check(setStyle(axes, CUSTOM_STYLE) === 0 && payloadSize(scene) === 0, "a style update invalidates the payload");
  check(Module._dvz_wasm_api_emit(scene, figure) === 0, "style failure scene: styled frame");
  check(setTicks(axes, TICKS_X) === 0 && payloadSize(scene) === 0, "a tick update invalidates the payload");
  // The axes stay panel-owned while the box is cleared: setters still apply, nothing is drawn.
  check(Module._dvz_wasm_api_panel_clear_data_box3d(panel) === 0, "style failure scene: clear the box");
  check(Module._dvz_wasm_api_axes3d_set_tick_policy(axes, DVZ_DIM_Z, 3, 40) === 0 && Module._dvz_wasm_api_axes3d_reset_style(axes) === 0, "setters apply while the box is cleared");
  check(Module._dvz_wasm_api_emit(scene, figure) === 0, "emit with cleared box after style and tick updates", diagnostics(scene));
  check(Module._dvz_wasm_api_panel_set_data_box3d(panel, -1, 1, -1, 1, -1, 1, 1, 1, 1) === 0 && Module._dvz_wasm_api_emit(scene, figure) === 0, "restoring the box draws the axes again");
  const sel = selection(axes, DVZ_DIM_Z);
  check(sel.status === 1 && sel.sel_status === 0 && sel.tick_target <= 3, "tick policy set while the box was cleared applies after restoring it", sel);
  Module._dvz_wasm_api_scene_destroy(scene);
}

// wasm32 layout of the probed records.
const layout = [];
for (let r = 0; ; r++) {
  const words = Module._dvz_wasm_api_layout_probe(r, 0, 0);
  if (words < 0) break;
  const ptr = Module._malloc(words * 4);
  Module._dvz_wasm_api_layout_probe(r, ptr, words);
  const w = Array.from(new Uint32Array(Module.HEAPU8.buffer, ptr, words));
  Module._free(ptr);
  const fields = [];
  for (let f = 0; f < w[2]; f++) {
    fields.push({ name: Module.UTF8ToString(Module._dvz_wasm_api_layout_probe_name(r, f)), offset: w[3 + 2 * f], size: w[4 + 2 * f] });
  }
  layout.push({ name: Module.UTF8ToString(Module._dvz_wasm_api_layout_probe_name(r, -1)), size: w[0], align: w[1], fields });
}
check(layout.length === 5, "layout probe reports five records", layout.map((r) => r.name));

const report = {
  schema: "datoviz.wasm_view3d_probe.v1",
  module: modulePath,
  layout: { abi: "wasm32", pointer_size: 4, records: layout },
  cases,
  failure_paths: failurePaths,
  checks,
  failures,
};
if (outPath) await writeFile(outPath, `${JSON.stringify(report)}\n`, "utf8");
// Debug JSON of the default-view 3D axes frame, for stream checks outside this probe.
if (streamOutPath && savedStream !== null) await writeFile(streamOutPath, `${savedStream}\n`, "utf8");
// Complete DRP2 stream of the first frame with a custom style and explicit ticks.
if (styleStreamOutPath && savedStyleStream !== null) await writeFile(styleStreamOutPath, `${savedStyleStream}\n`, "utf8");
console.log(`wasm_view3d_probe: ${checks.length - failures}/${checks.length} checks passed`);
for (const c of cases) if (c.summary) console.log(`${c.name}: ${JSON.stringify(c.summary)}`);
process.exit(failures === 0 ? 0 : 1);
