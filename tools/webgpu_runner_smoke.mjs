#!/usr/bin/env node

import { readFile } from 'node:fs/promises';
import { decodeDrp2Packet, decodeDrp2PacketSet } from '../web/drp2/packet.js';

const COLOR_GREEN = '\x1b[32m';
const COLOR_RESET = '\x1b[0m';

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

const fakeCanvas = {
  width: 640,
  height: 480,
  clientWidth: 640,
  clientHeight: 480,
  style: {
    setProperty() {},
    removeProperty() {},
  },
  getBoundingClientRect() {
    return { width: this.clientWidth, height: this.clientHeight };
  },
};

globalThis.document = {
  querySelector(selector) {
    return selector === '#viewport' ? fakeCanvas : null;
  },
  createElement() {
    return {};
  },
};
globalThis.window = {
  devicePixelRatio: 1,
  location: { search: '', href: 'http://localhost/' },
  history: { replaceState() {} },
};

globalThis.GPUBufferUsage = {
  COPY_SRC: 1,
  COPY_DST: 2,
  VERTEX: 4,
  INDEX: 8,
  UNIFORM: 16,
  STORAGE: 32,
  MAP_READ: 64,
  MAP_WRITE: 128,
};
globalThis.GPUTextureUsage = {
  COPY_SRC: 1,
  COPY_DST: 2,
  TEXTURE_BINDING: 4,
  STORAGE_BINDING: 8,
  RENDER_ATTACHMENT: 16,
};
globalThis.GPUShaderStage = { VERTEX: 1, FRAGMENT: 2, COMPUTE: 4 };
globalThis.GPUColorWrite = { RED: 1, GREEN: 2, BLUE: 4, ALPHA: 8, ALL: 15 };
globalThis.GPUMapMode = { READ: 1 };
globalThis.atob = (value) => Buffer.from(value, 'base64').toString('binary');
globalThis.btoa = (value) => Buffer.from(value, 'binary').toString('base64');

let createdBufferCount = 0;
let createdBindGroupCount = 0;
let queueSubmitCount = 0;
let observedViewports = [];
let observedScissors = [];
let observedShaderModules = [];
let observedTextureDescriptors = [];
let observedRenderPipelineDescriptors = [];
let observedRenderPassDescriptors = [];
let observedBindGroupLayoutDescriptors = [];

const pass = () => ({
  setPipeline() {},
  setVertexBuffer() {},
  setIndexBuffer() {},
  setBindGroup() {},
  setViewport(x, y, width, height, minDepth, maxDepth) {
    observedViewports.push({ x, y, width, height, minDepth, maxDepth });
  },
  setScissorRect(x, y, width, height) {
    observedScissors.push({ x, y, width, height });
  },
  setBlendConstant() {},
  setStencilReference() {},
  draw() {},
  drawIndexed() {},
  dispatchWorkgroups() {},
  end() {},
});

const device = {
  limits: {
    maxTextureDimension2D: 8192,
  },
  queue: {
    writeBuffer() {},
    writeTexture() {},
    submit() {
      queueSubmitCount++;
    },
    async onSubmittedWorkDone() {},
  },
  createBuffer(desc = {}) {
    createdBufferCount++;
    return {
      size: desc.size ?? 0,
      destroy() {},
      async mapAsync() {},
      getMappedRange(_offset = 0, size = desc.size ?? 0) {
        return new ArrayBuffer(size);
      },
      unmap() {},
    };
  },
  createTexture(desc = {}) {
    observedTextureDescriptors.push(desc);
    return {
      createView() {
        return {};
      },
      destroy() {},
    };
  },
  createSampler() {
    return {};
  },
  createBindGroupLayout(desc) {
    observedBindGroupLayoutDescriptors.push(desc);
    return {};
  },
  createBindGroup() {
    createdBindGroupCount++;
    return {};
  },
  createShaderModule(desc = {}) {
    observedShaderModules.push(desc);
    return {
      async getCompilationInfo() {
        return { messages: [] };
      },
    };
  },
  createPipelineLayout() {
    return {};
  },
  createRenderPipeline(desc = {}) {
    observedRenderPipelineDescriptors.push(desc);
    return {};
  },
  createComputePipeline() {
    return {};
  },
  pushErrorScope() {},
  async popErrorScope() {
    return null;
  },
  createCommandEncoder() {
    return {
      beginRenderPass(desc = {}) {
        observedRenderPassDescriptors.push(desc);
        return pass();
      },
      beginComputePass() {
        return pass();
      },
      copyBufferToBuffer() {},
      copyBufferToTexture() {},
      copyTextureToBuffer() {},
      copyTextureToTexture() {},
      finish() {
        return {};
      },
    };
  },
};

const context = {
  configure() {},
  getCurrentTexture() {
    return {
      createView() {
        return {};
      },
    };
  },
};

const header = [
  { cmd: 'HelloRenderer', version: { major: 2, minor: 0 }, client_name: 'smoke' },
  {
    cmd: 'RendererHelloReply',
    version: { major: 2, minor: 0 },
    status: 'ok',
    renderer_name: 'fake',
  },
];

const exampleStreams = [
  'examples/webgpu/streams/attachment_multi_color_wgsl.json',
  'examples/webgpu/streams/attachment_depth_wgsl.json',
];

const negativeFixtureParity = [
  'spec/drp2/fixtures/negative/invalid_bind_group_sampler_unknown_id.json',
  'spec/drp2/fixtures/negative/invalid_capability_shader_module_format.json',
  'spec/drp2/fixtures/negative/invalid_create_sampler_duplicate.json',
  'spec/drp2/fixtures/negative/invalid_duplicate_buffer_id.json',
  'spec/drp2/fixtures/negative/invalid_end_wrong_pass_kind.json',
  'spec/drp2/fixtures/negative/invalid_pipeline_vertex_buffers_slot_mismatch.json',
  'spec/drp2/fixtures/negative/invalid_queue_submit_readback_unknown_buffer.json',
  'spec/drp2/fixtures/negative/invalid_queue_submit_reused_command_buffer.json',
  'spec/drp2/fixtures/negative/invalid_queue_submit_unknown_command_buffer.json',
  'spec/drp2/fixtures/negative/invalid_set_blend_constant_in_compute_pass.json',
  'spec/drp2/fixtures/negative/invalid_set_scissor_in_compute_pass.json',
  'spec/drp2/fixtures/negative/invalid_set_stencil_reference_in_compute_pass.json',
  'spec/drp2/fixtures/negative/invalid_set_viewport_in_compute_pass.json',
  'spec/drp2/fixtures/negative/invalid_texture_view_unknown_texture.json',
  'spec/drp2/fixtures/negative/invalid_unknown_buffer_id_write.json',
  'spec/drp2/fixtures/negative/invalid_wrong_object_type_destroy.json',
];

const triangleShaders = [
  {
    cmd: 'CreateShaderModule',
    id: 9000,
    stage: 'VERTEX',
    format: 'wgsl',
    entry_point: 'main',
    code: '@vertex fn main(@builtin(vertex_index) idx: u32) -> @builtin(position) vec4f { var pos = array<vec2f, 3>(vec2f(-0.8, -0.8), vec2f(0.8, -0.8), vec2f(0.0, 0.8)); return vec4f(pos[idx], 0.0, 1.0); }',
  },
  {
    cmd: 'CreateShaderModule',
    id: 9001,
    stage: 'FRAGMENT',
    format: 'wgsl',
    entry_point: 'main',
    code: '@fragment fn main() -> @location(0) vec4f { return vec4f(1.0, 0.0, 0.0, 1.0); }',
  },
];

function texture(id, format) {
  return {
    cmd: 'CreateTexture',
    id,
    dimension: '2d',
    width: 4,
    height: 4,
    depth: 1,
    format,
    usage: ['RENDER_ATTACHMENT'],
    mip_level_count: 1,
    sample_count: 1,
  };
}

function renderPipeline(colorTargets, depthStencil = undefined) {
  const command = {
    cmd: 'CreateRenderPipeline',
    id: 10,
    vertex_buffer_slots: 0,
    vertex_buffers: [],
    vertex_shader_module_id: 9000,
    fragment_shader_module_id: 9001,
    topology: 'triangle-list',
    color_targets: colorTargets,
  };
  if (depthStencil !== undefined) {
    command.depth_stencil = depthStencil;
  }
  return command;
}

function renderPass(colorAttachments, depthStencilAttachment = undefined) {
  const command = {
    cmd: 'BeginRenderPass',
    id: 21,
    encoder_id: 20,
    color_attachments: colorAttachments,
  };
  if (depthStencilAttachment !== undefined) {
    command.depth_stencil_attachment = depthStencilAttachment;
  }
  return command;
}

function colorAttachment(textureId, loadOp = 'clear') {
  return {
    texture_id: textureId,
    load_op: loadOp,
    store_op: 'store',
    clear_value: { r: 0, g: 0, b: 0, a: 1 },
  };
}

async function loadJson(path) {
  return JSON.parse(await readFile(path, 'utf8'));
}

function emptyPacket(kind, resourceVersion, frameIndex) {
  const packet = new Uint8Array(56);
  packet.set([0x44, 0x56, 0x50, 0x32, 0x50, 0x4b, 0x54, 0]);
  const view = new DataView(packet.buffer);
  view.setUint16(8, 56, true);
  view.setUint16(10, 2, true);
  view.setUint16(14, kind, true);
  view.setBigUint64(40, BigInt(resourceVersion), true);
  view.setBigUint64(48, BigInt(frameIndex), true);
  return packet;
}

function packetWithRecords(kind, resourceVersion, frameIndex, records, arenaSize = 0n) {
  const commandBytes = records.reduce((sum, record) => sum + 32 + ((record.body.length + 7) & ~7), 0);
  const packet = new Uint8Array(56 + commandBytes);
  packet.set(emptyPacket(kind, resourceVersion, frameIndex));
  const view = new DataView(packet.buffer);
  view.setUint32(20, records.length, true);
  view.setBigUint64(24, BigInt(commandBytes), true);
  view.setBigUint64(32, arenaSize, true);
  let offset = 56;
  for (const record of records) {
    const body = record.body;
    const bodyPadded = (body.length + 7) & ~7;
    view.setUint32(offset + 0, record.type, true);
    view.setUint32(offset + 4, 0, true);
    view.setUint32(offset + 8, body.length, true);
    view.setBigUint64(offset + 16, record.payloadOffset ?? 0xffffffffffffffffn, true);
    view.setBigUint64(offset + 24, record.payloadSize ?? 0n, true);
    packet.set(body, offset + 32);
    offset += 32 + bodyPadded;
  }
  return packet;
}

function createBufferPacket(resourceVersion, frameIndex, id = 7n, size = 8n) {
  const body = new Uint8Array(24);
  const view = new DataView(body.buffer);
  view.setBigUint64(0, id, true);
  view.setBigUint64(8, size, true);
  view.setUint32(16, GPUBufferUsage.COPY_DST | GPUBufferUsage.COPY_SRC, true);
  return packetWithRecords(1, resourceVersion, frameIndex, [{ type: 3, body }]);
}

function writeBufferPacket({ payloadOffset = 0n, payloadSize = 4n, arenaSize = 8n } = {}) {
  const packet = new Uint8Array(56 + 32 + 24);
  packet.set(emptyPacket(2, 1, 1));
  const view = new DataView(packet.buffer);
  view.setUint32(20, 1, true);
  view.setBigUint64(24, 56n, true);
  view.setBigUint64(32, arenaSize, true);
  view.setUint32(56, 18, true);
  view.setUint32(64, 24, true);
  view.setBigUint64(72, payloadOffset, true);
  view.setBigUint64(80, payloadSize, true);
  view.setBigUint64(88, 7n, true);
  view.setBigUint64(96, 0n, true);
  view.setBigUint64(104, payloadSize, true);
  return packet;
}

function writeBufferPacketForVersion(resourceVersion, frameIndex, id = 7n, payloadSize = 4n) {
  const body = new Uint8Array(24);
  const view = new DataView(body.buffer);
  view.setBigUint64(0, id, true);
  view.setBigUint64(8, 0n, true);
  view.setBigUint64(16, payloadSize, true);
  return packetWithRecords(
    2,
    resourceVersion,
    frameIndex,
    [{ type: 18, body, payloadOffset: 0n, payloadSize }],
    8n,
  );
}

function bufferPacketSet(resourceVersion, frameIndex, id = 7n, includeSetup = false) {
  const packetSet = {
    update: {
      packet: writeBufferPacketForVersion(resourceVersion, frameIndex, id),
      arena: new Uint8Array([1, 2, 3, 4, 0, 0, 0, 0]),
    },
    frame: { packet: emptyPacket(3, resourceVersion, frameIndex) },
  };
  if (includeSetup) {
    packetSet.setup = { packet: createBufferPacket(resourceVersion, frameIndex, id) };
  }
  return packetSet;
}

function expectThrows(fn, expectedText) {
  try {
    fn();
  } catch (error) {
    if (!String(error.message).includes(expectedText)) {
      throw new Error(`expected "${expectedText}" failure, got "${error.message}"`);
    }
    return;
  }
  throw new Error(`expected "${expectedText}" failure`);
}

async function expectAsyncFailure(fn, expectedText) {
  try {
    await fn();
  } catch (error) {
    if (!String(error.message).includes(expectedText)) {
      throw new Error(`expected "${expectedText}" failure, got "${error.message}"`);
    }
    return;
  }
  throw new Error(`expected "${expectedText}" failure`);
}

