#!/usr/bin/env node

import { createHash } from 'node:crypto';
import { createServer } from 'node:http';
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, extname, join, resolve, sep } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';
import { spawn } from 'node:child_process';
import { inflateSync } from 'node:zlib';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const chromeCandidates = [
  process.env.CHROME,
  '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome',
  '/Applications/Chromium.app/Contents/MacOS/Chromium',
  '/opt/homebrew/bin/chromium',
  '/usr/bin/chromium',
  '/usr/bin/chromium-browser',
  '/usr/bin/google-chrome',
].filter(Boolean);

const mimeTypes = new Map([
  ['.html', 'text/html; charset=utf-8'],
  ['.js', 'text/javascript; charset=utf-8'],
  ['.mjs', 'text/javascript; charset=utf-8'],
  ['.json', 'application/json; charset=utf-8'],
  ['.wasm', 'application/wasm'],
  ['.css', 'text/css; charset=utf-8'],
]);

const COLOR_GREEN = '\x1b[32m';
const COLOR_YELLOW = '\x1b[33m';
const COLOR_RESET = '\x1b[0m';

const CAPTURE_CANVAS_WIDTH = 1280;
const CAPTURE_CANVAS_HEIGHT = 720;
// Leave space for wrapped limitation notices without shrinking the fixed capture canvas.
const CAPTURE_PAGE_CHROME_HEIGHT = 192;
const CAPTURE_DEVICE_SCALE_FACTOR = 1;

const routeFilterArgument = process.argv.find((argument) => argument.startsWith('--route='));
const routeFilter = routeFilterArgument?.slice('--route='.length) ?? null;
const headed = process.argv.includes('--headed');
const requireRendering = process.argv.includes('--require-render');
const gpuBackendArgument = process.argv.find((argument) => argument.startsWith('--gpu-backend='));
const gpuBackend = gpuBackendArgument?.slice('--gpu-backend='.length) ?? 'default';
// --device-loss destroys the session's owned GPUDevice after the first frame and requires a
// replacement device; --device-loss-gpu-crash crashes the browser GPU process instead (CDP
// Browser.crashGpuProcess); --device-loss-control swaps in the legacy same-device runtime rebuild
// and requires the same checks to fail. All apply to filtered static and query routes only.
const deviceLossMode = process.argv.includes('--device-loss-control') ? 'control'
  : process.argv.includes('--device-loss-gpu-crash') ? 'gpu-crash'
    : process.argv.includes('--device-loss') ? 'replace' : null;
// --device-loss-scenario= adds a combined case to --device-loss or --device-loss-gpu-crash:
// "animated" (animated route: one animation loop resumes on the replacement), "stress" (resize,
// pointer input and concurrent render requests during recovery), or "borrowed" (a caller-owned
// device with a replaceDevice callback; Datoviz must never destroy it).
const deviceLossScenarioArgument = process.argv.find((argument) => argument.startsWith('--device-loss-scenario='));
const deviceLossScenario = deviceLossScenarioArgument?.slice('--device-loss-scenario='.length) ?? null;

function useColor() {
  if (process.env.FORCE_COLOR !== undefined && process.env.FORCE_COLOR !== '0') return true;
  if (process.env.NO_COLOR !== undefined) return false;
  return Boolean(process.stdout.isTTY);
}

function color(text, colorCode) {
  return useColor() ? `${colorCode}${text}${COLOR_RESET}` : text;
}

function passLine(text) {
  return `${color('PASS', COLOR_GREEN)} ${text}`;
}

function skipLine(text) {
  return `${color('SKIP', COLOR_YELLOW)} ${text}`;
}

function requireOk(condition, message) {
  if (!condition) {
    throw new Error(message);
  }
}

function chromePath() {
  for (const candidate of chromeCandidates) {
    if (existsSync(candidate)) {
      return candidate;
    }
  }
  throw new Error('Chrome/Chromium not found; set CHROME=/path/to/chrome');
}

function listen(server, port = 0) {
  return new Promise((resolveListen, reject) => {
    server.once('error', reject);
    server.listen(port, '127.0.0.1', () => resolveListen(server.address().port));
  });
}

export async function startStaticServer() {
  const server = createServer(async (req, res) => {
    try {
      const url = new URL(req.url, 'http://127.0.0.1');
      const pathname = decodeURIComponent(url.pathname);
      const relative =
        pathname === '/'
          ? 'examples/webgpu/index.html'
          : pathname.startsWith('/webgpu-data/')
            ? `build/${pathname.slice(1)}`
            : pathname.slice(1);
      const file = resolve(root, relative);
      if (!file.startsWith(`${root}${sep}`) && file !== root) {
        res.writeHead(403);
        res.end('forbidden');
        return;
      }
      const data = await readFile(file);
      res.writeHead(200, {
        'content-type': mimeTypes.get(extname(file)) ?? 'application/octet-stream',
        'cache-control': 'no-store',
      });
      res.end(data);
    } catch (error) {
      res.writeHead(error.code === 'ENOENT' ? 404 : 500);
      res.end(error.message);
    }
  });
  const port = await listen(server);
  return { server, baseUrl: `http://127.0.0.1:${port}` };
}

async function waitForJson(url, timeoutMs = 10000) {
  const deadline = Date.now() + timeoutMs;
  let lastError = null;
  while (Date.now() < deadline) {
    try {
      const response = await fetch(url);
      if (response.ok) {
        return await response.json();
      }
      lastError = new Error(`${response.status} ${response.statusText}`);
    } catch (error) {
      lastError = error;
    }
    await new Promise((resolveTimeout) => setTimeout(resolveTimeout, 100));
  }
  throw lastError ?? new Error(`timed out waiting for ${url}`);
}

export async function startChrome() {
  requireOk(['default', 'vulkan'].includes(gpuBackend), `unknown GPU backend: ${gpuBackend}`);
  // Opt in on Linux hosts where the default ANGLE path cannot present WebGPU canvases.
  const backendArgs = gpuBackend === 'vulkan'
    ? ['--use-angle=vulkan', '--enable-features=Vulkan'] : [];
  const userDataDir = await mkdtemp(join(tmpdir(), 'datoviz-webgpu-smoke-'));
  const debugServer = createServer();
  const debugPort = await listen(debugServer);
  await new Promise((resolveClose) => debugServer.close(resolveClose));

  const chromeArgs = [
    `--remote-debugging-port=${debugPort}`,
    `--user-data-dir=${userDataDir}`,
    '--no-first-run',
    '--no-default-browser-check',
    '--disable-background-networking',
    '--disable-gpu-sandbox',
    '--enable-unsafe-webgpu',
    ...backendArgs,
    'about:blank',
  ];
  if (!headed) {
    chromeArgs.splice(2, 0, '--headless=new');
  }
  const chrome = spawn(chromePath(), chromeArgs, { stdio: ['ignore', 'ignore', 'pipe'] });

  let stderr = '';
  chrome.stderr.on('data', (chunk) => {
    stderr += chunk.toString();
  });

  let browser;
  let deadline;
  try {
    const version = await waitForJson(`http://127.0.0.1:${debugPort}/json/version`);
    browser = new CdpPage(version.webSocketDebuggerUrl);
    const initializeGpu = async () => {
      await new Promise((accept, reject) => {
        browser.ws.addEventListener('open', accept, { once: true });
        browser.ws.addEventListener('error', reject, { once: true });
      });
      // Initialize and record the GPU process before a headless page requests its adapter.
      return await browser.send('SystemInfo.getInfo');
    };
    const systemInfo = await Promise.race([
      initializeGpu(),
      new Promise((_, reject) => {
        deadline = setTimeout(() => reject(new Error('Chrome GPU initialization timed out')), 15000);
      }),
    ]);
    return { chrome, debugPort, userDataDir, getStderr: () => stderr,
      args: chromeArgs, version, systemInfo };
  } catch (error) {
    chrome.kill('SIGTERM');
    await waitForProcessExit(chrome);
    await removeWithRetry(userDataDir);
    throw new Error(`failed to initialize Chrome CDP/GPU: ${error.message}\n${stderr}`);
  } finally {
    clearTimeout(deadline);
    browser?.close();
  }
}

export async function waitForProcessExit(process, timeoutMs = 5000) {
  if (process.exitCode !== null || process.signalCode !== null) {
    return;
  }
  await new Promise((resolveExit) => {
    const timeout = setTimeout(resolveExit, timeoutMs);
    process.once('exit', () => {
      clearTimeout(timeout);
      resolveExit();
    });
  });
}

export async function removeWithRetry(path, attempts = 20) {
  let lastError = null;
  for (let i = 0; i < attempts; i++) {
    try {
      await rm(path, { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
      return;
    } catch (error) {
      lastError = error;
      await new Promise((resolveTimeout) => setTimeout(resolveTimeout, 100));
    }
  }
  throw lastError;
}

class CdpPage {
  constructor(wsUrl) {
    this.ws = new WebSocket(wsUrl);
    this.nextId = 1;
    this.pending = new Map();
    this.events = new Map();
    this.errors = [];
    this.consoleErrors = [];
    this.ws.addEventListener('message', (event) => this._onMessage(event));
  }

  async open() {
    await new Promise((resolveOpen, reject) => {
      this.ws.addEventListener('open', resolveOpen, { once: true });
      this.ws.addEventListener('error', reject, { once: true });
    });
    await this.send('Page.enable');
    await this.send('Runtime.enable');
    await this.send('Log.enable');
    await this.setDeviceMetrics(
      CAPTURE_CANVAS_WIDTH,
      CAPTURE_CANVAS_HEIGHT + CAPTURE_PAGE_CHROME_HEIGHT,
      CAPTURE_DEVICE_SCALE_FACTOR,
    );
    this.on('Runtime.exceptionThrown', (event) => {
      const detail = event.exceptionDetails;
      this.errors.push(detail.text ?? detail.exception?.description ?? 'Runtime exception');
    });
    this.on('Log.entryAdded', (event) => {
      if (event.entry.level === 'error') {
        if (event.entry.url?.endsWith('/favicon.ico')) {
          return;
        }
        this.errors.push(event.entry.text);
      }
    });
    this.on('Runtime.consoleAPICalled', (event) => {
      if (event.type === 'error') {
        this.consoleErrors.push(event.args.map((arg) => arg.value ?? arg.description).join(' '));
      }
    });
  }

  async setDeviceMetrics(width, height, deviceScaleFactor) {
    await this.send('Emulation.setDeviceMetricsOverride', {
      width,
      height,
      deviceScaleFactor,
      mobile: false,
    });
  }

  close() {
    this.ws.close();
  }

  on(method, fn) {
    const handlers = this.events.get(method) ?? [];
    handlers.push(fn);
    this.events.set(method, handlers);
  }

  _onMessage(event) {
    const message = JSON.parse(event.data);
    if (message.id !== undefined) {
      const pending = this.pending.get(message.id);
      if (pending === undefined) {
        return;
      }
      this.pending.delete(message.id);
      if (message.error !== undefined) {
        pending.reject(new Error(message.error.message));
      } else {
        pending.resolve(message.result);
      }
      return;
    }
    for (const handler of this.events.get(message.method) ?? []) {
      handler(message.params ?? {});
    }
  }

  send(method, params = {}) {
    const id = this.nextId++;
    this.ws.send(JSON.stringify({ id, method, params }));
    return new Promise((resolveSend, reject) => {
      this.pending.set(id, { resolve: resolveSend, reject });
    });
  }

  async navigate(url) {
    this.errors = [];
    this.consoleErrors = [];
    const loaded = new Promise((resolveLoad) => this.on('Page.loadEventFired', resolveLoad));
    await this.send('Page.navigate', { url });
    await loaded;
  }

  async evaluate(expression, awaitPromise = true) {
    const result = await this.send('Runtime.evaluate', {
      expression,
      awaitPromise,
      returnByValue: true,
    });
    if (result.exceptionDetails !== undefined) {
      throw new Error(result.exceptionDetails.exception?.description ??
        result.exceptionDetails.text ?? 'Runtime.evaluate failed');
    }
    return result.result.value;
  }

  async waitFor(expression, timeoutMs = 30000) {
    const deadline = Date.now() + timeoutMs;
    let value = null;
    while (Date.now() < deadline) {
      value = await this.evaluate(expression);
      if (value) {
        return value;
      }
      await new Promise((resolveTimeout) => setTimeout(resolveTimeout, 100));
    }
    throw new Error(`timed out waiting for ${expression}; last=${JSON.stringify(value)}`);
  }

  async canvasRect() {
    return await this.evaluate(`(() => {
      const rect = document.querySelector("#viewport").getBoundingClientRect();
      return { x: rect.left, y: rect.top, width: rect.width, height: rect.height };
    })()`);
  }

  async canvasMetrics() {
    return await this.evaluate(`(() => {
      const canvas = document.querySelector("#viewport");
      if (canvas === null) return null;
      const rect = canvas.getBoundingClientRect();
      return {
        cssWidth: rect.width,
        cssHeight: rect.height,
        framebufferWidth: canvas.width,
        framebufferHeight: canvas.height,
        devicePixelRatio: window.devicePixelRatio,
        viewportWidth: window.innerWidth,
        viewportHeight: window.innerHeight,
      };
    })()`);
  }

  async screenshotCanvas(path, expectedSize = null) {
    const metrics = await this.canvasMetrics();
    requireOk(metrics !== null, `${path}: canvas is missing`);
    if (expectedSize !== null) {
      const expectedWidth = expectedSize.width;
      const expectedHeight = expectedSize.height;
      const expectedCssWidth = expectedSize.cssWidth ?? expectedWidth;
      const expectedCssHeight = expectedSize.cssHeight ?? expectedHeight;
      const expectedDeviceScaleFactor =
        expectedSize.deviceScaleFactor ?? CAPTURE_DEVICE_SCALE_FACTOR;
      const matches = (
        metrics.cssWidth === expectedCssWidth &&
        metrics.cssHeight === expectedCssHeight &&
        metrics.framebufferWidth === expectedWidth &&
        metrics.framebufferHeight === expectedHeight &&
        metrics.devicePixelRatio === expectedDeviceScaleFactor
      );
      requireOk(
        matches,
        `${path}: unexpected capture canvas metrics: ${JSON.stringify(metrics)}; ` +
          `expected CSS=${expectedCssWidth}x${expectedCssHeight}, ` +
          `framebuffer=${expectedWidth}x${expectedHeight}, ` +
          `DPR=${expectedDeviceScaleFactor}`,
      );
    }
    const dataUrl = await this.evaluate(`(() => {
      const canvas = document.querySelector("#viewport");
      return canvas.toDataURL("image/png");
    })()`);
    requireOk(
      typeof dataUrl === 'string' && dataUrl.startsWith('data:image/png;base64,'),
      `${path}: canvas did not produce a PNG data URL`,
    );
    const buffer = Buffer.from(dataUrl.slice('data:image/png;base64,'.length), 'base64');
    await writeFile(path, buffer);
    const coverage = assertPngNonblank(buffer, path);
    if (expectedSize !== null) {
      requireOk(
        buffer.readUInt32BE(16) === expectedSize.width &&
          buffer.readUInt32BE(20) === expectedSize.height,
        `${path}: PNG dimensions do not match ${expectedSize.width}x${expectedSize.height}`,
      );
    }
    return coverage;
  }

  async dragCanvas(dx, dy) {
    const rect = await this.canvasRect();
    const x = rect.x + rect.width / 2;
    const y = rect.y + rect.height / 2;
    await this.send('Input.dispatchMouseEvent', { type: 'mousePressed', x, y, button: 'left', buttons: 1, clickCount: 1 });
    await this.send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: x + dx, y: y + dy, button: 'left', buttons: 1 });
    await this.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: x + dx, y: y + dy, button: 'left', buttons: 0, clickCount: 1 });
  }

  async wheelCanvas(deltaY) {
    const rect = await this.canvasRect();
    await this.send('Input.dispatchMouseEvent', {
      type: 'mouseWheel',
      x: rect.x + rect.width / 2,
      y: rect.y + rect.height / 2,
      deltaX: 0,
      deltaY,
    });
  }
}

