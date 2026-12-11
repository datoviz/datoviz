#!/usr/bin/env node
// Play a scene-call build packet in Chrome WebGPU and record pixels, picks and view packets.
//
// Usage:
//   node tools/scene_calls_browser_probe.mjs --packet P --arena A --out DIR
//        [--gpu-backend=vulkan] [--dpr N] [--click X Y]... [--drag X0 Y0 X1 Y1]...
//        [--view PACKET ARENA]... [--figure ID] [--options JSON]
//        [--set-dpr N]... [--css W H]... [--select ID]...
// Click and drag coordinates are CSS pixels relative to the canvas, at any --dpr. The viewport is
// the packet SessionInfo logical size, and the canvas CSS box starts at that size (--css changes it).
//
// Writes DIR/browser.png (RGBA capture of the render target), DIR/browser.rgba, DIR/screen.png
// (Page.captureScreenshot: displayed pixels at the display device pixel ratio),
// DIR/view<N>.{packet,arena} for view packets polled after drags, DIR/step<N>.png and
// DIR/screen<N>.png after steps, and DIR/browser.json (adapter, presentation metrics, picks,
// view packets, Chrome info). With --options the player is created through tryStart and a
// refusal is recorded instead of thrown.
// Set VK_ICD_FILENAMES to a SwiftShader ICD to qualify the software Vulkan adapter. Headless
// Chrome leaves WebGPU canvases out of Page.captureScreenshot on some Linux hosts (the canvas box
// comes back blank); pass --headed under a private virtual display (xvfb-run, DISPLAY unset) to
// screenshot the composited page.

import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { join } from "node:path";
import { deflateSync } from "node:zlib";

import { sceneCallsLogicalSize } from "../web/wasm/scene_calls.js";
import {
  createPage,
  removeWithRetry,
  startChrome,
  startStaticServer,
  waitForProcessExit,
} from "./webgpu_browser_smoke.mjs";

function parseArgs(argv) {
  const args = { steps: [], dpr: 1 };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === "--packet") args.packet = argv[++i];
    else if (a === "--arena") args.arena = argv[++i];
    else if (a === "--out") args.out = argv[++i];
    else if (a === "--click") args.steps.push({ kind: "click", p: argv.slice(i + 1, i + 3).map(Number) }), i += 2;
    else if (a === "--drag") args.steps.push({ kind: "drag", p: argv.slice(i + 1, i + 5).map(Number) }), i += 4;
    else if (a === "--dpr") args.dpr = Number(argv[++i]);
    else if (a === "--view") args.steps.push({ kind: "view", files: argv.slice(i + 1, i + 3) }), i += 2;
    else if (a === "--figure") args.figure = Number(argv[++i]);
    else if (a === "--options") args.options = JSON.parse(argv[++i]);
    else if (a === "--set-dpr") args.steps.push({ kind: "set-dpr", p: [Number(argv[++i])] });
    else if (a === "--css") args.steps.push({ kind: "css", p: argv.slice(i + 1, i + 3).map(Number) }), i += 2;
    else if (a === "--select") args.steps.push({ kind: "select", p: [Number(argv[++i])] });
    else if (a.startsWith("--gpu-backend=") || a === "--headed") continue; // read by webgpu_browser_smoke.mjs
    else throw new Error(`unknown argument ${a}`);
  }
  return args;
}

function crc32(bytes) {
  let c = ~0;
  for (const b of bytes) {
    c ^= b;
    for (let k = 0; k < 8; k++) c = (c >>> 1) ^ (0xEDB88320 & -(c & 1));
  }
  return ~c >>> 0;
}

function png(width, height, rgba) {
  const chunk = (type, data) => {
    const out = Buffer.alloc(12 + data.length);
    out.writeUInt32BE(data.length, 0);
    out.write(type, 4, "ascii");
    data.copy(out, 8);
    out.writeUInt32BE(crc32(out.subarray(4, 8 + data.length)), 8 + data.length);
    return out;
  };
  const header = Buffer.alloc(13);
  header.writeUInt32BE(width, 0);
  header.writeUInt32BE(height, 4);
  header[8] = 8;
  header[9] = 6;
  const raw = Buffer.alloc((width * 4 + 1) * height);
  for (let y = 0; y < height; y++) {
    raw[y * (width * 4 + 1)] = 0;
    Buffer.from(rgba.buffer, rgba.byteOffset + y * width * 4, width * 4).copy(raw, y * (width * 4 + 1) + 1);
  }
  return Buffer.concat([
    Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    chunk("IHDR", header), chunk("IDAT", deflateSync(raw)), chunk("IEND", Buffer.alloc(0)),
  ]);
}

