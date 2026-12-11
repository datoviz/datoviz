#!/usr/bin/env node
// Check the browser color pipeline, text atlas producers and HiDPI emission of the WASM module.
//
// Usage: node tools/wasm_color_text_probe.mjs [build-wasm-scene/wasm/datoviz_wasm_scene.mjs]

import { dirname, join, resolve } from "node:path";
import { pathToFileURL } from "node:url";

const DVZ_FORMAT_R8G8B8A8_UNORM = 37;
const DVZ_FORMAT_R16G16B16A16_SFLOAT = 97;
const DVZ_COLOR_PIPELINE_LINEAR_SRGB = 0;
const DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND = 1;
const TEXT_FEATURE_STB_SDF = 1 << 0;
const TEXT_FEATURE_EMBEDDED_MSDF_ASCII = 1 << 1;
const TEXT_FEATURE_RUNTIME_MSDF = 1 << 2;
const ATLAS_BACKEND_MSDF = 3;
const ATLAS_WORDS = 5;
const DIAGNOSTIC_SEVERITY_INFO = 3;

const modulePath = resolve(process.argv[2] ?? "build-wasm-scene/wasm/datoviz_wasm_scene.mjs");
const { default: createModule } = await import(pathToFileURL(modulePath).href);
// Emscripten maps stderr to console.error in browsers, which page smokes treat as errors.
const stderrLines = [];
const Module = await createModule({
  locateFile: (path) => join(dirname(modulePath), path),
  printErr: (line) => stderrLines.push(line),
});

function requireOk(condition, message) {
  if (!condition) throw new Error(message);
}

function diagnostics(scene) {
  const messages = [];
  const count = Module._dvz_wasm_api_diagnostic_count(scene);
  for (let i = 0; i < count; i++) {
    const ptr = Module._dvz_wasm_api_diagnostic(scene, i);
    messages.push(ptr ? Module.UTF8ToString(ptr) : "");
  }
  return messages;
}

function newScene(width, height, format) {
  const scene = Module._dvz_wasm_api_scene(width, height);
  requireOk(scene !== 0, "scene creation failed");
  requireOk(Module._dvz_wasm_api_set_canvas_format(scene, format) === 0, "canvas format rejected");
  requireOk(
    Module._dvz_wasm_api_set_capabilities(
      scene, 8192, 4, 8, 256 * 1024 * 1024, 256, 4, 1, 8, 1) === 0,
    "capabilities rejected");
  return scene;
}

function scenarioScene(id, width, height, format) {
  const scene = newScene(width, height, format);
  let index = -1;
  for (let i = 0; i < Module._dvz_wasm_api_scenario_count(); i++) {
    if (Module.UTF8ToString(Module._dvz_wasm_api_scenario_id(i)) === id) index = i;
  }
  requireOk(index >= 0, `unknown scenario ${id}`);
  requireOk(Module._dvz_wasm_api_scenario_create(scene, index) === 0,
    `${id}: ${diagnostics(scene).join("; ")}`);
  const figure = Module._dvz_wasm_api_scenario_figure(scene);
  requireOk(figure !== 0, `${id}: no scenario figure`);
  return { scene, figure };
}

function emit(scene, figure, label) {
  const status = Module._dvz_wasm_api_emit(scene, figure);
  requireOk(status === 0, `${label}: emit failed: ${diagnostics(scene).join("; ")}`);
  const ptr = Module._dvz_wasm_api_payload_ptr(scene);
  const size = Module._dvz_wasm_api_payload_size(scene);
  return JSON.parse(new TextDecoder().decode(Module.HEAPU8.subarray(ptr, ptr + size)));
}

function fragmentCount(stream, needle) {
  return stream.commands.filter((c) =>
    c.cmd === "CreateShaderModule" && c.stage === "FRAGMENT" && c.code?.includes(needle)).length;
}

function shaderCount(stream, needle) {
  return stream.commands.filter((c) => c.cmd === "CreateShaderModule" && c.code?.includes(needle))
    .length;
}

function atlases(scene) {
  const count = Module._dvz_wasm_api_text_atlases(scene, 0, 0);
  requireOk(count >= 0, "text atlas report failed");
  if (count === 0) return [];
  const ptr = Module._malloc(count * ATLAS_WORDS * 4);
  try {
    requireOk(Module._dvz_wasm_api_text_atlases(scene, ptr, count) === count, "atlas count changed");
    const words = Module.HEAPU32.slice(ptr / 4, ptr / 4 + count * ATLAS_WORDS);
    const out = [];
    for (let i = 0; i < words.length; i += ATLAS_WORDS) {
      out.push({ font: words[i], requested: words[i + 1], realized: words[i + 2],
        em: words[i + 3] / 1000, glyphs: words[i + 4] });
    }
    return out;
  } finally {
    Module._free(ptr);
  }
}

