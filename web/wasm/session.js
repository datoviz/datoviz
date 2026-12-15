import { DatovizWasmScene } from "./scene.js";
import { WebGpuDeviceController, WebGpuDeviceError, withTimeout } from "../drp2/device.js";

function noop() {}

function messageCallback(callback) {
  return typeof callback === "function" ? callback : noop;
}

function sceneCallback(callback) {
  return typeof callback === "function" ? callback : noop;
}

// Device generation each failed render ran on, so a render requested before a replacement but
// executed after it is not mistaken for an obsolete failure.
const renderErrorGenerations = new WeakMap();

function renderErrorGeneration(error, fallback) {
  return error !== null && typeof error === "object" && renderErrorGenerations.has(error)
    ? renderErrorGenerations.get(error)
    : fallback;
}

export class WasmSceneSession {
  static async create(options = {}) {
    const session = new WasmSceneSession(options);
    await session.load(options.demo ?? null);
    return session;
  }

  constructor(options = {}) {
    this.canvas = options.canvas;
    if (!(this.canvas instanceof HTMLCanvasElement)) {
      throw new Error("WasmSceneSession needs a canvas");
    }
    this.gpu = options.gpu ?? null;
    // A caller-provided gpu is borrowed: the session never destroys or mutates it. Otherwise the
    // session owns the device it acquires and destroys it in destroy().
    this._device = null;
    // Bounds each recovery step separately: device acquisition (or the borrowed replaceDevice
    // callback) and the rebuild plus first frame on the replacement. 0 or less disables it.
    this.deviceRecoveryTimeoutMs = options.deviceRecoveryTimeoutMs ?? 10000;
    this._deviceOptions = {
      gpu: this.gpu,
      replaceDevice: options.replaceDevice,
      acquireTimeoutMs: this.deviceRecoveryTimeoutMs,
    };
    this.maxDeviceRecoveryAttempts = Math.max(1, options.maxDeviceRecoveryAttempts ?? 3);
    this._deviceLossProbeMs = 50;
    this._deviceRecovery = null;
    this._resumeAnimation = false;
    // Terminal device-recovery diagnostic; cleared by a successful replaceDevice().
    this.deviceFailure = null;
    this.disposed = false;
    this.logicalWidth = options.logicalWidth;
    this.logicalHeight = options.logicalHeight;
    this.status = messageCallback(options.status);
    this.stats = messageCallback(options.stats);
    this.onScene = sceneCallback(options.onScene);
    this.networkProgress = messageCallback(options.networkProgress);
    this.scene = null;
    this.demo = null;
    this.rendering = false;
    this.pending = false;
    this.recovering = false;
    this.renderQueue = Promise.resolve();
    this.lifecycleVersion = 0;
    this.animationVersion = 0;
    this.animationFrame = 0;
    this.animationStartTime = null;
    this.lastAnimationTime = null;
  }

  _enqueue(callback) {
    const execute = this.renderQueue.then(callback);
    this.renderQueue = execute.catch(() => {});
    return execute;
  }

  async load(demo) {
    this.stopAnimationLoop();
    const version = ++this.lifecycleVersion;
    return await this._enqueue(async () => {
      if (version !== this.lifecycleVersion) {
        return null;
      }
      await this._destroyNow();
      if (demo === null) {
        return null;
      }
      if (typeof demo.build !== "function" && typeof demo.scenarioId !== "string") {
        throw new Error("WASM demo needs a build(scene) function or scenarioId");
      }

      this.demo = demo;
      this.status(`Loading ${demo.label ?? demo.id ?? "WASM scene"}`);
      await this._createScene();
      // Already on renderQueue: enqueueing render() here would wait on ourselves.
      await this._renderNow();
      if (version === this.lifecycleVersion) {
        this._attachSceneEvents();
        if (demo.animate === true) {
          this.startAnimationLoop();
        }
      }
      return this.scene;
    });
  }

  _deviceController() {
    if (this._device === null) {
      this._device = new WebGpuDeviceController({
        canvas: this.canvas,
        ...this._deviceOptions,
        onLost: (generation) => this._onDeviceLost(generation),
        // Reject an incompatible replacement before the current device is released.
        validate: (next) => this._replacementMismatch(next),
      });
    }
    return this._device;
  }

  _replacementMismatch(next) {
    return this.scene === null ? null : DatovizWasmScene.replacementMismatch(this.scene.gpu, next);
  }