function unfilterScanline(filter, current, previous, bytesPerPixel) {
  for (let i = 0; i < current.length; i++) {
    const left = i >= bytesPerPixel ? current[i - bytesPerPixel] : 0;
    const up = previous !== null ? previous[i] : 0;
    const upLeft = previous !== null && i >= bytesPerPixel ? previous[i - bytesPerPixel] : 0;
    let value = current[i];
    if (filter === 1) {
      value += left;
    } else if (filter === 2) {
      value += up;
    } else if (filter === 3) {
      value += Math.floor((left + up) / 2);
    } else if (filter === 4) {
      const p = left + up - upLeft;
      const pa = Math.abs(p - left);
      const pb = Math.abs(p - up);
      const pc = Math.abs(p - upLeft);
      value += pa <= pb && pa <= pc ? left : pb <= pc ? up : upLeft;
    } else if (filter !== 0) {
      throw new Error(`unsupported PNG filter ${filter}`);
    }
    current[i] = value & 0xff;
  }
}

// Decode an 8-bit RGB/RGBA PNG into rows of unfiltered bytes.
function decodePng(buffer, label) {
  requireOk(buffer.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10])), `${label}: not a PNG`);
  let offset = 8;
  let width = 0;
  let height = 0;
  let colorType = 0;
  const idat = [];
  while (offset < buffer.length) {
    const length = buffer.readUInt32BE(offset);
    const type = buffer.subarray(offset + 4, offset + 8).toString('ascii');
    const data = buffer.subarray(offset + 8, offset + 8 + length);
    if (type === 'IHDR') {
      width = data.readUInt32BE(0);
      height = data.readUInt32BE(4);
      requireOk(data[8] === 8, `${label}: unsupported PNG bit depth ${data[8]}`);
      colorType = data[9];
      requireOk(colorType === 2 || colorType === 6, `${label}: unsupported PNG color type ${colorType}`);
    } else if (type === 'IDAT') {
      idat.push(data);
    } else if (type === 'IEND') {
      break;
    }
    offset += 12 + length;
  }
  const channels = colorType === 6 ? 4 : 3;
  const stride = width * channels;
  const raw = inflateSync(Buffer.concat(idat));
  const rows = [];
  let previous = null;
  for (let y = 0, rawOffset = 0; y < height; y++) {
    const filter = raw[rawOffset++];
    const row = Buffer.from(raw.subarray(rawOffset, rawOffset + stride));
    rawOffset += stride;
    unfilterScanline(filter, row, previous, channels);
    rows.push(row);
    previous = row;
  }
  return { width, height, channels, rows };
}

// Fraction of sampled pixels whose RGB channels all differ by at most `tolerance`.
function pngMatchFraction(a, b, tolerance = 8) {
  if (a.width !== b.width || a.height !== b.height) return 0;
  const step = Math.max(1, Math.floor(a.width / 160));
  let total = 0;
  let matching = 0;
  for (let y = 0; y < a.height; y += step) {
    for (let x = 0; x < a.width; x += step) {
      const i = x * a.channels;
      const j = x * b.channels;
      total++;
      if (
        Math.abs(a.rows[y][i] - b.rows[y][j]) <= tolerance &&
        Math.abs(a.rows[y][i + 1] - b.rows[y][j + 1]) <= tolerance &&
        Math.abs(a.rows[y][i + 2] - b.rows[y][j + 2]) <= tolerance
      ) {
        matching++;
      }
    }
  }
  return total === 0 ? 0 : matching / total;
}

function assertPngNonblank(buffer, label) {
  requireOk(buffer.subarray(0, 8).equals(Buffer.from([137, 80, 78, 71, 13, 10, 26, 10])), `${label}: not a PNG`);
  let offset = 8;
  let width = 0;
  let height = 0;
  let colorType = 0;
  const idat = [];
  while (offset < buffer.length) {
    const length = buffer.readUInt32BE(offset);
    const type = buffer.subarray(offset + 4, offset + 8).toString('ascii');
    const data = buffer.subarray(offset + 8, offset + 8 + length);
    if (type === 'IHDR') {
      width = data.readUInt32BE(0);
      height = data.readUInt32BE(4);
      requireOk(data[8] === 8, `${label}: unsupported PNG bit depth ${data[8]}`);
      colorType = data[9];
      requireOk(colorType === 2 || colorType === 6, `${label}: unsupported PNG color type ${colorType}`);
    } else if (type === 'IDAT') {
      idat.push(data);
    } else if (type === 'IEND') {
      break;
    }
    offset += 12 + length;
  }
  const channels = colorType === 6 ? 4 : 3;
  const stride = width * channels;
  const raw = inflateSync(Buffer.concat(idat));
  let rawOffset = 0;
  let previous = null;
  const colors = new Set();
  let brightPixels = 0;
  let brightMinX = width;
  let brightMinY = height;
  let brightMaxX = -1;
  let brightMaxY = -1;
  for (let y = 0; y < height; y++) {
    const filter = raw[rawOffset++];
    const row = Buffer.from(raw.subarray(rawOffset, rawOffset + stride));
    rawOffset += stride;
    unfilterScanline(filter, row, previous, channels);
    previous = row;
    for (let x = 0; x < width; x += Math.max(1, Math.floor(width / 80))) {
      const i = x * channels;
      const r = row[i + 0];
      const g = row[i + 1];
      const b = row[i + 2];
      colors.add(`${r},${g},${b}`);
      if (r + g + b > 48) {
        brightPixels++;
        brightMinX = Math.min(brightMinX, x);
        brightMinY = Math.min(brightMinY, y);
        brightMaxX = Math.max(brightMaxX, x);
        brightMaxY = Math.max(brightMaxY, y);
      }
    }
  }
  requireOk(colors.size > 1 && brightPixels > 16, `${label}: screenshot appears blank`);
  return {
    width,
    height,
    brightPixels,
    brightBounds: { minX: brightMinX, minY: brightMinY, maxX: brightMaxX, maxY: brightMaxY },
  };
}

async function smokeFixedDesignHiDpi(page, path, screenshotPath) {
  await page.setDeviceMetrics(904, 700, 1.25);
  const metrics = await page.waitFor(`(() => {
    const canvas = document.querySelector("#viewport");
    const scene = window.__datovizWasmScene;
    if (canvas === null || scene === null || scene === undefined) return false;
    const rect = canvas.getBoundingClientRect();
    const point = scene._canvasPoint({ clientX: rect.left + rect.width / 2, clientY: rect.top + rect.height / 2 });
    const value = {
      clientWidth: canvas.clientWidth,
      clientHeight: canvas.clientHeight,
      displayWidth: rect.width,
      displayHeight: rect.height,
      framebufferWidth: canvas.width,
      framebufferHeight: canvas.height,
      devicePixelRatio: window.devicePixelRatio,
      scaleX: scene._lastResize?.scaleX,
      scaleY: scene._lastResize?.scaleY,
      point,
    };
    return canvas.width === 1600 && canvas.height === 900 ? value : false;
  })()`, 15000);
  requireOk(
    metrics.clientWidth === 1280 && metrics.clientHeight === 720,
    `${path}: transformed canvas lost its fixed logical box: ${JSON.stringify(metrics)}`,
  );
  requireOk(
    metrics.displayWidth < metrics.clientWidth && metrics.displayHeight < metrics.clientHeight,
    `${path}: fixed canvas was not fitted with a display transform: ${JSON.stringify(metrics)}`,
  );
  requireOk(
    metrics.devicePixelRatio === 1.25 && metrics.scaleX === 1.25 && metrics.scaleY === 1.25,
    `${path}: HiDPI canvas scale is inconsistent: ${JSON.stringify(metrics)}`,
  );
  requireOk(
    Math.abs(metrics.point.x - 640) < 1e-6 && Math.abs(metrics.point.y - 360) < 1e-6,
    `${path}: transformed canvas center did not map to figure center: ${JSON.stringify(metrics)}`,
  );
  const coverage = await page.screenshotCanvas(
    screenshotPath.replace('.png', '-hidpi.png'),
    {
      width: 1600,
      height: 900,
      cssWidth: metrics.displayWidth,
      cssHeight: metrics.displayHeight,
      deviceScaleFactor: 1.25,
    },
  );
  requireOk(
    coverage.brightBounds.maxX >= 0.65 * coverage.width,
    `${path}: HiDPI rendering remains confined to the left of the canvas: ${JSON.stringify(coverage)}`,
  );
  await page.setDeviceMetrics(
    CAPTURE_CANVAS_WIDTH,
    CAPTURE_CANVAS_HEIGHT + CAPTURE_PAGE_CHROME_HEIGHT,
    CAPTURE_DEVICE_SCALE_FACTOR,
  );
  await page.waitFor(`(() => {
    const canvas = document.querySelector("#viewport");
    return canvas?.width === ${CAPTURE_CANVAS_WIDTH} && canvas?.height === ${CAPTURE_CANVAS_HEIGHT};
  })()`, 15000);
  return metrics;
}

export async function createPage(debugPort) {
  const response = await fetch(`http://127.0.0.1:${debugPort}/json/new?about:blank`, {
    method: 'PUT',
  });
  requireOk(response.ok, `failed to create Chrome target: ${response.status}`);
  const target = await response.json();
  const page = new CdpPage(target.webSocketDebuggerUrl);
  await page.open();
  return page;
}

