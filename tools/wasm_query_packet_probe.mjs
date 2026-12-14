#!/usr/bin/env node

import { DatovizWasmScene } from "../web/wasm/scene.js";
import { pathToFileURL } from "node:url";
import { dirname, resolve } from "node:path";
import { decodeDrp2Packet } from "../web/drp2/packet.js";

const modulePath = process.argv[2] ?? "build-wasm-scene/wasm/datoviz_wasm_scene.mjs";
const resolvedModulePath = resolve(modulePath);
const createModule = (await import(pathToFileURL(resolvedModulePath))).default;
const Module = await createModule({
  locateFile: (name) => resolve(dirname(resolvedModulePath), name),
});

const DVZ_FORMAT_R8G8B8A8_UNORM = 37;
const DVZ_DRP2_PACKET_SETUP = 1;
const DVZ_DRP2_PACKET_UPDATE = 2;
const DVZ_DRP2_PACKET_FRAME = 3;
const DVZ_POINTER_EVENT_MOVE = 2;
const DVZ_POINTER_BUTTON_LEFT = 1;
const DVZ_QUERY_STATUS_MISS = 2;

function requireOk(condition, message) {
  if (!condition) throw new Error(message);
}

// Exercise optional JS decoding without a renderer or a mutable native observation.
function checkMixedDecoder() {
  const x = -1.0000000000000002;
  const y = 0.5000000000000001;
  let freed = 0;
  let calls = 0;
  const fixture = {
    HEAPU32: new Uint32Array(40),
    _malloc: () => 16,
    _free: () => { freed++; },
    _dvz_wasm_api_query_observed_words() {
      this.HEAPU32.fill(0);
      this.HEAPU32.set([1, 29, 15, 1, 1], 4);
      this.HEAPU32.set([47, 0x200000], 4 + 19);
      return 29;
    },
  };
  const decode = () => DatovizWasmScene.prototype.observedQueryResult.call({
    Module: fixture, scene: 32, _requireAlive() {},
  });
  const old = decode();
  requireOk(old.visualId === "9007199254741039", "64-bit visual ID narrowed");
  requireOk(!("nativeVisualCoordinate" in old), "old player returned a mixed pair");
  for (const [size, version, length, sequence, axis, a, b] of [
    [0, 1, 8, 15, 1, x, y],
    [7, 1, 8, 15, 1, x, y],
    [8, 2, 8, 15, 1, x, y],
    [8, 1, 9, 15, 1, x, y],
    [8, 1, 8, 14, 1, x, y],
    [8, 1, 8, 15, 3, x, y],
    [8, 1, 8, 15, 1, NaN, y],
    [8, 1, 8, 15, 1, x, Infinity],
    [8, 1, 8, 15, 1, x, y],
    [8, 1, 8, 15, 2, x, y],
  ]) {
    fixture._dvz_wasm_api_query_observed_mixed = (scene, expected, ptr, capacity) => {
      calls++;
      requireOk(scene === 32 && expected === 15 && capacity >= 8, "wrong mixed request");
      fixture.HEAPU32 = new Uint32Array(64); // Simulate memory growth.
      fixture.HEAPU32.set([version, length, sequence, axis], ptr / 4);
      const view = new DataView(fixture.HEAPU32.buffer, ptr);
      view.setFloat64(16, a, true);
      view.setFloat64(24, b, true);
      return size;
    };
    const result = decode();
    if (calls <= 8) {
      requireOk(JSON.stringify(result) === JSON.stringify(old), "invalid observation changed IDs");
    } else {
      requireOk(result.visualId === old.visualId, "mixed observation changed visual ID");
      requireOk(result.plotFractionAxis === (axis === 1 ? "x" : "y"), "fraction axis mismatch");
      requireOk(result.nativeVisualCoordinate[0] === x && result.nativeVisualCoordinate[1] === y,
        "native coordinate precision loss");
    }
  }
  requireOk(calls === 10 && freed === 11, "mixed decoder leaked or skipped a call");
}
checkMixedDecoder();

function diagnostic(scene, index) {
  const ptr = Module._dvz_wasm_api_diagnostic(scene, index);
  return ptr ? Module.UTF8ToString(ptr) : "<null>";
}

function packetSize(scene, kind) {
  const size = Module._dvz_wasm_api_packet_size(scene, kind);
  requireOk(size > 0, `missing packet kind ${kind}`);
  return size;
}

function packet(scene, kind) {
  const packetPtr = Module._dvz_wasm_api_packet_ptr(scene, kind);
  const packetBytes = packetSize(scene, kind);
  const arenaPtr = Module._dvz_wasm_api_packet_arena_ptr(scene, kind);
  const arenaBytes = Module._dvz_wasm_api_packet_arena_size(scene, kind);
  const bytes = Module.HEAPU8.subarray(packetPtr, packetPtr + packetBytes).slice();
  const arena = arenaPtr !== 0
    ? Module.HEAPU8.subarray(arenaPtr, arenaPtr + arenaBytes).slice()
    : new Uint8Array();
  return decodeDrp2Packet(bytes, arena);
}