async function expectFailure(executeDrp2Stream, stream, expectedText, expected = {}) {
  try {
    await executeDrp2Stream(device, context, 'bgra8unorm', stream, { canvas: fakeCanvas });
  } catch (error) {
    const message = String(error.message);
    if (!message.includes(expectedText)) {
      throw new Error(`expected "${expectedText}" failure, got "${message}"`);
    }
    for (const [key, value] of Object.entries(expected)) {
      if (error[key] !== value) {
        throw new Error(`expected error.${key}=${value}, got ${error[key]}`);
      }
    }
    return;
  }
  throw new Error(`expected "${expectedText}" failure`);
}

async function expectCapabilityPreflightFailure(executeDrp2Stream, stream, expectedText, expected) {
  const before = createdBufferCount;
  await expectFailure(executeDrp2Stream, stream, expectedText, expected);
  if (createdBufferCount !== before) {
    throw new Error(
      `capability preflight created GPU buffers before failing: ` +
        `${before} -> ${createdBufferCount}`,
    );
  }
}

async function expectNegativeFixtureParity(executeDrp2Stream, path) {
  const stream = await loadJson(path);
  const expected = stream.expected;
  if (expected?.outcome !== 'error') {
    throw new Error(`${path}: negative fixture needs expected.outcome=error`);
  }

  try {
    await executeDrp2Stream(device, context, 'bgra8unorm', stream, { canvas: fakeCanvas });
  } catch (error) {
    const expectedCmd = stream.commands[expected.command_index]?.cmd;
    const checks = {
      commandIndex: expected.command_index,
      cmd: expectedCmd,
      code: expected.code,
    };
    for (const [key, value] of Object.entries(checks)) {
      if (error[key] !== value) {
        throw new Error(`${path}: expected error.${key}=${value}, got ${error[key]}`);
      }
    }
    return;
  }

  throw new Error(`${path}: expected WebGPU runner failure`);
}

function comparableResourceStats(stats) {
  const { refs: _refs, ...stable } = stats;
  return stable;
}

function assertResourceStatsStable(actual, expected, label) {
  const actualText = JSON.stringify(actual);
  const expectedText = JSON.stringify(expected);
  if (actualText !== expectedText) {
    throw new Error(`${label}: expected ${expectedText}, got ${actualText}`);
  }
}

const RUNTIME_STRESS_STREAMS = [
  'examples/webgpu/streams/scene_point_wgsl.json',
  'examples/webgpu/streams/scene_primitive_wgsl.json',
  'examples/webgpu/streams/texture_sampling_wgsl.json',
  'examples/webgpu/streams/attachment_depth_wgsl.json',
];

async function smokeRepeatedRuntimeFrames(Drp2WebGpuRuntime) {
  for (const path of RUNTIME_STRESS_STREAMS) {
    await smokeRepeatedRuntimeStream(Drp2WebGpuRuntime, path);
  }
}

async function smokeRepeatedRuntimeStream(Drp2WebGpuRuntime, path) {
  const stream = await loadJson(path);
  await smokeRepeatedRuntimeStreamObject(Drp2WebGpuRuntime, stream, path);
}

async function smokeRepeatedRuntimeStreamObject(Drp2WebGpuRuntime, stream, label) {
  const runtime = new Drp2WebGpuRuntime(device, context, 'rgba8unorm', {
    canvas: fakeCanvas,
    requireExplicitBindGroupLayouts: true,
    requireExplicitPipelineMetadata: true,
  });
  await runtime.load(stream);
  await runtime.render();
  const firstStats = runtime.resourceStats();
  if (firstStats.refs.open !== 0 || firstStats.refs.recorded !== 0 || firstStats.refs.submitted !== 0) {
    throw new Error(
      `${label}: resource refs leaked after repeated frame 1: ` +
        `open=${firstStats.refs.open} recorded=${firstStats.refs.recorded} ` +
        `submitted=${firstStats.refs.submitted}`,
    );
  }

  const stableStats = comparableResourceStats(runtime.resourceStats());
  for (let i = 1; i < 10; i++) {
    await runtime.render();
    const stats = runtime.resourceStats();
    assertResourceStatsStable(
      comparableResourceStats(stats),
      stableStats,
      `${label}: resource stats changed after repeated frame ${i + 1}`,
    );
    if (stats.refs.open !== 0 || stats.refs.recorded !== 0 || stats.refs.submitted !== 0) {
      throw new Error(
        `${label}: resource refs leaked after repeated frame ${i + 1}: ` +
          `open=${stats.refs.open} recorded=${stats.refs.recorded} ` +
          `submitted=${stats.refs.submitted}`,
      );
    }
  }
}

async function smokeDestroyAfterSubmittedWork(executeDrp2Stream) {
  await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 4, usage: ['COPY_SRC'] },
        { cmd: 'CreateBuffer', id: 2, size: 4, usage: ['COPY_DST'] },
        { cmd: 'BeginCommandEncoder', id: 10 },
        {
          cmd: 'CopyBufferToBuffer',
          encoder_id: 10,
          src_buffer_id: 1,
          src_offset: 0,
          dst_buffer_id: 2,
          dst_offset: 0,
          size: 4,
        },
        { cmd: 'FinishCommandEncoder', encoder_id: 10, command_buffer_id: 11 },
        { cmd: 'QueueSubmit', command_buffer_id: 11 },
        { cmd: 'DestroyBuffer', buffer_id: 1 },
        { cmd: 'DestroyBuffer', buffer_id: 2 },
      ],
    },
    { canvas: fakeCanvas, retireSubmittedRefs: true },
  );
}

async function smokeReadbackPinSurvivesInvalidReply(executeDrp2Stream) {
  const result = await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 16, usage: ['MAP_READ'] },
        { cmd: 'BeginCommandEncoder', id: 2 },
        { cmd: 'FinishCommandEncoder', encoder_id: 2, command_buffer_id: 3 },
        {
          cmd: 'QueueSubmit',
          command_buffer_ids: [3],
          submission_id: 4,
          readbacks: [{ buffer_id: 1, offset: 0, size: 4 }],
        },
      ],
    },
    { canvas: fakeCanvas },
  );
  const options = { canvas: fakeCanvas, commands: [], state: result.state };
  await expectAsyncFailure(
    async () => await executeDrp2Stream(
      device,
      context,
      'bgra8unorm',
      {},
      {
        ...options,
        commands: [{
          cmd: 'QueueSubmitReply',
          submission_id: 4,
          readbacks: [{ buffer_id: 1, offset: 4, size: 4, data: 'AAAAAA==' }],
        }],
      },
    ),
    'does not match the original request',
  );
  await expectAsyncFailure(
    async () => await executeDrp2Stream(
      device,
      context,
      'bgra8unorm',
      {},
      {
        ...options,
        commands: [{
          cmd: 'QueueSubmitReply',
          submission_id: 4,
          readbacks: [{ buffer_id: 1, offset: 0, size: 4, data: '!!!!' }],
        }],
      },
    ),
    'not valid base64',
  );
  await expectAsyncFailure(
    async () => await executeDrp2Stream(
      device,
      context,
      'bgra8unorm',
      {},
      {
        ...options,
        commands: [{
          cmd: 'QueueSubmitReply',
          submission_id: 4,
          readbacks: [{ buffer_id: 1, offset: 0, size: 4, data: 'AA==' }],
        }],
      },
    ),
    'data size does not match the original request',
  );
  await expectAsyncFailure(
    async () => await executeDrp2Stream(
      device,
      context,
      'bgra8unorm',
      {},
      { ...options, commands: [{ cmd: 'DestroyBuffer', buffer_id: 1 }] },
    ),
    'pending readback',
  );
  await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    {},
    {
      ...options,
      commands: [
        { cmd: 'QueueSubmitReply', submission_id: 4, readbacks: result.readbacks },
        { cmd: 'DestroyBuffer', buffer_id: 1 },
      ],
    },
  );
}



async function smokeReadbackReplyOrder(executeDrp2Stream) {
  const result = await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 16, usage: ['MAP_READ'] },
        { cmd: 'BeginCommandEncoder', id: 2 },
        { cmd: 'FinishCommandEncoder', encoder_id: 2, command_buffer_id: 3 },
        { cmd: 'BeginCommandEncoder', id: 4 },
        { cmd: 'FinishCommandEncoder', encoder_id: 4, command_buffer_id: 5 },
        {
          cmd: 'QueueSubmit',
          command_buffer_ids: [3],
          submission_id: 10,
          readbacks: [{ buffer_id: 1, offset: 0, size: 4 }],
        },
        {
          cmd: 'QueueSubmit',
          command_buffer_ids: [5],
          submission_id: 11,
          readbacks: [{ buffer_id: 1, offset: 0, size: 4 }],
        },
      ],
    },
    { canvas: fakeCanvas },
  );
  const options = { canvas: fakeCanvas, commands: [], state: result.state };
  const replyFor = (submissionId) => {
    const reply = result.readbacks.find((item) => item.submission_id === submissionId);
    if (reply === undefined) {
      throw new Error(`missing generated readback reply for submission ${submissionId}`);
    }
    return {
      buffer_id: reply.buffer_id,
      offset: reply.offset,
      size: reply.size,
      data: reply.data,
    };
  };
  await expectAsyncFailure(
    async () => await executeDrp2Stream(
      device,
      context,
      'bgra8unorm',
      {},
      {
        ...options,
        commands: [{ cmd: 'QueueSubmitReply', submission_id: 11, readbacks: [replyFor(11)] }],
      },
    ),
    'out of order',
  );
  await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    {},
    {
      ...options,
      commands: [
        { cmd: 'QueueSubmitReply', submission_id: 10, readbacks: [replyFor(10)] },
        { cmd: 'QueueSubmitReply', submission_id: 11, readbacks: [replyFor(11)] },
      ],
    },
  );
}

async function smokeReadonlyVertexStorage(executeDrp2Stream) {
  observedBindGroupLayoutDescriptors = [];
  await executeDrp2Stream(device, context, 'bgra8unorm', {commands: [
    ...header,
    {cmd: 'CreateBuffer', id: 1, size: 16, usage: ['STORAGE']},
    {cmd: 'CreateBindGroupLayout', id: 2, entries: [
      {binding: 2, binding_type: 'storage_buffer', visibility: ['VERTEX'], access: 'read'},
    ]},
    {cmd: 'CreateBindGroup', id: 3, bind_group_layout_id: 2, entries: [
      {binding: 2, binding_type: 'storage_buffer', resource_kind: 'buffer',
        resource_id: 1, offset: 0, size: 16},
    ]},
  ]}, {requireExplicitBindGroupLayouts: true});
  if (observedBindGroupLayoutDescriptors.length < 2 ||
      !observedBindGroupLayoutDescriptors.every((desc) =>
        desc.entries[0].buffer.type === 'read-only-storage' &&
        desc.entries[0].visibility === GPUShaderStage.VERTEX)) {
    throw new Error('explicit readonly vertex storage access was lost during layout specialization');
  }
}

async function smokeBufferReplacementRebuildsBindGroup(executeDrp2Stream) {
  const before = createdBindGroupCount;
  const result = await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 64, usage: ['UNIFORM'] },
        {
          cmd: 'CreateBindGroupLayout',
          id: 2,
          entries: [{ binding: 0, binding_type: 'uniform_buffer', visibility: ['COMPUTE'] }],
        },
        {
          cmd: 'CreateBindGroup',
          id: 3,
          bind_group_layout_id: 2,
          entries: [{
            binding: 0,
            binding_type: 'uniform_buffer',
            resource_kind: 'buffer',
            resource_id: 1,
            offset: 0,
            size: 16,
          }],
        },
        {
          cmd: 'CreateShaderModule',
          id: 4,
          stage: 'COMPUTE',
          format: 'wgsl',
          entry_point: 'main',
          code: '@compute @workgroup_size(1) fn main() {}',
        },
        { cmd: 'CreateComputePipeline', id: 5, compute_shader_module_id: 4, bind_group_layout_ids: [2] },
        { cmd: 'BeginCommandEncoder', id: 6 },
        { cmd: 'BeginComputePass', id: 7, encoder_id: 6 },
        { cmd: 'SetPipeline', pass_id: 7, pipeline_id: 5 },
        { cmd: 'SetBindGroup', pass_id: 7, slot: 0, bind_group_id: 3 },
        { cmd: 'EndComputePass', pass_id: 7 },
        { cmd: 'FinishCommandEncoder', encoder_id: 6, command_buffer_id: 8 },
        { cmd: 'QueueSubmit', command_buffer_ids: [8] },
        { cmd: 'CreateBuffer', id: 1, size: 128, usage: ['UNIFORM'] },
        { cmd: 'BeginCommandEncoder', id: 9 },
        { cmd: 'BeginComputePass', id: 10, encoder_id: 9 },
        { cmd: 'SetPipeline', pass_id: 10, pipeline_id: 5 },
        { cmd: 'SetBindGroup', pass_id: 10, slot: 0, bind_group_id: 3 },
        { cmd: 'EndComputePass', pass_id: 10 },
        { cmd: 'FinishCommandEncoder', encoder_id: 9, command_buffer_id: 11 },
        { cmd: 'QueueSubmit', command_buffer_ids: [11] },
      ],
    },
    {
      canvas: fakeCanvas,
      requireExplicitBindGroupLayouts: true,
      requireExplicitPipelineMetadata: true,
    },
  );
  if (createdBindGroupCount - before !== 3) {
    throw new Error(
      `buffer replacement expected bind-group creation plus two live rebinds, got ` +
        `${createdBindGroupCount - before}`,
    );
  }
  for (const [size, usage, message] of [
    [128, ['STORAGE'], 'lacks UNIFORM usage'],
    [8, ['UNIFORM'], 'bind-group range is out of range'],
  ]) {
    const previous = result.state.buffers.get(1);
    await expectAsyncFailure(
      async () => await executeDrp2Stream(
        device, context, 'bgra8unorm',
        { commands: [...header, { cmd: 'CreateBuffer', id: 1, size, usage }] },
        { canvas: fakeCanvas, state: result.state },
      ),
      message,
    );
    if (result.state.buffers.get(1) !== previous) {
      throw new Error('invalid bind-group replacement changed the live buffer');
    }
  }
}