async function assertEffectLimitations(page, path, expectedLimitations = []) {
  if (expectedLimitations.length === 0) return;
  const notice = await page.evaluate(`(() => {
    const limitations = document.querySelector("#limitations");
    return {
      hidden: limitations?.hidden ?? true,
      text: limitations?.textContent ?? "",
    };
  })()`);
  requireOk(!notice.hidden, `${path}: expected a visible WebGPU rendering-difference warning`);
  for (const expected of expectedLimitations) {
    requireOk(notice.text.includes(expected), `${path}: missing WebGPU warning text ${expected}`);
  }
}

async function assertWasmAssetLoading(page, path) {
  const proof = await page.evaluate(`(() => {
    const names = performance.getEntriesByType("resource").map((entry) => entry.name);
    const runtime = names.filter((name) => /datoviz_wasm_scene\\.(mjs|wasm|data)\\?/.test(name));
    const versions = runtime.map((name) => new URL(name).searchParams.get("v"));
    return {
      runtime,
      versions,
      manifest: names.some((name) => name.endsWith("datoviz_wasm_scene.assets.json")),
      overlayHidden: document.querySelector("#network-loading")?.hidden ?? false,
    };
  })()`);
  requireOk(proof.manifest, `${path}: WASM asset manifest was not requested`);
  requireOk(
    proof.runtime.length === 3,
    `${path}: expected three versioned runtime assets (${JSON.stringify(proof.runtime)})`,
  );
  requireOk(
    proof.versions.every((version) => version === proof.versions[0] && /^sha256-[a-f0-9]{64}$/.test(version)),
    `${path}: runtime assets do not share one content-derived version`,
  );
  requireOk(proof.overlayHidden, `${path}: loading overlay remained visible after first render`);
}

async function assertWasmPageDisposed(page, path) {
  const destroyed = await page.evaluate(`(async () => {
    const scene = window.__datovizWasmScene;
    const session = window.__datovizWasmSession;
    if (scene === undefined || scene === null || scene.scene === 0 || !session) return false;
    window.dispatchEvent(new Event("pagehide"));
    // Observe the event's disposal; invoking destroy() here would hide a missing handler.
    let timeout;
    try {
      await Promise.race([
        session.renderQueue,
        new Promise((_, reject) => {
          timeout = setTimeout(() => reject(new Error("pagehide disposal timed out")), 15000);
        }),
      ]);
    } finally {
      clearTimeout(timeout);
    }
    return window.__datovizWasmScene === null && window.__datovizWasmSession === null &&
      scene.scene === 0 && session.scene === null;
  })()`);
  requireOk(destroyed, `${path}: WASM scene did not finish disposal after pagehide`);
}

// Destroy the live session's owned GPUDevice from outside Datoviz and check that the session moved
// to a distinct device: scene, runtime and canvas use it, a fresh frame is visible and matches the
// pre-loss frame, a fresh readback is nonblank, and a late failure from the old generation does not
// recover again. In control mode the legacy same-device rebuild replaces the recovery transaction,
// and the same checks must fail.
async function crashGpuProcess(debugPort) {
  const response = await fetch(`http://127.0.0.1:${debugPort}/json/version`);
  const { webSocketDebuggerUrl } = await response.json();
  const ws = new WebSocket(webSocketDebuggerUrl);
  try {
    await new Promise((accept, reject) => {
      ws.addEventListener('open', accept, { once: true });
      ws.addEventListener('error', reject, { once: true });
    });
    const reply = new Promise((accept) => ws.addEventListener('message', (event) => accept(JSON.parse(event.data)), { once: true }));
    ws.send(JSON.stringify({ id: 1, method: 'Browser.crashGpuProcess' }));
    const message = await Promise.race([reply, new Promise((accept) => setTimeout(() => accept(null), 5000))]);
    requireOk(message !== null && message.error === undefined, `Browser.crashGpuProcess failed: ${JSON.stringify(message)}`);
  } finally {
    ws.close();
  }
}

async function smokeDeviceLoss(page, path, screenshotPath, mode, debugPort = null) {
  const beforePath = screenshotPath.replace('.png', '-before-loss.png');
  const afterPath = screenshotPath.replace('.png', `-after-loss-${mode}.png`);
  await page.screenshotCanvas(beforePath);
  const before = decodePng(await readFile(beforePath), beforePath);
  const probeSetup = await page.evaluate(`(async () => {
    const session = window.__datovizWasmSession;
    const controller = session?._device ?? null;
    if (!session || controller === null || controller.gpu === null || !window.__datovizWasmScene) {
      return { error: "missing live session device controller" };
    }
    await session.renderQueue;
    const old = controller.gpu.device;
    const oldGeneration = controller.generation;
    const ownedBefore = controller.owned;
    if (${JSON.stringify(mode)} === "control") {
      // Legacy behaviour: rebuild the DRP2 runtime on the same device.
      session._recoverDevice = function () {
        return this._enqueue(() => this.scene.recoverRuntime());
      };
    }
    window.__datovizDeviceLossSetup = {
      old, oldGeneration, ownedBefore, started: performance.now(),
      lost: old.lost.then((info) => ({ reason: info.reason, message: info.message })),
    };
    return {};
  })()`);
  requireOk(probeSetup?.error === undefined, `${path}: device-loss probe failed: ${probeSetup?.error}`);
  if (mode === 'gpu-crash') {
    requireOk(debugPort !== null, `${path}: GPU crash injection needs the Chrome debug port`);
    await crashGpuProcess(debugPort);
  } else {
    await page.evaluate(`(() => { window.__datovizDeviceLossSetup.old.destroy(); return true; })()`);
  }
  const probe = await page.evaluate(`(async () => {
    const session = window.__datovizWasmSession;
    const controller = session._device;
    const { old, oldGeneration, ownedBefore, started } = window.__datovizDeviceLossSetup;
    const lossInfo = await window.__datovizDeviceLossSetup.lost;
    const deadline = performance.now() + 20000;
    let settledMs = null;
    while (performance.now() < deadline) {
      await new Promise((resolve) => setTimeout(resolve, 50));
      await session.renderQueue;
      const idle = session._deviceRecovery === null && !session.recovering;
      const done = controller.generation > oldGeneration || session.deviceFailure !== null ||
        (${JSON.stringify(mode)} === "control" && performance.now() - started > 1500);
      if (idle && done) {
        settledMs = Math.round(performance.now() - started);
        break;
      }
    }
    const scene = window.__datovizWasmScene;
    const current = controller.gpu?.device ?? null;
    const statusNode = document.querySelector("#status");
    const status = statusNode?.textContent ?? "";
    const checks = {
      settled: settledMs !== null,
      generationAdvanced: controller.generation === oldGeneration + 1,
      distinctDevice: current !== null && current !== old,
      ownedPreserved: controller.owned === ownedBefore,
      sceneOnCurrent: scene?.gpu?.device === current,
      runtimeOnCurrent: scene?.runtime?.device === current,
      runtimeNotOnLostDevice: scene?.runtime !== null && scene?.runtime?.device !== old,
      noDeviceFailure: session.deviceFailure === null,
      statusRendered: status.startsWith("Rendered") && !statusNode?.classList.contains("error"),
    };
    let readback = null;
    try {
      const rgba = await scene.captureRgba();
      const data = rgba.data;
      const colors = new Set();
      let foreground = 0;
      const step = Math.max(1, Math.floor(rgba.width / 160));
      for (let y = 0; y < rgba.height; y += step) {
        for (let x = 0; x < rgba.width; x += step) {
          const i = 4 * (y * rgba.width + x);
          colors.add(data[i] + "," + data[i + 1] + "," + data[i + 2]);
          if (Math.abs(data[i] - data[0]) + Math.abs(data[i + 1] - data[1]) + Math.abs(data[i + 2] - data[2]) > 24) {
            foreground++;
          }
        }
      }
      readback = { width: rgba.width, height: rgba.height, sampledColors: colors.size, foreground };
    } catch (error) {
      readback = { error: error instanceof Error ? error.message : String(error) };
    }
    checks.freshReadback = readback.error === undefined && readback.sampledColors > 1 && readback.foreground > 16;
    const generationAfter = controller.generation;
    try {
      await session.recoverAfterRenderError(new Error("late obsolete failure"), { generation: oldGeneration });
    } catch (error) {
      // The legacy control path may reject here; the generation check below decides.
    }
    await session.renderQueue;
    checks.lateFailureIgnored = controller.generation === generationAfter;
    window.__datovizDeviceLossProbe = { old, replacement: current, generation: controller.generation };
    return {
      lossInfo, oldGeneration, generation: controller.generation, owned: controller.owned,
      settledMs, status, readback, checks,
      deviceFailure: session.deviceFailure?.message ?? null,
    };
  })()`);
  requireOk(probe?.error === undefined, `${path}: device-loss probe failed: ${probe?.error}`);
  let visible = null;
  let visibleError = null;
  try {
    visible = await page.screenshotCanvas(afterPath);
  } catch (error) {
    visibleError = error.message;
  }
  let matchFraction = 0;
  if (visible !== null) {
    matchFraction = pngMatchFraction(before, decodePng(await readFile(afterPath), afterPath));
  }
  probe.checks.visibleAfterReplacement = visible !== null;
  probe.checks.matchesPreLossFrame = matchFraction >= 0.95;
  const failed = Object.entries(probe.checks).filter(([, ok]) => !ok).map(([name]) => name);
  const result = { mode, ...probe, visible, visibleError, matchFraction, failed };
  if (mode !== 'control') {
    requireOk(failed.length === 0, `${path}: device-loss replacement failed ${failed.join(', ')}: ${JSON.stringify(result)}`);
  } else {
    // The control must fail on device identity, not only on incidental checks.
    requireOk(
      failed.includes('distinctDevice') && failed.includes('generationAdvanced'),
      `${path}: legacy same-device rebuild was not rejected: ${JSON.stringify(result)}`,
    );
  }
  return result;
}

// Check that later work ran on the replacement device recorded by smokeDeviceLoss().
async function assertDeviceLossReplacementInUse(page, path) {
  const state = await page.evaluate(`(() => {
    const probe = window.__datovizDeviceLossProbe;
    const session = window.__datovizWasmSession;
    const scene = window.__datovizWasmScene;
    if (!probe || !session || !scene) return { ok: false, reason: "missing probe state" };
    return {
      ok: scene.runtime?.device === probe.replacement && session._device?.generation === probe.generation &&
        session.deviceFailure === null,
      generation: session._device?.generation ?? null,
    };
  })()`);
  requireOk(state.ok, `${path}: later work did not stay on the replacement device: ${JSON.stringify(state)}`);
}

// Page-side helpers shared by the device-loss scenarios.
const DEVICE_LOSS_PAGE_HELPERS = `
  const lossSettle = async (session, oldGeneration, started) => {
    const deadline = performance.now() + 20000;
    while (performance.now() < deadline) {
      await new Promise((resolve) => setTimeout(resolve, 50));
      await session.renderQueue;
      const controller = session._device;
      if (session._deviceRecovery === null && !session.recovering &&
          (controller.generation > oldGeneration || session.deviceFailure !== null)) {
        return Math.round(performance.now() - started);
      }
    }
    return null;
  };
  const lossReadback = async (scene) => {
    try {
      const rgba = await scene.captureRgba();
      const data = rgba.data;
      const colors = new Set();
      let foreground = 0;
      const step = Math.max(1, Math.floor(rgba.width / 160));
      for (let y = 0; y < rgba.height; y += step) {
        for (let x = 0; x < rgba.width; x += step) {
          const i = 4 * (y * rgba.width + x);
          colors.add(data[i] + "," + data[i + 1] + "," + data[i + 2]);
          if (Math.abs(data[i] - data[0]) + Math.abs(data[i + 1] - data[1]) + Math.abs(data[i + 2] - data[2]) > 24) {
            foreground++;
          }
        }
      }
      return { ok: colors.size > 1 && foreground > 16, sampledColors: colors.size, foreground };
    } catch (error) {
      return { ok: false, error: error instanceof Error ? error.message : String(error) };
    }
  };
  const lossStatusRendered = () => {
    const node = document.querySelector("#status");
    return (node?.textContent ?? "").startsWith("Rendered") && !node?.classList.contains("error");
  };
`;

