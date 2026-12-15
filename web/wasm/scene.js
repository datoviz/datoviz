import {
  canvasMetrics,
  Drp2WebGpuRuntime,
  initWebGPU,
  resizeWebGpuCanvas,
} from "../drp2/webgpu.js";
import { WebGpuDeviceController, WebGpuDeviceError } from "../drp2/device.js";
import { mountDataBundles, prepareDataBundles } from "./data_loader.js";
import {
  DVZ_SCENE_CALLS_PACKET_BUILD,
  applySceneCallBytes,
  checkSceneCallsPacketDigest,
  checkSceneCallsRuntime,
  hasSceneCallsApi,
  pollSceneCallBytes,
  sceneCallsFigureId,
  sceneCallsFraming,
  sceneCallsLogicalSize,
  sceneCallsPresentation,
} from "./scene_calls.js";
import { NetworkProgress, validateWasmAssetManifest, withTrackedFetch } from "./network.js";

const DVZ_FORMAT_R16G16B16A16_SFLOAT = 97;
const DVZ_DIM_X = 0;
const DVZ_DIM_Y = 1;
const DVZ_DIM_MASK_XY = 3;
const DVZ_DIM_MASK_XYZ = 7;
const DVZ_CONTROLLER_TYPE_PANZOOM = 1;
const DVZ_CONTROLLER_TYPE_ARCBALL = 2;
const DVZ_CONTROLLER_TYPE_TURNTABLE = 4;
const DVZ_POINTER_EVENT_RELEASE = 0;
const DVZ_POINTER_EVENT_PRESS = 1;
const DVZ_POINTER_EVENT_MOVE = 2;
const DVZ_POINTER_EVENT_CLICK = 3;
const DVZ_POINTER_CLICK_MAX_DISTANCE_PX = 4;
const DVZ_POINTER_BUTTON_NONE = 0;
const DVZ_POINTER_BUTTON_LEFT = 1;
const DVZ_POINTER_BUTTON_MIDDLE = 2;
const DVZ_POINTER_BUTTON_RIGHT = 3;
const DVZ_MATERIAL_MODEL_UNLIT = 0;
const DVZ_MATERIAL_MODEL_PHONG = 1;
const DVZ_MATERIAL_MODEL_STANDARD = 2;
const DVZ_LIGHT_AMBIENT = 0;
const DVZ_LIGHT_DIRECTIONAL = 1;
const DVZ_SEGMENT_CAP_NONE = 0;
const DVZ_SEGMENT_CAP_ROUND = 1;
const DVZ_SEGMENT_CAP_TRIANGLE_IN = 2;
const DVZ_SEGMENT_CAP_TRIANGLE_OUT = 3;
const DVZ_SEGMENT_CAP_SQUARE = 4;
const DVZ_SEGMENT_CAP_BUTT = 5;
const DVZ_PATH_JOIN_MITER = 0;
const DVZ_PATH_JOIN_ROUND = 1;
const DVZ_PATH_JOIN_BEVEL = 2;
const DVZ_SCENE_BUFFER_USAGE_VERTEX = 1;
const DVZ_SCENE_BUFFER_USAGE_INDEX = 2;
const DVZ_SCENE_BUFFER_USAGE_UNIFORM = 4;
const DVZ_SCENE_BUFFER_USAGE_STORAGE = 8;

const DVZ_TEXT_ATLAS_REPORT_WORDS = 5;

// Figure color pipelines, matching DvzColorPipeline.
export const DvzWasmColorPipeline = Object.freeze({
  linearSrgb: 0,
  legacySrgbBlend: 1,
});

// Text atlas producers compiled into the WASM module (dvz_wasm_api_text_features bits).
export const DvzWasmTextFeature = Object.freeze({
  stbSdf: 1 << 0,
  embeddedMsdfAscii: 1 << 1,
  runtimeMsdf: 1 << 2,
  freetypeBitmap: 1 << 3,
});

// Text atlas backends, matching DvzTextAtlasBackend.
export const DvzWasmTextAtlasBackend = Object.freeze({
  0: "builtin_bitmap",
  1: "freetype_bitmap",
  2: "stb_sdf",
  3: "msdf",
});

function colorPipelineCode(value) {
  if (value === undefined || value === null || value === "linear" || value === "linear_srgb") {
    return DvzWasmColorPipeline.linearSrgb;
  }
  if (value === "legacy" || value === "legacy_srgb_blend") {
    return DvzWasmColorPipeline.legacySrgbBlend;
  }
  if (value === DvzWasmColorPipeline.linearSrgb || value === DvzWasmColorPipeline.legacySrgbBlend) {
    return value;
  }
  throw new Error(`unknown color pipeline ${value}`);
}

export const DvzWasmVisual = Object.freeze({
  point: 1,
  pixel: 2,
  marker: 3,
  segment: 4,
  path: 5,
  image: 6,
  mesh: 7,
  glyph: 8,
  primitive: 9,
  sphere: 10,
  text: 11,
  labels: 12,
});