const report = { module: modulePath, color: [], text: {}, hidpi: [] };

// Text producers compiled into the module are reported truthfully.
const features = Module._dvz_wasm_api_text_features();
report.text.features = features;
requireOk((features & TEXT_FEATURE_STB_SDF) !== 0, "STB SDF must always be available");
requireOk((features & TEXT_FEATURE_EMBEDDED_MSDF_ASCII) !== 0,
  "embedded ASCII MSDF products are missing (zlib disabled?)");
requireOk((features & TEXT_FEATURE_RUNTIME_MSDF) === 0,
  "the browser module must not claim runtime MSDF generation");

// Color pipeline: the figure pipeline reaches WGSL, and the final pass converts exactly once.
const colorCases = [
  { pipeline: DVZ_COLOR_PIPELINE_LINEAR_SRGB, format: DVZ_FORMAT_R16G16B16A16_SFLOAT, final: false },
  { pipeline: DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND, format: DVZ_FORMAT_R16G16B16A16_SFLOAT,
    final: true, decode: true, encode: false },
  { pipeline: DVZ_COLOR_PIPELINE_LINEAR_SRGB, format: DVZ_FORMAT_R8G8B8A8_UNORM, final: true,
    decode: false, encode: true },
  { pipeline: DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND, format: DVZ_FORMAT_R8G8B8A8_UNORM, final: false },
];
for (const c of colorCases) {
  const label = `pipeline=${c.pipeline} format=${c.format}`;
  const { scene, figure } = scenarioScene("visuals_point", 128, 96, c.format);
  requireOk(Module._dvz_wasm_api_figure_set_color_pipeline(scene, figure, c.pipeline) === 0,
    `${label}: pipeline rejected`);
  const stream = emit(scene, figure, label);
  const legacyShaders = shaderCount(stream, "const DVZ_LEGACY_SRGB_BLEND: bool = true;");
  const linearShaders = shaderCount(stream, "const DVZ_LEGACY_SRGB_BLEND: bool = false;");
  const finalPasses = fragmentCount(stream, "const DVZ_UNASSOCIATE: bool = false;");
  const exact = c.final
    ? fragmentCount(stream,
      `const DVZ_UNASSOCIATE: bool = false;\nconst DVZ_DECODE: bool = ${c.decode};\n` +
      `const DVZ_ENCODE: bool = ${c.encode};\n`)
    : 0;
  const legacy = c.pipeline === DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND;
  requireOk(legacy ? legacyShaders > 0 && linearShaders === 0 : legacyShaders === 0,
    `${label}: visual shaders do not follow the figure pipeline (${legacyShaders}/${linearShaders})`);
  requireOk(finalPasses === (c.final ? 1 : 0), `${label}: final passes ${finalPasses}`);
  requireOk(!c.final || exact === 1, `${label}: final pass conversion flags are wrong`);
  report.color.push({ ...c, legacyShaders, linearShaders, finalPasses });
  Module._dvz_wasm_api_scene_destroy(scene);
}
{
  const { scene, figure } = scenarioScene("visuals_point", 64, 64, DVZ_FORMAT_R16G16B16A16_SFLOAT);
  requireOk(Module._dvz_wasm_api_figure_set_color_pipeline(scene, figure, 7) === -1,
    "invalid pipeline accepted");
  requireOk(diagnostics(scene).some((m) => m.includes("unsupported WASM color pipeline")),
    "invalid pipeline has no diagnostic");
  Module._dvz_wasm_api_scene_destroy(scene);
}