async function smokeBufferReplacementExecutionBoundaries(executeDrp2Stream) {
  const create = (size, id = 1, usage = ['COPY_SRC', 'COPY_DST']) =>
    ({ cmd: 'CreateBuffer', id, size, usage });
  const execute = async (commands, state) => await executeDrp2Stream(
    device, context, 'bgra8unorm', { commands: [...header, ...commands] },
    { canvas: fakeCanvas, state },
  );

  for (const secondSize of [64, 128]) {
    await expectAsyncFailure(
      async () => await execute([create(64), create(secondSize)]),
      'duplicate or reused object id 1',
    );
  }

  for (const recorded of [false, true]) {
    const { state } = await execute([create(64), create(64, 2)]);
    const previous = state.buffers.get(1);
    const capture = [
      { cmd: 'BeginCommandEncoder', id: 10 },
      { cmd: 'CopyBufferToBuffer', encoder_id: 10, src_buffer_id: 1, src_offset: 0,
        dst_buffer_id: 2, dst_offset: 0, size: 4 },
    ];
    if (recorded) {
      capture.push({ cmd: 'FinishCommandEncoder', encoder_id: 10, command_buffer_id: 11 });
    }
    await expectAsyncFailure(
      async () => await execute([...capture, create(128)], state),
      'referenced by pending work or readback',
    );
    if (state.buffers.get(1) !== previous) {
      throw new Error('replacement changed a buffer captured by open or recorded work');
    }
  }

  const readback = await execute([
    create(64, 1, ['MAP_READ']),
    { cmd: 'BeginCommandEncoder', id: 2 },
    { cmd: 'FinishCommandEncoder', encoder_id: 2, command_buffer_id: 3 },
    { cmd: 'QueueSubmit', command_buffer_ids: [3], submission_id: 4,
      readbacks: [{ buffer_id: 1, offset: 0, size: 4 }] },
  ]);
  const pinned = readback.state.buffers.get(1);
  await expectAsyncFailure(
    async () => await execute([create(128, 1, ['MAP_READ'])], readback.state),
    'referenced by pending work or readback',
  );
  if (readback.state.buffers.get(1) !== pinned) {
    throw new Error('replacement changed a buffer pinned by a pending readback');
  }

  // Direct execution preserves partial mutations on failure. Such definitions
  // must not acquire successful-execution provenance merely at the next call.
  const failed = await execute([]);
  await expectAsyncFailure(
    async () => await execute([
      create(64),
      { cmd: 'WriteBuffer', buffer_id: 999, offset: 0, size: 0, data: '' },
    ], failed.state),
    'unknown buffer 999',
  );
  if (!failed.state.buffers.has(1)) {
    throw new Error('failed-execution test did not retain its partial buffer definition');
  }
  await execute([], failed.state);
  await execute([create(64, 2)], failed.state);
  await expectAsyncFailure(
    async () => await execute([create(128)], failed.state),
    'duplicate or reused object id 1',
  );
  // A failure involving another id must not revoke an existing committed definition.
  await expectAsyncFailure(
    async () => await execute([
      { cmd: 'WriteBuffer', buffer_id: 999, offset: 0, size: 0, data: '' },
    ], failed.state),
    'unknown buffer 999',
  );
  await execute([create(128, 2)], failed.state);

  const successful = await execute([create(64)]);
  for (const size of [128, 256]) {
    const previous = successful.state.buffers.get(1);
    const before = createdBufferCount;
    const result = await execute([create(size)], successful.state);
    const current = successful.state.buffers.get(1);
    if (result.state !== successful.state || current === previous || current.size !== size ||
        createdBufferCount - before !== 1) {
      throw new Error('prior-successful unused buffer was not replaced exactly once');
    }
  }

  const previous = successful.state.buffers.get(1);
  await expectAsyncFailure(
    async () => await execute([create(512), create(1024)], successful.state),
    'duplicate or reused object id 1',
  );
  const partial = successful.state.buffers.get(1);
  if (partial === previous || partial.size !== 512) {
    throw new Error('repeated replacement did not reject the second definition');
  }
  await expectAsyncFailure(
    async () => await execute([create(1024)], successful.state),
    'duplicate or reused object id 1',
  );
}

async function smokeBufferReplacementCheckedProvenance(
  executeDrp2Stream, executeDrp2StreamChecked, Drp2WebGpuRuntime,
) {
  const create = (size) => ({ cmd: 'CreateBuffer', id: 1, size, usage: ['COPY_DST'] });
  const execute = async (commands, state) => await executeDrp2Stream(
    device, context, 'bgra8unorm', { commands: [...header, ...commands] },
    { canvas: fakeCanvas, state },
  );
  for (const replacing of [false, true]) {
    const { state } = await execute(replacing ? [create(64)] : []);
    const previous = state.buffers.get(1);
    let poppedScopes = 0;
    const rejectingDevice = {
      ...device,
      async popErrorScope() {
        poppedScopes++;
        return poppedScopes === 3 ? { message: 'synthetic buffer GPU validation failure' } : null;
      },
    };
    await expectAsyncFailure(
      async () => await executeDrp2StreamChecked(
        rejectingDevice, context, 'bgra8unorm', { commands: [...header, create(128)] },
        { canvas: fakeCanvas, state },
      ),
      'synthetic buffer GPU validation failure',
    );
    const partial = state.buffers.get(1);
    if (poppedScopes !== 3 || partial === undefined || partial === previous || partial.size !== 128) {
      throw new Error('checked-failure test did not reach GPU error-scope completion');
    }
    await execute([], state);
    await expectAsyncFailure(
      async () => await execute([create(256)], state),
      'duplicate or reused object id 1',
    );
  }
  const { state } = await execute([]);
  await executeDrp2StreamChecked(
    device, context, 'bgra8unorm', { commands: [...header, create(64)] },
    { canvas: fakeCanvas, state },
  );
  await execute([create(128)], state);

  for (const failing of [false, true]) {
    let poppedScopes = 0;
    const packetDevice = {
      ...device,
      async popErrorScope() {
        poppedScopes++;
        return failing && poppedScopes === 3
          ? { message: 'synthetic packet GPU validation failure' } : null;
      },
    };
    const runtime = new Drp2WebGpuRuntime(packetDevice, context, 'bgra8unorm', {
      canvas: fakeCanvas,
    });
    try {
      const packetSet = {
        setup: { packet: createBufferPacket(1, 1, 7n, 64n) },
        frame: { packet: emptyPacket(3, 1, 1) },
      };
      if (failing) {
        await expectAsyncFailure(
          async () => await runtime.executePacketSet(packetSet, { replaceExistingResources: false }),
          'synthetic packet GPU validation failure',
        );
      } else {
        await runtime.executePacketSet(packetSet, { replaceExistingResources: false });
      }
      if (poppedScopes !== 3 || runtime.state.buffers.get(7)?.size !== 64) {
        throw new Error('packet provenance test did not reach GPU error-scope completion');
      }
      const replacement = async () => await executeDrp2Stream(
        device, context, 'bgra8unorm',
        { commands: [...header, { ...create(128), id: 7 }] },
        { canvas: fakeCanvas, state: runtime.state },
      );
      if (failing) {
        await execute([], runtime.state);
        await expectAsyncFailure(replacement, 'duplicate or reused object id 7');
      } else {
        await replacement();
      }
    } finally {
      runtime.destroy();
    }
  }
}

async function smokeBrowserCanvasDepthCache(Drp2WebGpuRuntime) {
  const runtime = new Drp2WebGpuRuntime(device, context, 'rgba8unorm', {
    canvas: fakeCanvas,
    requireExplicitBindGroupLayouts: true,
    requireExplicitPipelineMetadata: true,
  });
  await runtime.load({
    commands: [
      ...header,
      ...triangleShaders,
      renderPipeline(
        [{ format: 'rgba8unorm', write_mask: ['all'] }],
        { format: 'depth32float', depth_write_enabled: true, depth_compare: 'less' },
      ),
      { cmd: 'BeginCommandEncoder', id: 20 },
      renderPass(
        [colorAttachment(0)],
        {
          texture_id: 0,
          depth_load_op: 'clear',
          depth_store_op: 'store',
          depth_clear_value: 1,
        },
      ),
      { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 10 },
      { cmd: 'Draw', pass_id: 21, vertex_count: 3, instance_count: 1 },
      { cmd: 'EndRenderPass', pass_id: 21 },
      { cmd: 'FinishCommandEncoder', encoder_id: 20, command_buffer_id: 22 },
      { cmd: 'QueueSubmit', command_buffer_id: 22 },
    ],
  });
  await runtime.render();
  const firstStats = comparableResourceStats(runtime.resourceStats());
  if (firstStats.browserCanvasDepthTextures !== 1) {
    throw new Error(
      `browser canvas depth cache expected one texture, got ` +
        `${firstStats.browserCanvasDepthTextures}`,
    );
  }
  await runtime.render();
  assertResourceStatsStable(
    comparableResourceStats(runtime.resourceStats()),
    firstStats,
    'browser canvas depth cache changed across retained renders',
  );
}

async function smokeBrowserPresentResizeRetention(Drp2WebGpuRuntime) {
  observedShaderModules = [];
  observedTextureDescriptors = [];
  observedRenderPipelineDescriptors = [];
  fakeCanvas.width = 640;
  fakeCanvas.height = 480;
  fakeCanvas.clientWidth = 640;
  fakeCanvas.clientHeight = 480;
  const runtime = new Drp2WebGpuRuntime(device, context, 'rgba8unorm', {
    canvas: fakeCanvas,
    browserPresentFormat: 'rgba16float',
    requireExplicitBindGroupLayouts: true,
    requireExplicitPipelineMetadata: true,
  });
  await runtime.load({
    commands: [
      ...header,
      ...triangleShaders,
      renderPipeline([{ format: 'rgba16float', write_mask: ['all'] }]),
      { cmd: 'BeginCommandEncoder', id: 20 },
      renderPass([colorAttachment(0)]),
      { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 10 },
      { cmd: 'Draw', pass_id: 21, vertex_count: 3, instance_count: 1 },
      { cmd: 'EndRenderPass', pass_id: 21 },
      { cmd: 'FinishCommandEncoder', encoder_id: 20, command_buffer_id: 22 },
      { cmd: 'QueueSubmit', command_buffer_id: 22 },
    ],
  });

  const beforeFirstRender = queueSubmitCount;
  await runtime.render();
  const presentShader = observedShaderModules.find(
    (module) => module.label === 'browser-present-shader',
  );
  if (
    presentShader === undefined ||
    !presentShader.code.includes('linear_to_srgb(linear.rgb)') ||
    !presentShader.code.includes('linear.a')
  ) {
    throw new Error('browser presentation must encode linear RGB to sRGB and preserve alpha');
  }
  const presentTexture = observedTextureDescriptors.find(
    (texture) => texture.label?.includes('browser-present-color'),
  );
  if (presentTexture?.format !== 'rgba16float') {
    throw new Error(
      `browser scene intermediate must be rgba16float, got ${presentTexture?.format}`,
    );
  }
  const presentPipeline = observedRenderPipelineDescriptors.find(
    (pipeline) => pipeline.label === 'browser-present-pipeline',
  );
  if (presentPipeline?.fragment?.targets?.[0]?.format !== 'rgba8unorm') {
    throw new Error('browser presentation pipeline must target the configured canvas format');
  }
  const firstStats = runtime.resourceStats();
  if (firstStats.browserPresentTextures !== 1) {
    throw new Error(`browser present cache expected one texture, got ${firstStats.browserPresentTextures}`);
  }
  if (queueSubmitCount - beforeFirstRender !== 2) {
    throw new Error(`browser present first frame expected 2 submits, got ${queueSubmitCount - beforeFirstRender}`);
  }

  fakeCanvas.width = 800;
  fakeCanvas.height = 360;
  fakeCanvas.clientWidth = 800;
  fakeCanvas.clientHeight = 360;
  const beforeResizeRender = queueSubmitCount;
  await runtime.render();
  const resizeStats = runtime.resourceStats();
  if (resizeStats.browserPresentTextures !== 1) {
    throw new Error(`browser present resize kept ${resizeStats.browserPresentTextures} textures after present`);
  }
  if (queueSubmitCount - beforeResizeRender !== 3) {
    throw new Error(
      `browser present resize expected stale+scene+present submits, got ` +
        `${queueSubmitCount - beforeResizeRender}`,
    );
  }

  fakeCanvas.width = 640;
  fakeCanvas.height = 480;
  fakeCanvas.clientWidth = 640;
  fakeCanvas.clientHeight = 480;
}



function smokeCanvasMetrics(canvasMetrics) {
  fakeCanvas.clientWidth = 853;
  fakeCanvas.clientHeight = 479;
  window.devicePixelRatio = 1.25;
  const metrics = canvasMetrics(fakeCanvas, { width: 1280, height: 720 });
  if (
    metrics.framebufferWidth !== 1066 ||
    metrics.framebufferHeight !== 598 ||
    metrics.scaleX !== 1066 / 1280 ||
    metrics.scaleY !== 598 / 720 ||
    metrics.scaleX === metrics.scaleY
  ) {
    throw new Error(`canvas metrics did not retain exact per-axis scale: ${JSON.stringify(metrics)}`);
  }
  fakeCanvas.clientWidth = 640;
  fakeCanvas.clientHeight = 480;
  fakeCanvas.width = 640;
  fakeCanvas.height = 480;
  window.devicePixelRatio = 1;
}