  async _createScene() {
    if (this.demo === null) {
      return null;
    }
    if (this.disposed) {
      throw new WebGpuDeviceError("the WASM scene session has been destroyed", "disposed");
    }
    const controller = this._deviceController();
    // Never build a new scene on a device known to be lost or left terminal by a failed recovery:
    // replace it first (owned: acquire; borrowed: replaceDevice callback, else borrowed_lost).
    if (controller.gpu !== null && (controller.isLost() || this.deviceFailure !== null)) {
      this.gpu = await controller.replace(controller.generation);
      this.deviceFailure = null;
    } else {
      this.gpu = await controller.ensure();
    }
    // destroy() may have run while the first device was being acquired.
    if (this.disposed) {
      return null;
    }
    const createOptions = {
      ...(this.gpu !== null ? { gpu: this.gpu } : {}),
      logicalWidth: this.logicalWidth,
      logicalHeight: this.logicalHeight,
      dataBundles: this.demo.dataBundles ?? [],
      networkProgress: this.networkProgress,
      presentationProfile: this.demo.presentationProfile,
      presentationVersion: this.demo.presentationVersion,
    };
    if (typeof this.demo.scenarioId === "string") {
      this.scene = await DatovizWasmScene.createScenario(this.canvas, this.demo.scenarioId, createOptions);
    } else {
      this.scene = await DatovizWasmScene.create(this.canvas, createOptions);
      await this.demo.build(this.scene);
    }
    this.gpu = this.scene.gpu;
    this.onScene(this.scene);
    return this.scene;
  }

  _attachSceneEvents() {
    if (this.scene === null) {
      return;
    }
    const requestInputRender = () => {
      // Animated scenarios consume input on their next animation frame. A second render request
      // can race a stateful frame update and force recovery, which restarts animation time.
      if (this.demo?.animate === true && this.animationFrame !== 0) {
        return;
      }
      this.requestRender();
    };
    this.scene.attachControllerInput(requestInputRender);
    this.scene.attachResizeObserver(() => this.requestRender());
  }

  async render() {
    return await this._enqueue(() => this._renderNow());
  }

  async _renderNow() {
    if (this.scene === null) {
      return null;
    }
    // Work queued for a lost generation is dropped; the recovery transaction renders next.
    if (this._device?.isLost() || this.deviceFailure !== null) {
      return null;
    }
    const generation = this._device?.generation ?? 0;
    let stream;
    try {
      this.scene.resize();
      stream = this.scene.runtime === null
        ? await this.scene.renderInitial()
        : await this.scene.renderIncremental();
    } catch (error) {
      if (error !== null && typeof error === "object") {
        renderErrorGenerations.set(error, generation);
      }
      throw error;
    }
    this.stats(`${stream.commands.length} commands`);
    this.status(`Rendered ${this.demo?.label ?? "WASM scene"}`);
    return stream;
  }

  async recoverAfterRenderError(error, options = {}) {
    const version = this.lifecycleVersion;
    const device = this._device;
    const generation = options.generation ?? device?.generation ?? 0;
    if (device !== null && device.gpu !== null) {
      // An error from an already replaced generation must not trigger another recovery.
      if (generation !== device.generation) {
        return;
      }
      if (this._deviceRecovery !== null) {
        return await this._deviceRecovery.promise;
      }
      if (await device.probeLoss(this._deviceLossProbeMs)) {
        return await this._recoverDevice(device.generation, options);
      }
      if (this._device !== device || generation !== device.generation) {
        return;
      }
    }
    return await this._enqueue(async () => {
      if (version !== this.lifecycleVersion) {
        return;
      }
      if (this.recovering || this.demo === null || this.scene === null) {
        throw error;
      }
      this.recovering = true;
      const restartAnimation = options.restartAnimation ?? (
        this.demo.animate === true && this.animationFrame !== 0
      );
      try {
        this.status(`Recovering WebGPU runtime for ${this.demo.label ?? this.demo.id ?? "WASM scene"}`);
        this.stopAnimationLoop();
        const stream = await this.scene.recoverRuntime();
        this.stats(`${stream.commands.length} commands`);
        this.status(`Rendered ${this.demo?.label ?? "WASM scene"}`);
        if (restartAnimation && version === this.lifecycleVersion) {
          this.startAnimationLoop();
        }
      } finally {
        this.recovering = false;
      }
    });
  }

  _onDeviceLost(generation) {
    if (this.disposed || this._device === null || !this._device.isCurrent(generation)) {
      return;
    }
    void this._recoverDevice(generation).catch(() => {});
  }

  // Stop animation for a recovery and remember whether it must resume afterwards.
  _pauseAnimationForRecovery(restartAnimation) {
    const running = this.demo?.animate === true && this.animationFrame !== 0;
    this._resumeAnimation = this._resumeAnimation || running || restartAnimation === true;
    this.stopAnimationLoop();
  }

