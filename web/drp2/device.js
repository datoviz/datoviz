import { acquireWebGPU } from "./context.js";

// Internal to WasmSceneSession; not re-exported by web/drp2/webgpu.js.
//
// One controller tracks the device generation for one session. An owned device was acquired here
// and is replaced or destroyed here. A borrowed gpu object belongs to the caller: the controller
// never destroys its device, never writes to the object, and replaces it only with a gpu object the
// caller supplies. Acquisition never configures the canvas; the scene configures it on install.

export class WebGpuDeviceError extends Error {
  constructor(message, kind, options = {}) {
    super(message, options.cause !== undefined ? { cause: options.cause } : undefined);
    this.name = "WebGpuDeviceError";
    // "disposed", "stale", "borrowed_lost", "acquire_failed", "acquire_timeout", "frame_timeout",
    // "incompatible", or "exhausted".
    this.kind = kind;
    this.terminal = options.terminal === true;
  }
}

function errorMessage(error) {
  return error instanceof Error ? error.message : String(error);
}

// Bound one recovery step. onTimeout runs when the timer fires (before rejecting); onLate receives a
// result that arrives after the timeout, so its owner can release or report it.
export function withTimeout(promise, timeoutMs, label, options = {}) {
  if (!Number.isFinite(timeoutMs) || timeoutMs <= 0) {
    return promise;
  }
  const kind = options.kind ?? "acquire_timeout";
  let timer = null;
  const timeout = new Promise((_, reject) => {
    timer = setTimeout(() => {
      const error = new WebGpuDeviceError(`${label} timed out after ${timeoutMs} ms`, kind);
      options.onTimeout?.(error);
      if (typeof options.onLate === "function") {
        promise.then(options.onLate, () => {});
      }
      reject(error);
    }, timeoutMs);
  });
  return Promise.race([promise, timeout]).finally(() => clearTimeout(timer));
}

export class WebGpuDeviceController {
  constructor(options = {}) {
    this.canvas = options.canvas ?? null;
    this.acquireDevice = options.acquire ??
      ((canvas) => acquireWebGPU(canvas, "WebGPU device acquisition"));
    this.replaceBorrowed = typeof options.replaceDevice === "function" ? options.replaceDevice : null;
    this.acquireTimeoutMs = options.acquireTimeoutMs ?? 10000;
    this.onLost = typeof options.onLost === "function" ? options.onLost : () => {};
    this.onError = typeof options.onError === "function" ? options.onError : () => {};
    // validate(next, previous) -> message | null: extra compatibility check run before the
    // current device is released.
    this.validate = typeof options.validate === "function" ? options.validate : () => null;
    // onLateResult({owned, gpu, generation, message}) reports a replacement that arrived after it was
    // abandoned (timeout, disposal, newer generation). An owned device is destroyed first; a borrowed
    // gpu object is left to its caller, who was also told through the callback's AbortSignal.
    this.onLateResult = typeof options.onLateResult === "function" ? options.onLateResult : () => {};
    // Last abandoned result, kept as a diagnostic: {owned, generation, message}.
    this.lastLateResult = null;
    this._pendingAborts = new Set();
    // The installed gpu object ({device, context, format, capabilities}); never mutated here.
    this.gpu = null;
    this.owned = false;
    this.generation = 0;
    this.lostGeneration = 0;
    this.lostInfo = null;
    this.lastError = null;
    this.disposed = false;
    this._detach = null;
    if (options.gpu !== undefined && options.gpu !== null) {
      this._install(options.gpu, false);
    }
  }

  // Check that a gpu object can be installed in place of the current one.
  static validateReplacement(next, previous) {
    if (next === null || typeof next !== "object" || next.device === undefined || next.device === null) {
      return "device replacement needs a gpu object with a GPUDevice";
    }
    if (next.device === previous?.device) {
      return "device replacement needs a distinct GPUDevice";
    }
    if (next.context === undefined || next.context === null || typeof next.format !== "string") {
      return "device replacement needs a canvas context and format";
    }
    return null;
  }

  isCurrent(generation) {
    return !this.disposed && generation === this.generation;
  }

  isLost() {
    return this.gpu !== null && this.lostGeneration === this.generation;
  }

  // Acquire the first owned device, or return the installed one.
  async ensure() {
    this._requireAlive();
    if (this.gpu !== null) {
      return this.gpu;
    }
    const gpu = await this._acquireOwned();
    return this._install(gpu, true);
  }

  // Wait up to probeMs for a pending loss notification of the current generation.
  async probeLoss(probeMs = 50) {
    if (this.isLost() || this.gpu === null) {
      return this.isLost();
    }
    const lost = this.gpu.device?.lost;
    if (lost === undefined || lost === null || typeof lost.then !== "function") {
      return false;
    }
    let timer = null;
    await Promise.race([
      lost.then(() => {}, () => {}),
      new Promise((resolve) => { timer = setTimeout(resolve, probeMs); }),
    ]);
    clearTimeout(timer);
    // The loss handler runs in a separate reaction; let it record the generation first.
    await Promise.resolve();
    return this.isLost();
  }