// ASCII MSDF requests realize the embedded MSDF products, never an STB SDF substitute.
{
  const { scene, figure } = scenarioScene(
    "showcases_scientific_plotting", 640, 480, DVZ_FORMAT_R16G16B16A16_SFLOAT);
  emit(scene, figure, "scientific plotting");
  const realized = atlases(scene);
  const msdf = realized.filter((a) => a.requested === ATLAS_BACKEND_MSDF);
  requireOk(msdf.length > 0, "scientific plotting requested no MSDF atlas");
  requireOk(msdf.every((a) => a.realized === ATLAS_BACKEND_MSDF),
    `ASCII MSDF request fell back: ${JSON.stringify(msdf)}`);
  report.text.scientificPlotting = realized;
  Module._dvz_wasm_api_scene_destroy(scene);
}
// A non-ASCII MSDF request (glyph gallery, "café") realizes STB SDF: an expected adaptation that
// the atlas report states, that the emission reports as exactly one INFO diagnostic per adapted
// atlas (never an error), and that writes nothing to stderr.
{
  const before = stderrLines.length;
  const { scene, figure } = scenarioScene("visuals_glyph", 320, 240, DVZ_FORMAT_R16G16B16A16_SFLOAT);
  emit(scene, figure, "visuals glyph");
  const notices = diagnostics(scene).map((message, i) => ({
    message, severity: Module._dvz_wasm_api_diagnostic_severity(scene, i) }));
  const realized = atlases(scene);
  const fallback = realized.filter((a) => a.requested === ATLAS_BACKEND_MSDF && a.realized !== a.requested);
  requireOk(fallback.length > 0, `glyph scenario realized no SDF adaptation: ${JSON.stringify(realized)}`);
  requireOk(notices.length === fallback.length &&
    notices.every((n) => n.severity === DIAGNOSTIC_SEVERITY_INFO &&
      n.message.startsWith("text atlas adaptation: requested MSDF realized as STB SDF")),
    `expected ${fallback.length} INFO adaptation notices: ${JSON.stringify(notices)}`);
  const written = stderrLines.slice(before);
  requireOk(written.length === 0, `expected SDF adaptation wrote to stderr: ${written.join("; ")}`);
  // The adaptation is reported once: the next emission of the same atlases is silent.
  emit(scene, figure, "visuals glyph again");
  requireOk(diagnostics(scene).length === 0,
    `adaptation reported twice: ${diagnostics(scene).join("; ")}`);
  report.text.glyphAdaptation = realized;
  report.text.glyphAdaptationNotices = notices;
  Module._dvz_wasm_api_scene_destroy(scene);
}
// An invalid color pipeline option is refused before any scene is allocated.
{
  const { DatovizWasmScene } = await import(
    pathToFileURL(resolve(dirname(new URL(import.meta.url).pathname), "../web/wasm/scene.js")).href);
  let refused = null;
  try {
    await DatovizWasmScene.create({}, { colorPipeline: "srgb" });
  } catch (error) {
    refused = String(error.message);
  }
  requireOk(refused !== null && refused.includes("unknown color pipeline"),
    `invalid colorPipeline option not refused before allocation: ${refused}`);
  report.invalidColorPipelineOption = refused;
}
// HiDPI: the frame renders at framebuffer size and the logical layout is unchanged.
for (const scale of [1, 1.5, 2]) {
  const logical = { width: 400, height: 300 };
  const fb = { width: Math.round(logical.width * scale), height: Math.round(logical.height * scale) };
  const { scene, figure } = scenarioScene(
    "features_axes_2d", logical.width, logical.height, DVZ_FORMAT_R16G16B16A16_SFLOAT);
  requireOk(Module._dvz_wasm_api_resize(scene, figure, logical.width, logical.height, fb.width,
    fb.height, scale, scale) === 0, `resize ${scale}: ${diagnostics(scene).join("; ")}`);
  const stream = emit(scene, figure, `hidpi ${scale}`);
  const passes = stream.commands.filter((c) => c.cmd === "BeginRenderPass");
  const viewports = stream.commands.filter((c) => c.cmd === "SetViewport");
  const maxViewport = viewports.reduce(
    (m, v) => ({ w: Math.max(m.w, v.x + v.width), h: Math.max(m.h, v.y + v.height) }), { w: 0, h: 0 });
  requireOk(maxViewport.w <= fb.width + 1e-3 && maxViewport.h <= fb.height + 1e-3,
    `hidpi ${scale}: viewport exceeds framebuffer ${JSON.stringify(maxViewport)}`);
  requireOk(maxViewport.w >= 0.5 * fb.width, `hidpi ${scale}: viewport does not scale with DPR`);
  report.hidpi.push({ scale, framebuffer: fb, passes: passes.length, maxViewport,
    atlases: atlases(scene) });
  Module._dvz_wasm_api_scene_destroy(scene);
}

console.log(JSON.stringify(report, null, 1));
console.log("WASM color/text/HiDPI probe OK");
