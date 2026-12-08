#!/usr/bin/env node

// Analytic sphere coverage and world-space diffuse lighting, independent of the shader formula.
// Run after just wasm-scene-build. Browser selection flags match webgpu_browser_smoke.mjs.
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import { createHash } from 'node:crypto';
import { fileURLToPath } from 'node:url';
import {
  startStaticServer, startChrome, createPage, waitForProcessExit, removeWithRetry,
} from './webgpu_browser_smoke.mjs';

const output = resolve(process.argv.find(arg => arg.startsWith('--output='))?.slice(9) ??
  'build/webgpu-sphere-check');
const half = 0.07002075382097098;
const ordinary = {left: -half, right: half, bottom: -half, top: half, near: .1, far: 10};
const cases = [
  {id: 'small', center: [0, 0, 0], radius: .2},
  {id: 'large', center: [0, 0, 1], radius: 1},
  {id: 'offaxis', center: [.5, .2, 1], radius: .7},
  {id: 'asymmetric', center: [0, 0, 1], radius: 1,
    bounds: {...ordinary, left: -.07, right: .13, bottom: -.09, top: .11}},
  {id: 'asymmetric-offaxis', center: [.5, -.2, 1], radius: .7,
    bounds: {...ordinary, left: -.09, right: .11, bottom: -.06, top: .14}},
  {id: 'rotated', eye: [3, 2, 4], center: [.5, -.1, .2], radius: 1.5},
  // The blue sphere is fully inside the red sphere but its center is nearer the eye.
  // True surface depth must hide it in either submission order.
  {id: 'surface-depth-first', center: [0, 0, 1], radius: 1,
    nested: 'after', onlyUnlit: true},
  {id: 'surface-depth-last', center: [0, 0, 1], radius: 1,
    nested: 'before', onlyUnlit: true},
  {id: 'center-beyond-far', center: [0, 0, 1], radius: 1,
    bounds: {...ordinary, far: 1.5}, onlyUnlit: true},
  {id: 'surface-beyond-far', center: [0, 0, 1], radius: 1,
    bounds: {...ordinary, far: .5}, onlyUnlit: true, empty: true},
  {id: 'front-before-near', center: [0, 0, 1], radius: 1,
    bounds: {...ordinary, near: 1.5}, onlyUnlit: true, empty: true},
  {id: 'front-clipped-ring', center: [0, 0, 1], radius: 1,
    bounds: {...ordinary, near: 1.2, left: -12 * half, right: 12 * half,
      bottom: -12 * half, top: 12 * half}, onlyUnlit: true},
].map(item => ({eye: [0, 0, 3], target: [0, 0, 0], bounds: ordinary, ...item}));
const width = 256, height = 256;
const light = [.6, .2, .77];
const dot = (a, b) => a.reduce((sum, value, i) => sum + value * b[i], 0);
const sub = (a, b) => a.map((value, i) => value - b[i]);
const norm = v => v.map(value => value / Math.hypot(...v));
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1],
  a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const srgb = x => 255 * (x <= .0031308 ? 12.92 * x : 1.055 * x ** (1 / 2.4) - .055);

function checkPixels(fixture, rgba, lit) {
  const forward = norm(sub(fixture.target, fixture.eye));
  const right = norm(cross(forward, [0, 1, 0]));
  const up = cross(right, forward), direction = norm(light);
  const oc = sub(fixture.eye, fixture.center), b = fixture.bounds;
  const hits = new Uint8Array(width * height), expected = new Float64Array(width * height);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const sx = b.left + (x + .5) / width * (b.right - b.left);
      const sy = b.top - (y + .5) / height * (b.top - b.bottom);
      const ray = norm(right.map((v, i) => v * sx + up[i] * sy + forward[i] * b.near));
      const along = dot(oc, ray);
      const discriminant = along * along - dot(oc, oc) + fixture.radius ** 2;
      if (discriminant < 0) continue;
      const distance = -along - Math.sqrt(discriminant);
      const depth = distance * dot(ray, forward);
      if (distance <= 0 || depth < b.near || depth > b.far) continue;
      const i = y * width + x;
      hits[i] = 1;
      const normal = ray.map((v, k) => (oc[k] + distance * v) / fixture.radius);
      expected[i] = lit ? srgb(Math.max(0, dot(normal, direction))) : 255;
    }
  }
  let interior = 0, missing = 0, exterior = 0, badLight = 0, maxError = 0;
  let low = 255, high = 0;
  // Exclude the silhouette and image border by a fixed three-pixel margin.
  for (let y = 3; y < height - 3; y++) {
    for (let x = 3; x < width - 3; x++) {
      let all = true, none = true;
      for (let dy = -3; dy <= 3; dy++) {
        for (let dx = -3; dx <= 3; dx++) {
          const hit = hits[(y + dy) * width + x + dx];
          all &&= Boolean(hit); none &&= !hit;
        }
      }
      const i = y * width + x, offset = 4 * i;
      if (all) {
        interior++;
        missing += rgba[offset + 3] < 250 ? 1 : 0;
        const error = Math.abs(rgba[offset] - expected[i]);
        maxError = Math.max(maxError, error);
        badLight += error > 3 || rgba[offset + 1] > 1 || rgba[offset + 2] > 1 ? 1 : 0;
        low = Math.min(low, expected[i]); high = Math.max(high, expected[i]);
      }
      exterior += none && rgba[offset + 3] > 128 ? 1 : 0;
    }
  }
  const eligible = fixture.empty
    ? !hits.some(Boolean)
    : interior > 100 && (!lit || high - low > 60);
  return {id: fixture.id, lit, interior, missing, exterior, badLight, maxError,
    status: eligible && !missing && !exterior && !badLight ? 'PASS' : 'FAIL'};
}

