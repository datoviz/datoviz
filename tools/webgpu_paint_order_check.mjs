#!/usr/bin/env node

// Replay panel paint-order WGSL streams in Chrome WebGPU and compare readback pixels.
// Generate the streams first:
//   DVZ_PAINT_ORDER_WGSL_DIR=$PWD/build/paint-order-wgsl just test paint_order_wgsl
//   node tools/webgpu_paint_order_check.mjs --dir=build/paint-order-wgsl
import { readFile, writeFile } from 'node:fs/promises';
import { relative, resolve } from 'node:path';
import {
  createPage, removeWithRetry, startChrome, startStaticServer, waitForProcessExit,
} from './webgpu_browser_smoke.mjs';

const SIZE = 64;
const argument = (name) =>
  process.argv.find((arg) => arg.startsWith(`--${name}=`))?.slice(name.length + 3);
const root = resolve(new URL('..', import.meta.url).pathname);
const dir = resolve(argument('dir') ?? 'build/paint-order-wgsl');
const output = resolve(argument('output') ?? `${dir}/browser-result.json`);
const urlDir = `/${relative(root, dir)}`;

// Same encoding as the browser presentation pass applies to the linear working texture.
const linearToSrgb = (c) => (c <= 0.0031308 ? 12.92 * c : 1.055 * c ** (1 / 2.4) - 0.055);
const half = (bits) => {
  const exponent = (bits >> 10) & 0x1f;
  const mantissa = bits & 0x3ff;
  const sign = bits & 0x8000 ? -1 : 1;
  if (exponent === 0) return sign * 2 ** -14 * (mantissa / 1024);
  if (exponent === 31) return mantissa ? NaN : sign * Infinity;
  return sign * 2 ** (exponent - 15) * (1 + mantissa / 1024);
};
// Return encoded RGB bytes at one pixel: UNORM bytes as stored, or encoded rgba16float values.
function pixelAt(bytes, format, x, y) {
  if (format === 'rgba8unorm') {
    const offset = (y * SIZE + x) * 4;
    return [...bytes.subarray(offset, offset + 3)];
  }
  const offset = (y * SIZE + x) * 8;
  return [0, 1, 2].map((channel) => {
    const value = half(bytes.readUInt16LE(offset + 2 * channel));
    return Math.round(255 * linearToSrgb(Math.min(Math.max(value, 0), 1)));
  });
}

// Return the probed pixel: a fixed position, or the brightest pixel of the image.
function pixel(bytes, entry) {
  if (entry.probe !== 'brightest') return pixelAt(bytes, entry.format, entry.x, entry.y);
  let best = [0, 0, 0];
  for (let y = 0; y < SIZE; y++) {
    for (let x = 0; x < SIZE; x++) {
      const rgb = pixelAt(bytes, entry.format, x, y);
      if (rgb[0] + rgb[1] + rgb[2] > best[0] + best[1] + best[2]) best = rgb;
    }
  }
  return best;
}

const expectations = (await readFile(`${dir}/expectations.jsonl`, 'utf8'))
  .split('\n').filter((line) => line.trim() !== '').map((line) => JSON.parse(line));
const streams = [...new Set(expectations.map((entry) => entry.stream))];

const { server, baseUrl } = await startStaticServer();
const chrome = await startChrome();
const report = { version: chrome.version?.Browser, streams: streams.length, probes: [] };
let failures = 0;
try {
  const page = await createPage(chrome.debugPort);
  await page.navigate(`${baseUrl}/web/drp2/webgpu.js`);
  const replay = await page.evaluate(`(async () => {
    const m = await import('/web/drp2/webgpu.js');
    const canvas = document.createElement('canvas');
    canvas.width = ${SIZE};
    canvas.height = ${SIZE};
    document.body.appendChild(canvas);
    const rt = await m.initWebGPU(canvas);
    const info = (await navigator.gpu.requestAdapter())?.info ?? {};
    const readbacks = {};
    for (const name of ${JSON.stringify(streams)}) {
      const stream = await (await fetch('${urlDir}/' + name + '.json')).json();
      const result = await m.executeDrp2StreamChecked(rt.device, rt.context, rt.format, stream, {
        canvas, capabilities: rt.capabilities,
        requireExplicitBindGroupLayouts: true, requireExplicitPipelineMetadata: true,
      });
      readbacks[name] = result.readbacks.map((readback) => readback.data);
    }
    return { readbacks, adapter: { vendor: info.vendor, architecture: info.architecture,
      description: info.description } };
  })()`);
  report.adapter = replay.adapter;
  for (const entry of expectations) {
    const data = replay.readbacks[entry.stream]?.[0];
    const bytes = data === undefined ? null : Buffer.from(data, 'base64');
    const actual = bytes === null ? null : pixel(bytes, entry);
    const near = (rgb) => actual !== null &&
      rgb.every((value, channel) => Math.abs(actual[channel] - value) <= entry.tolerance);
    const ok = near(entry.expected) && (entry.reject === undefined || !near(entry.reject));
    failures += ok ? 0 : 1;
    report.probes.push({ ...entry, actual, ok });
    console.log(`${ok ? 'PASS' : 'FAIL'} ${entry.stream} ${entry.label}: ` +
      `actual ${JSON.stringify(actual)} expected ${JSON.stringify(entry.expected)}` +
      (entry.reject ? ` reject ${JSON.stringify(entry.reject)}` : ''));
  }
  page.close?.();
} finally {
  server.closeAllConnections?.();
  await new Promise((resolveClose) => server.close(resolveClose));
  chrome.chrome.kill('SIGTERM');
  await waitForProcessExit(chrome.chrome);
  await removeWithRetry(chrome.userDataDir);
}
report.failures = failures;
await writeFile(output, JSON.stringify(report, null, 2) + '\n');
console.log(`${report.probes.length - failures}/${report.probes.length} probes passed; ${output}`);
process.exit(failures === 0 ? 0 : 1);
