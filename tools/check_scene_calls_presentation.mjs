#!/usr/bin/env node
// Check how the browser player reads the recorded presentation of a scene-call build packet
// (web/wasm/scene_calls.js sceneCallsPresentation): the accepted sizes and scales, and the
// refusals for malformed or incompatible SessionInfo and figure records. No GPU, no WASM.
//
// Usage: node tools/check_scene_calls_presentation.mjs PACKET [FIGURE_ID]
// The packet must be a valid build packet whose first figure has the SessionInfo logical size.
// Prints a JSON report and exits 1 if any case is not refused or accepted as expected.

import { readFileSync } from "node:fs";

import {
  DVZ_SCENE_CALLS_HEADER_SIZE,
  DVZ_SCENE_CALLS_RECORD_SIZE,
  sceneCallsFraming,
  sceneCallsPresentation,
} from "../web/wasm/scene_calls.js";
import { DVZ_SCENE_CALL_NAMES } from "../web/wasm/scene_call_ids.js";

const packet = new Uint8Array(readFileSync(process.argv[2]));
const info = DVZ_SCENE_CALLS_HEADER_SIZE + DVZ_SCENE_CALLS_RECORD_SIZE;
const figure = sceneCallsFraming(packet).records.find((r) => DVZ_SCENE_CALL_NAMES[r.callId] === "dvz_figure");
const figureId = process.argv[3] !== undefined ? Number(process.argv[3]) : undefined;

const mutate = (edit) => {
  const bytes = packet.slice();
  edit(new DataView(bytes.buffer));
  return bytes;
};
const scale = (value) => mutate((v) => v.setFloat32(info + 48, value, true));

const base = sceneCallsPresentation(packet, figureId);
const cases = [
  // [label, packet, maxDimension, expected error fragment or null for acceptance]
  ["valid", packet, Infinity, null],
  ["scale_2", scale(2), Infinity, null],
  ["scale_1_5", scale(1.5), Infinity, null],
  ["scale_zero", scale(0), Infinity, "positive finite device scale"],
  ["scale_negative", scale(-1), Infinity, "positive finite device scale"],
  ["scale_nan", scale(Number.NaN), Infinity, "positive finite device scale"],
  ["scale_infinite", scale(Number.POSITIVE_INFINITY), Infinity, "positive finite device scale"],
  ["scale_high_half", mutate((v) => v.setUint32(info + 52, 1, true)), Infinity, "nonzero high half"],
  ["width_zero", mutate((v) => v.setBigUint64(info + 32, 0n, true)), Infinity, "positive logical size"],
  ["figure_width_mismatch", mutate((v) => v.setBigUint64(figure.body + 16, BigInt(base.logicalWidth + 1), true)),
    Infinity, "scene-call replay presents a figure only at the recorded session size"],
  ["figure_height_mismatch", mutate((v) => v.setBigUint64(figure.body + 24, BigInt(base.logicalHeight * 2), true)),
    Infinity, "scene-call replay presents a figure only at the recorded session size"],
  ["backing_store_over_limit", scale(64), 8192, "outside this device's 2D texture limit"],
  ["unknown_figure", packet, Infinity, "creates no figure 999999"],
];

const results = [];
let ok = true;
for (const [label, bytes, maxDimension, expected] of cases) {
  let outcome;
  try {
    const p = sceneCallsPresentation(bytes, label === "unknown_figure" ? 999999 : (figureId ?? undefined), maxDimension);
    outcome = { accepted: p };
  } catch (error) {
    outcome = { refused: String(error.message) };
  }
  const good = expected === null
    ? outcome.accepted !== undefined
    : outcome.refused !== undefined && outcome.refused.includes(expected);
  ok &&= good;
  results.push({ label, expected: expected ?? "accept", ...outcome, ok: good });
}
// Accepted scales give backing store = round(logical x scale).
for (const r of results.filter((x) => x.accepted)) {
  const p = r.accepted;
  const sizeOk = p.framebufferWidth === Math.round(p.logicalWidth * p.deviceScale) &&
    p.framebufferHeight === Math.round(p.logicalHeight * p.deviceScale);
  r.backing_store_ok = sizeOk;
  ok &&= sizeOk;
}
console.log(JSON.stringify({ packet: process.argv[2], pass: ok, results }, null, 1));
process.exit(ok ? 0 : 1);