// Combined device-loss cases on a live route: animated, stress (resize/input/concurrent renders)
// and borrowed. `mode` is "replace" (external GPUDevice.destroy()) or "gpu-crash".
async function smokeDeviceLossScenario(page, baseUrl, path, scenario, mode, screenshotPath, debugPort) {
  requireOk(['animated', 'stress', 'borrowed'].includes(scenario), `unknown device-loss scenario ${scenario}`);
  requireOk(mode === 'replace' || mode === 'gpu-crash', `--device-loss-scenario needs --device-loss or --device-loss-gpu-crash`);
  await page.navigate(`${baseUrl}${path}`);
  const initialStatus = await page.waitFor(`(() => {
    const status = document.querySelector("#status");
    const text = status?.textContent ?? "";
    if (status?.classList.contains("error")) return "ERROR: " + text;
    return text.startsWith("Rendered ") && text;
  })()`, 45000);
  requireOk(!String(initialStatus).startsWith('ERROR:'), initialStatus);
  if (scenario === 'animated') {
    const animating = await page.waitFor(`(() => {
      const scene = window.__datovizWasmScene;
      const session = window.__datovizWasmSession;
      return session?.demo?.animate === true && session.animationFrame !== 0 &&
        (scene?.runtime?.packetFrameIndex ?? 0) > 3;
    })()`, 15000);
    requireOk(animating, `${path}: animated route did not animate before loss`);
  }
  if (scenario === 'borrowed') {
    // Replace the page's owned session by a session on a caller-owned device. The caller wraps
    // its own GPUDevice.destroy() to observe whether Datoviz ever calls it.
    const setup = await page.evaluate(`(async () => {
      const { WasmSceneSession } = await import("/web/wasm/session.js");
      const { initWebGPU } = await import("/web/drp2/webgpu.js");
      const live = window.__datovizWasmSession;
      const demo = live.demo;
      const logicalWidth = live.logicalWidth;
      const logicalHeight = live.logicalHeight;
      await live.destroy();
      const canvas = document.querySelector("#viewport");
      const statusNode = document.querySelector("#status");
      const callerAcquire = async () => {
        const gpu = Object.freeze(await initWebGPU(canvas, {}));
        const device = gpu.device;
        const externalDestroy = device.destroy.bind(device);
        const record = { gpu, datovizDestroyCalls: 0, externalDestroy };
        device.destroy = () => { record.datovizDestroyCalls++; externalDestroy(); };
        return record;
      };
      const records = [await callerAcquire()];
      const calls = [];
      const session = new WasmSceneSession({
        canvas, logicalWidth, logicalHeight, gpu: records[0].gpu,
        status: (message, error) => {
          statusNode.textContent = message;
          statusNode.classList.toggle("error", error === true);
        },
        onScene: (scene) => { window.__datovizWasmScene = scene; },
        replaceDevice: async (info) => {
          calls.push({ generation: info.generation, reason: info.reason, signal: info.signal instanceof AbortSignal });
          const record = await callerAcquire();
          records.push(record);
          return record.gpu;
        },
      });
      window.__datovizWasmSession = session;
      window.__datovizBorrowed = { records, calls };
      await session.load(demo);
      return { owned: session._device.owned, generation: session._device.generation };
    })()`);
    requireOk(setup.owned === false && setup.generation === 1, `${path}: borrowed session setup failed: ${JSON.stringify(setup)}`);
  }
  const beforePath = screenshotPath.replace('.png', `-before-${scenario}.png`);
  const afterPath = screenshotPath.replace('.png', `-after-${scenario}-${mode}.png`);
  let before = null;
  if (scenario !== 'animated') {
    await page.screenshotCanvas(beforePath);
    before = decodePng(await readFile(beforePath), beforePath);
  }
  await page.evaluate(`(async () => {
    const session = window.__datovizWasmSession;
    await session.renderQueue;
    const old = session._device.gpu.device;
    window.__datovizLossErrors = [];
    window.addEventListener("error", (event) => window.__datovizLossErrors.push(String(event.message)));
    window.addEventListener("unhandledrejection", (event) => window.__datovizLossErrors.push(String(event.reason?.message ?? event.reason)));
    window.__datovizScenarioSetup = {
      old, oldGeneration: session._device.generation, started: performance.now(),
      lost: old.lost.then((info) => ({ reason: info.reason, message: info.message })),
    };
    return true;
  })()`);
  if (mode === 'gpu-crash') {
    await crashGpuProcess(debugPort);
  } else if (scenario === 'borrowed') {
    await page.evaluate(`(() => { window.__datovizBorrowed.records[0].externalDestroy(); return true; })()`);
  } else {
    await page.evaluate(`(() => { window.__datovizScenarioSetup.old.destroy(); return true; })()`);
  }
  const probe = await page.evaluate(`(async () => {
    ${DEVICE_LOSS_PAGE_HELPERS}
    const session = window.__datovizWasmSession;
    const { old, oldGeneration, started } = window.__datovizScenarioSetup;
    const canvas = document.querySelector("#viewport");
    const scenario = ${JSON.stringify(scenario)};
    let burst = null;
    if (scenario === "stress") {
      // Resize, pointer input and concurrent render requests while the loss is being handled.
      const width = canvas.style.width;
      const rect = canvas.getBoundingClientRect();
      const rejected = [];
      canvas.style.width = Math.round(rect.width * 0.8) + "px";
      for (let i = 0; i < 3; i++) {
        canvas.dispatchEvent(new PointerEvent("pointermove", {
          clientX: rect.left + (0.3 + 0.1 * i) * rect.width, clientY: rect.top + 0.5 * rect.height,
          pointerId: 1, bubbles: true,
        }));
        session.requestRender();
        void session.render().catch((error) => rejected.push(error?.message ?? String(error)));
      }
      await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
      canvas.style.width = width;
      session.requestRender();
      burst = { rejected };
    }
    const lossInfo = await window.__datovizScenarioSetup.lost;
    const settledMs = await lossSettle(session, oldGeneration, started);
    const controller = session._device;
    // Let resize-observer and render requests issued during recovery finish.
    for (let i = 0; i < 10; i++) await new Promise((resolve) => requestAnimationFrame(resolve));
    await session.renderQueue;
    const scene = window.__datovizWasmScene;
    const current = controller.gpu?.device ?? null;
    const checks = {
      settled: settledMs !== null,
      generationAdvancedOnce: controller.generation === oldGeneration + 1,
      distinctDevice: current !== null && current !== old,
      sceneOnCurrent: scene?.gpu?.device === current,
      runtimeOnCurrent: scene?.runtime?.device === current,
      noDeviceFailure: session.deviceFailure === null,
      statusRendered: lossStatusRendered(),
    };
    let animation = null;
    if (scenario === "animated") {
      // Exactly one animation loop: about one render per animation frame on the new device.
      const render = session.render;
      let renders = 0;
      session.render = function (...args) { renders++; return render.apply(this, args); };
      const frame0 = scene.runtime?.packetFrameIndex ?? 0;
      for (let i = 0; i < 60; i++) await new Promise((resolve) => requestAnimationFrame(resolve));
      const frame1 = scene.runtime?.packetFrameIndex ?? 0;
      session.render = render;
      animation = { renders, frames: frame1 - frame0, animationFrame: session.animationFrame };
      checks.animationResumed = session.animationFrame !== 0 && frame1 - frame0 >= 20;
      checks.singleAnimationLoop = renders >= 20 && renders <= 75;
      checks.runtimeStillOnCurrent = scene.runtime?.device === current;
    }
    let borrowed = null;
    if (scenario === "borrowed") {
      const { records, calls } = window.__datovizBorrowed;
      borrowed = {
        calls,
        datovizDestroyCalls: records.map((record) => record.datovizDestroyCalls),
        owned: controller.owned,
      };
      checks.stillBorrowed = controller.owned === false;
      checks.callbackOnce = calls.length === 1 && calls[0].generation === oldGeneration && calls[0].signal;
      checks.replacementIsCallerDevice = records.length === 2 && current === records[1].gpu.device;
      checks.datovizNeverDestroyed = records.every((record) => record.datovizDestroyCalls === 0);
    }
    const readback = await lossReadback(scene);
    checks.freshReadback = readback.ok;
    checks.noUnhandledErrors = window.__datovizLossErrors.length === 0;
    window.__datovizScenarioState = { generation: controller.generation };
    return {
      scenario, lossInfo, oldGeneration, generation: controller.generation, settledMs, checks,
      animation, borrowed, burst, readback, errors: window.__datovizLossErrors,
      deviceFailure: session.deviceFailure?.message ?? null,
    };
  })()`);
  let matchFraction = null;
  if (before !== null) {
    try {
      await page.screenshotCanvas(afterPath);
      matchFraction = pngMatchFraction(before, decodePng(await readFile(afterPath), afterPath));
      probe.visibleError = null;
    } catch (error) {
      matchFraction = 0;
      probe.visibleError = error.message;
    }
    probe.checks.visibleAfterReplacement = probe.visibleError === null;
    probe.checks.matchesPreLossFrame = matchFraction >= 0.95;
  }
  if (scenario === 'borrowed') {
    // Disposal detaches a borrowed device without destroying it.
    const disposed = await page.evaluate(`(async () => {
      const session = window.__datovizWasmSession;
      await session.destroy();
      return window.__datovizBorrowed.records.map((record) => record.datovizDestroyCalls);
    })()`);
    probe.borrowed.destroyCallsAfterDispose = disposed;
    probe.checks.disposeKeepsBorrowed = disposed.every((count) => count === 0);
  }
  const failed = Object.entries(probe.checks).filter(([, ok]) => !ok).map(([name]) => name);
  const result = { mode, ...probe, matchFraction, failed };
  requireOk(failed.length === 0, `${path}: device-loss ${scenario} failed ${failed.join(', ')}: ${JSON.stringify(result)}`);
  return { initialStatus, deviceLoss: result };
}

// Content identity of the prebuilt WASM payload the browser loaded.
async function wasmPayloadIdentity() {
  const identity = {};
  for (const name of ['datoviz_wasm_scene.mjs', 'datoviz_wasm_scene.wasm', 'datoviz_wasm_scene.data']) {
    const file = resolve(root, 'build-wasm-scene/wasm', name);
    if (existsSync(file)) {
      identity[name] = createHash('sha256').update(await readFile(file)).digest('hex');
    }
  }
  return identity;
}

