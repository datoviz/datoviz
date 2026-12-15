#!/usr/bin/env node

// Deterministic fake-device checks for WebGPU device ownership, generation fencing, and loss
// replacement in web/drp2/device.js, web/wasm/scene.js, and web/wasm/session.js. This is not
// real-browser loss evidence.

import assert from "node:assert/strict";
import { WebGpuDeviceController, WebGpuDeviceError } from "../web/drp2/device.js";
import { DatovizWasmScene } from "../web/wasm/scene.js";
import { WasmSceneSession } from "../web/wasm/session.js";
import { Drp2WebGpuRuntime } from "../web/drp2/webgpu.js";

function deferred() {
  let resolve;
  let reject;
  const promise = new Promise((ok, fail) => { resolve = ok; reject = fail; });
  return { promise, resolve, reject };
}

async function drain(n = 60) {
  for (let i = 0; i < n; ++i) await Promise.resolve();
}

async function until(predicate, label) {
  for (let i = 0; i < 200; ++i) {
    if (predicate()) return;
    await new Promise((resolve) => setTimeout(resolve, 0));
  }
  assert.fail(label);
}

let nextDeviceId = 0;
function fakeDevice() {
  const lost = deferred();
  const device = {
    id: ++nextDeviceId, destroyed: 0, isLost: false, listeners: new Map(), limits: {},
    lost: lost.promise,
    lose(reason = "unknown") { this.isLost = true; lost.resolve({ reason, message: "injected loss" }); },
    destroy() { this.destroyed++; },
    addEventListener(type, cb) { this.listeners.set(type, cb); },
    removeEventListener(type) { this.listeners.delete(type); },
  };
  return device;
}

function fakeGpu(device = fakeDevice(), context = null) {
  return {
    device,
    context: context ?? { configured: null, configure(c) { this.configured = c.device; }, unconfigure() {} },
    format: "rgba8unorm",
    capabilities: {},
  };
}

class Canvas {
  constructor() { this.width = 4; this.height = 4; this.clientWidth = 4; this.clientHeight = 4; }
  getBoundingClientRect() { return { width: 4, height: 4, left: 0, top: 0 }; }
}
Canvas.prototype.getContext = function getContext() {
  this.context ??= { configured: null, configure(c) { this.configured = c.device; } };
  return this.context;
};
globalThis.HTMLCanvasElement = Canvas;
// Owned devices are acquired through the real initWebGPU() path against this fake navigator.gpu.
let acquireImpl = async () => fakeGpu();
Object.defineProperty(globalThis, "navigator", {
  configurable: true,
  value: {
    gpu: {
      async requestAdapter() {
        return { limits: {}, requestDevice: async () => (await acquireImpl()).device };
      },
      getPreferredCanvasFormat: () => "rgba8unorm",
    },
  },
});
globalThis.window = { devicePixelRatio: 1 };
let nextRaf = 1;
const rafs = new Map();
globalThis.requestAnimationFrame = (cb) => { const id = nextRaf++; rafs.set(id, cb); return id; };
globalThis.cancelAnimationFrame = (id) => rafs.delete(id);

function stubScene(gpu, log) {
  return {
    gpu, runtime: {}, scenario: { fps: 60 }, _runtimeExecution: Promise.resolve(),
    _queueRuntimeExecution: DatovizWasmScene.prototype._queueRuntimeExecution,
    resize() {}, attachControllerInput(cb) { this.onInput = cb; }, attachResizeObserver(cb) { this.onResize = cb; },
    scenarioFrame() { log.push("tick"); },
    async renderIncremental() {
      log.push(`render:${this.gpu.device.id}`);
      if (this.gpu.device.isLost) throw new Error("GPU device lost");
      return { commands: [] };
    },
    async _replaceDevice(next) {
      log.push(`replace:${next.device.id}`);
      if (this.failReplace?.(next)) throw new Error("replacement frame failed");
      this.gpu = next;
      return { commands: [] };
    },
    destroy() { log.push("scene-destroy"); },
  };
}

const originalCreate = DatovizWasmScene.create;
async function makeSession(options = {}) {
  const log = [];
  const statuses = [];
  const acquired = [];
  const acquire = options.acquire ?? (async () => {
    const gpu = fakeGpu();
    acquired.push(gpu);
    return gpu;
  });
  DatovizWasmScene.create = async (_canvas, createOptions) => stubScene(createOptions.gpu, log);
  acquireImpl = acquire;
  const session = new WasmSceneSession({
    canvas: new Canvas(),
    status: (message, error) => statuses.push({ message, error: error === true }),
    ...options.session,
  });
  session._deviceLossProbeMs = 5;
  await session.load({ build() {}, label: "fake", animate: options.animate === true });
  return { session, log, statuses, acquired };
}