function requireOk(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function dimCode(dim) {
  switch (dim) {
    case "x":
    case "X":
    case DVZ_DIM_X:
      return DVZ_DIM_X;
    case "y":
    case "Y":
    case DVZ_DIM_Y:
      return DVZ_DIM_Y;
    default:
      throw new Error(`unsupported scene dimension ${dim}`);
  }
}

function positiveInteger(value, fallback) {
  return Number.isFinite(value) && value > 0 ? Math.floor(value) : fallback;
}

function wheelDirectionY(event, canvas) {
  // Browser deltas have pixel, line, or page units; controllers consume wheel steps.
  // Calibrate one step to 100 CSS pixels or 3 lines. These are input policy,
  // not hardware notch detection: preserve fractional trackpad motion unchanged.
  const mode = event.deltaMode;
  const delta = event.deltaY;
  if (mode === 1) return -delta / 3;
  if (mode === 2) return -delta * canvas.getBoundingClientRect().height / 100;
  return -delta / 100;
}

function canvasLogicalSize(canvas) {
  const metrics = canvasMetrics(canvas);
  return {
    width: positiveInteger(metrics.cssWidth, canvas.width),
    height: positiveInteger(metrics.cssHeight, canvas.height),
  };
}

function requestedLogicalSize(canvas, options = {}) {
  const fallback = canvasLogicalSize(canvas);
  return {
    width: positiveInteger(options.logicalWidth, fallback.width),
    height: positiveInteger(options.logicalHeight, fallback.height),
  };
}

function browserCapabilityArgs(capabilities = {}) {
  const sampleCounts = Array.isArray(capabilities.supported_sample_counts)
    ? capabilities.supported_sample_counts.filter((value) => Number.isFinite(value) && value > 0)
    : [];
  return {
    maxTextureDimension2d: positiveInteger(capabilities.max_texture_dimension_2d, 4096),
    maxBindGroups: positiveInteger(capabilities.max_bind_groups, 4),
    maxVertexBuffers: positiveInteger(capabilities.max_vertex_buffers, 8),
    maxBufferSize: positiveInteger(capabilities.max_buffer_size, 256 * 1024 * 1024),
    minTextureCopyBytesPerRowAlignment: positiveInteger(
      capabilities.min_texture_copy_bytes_per_row_alignment,
      256,
    ),
    maxSampleCount: Math.max(1, ...sampleCounts),
    supportsColorBlending: capabilities.supports_color_blending !== false,
    maxColorAttachments: positiveInteger(capabilities.max_color_attachments, 1),
    supportsFloatRenderTargets: Array.isArray(capabilities.supported_texture_formats) &&
      capabilities.supported_texture_formats.includes("rgba16float") &&
      capabilities.supported_texture_formats.includes("r16float"),
  };
}

function materialModelCode(model) {
  switch (model) {
    case "unlit":
    case DVZ_MATERIAL_MODEL_UNLIT:
      return DVZ_MATERIAL_MODEL_UNLIT;
    case "phong":
    case undefined:
    case DVZ_MATERIAL_MODEL_PHONG:
      return DVZ_MATERIAL_MODEL_PHONG;
    case "standard":
    case DVZ_MATERIAL_MODEL_STANDARD:
      return DVZ_MATERIAL_MODEL_STANDARD;
    default:
      throw new Error(`unsupported material model ${model}`);
  }
}

function lightTypeCode(type) {
  switch (type) {
    case "ambient":
    case DVZ_LIGHT_AMBIENT:
      return DVZ_LIGHT_AMBIENT;
    case "directional":
    case undefined:
    case DVZ_LIGHT_DIRECTIONAL:
      return DVZ_LIGHT_DIRECTIONAL;
    default:
      throw new Error(`unsupported light type ${type}`);
  }
}

function segmentCapCode(cap) {
  switch (cap) {
    case "none":
    case DVZ_SEGMENT_CAP_NONE:
      return DVZ_SEGMENT_CAP_NONE;
    case "round":
    case undefined:
    case DVZ_SEGMENT_CAP_ROUND:
      return DVZ_SEGMENT_CAP_ROUND;
    case "triangle-in":
    case "triangleIn":
    case DVZ_SEGMENT_CAP_TRIANGLE_IN:
      return DVZ_SEGMENT_CAP_TRIANGLE_IN;
    case "triangle-out":
    case "triangleOut":
    case DVZ_SEGMENT_CAP_TRIANGLE_OUT:
      return DVZ_SEGMENT_CAP_TRIANGLE_OUT;
    case "square":
    case DVZ_SEGMENT_CAP_SQUARE:
      return DVZ_SEGMENT_CAP_SQUARE;
    case "butt":
    case DVZ_SEGMENT_CAP_BUTT:
      return DVZ_SEGMENT_CAP_BUTT;
    default:
      throw new Error(`unsupported segment cap ${cap}`);
  }
}

function pathJoinCode(join) {
  switch (join) {
    case "miter":
    case DVZ_PATH_JOIN_MITER:
      return DVZ_PATH_JOIN_MITER;
    case "round":
    case undefined:
    case DVZ_PATH_JOIN_ROUND:
      return DVZ_PATH_JOIN_ROUND;
    case "bevel":
    case DVZ_PATH_JOIN_BEVEL:
      return DVZ_PATH_JOIN_BEVEL;
    default:
      throw new Error(`unsupported path join ${join}`);
  }
}

function textMarkupCode(markup) {
  if (markup === undefined || markup === null || markup === "plain") return 0;
  if (markup === "mathtext") return 1;
  if (Number.isInteger(markup)) return markup;
  throw new Error(`unknown text markup: ${markup}`);
}

function textRendererCode(renderer) {
  const codes = { auto: 0, small_bitmap: 1, bitmap: 2, msdf: 3, vector_gpu: 4 };
  if (Number.isInteger(renderer)) return renderer;
  requireOk(renderer in codes, `unknown text renderer: ${renderer}`);
  return codes[renderer];
}

// wasm32 layout of the text markup structs, from the module itself.
export function textStyleLayout(Module) {
  const ptr = Module._malloc(10 * 4);
  try {
    const n = Module._dvz_wasm_api_text_style_layout(ptr, 10);
    const w = Array.from(Module.HEAPU32.subarray(ptr >> 2, (ptr >> 2) + n));
    return {
      styleSize: w[0], markupOffset: w[1], reserved0Offset: w[2], styleSizeV0: w[3],
      checkSize: w[4], checkCodeOffset: w[5], checkByteOffsetOffset: w[6], extentSize: w[7],
      extentSizeV0: w[8], extentBoxAscentOffset: w[9],
    };
  } finally {
    Module._free(ptr);
  }
}

// Check one label before drawing it: { supported, code, construct, byteOffset, message }.
export function checkTextMarkup(Module, text, markup = "mathtext") {
  const layout = textStyleLayout(Module);
  const out = Module._malloc(layout.checkSize);
  const textPtr = allocCString(Module, text);
  try {
    Module.HEAPU8.fill(0, out, out + layout.checkSize);
    Module.HEAPU32[out >> 2] = layout.checkSize;
    const status = Module._dvz_wasm_api_text_markup_check(textPtr, textMarkupCode(markup), out);
    requireOk(status === 0 || status === 1, `dvz_wasm_api_text_markup_check failed with ${status}`);
    const codeOffset = layout.checkCodeOffset;
    return {
      supported: status === 0,
      code: Module.UTF8ToString(out + codeOffset, 64),
      construct: Module.UTF8ToString(out + codeOffset + 64, 32),
      byteOffset: Module.HEAPU32[(out + layout.checkByteOffsetOffset) >> 2],
      message: Module.UTF8ToString(out + layout.checkByteOffsetOffset + 4, 128),
    };
  } finally {
    Module._free(textPtr);
    Module._free(out);
  }
}

function sceneBufferUsageCode(usage = "vertex") {
  if (Number.isFinite(usage)) {
    return Math.floor(usage);
  }
  const parts = Array.isArray(usage)
    ? usage
    : String(usage).split(/[|,+\s]+/).filter((part) => part.length > 0);
  let code = 0;
  for (const part of parts) {
    switch (part) {
      case "vertex":
        code |= DVZ_SCENE_BUFFER_USAGE_VERTEX;
        break;
      case "index":
        code |= DVZ_SCENE_BUFFER_USAGE_INDEX;
        break;
      case "uniform":
        code |= DVZ_SCENE_BUFFER_USAGE_UNIFORM;
        break;
      case "storage":
        code |= DVZ_SCENE_BUFFER_USAGE_STORAGE;
        break;
      default:
        throw new Error(`unsupported scene buffer usage ${part}`);
    }
  }
  return code;
}

const WASM_MODULE_NAME = "datoviz_wasm_scene.mjs";
const WASM_BINARY_NAME = "datoviz_wasm_scene.wasm";
const WASM_DATA_NAME = "datoviz_wasm_scene.data";

function wasmAssetUrl(name, version = null) {
  const url = new URL(`../../build-wasm-scene/wasm/${name}`, import.meta.url);
  if (version !== null) url.searchParams.set("v", version);
  return url;
}

async function loadWasmAssetManifest(fetchImpl) {
  const url = wasmAssetUrl("datoviz_wasm_scene.assets.json");
  const response = await fetchImpl(url.href, { cache: "no-cache" });
  requireOk(response.ok, `WASM asset manifest fetch failed (${response.status} ${response.statusText})`);
  return validateWasmAssetManifest(await response.json());
}

function registerBundleDownloads(progress, preparedBundles) {
  for (const bundle of preparedBundles) {
    for (const artifact of bundle.manifest.artifacts) {
      progress.expect(
        `bundle:${bundle.id}:${artifact.path}`,
        artifact.byte_size ?? artifact.bytes,
      );
    }
  }
}

async function loadDatovizWasmModule(options = {}) {
  const fetchImpl = options.fetchImpl ?? globalThis.fetch;
  requireOk(typeof fetchImpl === "function", "fetch is unavailable for the WASM runtime");
  const [assetManifest, preparedBundles] = await Promise.all([
    loadWasmAssetManifest(fetchImpl),
    prepareDataBundles(options.dataBundles ?? [], { fetchImpl }),
  ]);
  const progress = new NetworkProgress(options.networkProgress);
  for (const name of [WASM_MODULE_NAME, WASM_BINARY_NAME, WASM_DATA_NAME]) {
    progress.expect(`runtime:${name}`, assetManifest.artifacts[name].bytes);
  }
  registerBundleDownloads(progress, preparedBundles);
  progress.emit();

  const moduleUrl = wasmAssetUrl(WASM_MODULE_NAME, assetManifest.version);
  const wasmUrl = wasmAssetUrl(WASM_BINARY_NAME, assetManifest.version);
  const dataUrl = wasmAssetUrl(WASM_DATA_NAME, assetManifest.version);
  const { default: createDatovizWasm } = await import(moduleUrl.href);
  progress.complete(`runtime:${WASM_MODULE_NAME}`);
  const targets = new Map([
    [wasmUrl.href, `runtime:${WASM_BINARY_NAME}`],
    [dataUrl.href, `runtime:${WASM_DATA_NAME}`],
  ]);
  const Module = await withTrackedFetch(fetchImpl, targets, progress, async () => {
    return await createDatovizWasm({
      locateFile(path) {
        return wasmAssetUrl(path, assetManifest.version).href;
      },
    });
  });
  await mountDataBundles(Module, options.dataBundles ?? [], {
    fetchImpl,
    prepared: preparedBundles,
    progress,
  });
  progress.finish();
  requireOk(
    typeof Module._malloc === "function" && typeof Module._free === "function",
    "WASM module is stale or missing malloc/free exports; rebuild and redeploy the WebGPU assets",
  );
  return Module;
}

function allocArray(Module, typedArray) {
  const ptr = Module._malloc(typedArray.byteLength);
  requireOk(ptr !== 0, "WASM allocation failed");
  Module.HEAPU8.set(new Uint8Array(typedArray.buffer, typedArray.byteOffset, typedArray.byteLength), ptr);
  return ptr;
}

function allocCString(Module, text) {
  const bytes = new TextEncoder().encode(`${text}\0`);
  const ptr = Module._malloc(bytes.byteLength);
  requireOk(ptr !== 0, "WASM allocation failed");
  Module.HEAPU8.set(bytes, ptr);
  return ptr;
}

function allocCStringArray(Module, values) {
  requireOk(values.length > 0, "WASM string array must not be empty");
  const stringPtrs = values.map((value) => allocCString(Module, value));
  const arrayPtr = Module._malloc(stringPtrs.length * 4);
  if (arrayPtr === 0) {
    for (const ptr of stringPtrs) {
      Module._free(ptr);
    }
    throw new Error("WASM allocation failed");
  }
  Module.HEAPU32.set(stringPtrs, arrayPtr / 4);
  return { arrayPtr, stringPtrs };
}

function diagnosticMessage(Module, scene, prefix) {
  const count = Module._dvz_wasm_api_diagnostic_count(scene);
  const messages = [];
  for (let i = 0; i < count; i++) {
    const ptr = Module._dvz_wasm_api_diagnostic(scene, i);
    messages.push(ptr !== 0 ? Module.UTF8ToString(ptr) : "<null diagnostic>");
  }
  return `${prefix}${messages.length > 0 ? `: ${messages.join("; ")}` : ""}`;
}

function decodeBase64(data) {
  const binary = atob(data);
  const bytes = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) {
    bytes[i] = binary.charCodeAt(i);
  }
  return bytes;
}

function hasPacketApi(Module) {
  return (
    typeof Module._dvz_wasm_api_emit_packets === "function" &&
    typeof Module._dvz_wasm_api_packet_ptr === "function" &&
    typeof Module._dvz_wasm_api_packet_size === "function" &&
    typeof Module._dvz_wasm_api_packet_arena_ptr === "function" &&
    typeof Module._dvz_wasm_api_packet_arena_size === "function" &&
    typeof Module._dvz_wasm_api_packet_status === "function" &&
    typeof Module._dvz_wasm_api_release_packets === "function"
  );
}

function frameArtifactPacketSet(setup, update, frame, resourceVersion, frameIndex) {
  return {
    setup,
    update,
    frame,
    resource_version: resourceVersion,
    frame_index: frameIndex,
    source: "wasm_frame_artifact",
    artifact_resource_version: resourceVersion,
    artifact_frame_index: frameIndex,
    artifact_spans_copied: true,
    artifact_released: false,
  };
}

