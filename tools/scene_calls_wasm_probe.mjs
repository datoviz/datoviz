#!/usr/bin/env node
// Apply a scene-call packet in the WASM module under Node and write the DRP2 packets it emits.
//
// Usage:
//   node tools/scene_calls_wasm_probe.mjs --packet P --arena A --out DIR
//        [--view P A]... [--drag X0 Y0 X1 Y1] [--wheel X Y DY] [--click X Y] [--select ID]
//        [--module build-wasm-scene/wasm/datoviz_wasm_scene.mjs]
//
// Writes DIR/drp2_{setup,update,frame}.{packet,arena} for the initial emission, DIR/step<N>/...
// after each view, drag or wheel step, DIR/view<N>.{packet,arena} for polled view packets, and
// prints a JSON summary. `--select ID` makes another figure of the packet the displayed input
// figure; later steps emit and route input through it. Each emission records its diagnostics with
// their severity. Capabilities match tools/scene_calls_native.py PAGE_CAPS. Like the browser
// player, each selected figure is presented at the recorded SessionInfo logical size and device
// scale (dvz_wasm_api_resize), and pointer input carries that device scale.

import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { dirname, join, resolve } from "node:path";
import { pathToFileURL } from "node:url";

import {
  DVZ_SCENE_CALLS_HEADER_SIZE,
  DVZ_SCENE_CALLS_RECORD_SIZE,
  applySceneCallBytes,
  checkSceneCallsPacketDigest,
  checkSceneCallsRuntime,
  pollSceneCallBytes,
  sceneCallsFigureId,
  sceneCallsFraming,
  sceneCallsLogicalSize,
  sceneCallsPresentation,
} from "../web/wasm/scene_calls.js";
import { DVZ_SCENE_CALL_NAMES, DVZ_SCENE_CALLS_SESSION_INFO_SLOTS } from "../web/wasm/scene_call_ids.js";

const PAGE_CAPS = [8192, 4, 8, 256 * 1024 * 1024, 256, 4, 1, 8, 1];
const KINDS = { 1: "setup", 2: "update", 3: "frame" };
const POINTER = { RELEASE: 0, PRESS: 1, MOVE: 2, CLICK: 3 };
const BUTTON_LEFT = 1;

function parseArgs(argv) {
  const args = { views: [], steps: [], module: "build-wasm-scene/wasm/datoviz_wasm_scene.mjs" };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--packet") args.packet = argv[++i];
    else if (a === "--arena") args.arena = argv[++i];
    else if (a === "--out") args.out = argv[++i];
    else if (a === "--module") args.module = argv[++i];
    else if (a === "--view") args.steps.push({ kind: "view", packet: argv[++i], arena: argv[++i] });
    else if (a === "--drag") args.steps.push({ kind: "drag", p: argv.slice(i + 1, i + 5).map(Number) }), i += 4;
    else if (a === "--wheel") args.steps.push({ kind: "wheel", p: argv.slice(i + 1, i + 4).map(Number) }), i += 3;
    else if (a === "--click") args.steps.push({ kind: "click", p: argv.slice(i + 1, i + 3).map(Number) }), i += 2;
    else if (a === "--select") args.steps.push({ kind: "select", id: Number(argv[++i]) });
    else throw new Error(`unknown argument ${a}`);
  }
  return args;
}

const args = parseArgs(process.argv.slice(2));
const modulePath = resolve(args.module);
const { default: createModule } = await import(pathToFileURL(modulePath).href);
const Module = await createModule({ locateFile: (path) => join(dirname(modulePath), path) });

const sha = (bytes) => createHash("sha256").update(bytes).digest("hex");

function requireOk(condition, message) {
  if (!condition) throw new Error(message);
}

function diagnostics(scene) {
  const out = [];
  for (let i = 0; i < Module._dvz_wasm_api_diagnostic_count(scene); i++) {
    const ptr = Module._dvz_wasm_api_diagnostic(scene, i);
    out.push(ptr ? Module.UTF8ToString(ptr) : "");
  }
  return out;
}

function newScene(width, height) {
  const scene = Module._dvz_wasm_api_scene(width, height);
  requireOk(scene !== 0, "scene creation failed");
  requireOk(Module._dvz_wasm_api_set_capabilities(scene, ...PAGE_CAPS) === 0, "capabilities rejected");
  return scene;
}

function writePackets(dir, scene, figure) {
  requireOk(Module._dvz_wasm_api_emit_packets(scene, figure) === 0,
    `emit failed: ${diagnostics(scene).join("; ")}`);
  mkdirSync(dir, { recursive: true });
  const summary = { diagnostics: severityDiagnostics(scene), text_atlases: textAtlases(scene) };
  for (const [kind, name] of Object.entries(KINDS)) {
    const k = Number(kind);
    const p = Module._dvz_wasm_api_packet_ptr(scene, k);
    const ps = Module._dvz_wasm_api_packet_size(scene, k);
    const a = Module._dvz_wasm_api_packet_arena_ptr(scene, k);
    const as = Module._dvz_wasm_api_packet_arena_size(scene, k);
    const packet = p ? Module.HEAPU8.slice(p, p + ps) : new Uint8Array();
    const arena = a ? Module.HEAPU8.slice(a, a + as) : new Uint8Array();
    writeFileSync(join(dir, `drp2_${name}.packet`), packet);
    writeFileSync(join(dir, `drp2_${name}.arena`), arena);
    summary[name] = {
      packet_bytes: packet.byteLength, arena_bytes: arena.byteLength,
      packet_sha256: sha(packet), arena_sha256: sha(arena),
    };
  }
  requireOk(Module._dvz_wasm_api_release_packets(scene) === 0, "release failed");
  return summary;
}

