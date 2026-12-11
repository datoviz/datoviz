// Scene-call player helpers (browser scene-call transport, stage 1).
//
// The page passes packet bytes to the WASM module and never decodes call bodies or struct
// layouts: the C session validates and applies every call. These helpers only read the fixed
// packet framing (56-byte header, 32-byte record prefixes) to find the figure id, the recorded
// figure size and the SessionInfo presentation, and move bytes in and out of the WASM heap.

import {
  DVZ_SCENE_CALL_NAMES,
  DVZ_SCENE_CALLS_GENERATOR_VERSION,
  DVZ_SCENE_CALLS_GROUPS,
  DVZ_SCENE_CALLS_SCHEMA_DIGEST,
  DVZ_SCENE_CALLS_SESSION_INFO_SLOTS,
} from "./scene_call_ids.js";

export const DVZ_SCENE_CALLS_MAGIC = "DVSCALL\0";
export const DVZ_SCENE_CALLS_HEADER_SIZE = 56;
export const DVZ_SCENE_CALLS_RECORD_SIZE = 32;
export const DVZ_SCENE_CALLS_PACKET_BUILD = 1;
export const DVZ_SCENE_CALLS_PACKET_VIEW = 3;
export const DVZ_SCENE_CALLS_SESSION_INFO_ID = 0xFFFF0001;
// Kind value of the existing packet accessors that returns the last polled view packet.
export const DVZ_SCENE_CALLS_VIEW_PACKET_KIND = 0x5343;
// Byte size of the record written by _dvz_wasm_api_scene_calls_info.
export const DVZ_SCENE_CALLS_INFO_SIZE = 56;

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

function hex(bytes) {
  return Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");
}

function sessionInfoRecord(packet) {
  const framing = sceneCallsFraming(packet);
  const info = framing.records[0];
  if (info === undefined || info.callId !== DVZ_SCENE_CALLS_SESSION_INFO_ID || info.bodySize < 48) {
    throw new Error("build packet has no SessionInfo");
  }
  return { ...framing, info };
}

// Return the logical size declared by SessionInfo.
export function sceneCallsLogicalSize(packet) {
  const { info, view } = sessionInfoRecord(packet);
  return { width: u64(view, info.body + 32), height: u64(view, info.body + 40) };
}

// Return how one recorded figure is presented. The SessionInfo logical size and device scale are
// authoritative: the backing store is the logical size times the recorded device scale, input
// maps CSS pixels to logical pixels, and the display device pixel ratio only changes how the
// browser scales the canvas on screen. Stage 1 has no resizable scenes, so a figure recorded at
// another size than SessionInfo declares is refused rather than resized.
export function sceneCallsPresentation(packet, figureId = sceneCallsFigureId(packet), maxDimension = Infinity) {
  const { info, records, view } = sessionInfoRecord(packet);
  if (info.bodySize < 56) throw new Error("SessionInfo has no device scale slot");
  const logicalWidth = u64(view, info.body + 32);
  const logicalHeight = u64(view, info.body + 40);
  if (view.getUint32(info.body + 52, true) !== 0) {
    throw new Error("SessionInfo device scale slot has a nonzero high half");
  }
  const deviceScale = view.getFloat32(info.body + 48, true);
  if (logicalWidth === 0 || logicalHeight === 0 || !Number.isFinite(deviceScale) || deviceScale <= 0) {
    throw new Error("SessionInfo needs a positive logical size and a positive finite device scale");
  }
  const figure = records.find((r) => r.callId === FIGURE_CALL_ID && r.bodySize >= 32 && u64(view, r.body) === figureId);
  if (figure === undefined) throw new Error(`build packet creates no figure ${figureId}`);
  const recordedWidth = u64(view, figure.body + 16);
  const recordedHeight = u64(view, figure.body + 24);
  if (recordedWidth !== logicalWidth || recordedHeight !== logicalHeight) {
    throw new Error(
      `figure ${figureId} was recorded at ${recordedWidth}x${recordedHeight} but SessionInfo declares ` +
      `${logicalWidth}x${logicalHeight}; scene-call replay presents a figure only at the recorded session size`);
  }
  const framebufferWidth = Math.round(logicalWidth * deviceScale);
  const framebufferHeight = Math.round(logicalHeight * deviceScale);
  if (framebufferWidth < 1 || framebufferHeight < 1 ||
      framebufferWidth > maxDimension || framebufferHeight > maxDimension) {
    throw new Error(
      `recorded backing store ${framebufferWidth}x${framebufferHeight} (logical ${logicalWidth}x${logicalHeight} ` +
      `at device scale ${deviceScale}) is outside this device's 2D texture limit ${maxDimension}`);
  }
  return { figureId, logicalWidth, logicalHeight, deviceScale, framebufferWidth, framebufferHeight };
}