export class DatovizWasmScene {
  static async create(canvas, options = {}) {
    // Validate options before anything is allocated.
    if (options.colorPipeline !== undefined) {
      colorPipelineCode(options.colorPipeline);
    }
    const Module = await loadDatovizWasmModule(options);

    const gpu = options.gpu ?? await initWebGPU(canvas, {
      alphaMode: options.transparentOutput === true ? "premultiplied" : "opaque",
    });
    resizeWebGpuCanvas(canvas, gpu.device, gpu.context, gpu.format, null, {
      alphaMode: options.transparentOutput === true ? "premultiplied" : "opaque",
    });
    const logical = requestedLogicalSize(canvas, options);
    const scene = Module._dvz_wasm_api_scene(logical.width, logical.height);
    requireOk(scene !== 0, "dvz_wasm_api_scene failed");
    let wrapper = null;
    try {
      if (options.transparentOutput === true) {
        requireOk(typeof Module._dvz_wasm_api_set_transparent_output === "function",
          "WASM module lacks transparent output support; rebuild the runtime");
        requireOk(Module._dvz_wasm_api_set_transparent_output(scene, 1) === 0,
          diagnosticMessage(Module, scene, "scene rejected transparent output"));
      }
      const formatStatus = Module._dvz_wasm_api_set_canvas_format(
        scene, DVZ_FORMAT_R16G16B16A16_SFLOAT);
      if (formatStatus !== 0) {
        throw new Error(diagnosticMessage(Module, scene, "scene rejected linear browser presentation format"));
      }
      const caps = browserCapabilityArgs(gpu.capabilities);
      const capsStatus = Module._dvz_wasm_api_set_capabilities(
        scene,
        caps.maxTextureDimension2d,
        caps.maxBindGroups,
        caps.maxVertexBuffers,
        caps.maxBufferSize,
        caps.minTextureCopyBytesPerRowAlignment,
        caps.maxSampleCount,
        caps.supportsColorBlending ? 1 : 0,
        caps.maxColorAttachments,
        caps.supportsFloatRenderTargets ? 1 : 0,
      );
      if (capsStatus !== 0) {
        throw new Error(diagnosticMessage(Module, scene, "scene rejected browser capabilities"));
      }
      // A scene-call player gets its figure from the applied build packet.
      const figure = options.sceneCalls === true
        ? 0 : Module._dvz_wasm_api_figure(scene, logical.width, logical.height);
      if (figure === 0 && options.sceneCalls !== true) {
        throw new Error(diagnosticMessage(Module, scene, "dvz_wasm_api_figure failed"));
      }
      wrapper = new DatovizWasmScene(Module, gpu, canvas, scene, figure, logical, options);
      if (options.colorPipeline !== undefined) {
        wrapper.setColorPipeline(options.colorPipeline);
      }
    } catch (error) {
      // Release the scene on any failure after it was allocated.
      if (wrapper !== null) {
        wrapper.destroy();
      } else {
        Module._dvz_wasm_api_scene_destroy(scene);
      }
      throw error;
    }
    return wrapper;
  }

  // Create a player for a scene-call build packet (stage 1). The packet SessionInfo logical size
  // and recorded device scale set the backing store and the input mapping; the display device
  // pixel ratio does not. options.logicalWidth/logicalHeight, when given, must equal the recorded
  // size, and options.colorPipeline is refused because the packet records the color pipeline.
  static async createFromSceneCalls(canvas, packet, arena, options = {}) {
    const size = sceneCallsLogicalSize(packet);
    for (const [key, recorded] of [["logicalWidth", size.width], ["logicalHeight", size.height]]) {
      if (options[key] !== undefined && options[key] !== recorded) {
        throw new Error(
          `options.${key}=${options[key]} conflicts with the recorded SessionInfo size ` +
          `${size.width}x${size.height}; scene-call replay cannot resize a recorded scene`);
      }
    }
    if (options.colorPipeline !== undefined) {
      throw new Error(
        "options.colorPipeline conflicts with the recorded scene; the build packet sets the " +
        "figure color pipeline (dvz_figure_set_color_pipeline)");
    }
    // Reject a malformed presentation before any GPU or WASM allocation.
    sceneCallsPresentation(packet, options.figureId ?? sceneCallsFigureId(packet));
    const wrapper = await DatovizWasmScene.create(canvas, {
      ...options,
      logicalWidth: size.width,
      logicalHeight: size.height,
      sceneCalls: true,
    });
    try {
      wrapper.applySceneCalls(packet, arena);
      wrapper.sceneCallsFigure(options.figureId ?? sceneCallsFigureId(packet));
    } catch (error) {
      wrapper.destroy();
      throw error;
    }
    return wrapper;
  }

  static async createScenario(canvas, scenarioId, options = {}) {
    const Module = await loadDatovizWasmModule(options);
    requireOk(
      typeof Module._dvz_wasm_api_scenario_count === "function" &&
        typeof Module._dvz_wasm_api_scenario_create === "function" &&
        typeof Module._dvz_wasm_api_scenario_figure === "function" &&
        typeof Module._dvz_wasm_api_scenario_frame === "function" &&
        typeof Module._dvz_wasm_api_scenario_post_frame === "function" &&
        typeof Module._dvz_wasm_api_scenario_pointer === "function" &&
        typeof Module._dvz_wasm_api_scenario_wheel === "function",
      "WASM module is stale or missing scenario exports; rebuild and redeploy the WebGPU assets",
    );
    if (options.presentationVersion) {
      const versionPtr = Module._dvz_wasm_api_scenario_profile_version?.();
      const version = versionPtr ? Module.UTF8ToString(versionPtr) : null;
      requireOk(version === options.presentationVersion,
        "WASM presentation profiles are stale; rebuild and redeploy the matching runtime and browser assets");
    }

    const gpu = options.gpu ?? await initWebGPU(canvas, {
      alphaMode: options.transparentOutput === true ? "premultiplied" : "opaque",
    });
    resizeWebGpuCanvas(canvas, gpu.device, gpu.context, gpu.format, null, {
      alphaMode: options.transparentOutput === true ? "premultiplied" : "opaque",
    });
    const logical = requestedLogicalSize(canvas, options);
    const scene = Module._dvz_wasm_api_scene(logical.width, logical.height);
    requireOk(scene !== 0, "dvz_wasm_api_scene failed");
    if (options.transparentOutput === true) {
      requireOk(typeof Module._dvz_wasm_api_set_transparent_output === "function",
        "WASM module lacks transparent output support; rebuild the runtime");
      requireOk(Module._dvz_wasm_api_set_transparent_output(scene, 1) === 0,
        diagnosticMessage(Module, scene, "scene rejected transparent output"));
    }
    const formatStatus = Module._dvz_wasm_api_set_canvas_format(
      scene, DVZ_FORMAT_R16G16B16A16_SFLOAT);
    if (formatStatus !== 0) {
      throw new Error(diagnosticMessage(Module, scene, "scene rejected linear browser presentation format"));
    }
    const caps = browserCapabilityArgs(gpu.capabilities);
    const capsStatus = Module._dvz_wasm_api_set_capabilities(
      scene,
      caps.maxTextureDimension2d,
      caps.maxBindGroups,
      caps.maxVertexBuffers,
      caps.maxBufferSize,
      caps.minTextureCopyBytesPerRowAlignment,
      caps.maxSampleCount,
      caps.supportsColorBlending ? 1 : 0,
      caps.maxColorAttachments,
      caps.supportsFloatRenderTargets ? 1 : 0,
    );
    if (capsStatus !== 0) {
      throw new Error(diagnosticMessage(Module, scene, "scene rejected browser capabilities"));
    }

    const count = Module._dvz_wasm_api_scenario_count();
    let index = -1;
    for (let i = 0; i < count; i++) {
      const ptr = Module._dvz_wasm_api_scenario_id(i);
      const id = ptr !== 0 ? Module.UTF8ToString(ptr) : "";
      if (id === scenarioId) {
        index = i;
        break;
      }
    }
    requireOk(index >= 0, `unknown WASM scenario ${scenarioId}`);
    const status = Module._dvz_wasm_api_scenario_create(scene, index);
    if (status !== 0) {
      throw new Error(diagnosticMessage(Module, scene, `dvz_wasm_api_scenario_create failed with ${status}`));
    }
    const figure = Module._dvz_wasm_api_scenario_figure(scene);
    if (figure === 0) {
      throw new Error(diagnosticMessage(Module, scene, "dvz_wasm_api_scenario_figure failed"));
    }
    const wrapper = new DatovizWasmScene(Module, gpu, canvas, scene, figure, logical, options);
    wrapper.scenario = {
      id: scenarioId,
      index,
      fps: Module._dvz_wasm_api_scenario_fps?.(index) ?? 60,
      presentationProfile: options.presentationProfile ?? null,
    };
    wrapper.resize();
    return wrapper;
  }

  constructor(Module, gpu, canvas, scene, figure, logicalSize = null, options = {}) {
    this.transparentOutput = options.transparentOutput === true;
    this.Module = Module;
    this.gpu = gpu;
    this.canvas = canvas;
    this.scene = scene;
    this.figure = figure;
    this.logicalSize = logicalSize;
    this.runtime = null;
    this.scenario = null;
    this.sceneCalls = options.sceneCalls === true;
    this._cleanup = [];
    this._runtimeExecution = Promise.resolve();
    this._lastResize = null;
    // Recorded presentation of the selected scene-call figure (see sceneCallsPresentation).
    this._sceneCallsPacket = null;
    this._sceneCallsPresentation = null;
  }

  destroy() {
    for (const cleanup of this._cleanup.splice(0).reverse()) {
      cleanup();
    }
    if (this.runtime !== null) {
      this.runtime.destroy();
    }
    this.runtime = null;
    this.figure = 0;
    if (this.scene !== 0) {
      this.Module._dvz_wasm_api_scene_destroy(this.scene);
      this.scene = 0;
    }
  }

  setColorPipeline(pipeline) {
    this._requireAlive();
    requireOk(typeof this.Module._dvz_wasm_api_figure_set_color_pipeline === "function",
      "WASM module lacks color pipeline support; rebuild the runtime");
    this._requireStatus(
      this.Module._dvz_wasm_api_figure_set_color_pipeline(
        this.scene, this.figure, colorPipelineCode(pipeline)),
      "dvz_wasm_api_figure_set_color_pipeline failed",
    );
  }