class RefusedStart extends Error {}

const args = parseArgs(process.argv.slice(2));
mkdirSync(args.out, { recursive: true });
const packet = readFileSync(args.packet);
const arena = readFileSync(args.arena);
const sha = (b) => createHash("sha256").update(b).digest("hex");
const logical = sceneCallsLogicalSize(new Uint8Array(packet.buffer, packet.byteOffset, packet.length));

const { server, baseUrl } = await startStaticServer();
const chrome = await startChrome();
let page;
const report = { packet_sha256: sha(packet), arena_sha256: sha(arena), steps: [] };
try {
  page = await createPage(chrome.debugPort);
  await page.setDeviceMetrics(logical.width, logical.height, args.dpr);
  report.dpr = args.dpr;
  report.viewport = logical;
  await page.navigate(`${baseUrl}/testing/browser/scene_calls.html`);
  await page.waitFor("window.sceneCallsReady === true");
  report.adapter = await page.evaluate(`(async () => {
    const adapter = await navigator.gpu.requestAdapter();
    const info = adapter?.info ?? {};
    return { vendor: info.vendor, architecture: info.architecture, device: info.device,
      description: info.description, isFallbackAdapter: info.isFallbackAdapter ?? null };
  })()`);
  const startOptions = { ...(args.options ?? {}), ...(args.figure !== undefined ? { figureId: args.figure } : {}) };
  const startArgs = `${JSON.stringify(packet.toString("base64"))}, ${JSON.stringify(arena.toString("base64"))}, ${JSON.stringify(startOptions)}`;
  if (args.options !== undefined) {
    report.start = await page.evaluate(`window.sceneCallsTest.tryStart(${startArgs})`);
    report.page_errors = page.errors;
    report.console_errors = page.consoleErrors;
    if (!report.start.ok) throw new RefusedStart();
  } else {
    report.start = await page.evaluate(`window.sceneCallsTest.start(${startArgs})`);
  }
  // Displayed pixels: the viewport equals the canvas CSS box at (0, 0).
  const screenshot = async (name) => {
    await page.evaluate("window.sceneCallsTest.settle()");
    const shot = await page.send("Page.captureScreenshot", { format: "png", captureBeyondViewport: false });
    const bytes = Buffer.from(shot.data, "base64");
    writeFileSync(join(args.out, name), bytes);
    return { file: name, png_sha256: sha(bytes) };
  };
  const presentation = () => page.evaluate("window.sceneCallsTest.presentation()");
  report.presentation = await presentation();
  report.screen = await screenshot("screen.png");
  const image = await page.evaluate("window.sceneCallsTest.capture()");
  const rgba = Buffer.from(image.data, "base64");
  writeFileSync(join(args.out, "browser.rgba"), rgba);
  writeFileSync(join(args.out, "browser.png"), png(image.width, image.height, rgba));
  report.capture = { width: image.width, height: image.height, rgba_sha256: sha(rgba) };

  const canvasRect = () => page.evaluate(`(() => {
    const r = document.querySelector("#viewport").getBoundingClientRect();
    return { x: r.left, y: r.top };
  })()`);
  let rect = await canvasRect();
  const mouse = (type, x, y, buttons = 0) => page.send("Input.dispatchMouseEvent", {
    type, x: rect.x + x, y: rect.y + y, button: type === "mouseMoved" && buttons === 0 ? "none" : "left",
    buttons, clickCount: type === "mouseMoved" ? 0 : 1,
  });
  for (const [index, step] of args.steps.entries()) {
    const entry = { kind: step.kind, p: step.p };
    if (step.kind === "click") {
      const [x, y] = step.p;
      await mouse("mouseMoved", x, y);
      await mouse("mousePressed", x, y, 1);
      await mouse("mouseReleased", x, y);
      await page.evaluate("window.sceneCallsTest.settle()");
      entry.pick = await page.evaluate("window.sceneCallsTest.pick()");
    } else if (step.kind === "drag") {
      const [x0, y0, x1, y1] = step.p;
      await mouse("mouseMoved", x0, y0);
      await mouse("mousePressed", x0, y0, 1);
      for (let s = 1; s <= 10; s++) {
        await mouse("mouseMoved", x0 + (x1 - x0) * s / 10, y0 + (y1 - y0) * s / 10, 1);
      }
      await mouse("mouseReleased", x1, y1);
      await page.evaluate("window.sceneCallsTest.settle()");
      const view = await page.evaluate("window.sceneCallsTest.pollView()");
      if (view !== null) {
        const vp = Buffer.from(view.packet, "base64");
        const va = Buffer.from(view.arena, "base64");
        writeFileSync(join(args.out, `view${index}.packet`), vp);
        writeFileSync(join(args.out, `view${index}.arena`), va);
        entry.view = { packet_bytes: vp.length, packet_sha256: sha(vp) };
      }
      const after = await page.evaluate("window.sceneCallsTest.capture()");
      const afterRgba = Buffer.from(after.data, "base64");
      writeFileSync(join(args.out, `step${index}.png`), png(after.width, after.height, afterRgba));
      entry.screen = await screenshot(`screen${index}.png`);
    }
    if (step.kind === "set-dpr" || step.kind === "css" || step.kind === "select") {
      if (step.kind === "set-dpr") {
        await page.setDeviceMetrics(logical.width, logical.height, step.p[0]);
      } else if (step.kind === "css") {
        await page.evaluate(`window.sceneCallsTest.setCss(${step.p[0]}, ${step.p[1]})`);
      } else {
        entry.figure = await page.evaluate(`window.sceneCallsTest.select(${step.p[0]})`);
      }
      // Let ResizeObserver and the window resize listener run, then render.
      await page.evaluate("new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))");
      await page.evaluate("window.sceneCallsTest.settle()");
      rect = await canvasRect();
      entry.presentation = await presentation();
      entry.screen = await screenshot(`screen${index}.png`);
      const after = await page.evaluate("window.sceneCallsTest.capture()");
      const afterRgba = Buffer.from(after.data, "base64");
      writeFileSync(join(args.out, `step${index}.png`), png(after.width, after.height, afterRgba));
      entry.capture = { width: after.width, height: after.height, rgba_sha256: sha(afterRgba) };
    }
    if (step.kind === "view") {
      const [vp, va] = step.files.map((f) => readFileSync(f));
      entry.files = step.files;
      await page.evaluate(`window.sceneCallsTest.applyView(${JSON.stringify(vp.toString("base64"))}, ${JSON.stringify(va.toString("base64"))})`);
      const after = await page.evaluate("window.sceneCallsTest.capture()");
      const afterRgba = Buffer.from(after.data, "base64");
      writeFileSync(join(args.out, `step${index}.png`), png(after.width, after.height, afterRgba));
      entry.capture = { rgba_sha256: sha(afterRgba) };
      entry.screen = await screenshot(`screen${index}.png`);
    }
    report.steps.push(entry);
  }
  report.page_errors = page.errors;
  report.console_errors = page.consoleErrors;
} catch (error) {
  if (!(error instanceof RefusedStart)) throw error;
} finally {
  page?.close();
  server.closeAllConnections?.();
  await new Promise((resolveClose) => server.close(resolveClose));
  chrome.chrome.kill("SIGTERM");
  await waitForProcessExit(chrome.chrome);
  report.chrome = { args: chrome.args, version: chrome.version?.Browser, gpu: chrome.systemInfo?.gpu?.devices };
  writeFileSync(join(args.out, "chrome.stderr.log"), chrome.getStderr());
  await removeWithRetry(chrome.userDataDir);
  writeFileSync(join(args.out, "browser.json"), JSON.stringify(report, null, 1) + "\n");
}
console.log(JSON.stringify(report, null, 1));