async function smokeBrowserPresentMsaaResolve(Drp2WebGpuRuntime, flatResolve = false) {
  observedRenderPassDescriptors = [];
  observedRenderPipelineDescriptors = [];
  const runtime = new Drp2WebGpuRuntime(device, context, 'rgba8unorm', {
    canvas: fakeCanvas,
    browserPresentFormat: 'rgba16float',
    requireExplicitBindGroupLayouts: true,
    requireExplicitPipelineMetadata: true,
  });
  const msaaTexture = texture(30, 'rgba16float');
  msaaTexture.sample_count = 4;
  const pipeline = renderPipeline([{ format: 'rgba16float', write_mask: ['all'] }]);
  pipeline.multisample = { sample_count: 4, alpha_to_coverage_enabled: false };
  const attachment = colorAttachment(30);
  if (flatResolve) attachment.resolve_target_texture_id = 0;
  else attachment.resolve_target = { texture_id: 0, mode: 2 };
  await runtime.load({
    capabilities: {
      supported_texture_formats: ['rgba16float'],
      supported_sample_counts: [1, 4],
    },
    commands: [
      ...header,
      ...triangleShaders,
      msaaTexture,
      pipeline,
      { cmd: 'BeginCommandEncoder', id: 20 },
      renderPass([attachment]),
      { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 10 },
      { cmd: 'Draw', pass_id: 21, vertex_count: 3, instance_count: 1 },
      { cmd: 'EndRenderPass', pass_id: 21 },
      { cmd: 'FinishCommandEncoder', encoder_id: 20, command_buffer_id: 22 },
      { cmd: 'QueueSubmit', command_buffer_id: 22 },
    ],
  });
  await runtime.render();
  const scenePass = observedRenderPassDescriptors.find(
    (desc) => desc.label !== 'browser-present-pass',
  );
  if (scenePass?.colorAttachments?.[0]?.resolveTarget === undefined) {
    throw new Error('browser MSAA pass did not receive a presentation resolveTarget');
  }
  const scenePipeline = observedRenderPipelineDescriptors.find(
    (desc) => desc.label !== 'browser-present-pipeline',
  );
  if (scenePipeline?.multisample?.count !== 4) {
    throw new Error(
      `browser MSAA pipeline expected sample count 4, got ${scenePipeline?.multisample?.count}`,
    );
  }
}



async function smokeColorResolveInputs(executeDrp2Stream) {
  const invalid = [
    [{ resolve_target: {} }, 'resolve target needs texture_id'],
    [{ resolve_target: null }, 'resolve target needs texture_id'],
    [{ resolve_target_texture_id: -1 }, 'invalid color resolve texture id'],
    [{ resolve_target_texture_id: 0, resolve_target: { texture_id: 30, mode: 2 } },
      'conflicting color resolve targets'],
    [{ resolve_target: { texture_id: 0, mode: 1 } },
      'WebGPU color resolves require average mode'],
  ];
  for (const [resolve, message] of invalid) {
    const msaa = texture(30, 'rgba16float');
    msaa.sample_count = 4;
    await expectFailure(executeDrp2Stream, {
      commands: [
        ...header, msaa, { cmd: 'BeginCommandEncoder', id: 20 },
        renderPass([{ ...colorAttachment(30), ...resolve }]),
      ],
    }, message);
  }
}



async function smokeFlatResolveLifetimes(executeDrp2Stream) {
  const commands = (phase) => {
    const msaa = texture(30, 'rgba8unorm');
    msaa.sample_count = 4;
    const result = [
      ...header, msaa, texture(31, 'rgba8unorm'),
      { cmd: 'BeginCommandEncoder', id: 20 },
      renderPass([{ ...colorAttachment(30), resolve_target_texture_id: 31 }]),
    ];
    if (phase !== 'open') result.push(
      { cmd: 'EndRenderPass', pass_id: 21 },
      { cmd: 'FinishCommandEncoder', encoder_id: 20, command_buffer_id: 22 },
    );
    if (phase === 'submitted') result.push({ cmd: 'QueueSubmit', command_buffer_id: 22 });
    result.push({ cmd: 'DestroyTexture', texture_id: 31 });
    return result;
  };
  for (const phase of ['open', 'recorded', 'submitted']) {
    await expectFailure(executeDrp2Stream, { commands: commands(phase) }, `${phase} work`);
  }
  const retired = await executeDrp2Stream(device, context, 'bgra8unorm', {
    commands: [...commands('submitted'), { cmd: 'DestroyTexture', texture_id: 30 }],
  }, { canvas: fakeCanvas, retireSubmittedRefs: true });
  if (retired.state.textures.has(30) || retired.state.textures.has(31)) {
    throw new Error('completed MSAA resolve textures did not retire');
  }
}



async function smokeRasterState(executeDrp2Stream) {
  observedRenderPipelineDescriptors = [];
  const pipeline = renderPipeline([{ format: 'rgba8unorm', write_mask: ['all'] }]);
  pipeline.raster = { cull_mode: 'back', front_face: 'clockwise' };
  await executeDrp2Stream(
    device,
    context,
    'bgra8unorm',
    { commands: [...header, ...triangleShaders, pipeline] },
    { canvas: fakeCanvas },
  );
  const primitive = observedRenderPipelineDescriptors.at(-1)?.primitive;
  if (primitive?.cullMode !== 'back' || primitive?.frontFace !== 'cw') {
    throw new Error(`WebGPU raster state was not applied: ${JSON.stringify(primitive)}`);
  }

  const unsupported = renderPipeline([{ format: 'rgba8unorm', write_mask: ['all'] }]);
  unsupported.raster = { cull_mode: 'front-and-back', front_face: 'counter-clockwise' };
  await expectCapabilityPreflightFailure(
    executeDrp2Stream,
    { commands: [...header, ...triangleShaders, unsupported] },
    'WebGPU does not support front-and-back culling',
    {
      commandIndex: 4,
      cmd: 'CreateRenderPipeline',
      code: 'DRP2_ERR_UNSUPPORTED_CAPABILITY',
    },
  );
}



async function smokeStreamPathsOnly(Drp2WebGpuRuntime, executeDrp2Stream, paths) {
  if (paths.length === 0) {
    throw new Error('--streams-only needs at least one stream path');
  }

  for (const path of paths) {
    const stream = await loadJson(path);
    try {
      await executeDrp2Stream(device, context, 'rgba8unorm', stream, {
        canvas: fakeCanvas,
        requireExplicitBindGroupLayouts: true,
        requireExplicitPipelineMetadata: true,
      });
      await smokeRepeatedRuntimeStreamObject(Drp2WebGpuRuntime, stream, path);
    } catch (error) {
      throw new Error(`${path}: ${error.message}`);
    }
  }

  console.log(passLine(`WebGPU runner smoke generated_streams=${paths.length}`));
}

async function smokeDemoPath(WebGpuDemoSession) {
  const session = new WebGpuDemoSession(device, context, 'rgba8unorm', {
    supported_shader_formats: ['wgsl'],
    supported_texture_formats: ['rgba8unorm', 'depth32float'],
    supported_sample_counts: [1, 4],
    supports_fp64: false,
  }, {
    canvas: fakeCanvas,
  });

  const pointStream = await loadJson('examples/webgpu/streams/scene_point_wgsl.json');
  await session.loadStreamObject('scene_point_wgsl', pointStream);
  await session.render();
  const pointStats = comparableResourceStats(session.resourceStats());

  fakeCanvas.width = 1;
  fakeCanvas.height = 1;
  await session.render();
  assertResourceStatsStable(
    comparableResourceStats(session.resourceStats()),
    pointStats,
    'demo resize reload changed point resource stats',
  );

  const textureStream = await loadJson('examples/webgpu/streams/texture_sampling_wgsl.json');
  await session.loadStreamObject('texture_sampling_wgsl', textureStream);
  await session.render();
  if (session.resourceStats().refs.open !== 0 || session.resourceStats().refs.recorded !== 0) {
    throw new Error('demo texture reload leaked open or recorded refs');
  }

  await session.loadStreamObject('scene_point_wgsl', pointStream);
  await session.render();
  assertResourceStatsStable(
    comparableResourceStats(session.resourceStats()),
    pointStats,
    'demo stream reload changed point resource stats',
  );
}

async function smokePacketSessionValidation(Drp2WebGpuRuntime, executeDrp2Stream) {
  const arena = new Uint8Array([1, 2, 3, 4, 0, 0, 0, 0]);
  const decoded = decodeDrp2Packet(writeBufferPacket(), arena);
  if (
    decoded.kind !== 'update' ||
    decoded.commands.length !== 1 ||
    decoded.commands[0].cmd !== 'WriteBuffer' ||
    decoded.commands[0].data.byteLength !== 4
  ) {
    throw new Error('DRP2 packet decoder failed WriteBuffer smoke');
  }
  const badMagic = writeBufferPacket();
  badMagic[0] = 0;
  expectThrows(() => decodeDrp2Packet(badMagic, arena), 'magic');
  expectThrows(
    () => decodeDrp2Packet(
      writeBufferPacket({ payloadOffset: 8n, payloadSize: 4n, arenaSize: 10n }),
      new Uint8Array(10),
    ),
    'payload span',
  );
  expectThrows(
    () => decodeDrp2PacketSet({
      setup: { packet: emptyPacket(3, 1, 1) },
      frame: { packet: emptyPacket(3, 1, 1) },
    }),
    'phase setup contains frame packet',
  );

  const runtime = new Drp2WebGpuRuntime(device, context, 'bgra8unorm', { canvas: fakeCanvas });
  await expectAsyncFailure(
    () => runtime.executePacketSet({}),
    'needs a frame packet',
  );
  await runtime.executePacketSet({ frame: { packet: emptyPacket(3, 1, 0) } });
  await expectAsyncFailure(
    () => runtime.executePacketSet({ frame: { packet: emptyPacket(3, 1, 0) } }),
    'stale DRP2 packet frame_index',
  );
  await expectAsyncFailure(
    () => runtime.executePacketSet({ frame: { packet: emptyPacket(3, 0, 1) } }),
    'stale DRP2 packet resource_version',
  );
  await expectAsyncFailure(
    () => runtime.executePacketSet({
      setup: { packet: emptyPacket(1, 2, 3) },
      frame: { packet: emptyPacket(3, 2, 4) },
    }),
    'inconsistent version counters',
  );
  await runtime.executePacketSet({ frame: { packet: emptyPacket(3, 1, 0) } }, { reset: true });

  const realistic = new Drp2WebGpuRuntime(device, context, 'bgra8unorm', { canvas: fakeCanvas });
  const beforeBuffers = createdBufferCount;
  await realistic.executePacketSet(bufferPacketSet(10, 1, 7n, true), { reset: true });
  const firstStats = realistic.resourceStats();
  if (firstStats.buffers !== 1 || firstStats.destroyedObjects !== 0) {
    throw new Error(`realistic packet setup did not create one live buffer: ${JSON.stringify(firstStats)}`);
  }
  if (createdBufferCount !== beforeBuffers + 1) {
    throw new Error('realistic packet setup did not create a GPU buffer');
  }
  await realistic.executePacketSet(bufferPacketSet(11, 2));
  const secondStats = realistic.resourceStats();
  if (secondStats.buffers !== 1 || secondStats.destroyedObjects !== 0) {
    throw new Error(`realistic packet update did not preserve one live buffer: ${JSON.stringify(secondStats)}`);
  }
  await expectAsyncFailure(
    () => realistic.executePacketSet(bufferPacketSet(10, 1)),
    'stale DRP2 packet resource_version',
  );
  await realistic.executePacketSet(bufferPacketSet(1, 1, 7n, true), { reset: true });
  const resetStats = realistic.resourceStats();
  if (resetStats.buffers !== 1 || resetStats.destroyedObjects !== 0) {
    throw new Error(`realistic packet reset did not rebuild one live buffer: ${JSON.stringify(resetStats)}`);
  }
  await realistic.executePacketSet(bufferPacketSet(2, 2));
  await expectAsyncFailure(
    () => realistic.executePacketSet(bufferPacketSet(1, 1)),
    'stale DRP2 packet resource_version',
  );

  const cleanupRuntime = new Drp2WebGpuRuntime(device, context, 'bgra8unorm', { canvas: fakeCanvas });
  await cleanupRuntime.load({ commands: [texture(5000, 'rgba8unorm')] });
  cleanupRuntime.frameCommands = [
    { cmd: 'BeginCommandEncoder', id: 20 },
    renderPass([colorAttachment(5000)]),
    { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 999 },
  ];
  await expectAsyncFailure(
    () => cleanupRuntime.render(),
    'unknown render pipeline 999',
  );
  const failedStats = cleanupRuntime.resourceStats();
  if (failedStats.refs.open !== 0 || failedStats.refs.recorded !== 0) {
    throw new Error(`failed render leaked local execution refs: ${JSON.stringify(failedStats.refs)}`);
  }
  const replacement = { commands: [texture(5000, 'rgba8unorm')] };
  await executeDrp2Stream(device, context, 'bgra8unorm', replacement, {
    canvas: fakeCanvas,
    commands: replacement.commands,
    replaceExistingResources: true,
    state: cleanupRuntime.state,
  });
}

// ---------------------------------------------------------------------------------------------
// Buffer-backed bind-group retirement: controlled-promise fake GPU.
// ---------------------------------------------------------------------------------------------