async function smokeWasmPage(
  page,
  baseUrl,
  path,
  expectedStatus,
  screenshotPath,
  expectedLimitations = [],
  options = {},
) {
  await page.navigate(`${baseUrl}${path}`);
  requireOk(
    await page.evaluate('typeof navigator.gpu === "object"'),
    `navigator.gpu is not available for ${path}`,
  );
  await assertEffectLimitations(page, path, expectedLimitations);
  const initialStatus = await page.waitFor(`(() => {
    const status = document.querySelector("#status");
    const text = status?.textContent ?? "";
    if (status?.classList.contains("error")) return "ERROR: " + text;
    return (text.includes(${JSON.stringify(expectedStatus)}) || text.startsWith("Rendered ")) && text;
  })()`, 45000);
  requireOk(!String(initialStatus).startsWith('ERROR:'), initialStatus);
  await assertWasmAssetLoading(page, path);
  await page.screenshotCanvas(screenshotPath, {
    width: CAPTURE_CANVAS_WIDTH,
    height: CAPTURE_CANVAS_HEIGHT,
  });
  let deviceLoss = null;
  if (options.deviceLoss) {
    deviceLoss = await smokeDeviceLoss(page, path, screenshotPath, options.deviceLoss, options.debugPort ?? null);
    if (options.deviceLoss === 'control') {
      await assertWasmPageDisposed(page, path);
      return { initialStatus, deviceLoss };
    }
  }
  const usesPacketRuntime = await page.evaluate(`(() => {
    const scene = window.__datovizWasmScene;
    return scene?.runtime?.stream?.name === "drp2_packet_set";
  })()`);
  requireOk(usesPacketRuntime, `${path}: WASM scene did not use DRP2 packet runtime`);
  // Direct packet assertions need exclusive execution; the demo's timer uses the same device.
  const resumeAnimation = await page.evaluate(`(async () => {
    const session = window.__datovizWasmSession;
    const active = session?.demo?.animate === true && session.animationFrame !== 0;
    if (active) {
      session.stopAnimationLoop();
      await session.renderQueue;
    }
    return active;
  })()`);
  const packetLifecycle = await page.evaluate(`(async () => {
    const scene = window.__datovizWasmScene;
    if (scene === undefined || scene === null || scene.scene === 0 || scene.runtime === null) {
      return "missing live scene";
    }
    // This probe drives the runtime directly, so the session must not execute concurrently.
    const session = window.__datovizWasmSession;
    session?.stopAnimationLoop();
    await session?.renderQueue;
    await scene._runtimeExecution;
    const cloneSpan = (span) => ({
      packet: new Uint8Array(span.packet),
      arena: new Uint8Array(span.arena),
    });
    const clonePacketSet = (packetSet) => ({
      setup: cloneSpan(packetSet.setup),
      update: cloneSpan(packetSet.update),
      frame: cloneSpan(packetSet.frame),
      resource_version: packetSet.resource_version,
      frame_index: packetSet.frame_index,
      source: packetSet.source,
      artifact_resource_version: packetSet.artifact_resource_version,
      artifact_frame_index: packetSet.artifact_frame_index,
      artifact_spans_copied: packetSet.artifact_spans_copied,
      artifact_released: packetSet.artifact_released,
    });
    const packetStats = (packetSet) => ({
      setup: packetSet.setup.packet.byteLength,
      update: packetSet.update.packet.byteLength,
      frame: packetSet.frame.packet.byteLength,
      updateArena: packetSet.update.arena.byteLength,
    });

    const first = clonePacketSet(scene.emitPackets());
    const firstStats = packetStats(first);
    if (firstStats.update === 0 || firstStats.frame === 0) {
      return "missing split packet bytes " + JSON.stringify(firstStats);
    }
    if (firstStats.updateArena === 0) {
      return "missing update payload arena";
    }
    await scene.runtime.executePacketSet(first);
    const second = clonePacketSet(scene.emitPackets());
    await scene.runtime.executePacketSet(second);

    let staleRejected = false;
    try {
      await scene.runtime.executePacketSet(first);
    } catch (error) {
      staleRejected = String(error.message).includes("stale DRP2 packet");
      if (!staleRejected) throw error;
    }
    if (!staleRejected) {
      return "stale packet was accepted after newer emit";
    }

    const resetPacket = clonePacketSet(scene.emitPackets());
    const resetStats = packetStats(resetPacket);
    if (resetStats.setup > 0) {
      await scene.runtime.executePacketSet(resetPacket, { reset: true, replaceExistingResources: false });
      const afterReset = clonePacketSet(scene.emitPackets());
      await scene.runtime.executePacketSet(afterReset);

      let staleAfterResetRejected = false;
      try {
        await scene.runtime.executePacketSet(resetPacket);
      } catch (error) {
        staleAfterResetRejected = String(error.message).includes("stale DRP2 packet");
        if (!staleAfterResetRejected) throw error;
      }
      if (!staleAfterResetRejected) {
        return "stale packet was accepted after runtime reset";
      }
    }

    return {
      first: firstStats,
      reset: resetStats,
      resource_version: scene.runtime.packetResourceVersion,
      frame_index: scene.runtime.packetFrameIndex,
    };
  })()`);
  requireOk(typeof packetLifecycle === 'object', `${path}: packet lifecycle failed: ${packetLifecycle}`);
  if (resumeAnimation) {
    await page.evaluate('window.__datovizWasmSession.startAnimationLoop()');
  }
  const resizeLifecycle = await page.evaluate(`(async () => {
    const scene = window.__datovizWasmScene;
    const session = window.__datovizWasmSession;
    const canvas = document.querySelector("#viewport");
    const stage = document.querySelector("#stage");
    if (scene === undefined || scene === null || scene.scene === 0 || scene.runtime === null) {
      return "missing live scene";
    }
    if (session === undefined || session === null || stage === null) {
      return "missing live session";
    }
    const beforeRect = canvas.getBoundingClientRect();
    const stageRect = stage.getBoundingClientRect();
    const before = {
      width: canvas.width,
      height: canvas.height,
      clientWidth: canvas.clientWidth,
      clientHeight: canvas.clientHeight,
      displayWidth: beforeRect.width,
      displayHeight: beforeRect.height,
      resource_version: scene.runtime.packetResourceVersion,
      frame_index: scene.runtime.packetFrameIndex,
    };
    stage.style.width = Math.max(96, Math.floor(stageRect.width * 0.75)) + "px";
    stage.style.height = Math.max(96, Math.floor(stageRect.height * 0.75)) + "px";
    stage.style.justifySelf = "center";
    stage.style.alignSelf = "center";
    await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    const fittedRect = canvas.getBoundingClientRect();
    if (canvas.clientWidth !== before.clientWidth || canvas.clientHeight !== before.clientHeight) {
      return "fixed canvas logical box changed during stage fit";
    }
    if (canvas.width !== before.width || canvas.height !== before.height) {
      return "stage fit changed the fixed canvas framebuffer";
    }
    if (fittedRect.width >= before.displayWidth || fittedRect.height >= before.displayHeight) {
      return "stage fit did not shrink the transformed display box";
    }
    await session.render();
    const afterScene = window.__datovizWasmScene;
    if (afterScene?.runtime?.stream?.name !== "drp2_packet_set") {
      return "resize render left packet runtime";
    }
    if (afterScene.runtime.packetFrameIndex <= before.frame_index) {
      return "resize packet frame index did not advance";
    }
    const result = {
      before,
      after: {
        width: canvas.width,
        height: canvas.height,
        clientWidth: canvas.clientWidth,
        clientHeight: canvas.clientHeight,
        displayWidth: fittedRect.width,
        displayHeight: fittedRect.height,
        resource_version: afterScene.runtime.packetResourceVersion,
        frame_index: afterScene.runtime.packetFrameIndex,
      },
    };
    stage.style.removeProperty("width");
    stage.style.removeProperty("height");
    stage.style.removeProperty("justify-self");
    stage.style.removeProperty("align-self");
    await new Promise((resolve) => requestAnimationFrame(() => requestAnimationFrame(resolve)));
    return result;
  })()`);
  requireOk(typeof resizeLifecycle === 'object', `${path}: resize lifecycle failed: ${resizeLifecycle}`);
  if (path.includes('showcases_terrain_relief')) {
    await smokeFixedDesignHiDpi(page, path, screenshotPath);
  }
  await page.dragCanvas(48, 24);
  await page.wheelCanvas(-180);
  if (path.includes('showcases_cortical_activity')) {
    const staleProfile = await page.evaluate(`(async () => {
      try {
        await window.__datovizWasmScene.constructor.createScenario(null,
          "showcases_cortical_activity", { presentationVersion: "smoke-stale-profile" });
        return "unexpected success";
      } catch (error) {
        return String(error.message);
      }
    })()`);
    requireOk(String(staleProfile).startsWith("WASM presentation profiles are stale;"),
      `${path}: profile mismatch must fail before GPU or scene creation: ${staleProfile}`);
  }
  const interactiveStatus = await page.waitFor(`(() => {
    const status = document.querySelector("#status");
    const text = status?.textContent ?? "";
    if (status?.classList.contains("error")) return "ERROR: " + text;
    return text.startsWith("Rendered ") && text;
  })()`, 15000);
  requireOk(!String(interactiveStatus).startsWith('ERROR:'), interactiveStatus);
  await page.screenshotCanvas(screenshotPath.replace('.png', '-interactive.png'));
  if (deviceLoss !== null) {
    await assertDeviceLossReplacementInUse(page, path);
  }
  await assertWasmPageDisposed(page, path);
  assertNoBrowserErrors(page, path);
  return { initialStatus, interactiveStatus, ...(deviceLoss !== null ? { deviceLoss } : {}) };
}

async function smokeAnimatedWasmPage(
  page,
  baseUrl,
  path,
  expectedStatus,
  screenshotPath,
  expectedScenarioId = 'features_timer_animation',
  expectedLimitations = [],
) {
  await page.navigate(`${baseUrl}${path}`);
  requireOk(
    await page.evaluate('typeof navigator.gpu === "object"'),
    `navigator.gpu is not available for ${path}`,
  );
  await assertEffectLimitations(page, path, expectedLimitations);
  const initialStatus = await page.waitFor(`(() => {
    const status = document.querySelector("#status");
    const text = status?.textContent ?? "";
    if (status?.classList.contains("error")) return "ERROR: " + text;
    return text.includes(${JSON.stringify(expectedStatus)}) && text;
  })()`, 45000);
  requireOk(!String(initialStatus).startsWith('ERROR:'), initialStatus);
  await assertWasmAssetLoading(page, path);
  const initialFrame = await page.evaluate(`(() => {
    const scene = window.__datovizWasmScene;
    return scene?.runtime?.packetFrameIndex ?? 0;
  })()`);
  const animatedFrame = await page.waitFor(`(() => {
    const scene = window.__datovizWasmScene;
    const session = window.__datovizWasmSession;
    if (scene?.runtime?.stream?.name !== "drp2_packet_set") return false;
    if (scene?.scenario?.id !== ${JSON.stringify(expectedScenarioId)}) return false;
    return (scene.runtime.packetFrameIndex > ${Number(initialFrame)} + 1) && session?.animationFrame !== 0;
  })()`, 15000);
  requireOk(animatedFrame, `${path}: scenario animation did not advance`);
  const pointerContinuity = await page.evaluate(`(async () => {
    const session = window.__datovizWasmSession;
    const scene = window.__datovizWasmScene;
    const canvas = document.querySelector("#viewport");
    if (session === null || scene === null || canvas === null) return "missing live session";
    const startTime = session.animationStartTime;
    const frameIndex = scene.runtime?.packetFrameIndex ?? 0;
    const rect = canvas.getBoundingClientRect();
    canvas.dispatchEvent(new PointerEvent("pointermove", {
      clientX: rect.left + 0.6 * rect.width,
      clientY: rect.top + 0.45 * rect.height,
      pointerId: 1,
      bubbles: true,
    }));
    for (let i = 0; i < 120; i++) {
      await new Promise((resolve) => requestAnimationFrame(resolve));
      if ((scene.runtime?.packetFrameIndex ?? 0) > frameIndex) {
        return session.animationStartTime === startTime || "pointer movement restarted animation time";
      }
    }
    return "animation did not advance after pointer movement";
  })()`);
  requireOk(pointerContinuity === true, `${path}: ${pointerContinuity}`);
  let indexedCapture = null;
  if (expectedScenarioId === 'features_indexed_item_state') {
    const changed = await page.evaluate(`(async () => {
      const session = window.__datovizWasmSession;
      const scene = window.__datovizWasmScene;
      const canvas = document.querySelector("#viewport");
      session.demo = {...session.demo, animate: false};
      session.stopAnimationLoop();
      await session.renderQueue;
      scene.scenarioFrame(0, 1 / 60);
      await session.render();
      await scene.gpu.device.queue.onSubmittedWorkDone();
      // Read the retained presentation through the actual presentation shader into an owned
      // texture. The canvas swapchain texture may expire while awaiting GPU completion.
      const snapshot = async () => {
        const device = scene.gpu.device;
        const present = scene.runtime.state.browserPresent;
        const record = present.current;
        // Presentation resources are keyed by canvas format, target and transparency.
        const resources = present.resources.get(
          scene.gpu.format + ":page:" + (scene.runtime.state.transparentOutput === true),
        );
        if (resources === undefined) throw new Error("completed frame has no presentation resources");
        const width = record.width, height = record.height;
        const bytesPerRow = Math.ceil(width * 4 / 256) * 256;
        const target = device.createTexture({size: [width, height], format: scene.gpu.format,
          usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC});
        const readback = device.createBuffer({size: bytesPerRow * height,
          usage: GPUBufferUsage.COPY_DST | GPUBufferUsage.MAP_READ});
        const group = device.createBindGroup({layout: resources.bindGroupLayout, entries: [
          {binding: 0, resource: record.texture.createView()},
          {binding: 1, resource: resources.sampler},
        ]});
        const encoder = device.createCommandEncoder();
        const pass = encoder.beginRenderPass({colorAttachments: [{view: target.createView(),
          loadOp: "clear", storeOp: "store", clearValue: {r: 0, g: 0, b: 0, a: 1}}]});
        pass.setPipeline(resources.pipeline); pass.setBindGroup(0, group); pass.draw(3); pass.end();
        encoder.copyTextureToBuffer({texture: target}, {buffer: readback, bytesPerRow}, [width, height]);
        device.queue.submit([encoder.finish()]);
        await readback.mapAsync(GPUMapMode.READ);
        const bytes = new Uint8Array(readback.getMappedRange());
        const rgba = new Uint8ClampedArray(width * height * 4);
        const sums = [0, 0];
        const bgra = scene.gpu.format.startsWith("bgra");
        for (let y = 0; y < height; y++)
          for (let x = 0; x < width; x++) {
            const src = y * bytesPerRow + x * 4, dst = (y * width + x) * 4;
            rgba[dst] = bytes[src + (bgra ? 2 : 0)]; rgba[dst + 1] = bytes[src + 1];
            rgba[dst + 2] = bytes[src + (bgra ? 0 : 2)]; rgba[dst + 3] = bytes[src + 3];
            if (x % 2 === 0 && y % 2 === 0)
              sums[x < width / 2 ? 0 : 1] += rgba[dst] + rgba[dst + 1] + rgba[dst + 2];
          }
        readback.unmap(); readback.destroy(); target.destroy();
        const copy = document.createElement("canvas"); copy.width = width; copy.height = height;
        copy.getContext("2d").putImageData(new ImageData(rgba, width, height), 0, 0);
        return {sums, dataUrl: copy.toDataURL("image/png")};
      };
      const before = (await snapshot()).sums;
      scene.scenarioFrame(1.1, 1 / 60);
      await session.render();
      await scene.gpu.device.queue.onSubmittedWorkDone();
      const captured = await snapshot();
      const after = captured.sums;
      return {before, after, dataUrl: captured.dataUrl, changed: after[0] < before[0] - 1000 && after[1] > before[1] + 1000};
    })()`);
    requireOk(changed.changed, `${path}: sparse indexed-state brightness mismatch ${JSON.stringify({before: changed.before, after: changed.after})}`);
    indexedCapture = Buffer.from(changed.dataUrl.split(",")[1], "base64");
  }

  if (indexedCapture !== null) {
    await writeFile(screenshotPath, indexedCapture);
    const coverage = assertPngNonblank(indexedCapture, screenshotPath);
    requireOk(coverage.width === CAPTURE_CANVAS_WIDTH && coverage.height === CAPTURE_CANVAS_HEIGHT,
      `${path}: indexed presentation capture has unexpected dimensions`);
  } else {
    await page.screenshotCanvas(screenshotPath, {
      width: CAPTURE_CANVAS_WIDTH,
      height: CAPTURE_CANVAS_HEIGHT,
    });
  }
  await page.evaluate(`(() => {
    window.__datovizWasmSession?.stopAnimationLoop();
  })()`);
  await assertWasmPageDisposed(page, path);
  assertNoBrowserErrors(page, path);
  return { initialStatus, initialFrame };
}