await mkdir(output, {recursive: true});
const {server, baseUrl} = await startStaticServer();
const result = {status: 'INCOMPLETE', checks: [], sourceSha256: {}};
for (const path of [fileURLToPath(import.meta.url), 'web/wasm/scene.js', 'web/drp2/webgpu.js',
  'build-wasm-scene/wasm/datoviz_wasm_scene.wasm']) {
  result.sourceSha256[path] = createHash('sha256').update(await readFile(path)).digest('hex');
}
let chrome;
try {
  chrome = await startChrome();
  result.chrome = chrome.version;
  result.gpu = chrome.systemInfo?.gpu?.devices;
  for (const fixture of cases) {
    for (const lit of fixture.onlyUnlit ? [false] : [false, true]) {
      const page = await createPage(chrome.debugPort);
      try {
        await page.setDeviceMetrics(width, height, 1);
        await page.navigate(`${baseUrl}/testing/browser/blank.html`);
        const capture = await page.evaluate(`(async () => {
          const {DatovizWasmScene} = await import('/web/wasm/scene.js');
          const f = ${JSON.stringify(fixture)};
          const canvas = document.createElement('canvas');
          document.body.style.cssText = 'margin:0;padding:0';
          canvas.width = canvas.height = 256;
          canvas.style.cssText = 'width:256px;height:256px;max-width:none;display:block';
          document.body.replaceChildren(canvas);
          const scene = await DatovizWasmScene.create(canvas,
            {logicalWidth: 256, logicalHeight: 256, transparentOutput: true});
          try {
            const panel = scene.panelFull();
            scene.setCamera(panel, {eye: f.eye, target: f.target,
              near: f.bounds.near, far: f.bounds.far});
            scene.setPerspectiveBounds(panel, f.bounds);
            const sphere = scene.visual('sphere');
            sphere.setF32('position', new Float32Array(f.center), 1);
            sphere.setF32('radius', new Float32Array([f.radius]), 1);
            sphere.setRGBA8('color', new Uint8Array([255, 0, 0, 255]), 1);
            sphere.setMaterial(${lit ? JSON.stringify({model: 'phong', phong:
              {ambient: 0, diffuse: 1, specular: 0, shininess: 1}}) : "{model: 'unlit'}"});
            if (${lit}) {
              const source = scene.light({type: 'directional', direction: [${light}],
                color: [1, 1, 1], intensity: 1});
              scene.setPanelLights(panel, [source]);
            }
            if (f.nested) {
              const inside = scene.visual('sphere');
              inside.setF32('position', new Float32Array([0, 0, 1.5]), 1);
              inside.setF32('radius', new Float32Array([.1]), 1);
              inside.setRGBA8('color', new Uint8Array([0, 0, 255, 255]), 1);
              inside.setMaterial({model: 'unlit'});
              if (f.nested === 'before') scene.addVisual(panel, inside);
              scene.addVisual(panel, sphere);
              if (f.nested === 'after') scene.addVisual(panel, inside);
            } else {
              scene.addVisual(panel, sphere);
            }
            await scene.renderInitial();
            const capture = await scene.captureRgba();
            let binary = '';
            for (let i = 0; i < capture.data.length; i += 16384)
              binary += String.fromCharCode(...capture.data.subarray(i, i + 16384));
            return {width: capture.width, height: capture.height, data: btoa(binary)};
          } finally { scene.destroy(); }
        })()`);
        if (capture.width !== width || capture.height !== height)
          throw new Error(`unexpected capture extent ${capture.width}x${capture.height}`);
        if (page.errors.length || page.consoleErrors.length)
          throw new Error(JSON.stringify({errors: page.errors, consoleErrors: page.consoleErrors}));
        const rgba = Buffer.from(capture.data, 'base64');
        if (rgba.length !== 4 * width * height) throw new Error('incomplete capture');
        const check = checkPixels(fixture, rgba, lit);
        result.checks.push(check);
        await writeFile(resolve(output, `${fixture.id}-${lit ? 'lit' : 'unlit'}.rgba`), rgba);
        console.log(`${check.status} ${fixture.id} ${lit ? 'lit' : 'unlit'} ` +
          `missing=${check.missing} exterior=${check.exterior} photometry=${check.badLight}`);
      } finally { page.close(); }
    }
  }
  result.status = result.checks.every(check => check.status === 'PASS') ? 'PASS' : 'FAIL';
} finally {
  if (chrome) {
    chrome.chrome.kill('SIGTERM');
    await waitForProcessExit(chrome.chrome);
    await removeWithRetry(chrome.userDataDir);
  }
  server.closeAllConnections?.();
  await new Promise(done => server.close(done));
  await writeFile(resolve(output, 'results.json'), `${JSON.stringify(result, null, 2)}\n`);
}
if (result.status !== 'PASS') process.exitCode = 1;