  _resumeAnimationAfterRecovery(version) {
    const resume = this._resumeAnimation;
    this._resumeAnimation = false;
    if (resume && !this.disposed && version === this.lifecycleVersion) {
      this.startAnimationLoop();
    }
  }

  // One serialized recovery transaction per lost generation, run on the session's render queue.
  // Every caller that observes the same loss shares its promise. An explicit gpu always gets its own
  // transaction, ordered after any transaction already in flight. A loss transaction runs only if
  // its generation is still current and lost when the queue reaches it.
  _recoverDevice(generation, options = {}) {
    const explicit = options.explicit === true;
    const explicitGpu = options.gpu ?? null;
    const inFlight = this._deviceRecovery;
    // A loss joins an in-flight loss transaction for its generation, never an explicit one: a
    // failing explicit replacement must not absorb the loss recovery.
    if (inFlight !== null && !explicit && !inFlight.explicit && inFlight.generation === generation) {
      return inFlight.promise;
    }
    const version = this.lifecycleVersion;
    // Quiesce animation now; queued renders for a lost generation are dropped by _renderNow().
    this._pauseAnimationForRecovery(options.restartAnimation);
    const entry = { generation, gpu: explicitGpu, explicit, promise: null };
    entry.promise = this._enqueue(async () => {
      const device = this._device;
      // An explicit transaction targets whatever generation is current when it runs.
      if (explicit && device !== null) {
        generation = device.generation;
      }
      if (this.disposed || device === null || !device.isCurrent(generation) ||
          (!explicit && !device.isLost())) {
        if (this._deviceRecovery === entry) {
          this._resumeAnimationAfterRecovery(version);
        }
        return null;
      }
      const startGeneration = generation;
      this.recovering = true;
      try {
        let lastError = null;
        for (let attempt = 1; attempt <= this.maxDeviceRecoveryAttempts; attempt++) {
          try {
            this.status(`Replacing WebGPU device (attempt ${attempt}/${this.maxDeviceRecoveryAttempts})`);
            const gpu = await device.replace(generation, explicitGpu);
            this.gpu = gpu;
            if (this.disposed) {
              return null;
            }
            const installed = device.generation;
            const stream = this.scene === null ? null : await withTimeout(
              this.scene._replaceDevice(gpu),
              this.deviceRecoveryTimeoutMs,
              "WebGPU replacement rebuild and first frame",
              {
                kind: "frame_timeout",
                // An owned replacement is destroyed so its pending GPU work settles.
                onTimeout: (error) => device.abandon(installed, error.message),
              },
            );
            if (this.disposed) {
              return null;
            }
            this.deviceFailure = null;
            if (stream !== null) {
              this.stats(`${stream.commands.length} commands`);
              this.status(`Rendered ${this.demo?.label ?? "WASM scene"}`);
            }
            // Animation resumes only after a successful frame on the replacement device.
            this._resumeAnimationAfterRecovery(version);
            return stream;
          } catch (error) {
            lastError = error;
            if (this.disposed || (error instanceof WebGpuDeviceError &&
                (error.terminal || error.kind === "disposed"))) {
              break;
            }
            // A replacement that was installed but failed to render is the next one to replace.
            generation = device.generation;
          }
        }
        if (this.disposed) {
          return null;
        }
        // A failed explicit replacement of a healthy device leaves that device in service.
        if (device.generation === startGeneration && !device.isLost()) {
          this._resumeAnimationAfterRecovery(version);
          this.status(`Rendered ${this.demo?.label ?? "WASM scene"}`);
          throw lastError;
        }
        // A failed explicit replacement leaves a queued loss transaction to recover the device.
        if (explicit && device.generation === startGeneration && this._deviceRecovery !== entry) {
          throw lastError;
        }
        const message = lastError instanceof Error ? lastError.message : String(lastError);
        this._resumeAnimation = false;
        this.deviceFailure = new WebGpuDeviceError(
          `WebGPU device recovery failed: ${message}. Call session.replaceDevice() to retry.`,
          lastError?.kind === "borrowed_lost" ? "borrowed_lost" : "exhausted",
          { terminal: true, cause: lastError },
        );
        this.status(this.deviceFailure.message, true);
        throw this.deviceFailure;
      } finally {
        this.recovering = false;
      }
    });
    this._deviceRecovery = entry;
    const clear = () => {
      if (this._deviceRecovery === entry) {
        this._deviceRecovery = null;
      }
    };
    entry.promise.then(clear, clear);
    return entry.promise;
  }