function controlledPromise() {
  let resolve = null;
  let reject = null;
  const promise = new Promise((res, rej) => {
    resolve = res;
    reject = rej;
  });
  return { promise, resolve, reject };
}

async function flushMicrotasks() {
  await new Promise((resolve) => setImmediate(resolve));
}

// Fresh fake device per case. GPU objects have distinct identities; bound groups are recorded.
// completion: 'controlled' | 'auto' | 'missing' | 'reject' | 'throw' (mutable via fake.completion).
function makeOwnershipDevice(completion = 'controlled') {
  const fake = {
    completion,
    proofs: [],
    bound: [],
    buffers: [],
    lost: controlledPromise(),
    throwNextSubmit: false,
    scopeErrors: 0,
    submits: 0,
    proofCalls: 0,
  };
  let sequence = 0;
  const computePass = () => ({
    setPipeline() {},
    setBindGroup(slot, group) {
      fake.bound.push({ slot, group });
    },
    dispatchWorkgroups() {},
    end() {},
  });
  const queue = {
    writeBuffer() {},
    writeTexture() {},
    submit() {
      if (fake.throwNextSubmit) {
        fake.throwNextSubmit = false;
        throw new Error('fake queue submit failure');
      }
      fake.submits++;
    },
  };
  Object.defineProperty(queue, 'onSubmittedWorkDone', {
    enumerable: true,
    get() {
      if (fake.completion === 'missing') {
        return undefined;
      }
      return () => {
        fake.proofCalls++;
        switch (fake.completion) {
          case 'auto':
            return Promise.resolve();
          case 'reject':
            return Promise.reject(new Error('fake completion rejection'));
          case 'throw':
            throw new Error('fake completion throw');
          // Malformed methods: returns that are not queue-completion promises.
          case 'undefined':
            return undefined;
          case 'value':
            return 42;
          case 'object':
            return {};
          case 'then-throws':
            return Object.defineProperty({}, 'then', {
              get() {
                throw new Error('fake then accessor throw');
              },
            });
          default: {
            const proof = controlledPromise();
            fake.proofs.push(proof);
            return proof.promise;
          }
        }
      };
    },
  });
  fake.device = {
    ...device,
    queue,
    lost: fake.lost.promise,
    createBuffer(desc = {}) {
      const buffer = {
        gpuBuffer: ++sequence,
        size: desc.size ?? 0,
        destroyCount: 0,
        destroy() {
          this.destroyCount++;
        },
        async mapAsync() {},
        getMappedRange(_offset = 0, size = desc.size ?? 0) {
          return new ArrayBuffer(size);
        },
        unmap() {},
      };
      fake.buffers.push(buffer);
      return buffer;
    },
    createBindGroupLayout() {
      return { gpuLayout: ++sequence };
    },
    createBindGroup(desc) {
      return { gpuBindGroup: ++sequence, desc };
    },
    createCommandEncoder() {
      return {
        beginComputePass: computePass,
        beginRenderPass: () => pass(),
        copyBufferToBuffer() {},
        copyBufferToTexture() {},
        copyTextureToBuffer() {},
        copyTextureToTexture() {},
        finish() {
          return {};
        },
      };
    },
    async popErrorScope() {
      if (fake.scopeErrors > 0) {
        fake.scopeErrors--;
        return { message: 'fake validation error' };
      }
      return null;
    },
  };
  return fake;
}

const OWN = {
  layoutDyn: 200, layoutOne: 201, layoutSampler: 202, layoutSolo: 203, layoutSolo2: 204, layoutEmpty: 205,
  shader: 210, pipelineDyn: 220, pipelineOne: 221, pipelineSolo: 222, pipelineEmpty: 223,
  groupEmpty: 256,
  bufferB: 230, bufferC: 231, bufferD: 232, bufferE: 233, bufferF: 234, sampler: 240,
  groupMulti: 250, groupShared: 251, groupSampler: 252, groupSolo: 253, groupOne: 254, groupSolo2: 255,
};

function uniformEntry(binding, bufferId, extra = {}) {
  return {
    binding, binding_type: 'uniform_buffer', resource_kind: 'buffer',
    resource_id: bufferId, offset: 0, size: 16, ...extra,
  };
}

function oneBufferGroup(id, layoutId, bufferId) {
  return { cmd: 'CreateBindGroup', id, bind_group_layout_id: layoutId, entries: [uniformEntry(0, bufferId)] };
}

function ownershipSetup() {
  const uniformLayout = (id) => ({
    cmd: 'CreateBindGroupLayout', id, entries: [{ binding: 0, binding_type: 'uniform_buffer' }],
  });
  return [
    {
      cmd: 'CreateBindGroupLayout', id: OWN.layoutDyn, entries: [
        { binding: 0, binding_type: 'uniform_buffer', has_dynamic_offset: true },
        { binding: 1, binding_type: 'uniform_buffer' },
      ],
    },
    uniformLayout(OWN.layoutOne),
    { cmd: 'CreateBindGroupLayout', id: OWN.layoutSampler, entries: [{ binding: 0, binding_type: 'sampler' }] },
    uniformLayout(OWN.layoutSolo),
    uniformLayout(OWN.layoutSolo2),
    { cmd: 'CreateBindGroupLayout', id: OWN.layoutEmpty, entries: [] },
    {
      cmd: 'CreateShaderModule', id: OWN.shader, stage: 'COMPUTE', format: 'wgsl',
      entry_point: 'main', code: '@compute @workgroup_size(1) fn main() {}',
    },
    {
      cmd: 'CreateComputePipeline', id: OWN.pipelineDyn, compute_shader_module_id: OWN.shader,
      bind_group_layout_ids: [OWN.layoutDyn, OWN.layoutSampler],
    },
    {
      cmd: 'CreateComputePipeline', id: OWN.pipelineOne, compute_shader_module_id: OWN.shader,
      bind_group_layout_ids: [OWN.layoutOne, OWN.layoutSampler],
    },
    {
      cmd: 'CreateComputePipeline', id: OWN.pipelineEmpty, compute_shader_module_id: OWN.shader,
      bind_group_layout_ids: [OWN.layoutEmpty, OWN.layoutSampler],
    },
    { cmd: 'CreateBuffer', id: OWN.bufferB, size: 1024, usage: ['UNIFORM'] },
    { cmd: 'CreateBuffer', id: OWN.bufferC, size: 256, usage: ['UNIFORM'] },
    { cmd: 'CreateBuffer', id: OWN.bufferD, size: 256, usage: ['UNIFORM'] },
    { cmd: 'CreateBuffer', id: OWN.bufferE, size: 256, usage: ['UNIFORM'] },
    { cmd: 'CreateBuffer', id: OWN.bufferF, size: 256, usage: ['UNIFORM'] },
    { cmd: 'CreateSampler', id: OWN.sampler },
    {
      cmd: 'CreateBindGroup', id: OWN.groupMulti, bind_group_layout_id: OWN.layoutDyn,
      entries: [uniformEntry(0, OWN.bufferB), uniformEntry(1, OWN.bufferC)],
    },
    // Shares buffer B with the multi-buffer group.
    oneBufferGroup(OWN.groupShared, OWN.layoutOne, OWN.bufferB),
    {
      cmd: 'CreateBindGroup', id: OWN.groupSampler, bind_group_layout_id: OWN.layoutSampler,
      entries: [{ binding: 0, binding_type: 'sampler', resource_kind: 'sampler', resource_id: OWN.sampler }],
    },
    oneBufferGroup(OWN.groupSolo, OWN.layoutSolo, OWN.bufferD),
    oneBufferGroup(OWN.groupOne, OWN.layoutOne, OWN.bufferC),
    oneBufferGroup(OWN.groupSolo2, OWN.layoutSolo2, OWN.bufferF),
    { cmd: 'CreateBindGroup', id: OWN.groupEmpty, bind_group_layout_id: OWN.layoutEmpty, entries: [] },
  ];
}

// One compute capture binding `groupId` at slot 0 and the sampler group at slot 1.
function ownershipRecord(encoderId, commandBufferId, groupId, pipelineId, offsets = undefined, finish = true) {
  const passId = encoderId + 1;
  const commands = [
    { cmd: 'BeginCommandEncoder', id: encoderId },
    { cmd: 'BeginComputePass', id: passId, encoder_id: encoderId },
    { cmd: 'SetPipeline', pass_id: passId, pipeline_id: pipelineId },
    {
      cmd: 'SetBindGroup', pass_id: passId, slot: 0, bind_group_id: groupId,
      ...(offsets === undefined ? {} : { dynamic_offsets: offsets }),
    },
    { cmd: 'SetBindGroup', pass_id: passId, slot: 1, bind_group_id: OWN.groupSampler },
    { cmd: 'DispatchWorkgroups', pass_id: passId, x: 1, y: 1, z: 1 },
  ];
  if (finish) {
    commands.push(
      { cmd: 'EndComputePass', pass_id: passId },
      { cmd: 'FinishCommandEncoder', encoder_id: encoderId, command_buffer_id: commandBufferId },
    );
  }
  return commands;
}

function ownershipFrame(encoderId, commandBufferId, groupId, pipelineId, offsets = undefined) {
  return [
    ...ownershipRecord(encoderId, commandBufferId, groupId, pipelineId, offsets),
    { cmd: 'QueueSubmit', command_buffer_ids: [commandBufferId] },
  ];
}

function destroyGroup(id) {
  return { cmd: 'DestroyBindGroup', bind_group_id: id };
}

const INVALID_TAIL = { cmd: 'DestroyBuffer', buffer_id: 999 };

let OwnershipRuntime = null;

async function ownershipRuntime(fake) {
  const runtime = new OwnershipRuntime(fake.device, context, 'bgra8unorm', { canvas: fakeCanvas });
  await runtime.load({ commands: [...header, ...ownershipSetup()] });
  return runtime;
}

// Frame-phase execution under the chosen submitted-reference policy.
async function runFrame(runtime, commands, retireSubmittedRefs = false) {
  await runtime.update({ commands: [], setup_command_count: 0 });
  runtime.frameCommands = commands;
  return await runtime.render({ retireSubmittedRefs });
}

// Setup/update-phase execution (checked, replaceExistingResources).
async function runUpdate(runtime, commands) {
  return await runtime.update({ commands, setup_command_count: commands.length });
}

function boundGroupsFor(fake, groupId) {
  return fake.bound.filter((item) => item.slot === 0 && item.group.desc.label === `${groupId}:set`)
    .map((item) => item.group);
}

function heldVariantsFor(ownership, record) {
  const held = [];
  for (const submission of ownership.submissions) {
    for (const variant of submission.variants) {
      if (variant.record === record) {
        held.push(variant);
      }
    }
  }
  return held;
}

// Deterministic structural reachability; no GC is forced or assumed.
function reachableFrom(roots, target) {
  const seen = new Set();
  const stack = [...roots];
  while (stack.length > 0) {
    const value = stack.pop();
    if (value === null || typeof value !== 'object') {
      continue;
    }
    if (value === target) {
      return true;
    }
    if (seen.has(value)) {
      continue;
    }
    seen.add(value);
    if (value instanceof Map) {
      for (const [key, item] of value) {
        stack.push(key, item);
      }
    } else if (value instanceof Set) {
      for (const item of value) {
        stack.push(item);
      }
    } else {
      stack.push(...Object.values(value));
    }
  }
  return false;
}

function ownershipRoots(ownership) {
  return [ownership.retirements, ownership.quarantined, ownership.submissions];
}

function expectEqual(actual, expected, label) {
  const a = JSON.stringify(actual);
  const e = JSON.stringify(expected);
  if (a !== e) {
    throw new Error(`${label}: expected ${e}, got ${a}`);
  }
}

function expectSame(actual, expected, label) {
  if (actual !== expected) {
    throw new Error(`${label}: object identity changed`);
  }
}

async function expectStreamFailure(promiseFactory, expectedText, expectedCode = undefined) {
  try {
    await promiseFactory();
  } catch (error) {
    if (!String(error.message).includes(expectedText)) {
      throw new Error(`expected "${expectedText}" failure, got "${error.message}"`);
    }
    if (expectedCode !== undefined && error.code !== expectedCode) {
      throw new Error(`expected code ${expectedCode}, got ${error.code} (${error.message})`);
    }
    return;
  }
  throw new Error(`expected "${expectedText}" failure`);
}

function retired(runtime) {
  return runtime.resourceStats().retiredBindGroups;
}

let ownershipSnapshot = null;