async function smokeQueryWasmPage(page, baseUrl, scenario, screenshotPath, options = {}) {
  const path = scenario.path ?? `/examples/webgpu/examples.html?demo=${scenario.demo}`;
  await page.navigate(`${baseUrl}${path}`);
  requireOk(
    await page.evaluate('typeof navigator.gpu === "object"'),
    `navigator.gpu is not available for ${path}`,
  );
  const initialStatus = await page.waitFor(`(() => {
    const status = document.querySelector("#status");
    const text = status?.textContent ?? "";
    if (status?.classList.contains("error")) return "ERROR: " + text;
    return text.includes(${JSON.stringify(`Rendered ${scenario.label}`)}) && text;
  })()`, 45000);
  requireOk(!String(initialStatus).startsWith('ERROR:'), initialStatus);
  await assertWasmAssetLoading(page, path);
  await page.screenshotCanvas(screenshotPath);
  let deviceLoss = null;
  if (options.deviceLoss) {
    deviceLoss = await smokeDeviceLoss(page, path, screenshotPath, options.deviceLoss, options.debugPort ?? null);
    if (options.deviceLoss === 'control') {
      await assertWasmPageDisposed(page, path);
      return { initialStatus, deviceLoss };
    }
  }

  const queryDelivery = await page.waitFor(`(async () => {
    let stage = "start";
    try {
      const scene = window.__datovizWasmScene;
      const session = window.__datovizWasmSession;
      const status = document.querySelector("#status");
      const text = status?.textContent ?? "";
      if (status?.classList.contains("error")) return "ERROR: " + text;
      if (scene === undefined || scene === null || scene.scene === 0 || scene.runtime === null) {
        return false;
      }
      if (session === undefined || session === null) {
        return false;
      }
      if (scene.scenario?.id !== ${JSON.stringify(scenario.scenarioId)}) {
        return "wrong scenario id " + scene.scenario?.id;
      }
      const Module = scene.Module;
      if (
        typeof Module._dvz_wasm_api_query_pending_count !== "function" ||
        typeof scene.flushScenarioQueries !== "function"
      ) {
        return "missing query readback ABI";
      }
      for (let i = 0; i < 100 && session.rendering; i++) {
        await new Promise((resolve) => setTimeout(resolve, 50));
      }
      let processed = 0;
      const flushScenarioQueries = scene.flushScenarioQueries.bind(scene);
      scene.flushScenarioQueries = async () => {
        const count = await flushScenarioQueries();
        processed += count;
        return count;
      };

      // Exact identity checks read the bridge's delivery snapshot of the last queued result.
      const expectQuery = ${JSON.stringify(scenario.expectQuery ?? null)};
      const observed = [];
      const checkObserved = (label, expected, requestId) => {
        const result = scene.observedQueryResult();
        if (result === null) return label + ": no observed query result";
        observed.push({ label, ...result });
        const visualId = scene.scenarioVisualId(expected.visual);
        if (visualId === null) return label + ": scenario has no visual named " + expected.visual;
        const checks = [
          ["requestId", result.requestId, String(requestId)],
          ["status", result.status, 1],
          ["hit", result.hit, true],
          ["resolvedTarget", result.resolvedTarget, 2],
          ["visualId", result.visualId, visualId],
          ["resolvedId", result.resolvedId, String(expected.item)],
          ["itemId", result.itemId, String(expected.item)],
          ["linkKeySigned", result.linkKeySigned, String(expected.linkKey)],
        ];
        for (const [name, actual, wanted] of checks) {
          if (actual !== wanted) {
            return label + ": " + name + "=" + actual + " expected " + wanted + " " + JSON.stringify(result);
          }
        }
        if (result.linkChannel === 0 || result.sceneId === "0" || result.figureId === "0") {
          return label + ": missing link channel, scene or figure id " + JSON.stringify(result);
        }
        return null;
      };
      if (expectQuery !== null) {
        const logical = scene.logicalSize ?? { width: 0, height: 0 };
        const rectNow = document.querySelector("#viewport").getBoundingClientRect();
        if (Math.round(rectNow.width) !== expectQuery.width || Math.round(rectNow.height) !== expectQuery.height) {
          return "expected identity needs a " + expectQuery.width + "x" + expectQuery.height +
            " canvas, got " + rectNow.width + "x" + rectNow.height + " logical=" + JSON.stringify(logical);
        }
      }

      stage = "prime-pointer";
      const canvas = document.querySelector("#viewport");
      const beforeHover = canvas.toDataURL("image/png");
      const rect = canvas.getBoundingClientRect();
      const pointerX = rect.left + rect.width * ${Number(scenario.pointerX ?? 0.5)};
      const pointerY = rect.top + rect.height * ${Number(scenario.pointerY ?? 0.5)};
      scene.scenarioPointer(2, {
        clientX: pointerX,
        clientY: pointerY,
        button: -1,
        buttons: 0,
        shiftKey: false,
        ctrlKey: false,
        altKey: false,
        metaKey: false,
      });

      stage = "queue-query";
      await session.render();
      const frameBefore = scene.runtime.packetFrameIndex;
      await scene.flushScenarioQueries();
      const pendingAfter = Module._dvz_wasm_api_query_pending_count(scene.scene);
      const activeAfter = Module._dvz_wasm_api_query_active(scene.scene);
      if (pendingAfter !== 0 || activeAfter !== 0) {
        return "query drain left pending=" + pendingAfter + " active=" + activeAfter;
      }

      stage = "render-resolved-result";
      await session.render();
      const frameAfter = scene.runtime.packetFrameIndex;
      const afterHover = canvas.toDataURL("image/png");
      if (processed <= 0) {
        return "render processed no scenario queries";
      }
      if (afterHover === beforeHover) {
        return "resolved hover query did not change rendered output";
      }
      if (expectQuery !== null) {
        const failure = checkObserved("hover", expectQuery.hover, expectQuery.hoverRequestId);
        if (failure !== null) return failure;
      }
      let clickChanged = false;
      if (${scenario.clickAfterResolve === true ? 'true' : 'false'}) {
        stage = "click-resolved-result";
        canvas.dispatchEvent(new MouseEvent("click", {
          bubbles: true,
          clientX: pointerX,
          clientY: pointerY,
          button: 0,
          buttons: 1,
          shiftKey: false,
          ctrlKey: false,
          altKey: false,
          metaKey: false,
        }));
        await session.render();
        await session.render();
        clickChanged = canvas.toDataURL("image/png") !== afterHover;
        if (!clickChanged) {
          return "resolved click query did not change rendered output";
        }
        if (expectQuery !== null) {
          const failure = checkObserved("click", expectQuery.hover, expectQuery.clickRequestId);
          if (failure !== null) return failure;
        }
      }
      if (expectQuery !== null && expectQuery.secondary) {
        stage = "secondary-hover";
        const secondary = expectQuery.secondary;
        scene.scenarioPointer(2, {
          clientX: rect.left + rect.width * secondary.pointerX,
          clientY: rect.top + rect.height * secondary.pointerY,
          button: -1,
          buttons: 0,
          shiftKey: false,
          ctrlKey: false,
          altKey: false,
          metaKey: false,
        });
        await session.render();
        await scene.flushScenarioQueries();
        await session.render();
        const failure = checkObserved("secondary-hover", secondary, expectQuery.hoverRequestId);
        if (failure !== null) return failure;
        const first = observed[0];
        const last = observed[observed.length - 1];
        if (first.linkChannel !== last.linkChannel || first.visualId === last.visualId) {
          return "linked hover did not share the link channel across two visuals " + JSON.stringify(observed);
        }
      }
      return { processed, frameBefore, frameAfter, hoverChanged: true, clickChanged, observed };
    } catch (error) {
      return stage + ": " + (error instanceof Error ? error.message : String(error));
    }
  })()`, 30000);
  requireOk(typeof queryDelivery === 'object', `${path}: query/readback delivery failed: ${queryDelivery}`);
  await page.screenshotCanvas(screenshotPath.replace('.png', '-resolved.png'));
  if (scenario.verifyDragClickSuppression === true) {
    const installed = await page.evaluate(`(() => {
      const scene = window.__datovizWasmScene;
      if (scene === undefined || scene === null) return false;
      const original = scene.scenarioPointer.bind(scene);
      window.__datovizScenarioPointerTypes = [];
      scene.scenarioPointer = (type, event) => {
        window.__datovizScenarioPointerTypes.push(type);
        return original(type, event);
      };
      return true;
    })()`);
    requireOk(installed, `${path}: could not install pointer gesture probe`);
    await page.dragCanvas(48, 24);
    const pointerTypes = await page.waitFor(`(() => {
      const types = window.__datovizScenarioPointerTypes ?? [];
      return types.includes(0) && types.includes(2) ? types : false;
    })()`, 5000);
    requireOk(
      !pointerTypes.includes(3),
      `${path}: arcball drag emitted a scenario click (${pointerTypes.join(',')})`,
    );
  }
  if (deviceLoss !== null) {
    // The hover query, its readback and the resolved frame all ran after replacement.
    await assertDeviceLossReplacementInUse(page, path);
  }
  await assertWasmPageDisposed(page, path);
  assertNoBrowserErrors(page, path);
  return { initialStatus, queryDelivery, ...(deviceLoss !== null ? { deviceLoss } : {}) };
}

async function smokeWasmDashboard(page, baseUrl) {
  await page.navigate(`${baseUrl}/examples/webgpu/fixtures.html`);
  requireOk(
    await page.evaluate('typeof navigator.gpu === "object"'),
    'navigator.gpu is not available for fixture dashboard',
  );
  await page.waitFor('typeof window.__datovizRunWasmRows === "function"', 45000);
  const summary = await page.evaluate('window.__datovizRunWasmRows()');
  const details = await page.evaluate(`Array.from(document.querySelectorAll("#wasm-rows tr")).map((row) => {
    const cells = Array.from(row.querySelectorAll("td"));
    return cells.map((cell) => cell.textContent.trim()).join(" | ");
  }).join("; ")`);
  requireOk(
    typeof summary === 'string' && summary.includes('2 pass') && summary.includes('0 fail'),
    `fixture dashboard WASM rows failed: ${summary}; ${details}`,
  );
  assertNoBrowserErrors(page, 'fixture dashboard WASM rows');
  return summary;
}

function assertNoBrowserErrors(page, label) {
  requireOk(page.errors.length === 0, `${label}: browser errors: ${page.errors.join('; ')}`);
  requireOk(
    page.consoleErrors.length === 0,
    `${label}: console errors: ${page.consoleErrors.join('; ')}`,
  );
}

function isSkippableWebGpuInstanceLoss(status) {
  const text = String(status);
  return !requireRendering && (
    text.includes('A valid external Instance reference no longer exists') ||
    text.includes('Instance dropped in popErrorScope') ||
    text.includes('Instance dropped error in getCompilationInfo')
  );
}