function assertPacketsReleased(scene, label, resourceVersion, frameIndex) {
  requireOk(Module._dvz_wasm_api_release_packets(scene) === 0, `${label}: release failed`);
  requireOk(Module._dvz_wasm_api_packet_status(scene) === 0, `${label}: released packet status failed`);
  for (const kind of [DVZ_DRP2_PACKET_SETUP, DVZ_DRP2_PACKET_UPDATE, DVZ_DRP2_PACKET_FRAME]) {
    requireOk(Module._dvz_wasm_api_packet_ptr(scene, kind) === 0, `${label}: packet ${kind} ptr survived release`);
    requireOk(Module._dvz_wasm_api_packet_size(scene, kind) === 0, `${label}: packet ${kind} size survived release`);
    requireOk(Module._dvz_wasm_api_packet_arena_ptr(scene, kind) === 0, `${label}: packet ${kind} arena ptr survived release`);
    requireOk(Module._dvz_wasm_api_packet_arena_size(scene, kind) === 0, `${label}: packet ${kind} arena size survived release`);
  }
  requireOk(Module._dvz_wasm_api_resource_version(scene) === resourceVersion, `${label}: resource counter changed on release`);
  requireOk(Module._dvz_wasm_api_frame_index(scene) === frameIndex, `${label}: frame counter changed on release`);
}

// Exercise delivery observation on its own scene so the valid result cannot affect the
// original fixture's delayed-readback and resize assertions.
function assertQueryObservation(scenarioIndex) {
  const scene = Module._dvz_wasm_api_scene(256, 256);
  requireOk(scene !== 0, "observation scene creation failed");
  try {
    requireOk(Module._dvz_wasm_api_set_canvas_format(scene, DVZ_FORMAT_R8G8B8A8_UNORM) === 0, "observation format failed");
    requireOk(Module._dvz_wasm_api_scenario_create(scene, scenarioIndex) === 0, "observation scenario failed");
    const figure = Module._dvz_wasm_api_scenario_figure(scene);
    requireOk(Module._dvz_wasm_api_emit_packets(scene, figure) === 0, "observation initial emit failed");
    requireOk(Module._dvz_wasm_api_scenario_pointer(scene, DVZ_POINTER_EVENT_MOVE, 32, 32, DVZ_POINTER_BUTTON_LEFT, 0, 1, 400) === 0, "observation pointer failed");
    requireOk(Module._dvz_wasm_api_scenario_post_frame(scene) === 0, "observation query hook failed");
    requireOk(Module._dvz_wasm_api_emit_query_packets(scene, figure) === 0, "observation query emit failed");
    requireOk(Module._dvz_wasm_api_query_active(scene) === 1, "observation query is not active");
    // Token zero is the declared MISS payload of the emitted R32 identity protocol.
    const payload = Module._malloc(4);
    requireOk(payload !== 0, "observation payload allocation failed");
    try {
      Module.HEAPU32[payload / 4] = 0;
      requireOk(Module._dvz_wasm_api_query_resolve(scene, payload, 4) === 0, "miss delivery failed");
    } finally {
      Module._free(payload);
    }
    // Observe the actual bridge delivery without removing it from the scenario's queue.
    const observationCount = Module._dvz_wasm_api_query_observed_count(scene);
    requireOk(observationCount === 1, "miss delivery did not advance observation exactly once");
    requireOk(Module._dvz_wasm_api_query_observed_words(scene, 0, 29) === 0, "NULL output accepted a delivery");
    const observation = Module._malloc(31 * 4);
    requireOk(observation !== 0, "observation allocation failed");
    try {
      const start = observation / 4;
      const sentinel = 0xc0ffee;
      Module.HEAPU32.fill(sentinel, start, start + 31);
      const readMixed = Module._dvz_wasm_api_query_observed_mixed;
      requireOk(typeof readMixed === "function" && readMixed.length === 4, "mixed getter signature");
      for (const [seq, ptr, capacity] of [
        [0, observation, 8], [2, observation, 8], [1, observation, 7],
        [1, 0, 8], [1, observation + 1, 8], [1, Module.HEAPU8.length - 4, 8],
        [1, scene, 8], [1, observation, 8],
      ]) {
        requireOk(readMixed(scene, seq, ptr, capacity) === 0, "miss returned a mixed supplement");
      }
      requireOk(
        Module._dvz_wasm_api_query_observed_words(scene, observation + 4, 28) === 0,
        "short observation buffer should be rejected",
      );
      requireOk(
        Module.HEAPU32.subarray(start, start + 31).every((word) => word === sentinel),
        "short observation buffer was partially written",
      );
      requireOk(
        Module._dvz_wasm_api_query_observed_words(scene, observation + 4, 29) === 29,
        "version-1 observation should return 29 words",
      );
      requireOk(
        Module.HEAPU32[start] === sentinel && Module.HEAPU32[start + 30] === sentinel,
        "observation output exceeded its declared capacity",
      );
      const words = Array.from(Module.HEAPU32.subarray(start + 1, start + 30));
      requireOk(words[0] === 1 && words[1] === 29, "observation layout header mismatch");
      requireOk(words[2] === observationCount, "observation sequence mismatch");
      requireOk(words[3] === DVZ_QUERY_STATUS_MISS, "token zero did not deliver the declared MISS status");
      requireOk(words[4] === 0, "miss delivery must not expose a hit");
      requireOk(words[9] === 1 && words[10] === 0, "observation lost the hover request id");
      requireOk(
        Module._dvz_wasm_api_query_observed_count(scene) === observationCount,
        "reading an observation advanced its delivery sequence",
      );
    } finally {
      Module._free(observation);
    }
    requireOk(Module._dvz_wasm_api_scenario_post_frame(scene) === 0, "observed result post-frame failed");
    requireOk(Module._dvz_wasm_api_query_observed_count(scene) === 1, "post-frame changed observation sequence");
    console.log("query_observation sequence=1 words=29 bounds=preserved");
  } finally {
    Module._dvz_wasm_api_scene_destroy(scene);
  }
}

