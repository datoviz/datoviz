#!/usr/bin/env node

// WebGPU paint picking: hover the live composites_polygon route in Chrome and check that the WASM
// paint pass answers with the semantic polygon IDs, through real GPU readbacks.
//
// The probe positions are figure pixels of the 1280x720 scenario, from the native direct-engine
// probe of the same scene (examples/python/gallery/composites/polygon.py). A hit reads back one
// paint token; a miss reads back an empty paint token, then runs its world-only pass, which
// answers MISS without GPU work because the panel has no world content.
//   node tools/webgpu_paint_query_check.mjs [--output=<dir>]
// Browser selection flags match webgpu_browser_smoke.mjs.
import { mkdir, writeFile } from 'node:fs/promises';
import { resolve } from 'node:path';
import {
  startStaticServer, startChrome, createPage, waitForProcessExit, removeWithRetry,
} from './webgpu_browser_smoke.mjs';

const argument = (name) =>
  process.argv.findLast((arg) => arg.startsWith(`--${name}=`))?.slice(name.length + 3);
const output = resolve(argument('output') ?? 'build/webgpu-paint-query-check');

const WIDTH = 1280;
const HEIGHT = 720;
const STATUS_HIT = 1;
const STATUS_MISS = 2;
const TARGET_ITEM = 2;
// Probe name, figure pixel and expected polygon ID (0: no paint under the cursor).
const PROBES = [
  ['holed_body', 417.71, 360.0, 10],
  ['hole', 253.13, 360.0, 0],
  ['star_center', 610.076, 360.0, 21],
  ['square_b', 870.84, 458.321, 22],
  ['empty', 870.84, 261.679, 0],
  ['square_c', 1101.679, 261.679, 23],
  ['star_again', 610.076, 360.0, 21],
];

const result = { status: 'FAIL', route: '/examples/webgpu/live.html?id=composites_polygon', probes: [] };
await mkdir(output, { recursive: true });
const { server, baseUrl } = await startStaticServer();
let chrome;
try {
  chrome = await startChrome();
  result.chrome = chrome.version;
  result.gpu = chrome.systemInfo?.gpu?.devices;
  const page = await createPage(chrome.debugPort);
  try {
    await page.navigate(`${baseUrl}${result.route}`);
    const ready = await page.waitFor(`(() => {
      const status = document.querySelector("#status");
      if (status?.classList.contains("error")) return "ERROR: " + status.textContent;
      const scene = window.__datovizWasmScene;
      return scene && scene.scene !== 0 && scene.runtime !== null &&
        scene.scenario?.id === "composites_polygon" && "ready";
    })()`, 60000);
    if (ready !== 'ready') throw new Error(String(ready));
    result.probes = await page.evaluate(`(async () => {
      const scene = window.__datovizWasmScene;
      const session = window.__datovizWasmSession;
      const Module = scene.Module;
      for (let i = 0; i < 100 && session.rendering; i++) {
        await new Promise((done) => setTimeout(done, 50));
      }
      const logical = scene.logicalSize;
      if (logical.width !== ${WIDTH} || logical.height !== ${HEIGHT}) {
        return [{ error: "logical size " + JSON.stringify(logical) }];
      }
      let emits = 0;
      const emit = Module._dvz_wasm_api_emit_query_packets;
      Module._dvz_wasm_api_emit_query_packets = (...args) => { emits++; return emit(...args); };
      const readbacks = [];
      const execute = scene._executePacketSet.bind(scene);
      scene._executePacketSet = async (label, packetSet, options) => {
        const out = await execute(label, packetSet, options);
        if (label === "query") {
          const bytes = Uint8Array.from(atob(out.readbacks?.[0]?.data ?? ""), (c) => c.charCodeAt(0));
          readbacks.push(Array.from(bytes.slice(0, 4)));
        }
        return out;
      };
      const canvas = document.querySelector("#viewport");
      const rect = canvas.getBoundingClientRect();
      const probes = ${JSON.stringify(PROBES)};
      const out = [];
      for (const [name, x, y, expected] of probes) {
        emits = 0;
        readbacks.length = 0;
        const before = scene.observedQueryResult()?.sequence ?? 0;
        scene.scenarioPointer(2, {
          clientX: rect.left + rect.width * x / ${WIDTH},
          clientY: rect.top + rect.height * y / ${HEIGHT},
          button: -1, buttons: 0, shiftKey: false, ctrlKey: false, altKey: false, metaKey: false,
        });
        await session.render();
        await scene.flushScenarioQueries();
        const q = scene.observedQueryResult();
        out.push({
          name, x, y, expected, emits, readbacks: readbacks.slice(),
          pending: Module._dvz_wasm_api_query_pending_count(scene.scene),
          active: Module._dvz_wasm_api_query_active(scene.scene),
          fresh: q !== null && q.sequence > before,
          status: q?.status, hit: q?.hit, resolvedTarget: q?.resolvedTarget,
          resolvedId: q?.resolvedId, itemId: q?.itemId, visualId: q?.visualId,
          requestId: q?.requestId,
        });
      }
      return out;
    })()`);
  } finally {
    page.close();
  }
  let ok = result.probes.length === PROBES.length && !result.probes[0].error;
  for (const probe of result.probes) {
    const hit = probe.expected !== 0;
    const token = probe.readbacks?.[0] ?? [];
    const tokenZero = token.length === 4 && token.every((b) => b === 0);
    probe.pass = probe.fresh && probe.pending === 0 && probe.active === 0 &&
      probe.readbacks.length === 1 && tokenZero === !hit &&
      (hit
        ? probe.status === STATUS_HIT && probe.hit && probe.resolvedTarget === TARGET_ITEM &&
          probe.resolvedId === String(probe.expected) && probe.visualId !== '0' && probe.emits === 1
        : probe.status === STATUS_MISS && !probe.hit && probe.resolvedId === '0' &&
          probe.emits === 2);
    ok = ok && probe.pass;
  }
  result.status = ok ? 'PASS' : 'FAIL';
} catch (error) {
  result.error = error instanceof Error ? error.stack : String(error);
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
console.log(`${result.status} webgpu paint query check`);
if (result.status !== 'PASS') process.exitCode = 1;