// Return the schema digest (hex) a build packet declares in SessionInfo.
export function sceneCallsPacketDigest(packet) {
  const { info, view } = sessionInfoRecord(packet);
  return hex(new Uint8Array(view.buffer, view.byteOffset + info.body, 32));
}

// Read the schema the WASM module was built with (digest, groups, version, layout).
export function sceneCallsRuntimeInfo(Module) {
  if (typeof Module._dvz_wasm_api_scene_calls_info !== "function") {
    throw new Error("WASM module lacks _dvz_wasm_api_scene_calls_info; rebuild the runtime");
  }
  const ptr = Module._malloc(DVZ_SCENE_CALLS_INFO_SIZE);
  if (ptr === 0) throw new Error("WASM allocation failed for scene-call info");
  try {
    const written = Module._dvz_wasm_api_scene_calls_info(ptr, DVZ_SCENE_CALLS_INFO_SIZE);
    if (written !== DVZ_SCENE_CALLS_INFO_SIZE) throw new Error("dvz_wasm_api_scene_calls_info failed");
    const bytes = Module.HEAPU8.slice(ptr, ptr + DVZ_SCENE_CALLS_INFO_SIZE);
    const view = new DataView(bytes.buffer);
    const version = view.getBigUint64(40, true);
    return {
      digest: hex(bytes.subarray(0, 32)),
      groups: Number(view.getBigUint64(32, true)),
      datovizVersion: [Number(version >> 32n), Number((version >> 16n) & 0xFFFFn), Number(version & 0xFFFFn)],
      generatorVersion: view.getUint32(48, true),
      sessionInfoSlots: view.getUint32(52, true),
    };
  } finally {
    Module._free(ptr);
  }
}

// Throw unless the WASM module and this page were generated from the same scene-call schema.
export function checkSceneCallsRuntime(Module) {
  const info = sceneCallsRuntimeInfo(Module);
  const groups = Object.values(DVZ_SCENE_CALLS_GROUPS).reduce((mask, bit) => mask | (1 << bit), 0);
  const mismatch = [];
  if (info.digest !== DVZ_SCENE_CALLS_SCHEMA_DIGEST) {
    mismatch.push(`schema digest ${info.digest} (page ${DVZ_SCENE_CALLS_SCHEMA_DIGEST})`);
  }
  if (info.groups !== groups) mismatch.push(`capability groups 0x${info.groups.toString(16)} (page 0x${groups.toString(16)})`);
  if (info.generatorVersion !== DVZ_SCENE_CALLS_GENERATOR_VERSION) {
    mismatch.push(`generator ${info.generatorVersion} (page ${DVZ_SCENE_CALLS_GENERATOR_VERSION})`);
  }
  if (info.sessionInfoSlots !== DVZ_SCENE_CALLS_SESSION_INFO_SLOTS) {
    mismatch.push(`SessionInfo slots ${info.sessionInfoSlots} (page ${DVZ_SCENE_CALLS_SESSION_INFO_SLOTS})`);
  }
  if (mismatch.length > 0) {
    throw new Error(`WASM scene-call runtime differs from this page: ${mismatch.join(", ")}; rebuild and redeploy both`);
  }
  return info;
}

// Throw unless a build packet declares the runtime's exact schema digest (stage 1 accepts no
// other schema; the C session refuses it too, this gives the page a direct message).
export function checkSceneCallsPacketDigest(info, packet) {
  const digest = sceneCallsPacketDigest(packet);
  if (digest !== info.digest) {
    throw new Error(`scene-call packet was written for schema ${digest}; this runtime accepts only ${info.digest}`);
  }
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
    typeof Module._dvz_wasm_api_scene_calls_poll_view === "function" &&
    typeof Module._dvz_wasm_api_scene_calls_info === "function";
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
