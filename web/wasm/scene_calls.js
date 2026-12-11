// Scene-call player helpers (browser scene-call transport, stage 1).
//
// The page passes packet bytes to the WASM module and never decodes call bodies or struct
// layouts: the C session validates and applies every call. These helpers only read the fixed
// packet framing (56-byte header, 32-byte record prefixes) to find the figure id and the
// SessionInfo logical size, and move bytes in and out of the WASM heap.

import { DVZ_SCENE_CALL_NAMES } from "./scene_call_ids.js";

export const DVZ_SCENE_CALLS_MAGIC = "DVSCALL\0";
export const DVZ_SCENE_CALLS_HEADER_SIZE = 56;
export const DVZ_SCENE_CALLS_RECORD_SIZE = 32;
export const DVZ_SCENE_CALLS_PACKET_BUILD = 1;
export const DVZ_SCENE_CALLS_PACKET_VIEW = 3;
export const DVZ_SCENE_CALLS_SESSION_INFO_ID = 0xFFFF0001;
// Kind value of the existing packet accessors that returns the last polled view packet.
export const DVZ_SCENE_CALLS_VIEW_PACKET_KIND = 0x5343;

const FIGURE_CALL_ID = Number(
  Object.entries(DVZ_SCENE_CALL_NAMES).find(([, name]) => name === "dvz_figure")[0]);

function bytesOf(data) {
  if (data instanceof Uint8Array) return data;
  if (data instanceof ArrayBuffer) return new Uint8Array(data);
  if (ArrayBuffer.isView(data)) return new Uint8Array(data.buffer, data.byteOffset, data.byteLength);
  throw new TypeError("scene-call packets must be bytes");
}

function u64(view, offset) {
  const value = view.getBigUint64(offset, true);
  if (value > BigInt(Number.MAX_SAFE_INTEGER)) throw new RangeError("scene-call value too large");
  return Number(value);
}

// Read the packet framing. Throws on a malformed header; the C session repeats every check.
export function sceneCallsFraming(packet) {
  const bytes = bytesOf(packet);
  if (bytes.byteLength < DVZ_SCENE_CALLS_HEADER_SIZE) throw new Error("scene-call packet too short");
  const magic = new TextDecoder().decode(bytes.subarray(0, 8));
  if (magic !== DVZ_SCENE_CALLS_MAGIC) throw new Error("not a scene-call packet");
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  const header = {
    versionMajor: view.getUint16(10, true),
    versionMinor: view.getUint16(12, true),
    kind: view.getUint16(14, true),
    recordCount: view.getUint32(20, true),
    recordBytes: u64(view, 24),
    arenaSize: u64(view, 32),
    epoch: u64(view, 40),
    sequence: u64(view, 48),
  };
  const records = [];
  let offset = DVZ_SCENE_CALLS_HEADER_SIZE;
  for (let i = 0; i < header.recordCount; i++) {
    if (offset + DVZ_SCENE_CALLS_RECORD_SIZE > bytes.byteLength) throw new Error("truncated record");
    const callId = view.getUint32(offset, true);
    const bodySize = view.getUint32(offset + 8, true);
    const body = offset + DVZ_SCENE_CALLS_RECORD_SIZE;
    if (body + bodySize > bytes.byteLength) throw new Error("truncated record body");
    records.push({ callId, name: DVZ_SCENE_CALL_NAMES[callId] ?? `call ${callId}`, body, bodySize });
    offset = body + ((bodySize + 7) & ~7);
  }
  return { header, records, view };
}

// Return the object id of the first figure a build packet creates.
export function sceneCallsFigureId(packet) {
  const { records, view } = sceneCallsFraming(packet);
  const record = records.find((r) => r.callId === FIGURE_CALL_ID);
  if (record === undefined || record.bodySize < 8) throw new Error("build packet creates no figure");
  return u64(view, record.body);
}

// Return the logical size declared by SessionInfo.
export function sceneCallsLogicalSize(packet) {
  const { records, view } = sceneCallsFraming(packet);
  const info = records[0];
  if (info === undefined || info.callId !== DVZ_SCENE_CALLS_SESSION_INFO_ID || info.bodySize < 48) {
    throw new Error("build packet has no SessionInfo");
  }
  return { width: u64(view, info.body + 32), height: u64(view, info.body + 40) };
}

function withHeapCopy(Module, data, callback) {
  const bytes = bytesOf(data);
  if (bytes.byteLength === 0) return callback(0, 0);
  const ptr = Module._malloc(bytes.byteLength);
  if (ptr === 0) throw new Error("WASM allocation failed for scene-call bytes");
  try {
    Module.HEAPU8.set(bytes, ptr);
    return callback(ptr, bytes.byteLength);
  } finally {
    Module._free(ptr);
  }
}

export function hasSceneCallsApi(Module) {
  return typeof Module._dvz_wasm_api_scene_calls_apply === "function" &&
    typeof Module._dvz_wasm_api_scene_calls_figure === "function" &&
    typeof Module._dvz_wasm_api_scene_calls_poll_view === "function";
}

// Apply one packet to a WASM scene. Returns 0, -1 (rejected before mutation) or -2 (diverged).
export function applySceneCallBytes(Module, scene, packet, arena = new Uint8Array()) {
  return withHeapCopy(Module, packet, (packetPtr, packetSize) =>
    withHeapCopy(Module, arena, (arenaPtr, arenaSize) =>
      Module._dvz_wasm_api_scene_calls_apply(scene, packetPtr, packetSize, arenaPtr, arenaSize)));
}

// Return the view packet produced since the last poll, or null.
export function pollSceneCallBytes(Module, scene) {
  const status = Module._dvz_wasm_api_scene_calls_poll_view(scene);
  if (status < 0) throw new Error("dvz_wasm_api_scene_calls_poll_view failed");
  if (status === 0) return null;
  const kind = DVZ_SCENE_CALLS_VIEW_PACKET_KIND;
  const copy = (ptr, size) => ptr !== 0 ? Module.HEAPU8.slice(ptr, ptr + size) : new Uint8Array();
  return {
    packet: copy(Module._dvz_wasm_api_packet_ptr(scene, kind), Module._dvz_wasm_api_packet_size(scene, kind)),
    arena: copy(
      Module._dvz_wasm_api_packet_arena_ptr(scene, kind),
      Module._dvz_wasm_api_packet_arena_size(scene, kind)),
  };
}
