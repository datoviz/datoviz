#!/usr/bin/env node

// WebGPU GTAO semantic parity: replay the native-emitted WGSL GTAO cases in Chrome and check the
// indirect-only contract and native/WebGPU equivalence.
//
// Produce the cases first with the native test (it writes WGSL frame artifacts and Vulkan
// captures):
//   DVZ_GTAO_WGSL_EXPORT_DIR=<dir> just test gtao_wgsl_parity
//   node tools/webgpu_gtao_check.mjs --cases=<dir> [--output=<dir>]
// Browser selection flags match webgpu_browser_smoke.mjs.
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { createHash } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import {
  startStaticServer, startChrome, createPage, waitForProcessExit, removeWithRetry,
} from './webgpu_browser_smoke.mjs';

const argument = (name) =>
  process.argv.findLast((arg) => arg.startsWith(`--${name}=`))?.slice(name.length + 3);
const casesDir = resolve(argument('cases') ?? 'build/webgpu-gtao-cases');
const output = resolve(argument('output') ?? 'build/webgpu-gtao-check');

const manifest = JSON.parse(await readFile(resolve(casesDir, 'manifest.json'), 'utf8'));
const size = manifest.size;
const pixels = size * size;

// sRGB 8-bit to linear, for the additive indirect-only check.
const LINEAR = Float64Array.from({ length: 256 }, (_, i) => {
  const c = i / 255;
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
});

function maxDelta(a, b, { key = null, x0 = 0, x1 = size } = {}) {
  let max = 0, count = 0;
  for (let y = 0; y < size; y++) {
    for (let x = x0; x < x1; x++) {
      const o = 4 * (y * size + x);
      if (key && (Math.abs(a[o] - key[0]) > 2 || Math.abs(a[o + 1] - key[1]) > 2 ||
          Math.abs(a[o + 2] - key[2]) > 2)) continue;
      count++;
      for (let c = 0; c < 3; c++) max = Math.max(max, Math.abs(a[o + c] - b[o + c]));
    }
  }
  return { max, count };
}

function changed(a, b, x0 = 0, x1 = size) {
  let n = 0;
  for (let y = 0; y < size; y++) {
    for (let x = x0; x < x1; x++) {
      const o = 4 * (y * size + x);
      if ([0, 1, 2].some((c) => Math.abs(a[o + c] - b[o + c]) > 2)) n++;
    }
  }
  return n;
}

function rgbSum(a) {
  let sum = 0;
  for (let i = 0; i < pixels; i++) sum += a[4 * i] + a[4 * i + 1] + a[4 * i + 2];
  return sum;
}

// Distribution of absolute channel differences between two images.
function imageDifference(a, b) {
  const values = [];
  for (let i = 0; i < pixels; i++) {
    for (let c = 0; c < 3; c++) values.push(Math.abs(a[4 * i + c] - b[4 * i + c]));
  }
  values.sort((x, y) => x - y);
  const mean = values.reduce((sum, v) => sum + v, 0) / values.length;
  return { mean, p99: values[Math.floor(0.99 * (values.length - 1))], max: values.at(-1) };
}

// Mean absolute difference between the GTAO deltas (off - on) of two renderers.
function deltaDifference(offA, onA, offB, onB) {
  let sum = 0;
  for (let i = 0; i < pixels; i++) {
    for (let c = 0; c < 3; c++) {
      const o = 4 * i + c;
      sum += Math.abs((offA[o] - onA[o]) - (offB[o] - onB[o]));
    }
  }
  return sum / (3 * pixels);
}

// Mixed lighting must lose exactly the ambient-only loss: compare linear deltas per pixel.
function indirectOnly(mixedOff, mixedOn, ambientOff, ambientOn) {
  let compared = 0, bad = 0, worst = 0;
  for (let i = 0; i < pixels; i++) {
    for (let c = 0; c < 3; c++) {
      const o = 4 * i + c;
      const ambientLoss = LINEAR[ambientOff[o]] - LINEAR[ambientOn[o]];
      const mixedLoss = LINEAR[mixedOff[o]] - LINEAR[mixedOn[o]];
      if (ambientLoss < 0.004 && mixedLoss < 0.004) continue;
      compared++;
      // 8-bit sRGB quantization of four images bounds the linear error near 0.01 here.
      const error = Math.abs(mixedLoss - ambientLoss);
      worst = Math.max(worst, error);
      if (error > 0.015) bad++;
    }
  }
  return { compared, bad, worst };
}