const results = [];
function pass(name) { results.push(name); }
const auditFailures = [];
// Set DVZ_LIFECYCLE_CONTINUE=1 to report each audit check separately instead of stopping.
async function auditCheck(name, fn) {
  try {
    await fn();
    pass(name);
  } catch (error) {
    if (process.env.DVZ_LIFECYCLE_CONTINUE !== "1") throw error;
    auditFailures.push(name);
    console.log(`FAIL - ${name}: ${error.message.split("\n")[0]}`);
  }
}

try {
  // 1. Owned loss: a distinct device is acquired; the old device is never reused for rendering.
  {
    const { session, log, acquired } = await makeSession();
    const old = session.gpu.device;
    assert.equal(session._device.owned, true);
    assert.equal(session._device.generation, 1);
    old.lose();
    await until(() => log.includes(`replace:${acquired[1]?.device.id}`), "owned replacement runs");
    await session.renderQueue;
    assert.equal(acquired.length, 2);
    assert.notEqual(session.gpu.device, old);
    assert.equal(session.scene.gpu.device, acquired[1].device);
    assert.equal(session._device.generation, 2);
    assert.equal(old.destroyed, 1, "lost owned device is released");
    await session.render();
    assert.equal(log.at(-1), `render:${acquired[1].device.id}`);
    pass("owned loss acquires a distinct device and renders on it");

    // 2. Late callbacks from an obsolete generation are ignored: replace explicitly while the
    // device still looks healthy, then deliver its loss and validation error afterwards.
    const healthy = session.gpu.device;
    const healthyListener = healthy.listeners.get("uncapturederror");
    await session.replaceDevice();
    assert.equal(acquired.length, 3);
    assert.equal(session._device.generation, 3);
    healthy.lose();
    healthyListener({ error: new Error("late") });
    old.lose();
    await session.recoverAfterRenderError(new Error("late render error"), { generation: 2 });
    await drain();
    await session.renderQueue;
    assert.equal(acquired.length, 3, "late callbacks do not trigger recovery");
    assert.equal(session._device.lastError, null, "late validation error is not recorded");
    assert.equal(session._device.lostInfo, null, "late loss does not mark the current generation");
    assert.equal(session._device.isLost(), false);
    pass("late loss/error/render-failure callbacks from old generation are ignored");

    // 3. Intentional disposal destroys the owned device without recovery.
    const current = session.gpu.device;
    await session.destroy();
    assert.equal(current.destroyed, 1);
    current.lose("destroyed");
    await drain();
    assert.equal(acquired.length, 3, "disposal does not recover");
    assert(log.includes("scene-destroy"));
    pass("owned disposal destroys device without recovery");
  }

  // 4. Concurrent loss reports, render requests, resize, input and animation: one recovery owner.
  {
    rafs.clear();
    const gate = deferred();
    const acquired = [];
    let acquireCalls = 0;
    const { session, log } = await makeSession({
      animate: true,
      acquire: async () => {
        acquireCalls++;
        if (acquireCalls > 1) await gate.promise;
        const gpu = fakeGpu();
        acquired.push(gpu);
        return gpu;
      },
    });
    assert.equal(rafs.size, 1, "animation loop is armed");
    const old = session.gpu.device;
    old.lose();
    session.requestRender();
    session.scene.onResize();
    session.scene.onInput();
    const viaError = session.recoverAfterRenderError(new Error("lost"));
    await until(() => acquireCalls === 2, "replacement acquisition starts");
    assert.equal(rafs.size, 0, "animation is quiesced during recovery");
    for (const [id, tick] of [...rafs]) { rafs.delete(id); tick(16); }
    gate.resolve();
    await viaError;
    await session.renderQueue;
    await drain();
    assert.equal(acquireCalls, 2, "one recovery transaction");
    assert.equal(log.filter((e) => e.startsWith("replace:")).length, 1);
    assert.equal(log.filter((e) => e === `render:${old.id}`).length, 1, "only the initial frame used the old device");
    assert.equal(rafs.size, 1, "exactly one animation loop after recovery");
    await session.destroy();
    assert.equal(rafs.size, 0);
    pass("concurrent loss/render/resize/input/animation recover once with one animation loop");
  }

  // 5. Disposal during acquisition: the late replacement is destroyed and never installed.
  {
    const gate = deferred();
    let calls = 0;
    let late = null;
    const { session, log } = await makeSession({
      acquire: async () => {
        calls++;
        if (calls > 1) {
          await gate.promise;
          late = fakeGpu();
          return late;
        }
        return fakeGpu();
      },
    });
    session.gpu.device.lose();
    await until(() => calls === 2, "acquisition starts");
    const destroying = session.destroy();
    gate.resolve();
    await destroying;
    await drain();
    assert(late !== null);
    assert.equal(late.device.destroyed, 1, "late owned replacement is destroyed");
    assert(!log.some((e) => e.startsWith("replace:")), "disposed scene is not resurrected");
    pass("disposal during acquisition does not resurrect the session");
  }

  // 6. Bounded retries, terminal diagnostic, explicit retry.
  {
    let fail = true;
    let calls = 0;
    const { session, statuses, log } = await makeSession({
      acquire: async () => {
        calls++;
        if (calls > 1 && fail) throw new Error("no adapter");
        return fakeGpu();
      },
    });
    session.gpu.device.lose();
    await until(() => session.deviceFailure !== null, "terminal failure recorded");
    assert.equal(calls, 4, "initial + 3 bounded attempts");
    assert(session.deviceFailure instanceof WebGpuDeviceError);
    assert.equal(session.deviceFailure.terminal, true);
    assert.match(statuses.at(-1).message, /no adapter.*replaceDevice\(\) to retry/);
    assert.equal(statuses.at(-1).error, true);
    session.requestRender();
    await drain();
    await session.renderQueue;
    assert.equal(calls, 4, "render requests do not loop recovery");
    fail = false;
    await session.replaceDevice();
    assert.equal(session.deviceFailure, null);
    assert(log.some((e) => e.startsWith("replace:")));
    await session.destroy();
    pass("acquisition failures are bounded, terminal, and explicitly retryable");
  }

  // 7. Acquisition timeout is bounded.
  {
    let calls = 0;
    const { session } = await makeSession({
      session: { deviceRecoveryTimeoutMs: 10, maxDeviceRecoveryAttempts: 2 },
      acquire: () => (++calls === 1 ? fakeGpu() : new Promise(() => {})),
    });
    session.gpu.device.lose();
    await until(() => session.deviceFailure !== null, "timeout becomes terminal");
    assert.equal(calls, 3);
    assert.match(session.deviceFailure.message, /timed out/);
    await session.destroy();
    pass("hung acquisition times out with bounded attempts");
  }

  // 8. Borrowed device: never destroyed; loss without a callback is terminal; explicit replacement.
  {
    const borrowed = fakeGpu();
    let acquireCalls = 0;
    const { session, log } = await makeSession({
      session: { gpu: borrowed },
      acquire: async () => { acquireCalls++; return fakeGpu(); },
    });
    assert.equal(session._device.owned, false);
    borrowed.device.lose();
    await until(() => session.deviceFailure !== null, "borrowed loss is terminal");
    assert.equal(session.deviceFailure.kind, "borrowed_lost");
    assert.equal(acquireCalls, 0, "Datoviz does not take ownership of a borrowed replacement");
    const supplied = fakeGpu();
    await session.replaceDevice(supplied);
    assert.equal(session.scene.gpu, supplied);
    assert.equal(session._device.owned, false);
    await session.destroy();
    assert.equal(borrowed.device.destroyed, 0, "borrowed device never destroyed");
    assert.equal(supplied.device.destroyed, 0, "borrowed replacement never destroyed");
    assert(log.includes(`replace:${supplied.device.id}`));
    pass("borrowed devices are never destroyed and need explicit replacement");
  }
  {
    const borrowed = fakeGpu();
    const supplied = fakeGpu();
    const requests = [];
    const { session } = await makeSession({
      session: { gpu: borrowed, replaceDevice: async (info) => { requests.push(info); return supplied; } },
    });
    borrowed.device.lose();
    await until(() => session.scene.gpu === supplied, "callback replacement installed");
    assert.equal(requests.length, 1);
    assert.equal(requests[0].gpu, borrowed);
    assert.equal(requests[0].generation, 1);
    await session.destroy();
    assert.equal(borrowed.device.destroyed + supplied.device.destroyed, 0);
    pass("borrowed replaceDevice callback supplies the replacement once");
  }

  // 9. Validation errors are recorded, not treated as loss.
  {
    const { session, acquired } = await makeSession();
    session.gpu.device.listeners.get("uncapturederror")({ error: new Error("bad bind group") });
    await drain();
    assert.equal(session._device.lastError.kind, "validation");
    assert.equal(session._device.lastError.generation, 1);
    assert.equal(acquired.length, 1);
    await session.destroy();
    pass("validation errors are classified separately from loss");
  }

  // 10. A failed replacement frame retries on a fresh device; the failed one is released.
  {
    const { session, acquired } = await makeSession();
    let failures = 1;
    session.scene.failReplace = () => failures-- > 0;
    session.gpu.device.lose();
    await until(() => acquired.length === 3 && session.scene.gpu.device === acquired[2].device, "second attempt installs");
    await session.renderQueue;
    assert.equal(acquired[1].device.destroyed, 1, "failed owned replacement released");
    assert.equal(session.deviceFailure, null);
    await session.destroy();
    pass("replacement frame failure retries on a new generation");
  }

  // 14. Borrowed gpu objects are never mutated, even through loss and explicit replacement.
  {
    const borrowed = Object.freeze(fakeGpu());
    const supplied = Object.freeze(fakeGpu());
    const keys = Object.keys(borrowed).join();
    const { session } = await makeSession({ session: { gpu: borrowed } });
    borrowed.device.lose();
    await until(() => session.deviceFailure !== null, "borrowed loss is terminal");
    await session.replaceDevice(supplied);
    assert.equal(session.scene.gpu, supplied);
    assert.equal(Object.keys(borrowed).join(), keys);
    assert.equal(Object.keys(supplied).join(), keys);
    await session.destroy();
    assert.equal(borrowed.device.destroyed + supplied.device.destroyed, 0);
    pass("frozen borrowed gpu objects survive loss, replacement and disposal unmodified");
  }

  // 15. Concurrent explicit replacements run in call order; none is dropped or merged.
  {
    const borrowed = fakeGpu();
    const b = fakeGpu();
    const c = fakeGpu();
    const { session, log } = await makeSession({ session: { gpu: borrowed } });
    await Promise.all([session.replaceDevice(b), session.replaceDevice(c)]);
    assert.equal(session.scene.gpu, c);
    assert.equal(session._device.generation, 3);
    assert.deepEqual(log.filter((e) => e.startsWith("replace:")), [`replace:${b.device.id}`, `replace:${c.device.id}`]);
    await session.destroy();
    assert.equal(borrowed.device.destroyed + b.device.destroyed + c.device.destroyed, 0);
    pass("concurrent explicit replacements are serialized in call order");
  }

  // 16. A loss reported for the generation an explicit replacement is retiring does not replace
  // the new device a second time.
  {
    const { session, acquired, log } = await makeSession();
    const gate = deferred();
    const original = session.scene._replaceDevice;
    session.scene._replaceDevice = async function (next) { await gate.promise; return original.call(this, next); };
    const old = session.gpu.device;
    const explicit = session.replaceDevice();
    await until(() => acquired.length === 2, "explicit acquisition done");
    old.lose();
    await drain();
    gate.resolve();
    await explicit;
    await session.renderQueue;
    await drain();
    assert.equal(acquired.length, 2, "late loss of retired device does not re-replace");
    assert.equal(log.filter((e) => e.startsWith("replace:")).length, 1);
    // A loss transaction that reaches the queue while its generation is healthy is a no-op.
    const before = acquired.length;
    await session._recoverDevice(session._device.generation);
    assert.equal(acquired.length, before, "healthy generation is not replaced by a loss transaction");
    await session.destroy();
    pass("loss of the retiring generation during explicit replacement is ignored");
  }

  // 17. Invalid or failed explicit replacement leaves a healthy device in service.
  {
    rafs.clear();
    let fail = false;
    const { session, log } = await makeSession({
      animate: true,
      acquire: async () => {
        if (fail) throw new Error("adapter busy");
        return fakeGpu();
      },
    });
    const healthy = session.gpu;
    await assert.rejects(session.replaceDevice(healthy), /distinct GPUDevice/);
    await assert.rejects(session.replaceDevice({ device: fakeDevice() }), /context and format/);
    assert.equal(session.deviceFailure, null);
    fail = true;
    await assert.rejects(session.replaceDevice(), /adapter busy/);
    assert.equal(session.deviceFailure, null, "healthy device failure is not terminal");
    assert.equal(session._device.generation, 1);
    assert.equal(session.gpu, healthy);
    assert.equal(healthy.device.destroyed, 0);
    assert.equal(rafs.size, 1, "animation resumes on the healthy device");
    await session.render();
    assert.equal(log.at(-1), `render:${healthy.device.id}`);
    await session.destroy();
    pass("invalid or failed explicit replacement keeps the healthy device");
  }

  // 18. destroy() during the first device acquisition destroys that device and creates no scene.
  {
    const gate = deferred();
    let late = null;
    const log = [];
    DatovizWasmScene.create = async (_canvas, createOptions) => stubScene(createOptions.gpu, log);
    acquireImpl = async () => { await gate.promise; late = fakeGpu(); return late; };
    const session = new WasmSceneSession({ canvas: new Canvas() });
    const loading = session.load({ build() {}, label: "fake" });
    await drain();
    const destroying = session.destroy();
    gate.resolve();
    assert.equal(await loading, null);
    await destroying;
    assert.equal(late.device.destroyed, 1);
    assert.deepEqual(log, [], "no scene is created or rendered after disposal");
    late.device.lose();
    await drain();
    pass("disposal during first acquisition releases the device without a scene");
  }

  // 19. An obsolete render failure that completes after loss shares the single recovery.
  {
    const { session, acquired, log } = await makeSession();
    const gate = deferred();
    const original = session.scene.renderIncremental;
    session.scene.renderIncremental = async function () {
      log.push("slow-render");
      await gate.promise;
      return original.call(this);
    };
    session.requestRender();
    await until(() => log.includes("slow-render"), "slow render starts");
    session.gpu.device.lose();
    await drain();
    gate.resolve();
    await until(() => acquired.length === 2 && session._deviceRecovery === null, "recovered");
    await session.renderQueue;
    await drain();
    await new Promise((resolve) => setTimeout(resolve, 20));
    assert.equal(acquired.length, 2, "obsolete render failure triggers no extra recovery");
    assert.equal(session._device.generation, 2);
    await session.destroy();
    pass("obsolete in-flight render failure does not start a second recovery");
  }

  // 11. Real DatovizWasmScene.replaceDevice: canvas configuration and runtime use the new device.
  {
    const originalExecute = Drp2WebGpuRuntime.prototype.executePacketSet;
    const devices = [];
    Drp2WebGpuRuntime.prototype.executePacketSet = async function () {
      devices.push(this.device);
      this.stream = { commands: [] };
      return { readbacks: [] };
    };
    try {
      const events = [];
      const context = { configured: null, configure(c) { this.configured = c.device; } };
      const a = fakeGpu(fakeDevice(), context);
      const b = fakeGpu(fakeDevice(), context);
      const scene = new DatovizWasmScene({
        _dvz_wasm_api_runtime_reset() { events.push("reset"); return 0; },
        _dvz_wasm_api_resize() { return 0; },
      }, a, new Canvas(), 1, 2);
      scene.emitPackets = () => ({ id: "initial" });
      await scene.renderInitial();
      assert.equal(devices.at(-1), a.device);
      const oldRuntime = scene.runtime;
      await scene._replaceDevice(b);
      assert.notEqual(scene.runtime, oldRuntime);
      assert.equal(scene.runtime.device, b.device, "runtime rebuilt on replacement device");
      assert.equal(devices.at(-1), b.device);
      assert.equal(context.configured, b.device, "canvas configured for replacement device");
      assert.deepEqual(events, ["reset"]);
      await assert.rejects(scene._replaceDevice(b), /distinct GPUDevice/);
      const c = fakeGpu(fakeDevice(), context);
      c.capabilities = { max_texture_dimension_2d: 1 };
      await assert.rejects(scene._replaceDevice(c), /capabilities differ/);
      pass("scene _replaceDevice reconfigures canvas and rebuilds runtime on new device");
    } finally {
      Drp2WebGpuRuntime.prototype.executePacketSet = originalExecute;
    }
  }

  // 12. A query readback from a replaced runtime is not resolved into the scene.
  {
    let resolved = 0;
    const Module = {
      _dvz_wasm_api_query_pending_count: () => (resolved === 0 ? 1 : 0),
      _dvz_wasm_api_diagnostic_count: () => 0,
      _dvz_wasm_api_emit_query_packets: () => 0,
      _dvz_wasm_api_query_active: () => 1,
      _dvz_wasm_api_query_readback_size: () => 4,
      _dvz_wasm_api_query_resolve: () => { resolved++; return 0; },
      _malloc: () => 8, _free() {}, HEAPU8: new Uint8Array(64),
    };
    const scene = new DatovizWasmScene(Module, fakeGpu(), new Canvas(), 1, 2);
    scene.scenario = { id: "q" };
    scene._currentPacketSet = () => ({});
    scene._releaseCurrentArtifact = (p) => p;
    const replacement = { name: "replacement" };
    scene.runtime = {
      async executePacketSet() {
        // Simulate a device replacement landing while the readback is in flight.
        scene.runtime = replacement;
        return { readbacks: [{ data: "AAAAAA==" }] };
      },
    };
    assert.equal(await scene.flushScenarioQueries(), 0);
    assert.equal(resolved, 0, "stale readback not published");
    pass("stale query readback is discarded after runtime replacement");
  }

  // 13. Controller: stale generation replace is rejected; disposed controller rejects work.
  {
    const controller = new WebGpuDeviceController({ acquire: async () => fakeGpu() });
    await controller.ensure();
    await controller.replace(1);
    await assert.rejects(controller.replace(1), (e) => e.kind === "stale");
    controller.dispose();
    await assert.rejects(controller.ensure(), (e) => e.kind === "disposed");
    pass("controller rejects stale generations and post-disposal work");
  }

  // 20. A render requested before a replacement but executed on the replacement reports its
  // ordinary failure against the generation it ran on, so runtime recovery still happens.
  await auditCheck('render errors are attributed to the generation they ran on', async () => {
    const gate = deferred();
    let calls = 0;
    const { session, log, statuses } = await makeSession({
      acquire: async () => {
        if (++calls > 1) await gate.promise;
        return fakeGpu();
      },
    });
    let recovered = 0;
    session.scene.recoverRuntime = async () => { recovered++; return { commands: [] }; };
    session.gpu.device.lose();
    await until(() => session._deviceRecovery !== null, "loss recovery starts");
    // Requested while generation 1 is current; runs after the replacement installs generation 2.
    session.requestRender();
    const renderIncremental = session.scene.renderIncremental;
    let failOnce = true;
    session.scene.renderIncremental = async function () {
      if (failOnce && this.gpu.device.id !== undefined && session._device.generation === 2) {
        failOnce = false;
        throw new Error("ordinary runtime failure on the replacement");
      }
      return await renderIncremental.call(this);
    };
    gate.resolve();
    await until(() => !session.rendering && session._deviceRecovery === null, "render loop settles");
    await session.renderQueue;
    assert.equal(failOnce, false, "the replacement render failed once");
    assert.equal(recovered, 1, "the current-generation runtime failure is recovered");
    assert(log.length > 0 && statuses.length > 0);
    await session.destroy();
  });


  // 21. An owned acquisition that resolves after its timeout is destroyed, not leaked.
  await auditCheck('late owned acquisitions after timeout are destroyed; borrowed ones are not', async () => {
    const late = deferred();
    const lateGpu = fakeGpu();
    const controller = new WebGpuDeviceController({
      acquireTimeoutMs: 5,
      acquire: async () => await late.promise,
    });
    await assert.rejects(controller.ensure(), (e) => e.kind === "acquire_timeout");
    late.resolve(lateGpu);
    await drain();
    assert.equal(lateGpu.device.destroyed, 1, "late owned device is released");
    assert.equal(controller.gpu, null);
    // A late borrowed replacement belongs to the caller and is never destroyed.
    const borrowedLate = deferred();
    const borrowed = fakeGpu();
    const lateBorrowed = fakeGpu();
    const borrowedController = new WebGpuDeviceController({
      gpu: borrowed,
      acquireTimeoutMs: 5,
      replaceDevice: async (info) => {
        seenSignal = info.signal;
        return await borrowedLate.promise;
      },
    });
    let seenSignal = null;
    await assert.rejects(borrowedController.replace(1), (e) => e.kind === "acquire_timeout");
    assert.equal(seenSignal?.aborted, true, "the borrowed callback is told Datoviz stopped waiting");
    assert.equal(seenSignal.reason?.kind, "acquire_timeout");
    borrowedLate.resolve(lateBorrowed);
    await drain();
    assert.equal(lateBorrowed.device.destroyed, 0);
    assert.equal(borrowed.device.destroyed, 0);
    assert.equal(borrowedController.gpu, borrowed, "the late borrowed gpu is not installed");
    assert.equal(borrowedController.lastLateResult?.owned, false, "late borrowed result is reported");
    assert.match(borrowedController.lastLateResult.message, /caller keeps ownership/);
  });


  // 22. An explicit replacement with incompatible capabilities is rejected before the healthy
  // owned device is destroyed or the generation advances.
  await auditCheck('incompatible replacements are rejected before the current device is released', async () => {
    rafs.clear();
    const { session, log } = await makeSession({ animate: true });
    const healthy = session.gpu;
    const incompatible = fakeGpu();
    incompatible.capabilities = { max_bind_groups: 2 };
    await assert.rejects(session.replaceDevice(incompatible), (e) => e.kind === "incompatible");
    assert.equal(healthy.device.destroyed, 0, "healthy owned device is kept");
    assert.equal(session._device.generation, 1);
    assert.equal(session._device.gpu, healthy);
    assert.equal(session.gpu, healthy);
    assert.equal(session.deviceFailure, null);
    assert.equal(incompatible.device.destroyed, 0, "caller-owned gpu is not destroyed");
    assert.equal(rafs.size, 1, "animation resumes on the healthy device");
    await session.render();
    assert.equal(log.at(-1), `render:${healthy.device.id}`);
    // An acquired owned replacement with other capabilities is released, not installed.
    const acquiredIncompatible = fakeGpu();
    // initWebGPU() derives capabilities from the device limits.
    acquiredIncompatible.device.limits = { maxBindGroups: 2 };
    acquireImpl = async () => acquiredIncompatible;
    await assert.rejects(session.replaceDevice(), (e) => e.kind === "incompatible");
    assert.equal(acquiredIncompatible.device.destroyed, 1);
    assert.equal(healthy.device.destroyed, 0);
    assert.equal(session._device.generation, 1);
    await session.destroy();
  });


  // 23. A loss that arrives while an explicit replacement is queued gets its own recovery if the
  // explicit replacement fails.
  await auditCheck("a loss queued behind a failing explicit replacement still recovers", async () => {
    const { session } = await makeSession();
    const old = session.gpu;
    const incompatible = fakeGpu();
    incompatible.device.limits = { maxBindGroups: 2 };
    const compatible = fakeGpu();
    const queue = [incompatible, compatible];
    acquireImpl = async () => queue.shift();
    const blocker = deferred();
    void session._enqueue(() => blocker.promise);
    // Explicit owned replacement queued first; the current device is lost while it waits.
    const explicit = session.replaceDevice();
    old.device.lose();
    await drain();
    blocker.resolve();
    await assert.rejects(explicit, (e) => e.kind === "incompatible");
    assert.equal(incompatible.device.destroyed, 1, "incompatible acquisition is released");
    await until(() => session._deviceRecovery === null, "loss recovery settles");
    await session.renderQueue;
    assert.equal(session.deviceFailure, null, "owned loss still recovers");
    assert.equal(session._device.generation, 2);
    assert.equal(session.gpu.device, compatible.device);
    assert.equal(session.scene.gpu.device, compatible.device);
    assert.equal(old.device.destroyed, 1);
    await session.destroy();
  });

  // 24. Acquisition never configures the canvas. A late acquisition (after timeout, or after the
  // session was destroyed and a successor took the canvas) cannot reconfigure it.
  await auditCheck("late acquisitions never reconfigure the live or a successor's canvas", async () => {
    const late = deferred();
    const lateGpu = fakeGpu();
    const fresh = fakeGpu();
    let calls = 0;
    const { session } = await makeSession({
      session: { deviceRecoveryTimeoutMs: 20 },
      acquire: async () => {
        ++calls;
        if (calls === 2) return await late.promise;
        return calls === 3 ? fresh : fakeGpu();
      },
    });
    const context = session.canvas.getContext("webgpu");
    session.gpu.device.lose();
    await until(() => session._device.generation === 2 && session._deviceRecovery === null,
      "recovery installs the second acquisition");
    assert.equal(session.gpu.device, fresh.device);
    // Stand in for the scene configuring the canvas with the installed device.
    context.configured = fresh.device;
    late.resolve(lateGpu);
    await until(() => lateGpu.device.destroyed === 1, "late device is released");
    assert.equal(context.configured, fresh.device, "late acquisition does not take the canvas");
    assert.equal(session._device.lastLateResult?.owned, true);

    // Disposal during acquisition, then a successor session takes the same canvas.
    const pending = deferred();
    const pendingGpu = fakeGpu();
    acquireImpl = async () => await pending.promise;
    session.gpu.device.lose();
    await until(() => session._deviceRecovery !== null, "second recovery starts");
    const destroyed = session.destroy();
    const successor = fakeDevice();
    context.configured = successor;
    pending.resolve(pendingGpu);
    await destroyed;
    await drain();
    assert.equal(pendingGpu.device.destroyed, 1, "late device of a destroyed session is released");
    assert.equal(context.configured, successor, "successor canvas is untouched");
  });

  // 25. The replacement rebuild and first frame are bounded. An owned replacement whose frame
  // never completes is abandoned (destroyed) and recovery moves to a fresh device; a borrowed one
  // is never destroyed and the bounded attempts end in a terminal diagnostic.
  await auditCheck("replacement rebuild and first frame are bounded", async () => {
    const { session, log } = await makeSession({
      session: { deviceRecoveryTimeoutMs: 20 },
    });
    const hung = [];
    const replaceDevice = session.scene._replaceDevice;
    session.scene._replaceDevice = function (next) {
      if (hung.length === 0) {
        hung.push(next);
        // Never settles unless the device is destroyed, like pending GPU work on a hung device.
        return new Promise((_, reject) => {
          const destroy = next.device.destroy;
          next.device.destroy = function () { destroy.call(this); reject(new Error("destroyed")); };
        });
      }
      return replaceDevice.call(this, next);
    };
    const started = Date.now();
    session.gpu.device.lose();
    await until(() => session._device.generation === 3 && session._deviceRecovery === null,
      "recovery moves past the hung frame");
    await session.renderQueue;
    assert(Date.now() - started < 2000, "recovery duration is bounded");
    assert.equal(hung[0].device.destroyed >= 1, true, "hung owned replacement is destroyed");
    assert.equal(session.deviceFailure, null);
    assert.equal(session.scene.gpu.device, session.gpu.device);
    assert.notEqual(session.gpu.device, hung[0].device);
    await session.render();
    assert.equal(log.at(-1), `render:${session.gpu.device.id}`);
    await session.destroy();

    // With one attempt the hung owned replacement is still released when recovery gives up.
    const single = await makeSession({ session: { deviceRecoveryTimeoutMs: 20, maxDeviceRecoveryAttempts: 1 } });
    let stuck = null;
    single.session.scene._replaceDevice = (next) => { stuck = next; return new Promise(() => {}); };
    single.session.gpu.device.lose();
    await until(() => single.session.deviceFailure !== null, "single-attempt recovery gives up");
    assert.equal(single.session.deviceFailure.cause?.kind, "frame_timeout");
    assert.equal(stuck.device.destroyed, 1, "abandoned owned replacement is destroyed");
    assert.equal(single.session._device.isLost(), true, "abandoned generation is not rendered");
    void single.session.destroy();

    const borrowed = fakeGpu();
    const supplied = [];
    acquireImpl = async () => assert.fail("a borrowed session never acquires");
    DatovizWasmScene.create = async (_canvas, createOptions) => {
      const scene = stubScene(createOptions.gpu, []);
      scene._replaceDevice = () => new Promise(() => {});
      return scene;
    };
    const borrowedSession = new WasmSceneSession({
      canvas: new Canvas(), gpu: borrowed, maxDeviceRecoveryAttempts: 2, deviceRecoveryTimeoutMs: 20,
      replaceDevice: () => { const gpu = fakeGpu(); supplied.push(gpu); return gpu; },
    });
    borrowedSession._deviceLossProbeMs = 5;
    await borrowedSession.load({ build() {}, label: "borrowed" });
    borrowed.device.lose();
    await until(() => borrowedSession.deviceFailure !== null, "bounded borrowed recovery ends");
    assert.equal(supplied.length, 2);
    assert.equal(borrowed.device.destroyed + supplied.reduce((n, g) => n + g.device.destroyed, 0), 0,
      "borrowed devices are never destroyed");
    assert.equal(borrowedSession.deviceFailure.kind, "exhausted");
    assert.equal(borrowedSession.deviceFailure.cause?.kind, "frame_timeout");
    void borrowedSession.destroy();
  });

  // 26. load() never builds a scene on a device known to be lost or left terminal.
  await auditCheck("load replaces a lost or terminal device instead of reusing it", async () => {
    let fail = false;
    const { session, log } = await makeSession({
      session: { maxDeviceRecoveryAttempts: 1 },
      acquire: async () => {
        if (fail) throw new Error("adapter busy");
        return fakeGpu();
      },
    });
    const lost = session.gpu.device;
    fail = true;
    lost.lose();
    await until(() => session.deviceFailure !== null, "recovery fails terminally");
    fail = false;
    await session.load({ build() {}, label: "reloaded" });
    assert.notEqual(session.gpu.device, lost);
    assert.equal(session.scene.gpu.device, session.gpu.device, "new scene uses the new device");
    assert.equal(session.deviceFailure, null);
    assert.equal(lost.destroyed, 1);
    assert.equal(log.at(-1), `render:${session.gpu.device.id}`);
    await session.destroy();

    // A borrowed lost device without a callback: load fails clearly and builds nothing on it.
    const borrowed = fakeGpu();
    let created = 0;
    DatovizWasmScene.create = async (_canvas, createOptions) => {
      created++;
      return stubScene(createOptions.gpu, []);
    };
    const borrowedSession = new WasmSceneSession({ canvas: new Canvas(), gpu: borrowed });
    await borrowedSession.load({ build() {}, label: "borrowed" });
    borrowed.device.lose();
    await until(() => borrowedSession.deviceFailure !== null, "borrowed loss is terminal");
    await assert.rejects(borrowedSession.load({ build() {}, label: "again" }),
      (e) => e.kind === "borrowed_lost");
    assert.equal(created, 1, "no scene is built on the lost borrowed device");
    assert.equal(borrowed.device.destroyed, 0);
    void borrowedSession.destroy();
  });


  // 27. A resize that happened while the lost device dropped renders reaches the WASM scene before
  // the replacement's first frame, so its attachments match the configured canvas.
  await auditCheck("replacement first frame uses the current canvas size", async () => {
    const originalExecute = Drp2WebGpuRuntime.prototype.executePacketSet;
    Drp2WebGpuRuntime.prototype.executePacketSet = async function () {
      this.stream = { commands: [] };
      return { readbacks: [] };
    };
    try {
      const resizes = [];
      const context = { configured: null, configure(c) { this.configured = c.device; } };
      const canvas = new Canvas();
      canvas.clientWidth = 8;
      canvas.getBoundingClientRect = () => ({ width: canvas.clientWidth, height: 4, left: 0, top: 0 });
      const scene = new DatovizWasmScene({
        _dvz_wasm_api_runtime_reset: () => 0,
        _dvz_wasm_api_resize: (_scene, _figure, lw, lh, fw, fh) => { resizes.push([fw, fh]); return 0; },
      }, fakeGpu(fakeDevice(), context), canvas, 1, 2);
      scene.emitPackets = () => ({ id: "initial" });
      scene.resize();
      await scene.renderInitial();
      // The canvas is resized while the device is lost; no render runs before the replacement.
      canvas.clientWidth = 6;
      const next = fakeGpu(fakeDevice(), context);
      await scene._replaceDevice(next);
      assert.deepEqual(resizes.at(-1), [6, 4], "WASM scene gets the current framebuffer size");
      assert.equal(canvas.width, 6, "canvas framebuffer matches");
      assert.equal(context.configured, next.device);
    } finally {
      Drp2WebGpuRuntime.prototype.executePacketSet = originalExecute;
    }
  });

} finally {
  DatovizWasmScene.create = originalCreate;
}

for (const name of results) console.log(`ok - ${name}`);
if (auditFailures.length > 0) {
  console.log(`FAIL WebGPU device lifecycle (${auditFailures.length} failing checks)`);
  process.exit(1);
}
console.log(`PASS WebGPU device lifecycle (${results.length} checks, fake devices)`);