async function smokeRetirementActualVariants() {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  const state = runtime.state;
  const multi = state.objects.get(OWN.groupMulti);
  const oldB = state.buffers.get(OWN.bufferB);
  const bufferC = state.buffers.get(OWN.bufferC);

  await runFrame(runtime, ownershipFrame(10, 12, OWN.groupMulti, OWN.pipelineDyn, [0]));
  await runFrame(runtime, ownershipFrame(20, 22, OWN.groupMulti, OWN.pipelineDyn, [256]));
  // New buffer generation between captures.
  await runUpdate(runtime, [{ cmd: 'CreateBuffer', id: OWN.bufferB, size: 1024, usage: ['UNIFORM'] }]);
  const newB = state.buffers.get(OWN.bufferB);
  await runFrame(runtime, ownershipFrame(30, 32, OWN.groupMulti, OWN.pipelineDyn, [0]));
  await runFrame(runtime, ownershipFrame(40, 42, OWN.groupShared, OWN.pipelineOne));
  expectEqual([fake.proofCalls, fake.proofs.length], [4, 4], 'one nonblocking proof per submission');

  const bound = boundGroupsFor(fake, OWN.groupMulti);
  expectEqual(new Set(bound).size, 3, 'three distinct actual GPU variants were bound');
  if (bound.includes(multi.object.bindGroup)) {
    throw new Error('creation-time group was unexpectedly bound');
  }

  // Nonblocking retirement returns before any proof resolves.
  await runFrame(runtime, [destroyGroup(OWN.groupMulti)]);
  expectEqual(fake.proofs.length, 4, 'retirement adds no extra wait or proof');
  let ownership = ownershipSnapshot(fake.device);
  const held = heldVariantsFor(ownership, multi);
  expectEqual(held.length, 3, 'held variants for the retired group');
  for (let i = 0; i < 3; i++) {
    expectSame(held[i].bindGroup, bound[i], `held variant ${i}`);
    const descBuffers = bound[i].desc.entries.map((entry) => entry.resource.buffer);
    expectEqual(held[i].buffers.length, 2, `variant ${i} buffer count`);
    expectSame(held[i].buffers[0], descBuffers[0], `variant ${i} buffer B generation`);
    expectSame(held[i].buffers[1], bufferC, `variant ${i} buffer C`);
  }
  expectSame(held[0].buffers[0], oldB, 'first capture keeps the old B generation');
  expectSame(held[1].buffers[0], oldB, 'second capture keeps the old B generation');
  expectSame(held[2].buffers[0], newB, 'third capture keeps the new B generation');
  let stats = retired(runtime);
  expectEqual(
    [stats.pending, stats.retainedGroups, stats.retainedDependencyRefs, stats.retainedDependencyObjects,
      stats.retiredBoundVariants, stats.retainedBoundVariants],
    [1, 1, 3, 3, 3, 4],
    'retired group, layout/B/C dependencies and actual variants stay owned',
  );

  // Logical rejection.
  await expectStreamFailure(
    () => runFrame(runtime, ownershipFrame(50, 52, OWN.groupMulti, OWN.pipelineDyn, [0])),
    `unknown bind group ${OWN.groupMulti}`, 'DRP2_ERR_INVALID_ID');
  await expectStreamFailure(
    () => runFrame(runtime, [destroyGroup(OWN.groupMulti)]), 'is destroyed', 'DRP2_ERR_DESTROYED_OBJECT');
  // The live sibling sharing buffer B stays bindable; other classes keep their rule.
  await runFrame(runtime, ownershipFrame(60, 62, OWN.groupShared, OWN.pipelineOne));
  await expectStreamFailure(
    () => runFrame(runtime, [destroyGroup(OWN.groupSampler)]), 'still referenced by submitted work');
  await expectStreamFailure(
    () => runFrame(runtime, [{ cmd: 'DestroyComputePipeline', compute_pipeline_id: OWN.pipelineDyn }]),
    'still referenced by submitted work');

  const capturedEntry = ownership.retirements[0];
  const capturedSubmissions = ownership.submissions.filter((submission) =>
    submission.variants.some((variant) => variant.record === multi));
  expectEqual(capturedSubmissions.length, 3, 'three submissions own the retired variants');
  if (capturedEntry.state !== null) {
    throw new Error('committed retirement keeps a rollback-only session link');
  }

  // A later submission's proof releases nothing that an earlier pending submission still uses.
  fake.proofs[2].resolve();
  await flushMicrotasks();
  stats = retired(runtime);
  expectEqual([stats.pending, stats.retiredBoundVariants], [1, 2], 'partial proof keeps the retirement');
  fake.proofs[0].resolve();
  fake.proofs[1].resolve();
  await flushMicrotasks();
  stats = retired(runtime);
  expectEqual(
    [stats.pending, stats.retainedGroups, stats.retainedDependencyRefs, stats.retiredBoundVariants,
      stats.released],
    [0, 0, 0, 0, 1],
    'last covering proof releases group, dependencies and variants once',
  );
  ownership = ownershipSnapshot(fake.device);
  expectEqual(heldVariantsFor(ownership, multi).length, 0, 'no retired variant held');
  expectEqual(multi.object, null, 'tombstone keeps no heavyweight object');
  // Exact reference clearing, independent of aggregate counters.
  expectEqual(
    [capturedEntry.object, capturedEntry.dependencies.length, capturedEntry.dependencyObjects.length,
      capturedEntry.state, multi.retirement],
    [null, 0, 0, null, null],
    'released entry holds no group, dependency or session references',
  );
  for (const submission of capturedSubmissions) {
    expectEqual([submission.variants.length, submission.groups.size], [0, 0], 'proved submission cleared');
  }
  for (const variant of bound) {
    if (reachableFrom(ownershipRoots(ownership), variant)) {
      throw new Error('released retired variant is still owned');
    }
  }
  // Only the live sibling's own creation-time group may still reference the old B generation.
  if (reachableFrom([ownership.retirements, ownership.quarantined], oldB)) {
    throw new Error('old buffer generation is still owned by a retirement');
  }
  for (const proof of fake.proofs.slice(3)) {
    proof.resolve();
  }
  await flushMicrotasks();
  expectEqual(retired(runtime).retainedBoundVariants, 0, 'all submissions proved');
}

async function smokeRetirementCanonicalPolicy() {
  // Canonical with proof: existing per-submit await only, immediate release at commit.
  const auto = makeOwnershipDevice('auto');
  const runtime = await ownershipRuntime(auto);
  await runFrame(runtime, [
    ...ownershipFrame(10, 12, OWN.groupOne, OWN.pipelineOne),
    ...ownershipFrame(20, 22, OWN.groupOne, OWN.pipelineOne),
    destroyGroup(OWN.groupOne),
  ], true);
  expectEqual(auto.proofCalls, auto.submits, 'canonical adds no wait beyond its per-submit await');
  let stats = runtime.resourceStats();
  expectEqual(
    [stats.bindGroups, stats.refs.submitted, stats.retiredBindGroups.released,
      stats.retiredBindGroups.retainedBoundVariants, stats.retiredBindGroups.proofRegistrations],
    [6, 0, 1, 0, 0],
    'canonical proof releases at commit',
  );

  for (const [mode, text, statKey] of [
    ['missing', 'completion proof is unavailable', 'submissionsUnprovable'],
    ['reject', 'completion proof failed', 'submissionsProofFailed'],
    ['throw', 'completion proof failed', 'submissionsProofFailed'],
    ['undefined', 'completion proof failed', 'submissionsProofFailed'],
    ['value', 'completion proof failed', 'submissionsProofFailed'],
    ['object', 'completion proof failed', 'submissionsProofFailed'],
    ['then-throws', 'completion proof failed', 'submissionsProofFailed'],
  ]) {
    for (const retireSubmittedRefs of [true, false]) {
      const fake = makeOwnershipDevice(mode);
      const session = await ownershipRuntime(fake);
      const frame = () => runFrame(
        session, ownershipFrame(10, 12, OWN.groupOne, OWN.pipelineOne), retireSubmittedRefs);
      const canonicalFailure = {
        reject: 'fake completion rejection',
        throw: 'fake completion throw',
        'then-throws': 'fake then accessor throw',
      }[mode] ?? 'queue completion proof is not a promise';
      if (retireSubmittedRefs && mode !== 'missing') {
        await expectStreamFailure(frame, canonicalFailure);
      } else {
        await frame();
        await flushMicrotasks();
      }
      const label = `${mode} retireSubmittedRefs=${retireSubmittedRefs}`;
      stats = session.resourceStats();
      if (stats.refs.submitted === 0) {
        throw new Error(`${label}: submitted references were cleared without proof`);
      }
      expectEqual(stats.retiredBindGroups[statKey], 1, `${label}: submission kept without proof`);
      expectEqual(stats.retiredBindGroups.retainedBoundVariants, 1, `${label}: variant retained`);
      await expectStreamFailure(
        () => runFrame(session, [destroyGroup(OWN.groupOne)], retireSubmittedRefs), text, 'DRP2_ERR_USAGE');
      expectEqual(session.state.bindGroups.has(OWN.groupOne), true, `${label}: group stays live`);
      // A truly unused group still retires.
      await runFrame(session, [destroyGroup(OWN.groupSolo)], retireSubmittedRefs);
      expectEqual(session.resourceStats().retiredBindGroups.released, 1, `${label}: unused group released`);
    }
  }
}

async function smokeRetirementCaptureStates() {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  await expectStreamFailure(
    () => runFrame(runtime, [
      ...ownershipRecord(10, 12, OWN.groupOne, OWN.pipelineOne, undefined, false), destroyGroup(OWN.groupOne),
    ]),
    'still referenced by open work', 'DRP2_ERR_USAGE');
  await expectStreamFailure(
    () => runFrame(runtime, [
      ...ownershipFrame(20, 22, OWN.groupOne, OWN.pipelineOne),
      ...ownershipRecord(30, 32, OWN.groupOne, OWN.pipelineOne),
      destroyGroup(OWN.groupOne),
    ]),
    'still referenced by recorded work', 'DRP2_ERR_USAGE');
  expectEqual(runtime.state.bindGroups.has(OWN.groupOne), true, 'rejected destroy keeps the group live');
  await runFrame(runtime, [
    ...ownershipRecord(40, 42, OWN.groupOne, OWN.pipelineOne),
    ...ownershipRecord(50, 52, OWN.groupOne, OWN.pipelineOne),
    { cmd: 'QueueSubmit', command_buffer_ids: [42] },
    { cmd: 'QueueSubmit', command_buffer_ids: [52] },
    destroyGroup(OWN.groupOne),
  ]);
  expectEqual(runtime.state.bindGroups.has(OWN.groupOne), false, 'all captures submitted: logical retirement');
  expectEqual(retired(runtime).pending, 1, 'retained until proof');

  // Empty groups are not buffer-backed: the conservative submitted-work rule remains.
  await runFrame(runtime, ownershipFrame(60, 62, OWN.groupEmpty, OWN.pipelineEmpty));
  await expectStreamFailure(
    () => runFrame(runtime, [destroyGroup(OWN.groupEmpty)]), 'still referenced by submitted work', 'DRP2_ERR_USAGE');
  expectEqual(runtime.state.bindGroups.has(OWN.groupEmpty), true, 'empty group stays live');
}

function soloSnapshot(state, groupId, layoutId, bufferId) {
  const group = state.objects.get(groupId);
  const layout = state.objects.get(layoutId);
  const buffer = state.objects.get(bufferId);
  return {
    group, layout, buffer,
    groupObject: group.object,
    layoutObject: layout.object,
    bufferObject: buffer.object,
    groupDependencies: group.dependencies.slice(),
    layoutDependents: layout.dependents,
    bufferDependents: buffer.dependents,
  };
}

function expectSoloRestored(state, before, groupId, layoutId, bufferId, label) {
  expectSame(state.objects.get(groupId), before.group, `${label}: group record`);
  expectSame(state.objects.get(layoutId), before.layout, `${label}: layout record`);
  expectSame(state.objects.get(bufferId), before.buffer, `${label}: buffer record`);
  expectSame(state.bindGroups.get(groupId), before.groupObject, `${label}: group lookup`);
  expectSame(state.bindGroupLayouts.get(layoutId), before.layoutObject, `${label}: layout lookup`);
  expectSame(state.buffers.get(bufferId), before.bufferObject, `${label}: buffer lookup`);
  expectSame(before.buffer.object, before.bufferObject, `${label}: buffer GPU object`);
  expectEqual(
    [before.group.destroyed, before.layout.destroyed, before.buffer.destroyed,
      before.layout.dependents, before.buffer.dependents, before.bufferObject.destroyCount],
    [false, false, false, before.layoutDependents, before.bufferDependents, 0],
    `${label}: flags, counts and no irreversible destroy`,
  );
  expectEqual(before.group.dependencies.length, before.groupDependencies.length, `${label}: dependency count`);
  before.group.dependencies.forEach((dependency, i) =>
    expectSame(dependency, before.groupDependencies[i], `${label}: dependency ${i}`));
}

