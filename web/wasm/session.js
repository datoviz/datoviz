import { DatovizWasmScene } from "./scene.js";

function noop() {}

function messageCallback(callback) {
  return typeof callback === "function" ? callback : noop;
}

function sceneCallback(callback) {
  return typeof callback === "function" ? callback : noop;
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

  async _createScene() {
    if (this.demo === null) {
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
    this.scene.resize();
    const stream = this.scene.runtime === null
      ? await this.scene.renderInitial()
      : await this.scene.renderIncremental();
    this.stats(`${stream.commands.length} commands`);
    this.status(`Rendered ${this.demo?.label ?? "WASM scene"}`);
    return stream;
  }

  async recoverAfterRenderError(error, options = {}) {
    const version = this.lifecycleVersion;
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

  requestRender() {
    if (this.rendering) {
      this.pending = true;
      return;
    }
    this.rendering = true;
    const version = this.lifecycleVersion;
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
          await this.recoverAfterRenderError(error);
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
            await this.recoverAfterRenderError(error, { restartAnimation: true });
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
    return this._enqueue(() => this._destroyNow());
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