  // Replace the session's device explicitly. With gpu, install that caller-owned gpu object (it is
  // never destroyed or mutated). Without gpu, acquire a new owned device, or ask the borrowed
  // replaceDevice callback. This is also the retry path after a terminal deviceFailure.
  async replaceDevice(gpu = null) {
    if (this.disposed) {
      throw new WebGpuDeviceError("the WASM scene session has been destroyed", "disposed");
    }
    const controller = this._deviceController();
    if (controller.gpu === null) {
      throw new WebGpuDeviceError("load a scene before replacing its device", "stale");
    }
    if (gpu !== null) {
      const invalid = WebGpuDeviceController.validateReplacement(gpu, controller.gpu);
      if (invalid !== null) {
        throw new WebGpuDeviceError(invalid, "incompatible");
      }
    } else if (!controller.owned && controller.replaceBorrowed === null) {
      throw new WebGpuDeviceError(
        "a borrowed WebGPU device needs replaceDevice(gpu) or a replaceDevice callback", "borrowed_lost");
    }
    this.deviceFailure = null;
    return await this._recoverDevice(controller.generation, { explicit: true, ...(gpu !== null ? { gpu } : {}) });
  }

  requestRender() {
    if (this.rendering) {
      this.pending = true;
      return;
    }
    this.rendering = true;
    const version = this.lifecycleVersion;
    const generation = this._device?.generation ?? 0;
    void (async () => {
      try {
        do {
          this.pending = false;
          await this.render();
        } while (this.pending && version === this.lifecycleVersion);
      } catch (error) {
        if (version !== this.lifecycleVersion) {
          return;
        }
        try {
          await this.recoverAfterRenderError(error, {
            generation: renderErrorGeneration(error, generation),
          });
        } catch (recoveryError) {
          const message = recoveryError instanceof Error ? recoveryError.message : String(recoveryError);
          this.status(message, true);
        }
      } finally {
        this.rendering = false;
      }
    })();
  }

  startAnimationLoop() {
    if (this.scene === null || this.demo?.animate !== true) {
      return;
    }
    this.stopAnimationLoop();
    const version = this.animationVersion;
    const scene = this.scene;
    const fps = Number.isFinite(this.scene.scenario?.fps) && this.scene.scenario.fps > 0
      ? this.scene.scenario.fps
      : 60;
    const fallbackDt = 1 / fps;
    const generation = this._device?.generation ?? 0;
    const tick = (nowMs) => {
      if (version !== this.animationVersion || this.scene !== scene || this.demo?.animate !== true) {
        return;
      }
      const nowAbsolute = nowMs / 1000;
      if (this.animationStartTime === null) {
        this.animationStartTime = nowAbsolute;
      }
      const now = nowAbsolute - this.animationStartTime;
      const dt = this.lastAnimationTime === null ? fallbackDt : Math.max(0, now - this.lastAnimationTime);
      this.lastAnimationTime = now;
      void (async () => {
        try {
          scene.scenarioFrame(now, dt);
          await this.render();
          if (version === this.animationVersion && this.scene === scene) {
            this.animationFrame = requestAnimationFrame(tick);
          }
        } catch (error) {
          if (version !== this.animationVersion || this.scene !== scene) {
            return;
          }
          this.animationFrame = 0;
          try {
            await this.recoverAfterRenderError(error, {
              restartAnimation: true,
              generation: renderErrorGeneration(error, generation),
            });
          } catch (recoveryError) {
            const message = recoveryError instanceof Error ? recoveryError.message : String(recoveryError);
            this.status(message, true);
          }
        }
      })();
    };
    this.animationFrame = requestAnimationFrame(tick);
  }

  stopAnimationLoop() {
    this.animationVersion++;
    if (this.animationFrame !== 0) {
      cancelAnimationFrame(this.animationFrame);
      this.animationFrame = 0;
    }
    this.lastAnimationTime = null;
    this.animationStartTime = null;
  }

  // Await disposal before another session reuses this GPU device or canvas.
  destroy() {
    this.stopAnimationLoop();
    ++this.lifecycleVersion;
    this.disposed = true;
    return this._enqueue(async () => {
      await this._destroyNow();
      // Owned devices are destroyed here; borrowed devices are only detached.
      this._device?.dispose();
      this._device = null;
    });
  }

  async _destroyNow() {
    this.stopAnimationLoop();
    this.rendering = false;
    this.pending = false;
    this.recovering = false;
    if (this.scene !== null) {
      const scene = this.scene;
      await scene._queueRuntimeExecution(() => scene.destroy());
      this.scene = null;
    }
    this.onScene(null);
    this.demo = null;
  }
}