  // Apply one scene-call packet; returns the figure handle once a figure is selected.
  applySceneCalls(packet, arena = new Uint8Array()) {
    this._requireAlive();
    requireOk(hasSceneCallsApi(this.Module), "WASM module lacks scene-call exports; rebuild the runtime");
    // The module and this page must come from the same schema; check once per wrapper.
    this._sceneCallsInfo ??= checkSceneCallsRuntime(this.Module);
    if (sceneCallsFraming(packet).header.kind === DVZ_SCENE_CALLS_PACKET_BUILD) {
      checkSceneCallsPacketDigest(this._sceneCallsInfo, packet);
    }
    const isBuild = sceneCallsFraming(packet).header.kind === DVZ_SCENE_CALLS_PACKET_BUILD;
    const status = applySceneCallBytes(this.Module, this.scene, packet, arena);
    if (status !== 0) {
      const kind = status === -2 ? "diverged" : "rejected";
      throw new Error(this._diagnosticMessage(`scene-call packet ${kind}`));
    }
    // Keep the build packet: it carries the recorded presentation of every figure it creates.
    if (isBuild) this._sceneCallsPacket = packet;
    return this.figure;
  }

  // Schema the WASM module was built with (digest, groups, Datoviz version), checked against the page.
  sceneCallsInfo() {
    this._requireAlive();
    this._sceneCallsInfo ??= checkSceneCallsRuntime(this.Module);
    return this._sceneCallsInfo;
  }

  // Select the figure to present and apply its recorded presentation: logical size from
  // SessionInfo, backing store = logical size x recorded device scale.
  sceneCallsFigure(objectId) {
    this._requireAlive();
    requireOk(this._sceneCallsPacket !== null, "apply a scene-call build packet before selecting a figure");
    const maxDimension = browserCapabilityArgs(this.gpu.capabilities).maxTextureDimension2d || Infinity;
    const presentation = sceneCallsPresentation(this._sceneCallsPacket, objectId, maxDimension);
    const figure = this.Module._dvz_wasm_api_scene_calls_figure(this.scene, objectId);
    if (figure === 0) {
      throw new Error(this._diagnosticMessage(`no scene-call figure with id ${objectId}`));
    }
    this.figure = figure;
    this._sceneCallsPresentation = presentation;
    this.logicalSize = { width: presentation.logicalWidth, height: presentation.logicalHeight };
    this._lastResize = null;
    this.resize();
    return figure;
  }

  // Backing-store metrics for the current presentation. Scene-call replay uses the recorded
  // device scale; other scenes follow the display (CSS size x devicePixelRatio).
  _presentationMetrics() {
    const logical = this.logicalSize ?? canvasLogicalSize(this.canvas);
    const metrics = canvasMetrics(this.canvas, logical);
    const p = this._sceneCallsPresentation;
    if (!this.sceneCalls || p === null) return metrics;
    return {
      ...metrics,
      logicalWidth: p.logicalWidth,
      logicalHeight: p.logicalHeight,
      framebufferWidth: p.framebufferWidth,
      framebufferHeight: p.framebufferHeight,
      scaleX: p.deviceScale,
      scaleY: p.deviceScale,
    };
  }

  // Return the view packet (visible domains changed by gestures) since the last poll, or null.
  pollSceneCallsView() {
    this._requireAlive();
    return pollSceneCallBytes(this.Module, this.scene);
  }

  textFeatures() {
    const mask = this.Module._dvz_wasm_api_text_features?.() ?? DvzWasmTextFeature.stbSdf;
    return {
      mask,
      stbSdf: (mask & DvzWasmTextFeature.stbSdf) !== 0,
      embeddedMsdfAscii: (mask & DvzWasmTextFeature.embeddedMsdfAscii) !== 0,
      runtimeMsdf: (mask & DvzWasmTextFeature.runtimeMsdf) !== 0,
      freetypeBitmap: (mask & DvzWasmTextFeature.freetypeBitmap) !== 0,
    };
  }

  textAtlases() {
    this._requireAlive();
    requireOk(typeof this.Module._dvz_wasm_api_text_atlases === "function",
      "WASM module lacks text atlas reporting; rebuild the runtime");
    const count = this.Module._dvz_wasm_api_text_atlases(this.scene, 0, 0);
    this._requireStatus(count < 0 ? count : 0, "dvz_wasm_api_text_atlases failed");
    if (count === 0) return [];
    const bytes = count * DVZ_TEXT_ATLAS_REPORT_WORDS * Uint32Array.BYTES_PER_ELEMENT;
    const pointer = this.Module._malloc(bytes);
    requireOk(pointer !== 0, "Unable to allocate text atlas report");
    try {
      const written = this.Module._dvz_wasm_api_text_atlases(this.scene, pointer, count);
      this._requireStatus(written < 0 ? written : 0, "dvz_wasm_api_text_atlases failed");
      const words = this.Module.HEAPU32.slice(
        pointer / 4, pointer / 4 + Math.min(count, written) * DVZ_TEXT_ATLAS_REPORT_WORDS);
      const atlases = [];
      for (let i = 0; i < words.length; i += DVZ_TEXT_ATLAS_REPORT_WORDS) {
        atlases.push({
          fontSource: words[i],
          requested: DvzWasmTextAtlasBackend[words[i + 1]] ?? words[i + 1],
          realized: DvzWasmTextAtlasBackend[words[i + 2]] ?? words[i + 2],
          emPx: words[i + 3] / 1000,
          glyphCount: words[i + 4],
        });
      }
      return atlases;
    } finally {
      this.Module._free(pointer);
    }
  }

  panelFull() {
    this._requireAlive();
    const panel = this.Module._dvz_wasm_api_panel_full(this.figure);
    return this._requireHandle(panel, "dvz_wasm_api_panel_full failed");
  }

  light(options = {}) {
    this._requireAlive();
    const color = options.color ?? [1, 1, 1];
    const direction = options.direction ?? [-0.45, 0.35, 0.82];
    const light = this.Module._dvz_wasm_api_light(
      this.scene,
      lightTypeCode(options.type),
      color[0] ?? 1,
      color[1] ?? 1,
      color[2] ?? 1,
      options.intensity ?? (options.type === "ambient" ? 0.15 : 1),
      direction[0] ?? -0.45,
      direction[1] ?? 0.35,
      direction[2] ?? 0.82,
    );
    return this._requireHandle(light, "dvz_wasm_api_light failed");
  }

  setPanelLights(panel, lights) {
    this._requireAlive();
    requireOk(Array.isArray(lights) && lights.length > 0, "panel lights must be a nonempty array");
    const handles = new Uint32Array(lights);
    const ptr = allocArray(this.Module, handles);
    try {
      this._requireStatus(
        this.Module._dvz_wasm_api_panel_set_lights(panel, ptr, handles.length),
        "dvz_wasm_api_panel_set_lights failed",
      );
    } finally {
      this.Module._free(ptr);
    }
  }