async function smokeRetirementRollbackClosure() {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  const state = runtime.state;
  const before = soloSnapshot(state, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD);
  const registrations = retired(runtime).proofRegistrations;

  // Retirement, then destruction of each real dependency, then a later failure.
  await expectStreamFailure(() => runFrame(runtime, [
    destroyGroup(OWN.groupSolo),
    { cmd: 'DestroyBuffer', buffer_id: OWN.bufferD },
    { cmd: 'DestroyBindGroupLayout', bind_group_layout_id: OWN.layoutSolo },
    INVALID_TAIL,
  ]), 'unknown buffer 999');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'retire-then-dependencies');

  // Dependency destroyed before the retirement in the same failed transaction.
  await expectStreamFailure(() => runFrame(runtime, [
    { cmd: 'DestroyBuffer', buffer_id: OWN.bufferD },
    destroyGroup(OWN.groupSolo),
    INVALID_TAIL,
  ]), 'unknown buffer 999');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'dependency-then-retire');

  // Replacement of a dependency in the failed transaction.
  const replacementCount = fake.buffers.length;
  await expectStreamFailure(() => runUpdate(runtime, [
    { cmd: 'CreateBuffer', id: OWN.bufferD, size: 256, usage: ['UNIFORM'] },
    destroyGroup(OWN.groupSolo),
    INVALID_TAIL,
  ]), 'unknown buffer 999');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'replace-then-retire');
  expectEqual(fake.buffers[replacementCount].destroyCount, 1, 'failed replacement buffer destroyed');

  // Error-scope failure after the callback succeeded, through the setup/update path.
  fake.scopeErrors = 1;
  await expectStreamFailure(() => runUpdate(runtime, [
    destroyGroup(OWN.groupSolo),
    { cmd: 'DestroyBuffer', buffer_id: OWN.bufferD },
    { cmd: 'DestroyBindGroupLayout', bind_group_layout_id: OWN.layoutSolo },
  ]), 'fake validation error');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'error-scope');

  // Journaled ids cannot be displaced inside the uncommitted transaction.
  await expectStreamFailure(() => runFrame(runtime, [
    destroyGroup(OWN.groupSolo),
    oneBufferGroup(OWN.groupSolo, OWN.layoutSolo, OWN.bufferD),
  ]), 'destruction is not committed yet', 'DRP2_ERR_DUPLICATE_ID');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'unused group displacement');
  await expectStreamFailure(() => runFrame(runtime, [
    destroyGroup(OWN.groupSolo),
    { cmd: 'DestroyBindGroupLayout', bind_group_layout_id: OWN.layoutSolo },
    { cmd: 'CreateBindGroupLayout', id: OWN.layoutSolo, entries: [{ binding: 0, binding_type: 'uniform_buffer' }] },
  ]), 'destruction is not committed yet', 'DRP2_ERR_DUPLICATE_ID');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'layout displacement');
  expectEqual(retired(runtime).proofRegistrations, registrations, 'failed transactions register no proof');
  expectEqual(retired(runtime).released, 0, 'failed transactions release nothing');

  // Outside the retirement closure the pre-existing non-transactional outcome is unchanged.
  const unrelated = state.buffers.get(OWN.bufferE);
  await expectStreamFailure(() => runFrame(runtime, [
    { cmd: 'DestroyBuffer', buffer_id: OWN.bufferE }, INVALID_TAIL,
  ]), 'unknown buffer 999');
  expectEqual([state.buffers.has(OWN.bufferE), unrelated.destroyCount], [false, 1], 'unrelated destroy kept');

  // Subsequent successful real use of the restored group, layout and buffer.
  await runUpdate(runtime, [{
    cmd: 'CreateComputePipeline', id: OWN.pipelineSolo, compute_shader_module_id: OWN.shader,
    bind_group_layout_ids: [OWN.layoutSolo, OWN.layoutSampler],
  }]);
  await runFrame(runtime, ownershipFrame(10, 12, OWN.groupSolo, OWN.pipelineSolo));
  const used = boundGroupsFor(fake, OWN.groupSolo).at(-1);
  expectSame(used.desc.entries[0].resource.buffer, before.bufferObject, 'restored buffer is the one bound');

  // A committed transaction destroys dependencies physically exactly once.
  const solo2 = soloSnapshot(state, OWN.groupSolo2, OWN.layoutSolo2, OWN.bufferF);
  await runFrame(runtime, [
    destroyGroup(OWN.groupSolo2),
    { cmd: 'DestroyBuffer', buffer_id: OWN.bufferF },
    { cmd: 'DestroyBindGroupLayout', bind_group_layout_id: OWN.layoutSolo2 },
  ]);
  expectEqual(
    [solo2.group.destroyed, solo2.buffer.destroyed, solo2.layout.destroyed, solo2.bufferObject.destroyCount,
      solo2.group.object],
    [true, true, true, 1, null],
    'commit applies retirement and deferred dependency destruction once',
  );
  // A later execution may redefine a committed id under the existing tombstone rule.
  await runUpdate(runtime, [{
    cmd: 'CreateBindGroupLayout', id: OWN.layoutSolo2, entries: [{ binding: 0, binding_type: 'uniform_buffer' }],
  }]);
}

async function smokeRetirementSessionOwnership() {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  const oldState = runtime.state;
  const oldMulti = oldState.objects.get(OWN.groupMulti);
  const unrelated = [
    oldState.objects.get(OWN.groupSampler), oldState.objects.get(OWN.pipelineOne),
    oldState.objects.get(OWN.bufferE), oldState.objects.get(OWN.groupSolo), oldState.buffers,
  ];
  await runFrame(runtime, ownershipFrame(10, 12, OWN.groupMulti, OWN.pipelineDyn, [0]));
  await runFrame(runtime, [destroyGroup(OWN.groupMulti)]);
  const assertDetached = (label) => {
    const roots = ownershipRoots(ownershipSnapshot(fake.device));
    if (!reachableFrom(roots, oldMulti)) {
      throw new Error(`${label}: retired group is not owned`);
    }
    if (reachableFrom(roots, oldState)) {
      throw new Error(`${label}: retirement owns the old execution state`);
    }
    unrelated.forEach((object, i) => {
      if (reachableFrom(roots, object)) {
        throw new Error(`${label}: unrelated old-session object ${i} is retained`);
      }
    });
  };
  assertDetached('committed pending retirement');

  // Session replacement before the callback.
  await runtime.load({ commands: [...header, ...ownershipSetup()] });
  assertDetached('after reset');
  expectEqual(retired(runtime).pending, 1, 'reset is not completion proof');
  await runFrame(runtime, ownershipFrame(20, 22, OWN.groupMulti, OWN.pipelineDyn, [256]));
  const newMulti = runtime.state.objects.get(OWN.groupMulti);

  // A rejected proof quarantines without retaining the old session.
  fake.proofs[0].reject(new Error('fake completion rejection'));
  await flushMicrotasks();
  expectEqual(
    [retired(runtime).quarantined, retired(runtime).proofFailures, fake.proofCalls], [1, 1, 2],
    'rejected proof quarantines without retry',
  );
  assertDetached('quarantined');
  expectSame(runtime.state.objects.get(OWN.groupMulti), newMulti, 'new session untouched by stale callback');
  expectEqual(newMulti.destroyed, false, 'new session group stays live');

  // Device loss releases quarantined ownership; the new session's group is unaffected.
  fake.lost.resolve({ reason: 'unknown' });
  await flushMicrotasks();
  expectEqual(
    [retired(runtime).quarantined, retired(runtime).retainedBoundVariants, retired(runtime).released],
    [0, 0, 1],
    'device loss releases retained ownership',
  );
  expectEqual(runtime.state.bindGroups.has(OWN.groupMulti), true, 'new session lookup kept');
  // Retirement after loss needs no proof.
  await runFrame(runtime, [destroyGroup(OWN.groupMulti)]);
  expectEqual(retired(runtime).released, 2, 'post-loss retirement releases at commit');
  fake.proofs[1].resolve();
  await flushMicrotasks();
  expectEqual(retired(runtime).released, 2, 'late proof after loss does not release again');
}

async function smokeRetirementInFlightReset() {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  await runFrame(runtime, ownershipFrame(10, 12, OWN.groupOne, OWN.pipelineOne));
  const oldState = runtime.state;
  const oldOne = oldState.objects.get(OWN.groupOne);
  await runtime.update({ commands: [], setup_command_count: 0 });
  runtime.frameCommands = [
    destroyGroup(OWN.groupOne),
    ...ownershipFrame(20, 22, OWN.groupShared, OWN.pipelineOne),
    INVALID_TAIL,
  ];
  const proofCount = fake.proofs.length;
  const inFlight = runtime.render({ retireSubmittedRefs: true });
  await flushMicrotasks();
  expectEqual(fake.proofs.length, proofCount + 1, 'canonical submit awaits its existing proof');
  await runtime.load({ commands: [...header, ...ownershipSetup()] });
  fake.proofs[proofCount].resolve();
  await expectStreamFailure(() => inFlight, 'unknown buffer 999');
  expectEqual(oldOne.destroyed, true, 'closed session is not revived');
  const roots = ownershipRoots(ownershipSnapshot(fake.device));
  if (!reachableFrom(roots, oldOne) || reachableFrom(roots, oldState)) {
    throw new Error('closed-session retirement ownership is wrong');
  }
  expectEqual(retired(runtime).pending, 1, 'closed-session retirement awaits the original capture proof');
  fake.proofs[0].resolve();
  await flushMicrotasks();
  expectEqual([retired(runtime).pending, retired(runtime).released], [0, 1], 'released by its own proof');
}

async function smokeRetirementSubmitThrowAndBatches() {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  const one = runtime.state.objects.get(OWN.groupOne);
  fake.throwNextSubmit = true;
  await expectStreamFailure(
    () => runFrame(runtime, ownershipFrame(10, 12, OWN.groupOne, OWN.pipelineOne)), 'fake queue submit failure');
  const thrownVariant = boundGroupsFor(fake, OWN.groupOne)[0];
  let held = heldVariantsFor(ownershipSnapshot(fake.device), one);
  expectEqual(held.length, 1, 'possibly-submitted variant retained');
  expectSame(held[0].bindGroup, thrownVariant, 'exact possibly-submitted variant');
  await runFrame(runtime, [destroyGroup(OWN.groupOne)]);
  expectEqual(retired(runtime).pending, 1, 'retirement waits for the unknown submission proof');
  fake.proofs[0].resolve();
  await flushMicrotasks();
  expectEqual([retired(runtime).pending, retired(runtime).released], [0, 1], 'released once by its proof');
  held = heldVariantsFor(ownershipSnapshot(fake.device), one);
  expectEqual(held.length, 0, 'no variant held after proof');

  // Submit throw combined with a staged retirement rolls the retirement back.
  await runFrame(runtime, ownershipFrame(20, 22, OWN.groupShared, OWN.pipelineOne));
  fake.throwNextSubmit = true;
  await expectStreamFailure(() => runFrame(runtime, [
    destroyGroup(OWN.groupShared),
    ...ownershipFrame(30, 32, OWN.groupMulti, OWN.pipelineDyn, [0]),
  ]), 'fake queue submit failure');
  expectEqual(runtime.state.bindGroups.has(OWN.groupShared), true, 'staged retirement rolled back');

  // Separate pending batches: each proof changes only its own entries.
  await runFrame(runtime, [destroyGroup(OWN.groupShared)]);
  await runFrame(runtime, ownershipFrame(40, 42, OWN.groupMulti, OWN.pipelineDyn, [0]));
  await runFrame(runtime, [destroyGroup(OWN.groupMulti)]);
  expectEqual(retired(runtime).pending, 2, 'two pending retirements');
  // proofs: [0]=thrown submit, [1]=shared, [2]=multi after throw, [3]=multi
  fake.proofs[1].resolve();
  await flushMicrotasks();
  expectEqual([retired(runtime).pending, retired(runtime).released], [1, 2], 'shared released alone');
  fake.proofs[2].resolve();
  await flushMicrotasks();
  expectEqual(retired(runtime).pending, 1, 'multi still awaits its own latest capture');
  fake.proofs[3].resolve();
  await flushMicrotasks();
  expectEqual([retired(runtime).pending, retired(runtime).released], [0, 3], 'multi released by its proof');
}

async function smokeRetirementSameStateOverlap(executeDrp2Stream, executeDrp2StreamChecked) {
  const fake = makeOwnershipDevice();
  const runtime = await ownershipRuntime(fake);
  const state = runtime.state;
  await runUpdate(runtime, [{
    cmd: 'CreateComputePipeline', id: OWN.pipelineSolo, compute_shader_module_id: OWN.shader,
    bind_group_layout_ids: [OWN.layoutSolo, OWN.layoutSampler],
  }]);
  const before = soloSnapshot(state, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD);
  const unrelated = state.objects.get(OWN.bufferE);
  const unrelatedObject = unrelated.object;

  // T1: retire unused G, then await an unrelated canonical submission H, then destroy G's buffer
  // and fail.
  await runtime.update({ commands: [], setup_command_count: 0 });
  runtime.frameCommands = [
    destroyGroup(OWN.groupSolo),
    ...ownershipFrame(10, 12, OWN.groupOne, OWN.pipelineOne),
    { cmd: 'DestroyBuffer', buffer_id: OWN.bufferD },
    INVALID_TAIL,
  ];
  const proofCount = fake.proofs.length;
  const t1 = runtime.render({ retireSubmittedRefs: true });
  await flushMicrotasks();
  expectEqual(fake.proofs.length, proofCount + 1, 'T1 is paused awaiting the canonical proof of H');

  // T2 on the same state is rejected before any effect, whether empty or effectful.
  const overlap = 'overlaps another open execution on the same runtime state';
  const sameState = { canvas: fakeCanvas, state };
  let overlapScopePushes = 0;
  let overlapScopePops = 0;
  const pushScope = fake.device.pushErrorScope.bind(fake.device);
  const popScope = fake.device.popErrorScope.bind(fake.device);
  fake.device.pushErrorScope = (...args) => {
    overlapScopePushes++;
    return pushScope(...args);
  };
  fake.device.popErrorScope = (...args) => {
    overlapScopePops++;
    return popScope(...args);
  };
  await expectStreamFailure(() => executeDrp2Stream(
    fake.device, context, 'bgra8unorm', { commands: [] }, { ...sameState, commands: [] }), overlap);
  const effectful = [{ cmd: 'DestroyBuffer', buffer_id: OWN.bufferE }];
  await expectStreamFailure(() => executeDrp2StreamChecked(
    fake.device, context, 'bgra8unorm', { commands: effectful }, { ...sameState, commands: effectful }),
  overlap);
  expectEqual([overlapScopePushes, overlapScopePops], [0, 0],
    'rejected checked overlap must not touch the first execution error scopes');
  expectEqual(
    [state.buffers.get(OWN.bufferE) === unrelatedObject, unrelated.destroyed, unrelatedObject.destroyCount],
    [true, false, 0],
    'rejected overlap made no effect',
  );

  // T1 resumes under its own journal and fails: G and its dependencies are restored.
  fake.proofs[proofCount].resolve();
  await expectStreamFailure(() => t1, 'unknown buffer 999');
  expectSoloRestored(state, before, OWN.groupSolo, OWN.layoutSolo, OWN.bufferD, 'overlap rollback');
  await runFrame(runtime, ownershipFrame(20, 22, OWN.groupSolo, OWN.pipelineSolo));
  const used = boundGroupsFor(fake, OWN.groupSolo).at(-1);
  expectSame(used.desc.entries[0].resource.buffer, before.bufferObject, 'restored group binds its original buffer');
  // Once T1 has finished, the same state accepts new executions.
  await executeDrp2Stream(
    fake.device, context, 'bgra8unorm', { commands: effectful }, { ...sameState, commands: effectful });
  expectEqual([unrelated.destroyed, unrelatedObject.destroyCount], [true, 1], 'sequential execution accepted');
}

