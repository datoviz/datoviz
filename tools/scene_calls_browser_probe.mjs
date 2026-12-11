#!/usr/bin/env node
// Play a scene-call build packet in Chrome WebGPU and record pixels, picks and view packets.
//
// Usage:
//   node tools/scene_calls_browser_probe.mjs --packet P --arena A --out DIR
//        [--gpu-backend=vulkan] [--dpr N] [--click X Y]... [--drag X0 Y0 X1 Y1]...
//        [--view PACKET ARENA]...
// Click and drag coordinates are CSS pixels, which equal figure logical pixels at any --dpr.
//
// Writes DIR/browser.png (RGBA capture), DIR/browser.rgba, DIR/view<N>.{packet,arena} for view
// packets polled after drags, and DIR/browser.json (adapter, picks, view packets, Chrome info).
// Set VK_ICD_FILENAMES to a SwiftShader ICD to qualify the software Vulkan adapter.

import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { join } from "node:path";
import { deflateSync } from "node:zlib";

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
    else if (a.startsWith("--gpu-backend=")) continue; // read by webgpu_browser_smoke.mjs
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

const args = parseArgs(process.argv.slice(2));
mkdirSync(args.out, { recursive: true });
const packet = readFileSync(args.packet);
const arena = readFileSync(args.arena);
const sha = (b) => createHash("sha256").update(b).digest("hex");

const { server, baseUrl } = await startStaticServer();
const chrome = await startChrome();
let page;
const report = { packet_sha256: sha(packet), arena_sha256: sha(arena), steps: [] };
try {
  page = await createPage(chrome.debugPort);
  await page.setDeviceMetrics(640, 480, args.dpr);
  report.dpr = args.dpr;
  await page.navigate(`${baseUrl}/testing/browser/scene_calls.html`);
  await page.waitFor("window.sceneCallsReady === true");
  report.adapter = await page.evaluate(`(async () => {
    const adapter = await navigator.gpu.requestAdapter();
    const info = adapter?.info ?? {};
    return { vendor: info.vendor, architecture: info.architecture, device: info.device,
      description: info.description, isFallbackAdapter: info.isFallbackAdapter ?? null };
  })()`);
  report.start = await page.evaluate(
    `window.sceneCallsTest.start(${JSON.stringify(packet.toString("base64"))}, ${JSON.stringify(arena.toString("base64"))})`);
  const image = await page.evaluate("window.sceneCallsTest.capture()");
  const rgba = Buffer.from(image.data, "base64");
  writeFileSync(join(args.out, "browser.rgba"), rgba);
  writeFileSync(join(args.out, "browser.png"), png(image.width, image.height, rgba));
  report.capture = { width: image.width, height: image.height, rgba_sha256: sha(rgba) };

  const rect = await page.evaluate(`(() => {
    const r = document.querySelector("#viewport").getBoundingClientRect();
    return { x: r.left, y: r.top };
  })()`);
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
    }
    if (step.kind === "view") {
      const [vp, va] = step.files.map((f) => readFileSync(f));
      entry.files = step.files;
      await page.evaluate(`window.sceneCallsTest.applyView(${JSON.stringify(vp.toString("base64"))}, ${JSON.stringify(va.toString("base64"))})`);
      const after = await page.evaluate("window.sceneCallsTest.capture()");
      const afterRgba = Buffer.from(after.data, "base64");
      writeFileSync(join(args.out, `step${index}.png`), png(after.width, after.height, afterRgba));
      entry.capture = { rgba_sha256: sha(afterRgba) };
    }
    report.steps.push(entry);
  }
  report.page_errors = page.errors;
  report.console_errors = page.consoleErrors;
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