const SEVERITY = { 0: "fatal", 1: "recoverable", 2: "warning", 3: "info" };

function severityDiagnostics(scene) {
  const out = [];
  for (let i = 0; i < Module._dvz_wasm_api_diagnostic_count(scene); i++) {
    const ptr = Module._dvz_wasm_api_diagnostic(scene, i);
    out.push({
      severity: SEVERITY[Module._dvz_wasm_api_diagnostic_severity(scene, i)] ?? "unknown",
      message: ptr ? Module.UTF8ToString(ptr) : "",
    });
  }
  return out;
}

// Realized text atlases: font source, requested and realized backend, em (px), glyph count.
function textAtlases(scene) {
  const count = Module._dvz_wasm_api_text_atlases(scene, 0, 0);
  if (count <= 0) return [];
  const ptr = Module._malloc(count * 20);
  try {
    Module._dvz_wasm_api_text_atlases(scene, ptr, count);
    const w = Module.HEAPU32.slice(ptr / 4, ptr / 4 + count * 5);
    const out = [];
    for (let i = 0; i < w.length; i += 5) {
      out.push({ font_source: w[i], requested: w[i + 1], realized: w[i + 2], em_px: w[i + 3] / 1000, glyphs: w[i + 4] });
    }
    return out;
  } finally {
    Module._free(ptr);
  }
}

// Panel ids named by the records of a view packet (each view call starts with its panel id).
function viewPanels(packet) {
  const { records, view } = sceneCallsFraming(packet);
  return [...new Set(records.map((r) => Number(view.getBigUint64(r.body, true))))].sort((a, b) => a - b);
}

let deviceScale = 1;

function pointer(scene, type, x, y, t) {
  requireOk(Module._dvz_wasm_api_pointer(scene, type, x, y, BUTTON_LEFT, 0, deviceScale, t) === 0, "pointer failed");
}

// Present a selected figure as the browser player does (scene.js sceneCallsFigure).
function present(scene, handle, figureId) {
  const p = sceneCallsPresentation(packet, figureId, PAGE_CAPS[0]);
  requireOk(Module._dvz_wasm_api_resize(scene, handle, p.logicalWidth, p.logicalHeight,
    p.framebufferWidth, p.framebufferHeight, p.deviceScale, p.deviceScale) === 0,
    `resize failed: ${diagnostics(scene).join("; ")}`);
  deviceScale = p.deviceScale;
  return p;
}

function negatives(packet, arena, size) {
  const results = {};
  const check = (label, bytes, expected) => {
    const scene = newScene(size.width, size.height);
    const status = applySceneCallBytes(Module, scene, bytes, arena);
    const diag = diagnostics(scene).join("; ");
    // A rejected packet leaves the session unbuilt: the valid packet still applies afterwards.
    const after = applySceneCallBytes(Module, scene, packet, arena);
    results[label] = { status, diagnostic: diag, valid_after: after };
    requireOk(status === expected, `${label}: status ${status}, expected ${expected} (${diag})`);
    requireOk(after === 0, `${label}: valid packet failed after rejection: ${diagnostics(scene).join("; ")}`);
    Module._dvz_wasm_api_scene_destroy(scene);
  };
  const bad = (mutate) => { const b = packet.slice(); mutate(b); return b; };
  check("bad_magic", bad((b) => { b[0] ^= 0xff; }), -1);
  check("truncated", packet.slice(0, packet.byteLength - 8), -1);
  const info = DVZ_SCENE_CALLS_HEADER_SIZE + DVZ_SCENE_CALLS_RECORD_SIZE;
  const second = info + 8 * DVZ_SCENE_CALLS_SESSION_INFO_SLOTS;
  check("unknown_call", bad((b) => { new DataView(b.buffer).setUint32(second, 0x7777, true); }), -1);
  check("update_kind", bad((b) => { new DataView(b.buffer).setUint16(14, 2, true); }), -1);
  check("digest_mismatch", bad((b) => { b[info] ^= 1; }), -1);
  // The previous reviewed schema (before flag masks and the SessionInfo version) is refused.
  const old = "9c89b3081e349e3ca625f2ca27ccb6f01bcb9e9b5c4435f607a60317f24be3dc";
  check("old_schema_digest", bad((b) => {
    for (let i = 0; i < 32; i++) b[info + i] = parseInt(old.slice(2 * i, 2 * i + 2), 16);
  }), -1);
  const versionAt = info + 8 * (DVZ_SCENE_CALLS_SESSION_INFO_SLOTS - 1);
  check("datoviz_version_newer", bad((b) => {
    const v = new DataView(b.buffer);
    v.setBigUint64(versionAt, v.getBigUint64(versionAt, true) + (1n << 16n), true);
  }), -1);
  check("datoviz_version_missing", bad((b) => { new DataView(b.buffer).setBigUint64(versionAt, 0n, true); }), -1);
  // dvz_figure flags (last body slot) are reserved: any bit is refused before objects exist.
  const figure = sceneCallsFraming(packet).records.find((r) => DVZ_SCENE_CALL_NAMES[r.callId] === "dvz_figure");
  check("figure_reserved_flag", bad((b) => {
    new DataView(b.buffer).setBigUint64(figure.body + figure.bodySize - 8, 1n, true);
  }), -1);
  return results;
}