async function smokeBindGroupRetirement(
  Drp2WebGpuRuntime, executeDrp2Stream, executeDrp2StreamChecked, ownership,
) {
  OwnershipRuntime = Drp2WebGpuRuntime;
  ownershipSnapshot = ownership;
  await smokeRetirementActualVariants();
  await smokeRetirementCanonicalPolicy();
  await smokeRetirementCaptureStates();
  await smokeRetirementRollbackClosure();
  await smokeRetirementSessionOwnership();
  await smokeRetirementInFlightReset();
  await smokeRetirementSubmitThrowAndBatches();
  await smokeRetirementSameStateOverlap(executeDrp2Stream, executeDrp2StreamChecked);
  console.log(passLine('WebGPU buffer-backed bind-group retirement'));
}

async function main() {
  const { canvasMetrics, Drp2WebGpuRuntime, WebGpuDemoSession,
    executeDrp2Stream, executeDrp2StreamChecked, _drp2BindGroupOwnership } = await import(
    '../web/drp2/webgpu.js'
  );

  const args = process.argv.slice(2);
  if (args[0] === '--buffer-replacement-only') {
    await smokeBufferReplacementRebuildsBindGroup(executeDrp2Stream);
    await smokeBufferReplacementCheckedProvenance(
      executeDrp2Stream, executeDrp2StreamChecked, Drp2WebGpuRuntime,
    );
    await smokeBufferReplacementExecutionBoundaries(executeDrp2Stream);
    console.log(passLine('WebGPU buffer replacement execution boundaries'));
    return;
  }
  if (args[0] === '--bind-group-retirement-only') {
    await smokeBindGroupRetirement(
      Drp2WebGpuRuntime, executeDrp2Stream, executeDrp2StreamChecked, _drp2BindGroupOwnership);
    return;
  }
  if (args[0] === '--streams-only') {
    await smokeStreamPathsOnly(Drp2WebGpuRuntime, executeDrp2Stream, args.slice(1));
    return;
  }

  await smokePacketSessionValidation(Drp2WebGpuRuntime, executeDrp2Stream);
  await smokeRasterState(executeDrp2Stream);
  await smokeBindGroupRetirement(
    Drp2WebGpuRuntime, executeDrp2Stream, executeDrp2StreamChecked, _drp2BindGroupOwnership);

  const manifest = await loadJson('examples/webgpu/fixture_manifest.json');
  for (const entry of manifest.positive) {
    const path = entry.startsWith('/') ? entry.slice(1) : entry;
    const stream = await loadJson(path);
    try {
      await executeDrp2Stream(device, context, 'bgra8unorm', stream, {
        canvas: fakeCanvas,
        requireExplicitBindGroupLayouts: true,
        requireExplicitPipelineMetadata: true,
      });
    } catch (error) {
      throw new Error(`${path}: ${error.message}`);
    }
  }

  const streamPaths = (manifest.webgpu_streams ?? exampleStreams).map((entry) =>
    entry.startsWith('/') ? entry.slice(1) : entry,
  );
  for (const path of streamPaths) {
    const stream = await loadJson(path);
    try {
      await executeDrp2Stream(device, context, 'bgra8unorm', stream, {
        canvas: fakeCanvas,
        requireExplicitBindGroupLayouts: true,
        requireExplicitPipelineMetadata: true,
      });
    } catch (error) {
      throw new Error(`${path}: ${error.message}`);
    }
  }

  const negativePaths = (manifest.negative_parity ?? negativeFixtureParity).map((entry) =>
    entry.startsWith('/') ? entry.slice(1) : entry,
  );

  observedViewports = [];
  observedScissors = [];
  await executeDrp2Stream(device, context, 'bgra8unorm', {
    commands: [
      ...header,
      { cmd: 'BeginCommandEncoder', id: 1 },
      {
        cmd: 'BeginRenderPass',
        id: 2,
        encoder_id: 1,
        color_attachments: [{ texture_id: 0 }],
        viewport: { x: 0, y: 1, width: 2, height: 3, min_depth: 0, max_depth: 1 },
        scissor: { x: 0, y: 1, width: 2, height: 3 },
      },
      {
        cmd: 'SetViewport',
        pass_id: 2,
        x: 1,
        y: 2,
        width: 4,
        height: 5,
        min_depth: 0.25,
        max_depth: 0.75,
      },
      { cmd: 'SetScissor', pass_id: 2, x: 2, y: 3, width: 5, height: 6 },
      { cmd: 'SetBlendConstant', pass_id: 2, color: { r: 0, g: 0, b: 0, a: 1 } },
      { cmd: 'SetStencilReference', pass_id: 2, reference: 1 },
      { cmd: 'EndRenderPass', pass_id: 2 },
      { cmd: 'FinishCommandEncoder', encoder_id: 1, command_buffer_id: 3 },
      { cmd: 'QueueSubmit', command_buffer_id: 3 },
    ],
  }, { canvas: fakeCanvas });
  if (
    observedViewports.length !== 2 ||
    observedViewports[0].x !== 0 ||
    observedViewports[0].y !== 1 ||
    observedViewports[0].width !== 2 ||
    observedViewports[0].height !== 3 ||
    observedViewports[1].x !== 1 ||
    observedViewports[1].y !== 2 ||
    observedViewports[1].width !== 4 ||
    observedViewports[1].height !== 5 ||
    observedViewports[1].minDepth !== 0.25 ||
    observedViewports[1].maxDepth !== 0.75
  ) {
    throw new Error(`SetViewport arguments were not forwarded: ${JSON.stringify(observedViewports)}`);
  }
  if (
    observedScissors.length !== 2 ||
    observedScissors[0].x !== 0 ||
    observedScissors[0].y !== 1 ||
    observedScissors[0].width !== 2 ||
    observedScissors[0].height !== 3 ||
    observedScissors[1].x !== 2 ||
    observedScissors[1].y !== 3 ||
    observedScissors[1].width !== 5 ||
    observedScissors[1].height !== 6
  ) {
    throw new Error(`SetScissor arguments were not forwarded: ${JSON.stringify(observedScissors)}`);
  }

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        {
          cmd: 'CreateShaderModule',
          id: 9000,
          stage: 'VERTEX',
          format: 'wgsl',
          entry_point: 'main',
          code:
            'struct In { @location(0) pos: vec3f }; ' +
            '@vertex fn main(input: In) -> @builtin(position) vec4f { ' +
            'return vec4f(input.pos, 1.0); }',
        },
        triangleShaders[1],
        {
          cmd: 'CreateRenderPipeline',
          id: 10,
          vertex_buffer_slots: 1,
          vertex_shader_module_id: 9000,
          fragment_shader_module_id: 9001,
          topology: 'triangle-list',
          color_targets: [{ format: 'rgba8unorm' }],
        },
      ],
    },
    'needs explicit vertex_buffers',
    {
      commandIndex: 4,
      cmd: 'CreateRenderPipeline',
      code: 'DRP2_ERR_INVALID_ARGUMENT',
    },
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        {
          cmd: 'CreateTexture',
          id: 1,
          dimension: '2d',
          width: 'canvas',
          height: 4,
          depth: 1,
          format: 'rgba8unorm',
          usage: ['RENDER_ATTACHMENT'],
        },
      ],
    },
    'canvas extent alias requires both width and height',
    {
      commandIndex: 2,
      cmd: 'CreateTexture',
      code: 'DRP2_ERR_INVALID_ARGUMENT',
    },
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 4, usage: ['COPY_DST'] },
        { cmd: 'DestroyBuffer', buffer_id: 1 },
        { cmd: 'WriteBuffer', buffer_id: 1, offset: 0, data: '', size: 0 },
      ],
    },
    'destroyed',
    { commandIndex: 4, cmd: 'WriteBuffer', code: 'DRP2_ERR_DESTROYED_OBJECT' },
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 4, usage: ['COPY_SRC'] },
        { cmd: 'CreateBuffer', id: 2, size: 4, usage: ['COPY_DST'] },
        { cmd: 'BeginCommandEncoder', id: 10 },
        {
          cmd: 'CopyBufferToBuffer',
          encoder_id: 10,
          src_buffer_id: 1,
          src_offset: 0,
          dst_buffer_id: 2,
          dst_offset: 0,
          size: 4,
        },
        { cmd: 'FinishCommandEncoder', encoder_id: 10, command_buffer_id: 11 },
        { cmd: 'DestroyBuffer', buffer_id: 1 },
      ],
    },
    'recorded work',
  );
  await smokeDestroyAfterSubmittedWork(executeDrp2Stream);
  await smokeReadbackPinSurvivesInvalidReply(executeDrp2Stream);
  await smokeReadbackReplyOrder(executeDrp2Stream);
  await smokeReadonlyVertexStorage(executeDrp2Stream);
  await smokeBufferReplacementRebuildsBindGroup(executeDrp2Stream);
  await smokeBufferReplacementCheckedProvenance(
    executeDrp2Stream, executeDrp2StreamChecked, Drp2WebGpuRuntime,
  );
  await smokeBufferReplacementExecutionBoundaries(executeDrp2Stream);

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        texture(1, 'rgba8unorm'),
        texture(2, 'rgba8unorm'),
        ...triangleShaders,
        renderPipeline([{ format: 'rgba8unorm', write_mask: ['all'] }]),
        { cmd: 'BeginCommandEncoder', id: 20 },
        renderPass([colorAttachment(1), colorAttachment(2)]),
        { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 10 },
      ],
    },
    'color target count',
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        texture(1, 'r16float'),
        ...triangleShaders,
        renderPipeline([{ format: 'rgba8unorm', write_mask: ['all'] }]),
        { cmd: 'BeginCommandEncoder', id: 20 },
        renderPass([colorAttachment(1)]),
        { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 10 },
      ],
    },
    'does not match render pass',
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        texture(1, 'rgba8unorm'),
        ...triangleShaders,
        renderPipeline(
          [{ format: 'rgba8unorm', write_mask: ['all'] }],
          { format: 'depth32float', depth_write_enabled: true, depth_compare: 'less' },
        ),
        { cmd: 'BeginCommandEncoder', id: 20 },
        renderPass([colorAttachment(1)]),
        { cmd: 'SetPipeline', pass_id: 21, pipeline_id: 10 },
      ],
    },
    'depth_stencil format',
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        ...triangleShaders,
        renderPipeline([
          {
            format: 'r32uint',
            blend: {
              color: { src_factor: 'one', dst_factor: 'zero', operation: 'add' },
              alpha: { src_factor: 'one', dst_factor: 'zero', operation: 'add' },
            },
          },
        ]),
      ],
    },
    'does not support blending',
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        ...triangleShaders,
        renderPipeline([{ format: 'rgba8unorm', write_mask: ['all', 'red'] }]),
      ],
    },
    'write_mask cannot combine all',
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        texture(1, 'rgba8unorm'),
        { cmd: 'BeginCommandEncoder', id: 20 },
        renderPass([colorAttachment(1, 'preserve')]),
      ],
    },
    'unsupported load_op',
  );

  await expectCapabilityPreflightFailure(
    executeDrp2Stream,
    {
      capabilities: { supported_texture_formats: ['bgra8unorm'] },
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 4, usage: ['COPY_DST'] },
        ...triangleShaders,
        renderPipeline([{ format: 'rgba8unorm', write_mask: ['all'] }]),
      ],
    },
    'color target format rgba8unorm is not supported by capabilities',
    {
      commandIndex: 5,
      cmd: 'CreateRenderPipeline',
      code: 'DRP2_ERR_UNSUPPORTED_CAPABILITY',
    },
  );

  await expectFailure(
    executeDrp2Stream,
    {
      commands: [
        ...header,
        { cmd: 'CreateBuffer', id: 1, size: 4, usage: ['COPY_DST'] },
        { cmd: 'ResourceBarrier' },
      ],
    },
    'unknown buffer undefined',
    {
      commandIndex: 3,
      cmd: 'ResourceBarrier',
      code: 'DRP2_ERR_INVALID_ID',
    },
  );

  for (const path of negativePaths) {
    await expectNegativeFixtureParity(executeDrp2Stream, path);
  }

  await smokeRepeatedRuntimeFrames(Drp2WebGpuRuntime);
  smokeCanvasMetrics(canvasMetrics);
  await smokeBrowserCanvasDepthCache(Drp2WebGpuRuntime);
  await smokeBrowserPresentResizeRetention(Drp2WebGpuRuntime);
  await smokeBrowserPresentMsaaResolve(Drp2WebGpuRuntime);
  await smokeBrowserPresentMsaaResolve(Drp2WebGpuRuntime, true);
  await smokeColorResolveInputs(executeDrp2Stream);
  await smokeFlatResolveLifetimes(executeDrp2Stream);
  await smokeDemoPath(WebGpuDemoSession);

  console.log(
    passLine(
      `WebGPU runner smoke fixtures=${manifest.positive.length} ` +
        `streams=${streamPaths.length} negatives=${negativePaths.length}`,
    ),
  );
}

await main();