async function main() {
  requireOk(
    existsSync(resolve(root, 'build-wasm-scene/wasm/datoviz_wasm_scene.mjs')),
    'build-wasm-scene/wasm/datoviz_wasm_scene.mjs is missing; run `just wasm-scene-build` first',
  );
  const artifactsDir = resolve(process.env.DVZ_WEBGPU_ARTIFACTS || resolve(root, 'build/webgpu-browser-smoke'));
  await mkdir(artifactsDir, { recursive: true });
  const { server, baseUrl } = await startStaticServer();
  const chrome = await startChrome();
  let page = null;
  try {
    page = await createPage(chrome.debugPort);
    if (routeFilter !== null) {
      const filteredRoutes = new Map([
        ['features_picking', { label: 'Picking', kind: 'query', clickAfterResolve: true }],
        [
          'features_selection_mesh_instances',
          {
            label: 'Mesh Instance Selection',
            kind: 'query',
            pointerX: 0.55,
            clickAfterResolve: true,
            verifyDragClickSuppression: true,
          },
        ],
        ['features_image_probe', { label: 'Image Probe', kind: 'query' }],
        ['features_coordinate_system', { label: 'Coordinate System' }],
        ['features_visual_transform', { label: 'Visual Transform' }],
        ['features_panel_view2d', { label: 'Panel View 2D', kind: 'animated' }],
        ['features_bezier_curve_path', { label: 'Bezier Curve Path' }],
        ['features_path_dash', { label: 'Path Dash' }],
        ['features_path_join', { label: 'Path Join' }],
        ['features_camera_manual', { label: 'Manual Camera' }],
        ['features_controller_arcball', { label: 'Arcball Controller' }],
        ['features_panel_mixed_2d_3d', { label: 'Mixed 2D and 3D Panels' }],
        ['features_mesh_texture', { label: 'Textured Mesh' }],
        ['features_sampled_planes', { label: 'Sampled Planes' }],
        ['features_indexed_item_state', { label: 'Indexed Item State', kind: 'animated' }],
        ['features_scientific_wboit', { label: 'Scientific 3D Transparency', kind: 'animated' }],
        ['features_scientific_3d_mix', { label: 'Scientific 3D Mix', kind: 'query' }],
        [
          'features_scientific_linked_views',
          {
            label: 'Scientific Linked Views',
            kind: 'query',
            // The figure centre is the gutter between the panels. Aim at site 32, which is below
            // the slice (signed id -33). The 2D expectation comes from the authored data: the
            // site's x/-z projection through the grid margins and equal-aspect domain puts its
            // centre 1.5 px from this probe, which only that point covers. The 3D position comes
            // from a native query scan of the same 1280x720 scene, a cross-backend comparison.
            pointerX: 0.88046875,
            pointerY: 0.69166667,
            clickAfterResolve: true,
            expectQuery: {
              width: 1280,
              height: 720,
              hoverRequestId: 41,
              clickRequestId: 42,
              hover: { visual: 'sites_2d', item: 32, linkKey: -33 },
              secondary: { pointerX: 0.3546875, pointerY: 0.725, visual: 'sites_3d', item: 32, linkKey: -33 },
            },
          },
        ],
        ['features_reference_grid', { label: 'Reference Grid' }],
        ['features_bounds_overlay', { label: 'Bounds Overlay' }],
        ['composites_graph', { label: 'Graph Composite' }],
        ['composites_polygon', { label: 'Polygon Composite' }],
        ['showcases_choropleth', { label: 'U.S. State Choropleth' }],
        ['features_orientation_gizmo', { label: 'Orientation Gizmo', kind: 'animated' }],
        ['features_probe_labels', { label: 'Label Probe', kind: 'query' }],
        ['start_scatter', { label: 'Scatter Plot' }],
        ['features_datetime_axis', { label: 'Datetime Axis', kind: 'animated' }],
        ['features_marker_symbols', { label: 'Marker Symbols' }],
        ['features_histogram', { label: 'Histogram' }],
        [
          'showcases_spherical_harmonics',
          { label: 'Spherical Harmonics', kind: 'animated', limitations: ['MSAA', 'single-sampled'] },
        ],
        ['showcases_streaming_daq', { label: 'Streaming DAQ · 64 channels', kind: 'animated' }],
        [
          'showcases_cortical_activity',
          {
            label: 'Human Auditory Cortical Activity',
            kind: 'animated',
            limitations: ['MSAA', 'single-sampled'],
          },
        ],
        [
          'showcases_terrain_relief',
          { label: 'McHenrys Peak Terrain Relief', limitations: ['MSAA', '4x sample count'] },
        ],
        ['showcases_svg_tiger', { label: 'SVG Tiger', limitations: ['MSAA', 'single-sampled'] }],
        ['showcases_protein', { label: 'Protein' }],
        ['visuals_sphere', { label: 'Sphere', limitations: ['MSAA', 'alpha-to-coverage'] }],
        ['showcases_point_cloud', { label: 'Point Cloud' }],
        ['showcases_galaxy', { label: 'Density-Wave Galaxy', kind: 'animated' }],
        [
          'showcases_textured_planet',
          { label: 'Textured Planets and Orbital Debris', kind: 'animated' },
        ],
      ]);
      const { liveExampleById } = await import(pathToFileURL(resolve(root, 'examples/webgpu/live_examples.js')).href);
      const declared = liveExampleById(routeFilter);
      const route = filteredRoutes.get(routeFilter) ?? (declared ? {
        label: declared.label,
        kind: declared.animate ? 'animated' : undefined,
        generic: true,
      } : undefined);
      requireOk(route !== undefined, `unknown filtered WebGPU route: ${routeFilter}`);
      const path = `/examples/webgpu/live.html?id=${routeFilter}`;
      const screenshot = join(artifactsDir, `webgpu_live_${routeFilter}.png`);
      requireOk(
        deviceLossMode === null || route.kind !== 'animated' || deviceLossScenario === 'animated',
        `--device-loss covers static and query routes; use --device-loss-scenario=animated for ${routeFilter}`,
      );
      requireOk(
        deviceLossScenario === null || (deviceLossScenario === 'animated') === (route.kind === 'animated'),
        `--device-loss-scenario=${deviceLossScenario} does not match the ${route.kind ?? 'static'} route ${routeFilter}`,
      );
      const smokeOptions = deviceLossMode !== null
        ? { deviceLoss: deviceLossMode, debugPort: chrome.debugPort } : {};
      let result = null;
      try {
        if (deviceLossScenario !== null) {
          result = await smokeDeviceLossScenario(
            page, baseUrl, path, deviceLossScenario, deviceLossMode, screenshot, chrome.debugPort,
          );
        } else if (route.kind === 'query') {
          result = await smokeQueryWasmPage(
            page,
            baseUrl,
            { path, scenarioId: routeFilter, ...route },
            screenshot,
            smokeOptions,
          );
        } else if (route.kind === 'animated') {
          result = await smokeAnimatedWasmPage(
            page,
            baseUrl,
            path,
            `Rendered ${route.label}`,
            screenshot,
            routeFilter,
            route.limitations,
          );
        } else {
          result = await smokeWasmPage(
            page,
            baseUrl,
            path,
            `Rendered ${route.label}`,
            screenshot,
            route.limitations,
            smokeOptions,
          );
        }
      } catch (error) {
        // A skipped route is never device-loss evidence.
        if (deviceLossMode !== null || !isSkippableWebGpuInstanceLoss(error.message)) {
          throw error;
        }
        console.log(
          skipLine(
            `filtered live ${routeFilter}: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`,
          ),
        );
        return;
      }
      console.log(passLine(`filtered live ${routeFilter}: ${result.initialStatus}`));
      if (result.deviceLoss) {
        const loss = result.deviceLoss;
        console.log(passLine(
          `device loss ${loss.mode}${loss.scenario ? ` ${loss.scenario}` : ''} ${routeFilter}: ` +
            `generation ${loss.oldGeneration}->${loss.generation}, ` +
            `match=${loss.matchFraction === null ? 'n/a' : loss.matchFraction.toFixed(3)}, failed=[${loss.failed.join(', ')}]`,
        ));
      }
      for (const item of result.queryDelivery?.observed ?? []) {
        console.log(
          `  ${item.label}: request=${item.requestId} status=${item.status} visual=${item.visualId} ` +
            `item=${item.resolvedId} link_key=${item.linkKeySigned} channel=${item.linkChannel}`,
        );
      }
      await writeFile(join(artifactsDir, 'route-proof.json'), JSON.stringify({
        route: routeFilter,
        assertionScope: route.generic
          ? (route.kind === 'animated' ? 'rendering, animation advancement, pointer continuity and teardown' : 'rendering, packet lifecycle, resize, drag/wheel and teardown; route-specific semantics not asserted')
          : 'existing named route assertions',
        result,
        ...(deviceLossMode !== null ? {
          deviceLoss: {
            mode: deviceLossMode,
            scenario: deviceLossScenario,
            browser: { version: chrome.version, args: chrome.args, gpuBackend, gpu: chrome.systemInfo?.gpu ?? null },
            adapter: await page.evaluate(`(async () => {
              const adapter = await navigator.gpu.requestAdapter();
              const info = adapter?.info ?? {};
              return { vendor: info.vendor, architecture: info.architecture, device: info.device, description: info.description };
            })()`),
            wasmPayloadSha256: await wasmPayloadIdentity(),
            wasmPayloadNote: 'prebuilt build-wasm-scene payload loaded from disk; not built by this run',
          },
        } : {}),
      }, null, 2));
      return;
    }
    let wasmBasic = null;
    let wasmColorbar = null;
    let wasmScalebar = null;
    let wasmScalebarUnits = null;
    let wasmLegend = null;
    let wasmReadout = null;
    let wasmQuery = null;
    let wasmLinkedProbe = null;
    let wasmScientific = null;
    let wasmVector = null;
    let wasmSegment = null;
    let wasmLabels = null;
    let wasmWindField = null;
    let wasmIsolines = null;
    let wasmParticleSmoke = null;
    let wasmPanelGrid = null;
    let wasmPanzoom = null;
    let wasmAxisLabels = null;
    try {
      wasmBasic = await smokeAnimatedWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_timer_animation',
        'Rendered Timer Animation',
        join(artifactsDir, 'webgpu_live_timer_animation.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live basic smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmColorbar = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_colorbar',
        'Rendered Colorbar',
        join(artifactsDir, 'webgpu_live_colorbar.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live colorbar smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmScalebar = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_scalebar',
        'Rendered Scale Bar',
        join(artifactsDir, 'webgpu_live_scale_bar.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live scale-bar smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmScalebarUnits = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_scalebar_units',
        'Rendered Scale Bar Units',
        join(artifactsDir, 'webgpu_live_scalebar_units.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(
        skipLine(`WebGPU live scale-bar units smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`),
      );
    }
    try {
      wasmLegend = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_legend_categorical',
        'Rendered Categorical Legend',
        join(artifactsDir, 'webgpu_live_legend_categorical.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live legend smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmReadout = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_annotation_readout',
        'Rendered Annotation Readout',
        join(artifactsDir, 'webgpu_live_annotation_readout.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live annotation readout smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmQuery = await smokeQueryWasmPage(
        page,
        baseUrl,
        {
          path: '/examples/webgpu/live.html?id=features_picking',
          label: 'Picking',
          scenarioId: 'features_picking',
          clickAfterResolve: true,
        },
        join(artifactsDir, 'webgpu_live_picking.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live query smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmLinkedProbe = await smokeQueryWasmPage(
        page,
        baseUrl,
        {
          path: '/examples/webgpu/live.html?id=showcases_linked_probe_colorbar',
          label: 'Linked Probe With Colorbar',
          scenarioId: 'showcases_linked_probe_colorbar',
          pointerX: 0.25,
          pointerY: 0.52,
        },
        join(artifactsDir, 'webgpu_live_linked_probe_colorbar.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live linked-probe smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmScientific = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=showcases_scientific_plotting',
        'Rendered Scientific Plotting Workflow',
        join(artifactsDir, 'webgpu_live_scientific_plotting.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live scientific plotting smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmVector = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=visuals_vector',
        'Rendered Vector',
        join(artifactsDir, 'webgpu_live_vector.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live vector smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmSegment = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=visuals_segment',
        'Rendered Segment',
        join(artifactsDir, 'webgpu_live_visual_segment.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live segment smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmLabels = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=visuals_labels',
        'Rendered Labels',
        join(artifactsDir, 'webgpu_live_visual_labels.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live labels smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmWindField = await smokeAnimatedWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=showcases_wind_field',
        'Rendered Wind Field',
        join(artifactsDir, 'webgpu_live_wind_field.png'),
        'showcases_wind_field',
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live wind-field smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmIsolines = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_isolines',
        'Rendered Isolines',
        join(artifactsDir, 'webgpu_live_isolines.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live isolines smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmParticleSmoke = await smokeAnimatedWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=showcases_gpu_particle_smoke',
        'Rendered GPU Particle Smoke',
        join(artifactsDir, 'webgpu_live_gpu_particle_smoke.png'),
        'showcases_gpu_particle_smoke',
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live particle-smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmPanelGrid = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_panel_grid',
        'Rendered Panel Grid',
        join(artifactsDir, 'webgpu_live_panel_grid.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live panel-grid smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmPanzoom = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_panzoom',
        'Rendered Panzoom',
        join(artifactsDir, 'webgpu_live_panzoom.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live panzoom smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    try {
      wasmAxisLabels = await smokeWasmPage(
        page,
        baseUrl,
        '/examples/webgpu/live.html?id=features_axis_labels',
        'Rendered Axis Labels',
        join(artifactsDir, 'webgpu_live_axis_labels.png'),
      );
    } catch (error) {
      if (!isSkippableWebGpuInstanceLoss(error.message)) {
        throw error;
      }
      console.log(skipLine(`WebGPU live axis-labels smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
    }
    const promotedLiveRoutes = [
      ['features_coordinate_system', 'Coordinate System', 'webgpu_live_coordinate_system.png', 'coordinate-system'],
      ['features_visual_transform', 'Visual Transform', 'webgpu_live_visual_transform.png', 'visual-transform'],
      ['features_bezier_curve_path', 'Bezier Curve Path', 'webgpu_live_bezier_curve_path.png', 'bezier-curve-path'],
      ['features_path_dash', 'Path Dash', 'webgpu_live_path_dash.png', 'path-dash'],
      ['features_path_join', 'Path Join', 'webgpu_live_path_join.png', 'path-join'],
      ['features_camera_manual', 'Manual Camera', 'webgpu_live_camera_manual.png', 'camera-manual'],
      ['features_controller_arcball', 'Arcball Controller', 'webgpu_live_controller_arcball.png', 'controller-arcball'],
      ['features_mesh_texture', 'Textured Mesh', 'webgpu_live_mesh_texture.png', 'mesh-texture'],
      ['features_sampled_planes', 'Sampled Planes', 'webgpu_live_sampled_planes.png', 'sampled-planes'],
      ['features_indexed_item_state', 'Indexed Item State', 'webgpu_live_indexed_item_state.png', 'indexed-item-state'],
      ['features_scientific_wboit', 'Scientific 3D Transparency', 'webgpu_live_scientific_wboit.png', 'scientific-wboit'],
      [
        'features_scientific_3d_mix',
        'Scientific 3D Mix',
        'webgpu_live_scientific_3d_mix.png',
        'scientific-3d-mix',
      ],
      [
        'features_scientific_linked_views',
        'Scientific Linked Views',
        'webgpu_live_scientific_linked_views.png',
        'scientific-linked-views',
      ],
      ['features_reference_grid', 'Reference Grid', 'webgpu_live_reference_grid.png', 'reference-grid'],
      ['features_bounds_overlay', 'Bounds Overlay', 'webgpu_live_bounds_overlay.png', 'bounds-overlay'],
      ['features_panel_multi', 'Multiple Panels', 'webgpu_live_panel_multi.png', 'multi-panel'],
      ['features_panel_linked', 'Linked Panels', 'webgpu_live_panel_linked.png', 'linked-panel'],
      [
        'features_panel_mixed_2d_3d',
        'Mixed 2D and 3D Panels',
        'webgpu_live_panel_mixed_2d_3d.png',
        'mixed-2d-3d-panel',
      ],
      ['features_text_block', 'Text Block', 'webgpu_live_text_block.png', 'text-block'],
      ['features_overlay_card', 'Overlay Card', 'webgpu_live_overlay_card.png', 'overlay-card'],
      ['features_guide_lines', 'Guide Lines', 'webgpu_live_guide_lines.png', 'guide-lines'],
      ['features_guide_spans', 'Guide Spans', 'webgpu_live_guide_spans.png', 'guide-spans'],
      ['features_bars_bands', 'Bars And Bands', 'webgpu_live_bars_bands.png', 'bars-bands'],
      ['features_histogram', 'Histogram', 'webgpu_live_histogram.png', 'histogram'],
      ['features_controller_fly', 'Fly Controller', 'webgpu_live_controller_fly.png', 'fly-controller'],
      [
        'features_controller_turntable',
        'Turntable Controller',
        'webgpu_live_controller_turntable.png',
        'turntable-controller',
      ],
      ['features_colormap_scale', 'Scalar Color Scale', 'webgpu_live_colormap_scale.png', 'colormap-scale'],
      ['features_panel_background', 'Panel Background', 'webgpu_live_panel_background.png', 'panel-background'],
      ['composites_polygon', 'Polygon Composite', 'webgpu_live_composite_polygon.png', 'composite-polygon'],
      [
        'showcases_panel_linked_axes',
        'Linked Panels With Axes',
        'webgpu_live_linked_panels_axes.png',
        'linked-panels-axes',
      ],
      [
        'showcases_scalebar_measurement',
        'Scale Bar Measurement Workflow',
        'webgpu_live_scalebar_measurement.png',
        'scalebar-measurement',
      ],
      ['showcases_surface_grid', 'Surface Grid', 'webgpu_live_surface_grid.png', 'surface-grid'],
      ['showcases_galaxy', 'Density-Wave Galaxy', 'webgpu_live_galaxy.png', 'galaxy'],
      [
        'showcases_choropleth',
        'U.S. State Choropleth',
        'webgpu_live_us_state_choropleth.png',
        'us-state-choropleth',
      ],
      ['features_technique_depth_test', 'Depth Test Toggle', 'webgpu_live_depth_test.png', 'depth-test'],
      ['features_alpha_blending', 'Alpha Blending', 'webgpu_live_alpha_blending.png', 'alpha-blending'],
      [
        'features_material_mesh',
        'Mesh Materials',
        'webgpu_live_material_mesh.png',
        'material-mesh',
      ],
      ['features_lighting', 'Lighting', 'webgpu_live_lighting.png', 'lighting'],
      [
        'showcases_terrain_relief',
        'McHenrys Peak Terrain Relief',
        'webgpu_live_terrain_relief.png',
        'terrain-relief',
        ['MSAA', '4x sample count'],
      ],
      [
        'showcases_protein',
        'Protein',
        'webgpu_live_protein.png',
        'protein',
      ],
    ];
    for (const [id, label, filename, shortLabel, limitations] of promotedLiveRoutes) {
      try {
        const result = id === 'features_indexed_item_state'
          ? await smokeAnimatedWasmPage(page, baseUrl, `/examples/webgpu/live.html?id=${id}`,
              `Rendered ${label}`, join(artifactsDir, filename), id, limitations)
          : await smokeWasmPage(
              page, baseUrl, `/examples/webgpu/live.html?id=${id}`,
              `Rendered ${label}`, join(artifactsDir, filename), limitations);

        console.log(passLine(`live ${shortLabel}: ${result.initialStatus}`));
      } catch (error) {
        if (!isSkippableWebGpuInstanceLoss(error.message)) {
          throw error;
        }
        console.log(skipLine(`WebGPU live ${shortLabel} smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
      }
    }

    const promotedAnimatedRoutes = [
      [
        'features_panel_view2d',
        'Panel View 2D',
        'webgpu_live_panel_view2d.png',
        'panel-view2d',
        'features_panel_view2d',
      ],
      [
        'features_sampled_field_update',
        'Sampled Field Update',
        'webgpu_live_sampled_field_update.png',
        'sampled-field-update',
        'features_sampled_field_update',
      ],
      [
        'features_update_partial',
        'Partial Data Update',
        'webgpu_live_update_partial.png',
        'partial-update',
        'features_update_partial',
      ],
      [
        'features_update_visual_data',
        'Visual Data Update',
        'webgpu_live_update_visual_data.png',
        'visual-data-update',
        'features_update_visual_data',
      ],
      [
        'features_visibility',
        'Visual Visibility',
        'webgpu_live_visibility.png',
        'visibility',
        'features_visibility',
      ],
      [
        'showcases_spherical_harmonics',
        'Spherical Harmonics',
        'webgpu_live_spherical_harmonics.png',
        'spherical-harmonics',
        'showcases_spherical_harmonics',
        ['MSAA', 'single-sampled'],
      ],
      [
        'showcases_streaming_daq',
        'Streaming DAQ · 64 channels',
        'webgpu_live_streaming_daq.png',
        'streaming-daq',
        'showcases_streaming_daq',
      ],
      [
        'showcases_cortical_activity',
        'Human Auditory Cortical Activity',
        'webgpu_live_cortical_activity.png',
        'cortical-activity',
        'showcases_cortical_activity',
        ['MSAA', 'single-sampled'],
      ],
      [
        'showcases_textured_planet',
        'Textured Planets and Orbital Debris',
        'webgpu_live_textured_planets.png',
        'textured-planets',
        'showcases_textured_planet',
      ],
    ];
    for (
      const [id, label, filename, shortLabel, scenarioId, limitations] of promotedAnimatedRoutes
    ) {
      try {
        const result = await smokeAnimatedWasmPage(
          page,
          baseUrl,
          `/examples/webgpu/live.html?id=${id}`,
          `Rendered ${label}`,
          join(artifactsDir, filename),
          scenarioId,
          limitations,
        );
        console.log(passLine(`live ${shortLabel}: ${result.initialStatus}`));
      } catch (error) {
        if (!isSkippableWebGpuInstanceLoss(error.message)) {
          throw error;
        }
        console.log(skipLine(`WebGPU live ${shortLabel} smoke: ${headed ? 'headed' : 'headless'} WebGPU instance loss (${error.message})`));
      }
    }
    if (wasmBasic !== null) {
      console.log(passLine(`live basic: ${wasmBasic.initialStatus}; initial_frame=${wasmBasic.initialFrame}`));
    }
    if (wasmColorbar !== null) {
      console.log(passLine(`live colorbar: ${wasmColorbar.initialStatus}`));
    }
    if (wasmScalebar !== null) {
      console.log(passLine(`live scale-bar: ${wasmScalebar.initialStatus}`));
    }
    if (wasmScalebarUnits !== null) {
      console.log(passLine(`live scale-bar units: ${wasmScalebarUnits.initialStatus}`));
    }
    if (wasmLegend !== null) {
      console.log(passLine(`live legend: ${wasmLegend.initialStatus}`));
    }
    if (wasmReadout !== null) {
      console.log(passLine(`live annotation readout: ${wasmReadout.initialStatus}`));
    }
    if (wasmQuery !== null) {
      console.log(
        passLine(
          `live query: ${wasmQuery.initialStatus}; processed=${wasmQuery.queryDelivery.processed}`,
        ),
      );
    }
    if (wasmLinkedProbe !== null) {
      console.log(
        passLine(
          `live linked probe: ${wasmLinkedProbe.initialStatus}; processed=${wasmLinkedProbe.queryDelivery.processed}`,
        ),
      );
    }
    if (wasmScientific !== null) {
      console.log(passLine(`live scientific plotting: ${wasmScientific.initialStatus}`));
    }
    if (wasmVector !== null) {
      console.log(passLine(`live vector: ${wasmVector.initialStatus}`));
    }
    if (wasmSegment !== null) {
      console.log(passLine(`live segment: ${wasmSegment.initialStatus}`));
    }
    if (wasmLabels !== null) {
      console.log(passLine(`live labels: ${wasmLabels.initialStatus}`));
    }
    if (wasmWindField !== null) {
      console.log(passLine(`live wind-field: ${wasmWindField.initialStatus}`));
    }
    if (wasmIsolines !== null) {
      console.log(passLine(`live isolines: ${wasmIsolines.initialStatus}`));
    }
    if (wasmParticleSmoke !== null) {
      console.log(passLine(`live particle-smoke: ${wasmParticleSmoke.initialStatus}`));
    }
    if (wasmPanelGrid !== null) {
      console.log(passLine(`live panel-grid: ${wasmPanelGrid.initialStatus}`));
    }
    if (wasmPanzoom !== null) {
      console.log(passLine(`live panzoom: ${wasmPanzoom.initialStatus}`));
    }
    if (wasmAxisLabels !== null) {
      console.log(passLine(`live axis-labels: ${wasmAxisLabels.initialStatus}`));
    }
    console.log(`Wrote ${artifactsDir}`);
  } finally {
    page?.close();
    server.closeAllConnections?.();
    await new Promise((resolveClose) => server.close(resolveClose));
    chrome.chrome.kill('SIGTERM');
    await waitForProcessExit(chrome.chrome);
    await writeFile(join(artifactsDir, 'chrome.stderr.log'), chrome.getStderr());
    await writeFile(join(artifactsDir, 'chrome.json'), JSON.stringify({
      headed, gpuBackend, requireRendering, args: chrome.args, version: chrome.version, systemInfo: chrome.systemInfo,
    }, null, 2) + '\n');
    await removeWithRetry(chrome.userDataDir);
  }
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  await main();
}