const packet = new Uint8Array(readFileSync(args.packet));
const arena = new Uint8Array(readFileSync(args.arena));
const size = sceneCallsLogicalSize(packet);
// The module and the page constants must come from the same schema, and so must the packet.
const runtime = checkSceneCallsRuntime(Module);
checkSceneCallsPacketDigest(runtime, packet);
const scene = newScene(size.width, size.height);
const status = applySceneCallBytes(Module, scene, packet, arena);
requireOk(status === 0, `apply failed (${status}): ${diagnostics(scene).join("; ")}`);
const figureId = sceneCallsFigureId(packet);
let figure = Module._dvz_wasm_api_scene_calls_figure(scene, figureId);
requireOk(figure !== 0, `figure ${figureId}: ${diagnostics(scene).join("; ")}`);
requireOk(Module._dvz_wasm_api_scene_calls_figure(scene, figureId) === figure, "figure handle not stable");
requireOk(applySceneCallBytes(Module, scene, packet, arena) === -1, "second build accepted");
const presentation = present(scene, figure, figureId);

const summary = {
  presentation,
  module_sha256: sha(readFileSync(modulePath.replace(/\.mjs$/, ".wasm"))),
  runtime,
  logical_size: size, figure_id: figureId, initial: writePackets(args.out, scene, figure), steps: [],
};
let t = 1000;
args.steps.forEach((step, index) => {
  const entry = { kind: step.kind };
  if (step.kind === "view") {
    const vp = new Uint8Array(readFileSync(step.packet));
    const va = new Uint8Array(readFileSync(step.arena));
    entry.status = applySceneCallBytes(Module, scene, vp, va);
    requireOk(entry.status === 0, `view apply failed: ${diagnostics(scene).join("; ")}`);
  } else if (step.kind === "drag") {
    const [x0, y0, x1, y1] = step.p;
    pointer(scene, POINTER.PRESS, x0, y0, t += 16);
    for (let s = 1; s <= 8; s++) {
      pointer(scene, POINTER.MOVE, x0 + (x1 - x0) * s / 8, y0 + (y1 - y0) * s / 8, t += 16);
    }
    pointer(scene, POINTER.RELEASE, x1, y1, t += 16);
  } else if (step.kind === "wheel") {
    const [x, y, dy] = step.p;
    requireOk(Module._dvz_wasm_api_wheel(scene, x, y, 0, dy, 0, deviceScale, t += 16) === 0, "wheel failed");
  } else if (step.kind === "select") {
    const handle = Module._dvz_wasm_api_scene_calls_figure(scene, step.id);
    requireOk(handle !== 0, `select figure ${step.id}: ${diagnostics(scene).join("; ")}`);
    entry.figure_id = step.id;
    entry.handle = handle;
    figure = handle;
    entry.presentation = present(scene, figure, step.id);
  } else if (step.kind === "click") {
    const [x, y] = step.p;
    pointer(scene, POINTER.CLICK, x, y, t += 16);
    entry.pending_queries = Module._dvz_wasm_api_query_pending_count(scene);
    requireOk(entry.pending_queries > 0, "click queued no pick query");
    requireOk(Module._dvz_wasm_api_emit_query_packets(scene, figure) === 0,
      `query emit failed: ${diagnostics(scene).join("; ")}`);
    entry.query_active = Module._dvz_wasm_api_query_active(scene);
    entry.readback_size = Module._dvz_wasm_api_query_readback_size(scene);
    Module._dvz_wasm_api_release_packets(scene);
  }
  if (step.kind !== "click") {
    const view = pollSceneCallBytes(Module, scene);
    if (view !== null) {
      writeFileSync(join(args.out, `view${index}.packet`), view.packet);
      writeFileSync(join(args.out, `view${index}.arena`), view.arena);
      entry.view_packet = {
        packet_bytes: view.packet.byteLength, packet_sha256: sha(view.packet), panels: viewPanels(view.packet),
      };
    }
    entry.packets = writePackets(join(args.out, `step${index}`), scene, figure);
  }
  summary.steps.push(entry);
});
summary.negatives = negatives(packet, arena, size);
Module._dvz_wasm_api_scene_destroy(scene);
writeFileSync(join(args.out, "wasm.json"), JSON.stringify(summary, null, 1) + "\n");
console.log(JSON.stringify(summary, null, 1));