  resetPanelLights(panel) {
    this._requireAlive();
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_reset_lights(panel),
      "dvz_wasm_api_panel_reset_lights failed",
    );
  }

  visual(type, flags = 0) {
    this._requireAlive();
    const visualType = typeof type === "string" ? DvzWasmVisual[type] : type;
    requireOk(visualType !== undefined, `unknown visual type ${type}`);
    const visual = this.Module._dvz_wasm_api_visual(this.scene, visualType, flags);
    this._requireHandle(visual, `dvz_wasm_api_visual(${type}) failed`);
    return new DatovizWasmVisualHandle(this.Module, this.scene, visual);
  }

  buffer(options = {}) {
    this._requireAlive();
    const usage = sceneBufferUsageCode(options.usage ?? "vertex");
    const stride = positiveInteger(options.stride, 0);
    const byteSize = positiveInteger(options.byteSize ?? options.byte_size, 0);
    requireOk(stride > 0, "WASM scene buffer stride must be positive");
    const buffer = this.Module._dvz_wasm_api_buffer(this.scene, usage, stride, byteSize);
    this._requireHandle(buffer, "dvz_wasm_api_buffer failed");
    return new DatovizWasmBufferHandle(this.Module, this.scene, buffer);
  }

  addVisual(panel, visual) {
    this._requireAlive();
    const visualHandle = visual instanceof DatovizWasmVisualHandle ? visual.handle : visual;
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_add_visual(panel, visualHandle),
      "dvz_wasm_api_panel_add_visual failed",
    );
  }

  attachPanzoom(panel) {
    this._requireAlive();
    const controller = this.Module._dvz_wasm_api_controller(this.scene, DVZ_CONTROLLER_TYPE_PANZOOM);
    this._requireHandle(controller, "dvz_wasm_api_controller(panzoom) failed");
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XY),
      "dvz_wasm_api_panel_bind_controller(panzoom) failed",
    );
    return controller;
  }

  attachArcball(panel, options = {}) {
    this._requireAlive();
    const controller = this.Module._dvz_wasm_api_controller(this.scene, DVZ_CONTROLLER_TYPE_ARCBALL);
    this._requireHandle(controller, "dvz_wasm_api_controller(arcball) failed");
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ),
      "dvz_wasm_api_panel_bind_controller(arcball) failed",
    );
    const initial = options.initial ?? [0.45, -0.65, 0.2];
    this._requireStatus(
      this.Module._dvz_wasm_api_arcball_initial(controller, initial[0], initial[1], initial[2]),
      "dvz_wasm_api_arcball_initial failed",
    );
    return controller;
  }

  attachTurntable(panel, options = {}) {
    this._requireAlive();
    let controller;
    if (options.view === undefined) {
      controller = this.Module._dvz_wasm_api_controller(this.scene, DVZ_CONTROLLER_TYPE_TURNTABLE);
    } else {
      const eye = options.view.eye ?? [0, 0, 3];
      const target = options.view.target ?? [0, 0, 0];
      const up = options.view.up ?? [0, 1, 0];
      controller = this.Module._dvz_wasm_api_turntable(
        this.scene, eye[0], eye[1], eye[2], target[0], target[1], target[2], up[0], up[1], up[2]);
    }
    this._requireHandle(controller, "dvz_wasm_api_controller(turntable) failed");
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_bind_controller(panel, controller, DVZ_DIM_MASK_XYZ),
      "dvz_wasm_api_panel_bind_controller(turntable) failed",
    );
    return controller;
  }

  setCamera(panel, options = {}) {
    this._requireAlive();
    const eye = options.eye ?? [0, 0, 3];
    const target = options.target ?? [0, 0, 0];
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_set_camera(
        panel,
        eye[0],
        eye[1],
        eye[2],
        target[0],
        target[1],
        target[2],
        options.fovY ?? Math.PI / 4,
        options.near ?? 0.1,
        options.far ?? 100,
      ),
      "dvz_wasm_api_panel_set_camera failed",
    );
  }

  setPerspectiveBounds(panel, bounds) {
    this._requireAlive();
    const values = [bounds?.left, bounds?.right, bounds?.bottom,
      bounds?.top, bounds?.near, bounds?.far];
    if (!values.every(Number.isFinite)) {
      throw new TypeError("Perspective bounds require six finite numbers");
    }
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_set_perspective_bounds(panel, ...values),
      "dvz_wasm_api_panel_set_perspective_bounds failed",
    );
  }

  getPerspectiveBounds(panel) {
    this._requireAlive();
    const pointer = this.Module._malloc(6 * Float32Array.BYTES_PER_ELEMENT);
    if (!pointer) throw new Error("Unable to allocate perspective bounds output");
    try {
      this._requireStatus(
        this.Module._dvz_wasm_api_panel_get_perspective_bounds(panel, pointer),
        "dvz_wasm_api_panel_get_perspective_bounds failed",
      );
      const values = this.Module.HEAPF32.slice(pointer / 4, pointer / 4 + 6);
      return { left: values[0], right: values[1], bottom: values[2],
        top: values[3], near: values[4], far: values[5] };
    } finally {
      this.Module._free(pointer);
    }
  }

  setDomain(panel, dim, min, max) {
    this._requireAlive();
    this._requireStatus(
      this.Module._dvz_wasm_api_panel_set_domain(panel, dimCode(dim), min, max),
      "dvz_wasm_api_panel_set_domain failed",
    );
  }

  // Measure one label as a text visual draws it: { width, ascent, descent, boxAscent, boxDescent }
  // in logical pixels, or null when the string is refused.
  measureText(text, options = {}) {
    return this.measureTextCheck(text, options).extent;
  }

  // Measure one label and report why it cannot be drawn: { extent, check }. `extent` is as
  // measureText returns it; `check` has { ok, code, construct, byteOffset, message } with the
  // actual fonts (for example text.mathtext.missing_glyph for \circledS).
  measureTextCheck(text, options = {}) {
    this._requireAlive();
    const layout = textStyleLayout(this.Module);
    const textPtr = allocCString(this.Module, text);
    const out = this.Module._malloc(5 * 4);
    const chk = this.Module._malloc(layout.checkSize);
    try {
      this.Module.HEAPU8.fill(0, chk, chk + layout.checkSize);
      this.Module.HEAPU32[chk >> 2] = layout.checkSize;
      const status = this.Module._dvz_wasm_api_text_measure_box(
        this.scene, textPtr, textMarkupCode(options.markup), options.sizePx ?? 0, out, chk);
      requireOk(status === 0 || status === 1, `dvz_wasm_api_text_measure_box failed with ${status}`);
      const codeOffset = layout.checkCodeOffset;
      const check = {
        ok: status === 0,
        code: this.Module.UTF8ToString(chk + codeOffset, 64),
        construct: this.Module.UTF8ToString(chk + codeOffset + 64, 32),
        byteOffset: this.Module.HEAPU32[(chk + layout.checkByteOffsetOffset) >> 2],
        message: this.Module.UTF8ToString(chk + layout.checkByteOffsetOffset + 4, 128),
      };
      if (status === 1) return { extent: null, check };
      const f = this.Module.HEAPF32.subarray(out >> 2, (out >> 2) + 5);
      // ascent/descent: the text's own extent; boxAscent/boxDescent: the line box drawing reserves.
      const extent = { width: f[0], ascent: f[1], descent: f[2], boxAscent: f[3], boxDescent: f[4] };
      return { extent, check };
    } finally {
      this.Module._free(textPtr);
      this.Module._free(out);
      this.Module._free(chk);
    }
  }

  axis(panel, dim) {
    this._requireAlive();
    const axis = this.Module._dvz_wasm_api_panel_axis(panel, dimCode(dim));
    this._requireHandle(axis, "dvz_wasm_api_panel_axis failed");
    return new DatovizWasmAxisHandle(this.Module, this.scene, axis);
  }

  // Reconcile the backing store with the presentation. For scene-call replay this re-asserts the
  // recorded size and scale, so display changes (CSS size, devicePixelRatio) cannot desynchronise
  // the rendered extent from the canvas; the browser scales the canvas to its CSS box instead.
  resize() {
    this._requireAlive();
    if (this.sceneCalls && this._sceneCallsPresentation === null) return false;
    const metrics = this._presentationMetrics();
    const resized = resizeWebGpuCanvas(
      this.canvas, this.gpu.device, this.gpu.context, this.gpu.format, metrics, {
        alphaMode: this.transparentOutput ? "premultiplied" : "opaque",
      });
    const next = {
      logicalWidth: metrics.logicalWidth,
      logicalHeight: metrics.logicalHeight,
      framebufferWidth: metrics.framebufferWidth,
      framebufferHeight: metrics.framebufferHeight,
      scaleX: metrics.scaleX,
      scaleY: metrics.scaleY,
    };
    if (
      !resized &&
      this._lastResize !== null &&
      this._lastResize.logicalWidth === next.logicalWidth &&
      this._lastResize.logicalHeight === next.logicalHeight &&
      this._lastResize.framebufferWidth === next.framebufferWidth &&
      this._lastResize.framebufferHeight === next.framebufferHeight &&
      this._lastResize.scaleX === next.scaleX &&
      this._lastResize.scaleY === next.scaleY
    ) {
      return false;
    }
    this._lastResize = next;
    this._requireStatus(
      this.Module._dvz_wasm_api_resize(
        this.scene,
        this.figure,
        next.logicalWidth,
        next.logicalHeight,
        next.framebufferWidth,
        next.framebufferHeight,
        next.scaleX,
        next.scaleY,
      ),
      "dvz_wasm_api_resize failed",
    );
    return true;
  }

  pointer(type, event) {
    this._requireAlive();
    const point = this._canvasPoint(event);
    this._requireStatus(
      this.Module._dvz_wasm_api_pointer(
        this.scene,
        type,
        point.x,
        point.y,
        this._buttonFromPointerEvent(event),
        this._modifierMask(event),
        point.scale,
        performance.now(),
      ),
      "dvz_wasm_api_pointer failed",
    );
  }

  scenarioPointer(type, event) {
    this._requireAlive();
    requireOk(this.scenario !== null, "WASM scene has no active scenario");
    const point = this._canvasPoint(event);
    this._requireStatus(
      this.Module._dvz_wasm_api_scenario_pointer(
        this.scene,
        type,
        point.x,
        point.y,
        this._buttonFromPointerEvent(event),
        this._modifierMask(event),
        point.scale,
        performance.now(),
      ),
      "dvz_wasm_api_scenario_pointer failed",
    );
  }

  wheel(event) {
    this._requireAlive();
    const point = this._canvasPoint(event);
    this._requireStatus(
      this.Module._dvz_wasm_api_wheel(
        this.scene,
        point.x,
        point.y,
        0,
        wheelDirectionY(event, this.canvas),
        this._modifierMask(event),
        point.scale,
        performance.now(),
      ),
      "dvz_wasm_api_wheel failed",
    );
  }

  scenarioWheel(event) {
    this._requireAlive();
    requireOk(this.scenario !== null, "WASM scene has no active scenario");
    const point = this._canvasPoint(event);
    this._requireStatus(
      this.Module._dvz_wasm_api_scenario_wheel(
        this.scene,
        point.x,
        point.y,
        0,
        wheelDirectionY(event, this.canvas),
        this._modifierMask(event),
        point.scale,
        performance.now(),
      ),
      "dvz_wasm_api_scenario_wheel failed",
    );
  }

  scenarioFrame(timeSeconds, dtSeconds) {
    this._requireAlive();
    requireOk(this.scenario !== null, "WASM scene has no active scenario");
    this._requireStatus(
      this.Module._dvz_wasm_api_scenario_frame(this.scene, timeSeconds, dtSeconds),
      "dvz_wasm_api_scenario_frame failed",
    );
  }

  scenarioPostFrame() {
    this._requireAlive();
    requireOk(this.scenario !== null, "WASM scene has no active scenario");
    this._requireStatus(
      this.Module._dvz_wasm_api_scenario_post_frame(this.scene),
      "dvz_wasm_api_scenario_post_frame failed",
    );
  }

  attachControllerInput(onChange) {
    this._requireAlive();
    let activePointer = null;
    let suppressedClick = null;
    const route = (event, type) => {
      event.preventDefault();
      this.pointer(type, event);
      if (this.scenario !== null) {
        this.scenarioPointer(type, event);
      }
      onChange();
    };
    const onPointerDown = (event) => {
      activePointer = {
        id: event.pointerId,
        x: event.clientX,
        y: event.clientY,
        maxDistanceSquared: 0,
      };
      suppressedClick = null;
      this.canvas.setPointerCapture(event.pointerId);
      route(event, DVZ_POINTER_EVENT_PRESS);
    };
    const updatePointerDistance = (event) => {
      if (activePointer === null || event.pointerId !== activePointer.id) {
        return;
      }
      const dx = event.clientX - activePointer.x;
      const dy = event.clientY - activePointer.y;
      activePointer.maxDistanceSquared = Math.max(
        activePointer.maxDistanceSquared,
        dx * dx + dy * dy,
      );
    };
    const onPointerMove = (event) => {
      updatePointerDistance(event);
      route(event, DVZ_POINTER_EVENT_MOVE);
    };
    const onPointerUp = (event) => {
      updatePointerDistance(event);
      route(event, DVZ_POINTER_EVENT_RELEASE);
      if (activePointer !== null && event.pointerId === activePointer.id) {
        const thresholdSquared = DVZ_POINTER_CLICK_MAX_DISTANCE_PX ** 2;
        if (activePointer.maxDistanceSquared > thresholdSquared) {
          suppressedClick = {
            button: event.button,
            x: event.clientX,
            y: event.clientY,
            expires: performance.now() + 1000,
          };
        }
        activePointer = null;
      }
      if (this.canvas.hasPointerCapture(event.pointerId)) {
        this.canvas.releasePointerCapture(event.pointerId);
      }
    };
    const onPointerCancel = (event) => {
      route(event, DVZ_POINTER_EVENT_RELEASE);
      if (activePointer !== null && event.pointerId === activePointer.id) {
        activePointer = null;
      }
    };
    const onClick = (event) => {
      if (this.scenario === null && !this.sceneCalls) {
        return;
      }
      event.preventDefault();
      if (suppressedClick !== null) {
        const click = suppressedClick;
        suppressedClick = null;
        const dx = event.clientX - click.x;
        const dy = event.clientY - click.y;
        const thresholdSquared = DVZ_POINTER_CLICK_MAX_DISTANCE_PX ** 2;
        if (
          performance.now() <= click.expires &&
          event.button === click.button &&
          dx * dx + dy * dy <= thresholdSquared
        ) {
          return;
        }
      }
      if (this.scenario !== null) {
        this.scenarioPointer(DVZ_POINTER_EVENT_CLICK, event);
      } else {
        // A scene-call figure picks the item under a click (queued by the WASM player).
        this.pointer(DVZ_POINTER_EVENT_CLICK, event);
      }
      onChange();
    };
    const onWheel = (event) => {
      event.preventDefault();
      this.wheel(event);
      if (this.scenario !== null) {
        this.scenarioWheel(event);
      }
      onChange();
    };
    const onContextMenu = (event) => event.preventDefault();
    this.canvas.addEventListener("pointerdown", onPointerDown);
    this.canvas.addEventListener("pointermove", onPointerMove);
    this.canvas.addEventListener("pointerup", onPointerUp);
    this.canvas.addEventListener("pointercancel", onPointerCancel);
    this.canvas.addEventListener("click", onClick);
    this.canvas.addEventListener("wheel", onWheel, { passive: false });
    this.canvas.addEventListener("contextmenu", onContextMenu);
    const detach = () => {
      this.canvas.removeEventListener("pointerdown", onPointerDown);
      this.canvas.removeEventListener("pointermove", onPointerMove);
      this.canvas.removeEventListener("pointerup", onPointerUp);
      this.canvas.removeEventListener("pointercancel", onPointerCancel);
      this.canvas.removeEventListener("click", onClick);
      this.canvas.removeEventListener("wheel", onWheel);
      this.canvas.removeEventListener("contextmenu", onContextMenu);
    };
    this._cleanup.push(detach);
    return detach;
  }

  attachPanzoomInput(onChange) {
    return this.attachControllerInput(onChange);
  }

  attachResizeObserver(onChange) {
    this._requireAlive();
    const observed = this.canvas.parentElement ?? this.canvas;
    let lastWidth = this.canvas.clientWidth;
    let lastHeight = this.canvas.clientHeight;
    let lastPixelRatio = canvasMetrics(this.canvas).pixelRatio;
    const checkForResize = () => {
      const width = this.canvas.clientWidth;
      const height = this.canvas.clientHeight;
      const pixelRatio = canvasMetrics(this.canvas).pixelRatio;
      if (width === lastWidth && height === lastHeight && pixelRatio === lastPixelRatio) {
        return;
      }
      lastWidth = width;
      lastHeight = height;
      lastPixelRatio = pixelRatio;
      onChange();
    };
    const observer = new ResizeObserver(checkForResize);
    observer.observe(observed);
    window.addEventListener("resize", checkForResize);
    const detach = () => {
      observer.disconnect();
      window.removeEventListener("resize", checkForResize);
    };
    this._cleanup.push(detach);
    return detach;
  }

  _canvasPoint(event, framebuffer = false) {
    const rect = this.canvas.getBoundingClientRect();
    const x = event.clientX - rect.left;
    const y = event.clientY - rect.top;
    if (framebuffer) {
      const scaleX = rect.width > 0 ? this.canvas.width / rect.width : 1;
      const scaleY = rect.height > 0 ? this.canvas.height / rect.height : 1;
      return {
        x: x * scaleX,
        y: y * scaleY,
        scale: Math.max(scaleX, scaleY, 1),
      };
    }
    const metrics = this._presentationMetrics();
    const logicalScaleX = rect.width > 0 ? metrics.logicalWidth / rect.width : 1;
    const logicalScaleY = rect.height > 0 ? metrics.logicalHeight / rect.height : 1;
    return {
      x: x * logicalScaleX,
      y: y * logicalScaleY,
      scale: 0.5 * (metrics.scaleX + metrics.scaleY),
    };
  }

  _buttonFromPointerEvent(event) {
    switch (event.button) {
      case 0: return DVZ_POINTER_BUTTON_LEFT;
      case 1: return DVZ_POINTER_BUTTON_MIDDLE;
      case 2: return DVZ_POINTER_BUTTON_RIGHT;
      default:
        if ((event.buttons & 1) !== 0) return DVZ_POINTER_BUTTON_LEFT;
        if ((event.buttons & 4) !== 0) return DVZ_POINTER_BUTTON_MIDDLE;
        if ((event.buttons & 2) !== 0) return DVZ_POINTER_BUTTON_RIGHT;
        return DVZ_POINTER_BUTTON_NONE;
    }
  }

  _modifierMask(event) {
    let mods = 0;
    if (event.shiftKey) mods |= 1;
    if (event.ctrlKey) mods |= 2;
    if (event.altKey) mods |= 4;
    if (event.metaKey) mods |= 8;
    return mods;
  }

  _diagnosticMessage(prefix) {
    return diagnosticMessage(this.Module, this.scene, prefix);
  }

  _queryDiagnosticMessage(prefix) {
    const Module = this.Module;
    const pending = Module._dvz_wasm_api_query_pending_count?.(this.scene) ?? "<missing>";
    const active = Module._dvz_wasm_api_query_active?.(this.scene) ?? "<missing>";
    const readbackSize = Module._dvz_wasm_api_query_readback_size?.(this.scene) ?? "<missing>";
    const packetStatus = Module._dvz_wasm_api_packet_status?.(this.scene) ?? "<missing>";
    return this._diagnosticMessage(
      `${prefix}: pending=${pending} active=${active} readback_size=${readbackSize} packet_status=${packetStatus}`,
    );
  }

  /**
   * Return the delivery snapshot of the last query result the C bridge pushed to the scene queue.
   *
   * The snapshot is the result as polling would have returned it at push time; a later scene
   * change can still make the queued result poll as stale.
   *
   * 64-bit ids are decimal strings; `linkKeySigned` reads the link key as a signed 64-bit id.
   * Returns null when no result has been observed yet.
   */
  observedQueryResult() {
    this._requireAlive();
    const Module = this.Module;
    requireOk(
      typeof Module._dvz_wasm_api_query_observed_words === "function",
      "WASM module is stale or missing query observation exports; rebuild and redeploy the WebGPU assets",
    );
    const capacity = 32;
    const ptr = Module._malloc(capacity * 4);
    requireOk(ptr !== 0, "WASM allocation failed");
    try {
      const count = Module._dvz_wasm_api_query_observed_words(this.scene, ptr, capacity);
      if (count === 0) {
        return null;
      }
      const words = Array.from(Module.HEAPU32.subarray(ptr / 4, ptr / 4 + count));
      requireOk(words[0] === 1 && words[1] === count, `unexpected query observation layout ${words[0]}`);
      const u64 = (index) => (BigInt(words[index + 1]) << 32n) | BigInt(words[index]);
      const result = {
        sequence: words[2],
        status: words[3],
        hit: words[4] !== 0,
        visualFamily: words[5],
        profile: words[6],
        resolvedTarget: words[7],
        linkChannel: words[8],
        requestId: u64(9).toString(),
        freshnessSerial: u64(11).toString(),
        sceneId: u64(13).toString(),
        figureId: u64(15).toString(),
        panelId: u64(17).toString(),
        visualId: u64(19).toString(),
        resolvedId: u64(21).toString(),
        itemId: u64(23).toString(),
        faceId: u64(25).toString(),
        linkKey: u64(27).toString(),
        linkKeySigned: BigInt.asIntN(64, u64(27)).toString(),
      };
      // The supplemental native pair belongs to this delivery, even after navigation.
      // Its DATA channel may be rebased. Source restoration belongs to the adapter.
      if (
        result.hit && result.status === 1 && result.sequence !== 0 &&
        typeof Module._dvz_wasm_api_query_observed_mixed === "function"
      ) {
        const size = Module._dvz_wasm_api_query_observed_mixed(this.scene, result.sequence, ptr, capacity);
        if (size === 8) {
          const view = new DataView(Module.HEAPU32.buffer, ptr, 32);
          const axis = view.getUint32(12, true);
          const x = view.getFloat64(16, true);
          const y = view.getFloat64(24, true);
          if (
            view.getUint32(0, true) === 1 && view.getUint32(4, true) === 8 &&
            view.getUint32(8, true) === result.sequence && (axis === 1 || axis === 2) &&
            Number.isFinite(x) && Number.isFinite(y)
          ) {
            result.nativeVisualCoordinate = [x, y];
            result.plotFractionAxis = axis === 1 ? "x" : "y";
          }
        }
      }
      return result;
    } finally {
      Module._free(ptr);
    }
  }

  /** Return the public id (decimal string) of a visual the scenario registered by name, or null. */
  scenarioVisualId(name) {
    this._requireAlive();
    const Module = this.Module;
    requireOk(
      typeof Module._dvz_wasm_api_scenario_visual_id === "function",
      "WASM module is stale or missing scenario visual id export; rebuild and redeploy the WebGPU assets",
    );
    const namePtr = allocCString(Module, name);
    const out = Module._malloc(8);
    try {
      requireOk(out !== 0, "WASM allocation failed");
      if (Module._dvz_wasm_api_scenario_visual_id(this.scene, namePtr, out) !== 0) {
        return null;
      }
      const words = Module.HEAPU32.subarray(out / 4, out / 4 + 2);
      return ((BigInt(words[1]) << 32n) | BigInt(words[0])).toString();
    } finally {
      if (out !== 0) {
        Module._free(out);
      }
      Module._free(namePtr);
    }
  }

  _requireAlive() {
    requireOk(this.scene !== 0, "WASM scene has been destroyed");
  }

  _requireHandle(handle, label) {
    if (handle === 0) {
      throw new Error(this._diagnosticMessage(label));
    }
    return handle;
  }

  _requireStatus(status, label) {
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`${label} with ${status}`));
    }
  }

  emitDebugJson() {
    this._requireAlive();
    const status = this.Module._dvz_wasm_api_emit(this.scene, this.figure);
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_emit failed with ${status}`));
    }
    const ptr = this.Module._dvz_wasm_api_payload_ptr(this.scene);
    const size = this.Module._dvz_wasm_api_payload_size(this.scene);
    requireOk(ptr !== 0 && size > 0, "WASM scene emitted no payload");
    const json = JSON.parse(new TextDecoder().decode(this.Module.HEAPU8.subarray(ptr, ptr + size)));
    if (typeof this.Module._dvz_wasm_api_release_packets === "function") {
      this._requireStatus(
        this.Module._dvz_wasm_api_release_packets(this.scene),
        "dvz_wasm_api_release_packets failed",
      );
    }
    return json;
  }

  _currentPacketSet() {
    const packetStatus = this.Module._dvz_wasm_api_packet_status(this.scene);
    if (packetStatus !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_packet_status returned ${packetStatus}`));
    }
    const span = (kind) => {
      const packetPtr = this.Module._dvz_wasm_api_packet_ptr(this.scene, kind);
      const packetSize = this.Module._dvz_wasm_api_packet_size(this.scene, kind);
      const arenaPtr = this.Module._dvz_wasm_api_packet_arena_ptr(this.scene, kind);
      const arenaSize = this.Module._dvz_wasm_api_packet_arena_size(this.scene, kind);
      return {
        packet: packetPtr !== 0
          ? this.Module.HEAPU8.subarray(packetPtr, packetPtr + packetSize).slice()
          : new Uint8Array(),
        arena: arenaPtr !== 0
          ? this.Module.HEAPU8.subarray(arenaPtr, arenaPtr + arenaSize).slice()
          : new Uint8Array(),
      };
    };
    const resourceVersion = this.Module._dvz_wasm_api_resource_version?.(this.scene) ?? 0;
    const frameIndex = this.Module._dvz_wasm_api_frame_index?.(this.scene) ?? 0;
    return frameArtifactPacketSet(span(1), span(2), span(3), resourceVersion, frameIndex);
  }

  _releaseCurrentArtifact(packetSet) {
    this._requireStatus(
      this.Module._dvz_wasm_api_release_packets(this.scene),
      "dvz_wasm_api_release_packets failed",
    );
    packetSet.artifact_released = true;
    return packetSet;
  }

  emitPackets() {
    this._requireAlive();
    requireOk(
      hasPacketApi(this.Module),
      "WASM module is stale or missing split packet exports; rebuild and redeploy the WebGPU assets",
    );
    const status = this.Module._dvz_wasm_api_emit_packets(this.scene, this.figure);
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_emit_packets failed with ${status}`));
    }
    const packetSet = this._currentPacketSet();
    return this._releaseCurrentArtifact(packetSet);
  }

  _packetExecutionContext(label, packetSet) {
    return (
      `${label}: packet_resource=${packetSet.resource_version} ` +
      `packet_frame=${packetSet.frame_index} ` +
      `runtime_resource=${this.runtime?.packetResourceVersion ?? "<none>"} ` +
      `runtime_frame=${this.runtime?.packetFrameIndex ?? "<none>"}`
    );
  }

  _queueRuntimeExecution(callback) {
    const execute = this._runtimeExecution.then(callback);
    this._runtimeExecution = execute.catch(() => {});
    return execute;
  }

  async _executePacketSetNow(label, packetSet, options = {}) {
    requireOk(this.runtime !== null, "WASM scene runtime has not been created");
    try {
      return await this.runtime.executePacketSet(packetSet, options);
    } catch (error) {
      const message = error instanceof Error ? error.message : String(error);
      throw new Error(`${message}: ${this._packetExecutionContext(label, packetSet)}`);
    }
  }

  async _executePacketSet(label, packetSet, options = {}) {
    return await this._queueRuntimeExecution(() => this._executePacketSetNow(label, packetSet, options));
  }

  async flushScenarioQueries() {
    this._requireAlive();
    if ((this.scenario === null && !this.sceneCalls) || this.runtime === null) {
      return 0;
    }
    const Module = this.Module;
    if (
      typeof Module._dvz_wasm_api_query_pending_count !== "function" ||
      typeof Module._dvz_wasm_api_emit_query_packets !== "function" ||
      typeof Module._dvz_wasm_api_query_active !== "function" ||
      typeof Module._dvz_wasm_api_query_readback_size !== "function" ||
      typeof Module._dvz_wasm_api_query_resolve !== "function"
    ) {
      throw new Error("WASM module is stale or missing query exports; rebuild and redeploy the WebGPU assets");
    }

    let processed = 0;
    const maxPasses = 8;
    for (let pass = 0; pass < maxPasses; pass++) {
      if (Module._dvz_wasm_api_query_pending_count(this.scene) === 0) {
        return processed;
      }
      const status = Module._dvz_wasm_api_emit_query_packets(this.scene, this.figure);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_emit_query_packets failed with ${status}`));
      }
      if (Module._dvz_wasm_api_query_active(this.scene) === 0) {
        if ((Module._dvz_wasm_api_diagnostic_count?.(this.scene) ?? 0) > 0) {
          throw new Error(this._queryDiagnosticMessage("WASM query setup completed without readback"));
        }
        processed++;
        continue;
      }

      const packetSet = this._releaseCurrentArtifact(this._currentPacketSet());
      const runtime = this.runtime;
      const result = await this._executePacketSet("query", packetSet);
      // A readback from a replaced runtime or device must not resolve queries; the replacement's
      // initial render drains them again on the current device.
      if (this.scene === 0 || this.runtime !== runtime) {
        return processed;
      }
      const readback = result.readbacks?.[0] ?? null;
      const expectedSize = Module._dvz_wasm_api_query_readback_size(this.scene);
      if (readback === null || expectedSize === 0) {
        throw new Error(this._queryDiagnosticMessage("WASM query packet produced no readback"));
      }
      const bytes = decodeBase64(readback.data);
      requireOk(
        bytes.byteLength >= expectedSize,
        this._queryDiagnosticMessage(
          `WASM query readback is shorter than expected: bytes=${bytes.byteLength}`,
        ),
      );
      const ptr = Module._malloc(expectedSize);
      requireOk(ptr !== 0, this._queryDiagnosticMessage("WASM query readback allocation failed"));
      try {
        Module.HEAPU8.set(bytes.subarray(0, expectedSize), ptr);
        this._requireStatus(
          Module._dvz_wasm_api_query_resolve(this.scene, ptr, expectedSize),
          "dvz_wasm_api_query_resolve failed",
        );
      } finally {
        Module._free(ptr);
      }
      processed++;
    }
    throw new Error("WASM scenario query drain exceeded the bounded pass count");
  }

  async captureRgba() {
    this._requireAlive();
    requireOk(this.runtime !== null, "render a frame before capturing it");
    const runtime = this.runtime;
    const execute = this._runtimeExecution.then(() => {
      this._requireAlive();
      requireOk(this.runtime === runtime, "runtime changed before capture");
      return runtime.captureRgba();
    });
    this._runtimeExecution = execute.catch(() => {});
    return await execute;
  }

  async renderInitial() {
    const stream = await this._queueRuntimeExecution(async () => {
      this._requireAlive();
      const packetSet = this.emitPackets();
      if (this.runtime !== null) {
        this.runtime.destroy();
      }
      this.runtime = new Drp2WebGpuRuntime(this.gpu.device, this.gpu.context, this.gpu.format, {
        canvas: this.canvas,
        capabilities: this.gpu.capabilities,
        browserPresentFormat: "rgba16float",
        transparentOutput: this.transparentOutput,
      });
      await this._executePacketSetNow("initial", packetSet, { reset: true, replaceExistingResources: false });
      return this.runtime.stream;
    });
    await this.flushScenarioQueries();
    if (this.scenario !== null) {
      this.scenarioPostFrame();
    }
    return stream;
  }

  async recoverRuntime() {
    await this._queueRuntimeExecution(() => {
      this._requireAlive();
      requireOk(
        typeof this.Module._dvz_wasm_api_runtime_reset === "function",
        "WASM module is stale or missing runtime reset export; rebuild and redeploy the WebGPU assets",
      );
      if (this.runtime !== null) {
        this.runtime.destroy();
        this.runtime = null;
      }
      this._requireStatus(
        this.Module._dvz_wasm_api_runtime_reset(this.scene),
        "dvz_wasm_api_runtime_reset failed",
      );
    });
    return await this.renderInitial();
  }

  // Internal: why `next` cannot replace `current` for an existing WASM scene, or null. The WASM
  // scene keeps the capabilities it was created with.
  static replacementMismatch(current, next) {
    const before = JSON.stringify(browserCapabilityArgs(current?.capabilities));
    const after = JSON.stringify(browserCapabilityArgs(next?.capabilities));
    return before === after
      ? null
      : `replacement WebGPU device capabilities differ from the original: ${before} -> ${after}`;
  }

  // Internal to WasmSceneSession. Move this scene to a replacement device. Retained WASM scene
  // state is kept; every device-bound resource is rebuilt from a full packet emission.
  async _replaceDevice(gpu) {
    await this._queueRuntimeExecution(() => {
      this._requireAlive();
      requireOk(
        typeof this.Module._dvz_wasm_api_runtime_reset === "function",
        "WASM module is stale or missing runtime reset export; rebuild and redeploy the WebGPU assets",
      );
      const invalid = WebGpuDeviceController.validateReplacement(gpu, this.gpu);
      if (invalid !== null) {
        throw new WebGpuDeviceError(invalid, "incompatible", { terminal: true });
      }
      const mismatch = DatovizWasmScene.replacementMismatch(this.gpu, gpu);
      if (mismatch !== null) {
        throw new WebGpuDeviceError(mismatch, "incompatible", { terminal: true });
      }
      if (this.runtime !== null) {
        this.runtime.destroy();
        this.runtime = null;
      }
      this.gpu = gpu;
      // Configure the canvas for the new device and send the current size to the WASM scene: the
      // canvas may have been resized while the lost device dropped render requests.
      this._lastResize = null;
      this.resize();
      this._requireStatus(
        this.Module._dvz_wasm_api_runtime_reset(this.scene),
        "dvz_wasm_api_runtime_reset failed",
      );
    });
    return await this.renderInitial();
  }

  async renderIncremental() {
    this._requireAlive();
    requireOk(this.runtime !== null, "renderInitial() must be called before renderIncremental()");
    const packetSet = this.emitPackets();
    await this._executePacketSet("render", packetSet);
    const stream = this.runtime.stream;
    await this.flushScenarioQueries();
    if (this.scenario !== null) {
      this.scenarioPostFrame();
    }
    return stream;
  }
}

