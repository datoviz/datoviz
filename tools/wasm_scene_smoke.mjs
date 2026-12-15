#!/usr/bin/env node

import { dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { mkdir, readFile, readdir, writeFile } from "node:fs/promises";
import { decodeDrp2Packet } from "../web/drp2/packet.js";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
// Allow linked worktrees to reuse a read-only prepared fixture checkout.
const fixtureRoot = resolve(process.env.DVZ_WASM_SMOKE_FIXTURE_ROOT || root);
const modulePath = resolve(root, "build-wasm-scene/wasm/datoviz_wasm_scene.mjs");
const browserWrapperPath = resolve(root, "web/wasm/scene.js");
const browserSessionPath = resolve(root, "web/wasm/session.js");
const wasmInputBridgePath = resolve(root, "src/wasm/scene_api_input.c");
const output2dPath = resolve(root, "build-wasm-scene/wasm/wasm_api_scene_point_pixel_marker_segment_path_primitive_image_mesh_panzoom.json");
const output3dPath = resolve(root, "build-wasm-scene/wasm/wasm_api_scene_sphere_textured_mesh3d_arcball.json");
const outputScenarioPath = resolve(root, "build-wasm-scene/wasm/wasm_api_scenario_timer_animation.json");

const DVZ_POINTER_EVENT_PRESS = 1;
const DVZ_POINTER_EVENT_RELEASE = 0;
const DVZ_POINTER_EVENT_MOVE = 2;
const DVZ_POINTER_BUTTON_LEFT = 1;
const DVZ_FORMAT_R8G8B8A8_UNORM = 37;
const DVZ_FORMAT_R16G16B16A16_SFLOAT = 97;
const DVZ_CONTROLLER_TYPE_PANZOOM = 1;
const DVZ_CONTROLLER_TYPE_ARCBALL = 2;
const DVZ_DIM_X = 0;
const DVZ_DIM_Y = 1;
const DVZ_DIM_MASK_XY = 3;
const DVZ_DIM_MASK_XYZ = 7;
const DVZ_WASM_VISUAL_POINT = 1;
const DVZ_WASM_VISUAL_PIXEL = 2;
const DVZ_WASM_VISUAL_MARKER = 3;
const DVZ_WASM_VISUAL_SEGMENT = 4;
const DVZ_WASM_VISUAL_PATH = 5;
const DVZ_WASM_VISUAL_IMAGE = 6;
const DVZ_WASM_VISUAL_MESH = 7;
const DVZ_WASM_VISUAL_GLYPH = 8;
const DVZ_WASM_VISUAL_PRIMITIVE = 9;
const DVZ_WASM_VISUAL_SPHERE = 10;
const DVZ_WASM_VISUAL_TEXT = 11;
const DVZ_WASM_VISUAL_LABELS = 12;
const DVZ_MATERIAL_MODEL_STANDARD = 2;
const DVZ_SEGMENT_CAP_ROUND = 1;
const DVZ_SEGMENT_CAP_TRIANGLE_OUT = 3;
const DVZ_SEGMENT_CAP_SQUARE = 4;
const DVZ_SEGMENT_CAP_BUTT = 5;
const DVZ_PATH_JOIN_MITER = 0;
const DVZ_PATH_JOIN_BEVEL = 2;
const DVZ_SCENE_BUFFER_USAGE_VERTEX = 1;
const DVZ_DRP2_PACKET_SETUP = 1;
const DVZ_DRP2_PACKET_UPDATE = 2;
const DVZ_DRP2_PACKET_FRAME = 3;
const DVZ_DIAGNOSTIC_SEVERITY_WARNING = 2;

function requireOk(condition, message) {
  if (!condition) throw new Error(message);
}

function expectStatus(status, expected, label) {
  requireOk(status === expected, `${label} returned ${status}, expected ${expected}`);
}

async function mountOptionalHostFiles(Module, mappings) {
  const loaded = [];
  for (const [hostPath, virtualPath] of mappings) {
    try {
      loaded.push([await readFile(resolve(fixtureRoot, hostPath)), virtualPath]);
    } catch (error) {
      if (error?.code === "ENOENT") return false;
      throw error;
    }
  }
  for (const [bytes, virtualPath] of loaded) {
    Module.FS.mkdirTree(virtualPath.slice(0, virtualPath.lastIndexOf("/")));
    Module.FS.writeFile(virtualPath, bytes);
  }
  return true;
}

async function mountOptionalHostDirectory(Module, directory) {
  let entries;
  try {
    entries = await readdir(resolve(fixtureRoot, directory), { withFileTypes: true });
  } catch (error) {
    if (error?.code === "ENOENT") return false;
    throw error;
  }
  return mountOptionalHostFiles(Module, entries.filter((entry) => entry.isFile()).map((entry) => {
    const path = `${directory}/${entry.name}`;
    return [path, `/${path}`];
  }));
}

function allocArray(Module, typedArray) {
  const ptr = Module._malloc(typedArray.byteLength);
  requireOk(ptr !== 0, "malloc failed");
  Module.HEAPU8.set(new Uint8Array(typedArray.buffer, typedArray.byteOffset, typedArray.byteLength), ptr);
  return ptr;
}

function allocCString(Module, text) {
  const bytes = new TextEncoder().encode(`${text}\0`);
  const ptr = Module._malloc(bytes.byteLength);
  requireOk(ptr !== 0, "malloc failed");
  Module.HEAPU8.set(bytes, ptr);
  return ptr;
}

function allocCStringArray(Module, values) {
  requireOk(values.length > 0, "empty string arrays are not supported");
  const stringPtrs = values.map((value) => allocCString(Module, value));
  const ptr = Module._malloc(values.length * 4);
  if (ptr === 0) {
    for (const stringPtr of stringPtrs) Module._free(stringPtr);
    throw new Error("malloc failed");
  }
  Module.HEAPU32.set(stringPtrs, ptr / 4);
  return { ptr, stringPtrs };
}

function freeCStringArray(Module, array) {
  Module._free(array.ptr);
  for (const ptr of array.stringPtrs) Module._free(ptr);
}

function diagnostics(Module, scene) {
  const count = Module._dvz_wasm_api_diagnostic_count(scene);
  const messages = [];
  for (let i = 0; i < count; i++) {
    const ptr = Module._dvz_wasm_api_diagnostic(scene, i);
    messages.push(ptr !== 0 ? Module.UTF8ToString(ptr) : "<null diagnostic>");
  }
  return messages;
}

function expectNonfatalDiagnostics(Module, scene, label) {
  const count = Module._dvz_wasm_api_diagnostic_count(scene);
  for (let i = 0; i < count; i++) {
    const severity = Module._dvz_wasm_api_diagnostic_severity(scene, i);
    requireOk(
      severity >= DVZ_DIAGNOSTIC_SEVERITY_WARNING,
      `${label}: successful emit reported error-level diagnostic ${i}`,
    );
  }
}

function expectDiagnostics(Module, scene, needle, label) {
  const messages = diagnostics(Module, scene);
  requireOk(messages.length > 0, `${label}: expected a diagnostic`);
  requireOk(
    messages.some((message) => message.includes(needle)),
    `${label}: expected diagnostic containing ${needle}, got ${messages.join("; ")}`,
  );
}

function expectAnyDiagnostics(Module, scene, label) {
  const messages = diagnostics(Module, scene);
  requireOk(messages.length > 0, `${label}: expected diagnostics`);
}

function expectNoDiagnostics(Module, scene, label) {
  const messages = diagnostics(Module, scene);
  requireOk(messages.length === 0, `${label}: unexpected diagnostics: ${messages.join("; ")}`);
}

function expectNoPayload(Module, scene, label) {
  const ptr = Module._dvz_wasm_api_payload_ptr(scene);
  const size = Module._dvz_wasm_api_payload_size(scene);
  requireOk(ptr === 0 && size === 0, `${label}: expected no live payload, got ptr=${ptr} size=${size}`);
}

function readU16LE(bytes, offset) {
  return bytes[offset] | (bytes[offset + 1] << 8);
}

function readU32LE(bytes, offset) {
  return (
    bytes[offset] |
    (bytes[offset + 1] << 8) |
    (bytes[offset + 2] << 16) |
    (bytes[offset + 3] << 24)
  ) >>> 0;
}

function readU64LEAsNumber(bytes, offset) {
  return readU32LE(bytes, offset) + readU32LE(bytes, offset + 4) * 2 ** 32;
}

function packetPayloadRecords(bytes) {
  const commandCount = readU32LE(bytes, 20);
  const records = [];
  let recordOffset = 56;
  for (let i = 0; i < commandCount; i++) {
    const type = readU32LE(bytes, recordOffset);
    const bodySize = readU32LE(bytes, recordOffset + 8);
    const payloadOffsetLow = readU32LE(bytes, recordOffset + 16);
    const payloadOffsetHigh = readU32LE(bytes, recordOffset + 20);
    const payloadSize = readU64LEAsNumber(bytes, recordOffset + 24);
    const bodyPadded = (bodySize + 7) & ~7;
    const hasPayload = payloadOffsetLow !== 0xffffffff || payloadOffsetHigh !== 0xffffffff;
    if (hasPayload && payloadSize > 0) {
      const payloadOffset = payloadOffsetLow + payloadOffsetHigh * 2 ** 32;
      records.push({ index: i, type, offset: payloadOffset, size: payloadSize });
    }
    recordOffset += 32 + bodyPadded;
  }
  return records;
}

function expectPacketPayloadArena(packet, arena, decoded, label) {
  const records = packetPayloadRecords(packet);
  requireOk(records.length > 0, `${label}: expected payload-bearing packet records`);
  for (const record of records) {
    requireOk((record.offset & 7) === 0, `${label}: payload ${record.index} offset is not aligned`);
    requireOk(
      record.offset + record.size <= arena.byteLength,
      `${label}: payload ${record.index} exceeds arena`,
    );
  }
  const payloadEnd = Math.max(...records.map((record) => record.offset + record.size));
  requireOk(payloadEnd <= decoded.arena_size, `${label}: payload end exceeds declared arena size`);
  const writePayloadBytes = records
    .filter((record) => record.type === 18 || record.type === 19)
    .reduce((sum, record) => sum + record.size, 0);
  const decodedWritePayloadBytes = decoded.commands
    .filter((command) => command.cmd === "WriteBuffer" || command.cmd === "WriteTexture")
    .reduce((sum, command) => sum + command.data.byteLength, 0);
  requireOk(
    decodedWritePayloadBytes === writePayloadBytes,
    `${label}: decoded write payload bytes ${decodedWritePayloadBytes} did not match arena records ${writePayloadBytes}`,
  );
  const shaderPayloads = records.filter((record) => record.type === 7).length;
  const decodedShaders = decoded.commands.filter((command) => command.cmd === "CreateShaderModule");
  requireOk(decodedShaders.length >= shaderPayloads, `${label}: missing decoded shader payloads`);
  for (const shader of decodedShaders) {
    requireOk(typeof shader.stage === "string" && shader.stage.length > 0, `${label}: empty shader stage`);
    requireOk(typeof shader.format === "string" && shader.format.length > 0, `${label}: empty shader format`);
    requireOk(typeof shader.code === "string" && shader.code.length > 0, `${label}: empty shader code`);
    if (shader.format === "wgsl") {
      requireOk(!shader.code.includes("#include"), `${label}: WGSL shader ${shader.id} has unresolved include`);
    }
  }
  if (arena.byteLength > 0) {
    const truncatedArena = arena.subarray(0, Math.max(0, payloadEnd - 1));
    let threw = false;
    try {
      decodeDrp2Packet(packet, truncatedArena);
    } catch {
      threw = true;
    }
    requireOk(threw, `${label}: truncated payload arena was accepted`);
  }
}

function emitStream(Module, scene, figure, label) {
  const status = Module._dvz_wasm_api_emit(scene, figure);
  const messages = diagnostics(Module, scene);
  if (status !== 0) {
    requireOk(messages.length > 0, `${label}: no diagnostic was reported`);
    throw new Error(`${label}: ${messages.join("; ")}`);
  }
  expectNonfatalDiagnostics(Module, scene, label);
  const ptr = Module._dvz_wasm_api_payload_ptr(scene);
  const size = Module._dvz_wasm_api_payload_size(scene);
  requireOk(ptr !== 0 && size > 0, `${label} emitted no payload`);
  const payload = new TextDecoder().decode(Module.HEAPU8.subarray(ptr, ptr + size));
  const stream = JSON.parse(payload);
  requireOk(Array.isArray(stream.commands), `${label} stream has no commands array`);
  requireOk(stream.commands.length > 0, `${label} stream has no commands`);
  const resourceVersion = Module._dvz_wasm_api_resource_version(scene);
  const frameIndex = Module._dvz_wasm_api_frame_index(scene);
  requireOk(resourceVersion > 0, `${label}: missing JSON artifact resource version`);
  requireOk(frameIndex > 0, `${label}: missing JSON artifact frame index`);
  requireOk(Module._dvz_wasm_api_packet_status(scene) === 0, `${label}: JSON artifact packet status not OK`);
  return { stream, payload, ptr, size, resourceVersion, frameIndex };
}

function expectPacket(Module, scene, kind, label, { expectArena = false } = {}) {
  requireOk(typeof Module._dvz_wasm_api_packet_ptr === "function", `${label}: missing packet ABI`);

  const ptr = Module._dvz_wasm_api_packet_ptr(scene, kind);
  const size = Module._dvz_wasm_api_packet_size(scene, kind);
  requireOk(ptr !== 0 && size >= 56, `${label}: missing packet kind ${kind}`);

  const bytes = Module.HEAPU8.subarray(ptr, ptr + size);
  requireOk(
    bytes[0] === 0x44 && bytes[1] === 0x56 && bytes[2] === 0x50 && bytes[3] === 0x32 &&
      bytes[4] === 0x50 && bytes[5] === 0x4b && bytes[6] === 0x54 && bytes[7] === 0,
    `${label}: bad packet magic`,
  );
  requireOk(readU16LE(bytes, 8) === 56, `${label}: bad header size`);
  requireOk(readU16LE(bytes, 10) === 2, `${label}: bad major`);
  requireOk(readU16LE(bytes, 14) === kind, `${label}: bad packet kind`);

  const commandCount = readU32LE(bytes, 20);
  const commandBytes = readU64LEAsNumber(bytes, 24);
  const arenaSize = readU64LEAsNumber(bytes, 32);
  requireOk(commandCount > 0, `${label}: no commands`);
  requireOk(commandBytes + 56 === size, `${label}: command bytes mismatch`);

  const arenaPtr = Module._dvz_wasm_api_packet_arena_ptr(scene, kind);
  const arenaSizeApi = Module._dvz_wasm_api_packet_arena_size(scene, kind);
  requireOk(arenaSizeApi === arenaSize, `${label}: arena size mismatch`);
  if (expectArena) requireOk(arenaPtr !== 0 && arenaSize > 0, `${label}: expected arena`);
  const arena = arenaPtr !== 0 ? Module.HEAPU8.subarray(arenaPtr, arenaPtr + arenaSizeApi) : new Uint8Array();
  const decoded = decodeDrp2Packet(bytes, arena);
  requireOk(decoded.kind_id === kind, `${label}: decoded wrong packet kind`);
  requireOk(decoded.commands.length === commandCount, `${label}: decoded command count mismatch`);
  if (packetPayloadRecords(bytes).length > 0) {
    requireOk(arenaPtr !== 0 && arenaSize > 0, `${label}: payload records require arena`);
    expectPacketPayloadArena(bytes, arena, decoded, label);
  }
  return { ptr, size, commandCount, arenaPtr, arenaSize, decoded };
}

function emitPacketStream(Module, scene, figure, label) {
  requireOk(typeof Module._dvz_wasm_api_emit_packets === "function", `${label}: missing packet emit ABI`);

  const status = Module._dvz_wasm_api_emit_packets(scene, figure);
  const messages = diagnostics(Module, scene);
  if (status !== 0) {
    requireOk(messages.length > 0, `${label}: no diagnostic was reported`);
    throw new Error(`${label}: ${messages.join("; ")}`);
  }
  requireOk(Module._dvz_wasm_api_packet_status(scene) === 0, `${label}: packet status not OK`);
  expectNonfatalDiagnostics(Module, scene, label);
  const resourceVersion = Module._dvz_wasm_api_resource_version(scene);
  const frameIndex = Module._dvz_wasm_api_frame_index(scene);
  requireOk(resourceVersion > 0, `${label}: missing resource version`);
  requireOk(frameIndex > 0, `${label}: missing frame index`);

  const packetStream = {
    resourceVersion,
    frameIndex,
    setup: expectPacket(Module, scene, DVZ_DRP2_PACKET_SETUP, `${label} setup`),
    update: expectPacket(Module, scene, DVZ_DRP2_PACKET_UPDATE, `${label} update`, { expectArena: true }),
    frame: expectPacket(Module, scene, DVZ_DRP2_PACKET_FRAME, `${label} frame`),
  };
  for (const [kind, packet] of Object.entries(packetStream)) {
    if (kind === "resourceVersion" || kind === "frameIndex") continue;
    requireOk(packet.decoded.resource_version === resourceVersion, `${label} ${kind}: resource counter mismatch`);
    requireOk(packet.decoded.frame_index === frameIndex, `${label} ${kind}: frame counter mismatch`);
  }
  return packetStream;
}

function expectReleasedPackets(Module, scene, label, resourceVersion, frameIndex) {
  expectStatus(Module._dvz_wasm_api_release_packets(scene), 0, `${label}: release frame artifact`);
  requireOk(Module._dvz_wasm_api_packet_status(scene) === 0, `${label}: released packet status not OK`);
  for (const kind of [DVZ_DRP2_PACKET_SETUP, DVZ_DRP2_PACKET_UPDATE, DVZ_DRP2_PACKET_FRAME]) {
    requireOk(Module._dvz_wasm_api_packet_ptr(scene, kind) === 0, `${label}: packet ${kind} ptr survived release`);
    requireOk(Module._dvz_wasm_api_packet_size(scene, kind) === 0, `${label}: packet ${kind} size survived release`);
    requireOk(Module._dvz_wasm_api_packet_arena_ptr(scene, kind) === 0, `${label}: packet ${kind} arena ptr survived release`);
    requireOk(Module._dvz_wasm_api_packet_arena_size(scene, kind) === 0, `${label}: packet ${kind} arena size survived release`);
  }
  requireOk(
    Module._dvz_wasm_api_resource_version(scene) === resourceVersion,
    `${label}: resource counter changed on release`,
  );
  requireOk(
    Module._dvz_wasm_api_frame_index(scene) === frameIndex,
    `${label}: frame counter changed on release`,
  );
}

function emitIncrementalPacketStream(Module, scene, figure, label) {
  requireOk(typeof Module._dvz_wasm_api_emit_packets === "function", `${label}: missing packet emit ABI`);

  const status = Module._dvz_wasm_api_emit_packets(scene, figure);
  const messages = diagnostics(Module, scene);
  if (status !== 0) {
    requireOk(messages.length > 0, `${label}: no diagnostic was reported`);
    throw new Error(`${label}: ${messages.join("; ")}`);
  }
  requireOk(Module._dvz_wasm_api_packet_status(scene) === 0, `${label}: packet status not OK`);
  expectNonfatalDiagnostics(Module, scene, label);

  return {
    update: expectPacket(Module, scene, DVZ_DRP2_PACKET_UPDATE, `${label} update`, { expectArena: true }),
    frame: expectPacket(Module, scene, DVZ_DRP2_PACKET_FRAME, `${label} frame`),
  };
}

async function expectBrowserWrapperPacketRuntime() {
  const source = await readFile(browserWrapperPath, "utf8");
  const sessionSource = await readFile(browserSessionPath, "utf8");
  const inputBridgeSource = await readFile(wasmInputBridgePath, "utf8");
  const renderInitial = source.match(/async renderInitial\(\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const renderIncremental = source.match(/async renderIncremental\(\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const recoverRuntime = source.match(/async recoverRuntime\(\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const scenarioPointer =
    source.match(/scenarioPointer\(type, event\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const scenarioWheel =
    source.match(/scenarioWheel\(event\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const attachControllerInput =
    source.match(/attachControllerInput\(onChange\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const attachResizeObserver =
    source.match(/attachResizeObserver\(onChange\) \{[\s\S]*?\n  \}/)?.[0] ?? "";
  const recoverAfterRenderError = sessionSource.slice(
    sessionSource.indexOf("async recoverAfterRenderError"),
    sessionSource.indexOf("\n  requestRender()"),
  );
  requireOk(renderInitial.includes("this.emitPackets()"), "renderInitial does not emit packets");
  requireOk(renderInitial.includes("executePacketSet"), "renderInitial does not execute packet sets");
  requireOk(renderIncremental.includes("this.emitPackets()"), "renderIncremental does not emit packets");
  requireOk(
    renderIncremental.includes("executePacketSet"),
    "renderIncremental does not execute packet sets",
  );
  requireOk(!renderInitial.includes("emitDebugJson"), "renderInitial uses debug JSON");
  requireOk(!renderIncremental.includes("emitDebugJson"), "renderIncremental uses debug JSON");
  requireOk(!renderInitial.includes("_dvz_wasm_api_emit("), "renderInitial uses JSON ABI");
  requireOk(!renderIncremental.includes("_dvz_wasm_api_emit("), "renderIncremental uses JSON ABI");
  requireOk(source.includes("_dvz_wasm_api_packet_status"), "browser wrapper ignores packet status");
  requireOk(source.includes("_dvz_wasm_api_buffer"), "browser wrapper cannot create scene buffers");
  requireOk(source.includes("_dvz_wasm_api_buffer_set_data"), "browser wrapper cannot upload scene buffers");
  requireOk(source.includes("createScenario"), "browser wrapper cannot create portable scenarios");
  requireOk(source.includes("_dvz_wasm_api_scenario_create"), "browser wrapper cannot instantiate C scenarios");
  requireOk(source.includes("_dvz_wasm_api_scenario_frame"), "browser wrapper cannot advance C scenarios");
  requireOk(source.includes("_dvz_wasm_api_scenario_post_frame"), "browser wrapper cannot run scenario post-frame hooks");
  requireOk(source.includes("_dvz_wasm_api_scenario_pointer"), "browser wrapper cannot route scenario pointer events");
  requireOk(source.includes("_dvz_wasm_api_scenario_wheel"), "browser wrapper cannot route scenario wheel events");
  requireOk(source.includes("_dvz_wasm_api_emit_query_packets"), "browser wrapper cannot emit scenario query packets");
  requireOk(source.includes("_dvz_wasm_api_query_resolve"), "browser wrapper cannot resolve scenario query readbacks");
  requireOk(source.includes("_dvz_wasm_api_visual_set_attr_buffer"), "browser wrapper cannot bind attr buffers");
  requireOk(source.includes("_dvz_wasm_api_visual_set_u32"), "browser wrapper cannot upload u32 attrs");
  requireOk(source.includes("_dvz_wasm_api_visual_set_strings"), "browser wrapper cannot upload text strings");
  requireOk(source.includes("_dvz_wasm_api_visual_set_labels_s32"), "browser wrapper cannot upload S32 labels");
  requireOk(source.includes("_dvz_wasm_api_panel_set_domain"), "browser wrapper cannot set panel domains");
  requireOk(source.includes("_dvz_wasm_api_panel_axis"), "browser wrapper cannot create panel axes");
  requireOk(source.includes("_dvz_wasm_api_axis_set_grid"), "browser wrapper cannot enable axis grids");
  requireOk(source.includes("_dvz_wasm_api_axis_set_label"), "browser wrapper cannot set axis labels");
  requireOk(source.includes("_dvz_wasm_api_visual_set_material"), "browser wrapper cannot set materials");
  requireOk(source.includes("_dvz_wasm_api_light"), "browser wrapper cannot create scene lights");
  requireOk(source.includes("_dvz_wasm_api_panel_set_lights"), "browser wrapper cannot assign panel lights");
  requireOk(source.includes("_dvz_wasm_api_visual_set_segment_caps"), "browser wrapper cannot set segment caps");
  requireOk(source.includes("_dvz_wasm_api_visual_set_path_caps"), "browser wrapper cannot set path caps");
  requireOk(source.includes("_dvz_wasm_api_visual_set_path_join"), "browser wrapper cannot set path joins");
  requireOk(source.includes(".slice()"), "browser wrapper retains borrowed WASM packet views");
  requireOk(source.includes("wasm_frame_artifact"), "browser wrapper does not tag frame artifact packet sets");
  requireOk(source.includes("artifact_spans_copied: true"), "browser wrapper does not mark copied artifact spans");
  requireOk(source.includes("artifact_released = true"), "browser wrapper does not release frame artifacts");
  requireOk(source.includes("_dvz_wasm_api_runtime_reset"), "browser wrapper cannot reset the WASM runtime emitter");
  requireOk(
    recoverRuntime.includes("this.runtime.destroy()") &&
      recoverRuntime.includes("this.renderInitial()"),
    "browser wrapper runtime recovery does not rebuild only the WebGPU runtime",
  );
  requireOk(
    !attachResizeObserver.includes("this.resize()"),
    "ResizeObserver mutates WASM scene outside the render queue",
  );
  requireOk(
    !scenarioPointer.includes("_canvasPoint(event, true)") &&
      !scenarioWheel.includes("_canvasPoint(event, true)"),
    "scenario pointer events are pre-scaled before C figure-coordinate conversion",
  );
  requireOk(
    attachControllerInput.includes('addEventListener("click", onClick)') &&
      attachControllerInput.includes("this.scenarioPointer(DVZ_POINTER_EVENT_CLICK, event)"),
    "browser wrapper does not deliver click events to portable scenarios",
  );
  requireOk(
    source.includes("canvasLogicalSize") &&
      source.includes("next.logicalWidth") &&
      source.includes("next.framebufferWidth"),
    "browser wrapper does not separate logical and framebuffer resize dimensions",
  );
  requireOk(
    inputBridgeSource.includes("DVZ_SCENARIO_EVENT_RESIZE") &&
      inputBridgeSource.includes("scene->scenario_spec.event(&scene->scenario_ctx"),
    "WASM resize bridge does not forward scenario resize events",
  );
  requireOk(sessionSource.includes("this.renderQueue"), "WASM session does not serialize renders");
  requireOk(
    sessionSource.includes("this.demo?.animate === true && this.animationFrame !== 0"),
    "animated WASM input schedules a competing render outside the animation loop",
  );
  requireOk(
    sessionSource.includes("recoverAfterRenderError"),
    "WASM session cannot recover a desynchronized WebGPU runtime",
  );
  requireOk(
    recoverAfterRenderError.includes("this.scene.recoverRuntime()"),
    "WASM session recovery does not preserve the existing C scene",
  );
  requireOk(
    !recoverAfterRenderError.includes("this.scene.destroy()") &&
      !recoverAfterRenderError.includes("this._createScene()") &&
      !recoverAfterRenderError.includes("this.onScene(null)"),
    "WASM session recovery recreates the C scene and resets controller state",
  );
  requireOk(
    sessionSource.includes("this.gpu = this.scene.gpu"),
    "WASM session recovery does not reuse the active WebGPU device/context",
  );
  requireOk(sessionSource.includes("onScene"), "WASM session does not publish replacement scenes");
}

function expectNoLegacyDirectAbi(Module) {
  for (const name of [
    "_dvz_wasm_api_emit_direct",
    "_dvz_wasm_api_payload_count",
    "_dvz_wasm_api_payload_command_index",
    "_dvz_wasm_api_payload_data_ptr",
    "_dvz_wasm_api_payload_data_size",
  ]) {
    requireOk(typeof Module[name] === "undefined", `legacy direct-payload ABI still exported: ${name}`);
  }
}

function commandsOf(stream, cmd) {
  return stream.commands.filter((command) => command.cmd === cmd);
}

function countCommands(stream) {
  const counts = new Map();
  for (const command of stream.commands) {
    counts.set(command.cmd, (counts.get(command.cmd) ?? 0) + 1);
  }
  return counts;
}

function expectCommandCount(stream, cmd, expected, label) {
  const actual = countCommands(stream).get(cmd) ?? 0;
  requireOk(actual === expected, `${label}: expected ${expected} ${cmd}, got ${actual}`);
}

function scenarioIndex(Module, id) {
  const count = Module._dvz_wasm_api_scenario_count();
  for (let i = 0; i < count; i++) {
    const ptr = Module._dvz_wasm_api_scenario_id(i);
    if (ptr !== 0 && Module.UTF8ToString(ptr) === id) return i;
  }
  throw new Error(`missing WASM scenario ${id}`);
}

function expectNoSetupCommands(stream, label) {
  for (const cmd of [
    "CreateBuffer",
    "CreateTexture",
    "CreateSampler",
    "CreateBindGroupLayout",
    "CreateBindGroup",
    "CreateShaderModule",
    "CreateRenderPipeline",
  ]) {
    expectCommandCount(stream, cmd, 0, label);
  }
}

function expectSetupCommands(stream, label) {
  const setup = [
    "CreateBuffer",
    "CreateTexture",
    "CreateSampler",
    "CreateBindGroupLayout",
    "CreateBindGroup",
    "CreateShaderModule",
    "CreateRenderPipeline",
  ];
  const found = setup.filter((cmd) => (countCommands(stream).get(cmd) ?? 0) > 0);
  requireOk(found.length > 0, `${label}: expected setup commands`);
}

function expectWriteCommands(stream, label) {
  const writes = commandsOf(stream, "WriteBuffer").length + commandsOf(stream, "WriteTexture").length;
  requireOk(writes > 0, `${label}: expected buffer or texture writes`);
}

function expectAllShadersWgsl(stream, label) {
  const shaders = commandsOf(stream, "CreateShaderModule");
  for (const shader of shaders) {
    requireOk(shader.format === "wgsl", `${label}: shader ${shader.id} is ${shader.format}, not wgsl`);
    requireOk(
      shader.stage === "VERTEX" || shader.stage === "FRAGMENT" || shader.stage === "COMPUTE",
      `${label}: shader ${shader.id} has invalid stage ${shader.stage}`,
    );
  }
}

function expectPipelineMetadata(stream, label) {
  for (const pipeline of commandsOf(stream, "CreateRenderPipeline")) {
    requireOk(
      Number.isInteger(pipeline.vertex_buffer_slots) && pipeline.vertex_buffer_slots >= 0,
      `${label}: render pipeline ${pipeline.id} needs explicit vertex_buffer_slots`,
    );
    requireOk(
      Array.isArray(pipeline.vertex_buffers) &&
        pipeline.vertex_buffers.length === pipeline.vertex_buffer_slots,
      `${label}: render pipeline ${pipeline.id} needs explicit matching vertex_buffers`,
    );
    for (const vertexBuffer of pipeline.vertex_buffers) {
      requireOk(
        vertexBuffer.step_mode === "vertex" || vertexBuffer.step_mode === "instance",
        `${label}: render pipeline ${pipeline.id} has invalid step_mode ${vertexBuffer.step_mode}`,
      );
      requireOk(
        Array.isArray(vertexBuffer.attributes) && vertexBuffer.attributes.length > 0,
        `${label}: render pipeline ${pipeline.id} vertex buffer has no attributes`,
      );
    }
    requireOk(
      Array.isArray(pipeline.bind_group_layout_ids) && pipeline.bind_group_layout_ids.length > 0,
      `${label}: render pipeline ${pipeline.id} needs explicit bind_group_layout_ids`,
    );
    requireOk(
      Array.isArray(pipeline.color_targets) && pipeline.color_targets.length > 0,
      `${label}: render pipeline ${pipeline.id} needs explicit color_targets`,
    );
    for (const target of pipeline.color_targets) {
      requireOk(
        target.format === "rgba8unorm" || target.format === "bgra8unorm" ||
          target.format === "rgba16float" || target.format === "r16float" ||
          target.format === "r32float" || target.format === "r8unorm" ||
          target.format === "canvas",
        `${label}: render pipeline ${pipeline.id} has unexpected color target format ${target.format}`,
      );
    }
  }
}

function pipelineAttributeFormats(pipeline) {
  return pipeline.vertex_buffers.map((vertexBuffer) => ({
    stepMode: vertexBuffer.step_mode,
    formats: vertexBuffer.attributes.map((attribute) => attribute.format),
  }));
}

function expectPipeline(stream, label, predicate) {
  const pipeline = commandsOf(stream, "CreateRenderPipeline").find(predicate);
  requireOk(pipeline !== undefined, `${label}: missing expected render pipeline`);
  return pipeline;
}

function expectDepthPipeline(pipeline, label, writeEnabled = true, compare = "less-equal") {
  requireOk(pipeline.depth_stencil?.format === "depth32float", `${label}: missing depth32float state`);
  requireOk(
    pipeline.depth_stencil.depth_write_enabled === writeEnabled,
    `${label}: unexpected depth write state`,
  );
  requireOk(
    pipeline.depth_stencil.depth_compare === compare,
    `${label}: unexpected depth compare ${pipeline.depth_stencil.depth_compare}`,
  );
}

function expectSampledPlanesScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 9, `${label}: missing indexed planes/cubes`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: missing RGBA field upload`);
  const mask = expectPipeline(stream, `${label} masked plane`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.mesh" && pipeline.color_targets.length === 1);
  expectDepthPipeline(mask, `${label} masked plane`);
  const accum = expectPipeline(stream, `${label} accumulation`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.mesh" && pipeline.color_targets.length === 2);
  expectDepthPipeline(accum, `${label} accumulation`, false);
  requireOk(
    accum.color_targets[0].format === "rgba16float" && accum.color_targets[1].format === "r16float",
    `${label}: incorrect accumulation/transmittance formats`,
  );
  requireOk(accum.color_targets.every((target) =>
    target.blend?.color?.src_factor === "one" && target.blend?.color?.dst_factor === "one"),
  `${label}: WBOIT attachments must accumulate additively`);
  const shaders = commandsOf(stream, "CreateShaderModule").map((shader) => shader.code).join("\n");
  requireOk(shaders.includes("evaluate_mesh_surface") && shaders.includes("scene_alpha_covered"),
    `${label}: sampled alpha/material evaluation is absent`);
  requireOk(shaders.includes("scene_wboit_weight") && shaders.includes("1.0 - exp(-weight)"),
    `${label}: logarithmic accumulation/resolve is absent`);
  const passes = commandsOf(stream, "BeginRenderPass").filter((pass) =>
    pass.color_attachments.length === 2);
  requireOk(passes.length === 2, `${label}: expected two panel WBOIT passes`);
  requireOk(passes.every((pass) => pass.depth_stencil_attachment?.depth_load_op === "load"),
    `${label}: WBOIT must retain opaque depth`);
}

function expectSphereImpostorShaderContract(stream, pipeline, label) {
  const shaders = new Map(commandsOf(stream, "CreateShaderModule").map((shader) => [shader.id, shader]));
  const vertex = shaders.get(pipeline.vertex_shader_module_id);
  const fragment = shaders.get(pipeline.fragment_shader_module_id);
  requireOk(vertex?.stage === "VERTEX", `${label}: missing sphere vertex shader module`);
  requireOk(fragment?.stage === "FRAGMENT", `${label}: missing sphere fragment shader module`);
  requireOk(
    vertex.code.includes("@location(1) center_view") &&
      vertex.code.includes("@location(2) radius") &&
      !vertex.code.includes("@location(2) normal"),
    `${label}: sphere vertex shader should pass impostor center/radius, not interpolated normals`,
  );
  requireOk(
    fragment.code.includes("@builtin(frag_depth)") &&
      fragment.code.includes("normal_view") &&
      fragment.code.includes("evaluate_scene_material"),
    `${label}: sphere fragment shader should reconstruct and shade the impostor surface`,
  );
}

function expectIndexedItemStateScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  const pipeline = expectPipeline(stream, label, (pipeline) =>
    pipeline.builtin_pipeline === "scene.primitive" && pipeline.vertex_buffer_slots === 5);
  requireOk(pipeline.color_targets.length === 2, `${label}: WBOIT outputs missing`);
  const shaders = commandsOf(stream, "CreateShaderModule");
  const vertex = shaders.find((shader) => shader.id === pipeline.vertex_shader_module_id);
  requireOk(vertex?.code.includes("var<storage, read> item_state_words: array<u32>") &&
    vertex.code.includes("item_state_words[input.state_index]") &&
    vertex.code.includes("apply_item_state_color"), `${label}: indexed state lookup absent`);
  const fragment = shaders.find((shader) => shader.id === pipeline.fragment_shader_module_id);
  requireOk(vertex.code.includes("@location(8) fragment_clip: vec2f") &&
    vertex.code.includes("@location(6) @interpolate(flat) clip_include_zero: u32") &&
    fragment?.code.includes("mesh_fragment_covered") &&
    fragment.code.includes("distance == 0.0 && include_zero != 0u"),
    `${label}: complementary half-open fragment clip missing`);
  requireOk(commandsOf(stream, "CreateBindGroup").some((group) =>
    group.entries.some((entry) => entry.binding === 2 &&
      entry.binding_type === "storage_buffer" && entry.size === 4096 * 4)),
    `${label}: typed state storage binding missing`);
  const bank = commandsOf(stream, "CreateBuffer").find((buffer) => buffer.size === 4096 * 4);
  requireOk(bank !== undefined, `${label}: state bank allocation missing`);
  return bank.id;
}

function expectScientificWboitScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const point = expectPipeline(stream, `${label} point accumulation`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.point" && pipeline.color_targets.length === 2);
  const mesh = expectPipeline(stream, `${label} mesh accumulation`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.primitive" &&
      pipeline.color_targets.length === 2);
  const plane = expectPipeline(stream, `${label} sampled plane accumulation`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.mesh" && pipeline.vertex_buffer_slots === 4 &&
      pipeline.color_targets.length === 2);
  for (const pipeline of [point, mesh, plane]) {
    expectDepthPipeline(pipeline, label, false);
    requireOk(pipeline.color_targets[0].format === "rgba16float" &&
      pipeline.color_targets[1].format === "r16float", `${label}: wrong WBOIT formats`);
    for (const target of pipeline.color_targets) {
      requireOk(target.blend?.color.src_factor === "one" &&
        target.blend.color.dst_factor === "one" && target.blend.color.operation === "add",
        `${label}: expected additive logarithmic accumulation`);
    }
  }
  const shaders = commandsOf(stream, "CreateShaderModule");
  const fragment = shaders.find((shader) => shader.id === point.fragment_shader_module_id);
  requireOk(fragment?.code.includes("point_disc_coverage") &&
    fragment.code.includes("scene_wboit_weight"), `${label}: point coverage lost in OIT`);
  const planeFragment = shaders.find((shader) => shader.id === plane.fragment_shader_module_id);
  requireOk(planeFragment?.code.includes("evaluate_mesh_surface") &&
    planeFragment.code.includes("scene_alpha_covered") &&
    planeFragment.code.includes("textureSample(tex, samp, uv)") &&
    planeFragment.code.includes("scene_wboit_weight"),
    `${label}: sampled-plane texture/material alpha lost in OIT`);
  requireOk(commandsOf(stream, "CreateBindGroup").some((group) =>
    group.bind_group_layout_id === plane.bind_group_layout_ids[1] &&
      group.entries.some((entry) => entry.binding_type === "sampled_texture") &&
      group.entries.some((entry) => entry.binding_type === "sampler") &&
      group.entries.some((entry) => entry.binding_type === "uniform_buffer")),
    `${label}: sampled-plane material/texture bindings missing`);
  const planeUploads = commandsOf(stream, "WriteTexture").filter((write) =>
    write.size?.width === 32 && write.size?.height === 32);
  requireOk(planeUploads.length === 2, `${label}: expected RGBA plane texture in each panel`);
  for (const upload of planeUploads) {
    const pixels = typeof upload.data === "string"
      ? Buffer.from(upload.data, "base64") : upload.data;
    const alpha = new Set(Array.from(pixels).filter((value, i) => i % 4 === 3));
    requireOk(alpha.has(0) && alpha.has(144) && alpha.has(208),
      `${label}: missing plane holes or positive RGBA alpha levels`);
  }
  requireOk(shaders.some((shader) => shader.code?.includes("1.0 - exp(-weight)")),
    `${label}: missing logarithmic-weight resolve`);
  const sphere = expectPipeline(stream, `${label} opaque sphere`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.sphere");
  expectDepthPipeline(sphere, label);
  expectSphereImpostorShaderContract(stream, sphere, label);
  const path = expectPipeline(stream, `${label} opaque path`, (pipeline) =>
    pipeline.builtin_pipeline === "scene.path");
  expectDepthPipeline(path, label);
  requireOk(commandsOf(stream, "Draw").filter((draw) =>
    draw.vertex_count === 6 && draw.instance_count === 768).length === 2,
    `${label}: expected 768 scientific points in each panel`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 6,
    `${label}: expected two indexed surfaces and sampled plane in both panels`);
  const accumulationPasses = commandsOf(stream, "BeginRenderPass").filter((pass) =>
    pass.color_attachments.length === 2);
  requireOk(accumulationPasses.length === 2,
    `${label}: expected one WBOIT accumulation pass per panel`);
  requireOk(accumulationPasses.every((pass) =>
    pass.depth_stencil_attachment?.depth_load_op === "load" &&
      pass.depth_stencil_attachment.access === "read"),
    `${label}: mixed WBOIT must read and preserve opaque depth`);
}

function expectCanvasRenderPass(
  stream,
  label,
  expectedCount = 1,
  { allowOffscreenColorTargets = false } = {},
) {
  const passes = commandsOf(stream, "BeginRenderPass");
  requireOk(
    passes.length === expectedCount,
    `${label}: expected ${expectedCount} render pass(es), got ${passes.length}`,
  );
  let canvasTargetCount = 0;
  for (const pass of passes) {
    requireOk(
      Array.isArray(pass.color_attachments) && pass.color_attachments.length === 1,
      `${label}: expected one color attachment`,
    );
    if (pass.color_attachments[0].texture_id === 0) {
      canvasTargetCount++;
    } else {
      requireOk(
        allowOffscreenColorTargets,
        `${label}: expected browser canvas color target texture_id 0`,
      );
    }
  }
  requireOk(canvasTargetCount >= 1, `${label}: expected at least one canvas render target`);
  if (allowOffscreenColorTargets) {
    requireOk(
      commandsOf(stream, "SetViewport").length >= 1,
      `${label}: expected at least one SetViewport`,
    );
    requireOk(
      commandsOf(stream, "SetScissor").length >= 1,
      `${label}: expected at least one SetScissor`,
    );
  } else {
    expectCommandCount(stream, "SetViewport", expectedCount, label);
    expectCommandCount(stream, "SetScissor", expectedCount, label);
  }
}

function expectPanelLocalPresentationBoundary(stream, label, scenePassCount) {
  const passes = commandsOf(stream, "BeginRenderPass");
  requireOk(
    passes.length === scenePassCount + 1,
    `${label}: expected ${scenePassCount} panel-local pass(es) plus presentation`,
  );
  const scenePasses = passes.slice(0, scenePassCount);
  const sourceTextureId = scenePasses[0]?.color_attachments?.[0]?.texture_id;
  requireOk(sourceTextureId > 0, `${label}: expected panel-local scene-color target`);
  for (const [index, pass] of scenePasses.entries()) {
    const attachment = pass.color_attachments?.[0];
    requireOk(
      attachment?.texture_id === sourceTextureId,
      `${label}: panel-local pass ${index} did not preserve scene-color identity`,
    );
    requireOk(
      attachment.load_op === (index === 0 ? "clear" : "load") &&
        attachment.store_op === "store",
      `${label}: panel-local pass ${index} has unexpected load/store behavior`,
    );
  }
  const presentationPass = passes[scenePassCount];
  const presentationAttachment = presentationPass.color_attachments?.[0];
  requireOk(
    presentationAttachment?.texture_id === 0 &&
      presentationAttachment.load_op === "clear" &&
      presentationAttachment.store_op === "store",
    `${label}: expected explicit browser-canvas presentation target`,
  );
  requireOk(
    presentationPass.depth_stencil_attachment === undefined,
    `${label}: presentation pass unexpectedly has a depth attachment`,
  );
  const presentationDraws = commandsOf(stream, "Draw").filter(
    (draw) => draw.pass_id === presentationPass.id,
  );
  requireOk(
    presentationDraws.length === 1 &&
      presentationDraws[0].vertex_count === 3 &&
      presentationDraws[0].instance_count === 1,
    `${label}: expected one fullscreen-triangle presentation draw`,
  );
}

function expectDraw(stream, vertexCount, instanceCount, label) {
  const found = commandsOf(stream, "Draw").some(
    (draw) => draw.vertex_count === vertexCount && draw.instance_count === instanceCount,
  );
  requireOk(
    found,
    `${label}: missing Draw vertex_count=${vertexCount} instance_count=${instanceCount}`,
  );
}

// Pulled segments draw one indexed window per 2^22 items: 6 indices per item, one instance, and
// window-local indices from the origin.
function expectPulledSegmentDraw(stream, itemCount, label) {
  const found = commandsOf(stream, "DrawIndexed").some(
    (draw) =>
      draw.index_count === 6 * itemCount &&
      draw.instance_count === 1 &&
      (draw.first_index ?? 0) === 0 &&
      (draw.base_vertex ?? 0) === 0 &&
      (draw.first_instance ?? 0) === 0,
  );
  requireOk(found, `${label}: missing pulled DrawIndexed index_count=${6 * itemCount} instance_count=1`);
}

// Pulled segments have no vertex buffers; their rows come from four vertex-stage storage bindings
// (start, end, color or id, width) at bindings 5 to 8 of the material set.
function expectPulledSegmentPipeline(stream, pipeline, label) {
  requireOk(
    pipeline.vertex_buffer_slots === 0 && pipeline.vertex_buffers.length === 0,
    `${label}: pulled segment pipeline must not declare vertex buffers`,
  );
  const vertex = commandsOf(stream, "CreateShaderModule").find(
    (shader) => shader.id === pipeline.vertex_shader_module_id,
  );
  for (let binding = 5; binding <= 8; binding++) {
    requireOk(
      vertex?.code.includes(`@group(1) @binding(${binding}) var<storage, read>`),
      `${label}: pulled segment storage binding ${binding} missing`,
    );
  }
  requireOk(
    commandsOf(stream, "CreateBindGroup").some((group) =>
      [5, 6, 7, 8].every((binding) =>
        group.entries.some(
          (entry) => entry.binding === binding && entry.binding_type === "storage_buffer",
        ),
      ),
    ),
    `${label}: pulled segment storage bind group missing`,
  );
}

function expectDrawIndexed(stream, indexCount, instanceCount, label) {
  const found = commandsOf(stream, "DrawIndexed").some(
    (draw) => draw.index_count === indexCount && draw.instance_count === instanceCount,
  );
  requireOk(
    found,
    `${label}: missing DrawIndexed index_count=${indexCount} instance_count=${instanceCount}`,
  );
}

function expectFrameCommandShape(
  stream,
  label,
  expectedRenderPassCount = 1,
  { allowOffscreenColorTargets = false } = {},
) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCanvasRenderPass(stream, label, expectedRenderPassCount, { allowOffscreenColorTargets });
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "EndRenderPass", expectedRenderPassCount, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
}

function expectCommonSceneStreamShape(
  stream,
  label,
  expectedRenderPassCount = 1,
  { allowOffscreenColorTargets = false } = {},
) {
  expectFrameCommandShape(stream, label, expectedRenderPassCount, { allowOffscreenColorTargets });
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
}

function expect2DSceneStreamShape(stream, label) {
  expectCommonSceneStreamShape(stream, label, 4, { allowOffscreenColorTargets: true });
  expectPanelLocalPresentationBoundary(stream, label, 3);
  expectDraw(stream, 6, 5, `${label} point`);
  expectDraw(stream, 6, 6, `${label} pixel`);
  expectDraw(stream, 6, 4, `${label} marker`);
  expectPulledSegmentDraw(stream, 3, `${label} segment`);
  expectDrawIndexed(stream, 24, 1, `${label} path`);
  expectDraw(stream, 3, 1, `${label} primitive`);
  expectDraw(stream, 4, 1, `${label} image`);
  expectDraw(stream, 6, 1, `${label} labels`);
  expectDraw(stream, 18, 1, `${label} glyph`);
  expectDraw(stream, 24, 1, `${label} text`);
  expectDraw(stream, 6, 1, `${label} mesh`);
  const pointPipeline = expectPipeline(
    stream,
    `${label} point`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  requireOk(pointPipeline.topology === "triangle-list", `${label} point: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(pointPipeline)) ===
      JSON.stringify([
        { stepMode: "instance", formats: ["float32x3"] },
        { stepMode: "instance", formats: ["unorm8x4"] },
        { stepMode: "instance", formats: ["float32"] },
      ]),
    `${label} point: unexpected vertex attributes`,
  );
  expectDepthPipeline(pointPipeline, `${label} point`);
  const pixelPipeline = expectPipeline(
    stream,
    `${label} pixel`,
    (pipeline) => pipeline.builtin_pipeline === "scene.pixel",
  );
  requireOk(pixelPipeline.topology === "triangle-list", `${label} pixel: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(pixelPipeline)) ===
      JSON.stringify([
        { stepMode: "instance", formats: ["float32x3"] },
        { stepMode: "instance", formats: ["unorm8x4"] },
        { stepMode: "instance", formats: ["float32"] },
      ]),
    `${label} pixel: unexpected vertex attributes`,
  );
  expectDepthPipeline(pixelPipeline, `${label} pixel`);
  const markerPipeline = expectPipeline(
    stream,
    `${label} marker`,
    (pipeline) => pipeline.builtin_pipeline === "scene.marker",
  );
  requireOk(markerPipeline.topology === "triangle-list", `${label} marker: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(markerPipeline)) ===
      JSON.stringify([
        { stepMode: "instance", formats: ["float32x3"] },
        { stepMode: "instance", formats: ["unorm8x4"] },
        { stepMode: "instance", formats: ["float32"] },
        { stepMode: "instance", formats: ["float32"] },
        { stepMode: "instance", formats: ["uint32"] },
      ]),
    `${label} marker: unexpected vertex attributes`,
  );
  expectDepthPipeline(markerPipeline, `${label} marker`);
  const segmentPipeline = expectPipeline(
    stream,
    `${label} segment`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  requireOk((segmentPipeline.topology ?? "triangle-list") === "triangle-list", `${label} segment: unexpected topology`);
  expectPulledSegmentPipeline(stream, segmentPipeline, `${label} segment`);
  const pathPipeline = expectPipeline(
    stream,
    `${label} path`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  requireOk(pathPipeline.topology === "triangle-list", `${label} path: unexpected topology`);
  const pathAttributes = pipelineAttributeFormats(pathPipeline);
  const expectedPathAttributes = [
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["unorm8x4"] },
    // Packed widths: the segment's (start, end, previous joint, previous far) and the next
    // segment's (joint, far), as tools/check_scene_shader_abi.py requires.
    { stepMode: "vertex", formats: ["float32x4", "float32x2"] },
    { stepMode: "vertex", formats: ["uint32"] },
    // Path distance plus the two endpoint-gap records (exclusion disks) share one buffer.
    { stepMode: "vertex", formats: ["float32", "float32x4", "float32x4"] },
  ];
  const expectedPathAttributesWithJoin = [
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["float32x3"] },
    { stepMode: "vertex", formats: ["unorm8x4"] },
    // Packed widths: the segment's (start, end, previous joint, previous far) and the next
    // segment's (joint, far), as tools/check_scene_shader_abi.py requires.
    { stepMode: "vertex", formats: ["float32x4", "float32x2"] },
    { stepMode: "vertex", formats: ["uint32"] },
    // Path distance plus the two endpoint-gap records (exclusion disks) share one buffer.
    { stepMode: "vertex", formats: ["float32", "float32x4", "float32x4"] },
  ];
  requireOk(
    JSON.stringify(pathAttributes) === JSON.stringify(expectedPathAttributes) ||
      JSON.stringify(pathAttributes) === JSON.stringify(expectedPathAttributesWithJoin),
    `${label} path: unexpected vertex attributes`,
  );
  const primitivePipeline = expectPipeline(
    stream,
    `${label} primitive`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.primitive" &&
      pipeline.vertex_buffer_slots === 2 &&
      pipeline.topology === "triangle-list" &&
      pipeline.depth_stencil?.depth_write_enabled === true,
  );
  requireOk(
    JSON.stringify(pipelineAttributeFormats(primitivePipeline)) ===
      JSON.stringify([
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["unorm8x4"] },
      ]),
    `${label} primitive: unexpected vertex attributes`,
  );
  expectDepthPipeline(primitivePipeline, `${label} primitive`);
  // Axes use the shared GPU path primitive, including its dashing ABI.
  const axisPathPipeline = expectPipeline(
    stream,
    `${label} axis path`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.path" &&
      pipeline.vertex_buffer_slots === 8 &&
      pipeline.topology === "triangle-list" &&
      (pipeline.depth_stencil === undefined ||
        pipeline.depth_stencil.depth_write_enabled === false),
  );
  if (axisPathPipeline.depth_stencil !== undefined)
    expectDepthPipeline(axisPathPipeline, `${label} axis path`, false, "always");
  const axisPathAttributes = JSON.stringify(pipelineAttributeFormats(axisPathPipeline));
  requireOk(
    axisPathAttributes === JSON.stringify(expectedPathAttributes) ||
      axisPathAttributes === JSON.stringify(expectedPathAttributesWithJoin),
    `${label} axis path: unexpected vertex attributes`,
  );
  const imagePipeline = expectPipeline(
    stream,
    `${label} image`,
    (pipeline) => pipeline.builtin_pipeline === "scene.image",
  );
  requireOk(imagePipeline.topology === "triangle-strip", `${label} image: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(imagePipeline)) ===
      JSON.stringify([
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["float32x2"] },
      ]),
    `${label} image: unexpected vertex attributes`,
  );
  expectDepthPipeline(imagePipeline, `${label} image`, false, "always");
  const glyphPipeline = expectPipeline(
    stream,
    `${label} glyph`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(glyphPipeline.topology === "triangle-list", `${label} glyph: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(glyphPipeline)) ===
      JSON.stringify([
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["float32x4"] },
        { stepMode: "vertex", formats: ["float32x4"] },
        { stepMode: "vertex", formats: ["unorm8x4"] },
        { stepMode: "vertex", formats: ["float32"] },
      ]),
    `${label} glyph: unexpected vertex attributes`,
  );
  expectDepthPipeline(glyphPipeline, `${label} glyph`, false, "always");
  const labelsPipeline = expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.labels",
  );
  requireOk(labelsPipeline.topology === "triangle-list", `${label} labels: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(labelsPipeline)) ===
      JSON.stringify([
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["float32x2"] },
      ]),
    `${label} labels: unexpected vertex attributes`,
  );
  requireOk(labelsPipeline.depth_stencil === undefined, `${label} labels: unexpected depth state`);
  const meshPipeline = expectPipeline(
    stream,
    `${label} mesh`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.primitive" &&
      pipeline.vertex_buffer_slots === 3 &&
      pipeline.topology === "triangle-list",
  );
  requireOk(
    JSON.stringify(pipelineAttributeFormats(meshPipeline)) ===
      JSON.stringify([
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["unorm8x4"] },
        { stepMode: "vertex", formats: ["float32x3"] },
      ]),
    `${label} mesh: unexpected vertex attributes`,
  );
  expectDepthPipeline(meshPipeline, `${label} mesh`);
  const textures = commandsOf(stream, "CreateTexture").filter((command) => command.format === "rgba8unorm");
  const writes = commandsOf(stream, "WriteTexture");
  const imageTexture = textures.find((texture) => texture.width === 8 && texture.height === 8);
  const glyphTexture = textures.find((texture) => texture.width === 48 && texture.height === 16);
  const textTexture = textures.find((texture) => texture.width === 128 && texture.height === 60);
  const labelsTexture = commandsOf(stream, "CreateTexture").find(
    (texture) => texture.format === "r32sint" && texture.width === 6 && texture.height === 5,
  );
  requireOk(textures.length >= 3, `${label}: expected image, glyph, and text RGBA8 textures, got ${textures.length}`);
  requireOk(imageTexture !== undefined, `${label}: missing image texture`);
  requireOk(glyphTexture !== undefined, `${label}: missing glyph texture`);
  requireOk(textTexture !== undefined, `${label}: missing text atlas texture`);
  requireOk(labelsTexture !== undefined, `${label}: missing S32 labels texture`);
  for (const texture of [imageTexture, glyphTexture, textTexture]) {
    requireOk(
      texture.usage.includes("COPY_DST") && texture.usage.includes("TEXTURE_BINDING"),
      `${label}: texture ${texture.id} needs COPY_DST and TEXTURE_BINDING usage`,
    );
  }
  requireOk(writes.length >= 4, `${label}: expected image, labels, glyph, and text texture uploads, got ${writes.length}`);
  const imageWrite = writes.find((write) => write.texture_id === imageTexture.id);
  const glyphWrite = writes.find((write) => write.texture_id === glyphTexture.id);
  const textWrite = writes.find((write) => write.texture_id === textTexture.id);
  const labelsWrite = writes.find((write) => write.texture_id === labelsTexture.id);
  requireOk(
    imageWrite?.size?.width === 8 && imageWrite?.size?.height === 8,
    `${label}: image texture upload does not match texture resource`,
  );
  requireOk(
    glyphWrite?.size?.width === 48 && glyphWrite?.size?.height === 16,
    `${label}: glyph texture upload does not match texture resource`,
  );
  requireOk(
    textWrite?.size?.width === 128 && textWrite?.size?.height === 60,
    `${label}: text atlas upload does not match texture resource`,
  );
  requireOk(
    labelsWrite?.size?.width === 6 && labelsWrite?.size?.height === 5,
    `${label}: labels texture upload does not match texture resource`,
  );
  requireOk(imageWrite.bytes_per_row === 32, `${label}: unexpected image upload row pitch`);
  requireOk(labelsWrite.bytes_per_row === 24, `${label}: unexpected labels upload row pitch`);
  requireOk(glyphWrite.bytes_per_row === 192, `${label}: unexpected glyph upload row pitch`);
  requireOk(textWrite.bytes_per_row === 512, `${label}: unexpected text atlas upload row pitch`);
  requireOk(
    commandsOf(stream, "CreateRenderPipeline").length >= 11,
    `${label}: expected at least point, pixel, marker, segment, path, primitive, image, labels, glyph, text, and mesh pipelines`,
  );
}

function expect2DUpdateStreamShape(
  stream,
  label,
  pointInstances = 5,
  { allowSetupCommands = false } = {},
) {
  expectFrameCommandShape(stream, label, 4, { allowOffscreenColorTargets: true });
  expectPanelLocalPresentationBoundary(stream, label, 3);
  if (!allowSetupCommands) {
    expectNoSetupCommands(stream, label);
  }
  expectDraw(stream, 6, pointInstances, `${label} point`);
  expectDraw(stream, 6, 6, `${label} pixel`);
  expectDraw(stream, 6, 4, `${label} marker`);
  expectPulledSegmentDraw(stream, 3, `${label} segment`);
  expectDrawIndexed(stream, 24, 1, `${label} path`);
  expectDraw(stream, 3, 1, `${label} primitive`);
  expectDraw(stream, 4, 1, `${label} image`);
  expectDraw(stream, 6, 1, `${label} labels`);
  expectDraw(stream, 18, 1, `${label} glyph`);
  expectDraw(stream, 24, 1, `${label} text`);
  expectDraw(stream, 6, 1, `${label} mesh`);
}

function expectColorbarScenarioStreamShape(stream, label) {
  const expectedRenderPassCount = 3;
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "EndRenderPass", expectedRenderPassCount, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  const passes = commandsOf(stream, "BeginRenderPass");
  requireOk(
    passes.length === expectedRenderPassCount,
    `${label}: expected ${expectedRenderPassCount} render passes, got ${passes.length}`,
  );
  let canvasTargetCount = 0;
  for (const pass of passes) {
    requireOk(
      Array.isArray(pass.color_attachments) && pass.color_attachments.length === 1,
      `${label}: expected one color attachment`,
    );
    if (pass.color_attachments[0].texture_id === 0) {
      canvasTargetCount++;
      continue;
    }
    requireOk(
      pass.color_attachments[0].texture_id > 0,
      `${label}: expected color target texture id`,
    );
  }
  requireOk(canvasTargetCount >= 1, `${label}: expected at least one canvas render target`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport commands`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor commands`);
  expectPipeline(
    stream,
    `${label} image`,
    (pipeline) => pipeline.builtin_pipeline === "scene.image",
  );
  expectPipeline(
    stream,
    `${label} ramp`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.primitive" &&
      pipeline.topology === "triangle-list",
  );
  expectPipeline(
    stream,
    `${label} ticks`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 3, `${label}: expected image, ramp, and label draws`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected tick indexed draw`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 2, `${label}: expected scalar image and glyph texture uploads`);
}

function expectLegendScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} markers`,
    (pipeline) => pipeline.builtin_pipeline === "scene.marker",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  expectDraw(stream, 6, 18, `${label} marker cloud`);
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected marker and label draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectAnnotationReadoutScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} points`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  expectPipeline(
    stream,
    `${label} readout label`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  expectDraw(stream, 6, 96, `${label} point cloud`);
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected point and label draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectPanelScenarioStreamShape(stream, label, { minViewports = 1, pointInstances = 5 } = {}) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(
    commandsOf(stream, "SetViewport").length >= minViewports,
    `${label}: expected at least ${minViewports} viewport command(s)`,
  );
  requireOk(
    commandsOf(stream, "SetScissor").length >= minViewports,
    `${label}: expected at least ${minViewports} scissor command(s)`,
  );
  expectPipeline(
    stream,
    `${label} points`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  expectPipeline(
    stream,
    `${label} panel chrome`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectDraw(stream, 6, pointInstances, `${label} points`);
  requireOk(commandsOf(stream, "Draw").length >= minViewports, `${label}: expected panel draws`);
  expectWriteCommands(stream, label);
}

function expectLinkedPanelScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  requireOk(commandsOf(stream, "SetViewport").length >= 2, `${label}: expected linked panel viewports`);
  requireOk(commandsOf(stream, "SetScissor").length >= 2, `${label}: expected linked panel scissors`);
  expectPipeline(
    stream,
    `${label} paths`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  requireOk(commandsOf(stream, "DrawIndexed").length >= 2, `${label}: expected linked path draws`);
  expectWriteCommands(stream, label);
}

function expectMixed2D3DPanelScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  requireOk(commandsOf(stream, "SetViewport").length >= 3, `${label}: expected three panel viewports`);
  requireOk(commandsOf(stream, "SetScissor").length >= 3, `${label}: expected three panel scissors`);
  expectPipeline(stream, `${label} trajectories`, (pipeline) => pipeline.builtin_pipeline === "scene.path");
  expectPipeline(stream, `${label} panel chrome`, (pipeline) => pipeline.builtin_pipeline === "scene.primitive");
  expectPipeline(stream, `${label} grids`, (pipeline) => pipeline.builtin_pipeline === "scene.segment");
  expectPipeline(stream, `${label} labels`, (pipeline) => pipeline.builtin_pipeline === "scene.glyph");
  requireOk(commandsOf(stream, "DrawIndexed").length >= 3, `${label}: expected three path draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph atlas upload`);
  expectWriteCommands(stream, label);
}

function expectPanzoomScenarioStreamShape(stream, label) {
  expectPanelScenarioStreamShape(stream, label, { minViewports: 1, pointInstances: 64 });
}

function expectAxes2DScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} path`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  // Spines, ticks and grid lines are stroked guide paths, drawn like the data path.
  requireOk(
    commandsOf(stream, "DrawIndexed").length >= 3,
    `${label}: expected data path and axis guide path draws`,
  );
  expectPipeline(
    stream,
    `${label} axis labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected path draw`);
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected axis or label draw`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectPathDashScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipeline(stream, label, (pipeline) => pipeline.builtin_pipeline === "scene.path");
  // Two dashed curves and two dashed grids: scan, carry and resolve passes for each.
  requireOk(
    commandsOf(stream, "DispatchWorkgroups").length >= 12,
    `${label}: expected the dash scan, carry and resolve passes of four dashed paths`,
  );
  requireOk(
    commandsOf(stream, "CreateComputePipeline").length >= 3,
    `${label}: expected the three dash compute pipelines`,
  );
  requireOk(
    commandsOf(stream, "DrawIndexed").length >= 5,
    `${label}: expected curve and guide path draws`,
  );
}

function expectStreamingDaqScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectPipeline(
    stream,
    `${label} traces and overlays`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} axis labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 6, `${label}: expected DAQ and axis draws`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 8, `${label}: expected retained DAQ uploads`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectAxisLabelsScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} guide and axis primitives`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected guide, axis, and label draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectTextBlockScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectPipeline(
    stream,
    `${label} text`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected text draw`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectOverlayCardScenarioStreamShape(stream, label) {
  expectTextBlockScenarioStreamShape(stream, label);
  expectPipeline(
    stream,
    `${label} overlay card`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  requireOk(commandsOf(stream, "Draw").length >= 3, `${label}: expected signal, card, and text draws`);
}

function expectGuideLineScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} guides`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected guide line draw`);
}

function expectGuideSpanScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} spans`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected guide span draw`);
}

function expectBarsBandsScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} bars and bands`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected bar or band draw`);
}

function expectHistogramScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} bars`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectDraw(stream, 144, 1, `${label} bars`);
}

function expectControllerMeshScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} mesh`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.mesh" ||
      pipeline.builtin_pipeline === "scene.primitive",
  );
  requireOk(
    commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 1,
    `${label}: expected mesh draw`,
  );
}

function expectSampledField2DScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} image`,
    (pipeline) => pipeline.builtin_pipeline === "scene.image",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected image draw`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected field texture upload`);
}

function expectColormapScaleScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} points`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  expectDraw(stream, 6, 5, `${label} scalar points`);
}

function expectPanelBackgroundScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} primitive`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected primitive draw`);
}

function orderedIndexedDraws(stream, pipelineNames) {
  const pipelines = new Map(commandsOf(stream, "CreateRenderPipeline").map((p) => [p.id, p]));
  const active = new Map();
  const draws = [];
  for (const command of stream.commands) {
    if (command.cmd === "SetPipeline") active.set(command.pass_id, command.pipeline_id);
    if (command.cmd !== "DrawIndexed") continue;
    const pipeline = pipelines.get(active.get(command.pass_id));
    if (pipelineNames.includes(pipeline?.builtin_pipeline)) draws.push({ ...command, pipeline });
  }
  return draws;
}

