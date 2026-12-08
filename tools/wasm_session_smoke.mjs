#!/usr/bin/env node

import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";
import vm from "node:vm";
import { DatovizWasmScene } from "../web/wasm/scene.js";
import { WasmSceneSession } from "../web/wasm/session.js";
import { Drp2WebGpuRuntime } from "../web/drp2/webgpu.js";

// Entry modules must parse before any host lifecycle check can reach their callbacks.
for (const name of ["examples", "live"]) {
  const source = await readFile(new URL(`../examples/webgpu/${name}.js`, import.meta.url), "utf8");
  const withoutImports = source.replace(/^import[\s\S]*?from\s+["'][^"']+["'];\s*/gm, "");
  new vm.Script(withoutImports, { filename: `${name}.js` });
}

function deferred() {
  let resolve;
  let reject;
  const promise = new Promise((ok, fail) => { resolve = ok; reject = fail; });
  return { promise, resolve, reject };
}

async function until(predicate, label) {
  for (let i = 0; i < 100; ++i) {
    if (predicate()) return;
    await Promise.resolve();
  }
  assert.fail(label);
}

async function drain() {
  for (let i = 0; i < 30; ++i) await Promise.resolve();
}

const originalExecute = Drp2WebGpuRuntime.prototype.executePacketSet;
try {
  const events = [];
  Drp2WebGpuRuntime.prototype.executePacketSet = async function (packets) {
    events.push(`new-execute:${packets.id}`);
    this.stream = { commands: [], id: packets.id };
    return { readbacks: [] };
  };
  for (const operation of ["packet", "capture"]) {
    for (const recovery of [false, true]) {
      events.length = 0;
      const gate = deferred();
      const scene = new DatovizWasmScene({
        _dvz_wasm_api_runtime_reset() { events.push("producer-reset"); return 0; },
      }, { device: {}, context: {}, format: "rgba8unorm" }, {}, 1, 2);
      scene.runtime = {
        destroy() { events.push("old-destroy"); },
        async executePacketSet() { events.push("old-start"); await gate.promise; events.push("old-end"); },
        async captureRgba() { events.push("old-start"); await gate.promise; events.push("old-end"); return "rgba"; },
      };
      scene.emitPackets = () => { events.push("emit"); return { id: "initial" }; };
      const prior = operation === "packet"
        ? scene._executePacketSet("query", {}) : scene.captureRgba();
      await until(() => events.includes("old-start"), "old execution starts");
      const replacement = recovery ? scene.recoverRuntime() : scene.renderInitial();
      await drain();
      assert.deepEqual(events, ["old-start"], "replacement has no effects before old execution completes");
      gate.resolve();
      await prior;
      const stream = await replacement;
      assert.equal(stream.id, "initial");
      assert(events.indexOf("old-end") < events.indexOf("old-destroy"));
      assert(events.indexOf("old-destroy") < events.indexOf("new-execute:initial"));
      assert.equal(events.includes("producer-reset"), recovery);
    }
  }

  // A rejected earlier executor must release the owner chain for recovery.
  const scene = new DatovizWasmScene({ _dvz_wasm_api_runtime_reset: () => 0 },
    { device: {}, context: {}, format: "rgba8unorm" }, {}, 1, 2);
  scene.runtime = { destroy() {}, executePacketSet: async () => { throw new Error("old failure"); } };
  scene.emitPackets = () => ({ id: "recovered" });
  await assert.rejects(scene._executePacketSet("old", {}), /old failure/);
  assert.equal((await scene.recoverRuntime()).id, "recovered");

  // Concurrent initial requests reserve the chain before any replacement effects.
  const gate = deferred();
  let active = 0;
  let calls = 0;
  Drp2WebGpuRuntime.prototype.executePacketSet = async function () {
    assert.equal(active++, 0, "initial packet bodies do not overlap");
    if (++calls === 1) await gate.promise;
    --active;
    this.stream = { commands: [] };
  };
  const first = scene.renderInitial();
  const second = scene.renderInitial();
  await until(() => calls === 1, "first initial starts");
  await drain();
  assert.equal(calls, 1);
  gate.resolve();
  await Promise.all([first, second]);
  assert.equal(calls, 2);
} finally {
  Drp2WebGpuRuntime.prototype.executePacketSet = originalExecute;
}

class Canvas {}
globalThis.HTMLCanvasElement = Canvas;
let nextRaf = 1;
const rafs = new Map();
globalThis.requestAnimationFrame = (callback) => { const id = nextRaf++; rafs.set(id, callback); return id; };
globalThis.cancelAnimationFrame = (id) => rafs.delete(id);
function stubScene(events, label, renderGate = null) {
  return {
    runtime: {}, _runtimeExecution: Promise.resolve(), scenario: { fps: 60 }, gpu: {},
    _queueRuntimeExecution: DatovizWasmScene.prototype._queueRuntimeExecution,
    resize() {}, attachControllerInput() {}, attachResizeObserver() {},
    scenarioFrame() { events.push(`${label}-tick`); },
    async renderIncremental() {
      events.push(`${label}-render`);
      if (renderGate) await renderGate.promise;
      return { commands: [] };
    },
    async recoverRuntime() { events.push(`${label}-recover`); return { commands: [] }; },
    destroy() { events.push(`${label}-destroy`); },
  };
}