const scene = Module._dvz_wasm_api_scene(256, 256);
requireOk(scene !== 0, "scene creation failed");

try {
  requireOk(
    Module._dvz_wasm_api_set_canvas_format(scene, DVZ_FORMAT_R8G8B8A8_UNORM) === 0,
    "canvas format setup failed",
  );
  const scenarioCount = Module._dvz_wasm_api_scenario_count();
  let scenarioIndex = -1;
  for (let i = 0; i < scenarioCount; i++) {
    if (Module.UTF8ToString(Module._dvz_wasm_api_scenario_id(i)) === "features_picking") {
      scenarioIndex = i;
      break;
    }
  }
  requireOk(scenarioIndex >= 0, "missing picking scenario");
  requireOk(Module._dvz_wasm_api_scenario_create(scene, scenarioIndex) === 0, "picking scenario creation failed");
  const figure = Module._dvz_wasm_api_scenario_figure(scene);
  requireOk(figure !== 0, "point scenario has no figure");
  requireOk(Module._dvz_wasm_api_query_observed_count(scene) === 0, "new scene has an old observation");
  requireOk(
    Module._dvz_wasm_api_query_observed_words(scene, 0, 29) === 0,
    "NULL observation output should write nothing",
  );

  requireOk(Module._dvz_wasm_api_emit_packets(scene, figure) === 0, "initial packet emit failed");
  const initialResourceVersion = Module._dvz_wasm_api_resource_version(scene);
  const initialFrameIndex = Module._dvz_wasm_api_frame_index(scene);
  requireOk(initialResourceVersion > 0, "initial packet emit did not set resource version");
  requireOk(initialFrameIndex > 0, "initial packet emit did not set frame index");
  requireOk(
    Module._dvz_wasm_api_scenario_pointer(
      scene, DVZ_POINTER_EVENT_MOVE, 32, 32, DVZ_POINTER_BUTTON_LEFT, 0, 1, 400) === 0,
    "query pointer event failed",
  );
  requireOk(Module._dvz_wasm_api_scenario_post_frame(scene) === 0, "post-frame query hook failed");
  requireOk(Module._dvz_wasm_api_query_pending_count(scene) === 1, "expected one pending query");

  requireOk(Module._dvz_wasm_api_emit_query_packets(scene, figure) === 0, "query packet emit failed");
  requireOk(Module._dvz_wasm_api_packet_status(scene) === 0, "query packet status failed");
  requireOk(Module._dvz_wasm_api_query_active(scene) === 1, "query did not remain active");
  requireOk(Module._dvz_wasm_api_query_readback_size(scene) === 4, "unexpected readback size");
  requireOk(Module._dvz_wasm_api_diagnostic_count(scene) === 0, "unexpected query diagnostics");
  const queryResourceVersion = Module._dvz_wasm_api_resource_version(scene);
  const queryFrameIndex = Module._dvz_wasm_api_frame_index(scene);
  requireOk(queryResourceVersion > initialResourceVersion, "query packet resource version did not advance");
  requireOk(queryFrameIndex > initialFrameIndex, "query packet frame index did not advance");

  const setup = packet(scene, DVZ_DRP2_PACKET_SETUP);
  const frame = packet(scene, DVZ_DRP2_PACKET_FRAME);
  const querySetupSize = packetSize(scene, DVZ_DRP2_PACKET_SETUP);
  const queryUpdateSize = packetSize(scene, DVZ_DRP2_PACKET_UPDATE);
  const queryFrameSize = packetSize(scene, DVZ_DRP2_PACKET_FRAME);
  requireOk(setup.resource_version === queryResourceVersion, "query setup resource counter mismatch");
  requireOk(frame.resource_version === queryResourceVersion, "query frame resource counter mismatch");
  requireOk(setup.frame_index === queryFrameIndex, "query setup frame counter mismatch");
  requireOk(frame.frame_index === queryFrameIndex, "query frame counter mismatch");
  requireOk(
    setup.commands.some((command) => command.cmd === "CreateTexture" && command.format === "r32uint"),
    "query setup packet did not create an r32uint target",
  );
  const pipeline = setup.commands.find((command) => command.cmd === "CreateRenderPipeline");
  requireOk(pipeline !== undefined, "query setup packet did not create a render pipeline");
  const idAttribute = (pipeline.vertex_buffers ?? [])
    .flatMap((buffer) => buffer.attributes ?? [])
    .find((attribute) => attribute.shader_location === 1);
  requireOk(
    idAttribute?.format === "uint32x2",
    "point query pipeline does not expose its explicit integer identity attribute",
  );
  requireOk(
    frame.commands.some((command) => command.cmd === "CopyTextureToBuffer"),
    "query frame packet did not copy the query target to a buffer",
  );
  const submit = frame.commands.find(
    (command) => command.cmd === "QueueSubmit" && Array.isArray(command.readbacks),
  );
  requireOk(submit !== undefined, "query frame packet did not request a readback");
  requireOk(submit.readbacks[0]?.size === 4, "query readback size was not 4 bytes");
  assertPacketsReleased(scene, "query frame artifact", queryResourceVersion, queryFrameIndex);
  requireOk(Module._dvz_wasm_api_query_active(scene) === 1, "query release cleared active query");
  requireOk(Module._dvz_wasm_api_query_readback_size(scene) === 4, "query release cleared readback state");

  requireOk(Module._dvz_wasm_api_emit_packets(scene, figure) === 0, "normal packet emit after query failed");
  const renderFrame = packet(scene, DVZ_DRP2_PACKET_FRAME);
  requireOk(
    renderFrame.frame_index === Module._dvz_wasm_api_frame_index(scene),
    "normal packet view returned stale query packet bytes",
  );
  requireOk(renderFrame.frame_index > queryFrameIndex, "normal packet frame did not advance after query");
  requireOk(Module._dvz_wasm_api_query_active(scene) === 1, "normal packet emit cleared active query");

  requireOk(
    Module._dvz_wasm_api_resize(scene, figure, 272, 256, 272, 256, 1, 1) === 0,
    "query snapshot resize failed",
  );
  const staleBytes = Module._malloc(4);
  try {
    Module.HEAPU32[staleBytes / 4] = 1;
    requireOk(Module._dvz_wasm_api_query_resolve(scene, staleBytes, 4) === 0, "stale query delivery failed");
  } finally {
    Module._free(staleBytes);
  }
  requireOk(Module._dvz_wasm_api_query_active(scene) === 0, "stale query retained active readback");
  requireOk(
    Module._dvz_wasm_api_query_observed_count(scene) === 0,
    "revision-dropped readback should not become an observed delivery",
  );
  requireOk(Module._dvz_wasm_api_scenario_post_frame(scene) === 0, "stale query post-frame failed");
  requireOk(Module._dvz_wasm_api_emit_packets(scene, figure) === 0, "post-stale normal packet emit failed");
  const postStaleSetup = packet(scene, DVZ_DRP2_PACKET_SETUP);
  requireOk(
    !postStaleSetup.commands.some((command) => command.cmd === "CreateRenderPipeline" &&
      (command.vertex_buffers ?? []).some((buffer) =>
        (buffer.attributes ?? []).some((attribute) => attribute.shader_location === 5))),
    "stale identity readback created a hover item-state pipeline",
  );

  assertQueryObservation(scenarioIndex);

  console.log(
    `query_packets setup=${querySetupSize} ` +
    `update=${queryUpdateSize} ` +
    `frame=${queryFrameSize}`,
  );
} catch (error) {
  const count = Module._dvz_wasm_api_diagnostic_count(scene);
  for (let i = 0; i < count; i++) console.error(`diagnostic[${i}]=${diagnostic(scene, i)}`);
  throw error;
} finally {
  Module._dvz_wasm_api_scene_destroy(scene);
}