function expectPaintPipeline(pipeline, label) {
  requireOk(pipeline.topology === "triangle-list", `${label}: expected triangle-list paint coverage`);
  requireOk(pipeline.depth_stencil === undefined, `${label}: paint must not carry depth state`);
  const blend = pipeline.color_targets?.[0]?.blend;
  requireOk(
    blend?.color.src_factor === "src-alpha" &&
      blend.color.dst_factor === "one-minus-src-alpha" && blend.color.operation === "add" &&
      blend.alpha.src_factor === "one" &&
      blend.alpha.dst_factor === "one-minus-src-alpha" && blend.alpha.operation === "add",
    `${label}: paint must use linear source-over color and alpha blend state`,
  );
}

function expectCompositePolygonScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} polygon fill`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} polygon stroke`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  expectDrawIndexed(stream, 42, 1, `${label} holed polygon fill`);
  expectDrawIndexed(stream, 84, 1, `${label} holed polygon stroke`);
  const draws = orderedIndexedDraws(stream, ["scene.primitive", "scene.path"]);
  const expected = [
    ["scene.primitive", 0, 42], ["scene.path", 0, 84],
    ["scene.primitive", 0, 24], ["scene.path", 0, 60],
    ["scene.primitive", 24, 6], ["scene.path", 60, 24],
    ["scene.primitive", 30, 6], ["scene.path", 84, 24],
  ];
  requireOk(draws.length === expected.length, `${label}: expected eight ordered fill/stroke spans`);
  for (let i = 0; i < expected.length; i++) {
    const [name, first, count] = expected[i];
    const draw = draws[i];
    requireOk(
      draw.pipeline.builtin_pipeline === name && draw.first_index === first &&
        draw.index_count === count && draw.instance_count === 1 && draw.base_vertex === 0,
      `${label}: unexpected polygon span ${i}: ${JSON.stringify(draw)}`,
    );
    expectPaintPipeline(draw.pipeline, `${label} span ${i}`);
  }
  requireOk(
    commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 2,
    `${label}: expected polygon fill and stroke draws`,
  );
}

function expectLinkedPanelsAxesScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  requireOk(commandsOf(stream, "SetViewport").length >= 4, `${label}: expected linked panel viewports`);
  requireOk(commandsOf(stream, "SetScissor").length >= 4, `${label}: expected linked panel scissors`);
  expectPipeline(
    stream,
    `${label} path`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  expectPipeline(
    stream,
    `${label} segments`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "DrawIndexed").length >= 2, `${label}: expected path/segment draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectScalebarMeasurementScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  requireOk(commandsOf(stream, "SetViewport").length >= 3, `${label}: expected workflow panel viewports`);
  expectPipeline(
    stream,
    `${label} images`,
    (pipeline) => pipeline.builtin_pipeline === "scene.image",
  );
  expectPipeline(
    stream,
    `${label} mesh`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.mesh" ||
      pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected image or glyph texture upload`);
  requireOk(
    commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 4,
    `${label}: expected image, mesh, scale-bar, and label draws`,
  );
}

function expectSurfaceGridScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} mesh`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.mesh" ||
      pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} wireframe`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  requireOk(
    commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 2,
    `${label}: expected surface and wireframe draws`,
  );
}

function expectChoroplethScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} polygon fill`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} polygon stroke`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  const draws = orderedIndexedDraws(stream, ["scene.primitive", "scene.path"]);
  requireOk(draws.length === 2, `${label}: COLLECTION must retain two batched paint draws`);
  const expected = [["scene.primitive", 32517], ["scene.path", 65898]];
  for (let i = 0; i < expected.length; i++) {
    const [name, count] = expected[i];
    requireOk(
      draws[i].pipeline.builtin_pipeline === name && draws[i].first_index === 0 &&
        draws[i].index_count === count && draws[i].instance_count === 1 &&
        draws[i].base_vertex === 0,
      `${label}: unexpected collection paint draw ${i}`,
    );
    expectPaintPipeline(draws[i].pipeline, `${label} collection role ${i}`);
  }
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  requireOk(
    commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 4,
    `${label}: expected polygon, colorbar, and label draws`,
  );
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectPointUpdateScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} point`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected point draw`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 3, `${label}: expected point data uploads`);
}

function expectVisibilityScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} point`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected visible point draws`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 6, `${label}: expected visible point uploads`);
}

function expectDepthTestScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const depthOn = expectPipeline(
    stream,
    `${label} depth-enabled point`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.point" &&
      pipeline.depth_stencil?.depth_write_enabled === true,
  );
  expectDepthPipeline(depthOn, `${label} depth-enabled point`);
  const depthOff = expectPipeline(
    stream,
    `${label} depth-disabled point`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.point" &&
      (pipeline.depth_stencil === undefined || pipeline.depth_stencil.depth_write_enabled === false),
  );
  if (depthOff.depth_stencil !== undefined) {
    expectDepthPipeline(depthOff, `${label} depth-disabled point`, false, "always");
  }
  requireOk(commandsOf(stream, "SetViewport").length >= 2, `${label}: expected comparison panel viewports`);
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected point draws`);
}

function expectAlphaBlendingScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const pipeline = expectPipeline(
    stream,
    `${label} primitive`,
    (candidate) =>
      candidate.builtin_pipeline === "scene.primitive" &&
      candidate.color_targets?.[0]?.blend !== undefined,
  );
  const target = pipeline.color_targets?.[0];
  requireOk(target?.blend !== undefined, `${label}: expected primitive color-target blend state`);
  requireOk(
    target.blend.color.src_factor === "src-alpha" &&
      target.blend.color.dst_factor === "one-minus-src-alpha" &&
      target.blend.color.operation === "add",
    `${label}: unexpected source-over color blend state`,
  );
  requireOk(
    target.blend.alpha.src_factor === "one" &&
      target.blend.alpha.dst_factor === "one-minus-src-alpha" &&
      target.blend.alpha.operation === "add",
    `${label}: unexpected source-over alpha blend state`,
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected blended primitive draw`);
}

function expectGalaxyScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(stream, `${label} background stars`, (candidate) =>
    candidate.builtin_pipeline === "scene.point");
  const marker = expectPipeline(
    stream,
    `${label} additive particles`,
    (candidate) =>
      candidate.builtin_pipeline === "scene.marker" &&
      candidate.color_targets?.[0]?.blend !== undefined,
  );
  const blend = marker.color_targets[0].blend;
  requireOk(
    blend.color.src_factor === "src-alpha" &&
      blend.color.dst_factor === "one" &&
      blend.color.operation === "add",
    `${label}: unexpected additive color blend state`,
  );
  requireOk(
    blend.alpha.src_factor === "one" &&
      blend.alpha.dst_factor === "one-minus-src-alpha" &&
      blend.alpha.operation === "add",
    `${label}: unexpected additive alpha blend state`,
  );
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected sprite atlas upload`);
  requireOk(
    commandsOf(stream, "Draw").some((command) => command.instance_count >= 60000),
    `${label}: expected dense galaxy particle draw`,
  );
}

function expectPointCloudScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const pixel = expectPipeline(
    stream,
    `${label} depth-tested pixels`,
    (candidate) =>
      candidate.builtin_pipeline === "scene.pixel" &&
      candidate.depth_stencil?.depth_write_enabled === true,
  );
  expectDepthPipeline(pixel, `${label} depth-tested pixels`);
  requireOk(
    commandsOf(stream, "Draw").some((command) => command.instance_count >= 100000),
    `${label}: expected bounded dense point-cloud draw`,
  );
  requireOk(
    commandsOf(stream, "WriteBuffer").length >= 3,
    `${label}: expected position, color, and pixel-size uploads`,
  );
}

function expectSvgTigerScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectPipeline(
    stream,
    `${label} fill mesh`,
    (candidate) =>
      candidate.builtin_pipeline === "scene.mesh" ||
      candidate.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(stream, `${label} strokes`, (candidate) => candidate.builtin_pipeline === "scene.path");
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected indexed fill draw`);
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected path stroke draw`);
}

function expectTerrainReliefScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const mesh = expectPipeline(
    stream,
    `${label} textured mesh`,
    (candidate) => candidate.builtin_pipeline === "scene.mesh",
  );
  requireOk(
    mesh.multisample?.sample_count === 4,
    `${label}: expected capability-lowered 4-sample mesh pipeline`,
  );
  const renderPasses = commandsOf(stream, "BeginRenderPass");
  requireOk(
    renderPasses.some(
      (pass) =>
        (pass.color_attachments?.[0]?.resolve_target_texture_id ??
          pass.color_attachments?.[0]?.resolve_target?.texture_id ?? 0) > 0,
    ),
    `${label}: expected MSAA resolve to panel-local presentation texture`,
  );
  requireOk(
    renderPasses.some((pass) => pass.color_attachments?.[0]?.texture_id === 0),
    `${label}: expected explicit browser presentation pass`,
  );
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected orthoimage upload`);
  requireOk(
    commandsOf(stream, "DrawIndexed").some((command) => command.index_count >= 1000000),
    `${label}: expected dense indexed terrain draw`,
  );
}

function expectCorticalActivityScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const mesh = expectPipeline(
    stream,
    `${label} cortical mesh`,
    (candidate) => candidate.topology === "triangle-list" && candidate.vertex_buffer_slots >= 3,
  );
  expectDepthPipeline(mesh, `${label} cortical mesh`);
  expectPipeline(
    stream,
    `${label} annotations`,
    (candidate) => candidate.builtin_pipeline === "scene.glyph",
  );
  requireOk(
    commandsOf(stream, "DrawIndexed").some((command) => command.index_count >= 1900000),
    `${label}: expected full cortical indexed draw`,
  );
  requireOk(commandsOf(stream, "WriteBuffer").length >= 8, `${label}: expected cortical uploads`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectMaterialMeshScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const mesh = expectPipeline(
    stream,
    `${label} mesh`,
    (pipeline) =>
      pipeline.topology === "triangle-list" &&
      pipeline.vertex_buffer_slots >= 3 &&
      pipeline.bind_group_layout_ids.length >= 2,
  );
  expectDepthPipeline(mesh, `${label} mesh`);
  requireOk(
    mesh.bind_group_layout_ids.length >= 2,
    `${label}: expected material bind group layout on mesh pipeline`,
  );
  requireOk(commandsOf(stream, "SetViewport").length >= 3, `${label}: expected material panel viewports`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 3, `${label}: expected material mesh draws`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 6, `${label}: expected mesh and material buffer uploads`);
}

function expectLightingScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const sphere = expectPipeline(
    stream,
    `${label} sphere`,
    (pipeline) => pipeline.builtin_pipeline === "scene.sphere",
  );
  expectDepthPipeline(sphere, `${label} sphere`);
  expectSphereImpostorShaderContract(stream, sphere, `${label} sphere`);
  requireOk(
    sphere.bind_group_layout_ids.length >= 2,
    `${label}: expected material bind group layout on sphere pipeline`,
  );
  requireOk(commandsOf(stream, "SetViewport").length >= 3, `${label}: expected lighting panel viewports`);
  requireOk(commandsOf(stream, "Draw").length >= 3, `${label}: expected lit sphere draws`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 6, `${label}: expected sphere and material buffer uploads`);
}

function expectTexturedPlanetScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const mesh = expectPipeline(
    stream,
    `${label} textured mesh`,
    (pipeline) => pipeline.builtin_pipeline === "scene.mesh",
  );
  expectDepthPipeline(mesh, `${label} textured mesh`);
  requireOk(
    mesh.color_targets.every((target) => target.format === "rgba16float"),
    `${label}: expected high-precision linear presentation target`,
  );
  requireOk(
    mesh.bind_group_layout_ids.length >= 2,
    `${label}: expected material or texture bind group layouts on mesh pipeline`,
  );
  const point = expectPipeline(
    stream,
    `${label} debris points`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  expectDepthPipeline(point, `${label} debris points`);
  const pointDraws = commandsOf(stream, "Draw");
  const debrisDraw = pointDraws.find(
    (draw) => draw.instance_count > 2000 && draw.instance_count < 5000,
  );
  requireOk(
    debrisDraw !== undefined,
    `${label}: expected more than 1000 real catalogued debris points`,
  );
  requireOk(
    pointDraws.some((draw) => draw.instance_count >= 8000 && draw.instance_count < 20000),
    `${label}: expected the prepared Gaia bright-star layer`,
  );
  requireOk(
    pointDraws.some((draw) => draw.instance_count > 0 && draw.instance_count < 2000),
    `${label}: expected the bright Gaia halo layer`,
  );
  const path = expectPipeline(
    stream,
    `${label} orbit paths`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  expectDepthPipeline(path, `${label} orbit paths`, false);
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected star and debris point draws`);
  requireOk(
    commandsOf(stream, "DrawIndexed").length >= 3,
    `${label}: expected planet, atmosphere, and 2MASS sky mesh draws`,
  );
  requireOk(commandsOf(stream, "WriteTexture").length >= 2, `${label}: expected planet and 2MASS texture uploads`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 4, `${label}: expected mesh and material uploads`);
}

function expectProteinScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  const sphere = expectPipeline(
    stream,
    `${label} sphere`,
    (pipeline) => pipeline.builtin_pipeline === "scene.sphere",
  );
  expectDepthPipeline(sphere, `${label} sphere`);
  expectSphereImpostorShaderContract(stream, sphere, `${label} sphere`);
  requireOk(
    sphere.bind_group_layout_ids.length >= 2,
    `${label}: expected material bind group layout on protein sphere pipeline`,
  );
  expectPipeline(
    stream,
    `${label} crosshair`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  requireOk(commandsOf(stream, "Draw").length >= 2, `${label}: expected atom and selection sphere draws`);
  const atomDraw = commandsOf(stream, "Draw").find(
    (draw) => [6406, 602].includes(draw.instance_count),
  );
  requireOk(atomDraw !== undefined, `${label}: expected canonical 6M0J or temporary 1UBQ atoms`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected crosshair segment draw`);
  requireOk(commandsOf(stream, "WriteBuffer").length >= 8, `${label}: expected protein data and material uploads`);
  // The desktop AO settings apply on the web route too: GTAO runs and the atoms read its product.
  const streamText = JSON.stringify(stream);
  requireOk(
    streamText.includes("scene.gtao raw visibility fragment"),
    `${label}: expected the protein GTAO visibility pass`,
  );
  requireOk(
    streamText.includes("dvz_ambient_visibility_tex"),
    `${label}: expected protein spheres to read ambient visibility`,
  );
  requireOk(
    commandsOf(stream, "CreateTexture").some((texture) => texture.format === "r32float"),
    `${label}: expected r32float GTAO products`,
  );
}

function expectLinkedProbeColorbarScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 2, `${label}: expected linked-panel viewports`);
  requireOk(commandsOf(stream, "SetScissor").length >= 2, `${label}: expected linked-panel scissors`);
  expectPipeline(
    stream,
    `${label} images`,
    (pipeline) => pipeline.builtin_pipeline === "scene.image",
  );
  expectPipeline(
    stream,
    `${label} probe markers`,
    (pipeline) => pipeline.builtin_pipeline === "scene.marker",
  );
  expectPipeline(
    stream,
    `${label} segments`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} primitive ramp`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 5, `${label}: expected images, markers, ramp, and labels`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected axis or colorbar segments`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 3, `${label}: expected two fields and glyph texture uploads`);
}

function expectScientificPlottingScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 3, `${label}: expected multi-panel viewports`);
  requireOk(commandsOf(stream, "SetScissor").length >= 3, `${label}: expected multi-panel scissors`);
  expectPipeline(
    stream,
    `${label} primitive plots`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} segment guides`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} path traces`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 3, `${label}: expected primitive and label draws`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 3, `${label}: expected segment and path indexed draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expectVectorScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} straight vectors`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} curved vectors`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  requireOk(commandsOf(stream, "DrawIndexed").length >= 2, `${label}: expected segment and path draws`);
  expectWriteCommands(stream, label);
}

function expectWindFieldScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} scalar field`,
    (pipeline) => pipeline.builtin_pipeline === "scene.image",
  );
  expectPipeline(
    stream,
    `${label} streamlines`,
    (pipeline) => pipeline.builtin_pipeline === "scene.path",
  );
  expectPipeline(
    stream,
    `${label} vector arrows`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} colorbar ramp`,
    (pipeline) => pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} labels`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  requireOk(commandsOf(stream, "Draw").length >= 3, `${label}: expected image, colorbar, and labels`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 2, `${label}: expected segment and path draws`);
  requireOk(commandsOf(stream, "WriteTexture").length >= 2, `${label}: expected field and glyph texture uploads`);
}

function expectIsolinesScenarioStreamShape(stream, label) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  expectPipeline(
    stream,
    `${label} surface mesh`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.mesh" ||
      pipeline.builtin_pipeline === "scene.primitive",
  );
  expectPipeline(
    stream,
    `${label} contour segments`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  requireOk(commandsOf(stream, "Draw").length >= 1, `${label}: expected mesh draw`);
  requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected contour segment draw`);
  expectWriteCommands(stream, label);
}

function expectScaleBarScenarioStreamShape(stream, label, { reference = "point" } = {}) {
  expectAllShadersWgsl(stream, label);
  expectPipelineMetadata(stream, label);
  expectCommandCount(stream, "HelloRenderer", 1, label);
  expectCommandCount(stream, "RendererHelloReply", 1, label);
  expectCommandCount(stream, "BeginCommandEncoder", 1, label);
  expectCommandCount(stream, "FinishCommandEncoder", 1, label);
  expectCommandCount(stream, "QueueSubmit", 1, label);
  requireOk(commandsOf(stream, "BeginRenderPass").length >= 1, `${label}: expected render pass`);
  requireOk(commandsOf(stream, "SetViewport").length >= 1, `${label}: expected viewport command`);
  requireOk(commandsOf(stream, "SetScissor").length >= 1, `${label}: expected scissor command`);
  if (reference === "point") {
    expectPipeline(
      stream,
      `${label} point`,
      (pipeline) => pipeline.builtin_pipeline === "scene.point",
    );
  } else if (reference === "path") {
    expectPipeline(
      stream,
      `${label} path`,
      (pipeline) => pipeline.builtin_pipeline === "scene.path",
    );
  }
  expectPipeline(
    stream,
    `${label} scale segment`,
    (pipeline) => pipeline.builtin_pipeline === "scene.segment",
  );
  expectPipeline(
    stream,
    `${label} scale label`,
    (pipeline) => pipeline.builtin_pipeline === "scene.glyph",
  );
  if (reference === "point") {
    expectDraw(stream, 6, 5, `${label} point`);
  }
  const indexedDraws = commandsOf(stream, "DrawIndexed").length;
  const expectedIndexedDraws = reference === "path" ? 2 : 1;
  requireOk(
    indexedDraws >= expectedIndexedDraws,
    `${label}: expected at least ${expectedIndexedDraws} indexed draw(s)`,
  );
  requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected glyph texture upload`);
}

function expect3DSceneStreamShape(stream, label) {
  expectCommonSceneStreamShape(stream, label, 2, { allowOffscreenColorTargets: true });
  expectDraw(stream, 6, 3, `${label} sphere`);
  expectDraw(stream, 36, 1, `${label} mesh`);
  const spherePipeline = expectPipeline(
    stream,
    `${label} sphere`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.sphere" &&
      pipeline.vertex_buffer_slots === 3 &&
      pipeline.topology === "triangle-list",
  );
  requireOk(
    JSON.stringify(pipelineAttributeFormats(spherePipeline)) ===
      JSON.stringify([
        { stepMode: "instance", formats: ["float32x3"] },
        { stepMode: "instance", formats: ["unorm8x4"] },
        { stepMode: "instance", formats: ["float32"] },
      ]),
    `${label} sphere: unexpected vertex attributes`,
  );
  expectDepthPipeline(spherePipeline, `${label} sphere`);
  expectSphereImpostorShaderContract(stream, spherePipeline, `${label} sphere`);
  const meshPipeline = expectPipeline(
    stream,
    `${label} mesh`,
    (pipeline) =>
      pipeline.builtin_pipeline === "scene.mesh" &&
      pipeline.vertex_buffer_slots === 4 &&
      pipeline.topology === "triangle-list",
  );
  requireOk(
    JSON.stringify(pipelineAttributeFormats(meshPipeline)) ===
      JSON.stringify([
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["unorm8x4"] },
        { stepMode: "vertex", formats: ["float32x3"] },
        { stepMode: "vertex", formats: ["float32x2"] },
      ]),
    `${label} mesh: unexpected vertex attributes`,
  );
  expectDepthPipeline(meshPipeline, `${label} mesh`);
  requireOk(
    commandsOf(stream, "CreateBindGroup").some((command) =>
      command.entries?.some((entry) => entry.binding_type === "sampled_texture") &&
      command.entries?.some((entry) => entry.binding_type === "sampler")),
    `${label} mesh: missing sampled texture bind group`,
  );
  requireOk(
    commandsOf(stream, "WriteTexture").some(
      (command) => command.size?.width === 16 && command.size?.height === 16,
    ),
    `${label} mesh: missing texture upload`,
  );
  requireOk(
    commandsOf(stream, "CreateRenderPipeline").filter(
      (pipeline) =>
        pipeline.builtin_pipeline === "scene.sphere" || pipeline.builtin_pipeline === "scene.mesh",
    ).length === 2,
    `${label}: expected sphere and textured mesh pipelines`,
  );
}

function expect3DUpdateStreamShape(stream, label) {
  expectFrameCommandShape(stream, label, 2, { allowOffscreenColorTargets: true });
  expectNoSetupCommands(stream, label);
  expectDraw(stream, 6, 3, `${label} sphere`);
  expectDraw(stream, 36, 1, `${label} mesh`);
}

function expectTimerScenarioStreamShape(
  stream,
  label,
  { allowSetupCommands = true, expectedRenderPassCount = 2 } = {},
) {
  expectFrameCommandShape(stream, label, expectedRenderPassCount, {
    allowOffscreenColorTargets: true,
  });
  if (!allowSetupCommands) {
    expectNoSetupCommands(stream, label);
  }
  expectDraw(stream, 6, 8, `${label} point`);
  expectDraw(stream, 3, 1, `${label} resolve`);
  if (!allowSetupCommands) {
    return;
  }
  const pointPipeline = expectPipeline(
    stream,
    `${label} point`,
    (pipeline) => pipeline.builtin_pipeline === "scene.point",
  );
  requireOk(pointPipeline.topology === "triangle-list", `${label} point: unexpected topology`);
  requireOk(
    JSON.stringify(pipelineAttributeFormats(pointPipeline)) ===
      JSON.stringify([
        { stepMode: "instance", formats: ["float32x3"] },
        { stepMode: "instance", formats: ["unorm8x4"] },
        { stepMode: "instance", formats: ["float32"] },
      ]),
    `${label} point: unexpected vertex attributes`,
  );
  requireOk(
    commandsOf(stream, "CreateRenderPipeline").filter(
      (pipeline) => pipeline.builtin_pipeline === "scene.point",
    ).length === 1,
    `${label}: expected one point pipeline`,
  );
}

function makeCubeMesh(size) {
  const s = size / 2;
  const faces = [
    { n: [0, 0, 1], c: [90, 170, 255, 255], v: [[-s, -s, s], [s, -s, s], [-s, s, s], [s, -s, s], [s, s, s], [-s, s, s]] },
    { n: [0, 0, -1], c: [255, 135, 210, 255], v: [[s, -s, -s], [-s, -s, -s], [s, s, -s], [-s, -s, -s], [-s, s, -s], [s, s, -s]] },
    { n: [1, 0, 0], c: [85, 230, 190, 255], v: [[s, -s, s], [s, -s, -s], [s, s, s], [s, -s, -s], [s, s, -s], [s, s, s]] },
    { n: [-1, 0, 0], c: [255, 190, 90, 255], v: [[-s, -s, -s], [-s, -s, s], [-s, s, -s], [-s, -s, s], [-s, s, s], [-s, s, -s]] },
    { n: [0, 1, 0], c: [170, 125, 255, 255], v: [[-s, s, s], [s, s, s], [-s, s, -s], [s, s, s], [s, s, -s], [-s, s, -s]] },
    { n: [0, -1, 0], c: [245, 115, 95, 255], v: [[-s, -s, -s], [s, -s, -s], [-s, -s, s], [s, -s, -s], [s, -s, s], [-s, -s, s]] },
  ];
  const positions = [];
  const colors = [];
  const normals = [];
  const texcoords = [];
  const faceUv = [[0, 0], [1, 0], [0, 1], [1, 0], [1, 1], [0, 1]];
  for (const face of faces) {
    for (let i = 0; i < face.v.length; i++) {
      const vertex = face.v[i];
      positions.push(...vertex);
      colors.push(255, 255, 255, 255);
      normals.push(...face.n);
      texcoords.push(...faceUv[i]);
    }
  }
  return {
    positions: new Float32Array(positions),
    colors: new Uint8Array(colors),
    normals: new Float32Array(normals),
    texcoords: new Float32Array(texcoords),
  };
}

function makeCheckerTexture(width, height) {
  const pixels = new Uint8Array(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const i = (y * width + x) * 4;
      const checker = ((x >> 2) ^ (y >> 2)) & 1;
      pixels[i + 0] = checker ? 65 : 245;
      pixels[i + 1] = checker ? 180 : 115;
      pixels[i + 2] = checker ? 230 : 80;
      pixels[i + 3] = 255;
    }
  }
  return pixels;
}

function makeGlyphAtlas(width, height) {
  const pixels = new Uint8Array(width * height * 4);
  const cell = Math.floor(width / 3);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const letter = Math.min(2, Math.floor(x / cell));
      const lx = x - letter * cell;
      const top = y <= 2;
      const bottom = y >= height - 3;
      const left = lx <= 2;
      const right = lx >= cell - 4;
      const fill =
        (letter === 0 && (left || top || bottom || (right && y > 2 && y < height - 3))) ||
        (letter === 1 && y >= height / 2 && Math.abs(lx - cell / 2) <= Math.max(1, y - height / 2)) ||
        (letter === 2 && (top || bottom || Math.abs(lx - (cell - 1 - y)) <= 1));
      if (!fill) continue;
      const i = (y * width + x) * 4;
      pixels[i + 0] = 255;
      pixels[i + 1] = 255;
      pixels[i + 2] = 255;
      pixels[i + 3] = 255;
    }
  }
  return pixels;
}

function setF32(Module, visual, attrPtr, dataPtr, count, label) {
  expectStatus(Module._dvz_wasm_api_visual_set_f32(visual, attrPtr, dataPtr, count), 0, label);
}

function setRGBA8(Module, visual, attrPtr, dataPtr, count, label) {
  expectStatus(Module._dvz_wasm_api_visual_set_rgba8(visual, attrPtr, dataPtr, count), 0, label);
}

function setU32(Module, visual, attrPtr, dataPtr, count, label) {
  expectStatus(Module._dvz_wasm_api_visual_set_u32(visual, attrPtr, dataPtr, count), 0, label);
}

function createBuffer(Module, scene, usage, stride, byteSize, label) {
  const buffer = Module._dvz_wasm_api_buffer(scene, usage, stride, byteSize);
  requireOk(buffer !== 0, `${label}: scene buffer creation failed`);
  return buffer;
}

function setBufferData(Module, buffer, dataPtr, byteSize, label) {
  expectStatus(Module._dvz_wasm_api_buffer_set_data(buffer, dataPtr, byteSize), 0, label);
}

function setAttrBuffer(Module, visual, attrPtr, buffer, byteOffset, count, label) {
  expectStatus(
    Module._dvz_wasm_api_visual_set_attr_buffer(visual, attrPtr, buffer, byteOffset, count),
    0,
    label,
  );
}

function setStandardMaterial(Module, visual, label, roughness = 0.42, metallic = 0.04) {
  expectStatus(
    Module._dvz_wasm_api_visual_set_material(
      visual,
      DVZ_MATERIAL_MODEL_STANDARD,
      1.0,
      1.05, 0.96, 1.0, 1.0,
      0.24, 0.82, 0.24, 26.0,
      roughness, 0.52, metallic,
      0.0, 0.0, 0.0, 0.16,
    ),
    0,
    label,
  );
}

function setSegmentCaps(Module, visual, startCap, endCap, label) {
  expectStatus(Module._dvz_wasm_api_visual_set_segment_caps(visual, startCap, endCap), 0, label);
}

function setPathCaps(Module, visual, startCap, endCap, label) {
  expectStatus(Module._dvz_wasm_api_visual_set_path_caps(visual, startCap, endCap), 0, label);
}

function setPathJoin(Module, visual, join, miterLimit, label) {
  expectStatus(Module._dvz_wasm_api_visual_set_path_join(visual, join, miterLimit), 0, label);
}

function setLabelsS32(
  Module,
  visual,
  valuesPtr,
  width,
  height,
  categoryIdsPtr,
  colorsPtr,
  categoryCount,
  label,
) {
  expectStatus(
    Module._dvz_wasm_api_visual_set_labels_s32(
      visual,
      valuesPtr,
      width,
      height,
      categoryIdsPtr,
      colorsPtr,
      categoryCount,
    ),
    0,
    label,
  );
}

function setCapabilities(
  Module,
  scene,
  maxTextureDimension2d,
  maxBindGroups,
  maxVertexBuffers,
  maxBufferSize,
  minTextureCopyBytesPerRowAlignment,
  maxSampleCount,
  label,
  { supportsColorBlending = true, maxColorAttachments = 8, supportsFloatRenderTargets = true } = {},
) {
  expectStatus(
    Module._dvz_wasm_api_set_capabilities(
      scene,
      maxTextureDimension2d,
      maxBindGroups,
      maxVertexBuffers,
      maxBufferSize,
      minTextureCopyBytesPerRowAlignment,
      maxSampleCount,
      supportsColorBlending ? 1 : 0,
      maxColorAttachments,
      supportsFloatRenderTargets ? 1 : 0,
    ),
    0,
    label,
  );
}

const { default: createModule } = await import(pathToFileURL(modulePath).href);
const Module = await createModule({
  locateFile: (path) => join(dirname(modulePath), path),
});
// An explicit fixture checkout also supplies assets normally preloaded by CMake. Linked
// worktrees without data at build time otherwise mount the planet files but miss these assets.
if (process.env.DVZ_WASM_SMOKE_FIXTURE_ROOT) {
  for (const directory of [
    "data/examples/us_state_choropleth/prepared",
    "data/assets/textures",
  ]) {
    requireOk(await mountOptionalHostDirectory(Module, directory), `fixture directory unavailable: ${directory}`);
  }
  requireOk(
    await mountOptionalHostDirectory(Module, "data/examples/proteins/6m0j/prepared") ||
    await mountOptionalHostDirectory(Module, "data/examples/proteins/1ubq/prepared"),
    "prepared protein fixture unavailable",
  );
}
const smokeSize = 64;

// Focused synthetic scenarios need no prepared scientific data fixtures.
const focusedScenarioId = process.env.DVZ_WASM_SMOKE_SCENARIO;
const focusedScenarioChecks = new Map([
  ["features_indexed_item_state", {
    shape: expectIndexedItemStateScenarioStreamShape,
    frameTime: 1.1,
    sparseState: true,
  }],
  ["features_scientific_wboit", {
    shape: expectScientificWboitScenarioStreamShape,
    cameraStart: [280, 320],
    cameraEnd: [320, 350],
    minUniformUpdates: 2,
    frameTime: 1.1,
    minDataUpdates: 6,
    minDataBytes: 768 * 4,
  }],
  ["features_path_dash", {
    shape: expectPathDashScenarioStreamShape,
  }],
  ["features_axes_2d", {
    shape: expectAxes2DScenarioStreamShape,
  }],
  ["features_sampled_planes", {
    shape: expectSampledPlanesScenarioStreamShape,
    cameraStart: [200, 300],
    cameraEnd: [240, 330],
    minUniformUpdates: 3,
  }],
]);
if (focusedScenarioId) {
  const check = focusedScenarioChecks.get(focusedScenarioId);
  requireOk(check !== undefined, `unknown focused scenario ${focusedScenarioId}`);
  const label = `focused ${focusedScenarioId}`;
  const scene = Module._dvz_wasm_api_scene(1280, 720);
  requireOk(scene !== 0, `${label}: scene creation failed`);
  try {
    setCapabilities(Module, scene, 4096, 4, 8, 256 * 1024 * 1024, 256, 8,
      `${label} capabilities`);
    expectStatus(Module._dvz_wasm_api_scenario_create(scene, scenarioIndex(Module, focusedScenarioId)),
      0, `${label} create`);
    const figure = Module._dvz_wasm_api_scenario_figure(scene);
    const initial = emitStream(Module, scene, figure, `${label} initial`);
    const stateBankId = check.shape(initial.stream, `${label} initial`);
    if (check.cameraStart !== undefined) {
    expectStatus(Module._dvz_wasm_api_scenario_pointer(
      scene, DVZ_POINTER_EVENT_PRESS, ...check.cameraStart, DVZ_POINTER_BUTTON_LEFT, 0, 1, 100),
    0, `${label} press`);
    expectStatus(Module._dvz_wasm_api_scenario_pointer(
      scene, DVZ_POINTER_EVENT_MOVE, ...check.cameraEnd, DVZ_POINTER_BUTTON_LEFT, 0, 1, 116),
    0, `${label} move`);
    expectStatus(Module._dvz_wasm_api_scenario_pointer(
      scene, DVZ_POINTER_EVENT_RELEASE, ...check.cameraEnd, DVZ_POINTER_BUTTON_LEFT, 0, 1, 132),
    0, `${label} release`);
    const changed = emitIncrementalPacketStream(Module, scene, figure, `${label} camera`);
    requireOk(changed.update.decoded.commands.filter((command) =>
      command.cmd === "WriteBuffer").length >= check.minUniformUpdates,
    `${label}: camera uniform updates missing`);
    }
    if (check.frameTime !== undefined) {
      expectStatus(Module._dvz_wasm_api_scenario_frame(scene, check.frameTime, 1 / 60),
        0, `${label} retained update frame`);
      const animated = emitIncrementalPacketStream(Module, scene, figure, `${label} animation`);
      if (check.sparseState) {
        const writes = animated.update.decoded.commands.filter((command) =>
          command.cmd === "WriteBuffer" && command.buffer_id === stateBankId);
        requireOk(writes.length === 2 && writes.every((write) => write.size === 4),
          `${label}: expected only two four-byte state writes: ${JSON.stringify(writes.map(w => ({size:w.size, offset:w.offset})))}`);
        requireOk(new Set(writes.map((write) => write.offset)).has(11 * 4) &&
          new Set(writes.map((write) => write.offset)).has(4000 * 4),
          `${label}: distant state slots were not preserved`);
        requireOk(!animated.update.decoded.commands.some((command) => command.cmd === "CreateBuffer"),
          `${label}: warm state update allocated a GPU buffer`);
      } else {
      requireOk(animated.update.decoded.commands.filter((command) =>
        command.cmd === "WriteBuffer" && command.size >= check.minDataBytes).length >= check.minDataUpdates,
        `${label}: missing retained payload updates`);
      }
    }
    expectNoDiagnostics(Module, scene, `${label} diagnostics`);
    console.log(`PASS ${label}: packet shape${check.cameraStart !== undefined ? ", camera updates" : ""}${check.frameTime !== undefined ? ", retained data updates" : ""}`);
  } finally {
    Module._dvz_wasm_api_scene_destroy(scene);
  }
  process.exit(0);
}

requireOk(
  await mountOptionalHostFiles(Module, [
    [
      "data/examples/orbital_debris/prepared/orbital_debris.bin",
      "/data/examples/orbital_debris/prepared/orbital_debris.bin",
    ],
    [
      "data/examples/planet_sky/prepared/planet_sky.bin",
      "/data/examples/planet_sky/prepared/planet_sky.bin",
    ],
  ]),
  "textured planet committed data bundle is unavailable",
);

await expectBrowserWrapperPacketRuntime();
expectNoLegacyDirectAbi(Module);

const positionNamePtr = allocCString(Module, "position");
const colorNamePtr = allocCString(Module, "color");
const diameterNamePtr = allocCString(Module, "diameter_px");
const pixelSizeNamePtr = allocCString(Module, "pixel_size_px");
const angleNamePtr = allocCString(Module, "angle");
const symbolNamePtr = allocCString(Module, "symbol");
const positionStartNamePtr = allocCString(Module, "position_start");
const positionEndNamePtr = allocCString(Module, "position_end");
const strokeWidthNamePtr = allocCString(Module, "stroke_width_px");
const normalNamePtr = allocCString(Module, "normal");
const radiusNamePtr = allocCString(Module, "radius");
const texcoordsNamePtr = allocCString(Module, "texcoords");
const boundsNamePtr = allocCString(Module, "bounds");
const textNamePtr = allocCString(Module, "text");
const anchorNamePtr = allocCString(Module, "anchor");
const sizeNamePtr = allocCString(Module, "size");
const extentNamePtr = allocCString(Module, "extent");
const xAxisLabelPtr = allocCString(Module, "x");
const yAxisLabelPtr = allocCString(Module, "y");