for (const action of ["load", "recover", "destroy"]) {
  const events = [];
  const gate = deferred();
  const session = new WasmSceneSession({ canvas: new Canvas() });
  const old = stubScene(events, "old", gate);
  session.scene = old;
  session.demo = { build() {} };
  session._createScene = async () => {
    events.push("new-create");
    session.scene = stubScene(events, "new");
  };
  const rendering = session.render();
  await until(() => events.includes("old-render"), "old session render starts");
  const next = action === "load" ? session.load({ build() {} })
    : action === "recover" ? session.recoverAfterRenderError(new Error("recover")) : session.destroy();
  await drain();
  assert.deepEqual(events, ["old-render"], `${action} waits for full owner render`);
  gate.resolve();
  await Promise.all([rendering, next]);
  assert.deepEqual(events, action === "load" ? ["old-render", "old-destroy", "new-create", "new-render"]
    : action === "recover" ? ["old-render", "old-recover"] : ["old-render", "old-destroy"]);
}

// A failed render does not strand a later load on a rejected queue tail.
{
  const events = [];
  const gate = deferred();
  const session = new WasmSceneSession({ canvas: new Canvas() });
  session.scene = stubScene(events, "old", gate);
  session.demo = { build() {} };
  const rendering = session.render();
  const rejected = assert.rejects(rendering, /old failure/);
  await until(() => events.includes("old-render"), "failing old render starts");
  const switching = session.load(null);
  gate.reject(new Error("old failure"));
  await rejected;
  await switching;
  assert.deepEqual(events, ["old-render", "old-destroy"]);
}

// A directly queued capture is also settled before session replacement.
{
  const events = [];
  const gate = deferred();
  const session = new WasmSceneSession({ canvas: new Canvas() });
  session.scene = stubScene(events, "old");
  session.scene._runtimeExecution = gate.promise;
  const destroying = session.destroy();
  await drain();
  assert.deepEqual(events, []);
  gate.resolve();
  await destroying;
  assert.deepEqual(events, ["old-destroy"]);
}

// An animation callback already awaiting a render must neither rearm nor recover after a switch.
for (const fail of [false, true]) {
  rafs.clear();
  const events = [];
  const gate = deferred();
  const session = new WasmSceneSession({ canvas: new Canvas() });
  session.scene = stubScene(events, "old", gate);
  session.demo = { build() {}, animate: true };
  session.startAnimationLoop();
  const [id, tick] = [...rafs][0];
  rafs.delete(id);
  tick(0);
  await until(() => events.includes("old-render"), "animation render starts");
  const switching = session.load(null);
  if (fail) gate.reject(new Error("old render failed")); else gate.resolve();
  await switching;
  await drain();
  assert.equal(rafs.size, 0, "stale callback cannot rearm");
  assert(!events.includes("old-recover"), "stale failure cannot recover a switched scene");
}

// Execute the actual viewer closure with DOM/session stubs, rather than a copied queue model.
{
  const events = [];
  const elements = new Map();
  const callbacks = new Map();
  const element = (id) => ({
    value: "a", style: { setProperty() {}, removeProperty() {} },
    appendChild() {}, addEventListener(type, cb) { callbacks.set(`${id}:${type}`, cb); },
  });
  for (const id of ["status", "viewport", "stream-name", "stream-select", "play-toggle", "frame-info"])
    elements.set(`#${id}`, element(id));
  let resize;
  let gate = null;
  let active = false;
  let overlapAttempts = 0;
  class DemoSession {
    async loadStream(name) {
      if (active) ++overlapAttempts;
      assert(!active, "viewer load cannot overlap an unfinished render");
      events.push(`load:${name}`);
      this.config = { name }; this.streamName = name; this.stream = { name };
      this.runtime = { frames: [{ t: 0 }, { t: 1 }] };
    }
    frameCount() { return 2; }
    frameTime(i) { return i; }
    async render() {
      assert(!active); active = true;
      events.push("render-start");
      try { if (gate) await gate.promise; } finally { active = false; }
      events.push("render-end");
      return { readbacks: [] };
    }
  }
  const sandbox = vm.createContext({
    console, URL, URLSearchParams, performance,
    document: { querySelector: (id) => elements.get(id), createElement: () => element("option") },
    window: { location: { search: "?stream=a", href: "https://example.test/?stream=a" }, history: { replaceState() {} } },
    STREAMS: [{ name: "a", label: "a" }, { name: "b", label: "b" }],
    WebGpuDemoSession: DemoSession, initWebGPU: async () => ({}),
    streamConfigByName: (name) => ({ name }), streamSourceName: (cfg) => cfg.name,
    ResizeObserver: class { constructor(cb) { resize = cb; } observe() {} },
    requestAnimationFrame: globalThis.requestAnimationFrame, cancelAnimationFrame: globalThis.cancelAnimationFrame,
  });
  const source = (await readFile(new URL("../examples/webgpu/stream_viewer.js", import.meta.url), "utf8"))
    .replace(/^import \{[\s\S]*?from "[^"\n]+";\n/, "")
    .replace(/\nmain\(\);\s*$/, "\nglobalThis.done = main();\n");
  vm.runInContext(source, sandbox);
  await sandbox.done;
  gate = deferred();
  resize();
  await until(() => active, "viewer render starts");
  elements.get("#stream-select").value = "b";
  callbacks.get("stream-select:change")();
  await drain();
  assert.equal(overlapAttempts, 0, "dropdown must not enter load during old render");
  assert.equal(events.filter((e) => e.startsWith("load:")).length, 1);
  gate.resolve();
  await until(() => events.includes("load:b"), "viewer switch proceeds after render");
  await drain();
  assert.equal(events[events.indexOf("load:b") - 1], "render-end");
  assert(!elements.get("#status").textContent?.includes("overlap"));
}
console.log("PASS WASM scene/session/viewer owner sequencing");