  // Replace the device of `generation`. A borrowed replacement must come from `gpu` or from the
  // replaceDevice callback. Returns the installed replacement.
  async replace(generation, gpu = null) {
    this._requireAlive();
    if (generation !== this.generation) {
      throw new WebGpuDeviceError(
        `device generation ${generation} is stale (current ${this.generation})`, "stale");
    }
    const previous = this.gpu;
    let next = gpu;
    let owned = false;
    if (next === null && this.owned) {
      next = await this._acquireOwned();
      owned = true;
    } else if (next === null) {
      if (this.replaceBorrowed === null) {
        throw new WebGpuDeviceError(
          "the borrowed WebGPU device was lost; pass a replaceDevice callback or call " +
            "replaceDevice(gpu) with a new device",
          "borrowed_lost",
          { terminal: true },
        );
      }
      const abort = new AbortController();
      this._pendingAborts.add(abort);
      try {
        next = await withTimeout(
          Promise.resolve(this.replaceBorrowed({
            generation,
            gpu: previous,
            reason: this.lostInfo?.reason ?? null,
            message: this.lostInfo?.message ?? "",
            // Aborted when Datoviz stops waiting; a gpu returned afterwards stays the caller's.
            signal: abort.signal,
          })),
          this.acquireTimeoutMs,
          "borrowed WebGPU device replacement",
          {
            onTimeout: (error) => abort.abort(error),
            onLate: (late) => this._reportLate(late, false, generation,
              "a borrowed WebGPU replacement arrived after its timeout and was not used; " +
                "the caller keeps ownership"),
          },
        );
      } finally {
        this._pendingAborts.delete(abort);
      }
    }
    if (this.disposed || generation !== this.generation) {
      const message = "device replacement finished after disposal or a newer replacement";
      this._reportLate(next, owned, generation, message);
      throw new WebGpuDeviceError(message, this.disposed ? "disposed" : "stale");
    }
    const invalid = WebGpuDeviceController.validateReplacement(next, previous) ??
      this.validate(next, previous);
    if (invalid !== null) {
      if (owned) {
        next?.device?.destroy?.();
      }
      throw new WebGpuDeviceError(invalid, "incompatible", { terminal: true });
    }
    if (this.owned && previous !== null) {
      // Destroying a lost owned device is a no-op for the GPU but releases its JS references.
      previous.device?.destroy?.();
    }
    return this._install(next, owned);
  }

  // Mark a generation unusable after its replacement frame timed out. An owned device is destroyed
  // so its pending GPU work settles; a borrowed device is only marked, never destroyed.
  abandon(generation, message) {
    if (!this.isCurrent(generation) || this.gpu === null) {
      return;
    }
    this.lostGeneration = generation;
    this.lostInfo = { reason: "timeout", message };
    if (this.owned) {
      this._detach?.();
      this._detach = null;
      this.gpu.device?.destroy?.();
    }
  }

  // Stop all callbacks; destroy the device only when Datoviz owns it.
  dispose() {
    if (this.disposed) {
      return;
    }
    this.disposed = true;
    for (const abort of this._pendingAborts) {
      abort.abort(new WebGpuDeviceError("the WebGPU device controller has been disposed", "disposed"));
    }
    this._pendingAborts.clear();
    this._detach?.();
    this._detach = null;
    // The canvas context is left configured: another session may already have reconfigured it.
    if (this.owned && this.gpu !== null) {
      this.gpu.device?.destroy?.();
    }
    this.gpu = null;
  }

  _requireAlive() {
    if (this.disposed) {
      throw new WebGpuDeviceError("the WebGPU device controller has been disposed", "disposed");
    }
  }

  async _acquireOwned() {
    try {
      const gpu = await withTimeout(
        Promise.resolve(this.acquireDevice(this.canvas)),
        this.acquireTimeoutMs,
        "WebGPU device acquisition",
        {
          onLate: (late) => this._reportLate(late, true, this.generation,
            "a WebGPU device acquisition finished after its timeout and was released"),
        },
      );
      if (this.disposed) {
        const message = "device acquisition finished after disposal";
        this._reportLate(gpu, true, this.generation, message);
        throw new WebGpuDeviceError(message, "disposed");
      }
      return gpu;
    } catch (error) {
      if (error instanceof WebGpuDeviceError) {
        throw error;
      }
      throw new WebGpuDeviceError(`WebGPU device acquisition failed: ${errorMessage(error)}`,
        "acquire_failed", { cause: error });
    }
  }

  // Release an abandoned owned device (nobody else holds it) and report any abandoned result.
  _reportLate(gpu, owned, generation, message) {
    if (gpu === null || gpu === undefined) {
      return;
    }
    if (owned) {
      gpu.device?.destroy?.();
    }
    this.lastLateResult = { owned, generation, message };
    this.onLateResult({ owned, gpu, generation, message });
  }

  _install(gpu, owned) {
    this._detach?.();
    this.gpu = gpu;
    this.owned = owned;
    const generation = ++this.generation;
    this.lostInfo = null;
    const device = gpu.device;
    let attached = true;
    const lost = device?.lost;
    if (lost !== undefined && lost !== null && typeof lost.then === "function") {
      lost.then((info) => {
        // Late callbacks from earlier generations or disposed controllers are dropped.
        if (!attached || !this.isCurrent(generation)) {
          return;
        }
        this.lostGeneration = generation;
        this.lostInfo = { reason: info?.reason ?? null, message: info?.message ?? "" };
        // Datoviz detaches before destroying its own devices, so any loss seen here is external.
        this.onLost(generation, this.lostInfo);
      }, () => {});
    }
    const onUncaptured = (event) => {
      if (!attached || !this.isCurrent(generation)) {
        return;
      }
      const error = event?.error ?? event;
      const kind = error?.constructor?.name === "GPUOutOfMemoryError" ? "out_of_memory"
        : error?.constructor?.name === "GPUInternalError" ? "internal" : "validation";
      this.lastError = { generation, kind, message: error?.message ?? String(error) };
      this.onError(generation, this.lastError);
    };
    device?.addEventListener?.("uncapturederror", onUncaptured);
    this._detach = () => {
      attached = false;
      device?.removeEventListener?.("uncapturederror", onUncaptured);
    };
    return gpu;
  }
}