try {
  const diagnosticScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(diagnosticScene !== 0, "diagnostic scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(diagnosticScene, 9999),
      -1,
      "unsupported canvas format",
    );
    expectDiagnostics(Module, diagnosticScene, "unsupported WASM canvas format", "unsupported format");
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(diagnosticScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "reset canvas format",
    );
    expectNoDiagnostics(Module, diagnosticScene, "successful format reset");
    expectStatus(
      Module._dvz_wasm_api_set_capabilities(diagnosticScene, 0, 4, 8, 1024, 256, 1, 1, 8, 1),
      -1,
      "invalid capabilities",
    );
    expectDiagnostics(
      Module, diagnosticScene, "invalid WASM capability snapshot", "invalid capabilities");
    expectStatus(
      Module._dvz_wasm_api_set_capabilities(diagnosticScene, 4096, 4, 8, 1024, 256, 1, 1, 0, 1),
      -1,
      "invalid color attachment limit",
    );
    expectDiagnostics(Module, diagnosticScene, "invalid WASM capability snapshot", "invalid attachment limit");
    setCapabilities(Module, diagnosticScene, 4096, 4, 8, 1024 * 1024, 256, 1, "reset capabilities");
    expectNoDiagnostics(Module, diagnosticScene, "successful capability reset");

    expectStatus(Module._dvz_wasm_api_emit(diagnosticScene, 0), -1, "invalid emit");
    expectDiagnostics(Module, diagnosticScene, "invalid WASM emit request", "invalid emit");

    expectStatus(Module._dvz_wasm_api_emit_packets(diagnosticScene, 0), -1, "invalid packet emit");
    expectStatus(Module._dvz_wasm_api_packet_status(diagnosticScene), -1, "invalid packet status");
    expectDiagnostics(
      Module, diagnosticScene, "invalid WASM packet emit request", "invalid packet emit");

    const badVisual = Module._dvz_wasm_api_visual(diagnosticScene, 9999, 0);
    requireOk(badVisual === 0, "unsupported visual type unexpectedly succeeded");
    expectDiagnostics(Module, diagnosticScene, "unsupported WASM visual type", "unsupported visual");
    const badBuffer = Module._dvz_wasm_api_buffer(diagnosticScene, 0, 12, 12);
    requireOk(badBuffer === 0, "invalid scene buffer descriptor unexpectedly succeeded");
    expectDiagnostics(
      Module, diagnosticScene, "invalid WASM scene buffer descriptor", "invalid scene buffer");

    const pointForDiagnostics = Module._dvz_wasm_api_visual(diagnosticScene, DVZ_WASM_VISUAL_POINT, 0);
    requireOk(pointForDiagnostics !== 0, "diagnostic point creation failed");
    expectNoDiagnostics(Module, diagnosticScene, "successful visual creation clears diagnostics");
    expectStatus(
      Module._dvz_wasm_api_visual_set_material(
        pointForDiagnostics,
        DVZ_MATERIAL_MODEL_STANDARD,
        1.0,
        1.0, 1.0, 1.0, 1.0,
        0.24, 0.82, 0.24, 26.0,
        0.62, 0.34, 0.0,
        0.0, 0.0, 0.0, 0.1,
      ),
      -1,
      "unsupported material visual",
    );
    expectDiagnostics(Module, diagnosticScene, "WASM visual material update failed", "point material rejection");
    expectStatus(
      Module._dvz_wasm_api_visual_set_segment_caps(
        pointForDiagnostics, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_SQUARE),
      -1,
      "unsupported segment cap visual",
    );
    expectDiagnostics(Module, diagnosticScene, "WASM segment cap update failed", "point segment cap rejection");
    expectStatus(
      Module._dvz_wasm_api_visual_set_path_join(pointForDiagnostics, DVZ_PATH_JOIN_BEVEL, 4.0),
      -1,
      "unsupported path join visual",
    );
    expectDiagnostics(Module, diagnosticScene, "WASM path join update failed", "point path join rejection");

    const badAttrNamePtr = allocCString(Module, "not_an_attr");
    const onePositionPtr = allocArray(Module, new Float32Array([0, 0, 0]));
    try {
      const diagnosticBuffer =
        createBuffer(Module, diagnosticScene, DVZ_SCENE_BUFFER_USAGE_VERTEX, 12, 12, "diagnostic position buffer");
      setBufferData(Module, diagnosticBuffer, onePositionPtr, 12, "diagnostic position buffer upload");
      expectStatus(
        Module._dvz_wasm_api_visual_set_attr_buffer(
          pointForDiagnostics, badAttrNamePtr, diagnosticBuffer, 0, 1),
        -1,
        "invalid visual attribute buffer",
      );
      expectDiagnostics(
        Module, diagnosticScene, "WASM visual attribute buffer bind failed",
        "invalid attr buffer");
      expectStatus(
        Module._dvz_wasm_api_visual_set_f32(
          pointForDiagnostics, badAttrNamePtr, onePositionPtr, 1),
        -1,
        "invalid visual attribute",
      );
      expectDiagnostics(Module, diagnosticScene, "WASM f32 visual upload failed", "invalid attr");
    } finally {
      Module._free(badAttrNamePtr);
      Module._free(onePositionPtr);
    }

    expectStatus(
      Module._dvz_wasm_api_resize(
        diagnosticScene,
        0,
        smokeSize,
        smokeSize,
        smokeSize,
        smokeSize,
        1,
        1,
      ),
      -1,
      "invalid resize",
    );
    expectDiagnostics(Module, diagnosticScene, "invalid WASM resize request", "invalid resize");

    const badController = Module._dvz_wasm_api_controller(diagnosticScene, 9999);
    requireOk(badController === 0, "unsupported controller type unexpectedly succeeded");
    expectDiagnostics(
      Module, diagnosticScene, "unsupported WASM controller type", "unsupported controller");

    const panzoomForDiagnostics =
      Module._dvz_wasm_api_controller(diagnosticScene, DVZ_CONTROLLER_TYPE_PANZOOM);
    requireOk(panzoomForDiagnostics !== 0, "diagnostic panzoom creation failed");
    expectNoDiagnostics(Module, diagnosticScene, "successful controller creation clears diagnostics");
    expectStatus(
      Module._dvz_wasm_api_arcball_initial(panzoomForDiagnostics, 0, 0, 0),
      -1,
      "arcball initial on panzoom",
    );
    expectDiagnostics(
      Module, diagnosticScene, "WASM controller is not an arcball", "arcball on panzoom");

    const diagnosticFigure = Module._dvz_wasm_api_figure(diagnosticScene, smokeSize, smokeSize);
    const diagnosticPanel = Module._dvz_wasm_api_panel_full(diagnosticFigure);
    requireOk(diagnosticFigure !== 0 && diagnosticPanel !== 0, "diagnostic figure/panel failed");
    expectStatus(
      Module._dvz_wasm_api_panel_add_visual(diagnosticPanel, 0),
      -1,
      "null visual handle",
    );
    expectDiagnostics(Module, diagnosticScene, "invalid WASM panel/visual handle", "null visual");

    const otherScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
    requireOk(otherScene !== 0, "cross-scene diagnostic scene creation failed");
    try {
      const otherPoint = Module._dvz_wasm_api_visual(otherScene, DVZ_WASM_VISUAL_POINT, 0);
      requireOk(otherPoint !== 0, "cross-scene diagnostic point creation failed");
      expectStatus(
        Module._dvz_wasm_api_panel_add_visual(diagnosticPanel, otherPoint),
        -1,
        "cross-scene visual handle",
      );
      expectDiagnostics(
        Module, diagnosticScene, "invalid WASM panel/visual handle", "cross-scene visual");
    } finally {
      Module._dvz_wasm_api_scene_destroy(otherScene);
    }
  } finally {
    Module._dvz_wasm_api_scene_destroy(diagnosticScene);
  }

  requireOk(Module._dvz_wasm_api_scenario_count() >= 3, "expected gallery-live WASM scenarios");
  const expectedScenarioIds = [
    "features_basic_scene",
    "features_timer_animation",
    "features_builtin_shapes_2d",
    "features_builtin_shapes_3d",
    "features_isolines",
    "features_animation_tracks",
    "features_obj_loading",
    "features_picking",
    "features_selection_pixel",
    "features_selection_sphere",
    "features_selection_mesh_instances",
    "features_compute_buffer_animation",
    "features_image_probe",
    "features_colorbar",
    "features_scalebar",
    "features_scalebar_units",
    "features_legend_categorical",
    "features_annotation_readout",
    "showcases_linked_probe_colorbar",
    "showcases_scientific_plotting",
    "visuals_vector",
    "showcases_wind_field",
    "showcases_gpu_particle_smoke",
    "features_panel_single",
    "features_panel_grid",
    "features_panzoom",
    "features_axes_2d",
    "features_axis_labels",
    "visuals_point",
    "visuals_pixel",
    "visuals_marker",
    "visuals_primitive",
    "visuals_segment",
    "visuals_path",
    "visuals_image",
    "visuals_image_rgba",
    "visuals_mesh",
    "visuals_sphere",
    "visuals_text",
    "visuals_glyph",
    "visuals_labels",
    "features_panel_multi",
    "features_panel_linked",
    "features_text_block",
    "features_overlay_card",
    "features_guide_lines",
    "features_guide_spans",
    "features_bars_bands",
    "features_controller_fly",
    "features_controller_turntable",
    "features_sampled_field_update",
    "features_colormap_scale",
    "features_panel_background",
    "composites_polygon",
    "showcases_panel_linked_axes",
    "showcases_scalebar_measurement",
    "showcases_surface_grid",
    "showcases_choropleth",
    "features_update_partial",
    "features_update_visual_data",
    "features_visibility",
    "features_technique_depth_test",
    "features_alpha_blending",
    "features_material_mesh",
    "features_lighting",
    "showcases_textured_planet",
    "showcases_protein",
    "features_bezier_curve_path",
    "features_path_join",
    "features_coordinate_system",
    "features_visual_transform",
    "features_panel_view2d",
    "features_camera_manual",
    "features_controller_arcball",
    "features_mesh_texture",
    "features_reference_grid",
    "features_bounds_overlay",
    "composites_graph",
    "features_orientation_gizmo",
    "features_probe_labels",
    "start_scatter",
    "features_datetime_axis",
    "features_marker_symbols",
    "showcases_spherical_harmonics",
    "showcases_galaxy",
    "showcases_svg_tiger",
    "showcases_terrain_relief",
    "showcases_streaming_daq",
    "showcases_cortical_activity",
    "showcases_point_cloud",
    "features_panel_mixed_2d_3d",
    "features_histogram",
    "features_sampled_planes",
    "features_scientific_wboit",
    "features_indexed_item_state",
    "features_scientific_3d_mix",
    "features_scientific_linked_views",
    "features_path_dash",
  ];
  for (let i = 0; i < expectedScenarioIds.length; i++) {
    const ptr = Module._dvz_wasm_api_scenario_id(i);
    requireOk(ptr !== 0, `WASM scenario ${i} has no id`);
    const id = Module.UTF8ToString(ptr);
    requireOk(id === expectedScenarioIds[i], `unexpected scenario ${i} id ${id}`);
    if (
      id === "features_picking" ||
      id === "features_probe_labels" ||
      id === "features_selection_sphere" ||
      id === "features_selection_mesh_instances" ||
      id === "features_image_probe" ||
      id === "features_scientific_3d_mix" ||
      id === "features_scientific_linked_views" ||
      id === "composites_polygon"
    ) {
      requireOk(
        (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 8)) !== 0,
        `${id} did not declare query readback`,
      );
    }
    if (id === "features_compute_buffer_animation" || id === "showcases_gpu_particle_smoke") {
      requireOk(
        (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 5)) !== 0,
        `${id} did not declare scene buffers`,
      );
      requireOk(
        (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 6)) !== 0,
        `${id} did not declare storage buffers`,
      );
      requireOk(
        (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 7)) !== 0,
        `${id} did not declare scene compute`,
      );
      if (id === "features_compute_buffer_animation") {
        requireOk(
          (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 16)) !== 0,
          `${id} did not declare continuous frames`,
        );
      }
    }
    if (
      id === "showcases_spherical_harmonics" ||
      id === "showcases_streaming_daq" ||
      id === "showcases_cortical_activity" ||
      id === "showcases_galaxy" ||
      id === "features_scientific_wboit"
    ) {
      requireOk(
        (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 9)) !== 0,
        `${id} did not declare frame callbacks`,
      );
      requireOk(
        (Module._dvz_wasm_api_scenario_requirements(i) & (1 << 16)) !== 0,
        `${id} did not declare continuous frames`,
      );
    }
  }
  const timerScenarioIndex = scenarioIndex(Module, "features_timer_animation");
  const scenarioIdPtr = Module._dvz_wasm_api_scenario_id(timerScenarioIndex);
  requireOk(scenarioIdPtr !== 0, "WASM scenario 0 has no id");
  const scenarioId = Module.UTF8ToString(scenarioIdPtr);
  requireOk(scenarioId === "features_timer_animation", `unexpected scenario id ${scenarioId}`);
  const scenarioTitlePtr = Module._dvz_wasm_api_scenario_title(timerScenarioIndex);
  requireOk(scenarioTitlePtr !== 0, "WASM scenario 0 has no title");
  requireOk(
    Module.UTF8ToString(scenarioTitlePtr) === "Timer Animation",
    "unexpected scenario title",
  );
  requireOk(Module._dvz_wasm_api_scenario_width(timerScenarioIndex) === 1280, "unexpected scenario width");
  requireOk(Module._dvz_wasm_api_scenario_height(timerScenarioIndex) === 720, "unexpected scenario height");
  requireOk(Module._dvz_wasm_api_scenario_fps(timerScenarioIndex) === 60, "unexpected scenario fps");
  requireOk(
    (Module._dvz_wasm_api_scenario_requirements(timerScenarioIndex) & (1 << 9)) !== 0,
    "timer scenario did not declare frame callbacks",
  );

  const scenarioScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(scenarioScene !== 0, "scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(scenarioScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(scenarioScene, timerScenarioIndex),
      0,
      "timer scenario create",
    );
    expectNoDiagnostics(Module, scenarioScene, "timer scenario create diagnostics");
    const scenarioFigure = Module._dvz_wasm_api_scenario_figure(scenarioScene);
    requireOk(scenarioFigure !== 0, "timer scenario has no figure");
    const initialScenario = emitStream(Module, scenarioScene, scenarioFigure, "timer scenario initial");
    expectTimerScenarioStreamShape(initialScenario.stream, "timer scenario initial");

    expectStatus(
      Module._dvz_wasm_api_scenario_pointer(
        scenarioScene, DVZ_POINTER_EVENT_MOVE, 128, 96, DVZ_POINTER_BUTTON_LEFT, 0, 1, 25),
      0,
      "timer scenario pointer event",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_wheel(scenarioScene, 128, 96, 0, -1, 0, 1, 26),
      0,
      "timer scenario wheel event",
    );
    expectNoDiagnostics(Module, scenarioScene, "timer scenario event diagnostics");

    expectStatus(
      Module._dvz_wasm_api_scenario_frame(scenarioScene, 0.25, 1 / 60),
      0,
      "timer scenario first frame",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_post_frame(scenarioScene),
      0,
      "timer scenario post-frame",
    );
    requireOk(
      typeof Module._dvz_wasm_api_query_pending_count === "function",
      "missing WASM scenario query pending ABI",
    );
    requireOk(
      typeof Module._dvz_wasm_api_emit_query_packets === "function",
      "missing WASM scenario query packet ABI",
    );
    requireOk(
      typeof Module._dvz_wasm_api_query_active === "function",
      "missing WASM scenario query active ABI",
    );
    requireOk(
      typeof Module._dvz_wasm_api_query_readback_size === "function",
      "missing WASM scenario query readback size ABI",
    );
    requireOk(
      typeof Module._dvz_wasm_api_query_resolve === "function",
      "missing WASM scenario query resolve ABI",
    );
    requireOk(
      Module._dvz_wasm_api_query_pending_count(scenarioScene) === 0,
      "timer scenario should not queue query requests",
    );
    expectNoPayload(Module, scenarioScene, "scenario frame invalidates payload");
    const frameScenario = emitStream(Module, scenarioScene, scenarioFigure, "timer scenario frame");
    expectTimerScenarioStreamShape(frameScenario.stream, "timer scenario frame", {
      allowSetupCommands: false,
    });
    expectWriteCommands(frameScenario.stream, "timer scenario frame");
    requireOk(
      frameScenario.payload !== initialScenario.payload,
      "timer scenario frame payload did not replace initial payload",
    );

    expectStatus(
      Module._dvz_wasm_api_scenario_frame(scenarioScene, 0.5, 1 / 60),
      0,
      "timer scenario second frame",
    );
    const splitScenario = emitIncrementalPacketStream(
      Module, scenarioScene, scenarioFigure, "timer scenario split packet frame");
    requireOk(
      splitScenario.update.commandCount > 0 && splitScenario.frame.commandCount > 0,
      "timer scenario split packet frame missing update/frame commands",
    );
    await writeFile(outputScenarioPath, `${JSON.stringify(initialScenario.stream, null, 2)}\n`, "utf8");
    console.log(`Wrote ${outputScenarioPath}`);
    console.log(`commands_scenario_timer=initial:${initialScenario.stream.commands.length} frame:${frameScenario.stream.commands.length}`);
  } finally {
    Module._dvz_wasm_api_scene_destroy(scenarioScene);
  }

  const animationScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(animationScene !== 0, "animation scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(animationScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "animation scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(animationScene, 6),
      0,
      "animation scenario create",
    );
    expectNoDiagnostics(Module, animationScene, "animation scenario create diagnostics");
    const animationFigure = Module._dvz_wasm_api_scenario_figure(animationScene);
    requireOk(animationFigure !== 0, "animation scenario has no figure");
    const initialAnimation =
      emitStream(Module, animationScene, animationFigure, "animation scenario initial");
    expectWriteCommands(initialAnimation.stream, "animation scenario initial");
    expectStatus(
      Module._dvz_wasm_api_scenario_frame(animationScene, 0.25, 1 / 60),
      0,
      "animation scenario frame",
    );
    const frameAnimation =
      emitStream(Module, animationScene, animationFigure, "animation scenario frame");
    expectWriteCommands(frameAnimation.stream, "animation scenario frame");
  } finally {
    Module._dvz_wasm_api_scene_destroy(animationScene);
  }

  const colorbarIndex = scenarioIndex(Module, "features_colorbar");
  const colorbarWidth = Module._dvz_wasm_api_scenario_width(colorbarIndex);
  const colorbarHeight = Module._dvz_wasm_api_scenario_height(colorbarIndex);
  const colorbarScene = Module._dvz_wasm_api_scene(colorbarWidth, colorbarHeight);
  requireOk(colorbarScene !== 0, "colorbar scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(colorbarScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "colorbar scenario canvas format",
    );
    setCapabilities(
      Module, colorbarScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4, "colorbar scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(colorbarScene, colorbarIndex),
      0,
      "colorbar scenario create",
    );
    expectNoDiagnostics(Module, colorbarScene, "colorbar scenario create diagnostics");
    const colorbarFigure = Module._dvz_wasm_api_scenario_figure(colorbarScene);
    requireOk(colorbarFigure !== 0, "colorbar scenario has no figure");
    const initialColorbar = emitStream(Module, colorbarScene, colorbarFigure, "colorbar scenario initial");
    expectColorbarScenarioStreamShape(initialColorbar.stream, "colorbar scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(colorbarScene);
  }

  const scalebarIndex = scenarioIndex(Module, "features_scalebar");
  const scalebarWidth = Module._dvz_wasm_api_scenario_width(scalebarIndex);
  const scalebarHeight = Module._dvz_wasm_api_scenario_height(scalebarIndex);
  const scalebarScene = Module._dvz_wasm_api_scene(scalebarWidth, scalebarHeight);
  requireOk(scalebarScene !== 0, "scale-bar scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(scalebarScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "scale-bar scenario canvas format",
    );
    setCapabilities(
      Module, scalebarScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4, "scale-bar scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(scalebarScene, scalebarIndex),
      0,
      "scale-bar scenario create",
    );
    expectNoDiagnostics(Module, scalebarScene, "scale-bar scenario create diagnostics");
    const scalebarFigure = Module._dvz_wasm_api_scenario_figure(scalebarScene);
    requireOk(scalebarFigure !== 0, "scale-bar scenario has no figure");
    const initialScalebar = emitStream(Module, scalebarScene, scalebarFigure, "scale-bar scenario initial");
    expectScaleBarScenarioStreamShape(initialScalebar.stream, "scale-bar scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(scalebarScene);
  }

  const scalebarUnitsIndex = scenarioIndex(Module, "features_scalebar_units");
  const scalebarUnitsWidth = Module._dvz_wasm_api_scenario_width(scalebarUnitsIndex);
  const scalebarUnitsHeight = Module._dvz_wasm_api_scenario_height(scalebarUnitsIndex);
  const scalebarUnitsScene = Module._dvz_wasm_api_scene(scalebarUnitsWidth, scalebarUnitsHeight);
  requireOk(scalebarUnitsScene !== 0, "scale-bar units scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(scalebarUnitsScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "scale-bar units scenario canvas format",
    );
    setCapabilities(
      Module, scalebarUnitsScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "scale-bar units scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(scalebarUnitsScene, scalebarUnitsIndex),
      0,
      "scale-bar units scenario create",
    );
    expectNoDiagnostics(Module, scalebarUnitsScene, "scale-bar units scenario create diagnostics");
    const scalebarUnitsFigure = Module._dvz_wasm_api_scenario_figure(scalebarUnitsScene);
    requireOk(scalebarUnitsFigure !== 0, "scale-bar units scenario has no figure");
    const initialScalebarUnits =
      emitStream(Module, scalebarUnitsScene, scalebarUnitsFigure, "scale-bar units scenario initial");
    expectScaleBarScenarioStreamShape(
      initialScalebarUnits.stream, "scale-bar units scenario initial", { reference: "path" });
  } finally {
    Module._dvz_wasm_api_scene_destroy(scalebarUnitsScene);
  }

  const legendIndex = scenarioIndex(Module, "features_legend_categorical");
  const legendWidth = Module._dvz_wasm_api_scenario_width(legendIndex);
  const legendHeight = Module._dvz_wasm_api_scenario_height(legendIndex);
  const legendScene = Module._dvz_wasm_api_scene(legendWidth, legendHeight);
  requireOk(legendScene !== 0, "legend scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(legendScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "legend scenario canvas format",
    );
    setCapabilities(
      Module, legendScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4, "legend scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(legendScene, legendIndex),
      0,
      "legend scenario create",
    );
    expectNoDiagnostics(Module, legendScene, "legend scenario create diagnostics");
    const legendFigure = Module._dvz_wasm_api_scenario_figure(legendScene);
    requireOk(legendFigure !== 0, "legend scenario has no figure");
    const initialLegend = emitStream(Module, legendScene, legendFigure, "legend scenario initial");
    expectLegendScenarioStreamShape(initialLegend.stream, "legend scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(legendScene);
  }

  const readoutIndex = scenarioIndex(Module, "features_annotation_readout");
  const readoutWidth = Module._dvz_wasm_api_scenario_width(readoutIndex);
  const readoutHeight = Module._dvz_wasm_api_scenario_height(readoutIndex);
  const readoutScene = Module._dvz_wasm_api_scene(readoutWidth, readoutHeight);
  requireOk(readoutScene !== 0, "annotation readout scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(readoutScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "annotation readout scenario canvas format",
    );
    setCapabilities(
      Module, readoutScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "annotation readout scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(readoutScene, readoutIndex),
      0,
      "annotation readout scenario create",
    );
    expectNoDiagnostics(Module, readoutScene, "annotation readout scenario create diagnostics");
    const readoutFigure = Module._dvz_wasm_api_scenario_figure(readoutScene);
    requireOk(readoutFigure !== 0, "annotation readout scenario has no figure");
    const initialReadout =
      emitStream(Module, readoutScene, readoutFigure, "annotation readout scenario initial");
    expectAnnotationReadoutScenarioStreamShape(
      initialReadout.stream, "annotation readout scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(readoutScene);
  }

  const linkedProbeIndex = scenarioIndex(Module, "showcases_linked_probe_colorbar");
  const linkedProbeWidth = Module._dvz_wasm_api_scenario_width(linkedProbeIndex);
  const linkedProbeHeight = Module._dvz_wasm_api_scenario_height(linkedProbeIndex);
  const linkedProbeScene = Module._dvz_wasm_api_scene(linkedProbeWidth, linkedProbeHeight);
  requireOk(linkedProbeScene !== 0, "linked probe scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(linkedProbeScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "linked probe scenario canvas format",
    );
    setCapabilities(
      Module, linkedProbeScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "linked probe scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(linkedProbeScene, linkedProbeIndex),
      0,
      "linked probe scenario create",
    );
    expectNoDiagnostics(Module, linkedProbeScene, "linked probe scenario create diagnostics");
    const linkedProbeFigure = Module._dvz_wasm_api_scenario_figure(linkedProbeScene);
    requireOk(linkedProbeFigure !== 0, "linked probe scenario has no figure");
    const initialLinkedProbe =
      emitStream(Module, linkedProbeScene, linkedProbeFigure, "linked probe scenario initial");
    expectLinkedProbeColorbarScenarioStreamShape(
      initialLinkedProbe.stream, "linked probe scenario initial");
    expectStatus(
      Module._dvz_wasm_api_scenario_post_frame(linkedProbeScene),
      0,
      "linked probe scenario post-frame",
    );
    requireOk(
      Module._dvz_wasm_api_query_pending_count(linkedProbeScene) > 0,
      "linked probe scenario did not queue a query",
    );
    expectStatus(
      Module._dvz_wasm_api_emit_query_packets(linkedProbeScene, linkedProbeFigure),
      0,
      "linked probe query packet emit",
    );
    expectNoDiagnostics(Module, linkedProbeScene, "linked probe query packet diagnostics");
    requireOk(
      Module._dvz_wasm_api_query_active(linkedProbeScene) === 1,
      "linked probe query did not become active",
    );
    requireOk(
      Module._dvz_wasm_api_query_readback_size(linkedProbeScene) > 0,
      "linked probe query has no readback size",
    );
    expectPacket(Module, linkedProbeScene, DVZ_DRP2_PACKET_SETUP, "linked probe query setup");
    expectPacket(
      Module, linkedProbeScene, DVZ_DRP2_PACKET_UPDATE, "linked probe query update", {
        expectArena: true,
      });
    expectPacket(Module, linkedProbeScene, DVZ_DRP2_PACKET_FRAME, "linked probe query frame");
  } finally {
    Module._dvz_wasm_api_scene_destroy(linkedProbeScene);
  }

  const scientificIndex = scenarioIndex(Module, "showcases_scientific_plotting");
  const scientificWidth = Module._dvz_wasm_api_scenario_width(scientificIndex);
  const scientificHeight = Module._dvz_wasm_api_scenario_height(scientificIndex);
  const scientificScene = Module._dvz_wasm_api_scene(scientificWidth, scientificHeight);
  requireOk(scientificScene !== 0, "scientific plotting scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(scientificScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "scientific plotting scenario canvas format",
    );
    setCapabilities(
      Module, scientificScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "scientific plotting scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(scientificScene, scientificIndex),
      0,
      "scientific plotting scenario create",
    );
    expectNoDiagnostics(Module, scientificScene, "scientific plotting scenario create diagnostics");
    const scientificFigure = Module._dvz_wasm_api_scenario_figure(scientificScene);
    requireOk(scientificFigure !== 0, "scientific plotting scenario has no figure");
    const initialScientific =
      emitStream(Module, scientificScene, scientificFigure, "scientific plotting scenario initial");
    expectScientificPlottingScenarioStreamShape(
      initialScientific.stream, "scientific plotting scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(scientificScene);
  }

  const vectorIndex = scenarioIndex(Module, "visuals_vector");
  const vectorWidth = Module._dvz_wasm_api_scenario_width(vectorIndex);
  const vectorHeight = Module._dvz_wasm_api_scenario_height(vectorIndex);
  const vectorScene = Module._dvz_wasm_api_scene(vectorWidth, vectorHeight);
  requireOk(vectorScene !== 0, "vector scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(vectorScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "vector scenario canvas format",
    );
    setCapabilities(
      Module, vectorScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "vector scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(vectorScene, vectorIndex),
      0,
      "vector scenario create",
    );
    expectNoDiagnostics(Module, vectorScene, "vector scenario create diagnostics");
    const vectorFigure = Module._dvz_wasm_api_scenario_figure(vectorScene);
    requireOk(vectorFigure !== 0, "vector scenario has no figure");
    const initialVector = emitStream(Module, vectorScene, vectorFigure, "vector scenario initial");
    expectVectorScenarioStreamShape(initialVector.stream, "vector scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(vectorScene);
  }

  const windFieldIndex = scenarioIndex(Module, "showcases_wind_field");
  const windFieldWidth = Module._dvz_wasm_api_scenario_width(windFieldIndex);
  const windFieldHeight = Module._dvz_wasm_api_scenario_height(windFieldIndex);
  const windFieldScene = Module._dvz_wasm_api_scene(windFieldWidth, windFieldHeight);
  requireOk(windFieldScene !== 0, "wind-field scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(windFieldScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "wind-field scenario canvas format",
    );
    setCapabilities(
      Module, windFieldScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "wind-field scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(windFieldScene, windFieldIndex),
      0,
      "wind-field scenario create",
    );
    expectNoDiagnostics(Module, windFieldScene, "wind-field scenario create diagnostics");
    const windFieldFigure = Module._dvz_wasm_api_scenario_figure(windFieldScene);
    requireOk(windFieldFigure !== 0, "wind-field scenario has no figure");
    const initialWindField =
      emitStream(Module, windFieldScene, windFieldFigure, "wind-field scenario initial");
    expectWindFieldScenarioStreamShape(initialWindField.stream, "wind-field scenario initial");
    expectStatus(
      Module._dvz_wasm_api_scenario_frame(windFieldScene, 1 / 60, 1 / 60),
      0,
      "wind-field scenario first frame",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_frame(windFieldScene, 2 / 60, 1 / 60),
      0,
      "wind-field scenario update frame",
    );
    const splitWindField = emitIncrementalPacketStream(
      Module, windFieldScene, windFieldFigure, "wind-field scenario split packet frame");
    requireOk(
      splitWindField.update.commandCount > 0 && splitWindField.frame.commandCount > 0,
      "wind-field scenario animation missing update/frame commands",
    );
  } finally {
    Module._dvz_wasm_api_scene_destroy(windFieldScene);
  }

  const isolinesIndex = scenarioIndex(Module, "features_isolines");
  const isolinesWidth = Module._dvz_wasm_api_scenario_width(isolinesIndex);
  const isolinesHeight = Module._dvz_wasm_api_scenario_height(isolinesIndex);
  const isolinesScene = Module._dvz_wasm_api_scene(isolinesWidth, isolinesHeight);
  requireOk(isolinesScene !== 0, "isolines scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(isolinesScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "isolines scenario canvas format",
    );
    setCapabilities(
      Module, isolinesScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 4,
      "isolines scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(isolinesScene, isolinesIndex),
      0,
      "isolines scenario create",
    );
    expectNoDiagnostics(Module, isolinesScene, "isolines scenario create diagnostics");
    const isolinesFigure = Module._dvz_wasm_api_scenario_figure(isolinesScene);
    requireOk(isolinesFigure !== 0, "isolines scenario has no figure");
    const initialIsolines =
      emitStream(Module, isolinesScene, isolinesFigure, "isolines scenario initial");
    expectIsolinesScenarioStreamShape(initialIsolines.stream, "isolines scenario initial");
  } finally {
    Module._dvz_wasm_api_scene_destroy(isolinesScene);
  }

  const pickingIndex = scenarioIndex(Module, "features_picking");
  const pickingScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(pickingScene !== 0, "marker picking scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(pickingScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "marker picking scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(pickingScene, pickingIndex),
      0,
      "marker picking scenario create",
    );
    expectNoDiagnostics(Module, pickingScene, "marker picking scenario create diagnostics");
    const pickingFigure = Module._dvz_wasm_api_scenario_figure(pickingScene);
    requireOk(pickingFigure !== 0, "marker picking scenario has no figure");
    const initialPicking =
      emitStream(Module, pickingScene, pickingFigure, "marker picking initial");
    expectWriteCommands(initialPicking.stream, "marker picking initial");
    requireOk(
      initialPicking.stream.commands.some((command) => command.cmd === "CreateRenderPipeline"),
      "marker picking initial did not create a render pipeline",
    );
    requireOk(
      initialPicking.stream.commands.some((command) => command.cmd === "Draw"),
      "marker picking initial did not draw",
    );
  } finally {
    Module._dvz_wasm_api_scene_destroy(pickingScene);
  }

  const pixelSelectionScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(pixelSelectionScene !== 0, "pixel selection scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(pixelSelectionScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "pixel selection scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(pixelSelectionScene, 9),
      0,
      "pixel selection scenario create",
    );
    expectNoDiagnostics(Module, pixelSelectionScene, "pixel selection scenario create diagnostics");
    const pixelSelectionFigure = Module._dvz_wasm_api_scenario_figure(pixelSelectionScene);
    requireOk(pixelSelectionFigure !== 0, "pixel selection scenario has no figure");
    const initialPixelSelection =
      emitStream(Module, pixelSelectionScene, pixelSelectionFigure, "pixel selection initial");
    expectWriteCommands(initialPixelSelection.stream, "pixel selection initial");
    expectStatus(
      Module._dvz_wasm_api_scenario_pointer(
        pixelSelectionScene, DVZ_POINTER_EVENT_MOVE, smokeSize / 2, smokeSize / 2, 0, 0, 1, 40),
      0,
      "pixel selection pointer move",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_post_frame(pixelSelectionScene),
      0,
      "pixel selection post-frame",
    );
    requireOk(
      Module._dvz_wasm_api_query_pending_count(pixelSelectionScene) > 0,
      "pixel selection scenario did not queue a query",
    );
    expectStatus(
      Module._dvz_wasm_api_emit_query_packets(pixelSelectionScene, pixelSelectionFigure),
      0,
      "pixel selection query packet emit",
    );
    expectNoDiagnostics(Module, pixelSelectionScene, "pixel selection query packet diagnostics");
    requireOk(
      Module._dvz_wasm_api_query_active(pixelSelectionScene) === 1,
      "pixel selection query did not become active",
    );
    requireOk(
      Module._dvz_wasm_api_query_readback_size(pixelSelectionScene) > 0,
      "pixel selection query has no readback size",
    );
    expectPacket(
      Module, pixelSelectionScene, DVZ_DRP2_PACKET_SETUP, "pixel selection query setup");
    expectPacket(
      Module, pixelSelectionScene, DVZ_DRP2_PACKET_UPDATE, "pixel selection query update", {
        expectArena: true,
      });
    expectPacket(Module, pixelSelectionScene, DVZ_DRP2_PACKET_FRAME, "pixel selection query frame");
  } finally {
    Module._dvz_wasm_api_scene_destroy(pixelSelectionScene);
  }

  const sphereSelectionIndex = scenarioIndex(Module, "features_selection_sphere");
  const sphereSelectionScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(sphereSelectionScene !== 0, "sphere selection scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(sphereSelectionScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "sphere selection scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(sphereSelectionScene, sphereSelectionIndex),
      0,
      "sphere selection scenario create",
    );
    expectNoDiagnostics(Module, sphereSelectionScene, "sphere selection scenario create diagnostics");
    const sphereSelectionFigure = Module._dvz_wasm_api_scenario_figure(sphereSelectionScene);
    requireOk(sphereSelectionFigure !== 0, "sphere selection scenario has no figure");
    const initialSphereSelection =
      emitStream(Module, sphereSelectionScene, sphereSelectionFigure, "sphere selection initial");
    expectWriteCommands(initialSphereSelection.stream, "sphere selection initial");
    expectStatus(
      Module._dvz_wasm_api_scenario_pointer(
        sphereSelectionScene, DVZ_POINTER_EVENT_MOVE, smokeSize / 2, smokeSize / 2, 0, 0, 1, 41),
      0,
      "sphere selection pointer move",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_post_frame(sphereSelectionScene),
      0,
      "sphere selection post-frame",
    );
    requireOk(
      Module._dvz_wasm_api_query_pending_count(sphereSelectionScene) > 0,
      "sphere selection scenario did not queue a query",
    );
    expectStatus(
      Module._dvz_wasm_api_emit_query_packets(sphereSelectionScene, sphereSelectionFigure),
      0,
      "sphere selection query packet emit",
    );
    expectNoDiagnostics(Module, sphereSelectionScene, "sphere selection query packet diagnostics");
    requireOk(
      Module._dvz_wasm_api_query_active(sphereSelectionScene) === 1,
      "sphere selection query did not become active",
    );
    requireOk(
      Module._dvz_wasm_api_query_readback_size(sphereSelectionScene) === 4,
      "sphere selection query readback size was not 4 bytes",
    );
    const sphereQuerySetup = expectPacket(
      Module, sphereSelectionScene, DVZ_DRP2_PACKET_SETUP, "sphere selection query setup");
    requireOk(
      sphereQuerySetup.decoded.commands.some(
        (command) => command.cmd === "CreateTexture" && command.format === "r32uint",
      ),
      "sphere selection query setup did not create an r32uint target",
    );
    expectPacket(
      Module, sphereSelectionScene, DVZ_DRP2_PACKET_UPDATE, "sphere selection query update", {
        expectArena: true,
      });
    expectPacket(Module, sphereSelectionScene, DVZ_DRP2_PACKET_FRAME, "sphere selection query frame");
  } finally {
    Module._dvz_wasm_api_scene_destroy(sphereSelectionScene);
  }

  const meshSelectionIndex = scenarioIndex(Module, "features_selection_mesh_instances");
  const meshSelectionScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(meshSelectionScene !== 0, "mesh selection scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(meshSelectionScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "mesh selection scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(meshSelectionScene, meshSelectionIndex),
      0,
      "mesh selection scenario create",
    );
    expectNoDiagnostics(Module, meshSelectionScene, "mesh selection scenario create diagnostics");
    const meshSelectionFigure = Module._dvz_wasm_api_scenario_figure(meshSelectionScene);
    requireOk(meshSelectionFigure !== 0, "mesh selection scenario has no figure");
    const initialMeshSelection =
      emitStream(Module, meshSelectionScene, meshSelectionFigure, "mesh selection initial");
    expectWriteCommands(initialMeshSelection.stream, "mesh selection initial");
    expectStatus(
      Module._dvz_wasm_api_scenario_pointer(
        meshSelectionScene, DVZ_POINTER_EVENT_MOVE, smokeSize / 2, smokeSize / 2, 0, 0, 1, 42),
      0,
      "mesh selection pointer move",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_post_frame(meshSelectionScene),
      0,
      "mesh selection post-frame",
    );
    requireOk(
      Module._dvz_wasm_api_query_pending_count(meshSelectionScene) > 0,
      "mesh selection scenario did not queue a query",
    );
    expectStatus(
      Module._dvz_wasm_api_emit_query_packets(meshSelectionScene, meshSelectionFigure),
      0,
      "mesh selection query packet emit",
    );
    expectNoDiagnostics(Module, meshSelectionScene, "mesh selection query packet diagnostics");
    requireOk(
      Module._dvz_wasm_api_query_active(meshSelectionScene) === 1,
      "mesh selection query did not become active",
    );
    requireOk(
      Module._dvz_wasm_api_query_readback_size(meshSelectionScene) === 4,
      "mesh selection query readback size was not 4 bytes",
    );
    const meshQuerySetup = expectPacket(
      Module, meshSelectionScene, DVZ_DRP2_PACKET_SETUP, "mesh selection query setup");
    requireOk(
      meshQuerySetup.decoded.commands.some(
        (command) => command.cmd === "CreateTexture" && command.format === "r32uint",
      ),
      "mesh selection query setup did not create an r32uint target",
    );
    expectPacket(
      Module, meshSelectionScene, DVZ_DRP2_PACKET_UPDATE, "mesh selection query update", {
        expectArena: true,
      });
    expectPacket(Module, meshSelectionScene, DVZ_DRP2_PACKET_FRAME, "mesh selection query frame");
  } finally {
    Module._dvz_wasm_api_scene_destroy(meshSelectionScene);
  }

  const computeAnimationIndex = scenarioIndex(Module, "features_compute_buffer_animation");
  const computeAnimationScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(computeAnimationScene !== 0, "compute animation scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(computeAnimationScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "compute animation scenario canvas format",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_create(computeAnimationScene, computeAnimationIndex),
      0,
      "compute animation scenario create",
    );
    expectNoDiagnostics(Module, computeAnimationScene, "compute animation scenario create diagnostics");
    const computeAnimationFigure = Module._dvz_wasm_api_scenario_figure(computeAnimationScene);
    requireOk(computeAnimationFigure !== 0, "compute animation scenario has no figure");
    const initialComputeAnimation = emitStream(
      Module, computeAnimationScene, computeAnimationFigure, "compute animation initial");
    expectWriteCommands(initialComputeAnimation.stream, "compute animation initial");
    requireOk(
      initialComputeAnimation.stream.commands.some((command) => command.cmd === "CreateComputePipeline"),
      "compute animation initial did not create a compute pipeline",
    );
    requireOk(
      initialComputeAnimation.stream.commands.some((command) => command.cmd === "DispatchWorkgroups"),
      "compute animation initial did not dispatch workgroups",
    );
    requireOk(
      initialComputeAnimation.stream.commands.some(
        (command) =>
          command.cmd === "ResourceBarrier" &&
          command.src_stage === "COMPUTE" &&
          command.dst_stage === "VERTEX_INPUT",
      ),
      "compute animation initial did not barrier compute output for vertex input",
    );
    const splitComputeAnimation = emitIncrementalPacketStream(
      Module, computeAnimationScene, computeAnimationFigure, "compute animation split packet frame");
    requireOk(
      splitComputeAnimation.frame.decoded.commands.some(
        (command) => command.cmd === "DispatchWorkgroups"),
      "compute animation frame packet did not dispatch workgroups",
    );
    requireOk(
      splitComputeAnimation.frame.decoded.commands.some(
        (command) =>
          command.cmd === "ResourceBarrier" &&
          command.src_stage === "COMPUTE" &&
          command.dst_stage === "VERTEX_INPUT",
      ),
      "compute animation frame packet did not barrier compute output for vertex input",
    );
  } finally {
    Module._dvz_wasm_api_scene_destroy(computeAnimationScene);
  }

  const particleIndex = scenarioIndex(Module, "showcases_gpu_particle_smoke");
  const particleScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(particleScene !== 0, "particle smoke scenario scene creation failed");
  try {
    expectStatus(
      Module._dvz_wasm_api_set_canvas_format(particleScene, DVZ_FORMAT_R8G8B8A8_UNORM),
      0,
      "particle smoke scenario canvas format",
    );
    setCapabilities(
      Module, particleScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 8,
      "particle smoke scenario capabilities");
    expectStatus(
      Module._dvz_wasm_api_scenario_create(particleScene, particleIndex),
      0,
      "particle smoke scenario create",
    );
    expectNoDiagnostics(Module, particleScene, "particle smoke scenario create diagnostics");
    const particleFigure = Module._dvz_wasm_api_scenario_figure(particleScene);
    requireOk(particleFigure !== 0, "particle smoke scenario has no figure");
    const initialParticle = emitStream(
      Module, particleScene, particleFigure, "particle smoke initial");
    expectWriteCommands(initialParticle.stream, "particle smoke initial");
    requireOk(
      initialParticle.stream.commands.some((command) => command.cmd === "CreateComputePipeline"),
      "particle smoke initial did not create a compute pipeline",
    );
    requireOk(
      initialParticle.stream.commands.some((command) => command.cmd === "DispatchWorkgroups"),
      "particle smoke initial did not dispatch workgroups",
    );
    requireOk(
      initialParticle.stream.commands.some(
        (command) =>
          command.cmd === "ResourceBarrier" &&
          command.src_stage === "COMPUTE" &&
          command.dst_stage === "VERTEX_INPUT",
      ),
      "particle smoke initial did not barrier compute output for vertex input",
    );
    expectStatus(
      Module._dvz_wasm_api_scenario_frame(particleScene, 1 / 60, 1 / 60),
      0,
      "particle smoke scenario frame",
    );
    const splitParticle = emitIncrementalPacketStream(
      Module, particleScene, particleFigure, "particle smoke split packet frame");
    requireOk(
      splitParticle.frame.decoded.commands.some((command) => command.cmd === "DispatchWorkgroups"),
      "particle smoke frame packet did not dispatch workgroups",
    );
  } finally {
    Module._dvz_wasm_api_scene_destroy(particleScene);
  }

  const panelAndAxesScenarios = [
    [
      "features_panel_single",
      "single-panel",
      (stream, label) => expectPanelScenarioStreamShape(stream, label),
    ],
    [
      "features_panel_grid",
      "panel-grid",
      (stream, label) => expectPanelScenarioStreamShape(stream, label, {
        minViewports: 4,
        pointInstances: 4,
      }),
    ],
    [
      "features_panzoom",
      "panzoom",
      (stream, label) => expectPanzoomScenarioStreamShape(stream, label),
    ],
    [
      "features_axes_2d",
      "path axes",
      (stream, label) => expectAxes2DScenarioStreamShape(stream, label),
    ],
    [
      "features_axis_labels",
      "axis labels",
      (stream, label) => expectAxisLabelsScenarioStreamShape(stream, label),
    ],
    [
      "features_panel_multi",
      "multi-panel",
      (stream, label) => expectPanelScenarioStreamShape(stream, label, {
        minViewports: 2,
        pointInstances: 48,
      }),
    ],
    [
      "features_panel_linked",
      "linked-panel",
      (stream, label) => expectLinkedPanelScenarioStreamShape(stream, label),
    ],
    [
      "features_panel_mixed_2d_3d",
      "mixed 2D/3D panels",
      (stream, label) => expectMixed2D3DPanelScenarioStreamShape(stream, label),
    ],
    [
      "features_text_block",
      "text block",
      (stream, label) => expectTextBlockScenarioStreamShape(stream, label),
    ],
    [
      "features_overlay_card",
      "overlay card",
      (stream, label) => expectOverlayCardScenarioStreamShape(stream, label),
    ],
    [
      "features_guide_lines",
      "guide lines",
      (stream, label) => expectGuideLineScenarioStreamShape(stream, label),
    ],
    [
      "features_guide_spans",
      "guide spans",
      (stream, label) => expectGuideSpanScenarioStreamShape(stream, label),
    ],
    [
      "features_bars_bands",
      "bars bands",
      (stream, label) => expectBarsBandsScenarioStreamShape(stream, label),
    ],
    [
      "features_histogram",
      "histogram",
      (stream, label) => expectHistogramScenarioStreamShape(stream, label),
    ],
    [
      "features_scientific_wboit",
      "scientific WBOIT",
      (stream, label) => expectScientificWboitScenarioStreamShape(stream, label),
    ],
    [
      "features_controller_fly",
      "fly controller",
      (stream, label) => expectControllerMeshScenarioStreamShape(stream, label),
    ],
    [
      "features_controller_turntable",
      "turntable controller",
      (stream, label) => expectControllerMeshScenarioStreamShape(stream, label),
    ],
    [
      "features_bezier_curve_path",
      "bezier curve path",
      (stream, label) => {
        expectPipeline(stream, `${label} path`, (pipeline) => pipeline.builtin_pipeline === "scene.path");
        expectPipeline(stream, `${label} segment`, (pipeline) => pipeline.builtin_pipeline === "scene.segment");
        expectPipeline(stream, `${label} point`, (pipeline) => pipeline.builtin_pipeline === "scene.point");
        requireOk(
          commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 3,
          `${label}: expected curve, control polygon, and control points`,
        );
      },
    ],
    [
      "features_path_dash",
      "path dash",
      (stream, label) => expectPathDashScenarioStreamShape(stream, label),
    ],
    [
      "features_path_join",
      "path join",
      (stream, label) => {
        expectPipeline(stream, label, (pipeline) => pipeline.builtin_pipeline === "scene.path");
        requireOk(
          commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 3,
          `${label}: expected miter, round, and bevel paths`,
        );
      },
    ],
    [
      "features_coordinate_system",
      "coordinate system",
      (stream, label) => {
        expectPipeline(stream, `${label} grid`, (pipeline) => pipeline.builtin_pipeline === "scene.segment");
        requireOk(
          commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 3,
          `${label}: expected mesh, reference grid, and labels`,
        );
      },
    ],
    [
      "features_visual_transform",
      "visual transform",
      (stream, label) => expectPanelScenarioStreamShape(stream, label, { minViewports: 2, pointInstances: 5 }),
    ],
    [
      "features_panel_view2d",
      "panel view2d",
      (stream, label) => {
        expectAllShadersWgsl(stream, label);
        expectPipelineMetadata(stream, label);
        expectPipeline(stream, `${label} path`, (pipeline) => pipeline.builtin_pipeline === "scene.path");
        requireOk(commandsOf(stream, "SetViewport").length >= 2, `${label}: expected two panel viewports`);
        requireOk(commandsOf(stream, "DrawIndexed").length >= 2, `${label}: expected two circle paths`);
      },
    ],
    [
      "features_camera_manual",
      "manual camera",
      (stream, label) => expectControllerMeshScenarioStreamShape(stream, label),
    ],
    [
      "features_controller_arcball",
      "arcball controller",
      (stream, label) => expectControllerMeshScenarioStreamShape(stream, label),
    ],
    [
      "features_mesh_texture",
      "textured mesh",
      (stream, label) => {
        expectControllerMeshScenarioStreamShape(stream, label);
        requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected texture upload`);
      },
    ],
    [
      "features_sampled_planes",
      "sampled planes",
      (stream, label) => expectSampledPlanesScenarioStreamShape(stream, label),
    ],
    [
      "features_reference_grid",
      "reference grid",
      (stream, label) => {
        expectPipeline(stream, label, (pipeline) => pipeline.builtin_pipeline === "scene.segment");
        requireOk(commandsOf(stream, "DrawIndexed").length >= 1, `${label}: expected grid draw`);
      },
    ],
    [
      "features_bounds_overlay",
      "bounds overlay",
      (stream, label) => {
        expectPipeline(stream, `${label} point`, (pipeline) => pipeline.builtin_pipeline === "scene.point");
        expectPipeline(stream, `${label} sphere`, (pipeline) => pipeline.builtin_pipeline === "scene.sphere");
        requireOk(commandsOf(stream, "SetViewport").length >= 2, `${label}: expected 2D and 3D panels`);
      },
    ],
    [
      "composites_graph",
      "graph composite",
      (stream, label) => {
        expectPipeline(stream, `${label} nodes`, (pipeline) => pipeline.builtin_pipeline === "scene.marker");
        expectPipeline(stream, `${label} edges`, (pipeline) => pipeline.builtin_pipeline === "scene.path");
        requireOk(
          commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 2,
          `${label}: expected node and edge draws`,
        );
      },
    ],
    [
      "features_orientation_gizmo",
      "orientation gizmo",
      (stream, label) => {
        expectControllerMeshScenarioStreamShape(stream, label);
        expectPipeline(stream, `${label} axes`, (pipeline) => pipeline.builtin_pipeline === "scene.segment");
        requireOk(commandsOf(stream, "SetViewport").length >= 2, `${label}: expected scene and gizmo viewports`);
      },
    ],
    [
      "features_probe_labels",
      "label probe",
      (stream, label) => {
        expectPipeline(stream, `${label} field`, (pipeline) => pipeline.builtin_pipeline === "scene.labels");
        expectPipeline(stream, `${label} marker`, (pipeline) => pipeline.builtin_pipeline === "scene.marker");
        expectPipeline(stream, `${label} readout`, (pipeline) => pipeline.builtin_pipeline === "scene.glyph");
        expectPipeline(stream, `${label} card`, (pipeline) => pipeline.builtin_pipeline === "scene.primitive");
        requireOk(commandsOf(stream, "WriteTexture").length >= 1, `${label}: expected signed label upload`);
      },
    ],
    [
      "start_scatter",
      "scatter plot",
      (stream, label) => {
        expectPipeline(stream, label, (pipeline) => pipeline.builtin_pipeline === "scene.point");
        const draws = commandsOf(stream, "Draw");
        requireOk(
          draws.some((draw) => draw.instance_count === 10000),
          `${label}: expected 10000 point instances`,
        );
      },
    ],
    [
      "features_datetime_axis",
      "datetime axis",
      (stream, label) => {
        expectPipeline(stream, `${label} signal`, (pipeline) => pipeline.builtin_pipeline === "scene.path");
        expectPipeline(stream, `${label} text`, (pipeline) => pipeline.builtin_pipeline === "scene.glyph");
        requireOk(commandsOf(stream, "Draw").length >= 3, `${label}: expected signal, axes, and text draws`);
      },
    ],
    [
      "features_marker_symbols",
      "marker symbols",
      (stream, label) => {
        expectPipeline(stream, `${label} builtins`, (pipeline) => pipeline.builtin_pipeline === "scene.marker");
        expectPipeline(stream, `${label} labels`, (pipeline) => pipeline.builtin_pipeline === "scene.glyph");
        requireOk(commandsOf(stream, "WriteTexture").length >= 4, `${label}: expected symbol atlas uploads`);
        const textureFormats = new Set(commandsOf(stream, "CreateTexture").map((command) => command.format));
        requireOk(textureFormats.has("r8unorm"), `${label}: expected SDF r8unorm atlas`);
        requireOk(textureFormats.has("rgba8unorm"), `${label}: expected bitmap/MSDF rgba8unorm atlases`);
        requireOk(
          commandsOf(stream, "Draw").length + commandsOf(stream, "DrawIndexed").length >= 10,
          `${label}: expected five symbol rows and labels`,
        );
      },
    ],
    [
      "features_sampled_field_update",
      "sampled field update",
      (stream, label) => expectSampledField2DScenarioStreamShape(stream, label),
    ],
    [
      "features_colormap_scale",
      "colormap scale",
      (stream, label) => expectColormapScaleScenarioStreamShape(stream, label),
    ],
    [
      "features_panel_background",
      "panel background",
      (stream, label) => expectPanelBackgroundScenarioStreamShape(stream, label),
    ],
    [
      "composites_polygon",
      "polygon composite",
      (stream, label) => expectCompositePolygonScenarioStreamShape(stream, label),
    ],
    [
      "showcases_panel_linked_axes",
      "linked panels axes",
      (stream, label) => expectLinkedPanelsAxesScenarioStreamShape(stream, label),
    ],
    [
      "showcases_scalebar_measurement",
      "scalebar measurement workflow",
      (stream, label) => expectScalebarMeasurementScenarioStreamShape(stream, label),
    ],
    [
      "showcases_surface_grid",
      "surface grid",
      (stream, label) => expectSurfaceGridScenarioStreamShape(stream, label),
    ],
    [
      "showcases_spherical_harmonics",
      "spherical harmonics",
      (stream, label) => expectControllerMeshScenarioStreamShape(stream, label),
    ],
    [
      "showcases_streaming_daq",
      "streaming DAQ",
      (stream, label) => expectStreamingDaqScenarioStreamShape(stream, label),
    ],
    [
      "showcases_galaxy",
      "density-wave galaxy",
      (stream, label) => expectGalaxyScenarioStreamShape(stream, label),
    ],
    [
      "showcases_choropleth",
      "us state choropleth",
      (stream, label) => expectChoroplethScenarioStreamShape(stream, label),
    ],
    [
      "features_update_partial",
      "partial update",
      (stream, label) => expectPointUpdateScenarioStreamShape(stream, label),
    ],
    [
      "features_update_visual_data",
      "visual data update",
      (stream, label) => expectPointUpdateScenarioStreamShape(stream, label),
    ],
    [
      "features_visibility",
      "visual visibility",
      (stream, label) => expectVisibilityScenarioStreamShape(stream, label),
    ],
    [
      "features_technique_depth_test",
      "depth test",
      (stream, label) => expectDepthTestScenarioStreamShape(stream, label),
    ],
    [
      "features_alpha_blending",
      "alpha blending",
      (stream, label) => expectAlphaBlendingScenarioStreamShape(stream, label),
    ],
    [
      "features_material_mesh",
      "material mesh",
      (stream, label) => expectMaterialMeshScenarioStreamShape(stream, label),
    ],
    [
      "features_lighting",
      "lighting",
      (stream, label) => expectLightingScenarioStreamShape(stream, label),
    ],
    [
      "showcases_textured_planet",
      "textured planets",
      (stream, label) => expectTexturedPlanetScenarioStreamShape(stream, label),
    ],
    [
      "showcases_protein",
      "protein",
      (stream, label) => expectProteinScenarioStreamShape(stream, label),
    ],
  ];
  for (const [id, label, expectShape] of panelAndAxesScenarios) {
    const index = scenarioIndex(Module, id);
    const width = Module._dvz_wasm_api_scenario_width(index);
    const height = Module._dvz_wasm_api_scenario_height(index);
    const scene = Module._dvz_wasm_api_scene(width, height);
    requireOk(scene !== 0, `${label} scenario scene creation failed`);
    try {
      expectStatus(
        Module._dvz_wasm_api_set_canvas_format(scene, DVZ_FORMAT_R16G16B16A16_SFLOAT),
        0,
        `${label} scenario canvas format`,
      );
      setCapabilities(
        Module, scene, 4096, 4, 8, 256 * 1024 * 1024, 256, 8,
        `${label} scenario capabilities`);
      expectStatus(
        Module._dvz_wasm_api_scenario_create(scene, index),
        0,
        `${label} scenario create`,
      );
      expectNoDiagnostics(Module, scene, `${label} scenario create diagnostics`);
      const figure = Module._dvz_wasm_api_scenario_figure(scene);
      requireOk(figure !== 0, `${label} scenario has no figure`);
      const initial = emitStream(Module, scene, figure, `${label} initial`);
      expectShape(initial.stream, `${label} initial`);
      if (id === "features_sampled_planes") {
        expectStatus(Module._dvz_wasm_api_scenario_pointer(
          scene, DVZ_POINTER_EVENT_PRESS, 200, 300, DVZ_POINTER_BUTTON_LEFT, 0, 1, 100),
        0, `${label} arcball press`);
        expectStatus(Module._dvz_wasm_api_scenario_pointer(
          scene, DVZ_POINTER_EVENT_MOVE, 240, 330, DVZ_POINTER_BUTTON_LEFT, 0, 1, 116),
        0, `${label} arcball move`);
        expectStatus(Module._dvz_wasm_api_scenario_pointer(
          scene, DVZ_POINTER_EVENT_RELEASE, 240, 330, DVZ_POINTER_BUTTON_LEFT, 0, 1, 132),
        0, `${label} arcball release`);
        const changed = emitIncrementalPacketStream(Module, scene, figure, `${label} camera`);
        requireOk(changed.update.decoded.commands.filter((command) =>
          command.cmd === "WriteBuffer").length >= 3,
        `${label}: linked arcballs emitted insufficient panel uniform updates`);
        expectNoDiagnostics(Module, scene, `${label} camera diagnostics`);
      }
      if (id === "features_panel_mixed_2d_3d") {
        expectStatus(
          Module._dvz_wasm_api_scenario_pointer(
            scene, DVZ_POINTER_EVENT_PRESS, 320, 360, DVZ_POINTER_BUTTON_LEFT, 0, 1, 100),
          0,
          `${label} arcball press`,
        );
        expectStatus(
          Module._dvz_wasm_api_scenario_pointer(
            scene, DVZ_POINTER_EVENT_MOVE, 360, 330, DVZ_POINTER_BUTTON_LEFT, 0, 1, 116),
          0,
          `${label} arcball move`,
        );
        expectStatus(
          Module._dvz_wasm_api_scenario_pointer(
            scene, DVZ_POINTER_EVENT_RELEASE, 360, 330, DVZ_POINTER_BUTTON_LEFT, 0, 1, 132),
          0,
          `${label} arcball release`,
        );
        const arcballFrame = emitIncrementalPacketStream(Module, scene, figure, `${label} arcball`);
        requireOk(
          arcballFrame.update.decoded.commands.some((command) => command.cmd === "WriteBuffer"),
          `${label}: arcball interaction emitted no uniform update`,
        );

        expectStatus(
          Module._dvz_wasm_api_scenario_pointer(
            scene, DVZ_POINTER_EVENT_PRESS, 1000, 180, DVZ_POINTER_BUTTON_LEFT, 0, 1, 148),
          0,
          `${label} panzoom press`,
        );
        expectStatus(
          Module._dvz_wasm_api_scenario_pointer(
            scene, DVZ_POINTER_EVENT_MOVE, 1040, 200, DVZ_POINTER_BUTTON_LEFT, 0, 1, 164),
          0,
          `${label} panzoom move`,
        );
        expectStatus(
          Module._dvz_wasm_api_scenario_pointer(
            scene, DVZ_POINTER_EVENT_RELEASE, 1040, 200, DVZ_POINTER_BUTTON_LEFT, 0, 1, 180),
          0,
          `${label} panzoom release`,
        );
        const panzoomFrame = emitIncrementalPacketStream(Module, scene, figure, `${label} panzoom`);
        requireOk(
          panzoomFrame.update.decoded.commands.some((command) => command.cmd === "WriteBuffer"),
          `${label}: panzoom interaction emitted no uniform update`,
        );
        expectNoDiagnostics(Module, scene, `${label} controller diagnostics`);
      }
      if (
        id === "features_update_partial" ||
        id === "features_update_visual_data" ||
        id === "features_visibility" ||
        id === "showcases_spherical_harmonics" ||
        id === "showcases_streaming_daq" ||
        id === "showcases_galaxy" ||
        id === "showcases_textured_planet" ||
        id === "features_scientific_wboit"
      ) {
        expectStatus(
          Module._dvz_wasm_api_scenario_frame(scene, 1.1, 1 / 60),
          0,
          `${label} scenario update frame`,
        );
        if (id === "features_visibility") {
          const visibleFrame = emitStream(Module, scene, figure, `${label} visible frame`);
          requireOk(
            commandsOf(visibleFrame.stream, "Draw").length >= 3,
            `${label}: expected hidden visual to become drawable after frame callback`,
          );
        } else {
          const frame = emitIncrementalPacketStream(Module, scene, figure, `${label} split packet frame`);
          requireOk(
            frame.update.commandCount > 0 && frame.frame.commandCount > 0,
            `${label}: expected update and frame packet commands after scenario frame`,
          );
          requireOk(
            frame.update.decoded.commands.some((command) => command.cmd === "WriteBuffer"),
            `${label}: expected retained data WriteBuffer update`,
          );
        }
      }
    } finally {
      Module._dvz_wasm_api_scene_destroy(scene);
    }
  }

  const optionalPreparedScenarios = [
    {
      id: "showcases_svg_tiger",
      label: "SVG tiger",
      files: [[
        ".cache/datoviz/examples/svg_tiger/prepared/tiger_paths.bin",
        "/data/examples/svg_tiger/prepared/tiger_paths.bin",
      ]],
      expectShape: expectSvgTigerScenarioStreamShape,
    },
    {
      id: "showcases_terrain_relief",
      label: "terrain relief",
      maxSampleCount: 4,
      files: [
        [
          ".cache/datoviz/examples/terrain_relief/prepared/terrain.bin",
          "/data/examples/terrain_relief/prepared/terrain.bin",
        ],
        [
          ".cache/datoviz/examples/terrain_relief/prepared/terrain.jpg",
          "/data/examples/terrain_relief/prepared/terrain.jpg",
        ],
      ],
      expectShape: expectTerrainReliefScenarioStreamShape,
    },
    {
      id: "showcases_cortical_activity",
      label: "cortical activity",
      files: [[
        ".cache/datoviz/examples/cortical_activity/prepared/cortical_activity.bin",
        "/data/examples/cortical_activity/prepared/cortical_activity.bin",
      ]],
      expectShape: expectCorticalActivityScenarioStreamShape,
      animate: true,
    },
    {
      id: "showcases_point_cloud",
      label: "point cloud",
      files: [[
        ".cache/datoviz/examples/point_cloud/web/prepared/point_cloud.bin",
        "/data/examples/point_cloud/prepared/point_cloud.bin",
      ]],
      expectShape: expectPointCloudScenarioStreamShape,
    },
  ];
  for (const prepared of optionalPreparedScenarios) {
    if (!(await mountOptionalHostFiles(Module, prepared.files))) {
      console.log(`SKIP ${prepared.label} optional prepared-data WASM stream proof`);
      continue;
    }
    const index = scenarioIndex(Module, prepared.id);
    const scene = Module._dvz_wasm_api_scene(
      Module._dvz_wasm_api_scenario_width(index),
      Module._dvz_wasm_api_scenario_height(index),
    );
    requireOk(scene !== 0, `${prepared.label} scenario scene creation failed`);
    try {
      expectStatus(
        Module._dvz_wasm_api_set_canvas_format(scene, DVZ_FORMAT_R16G16B16A16_SFLOAT),
        0,
        `${prepared.label} scenario canvas format`,
      );
      setCapabilities(
        Module, scene, 4096, 4, 8, 256 * 1024 * 1024, 256, prepared.maxSampleCount ?? 1,
        `${prepared.label} scenario capabilities`);
      expectStatus(
        Module._dvz_wasm_api_scenario_create(scene, index),
        0,
        `${prepared.label} scenario create`,
      );
      expectNoDiagnostics(Module, scene, `${prepared.label} scenario create diagnostics`);
      const figure = Module._dvz_wasm_api_scenario_figure(scene);
      requireOk(figure !== 0, `${prepared.label} scenario has no figure`);
      const initial = emitStream(Module, scene, figure, `${prepared.label} initial`);
      prepared.expectShape(initial.stream, `${prepared.label} initial`);
      if (prepared.animate) {
        expectStatus(
          Module._dvz_wasm_api_scenario_frame(scene, 1.1, 1 / 60),
          0,
          `${prepared.label} scenario update frame`,
        );
        const frame = emitIncrementalPacketStream(
          Module, scene, figure, `${prepared.label} split packet frame`);
        requireOk(
          frame.update.decoded.commands.some((command) => command.cmd === "WriteBuffer"),
          `${prepared.label}: expected retained color WriteBuffer update`,
        );
      }
    } finally {
      Module._dvz_wasm_api_scene_destroy(scene);
    }
  }

  const standaloneVisuals = [
    ["visuals_point", "point visual"],
    ["visuals_pixel", "pixel visual"],
    ["visuals_marker", "marker visual"],
    ["visuals_primitive", "primitive visual"],
    ["visuals_segment", "segment visual"],
    ["visuals_path", "path visual"],
    ["visuals_image", "image visual"],
    ["visuals_image_rgba", "RGBA image visual"],
    ["visuals_mesh", "mesh visual"],
    ["visuals_sphere", "sphere visual"],
    ["visuals_text", "text visual"],
    ["visuals_glyph", "glyph visual"],
    ["visuals_labels", "labels visual"],
  ];
  for (const [id, label] of standaloneVisuals) {
    const index = scenarioIndex(Module, id);
    const visualScene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
    requireOk(visualScene !== 0, `${label} scenario scene creation failed`);
    try {
      expectStatus(
        Module._dvz_wasm_api_set_canvas_format(visualScene, DVZ_FORMAT_R8G8B8A8_UNORM),
        0,
        `${label} scenario canvas format`,
      );
      setCapabilities(
        Module, visualScene, 4096, 4, 8, 256 * 1024 * 1024, 256, 8,
        `${label} scenario capabilities`);
      expectStatus(
        Module._dvz_wasm_api_scenario_create(visualScene, index),
        0,
        `${label} scenario create`,
      );
      expectNoDiagnostics(Module, visualScene, `${label} scenario create diagnostics`);
      const visualFigure = Module._dvz_wasm_api_scenario_figure(visualScene);
      requireOk(visualFigure !== 0, `${label} scenario has no figure`);
      const initialVisual = emitStream(Module, visualScene, visualFigure, `${label} initial`);
      expectWriteCommands(initialVisual.stream, `${label} initial`);
      requireOk(
        initialVisual.stream.commands.some((command) => command.cmd === "CreateRenderPipeline"),
        `${label} initial did not create a render pipeline`,
      );
      requireOk(
        initialVisual.stream.commands.some((command) => command.cmd === "Draw"),
        `${label} initial did not draw`,
      );
    } finally {
      Module._dvz_wasm_api_scene_destroy(visualScene);
    }
  }

  const positions = new Float32Array([-0.75, -0.45, 0, -0.35, 0.35, 0, 0.05, -0.1, 0, 0.42, 0.5, 0, 0.72, -0.35, 0]);
  const colors = new Uint8Array([231, 77, 60, 255, 46, 204, 113, 255, 52, 152, 219, 255, 241, 196, 15, 255, 155, 89, 182, 255]);
  const sizes = new Float32Array([32, 44, 36, 48, 40]);
  const pixelPositions = new Float32Array([-0.72, 0.12, 0.02, -0.52, 0.42, 0.02, -0.32, 0.12, 0.02, -0.12, 0.42, 0.02, 0.08, 0.12, 0.02, 0.28, 0.42, 0.02]);
  const pixelColors = new Uint8Array([60, 190, 245, 255, 120, 225, 170, 255, 245, 175, 85, 255, 210, 105, 220, 255, 80, 210, 195, 255, 235, 95, 125, 255]);
  const pixelSizes = new Float32Array([7, 9, 8, 10, 9, 7]);
  const markerPositions = new Float32Array([0.42, 0.08, 0.04, 0.62, 0.36, 0.04, 0.82, 0.08, 0.04, 0.62, 0.64, 0.04]);
  const markerColors = new Uint8Array([245, 125, 90, 235, 80, 210, 195, 235, 170, 130, 245, 235, 245, 215, 90, 235]);
  const markerDiameters = new Float32Array([12, 14, 13, 15]);
  const markerAngles = new Float32Array([0, 0.35, 0.7, 1.05]);
  const markerSymbols = new Uint32Array([0, 1, 2, 3]);
  const segmentStarts = new Float32Array([-0.78, -0.72, 0.08, -0.48, -0.72, 0.08, -0.18, -0.72, 0.08]);
  const segmentEnds = new Float32Array([-0.58, -0.38, 0.08, -0.28, -0.50, 0.08, -0.02, -0.30, 0.08]);
  const segmentColors = new Uint8Array([80, 205, 245, 230, 245, 165, 75, 230, 135, 225, 150, 230]);
  const segmentWidths = new Float32Array([4, 7, 5]);
  const pathPositions = new Float32Array([
    -0.84, 0.12, 0.12,
    -0.66, 0.32, 0.12,
    -0.42, 0.18, 0.12,
    -0.22, 0.46, 0.12,
    -0.02, 0.22, 0.12,
  ]);
  const pathColors = new Uint8Array([
    70, 235, 180, 230,
    100, 210, 245, 230,
    170, 150, 245, 230,
    245, 125, 175, 230,
    245, 180, 90, 230,
  ]);
  const pathWidths = new Float32Array([5, 7, 6, 8, 5]);
  const primitivePositions = new Float32Array([-0.85, -0.7, 0.15, -0.15, -0.7, 0.15, -0.5, 0.1, 0.15]);
  const primitiveColors = new Uint8Array([255, 120, 90, 220, 255, 180, 90, 220, 255, 90, 150, 220]);
  const imageWidth = 8;
  const imageHeight = 8;
  const imagePixels = new Uint8Array(imageWidth * imageHeight * 4);
  for (let y = 0; y < imageHeight; y++) {
    for (let x = 0; x < imageWidth; x++) {
      const i = (y * imageWidth + x) * 4;
      const checker = (x + y) % 2;
      imagePixels[i + 0] = checker ? 60 : 235;
      imagePixels[i + 1] = checker ? 125 : 245;
      imagePixels[i + 2] = checker ? 210 : 120;
      imagePixels[i + 3] = 255;
    }
  }
  const imagePositions = new Float32Array([0.18, -0.78, 0.05, 0.18, -0.12, 0.05, 0.86, -0.78, 0.05, 0.86, -0.12, 0.05]);
  const imageTexcoords = new Float32Array([0, 0, 0, 1, 1, 0, 1, 1]);
  const labelsWidth = 6;
  const labelsHeight = 5;
  const labelsValues = new Int32Array([
    1, 1, 2, 2, 3, 3,
    1, 1, 2, 2, 3, 3,
    4, 4, 0, 0, 3, 3,
    4, 4, 1, 1, 2, 2,
    4, 4, 1, 1, 2, 2,
  ]);
  const labelsCategoryIds = new Int32Array([1, 2, 3, 4]);
  const labelsCategoryColors = new Uint8Array([
    245, 94, 92, 220,
    83, 203, 168, 220,
    86, 156, 244, 220,
    246, 207, 95, 180,
  ]);
  const labelsPosition = new Float32Array([0.52, -0.45, 0.09]);
  const labelsExtent = new Float32Array([0.58, 0.42]);
  const glyphWidth = 48;
  const glyphHeight = 16;
  const glyphPixels = makeGlyphAtlas(glyphWidth, glyphHeight);
  const glyphAnchors = [
    [-0.70, 0.78, 0.18],
    [-0.50, 0.78, 0.18],
    [-0.30, 0.78, 0.18],
  ];
  const glyphUvBounds = [
    [0, 0, 1 / 3, 1],
    [1 / 3, 0, 2 / 3, 1],
    [2 / 3, 0, 1, 1],
  ];
  const glyphPositions = [];
  const glyphBounds = [];
  const glyphTexcoords = [];
  const glyphColors = [];
  const glyphAngles = [];
  for (let i = 0; i < glyphAnchors.length; i++) {
    for (let j = 0; j < 6; j++) {
      glyphPositions.push(...glyphAnchors[i]);
      glyphBounds.push(-18, -14, 18, 14);
      glyphTexcoords.push(...glyphUvBounds[i]);
      glyphColors.push(250, 250, 255, 245);
      glyphAngles.push(0.0);
    }
  }
  const glyphPositionData = new Float32Array(glyphPositions);
  const glyphBoundsData = new Float32Array(glyphBounds);
  const glyphTexcoordsData = new Float32Array(glyphTexcoords);
  const glyphColorData = new Uint8Array(glyphColors);
  const glyphAngleData = new Float32Array(glyphAngles);
  const textStrings = allocCStringArray(Module, ["WASM"]);
  const textPositions = new Float32Array([0.02, 0.78, 0.24]);
  const textAnchors = new Float32Array([0, 0.5]);
  const textSizes = new Float32Array([12]);
  const textColors = new Uint8Array([255, 255, 255, 245]);
  const textAngles = new Float32Array([0]);
  const meshPositions = new Float32Array([0.18, 0.18, 0.22, 0.86, 0.18, 0.22, 0.18, 0.78, 0.22, 0.86, 0.18, 0.22, 0.86, 0.78, 0.22, 0.18, 0.78, 0.22]);
  const meshColors = new Uint8Array([90, 170, 255, 240, 85, 230, 190, 240, 160, 120, 255, 240, 85, 230, 190, 240, 255, 135, 210, 240, 160, 120, 255, 240]);
  const meshNormals = new Float32Array([0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1]);

  const scene = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(scene !== 0, "dvz_wasm_api_scene failed");
  const ptrs = [
    allocArray(Module, positions), allocArray(Module, colors), allocArray(Module, sizes),
    allocArray(Module, pixelPositions), allocArray(Module, pixelColors), allocArray(Module, pixelSizes),
    allocArray(Module, markerPositions), allocArray(Module, markerColors),
    allocArray(Module, markerDiameters), allocArray(Module, markerAngles),
    allocArray(Module, markerSymbols),
    allocArray(Module, segmentStarts), allocArray(Module, segmentEnds),
    allocArray(Module, segmentColors), allocArray(Module, segmentWidths),
    allocArray(Module, pathPositions), allocArray(Module, pathColors),
    allocArray(Module, pathWidths),
    allocArray(Module, primitivePositions), allocArray(Module, primitiveColors),
    allocArray(Module, imagePositions), allocArray(Module, imageTexcoords), allocArray(Module, imagePixels),
    allocArray(Module, glyphPositionData), allocArray(Module, glyphBoundsData),
    allocArray(Module, glyphTexcoordsData), allocArray(Module, glyphColorData),
    allocArray(Module, glyphAngleData), allocArray(Module, glyphPixels),
    allocArray(Module, textPositions), allocArray(Module, textAnchors),
    allocArray(Module, textSizes), allocArray(Module, textColors), allocArray(Module, textAngles),
    allocArray(Module, meshPositions), allocArray(Module, meshColors), allocArray(Module, meshNormals),
    allocArray(Module, labelsValues), allocArray(Module, labelsCategoryIds),
    allocArray(Module, labelsCategoryColors), allocArray(Module, labelsPosition),
    allocArray(Module, labelsExtent),
  ];
  try {
    expectStatus(Module._dvz_wasm_api_set_canvas_format(scene, DVZ_FORMAT_R8G8B8A8_UNORM), 0, "api 2D canvas format");
    const figure = Module._dvz_wasm_api_figure(scene, smokeSize, smokeSize);
    const panel = Module._dvz_wasm_api_panel_full(figure);
    requireOk(figure !== 0 && panel !== 0, "api 2D figure/panel failed");
    expectStatus(
      Module._dvz_wasm_api_panel_set_domain(panel, DVZ_DIM_X, -1.0, 1.0),
      0,
      "api 2D x domain",
    );
    expectStatus(
      Module._dvz_wasm_api_panel_set_domain(panel, DVZ_DIM_Y, -1.0, 1.0),
      0,
      "api 2D y domain",
    );
    const xAxis = Module._dvz_wasm_api_panel_axis(panel, DVZ_DIM_X);
    const yAxis = Module._dvz_wasm_api_panel_axis(panel, DVZ_DIM_Y);
    requireOk(xAxis !== 0 && yAxis !== 0, "api 2D axis creation failed");
    expectStatus(Module._dvz_wasm_api_axis_set_visible(xAxis, 1), 0, "api 2D x axis visible");
    expectStatus(Module._dvz_wasm_api_axis_set_visible(yAxis, 1), 0, "api 2D y axis visible");
    expectStatus(Module._dvz_wasm_api_axis_set_grid(xAxis, 1), 0, "api 2D x axis grid");
    expectStatus(Module._dvz_wasm_api_axis_set_grid(yAxis, 1), 0, "api 2D y axis grid");
    expectStatus(Module._dvz_wasm_api_axis_set_label(xAxis, xAxisLabelPtr), 0, "api 2D x axis label");
    expectStatus(Module._dvz_wasm_api_axis_set_label(yAxis, yAxisLabelPtr), 0, "api 2D y axis label");

    const point = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_POINT, 0);
    const pointPositionBuffer = createBuffer(
      Module, scene, DVZ_SCENE_BUFFER_USAGE_VERTEX, 12, positions.byteLength,
      "api point position buffer");
    setBufferData(
      Module, pointPositionBuffer, ptrs[0], positions.byteLength,
      "api point position buffer upload");
    setAttrBuffer(
      Module, point, positionNamePtr, pointPositionBuffer, 0, positions.length / 3,
      "api point position buffer bind");
    setRGBA8(Module, point, colorNamePtr, ptrs[1], colors.length / 4, "api point color");
    setF32(Module, point, diameterNamePtr, ptrs[2], sizes.length, "api point diameter");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, point), 0, "api add point");

    const pixel = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_PIXEL, 0);
    const pixelPositionBuffer = createBuffer(
      Module, scene, DVZ_SCENE_BUFFER_USAGE_VERTEX, 12, pixelPositions.byteLength,
      "api pixel position buffer");
    setBufferData(
      Module, pixelPositionBuffer, ptrs[3], pixelPositions.byteLength,
      "api pixel position buffer upload");
    setAttrBuffer(
      Module, pixel, positionNamePtr, pixelPositionBuffer, 0, pixelPositions.length / 3,
      "api pixel position buffer bind");
    setRGBA8(Module, pixel, colorNamePtr, ptrs[4], pixelColors.length / 4, "api pixel color");
    setF32(Module, pixel, pixelSizeNamePtr, ptrs[5], pixelSizes.length, "api pixel size");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, pixel), 0, "api add pixel");

    const marker = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_MARKER, 0);
    setF32(Module, marker, positionNamePtr, ptrs[6], markerPositions.length / 3, "api marker position");
    setRGBA8(Module, marker, colorNamePtr, ptrs[7], markerColors.length / 4, "api marker color");
    setF32(Module, marker, diameterNamePtr, ptrs[8], markerDiameters.length, "api marker diameter");
    setF32(Module, marker, angleNamePtr, ptrs[9], markerAngles.length, "api marker angle");
    setU32(Module, marker, symbolNamePtr, ptrs[10], markerSymbols.length, "api marker symbol");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, marker), 0, "api add marker");

    const segment = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_SEGMENT, 0);
    setF32(Module, segment, positionStartNamePtr, ptrs[11], segmentStarts.length / 3, "api segment start");
    setF32(Module, segment, positionEndNamePtr, ptrs[12], segmentEnds.length / 3, "api segment end");
    setRGBA8(Module, segment, colorNamePtr, ptrs[13], segmentColors.length / 4, "api segment color");
    setF32(Module, segment, strokeWidthNamePtr, ptrs[14], segmentWidths.length, "api segment width");
    setSegmentCaps(
      Module, segment, DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_TRIANGLE_OUT,
      "api segment caps");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, segment), 0, "api add segment");

    const path = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_PATH, 0);
    setF32(Module, path, positionNamePtr, ptrs[15], pathPositions.length / 3, "api path position");
    setRGBA8(Module, path, colorNamePtr, ptrs[16], pathColors.length / 4, "api path color");
    setF32(Module, path, strokeWidthNamePtr, ptrs[17], pathWidths.length, "api path width");
    setPathCaps(Module, path, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_SQUARE, "api path caps");
    setPathJoin(Module, path, DVZ_PATH_JOIN_MITER, 2.5, "api path join");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, path), 0, "api add path");

    const primitive = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_PRIMITIVE, 0);
    setF32(Module, primitive, positionNamePtr, ptrs[18], primitivePositions.length / 3, "api primitive position");
    setRGBA8(Module, primitive, colorNamePtr, ptrs[19], primitiveColors.length / 4, "api primitive color");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, primitive), 0, "api add primitive");

    const image = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_IMAGE, 0);
    setF32(Module, image, positionNamePtr, ptrs[20], imagePositions.length / 3, "api image position");
    setF32(Module, image, texcoordsNamePtr, ptrs[21], imageTexcoords.length / 2, "api image texcoords");
    expectStatus(Module._dvz_wasm_api_visual_set_texture_rgba8(image, ptrs[22], imageWidth, imageHeight), 0, "api image texture");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, image), 0, "api add image");

    const labels = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_LABELS, 0);
    setF32(Module, labels, positionNamePtr, ptrs[40], labelsPosition.length / 3, "api labels position");
    setF32(Module, labels, extentNamePtr, ptrs[41], labelsExtent.length / 2, "api labels extent");
    setLabelsS32(
      Module, labels, ptrs[37], labelsWidth, labelsHeight, ptrs[38], ptrs[39],
      labelsCategoryIds.length, "api labels s32");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, labels), 0, "api add labels");

    const glyph = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_GLYPH, 0);
    setF32(Module, glyph, positionNamePtr, ptrs[23], glyphPositionData.length / 3, "api glyph position");
    setF32(Module, glyph, boundsNamePtr, ptrs[24], glyphBoundsData.length / 4, "api glyph bounds");
    setF32(Module, glyph, texcoordsNamePtr, ptrs[25], glyphTexcoordsData.length / 4, "api glyph texcoords");
    setRGBA8(Module, glyph, colorNamePtr, ptrs[26], glyphColorData.length / 4, "api glyph color");
    setF32(Module, glyph, angleNamePtr, ptrs[27], glyphAngleData.length, "api glyph angle");
    expectStatus(Module._dvz_wasm_api_visual_set_texture_rgba8(glyph, ptrs[28], glyphWidth, glyphHeight), 0, "api glyph texture");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, glyph), 0, "api add glyph");

    const mesh = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_MESH, 0);
    setF32(Module, mesh, positionNamePtr, ptrs[34], meshPositions.length / 3, "api mesh position");
    setRGBA8(Module, mesh, colorNamePtr, ptrs[35], meshColors.length / 4, "api mesh color");
    setF32(Module, mesh, normalNamePtr, ptrs[36], meshNormals.length / 3, "api mesh normal");
    setStandardMaterial(Module, mesh, "api mesh standard material");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, mesh), 0, "api add mesh");

    const panzoom = Module._dvz_wasm_api_controller(scene, DVZ_CONTROLLER_TYPE_PANZOOM);
    expectStatus(Module._dvz_wasm_api_panel_bind_controller(panel, panzoom, DVZ_DIM_MASK_XY), 0, "api bind panzoom");
    setCapabilities(Module, scene, 4096, 4, 8, 128, 256, 1, "restrict buffer capability");
    expectStatus(Module._dvz_wasm_api_emit(scene, figure), -1, "buffer capability emit rejection");
    expectAnyDiagnostics(Module, scene, "buffer capability emit rejection");
    setCapabilities(Module, scene, 4096, 4, 8, 256 * 1024 * 1024, 256, 1, "restore buffer capability");

    const text = Module._dvz_wasm_api_visual(scene, DVZ_WASM_VISUAL_TEXT, 0);
    expectStatus(
      Module._dvz_wasm_api_visual_set_strings(text, textNamePtr, textStrings.ptr, 1),
      0,
      "api text strings",
    );
    setF32(Module, text, positionNamePtr, ptrs[29], textPositions.length / 3, "api text position");
    setF32(Module, text, anchorNamePtr, ptrs[30], textAnchors.length / 2, "api text anchor");
    setF32(Module, text, sizeNamePtr, ptrs[31], textSizes.length, "api text size");
    setRGBA8(Module, text, colorNamePtr, ptrs[32], textColors.length / 4, "api text color");
    setF32(Module, text, angleNamePtr, ptrs[33], textAngles.length, "api text angle");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel, text), 0, "api add text");

    const initial = emitStream(Module, scene, figure, "generic 2D initial");
    expect2DSceneStreamShape(initial.stream, "generic 2D initial");
    const updatedColors = new Uint8Array(colors);
    updatedColors[0] = 32;
    updatedColors[1] = 220;
    updatedColors[2] = 180;
    const updatedColorsPtr = allocArray(Module, updatedColors);
    try {
      setRGBA8(
        Module, point, colorNamePtr, updatedColorsPtr, updatedColors.length / 4,
        "api point color update");
      const visualUpdate = emitStream(Module, scene, figure, "generic 2D visual update");
      expect2DUpdateStreamShape(visualUpdate.stream, "generic 2D visual update");
      expectWriteCommands(visualUpdate.stream, "generic 2D visual update");
    } finally {
      Module._free(updatedColorsPtr);
    }
    setStandardMaterial(Module, mesh, "api mesh material update", 0.22, 0.16);
    const materialUpdate = emitStream(Module, scene, figure, "generic 2D material update");
    expect2DUpdateStreamShape(materialUpdate.stream, "generic 2D material update");
    expectWriteCommands(materialUpdate.stream, "generic 2D material update");
    const updatedPointPositions = new Float32Array(positions);
    updatedPointPositions[0] += 0.08;
    updatedPointPositions[1] += 0.04;
    const updatedPointPositionsPtr = allocArray(Module, updatedPointPositions);
    try {
      setBufferData(
        Module, pointPositionBuffer, updatedPointPositionsPtr, updatedPointPositions.byteLength,
        "api point position buffer update");
      const bufferUpdate = emitStream(Module, scene, figure, "generic 2D buffer update");
      expect2DUpdateStreamShape(bufferUpdate.stream, "generic 2D buffer update");
      expectWriteCommands(bufferUpdate.stream, "generic 2D buffer update");
    } finally {
      Module._free(updatedPointPositionsPtr);
    }
    setSegmentCaps(
      Module, segment, DVZ_SEGMENT_CAP_ROUND, DVZ_SEGMENT_CAP_BUTT,
      "api segment cap update");
    setPathCaps(
      Module, path, DVZ_SEGMENT_CAP_BUTT, DVZ_SEGMENT_CAP_TRIANGLE_OUT,
      "api path cap update");
    setPathJoin(Module, path, DVZ_PATH_JOIN_BEVEL, 4.0, "api path join update");
    const strokeStyleUpdate = emitStream(Module, scene, figure, "generic 2D stroke style update");
    expect2DUpdateStreamShape(strokeStyleUpdate.stream, "generic 2D stroke style update");
    expectWriteCommands(strokeStyleUpdate.stream, "generic 2D stroke style update");
    const grownPositionPtr = allocArray(Module, new Float32Array([...positions, -0.1, 0.75, 0]));
    try {
      expectStatus(
        Module._dvz_wasm_api_visual_set_f32(
          point, positionNamePtr, grownPositionPtr, positions.length / 3 + 1),
        -1,
        "api point count growth",
      );
      expectDiagnostics(
        Module, scene, "WASM f32 visual upload failed: attr=position item_count=6",
        "point count growth");
    } finally {
      Module._free(grownPositionPtr);
    }
    const largerImageWidth = 16;
    const largerImageHeight = 16;
    const largerImagePixels = new Uint8Array(largerImageWidth * largerImageHeight * 4);
    for (let i = 0; i < largerImagePixels.length; i += 4) {
      largerImagePixels[i + 0] = 80;
      largerImagePixels[i + 1] = 180;
      largerImagePixels[i + 2] = 240;
      largerImagePixels[i + 3] = 255;
    }
    const largerImagePtr = allocArray(Module, largerImagePixels);
    try {
      expectStatus(
        Module._dvz_wasm_api_visual_set_texture_rgba8(
          image, largerImagePtr, largerImageWidth, largerImageHeight),
        0,
        "api image texture resize",
      );
      const visualReload = emitStream(Module, scene, figure, "generic 2D visual reload");
      expectFrameCommandShape(visualReload.stream, "generic 2D visual reload", 4, {
        allowOffscreenColorTargets: true,
      });
      expectPanelLocalPresentationBoundary(visualReload.stream, "generic 2D visual reload", 3);
      expectSetupCommands(visualReload.stream, "generic 2D visual reload");
      expectDraw(visualReload.stream, 6, 5, "generic 2D visual reload point");
      expectDraw(visualReload.stream, 6, 6, "generic 2D visual reload pixel");
      expectDraw(visualReload.stream, 6, 4, "generic 2D visual reload marker");
      expectPulledSegmentDraw(visualReload.stream, 3, "generic 2D visual reload segment");
      expectDrawIndexed(visualReload.stream, 24, 1, "generic 2D visual reload path");
      expectDraw(visualReload.stream, 3, 1, "generic 2D visual reload primitive");
      expectDraw(visualReload.stream, 4, 1, "generic 2D visual reload image");
      expectDraw(visualReload.stream, 6, 1, "generic 2D visual reload labels");
      expectDraw(visualReload.stream, 18, 1, "generic 2D visual reload glyph");
      expectDraw(visualReload.stream, 24, 1, "generic 2D visual reload text");
      expectDraw(visualReload.stream, 6, 1, "generic 2D visual reload mesh");
      expectStatus(
        Module._dvz_wasm_api_visual_set_texture_rgba8(image, ptrs[22], imageWidth, imageHeight),
        0,
        "api image texture restore for split packet",
      );
      const splitReload = emitPacketStream(Module, scene, figure, "generic 2D split packet reload");
      requireOk(
        splitReload.setup.commandCount > 0 &&
          splitReload.update.commandCount > 0 &&
          splitReload.frame.commandCount > 0,
        "generic 2D split packet reload missing commands",
      );
      expectNoPayload(Module, scene, "split packet emit invalidates JSON payload");
      expectReleasedPackets(
        Module, scene, "generic 2D split packet reload",
        splitReload.resourceVersion, splitReload.frameIndex);
      expectStatus(
        Module._dvz_wasm_api_runtime_reset(scene),
        0,
        "api runtime emitter reset",
      );
      const resetReload = emitPacketStream(Module, scene, figure, "generic 2D runtime reset reload");
      requireOk(
        resetReload.setup.commandCount > 0 &&
          resetReload.update.commandCount > 0 &&
          resetReload.frame.commandCount > 0,
        "generic 2D runtime reset reload missing full setup/update/frame packets",
      );
      expectReleasedPackets(
        Module, scene, "generic 2D runtime reset reload",
        resetReload.resourceVersion, resetReload.frameIndex);
    } finally {
      Module._free(largerImagePtr);
    }
    expectStatus(Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_PRESS, 32, 32, DVZ_POINTER_BUTTON_LEFT, 0, 1, 200), 0, "api pointer press");
    expectNoPayload(Module, scene, "pointer press invalidates 2D payload");
    expectStatus(Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_MOVE, 38, 30, DVZ_POINTER_BUTTON_LEFT, 0, 1, 216), 0, "api pointer move");
    expectStatus(Module._dvz_wasm_api_pointer(scene, DVZ_POINTER_EVENT_RELEASE, 38, 30, DVZ_POINTER_BUTTON_LEFT, 0, 1, 232), 0, "api pointer release");
    const interactive = emitStream(Module, scene, figure, "generic 2D interactive");
    expect2DUpdateStreamShape(interactive.stream, "generic 2D interactive");
    requireOk(
      interactive.payload !== initial.payload && interactive.size !== initial.size,
      "generic 2D interactive payload did not replace initial payload",
    );
    const resizedLogicalWidth = smokeSize * 2;
    const resizedLogicalHeight = smokeSize + 8;
    const resizedFramebufferWidth = resizedLogicalWidth * 2;
    const resizedFramebufferHeight = resizedLogicalHeight * 1.5;
    expectStatus(
      Module._dvz_wasm_api_resize(
        scene,
        figure,
        resizedLogicalWidth,
        resizedLogicalHeight,
        resizedFramebufferWidth,
        resizedFramebufferHeight,
        2,
        2,
      ),
      -1,
      "inconsistent per-axis resize",
    );
    expectDiagnostics(
      Module, scene, "invalid WASM resize request", "inconsistent per-axis resize");
    expectStatus(
      Module._dvz_wasm_api_resize(
        scene,
        figure,
        resizedLogicalWidth,
        resizedLogicalHeight,
        resizedFramebufferWidth,
        resizedFramebufferHeight,
        2,
        1.5,
      ),
      0,
      "api resize",
    );
    expectNoPayload(Module, scene, "resize invalidates 2D payload");
    const resized = emitStream(Module, scene, figure, "generic 2D resized");
    expect2DUpdateStreamShape(resized.stream, "generic 2D resized", 5, { allowSetupCommands: true });
    const resizedViewports = commandsOf(resized.stream, "SetViewport");
    const resizedScissors = commandsOf(resized.stream, "SetScissor");
    requireOk(
      resizedViewports.every(
        (command) =>
          command.width === resizedFramebufferWidth &&
          command.height === resizedFramebufferHeight),
      "generic 2D resize did not preserve per-axis viewport scales",
    );
    requireOk(
      resizedScissors.every(
        (command) =>
          command.width === resizedFramebufferWidth &&
          command.height === resizedFramebufferHeight),
      "generic 2D resize did not preserve per-axis scissor scales",
    );
    requireOk(
      resized.payload !== interactive.payload,
      "generic 2D resized payload did not replace interactive payload",
    );
    await mkdir(dirname(output2dPath), { recursive: true });
    await writeFile(output2dPath, `${JSON.stringify(initial.stream, null, 2)}\n`, "utf8");
    console.log(`Wrote ${output2dPath}`);
    console.log(`commands_api2d=initial:${initial.stream.commands.length} interactive:${interactive.stream.commands.length} resize:${resized.stream.commands.length}`);
  } finally {
    ptrs.forEach((ptr) => Module._free(ptr));
    freeCStringArray(Module, textStrings);
    Module._dvz_wasm_api_scene_destroy(scene);
  }

  const cube = makeCubeMesh(1.25);
  const cubeTextureWidth = 16;
  const cubeTextureHeight = 16;
  const cubeTexture = makeCheckerTexture(cubeTextureWidth, cubeTextureHeight);
  const spherePositions = new Float32Array([
    -0.72, -0.38, 0.32,
    0.74, -0.34, -0.18,
    0.0, 0.72, 0.18,
  ]);
  const sphereColors = new Uint8Array([
    245, 120, 90, 255,
    80, 210, 195, 255,
    245, 215, 90, 255,
  ]);
  const sphereRadii = new Float32Array([0.18, 0.16, 0.14]);
  const scene3d = Module._dvz_wasm_api_scene(smokeSize, smokeSize);
  requireOk(scene3d !== 0, "dvz_wasm_api_scene 3D failed");
  const cubePtrs = [
    allocArray(Module, cube.positions), allocArray(Module, cube.colors),
    allocArray(Module, cube.normals), allocArray(Module, cube.texcoords),
    allocArray(Module, cubeTexture),
    allocArray(Module, spherePositions), allocArray(Module, sphereColors),
    allocArray(Module, sphereRadii),
  ];
  try {
    expectStatus(Module._dvz_wasm_api_set_canvas_format(scene3d, DVZ_FORMAT_R8G8B8A8_UNORM), 0, "api 3D canvas format");
    const figure3d = Module._dvz_wasm_api_figure(scene3d, smokeSize, smokeSize);
    const panel3d = Module._dvz_wasm_api_panel_full(figure3d);
    requireOk(figure3d !== 0 && panel3d !== 0, "api 3D figure/panel failed");
    expectStatus(Module._dvz_wasm_api_panel_set_camera(panel3d, 0, 0, 3, 0, 0, 0, Math.PI / 4, 0.1, 100), 0, "api 3D camera");
    const perspectiveBounds = new Float32Array([-0.07, 0.13, -0.04, 0.09, 0.1, 100]);
    const boundsPtr = Module._malloc(24);
    requireOk(boundsPtr !== 0, "perspective bounds output allocation failed");
    try {
      expectStatus(Module._dvz_wasm_api_panel_set_perspective_bounds(panel3d,
        ...perspectiveBounds), 0, "api asymmetric perspective");
      expectStatus(Module._dvz_wasm_api_panel_get_perspective_bounds(panel3d, boundsPtr), 0,
        "api asymmetric perspective roundtrip");
      for (let i = 0; i < 6; i++) {
        requireOk(Math.abs(Module.HEAPF32[boundsPtr / 4 + i] - perspectiveBounds[i]) < 1e-6,
          `perspective bound ${i} changed during bridge roundtrip`);
      }
      expectStatus(Module._dvz_wasm_api_panel_set_perspective_bounds(panel3d,
        1, -1, -0.04, 0.09, 0.1, 100), -1, "api invalid perspective rejects");
      expectStatus(Module._dvz_wasm_api_panel_get_perspective_bounds(panel3d, boundsPtr), 0,
        "api invalid perspective preserves bounds");
      for (let i = 0; i < 6; i++) {
        requireOk(Math.abs(Module.HEAPF32[boundsPtr / 4 + i] - perspectiveBounds[i]) < 1e-6,
          `invalid perspective mutation changed bound ${i}`);
      }
      expectStatus(Module._dvz_wasm_api_panel_set_camera(panel3d,
        0, 0, 3, 0, 0, 0, Math.PI / 4, 0.1, 100), 0, "api centered perspective resets bounds");
      Module.HEAPF32.fill(123, boundsPtr / 4, boundsPtr / 4 + 6);
      expectStatus(Module._dvz_wasm_api_panel_get_perspective_bounds(panel3d, boundsPtr), -1,
        "api centered perspective has no explicit bounds");
      requireOk(Module.HEAPF32.subarray(boundsPtr / 4, boundsPtr / 4 + 6).every(x => x === 123),
        "inactive perspective getter overwrote caller output");
      expectStatus(Module._dvz_wasm_api_panel_set_camera(panel3d,
        0, 0, 3, 0, 0, 0, Math.PI / 4, 0.1, 100), 0, "api restore clean camera state");
    } finally {
      Module._free(boundsPtr);
    }
    const sphere3d = Module._dvz_wasm_api_visual(scene3d, DVZ_WASM_VISUAL_SPHERE, 0);
    setF32(Module, sphere3d, positionNamePtr, cubePtrs[5], spherePositions.length / 3, "api 3D sphere position");
    setRGBA8(Module, sphere3d, colorNamePtr, cubePtrs[6], sphereColors.length / 4, "api 3D sphere color");
    setF32(Module, sphere3d, radiusNamePtr, cubePtrs[7], sphereRadii.length, "api 3D sphere radius");
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel3d, sphere3d), 0, "api 3D add sphere");
    const mesh3d = Module._dvz_wasm_api_visual(scene3d, DVZ_WASM_VISUAL_MESH, 0);
    setF32(Module, mesh3d, positionNamePtr, cubePtrs[0], cube.positions.length / 3, "api 3D mesh position");
    setRGBA8(Module, mesh3d, colorNamePtr, cubePtrs[1], cube.colors.length / 4, "api 3D mesh color");
    setF32(Module, mesh3d, normalNamePtr, cubePtrs[2], cube.normals.length / 3, "api 3D mesh normal");
    setF32(Module, mesh3d, texcoordsNamePtr, cubePtrs[3], cube.texcoords.length / 2, "api 3D mesh texcoords");
    expectStatus(
      Module._dvz_wasm_api_visual_set_texture_rgba8(
        mesh3d, cubePtrs[4], cubeTextureWidth, cubeTextureHeight),
      0,
      "api 3D mesh texture",
    );
    setStandardMaterial(Module, mesh3d, "api 3D mesh standard material", 0.42, 0.04);
    expectStatus(Module._dvz_wasm_api_panel_add_visual(panel3d, mesh3d), 0, "api 3D add mesh");
    const arcball = Module._dvz_wasm_api_controller(scene3d, DVZ_CONTROLLER_TYPE_ARCBALL);
    expectStatus(Module._dvz_wasm_api_panel_bind_controller(panel3d, arcball, DVZ_DIM_MASK_XYZ), 0, "api bind arcball");
    expectStatus(Module._dvz_wasm_api_arcball_initial(arcball, 0.45, -0.65, 0.2), 0, "api arcball initial");
    const initial3d = emitStream(Module, scene3d, figure3d, "generic 3D initial");
    expect3DSceneStreamShape(initial3d.stream, "generic 3D initial");
    expectStatus(Module._dvz_wasm_api_pointer(scene3d, DVZ_POINTER_EVENT_PRESS, 32, 32, DVZ_POINTER_BUTTON_LEFT, 0, 1, 300), 0, "api 3D pointer press");
    expectNoPayload(Module, scene3d, "pointer press invalidates 3D payload");
    expectStatus(Module._dvz_wasm_api_pointer(scene3d, DVZ_POINTER_EVENT_MOVE, 40, 38, DVZ_POINTER_BUTTON_LEFT, 0, 1, 316), 0, "api 3D pointer move");
    expectStatus(Module._dvz_wasm_api_pointer(scene3d, DVZ_POINTER_EVENT_RELEASE, 40, 38, DVZ_POINTER_BUTTON_LEFT, 0, 1, 332), 0, "api 3D pointer release");
    const interactive3d = emitStream(Module, scene3d, figure3d, "generic 3D interactive");
    expect3DUpdateStreamShape(interactive3d.stream, "generic 3D interactive");
    requireOk(
      interactive3d.payload !== initial3d.payload && interactive3d.size !== initial3d.size,
      "generic 3D interactive payload did not replace initial payload",
    );
    await writeFile(output3dPath, `${JSON.stringify(initial3d.stream, null, 2)}\n`, "utf8");
    console.log(`Wrote ${output3dPath}`);
    console.log(`commands_api3d=initial:${initial3d.stream.commands.length} interactive:${interactive3d.stream.commands.length}`);
  } finally {
    cubePtrs.forEach((ptr) => Module._free(ptr));
    Module._dvz_wasm_api_scene_destroy(scene3d);
  }
} finally {
  Module._free(positionNamePtr);
  Module._free(colorNamePtr);
  Module._free(diameterNamePtr);
  Module._free(pixelSizeNamePtr);
  Module._free(angleNamePtr);
  Module._free(symbolNamePtr);
  Module._free(positionStartNamePtr);
  Module._free(positionEndNamePtr);
  Module._free(strokeWidthNamePtr);
  Module._free(normalNamePtr);
  Module._free(radiusNamePtr);
  Module._free(texcoordsNamePtr);
  Module._free(boundsNamePtr);
  Module._free(textNamePtr);
  Module._free(anchorNamePtr);
  Module._free(sizeNamePtr);
  Module._free(extentNamePtr);
  Module._free(xAxisLabelPtr);
  Module._free(yAxisLabelPtr);
}