const normalizedStream = (text) => JSON.stringify({ ...JSON.parse(text), name: null });

await mkdir(output, { recursive: true });
const toolPath = fileURLToPath(import.meta.url);
const result = { status: 'INCOMPLETE', size, cases: {}, checks: [], sourceSha256: {} };
for (const path of [toolPath, 'web/drp2/webgpu.js', 'web/drp2/context.js', 'web/drp2/packet.js',
  'web/drp2/command_metadata.js']) {
  result.sourceSha256[path] = createHash('sha256').update(await readFile(path)).digest('hex');
}
const streams = {};
for (const name of manifest.cases) {
  streams[name] = await readFile(resolve(casesDir, `${name}.json`), 'utf8');
  result.cases[name] = {
    streamSha256: createHash('sha256').update(streams[name]).digest('hex'),
    nativeSha256: createHash('sha256')
      .update(await readFile(resolve(casesDir, `${name}.native.rgba`))).digest('hex'),
  };
}

const { server, baseUrl } = await startStaticServer();
const webgpu = {};
const native = {};
let chrome;
try {
  chrome = await startChrome();
  result.chrome = chrome.version;
  result.gpu = chrome.systemInfo?.gpu?.devices;
  for (const name of manifest.cases) {
    const page = await createPage(chrome.debugPort);
    try {
      await page.setDeviceMetrics(size, size, 1);
      await page.navigate(`${baseUrl}/testing/browser/blank.html`);
      const capture = await page.evaluate(`(async () => {
        const { Drp2WebGpuRuntime } = await import('/web/drp2/webgpu.js');
        const { runtimeCapabilities } = await import('/web/drp2/context.js');
        const stream = JSON.parse(${JSON.stringify(streams[name])});
        const adapter = await navigator.gpu.requestAdapter();
        const device = await adapter.requestDevice();
        const canvas = document.createElement('canvas');
        canvas.width = canvas.height = ${size};
        document.body.style.cssText = 'margin:0;padding:0';
        canvas.style.cssText = 'width:${size}px;height:${size}px;display:block';
        document.body.replaceChildren(canvas);
        const context = canvas.getContext('webgpu');
        const format = navigator.gpu.getPreferredCanvasFormat();
        context.configure({ device, format, alphaMode: 'opaque' });
        const uncaptured = [];
        device.addEventListener('uncapturederror', (event) => uncaptured.push(event.error.message));
        let lost = null;
        device.lost.then((info) => { lost = info.message || info.reason || 'lost'; });
        // Unmodified production capabilities: GTAO must pass the real r32float preflight.
        const capabilities = runtimeCapabilities(device, format, adapter);
        const r32floatListed = capabilities.supported_texture_formats.includes('r32float');
        const runtime = new Drp2WebGpuRuntime(device, context, format, {
          canvas, capabilities, browserPresentFormat: 'rgba16float',
        });
        let data = null, width = 0, height = 0, failure = null;
        try {
          await runtime.load(stream);
          await runtime.render();
          const frame = await runtime.captureRgba();
          width = frame.width; height = frame.height;
          let binary = '';
          for (let i = 0; i < frame.data.length; i += 16384)
            binary += String.fromCharCode(...frame.data.subarray(i, i + 16384));
          data = btoa(binary);
        } catch (error) {
          failure = String(error?.stack ?? error);
        }
        try {
          await device.queue.onSubmittedWorkDone();
        } catch (error) {
          uncaptured.push('queue: ' + error);
        }
        const validation = [...uncaptured, ...(lost ? [lost] : [])].join('; ') || null;
        runtime.destroy();
        return { width, height, data, failure, validation, r32floatListed,
          adapter: adapter.info ? { vendor: adapter.info.vendor, architecture: adapter.info.architecture,
            description: adapter.info.description } : null };
      })()`);
      result.cases[name].adapter = capture.adapter;
      result.cases[name].r32floatListedByProduction = capture.r32floatListed;
      if (!capture.r32floatListed) throw new Error(`${name}: production capabilities omit r32float`);
      if (capture.failure || capture.validation) {
        throw new Error(`${name}: ${capture.failure ?? ''} ${capture.validation ?? ''}`);
      }
      if (capture.width !== size || capture.height !== size) {
        throw new Error(`${name}: capture extent ${capture.width}x${capture.height}`);
      }
      if (page.errors.length || page.consoleErrors.length) {
        throw new Error(`${name}: ${JSON.stringify({ errors: page.errors, consoleErrors: page.consoleErrors })}`);
      }
      webgpu[name] = new Uint8Array(Buffer.from(capture.data, 'base64'));
      native[name] = new Uint8Array(await readFile(resolve(casesDir, `${name}.native.rgba`)));
      await writeFile(resolve(output, `${name}.webgpu.rgba`), webgpu[name]);
      console.log(`captured ${name}`);
    } finally {
      page.close();
    }
  }

  const check = (id, pass, detail) => {
    result.checks.push({ id, status: pass ? 'PASS' : 'FAIL', ...detail });
    console.log(`${pass ? 'PASS' : 'FAIL'} ${id} ${JSON.stringify(detail)}`);
  };
  // Negative control: the same GTAO stream must fail the preflight without r32float, so the
  // passing cases above depend on the production capability declaration.
  {
    const page = await createPage(chrome.debugPort);
    try {
      await page.navigate(`${baseUrl}/testing/browser/blank.html`);
      const rejection = await page.evaluate(`(async () => {
        const { Drp2WebGpuRuntime } = await import('/web/drp2/webgpu.js');
        const { runtimeCapabilities } = await import('/web/drp2/context.js');
        const adapter = await navigator.gpu.requestAdapter();
        const device = await adapter.requestDevice();
        const canvas = document.createElement('canvas');
        canvas.width = canvas.height = ${size};
        const context = canvas.getContext('webgpu');
        const format = navigator.gpu.getPreferredCanvasFormat();
        context.configure({ device, format, alphaMode: 'opaque' });
        const capabilities = runtimeCapabilities(device, format, adapter);
        capabilities.supported_texture_formats =
          capabilities.supported_texture_formats.filter((value) => value !== 'r32float');
        const runtime = new Drp2WebGpuRuntime(device, context, format, {
          canvas, capabilities, browserPresentFormat: 'rgba16float',
        });
        let message = null;
        try { await runtime.load(JSON.parse(${JSON.stringify(streams.ambient_on)})); }
        catch (error) { message = String(error?.message ?? error); }
        runtime.destroy();
        device.destroy();
        return message;
      })()`);
      check('capability-r32float-required',
        typeof rejection === 'string' && rejection.includes('r32float'), { rejection });
    } finally {
      page.close();
    }
  }
  const magenta = [255, 0, 255], cyan = [0, 255, 255];
  const w = webgpu;
  // Slice test 1: ambient-only lighting changes with GTAO.
  const ambient = maxDelta(w.ambient_off, w.ambient_on);
  const ambientChanged = changed(w.ambient_off, w.ambient_on);
  check('1-ambient-only-changes', ambient.max > 4 && ambientChanged > 200 &&
    rgbSum(w.ambient_on) < rgbSum(w.ambient_off), { maxDelta: ambient.max, changed: ambientChanged });
  // Slice test 2: directional-only lighting is unchanged.
  const directional = maxDelta(w.directional_off, w.directional_on);
  check('2-directional-only-unchanged', directional.max <= 1, { maxDelta: directional.max });
  // Slice tests 3 and 5: mixed Phong/Standard lighting loses only its indirect term.
  const indirect = indirectOnly(w.mixed_off, w.mixed_on, w.ambient_off, w.ambient_on);
  const mixedChanged = changed(w.mixed_off, w.mixed_on);
  check('3-mixed-changes-only-indirect', mixedChanged > 200 && indirect.compared > 600 &&
    indirect.bad <= Math.ceil(0.01 * indirect.compared), { changed: mixedChanged, ...indirect });
  // Slice test 4: unlit and emissive output are unchanged where GTAO occludes the surface.
  const unlit = maxDelta(w.mixed_off, w.mixed_on, { key: magenta });
  const emissive = maxDelta(w.mixed_off, w.mixed_on, { key: cyan });
  const debugUnderUnlit = (() => {
    let occluded = 0;
    for (let i = 0; i < pixels; i++) {
      const o = 4 * i;
      const isUnlit = w.mixed_off[o] > 252 && w.mixed_off[o + 1] < 3 && w.mixed_off[o + 2] > 252;
      if (isUnlit && w.mixed_debug[o] < 250) occluded++;
    }
    return occluded;
  })();
  check('4-unlit-emissive-unchanged', unlit.count > 100 && unlit.max <= 1 &&
    emissive.count > 100 && emissive.max <= 1 && debugUnderUnlit > 20,
  { unlit, emissive, occludedUnlitPixels: debugUnderUnlit });
  // Slice test 6: GTAO stays in its panel; the panels also use distinct light sets.
  const right = maxDelta(w.panels_off_off, w.panels_on_off, { x0: size / 2 + 1 });
  const left = maxDelta(w.panels_off_off, w.panels_on_off, { x1: size / 2 - 1 });
  const leftChanged = changed(w.panels_off_off, w.panels_on_off, 0, size / 2 - 1);
  check('6-panels-independent', right.max <= 1 && left.max > 4 && leftChanged > 100,
    { right: right.max, left: left.max, leftChanged });
  // Slice test 10: disabling GTAO removes the dependency and restores the plain frame.
  const disabled = maxDelta(w.mixed_off, w.mixed_disabled);
  const streamsEqual = normalizedStream(streams.mixed_off) === normalizedStream(streams.mixed_disabled);
  const plain = ['mixed_off', 'mixed_disabled'].every((name) =>
    !streams[name].includes('dvz_ambient_visibility_tex') && !streams[name].includes('r32float'));
  const lowered = streams.mixed_on.includes('dvz_ambient_visibility_tex') &&
    streams.mixed_on.includes('scene.gtao raw visibility fragment');
  check('10-disable-removes-dependency', disabled.max <= 1 && streamsEqual && plain && lowered,
    { maxDelta: disabled.max, streamsEqual, plain, lowered });
  // Slice test 9: WGSL and GLSL produce equivalent frames and equivalent GTAO deltas.
  const frames = Object.fromEntries(manifest.cases.map((name) =>
    [name, imageDifference(native[name], webgpu[name])]));
  const framesOk = Object.values(frames).every((d) => d.mean <= 1.0 && d.p99 <= 4);
  const deltas = {
    ambient: deltaDifference(native.ambient_off, native.ambient_on, w.ambient_off, w.ambient_on),
    mixed: deltaDifference(native.mixed_off, native.mixed_on, w.mixed_off, w.mixed_on),
    panels: deltaDifference(native.panels_off_off, native.panels_on_off,
      w.panels_off_off, w.panels_on_off),
  };
  const debug = imageDifference(native.mixed_debug, w.mixed_debug);
  check('9-glsl-wgsl-equivalent', framesOk && Object.values(deltas).every((d) => d <= 0.5),
    { frames, deltas, debug });
  result.status = result.checks.every((item) => item.status === 'PASS') ? 'PASS' : 'FAIL';
} finally {
  if (chrome) {
    chrome.chrome.kill('SIGTERM');
    await waitForProcessExit(chrome.chrome);
    await removeWithRetry(chrome.userDataDir);
  }
  server.closeAllConnections?.();
  await new Promise((done) => server.close(done));
  await writeFile(resolve(output, 'results.json'), `${JSON.stringify(result, null, 2)}\n`);
}
console.log(`${result.status} webgpu gtao check`);
if (result.status !== 'PASS') process.exitCode = 1;