export class DatovizWasmBufferHandle {
  constructor(Module, scene, handle) {
    this.Module = Module;
    this.scene = scene;
    this.handle = handle;
  }

  _diagnosticMessage(prefix) {
    return diagnosticMessage(this.Module, this.scene, prefix);
  }

  setData(values) {
    const dataPtr = allocArray(this.Module, values);
    try {
      const status = this.Module._dvz_wasm_api_buffer_set_data(this.handle, dataPtr, values.byteLength);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_buffer_set_data failed with ${status}`));
      }
    } finally {
      this.Module._free(dataPtr);
    }
  }
}

export class DatovizWasmAxisHandle {
  constructor(Module, scene, handle) {
    this.Module = Module;
    this.scene = scene;
    this.handle = handle;
  }

  _diagnosticMessage(prefix) {
    return diagnosticMessage(this.Module, this.scene, prefix);
  }

  setVisible(visible) {
    const status = this.Module._dvz_wasm_api_axis_set_visible(this.handle, visible ? 1 : 0);
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_axis_set_visible failed with ${status}`));
    }
  }

  setGrid(visible) {
    const status = this.Module._dvz_wasm_api_axis_set_grid(this.handle, visible ? 1 : 0);
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_axis_set_grid failed with ${status}`));
    }
  }

  setLabel(label) {
    const labelPtr = allocCString(this.Module, label);
    try {
      const status = this.Module._dvz_wasm_api_axis_set_label(this.handle, labelPtr);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_axis_set_label failed with ${status}`));
      }
    } finally {
      this.Module._free(labelPtr);
    }
  }

  setPlotMargins(left, right, bottom, top) {
    const status = this.Module._dvz_wasm_api_axis_set_plot_margins(
      this.handle,
      left,
      right,
      bottom,
      top,
    );
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_axis_set_plot_margins failed with ${status}`));
    }
  }
}

export class DatovizWasmVisualHandle {
  constructor(Module, scene, handle) {
    this.Module = Module;
    this.scene = scene;
    this.handle = handle;
  }

  _diagnosticMessage(prefix) {
    return diagnosticMessage(this.Module, this.scene, prefix);
  }

  setF32(attr, values, itemCount) {
    const attrPtr = allocCString(this.Module, attr);
    const dataPtr = allocArray(this.Module, values);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_f32(this.handle, attrPtr, dataPtr, itemCount);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_f32(${attr}) failed with ${status}`));
      }
    } finally {
      this.Module._free(attrPtr);
      this.Module._free(dataPtr);
    }
  }

  setRGBA8(attr, values, itemCount) {
    const attrPtr = allocCString(this.Module, attr);
    const dataPtr = allocArray(this.Module, values);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_rgba8(this.handle, attrPtr, dataPtr, itemCount);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_rgba8(${attr}) failed with ${status}`));
      }
    } finally {
      this.Module._free(attrPtr);
      this.Module._free(dataPtr);
    }
  }

  setU32(attr, values, itemCount) {
    const attrPtr = allocCString(this.Module, attr);
    const dataPtr = allocArray(this.Module, values);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_u32(this.handle, attrPtr, dataPtr, itemCount);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_u32(${attr}) failed with ${status}`));
      }
    } finally {
      this.Module._free(attrPtr);
      this.Module._free(dataPtr);
    }
  }

  setStrings(attr, values) {
    const attrPtr = allocCString(this.Module, attr);
    const { arrayPtr, stringPtrs } = allocCStringArray(this.Module, values);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_strings(
        this.handle,
        attrPtr,
        arrayPtr,
        values.length,
      );
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_strings(${attr}) failed with ${status}`));
      }
    } finally {
      this.Module._free(attrPtr);
      this.Module._free(arrayPtr);
      for (const ptr of stringPtrs) {
        this.Module._free(ptr);
      }
    }
  }

  setAttrBuffer(attr, buffer, itemCount, byteOffset = 0) {
    requireOk(buffer instanceof DatovizWasmBufferHandle, "setAttrBuffer() requires a WASM buffer handle");
    const attrPtr = allocCString(this.Module, attr);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_attr_buffer(
        this.handle,
        attrPtr,
        buffer.handle,
        byteOffset,
        itemCount,
      );
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_attr_buffer(${attr}) failed with ${status}`));
      }
    } finally {
      this.Module._free(attrPtr);
    }
  }

  setTextureRGBA8(values, width, height) {
    const dataPtr = allocArray(this.Module, values);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_texture_rgba8(this.handle, dataPtr, width, height);
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_texture_rgba8 failed with ${status}`));
      }
    } finally {
      this.Module._free(dataPtr);
    }
  }

  setLabelsS32(values, width, height, categories) {
    requireOk(values instanceof Int32Array, "setLabelsS32() values must be an Int32Array");
    requireOk(Number.isInteger(width) && width > 0, "setLabelsS32() width must be positive");
    requireOk(Number.isInteger(height) && height > 0, "setLabelsS32() height must be positive");
    requireOk(values.length === width * height, "setLabelsS32() values length must match width*height");
    requireOk(Array.isArray(categories) && categories.length > 0, "setLabelsS32() requires categories");

    const categoryIds = new Int32Array(categories.length);
    const colors = new Uint8Array(categories.length * 4);
    for (let i = 0; i < categories.length; i++) {
      const category = categories[i] ?? {};
      requireOk(Number.isInteger(category.id), `setLabelsS32() category ${i} needs an integer id`);
      const color = category.color ?? category.rgba;
      requireOk(Array.isArray(color) && color.length >= 4, `setLabelsS32() category ${i} needs RGBA color`);
      categoryIds[i] = category.id;
      for (let c = 0; c < 4; c++) {
        colors[4 * i + c] = Math.max(0, Math.min(255, Math.round(color[c])));
      }
    }

    const valuesPtr = allocArray(this.Module, values);
    const idsPtr = allocArray(this.Module, categoryIds);
    const colorsPtr = allocArray(this.Module, colors);
    try {
      const status = this.Module._dvz_wasm_api_visual_set_labels_s32(
        this.handle,
        valuesPtr,
        width,
        height,
        idsPtr,
        colorsPtr,
        categories.length,
      );
      if (status !== 0) {
        throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_labels_s32 failed with ${status}`));
      }
    } finally {
      this.Module._free(valuesPtr);
      this.Module._free(idsPtr);
      this.Module._free(colorsPtr);
    }
  }

  setMaterial(options = {}) {
    const model = materialModelCode(options.model);
    const base = options.baseColorFactor ?? [1, 1, 1, 1];
    const phong = options.phong ?? {};
    const standard = options.standard ?? {};
    const emissive = standard.emissive ?? [0, 0, 0];
    const status = this.Module._dvz_wasm_api_visual_set_material(
      this.handle,
      model,
      options.opacity ?? 1,
      base[0] ?? 1,
      base[1] ?? 1,
      base[2] ?? 1,
      base[3] ?? 1,
      phong.ambient ?? 0.24,
      phong.diffuse ?? 0.82,
      phong.specular ?? 0.24,
      phong.shininess ?? 26,
      standard.roughness ?? 0.62,
      standard.specular ?? 0.34,
      standard.metallic ?? 0,
      emissive[0] ?? 0,
      emissive[1] ?? 0,
      emissive[2] ?? 0,
      standard.rimStrength ?? 0.1,
    );
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_material failed with ${status}`));
    }
  }

  setSegmentCaps(startCap, endCap = startCap) {
    const status = this.Module._dvz_wasm_api_visual_set_segment_caps(
      this.handle,
      segmentCapCode(startCap),
      segmentCapCode(endCap),
    );
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_segment_caps failed with ${status}`));
    }
  }

  setPathCaps(startCap, endCap = startCap) {
    const status = this.Module._dvz_wasm_api_visual_set_path_caps(
      this.handle,
      segmentCapCode(startCap),
      segmentCapCode(endCap),
    );
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_path_caps failed with ${status}`));
    }
  }

  setPathJoin(join, miterLimit = 4) {
    const status = this.Module._dvz_wasm_api_visual_set_path_join(
      this.handle,
      pathJoinCode(join),
      miterLimit,
    );
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_path_join failed with ${status}`));
    }
  }

  // Text visuals: "plain" or "mathtext" for every string.
  setMarkup(markup) {
    const status = this.Module._dvz_wasm_api_visual_set_markup(this.handle, textMarkupCode(markup));
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_markup failed with ${status}`));
    }
  }

  // Text visuals: requested renderer. Formulas realize as STB SDF in this module; an "msdf"
  // request is the declared adaptation text.renderer.msdf_adapted_sdf.
  setTextRenderer(renderer) {
    const status = this.Module._dvz_wasm_api_visual_set_text_renderer(
      this.handle, textRendererCode(renderer));
    if (status !== 0) {
      throw new Error(this._diagnosticMessage(`dvz_wasm_api_visual_set_text_renderer failed with ${status}`));
    }
  }
}
