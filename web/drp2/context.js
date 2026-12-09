const configuredCanvasContexts = new WeakMap();



function positiveNumber(value, fallback) {
  return Number.isFinite(value) && value > 0 ? value : fallback;
}



export function canvasMetrics(canvas, logicalSize = null) {
  const rect = canvas.getBoundingClientRect();
  const cssWidth = positiveNumber(canvas.clientWidth, positiveNumber(rect.width, canvas.width));
  const cssHeight = positiveNumber(canvas.clientHeight, positiveNumber(rect.height, canvas.height));
  const pixelRatio = positiveNumber(window.devicePixelRatio, 1);
  const framebufferWidth = Math.max(1, Math.floor(cssWidth * pixelRatio));
  const framebufferHeight = Math.max(1, Math.floor(cssHeight * pixelRatio));
  const logicalWidth = positiveNumber(logicalSize?.width, cssWidth);
  const logicalHeight = positiveNumber(logicalSize?.height, cssHeight);
  return {
    logicalWidth,
    logicalHeight,
    cssWidth,
    cssHeight,
    displayWidth: rect.width,
    displayHeight: rect.height,
    framebufferWidth,
    framebufferHeight,
    scaleX: framebufferWidth / logicalWidth,
    scaleY: framebufferHeight / logicalHeight,
    pixelRatio,
  };
}

function supportedTextureFormats(canvasFormat) {
  const formats = [
    "r8unorm",
    "r16float",
    "r32float",
    "r32uint",
    "r32sint",
    "rg32uint",
    "rgba8unorm",
    "bgra8unorm",
    "rgba16float",
    "depth32float",
  ];
  if (canvasFormat !== undefined && !formats.includes(canvasFormat)) {
    formats.push(canvasFormat);
  }
  return formats;
}

export function runtimeCapabilities(device, canvasFormat, adapter = null) {
  const limits = device?.limits ?? adapter?.limits ?? {};
  const maxTextureDimension2d = limits.maxTextureDimension2D ?? limits.maxTextureDimension2d;
  const maxBindGroups = limits.maxBindGroups;
  const maxVertexBuffers = limits.maxVertexBuffers;
  const maxBufferSize = limits.maxBufferSize;
  const maxColorAttachments = limits.maxColorAttachments;
  const capabilities = {
    supported_shader_formats: ["wgsl"],
    supported_texture_formats: supportedTextureFormats(canvasFormat),
    supported_sample_counts: [1, 4],
    supports_color_blending: true,
    supports_fp64: false,
    min_texture_copy_bytes_per_row_alignment: 256,
  };
  if (Number.isFinite(maxTextureDimension2d)) {
    capabilities.max_texture_dimension_2d = maxTextureDimension2d;
  }
  if (Number.isFinite(maxBindGroups)) {
    capabilities.max_bind_groups = maxBindGroups;
  }
  if (Number.isFinite(maxVertexBuffers)) {
    capabilities.max_vertex_buffers = maxVertexBuffers;
  }
  if (Number.isFinite(maxColorAttachments)) {
    capabilities.max_color_attachments = maxColorAttachments;
  }
  if (Number.isFinite(maxBufferSize)) {
    capabilities.max_buffer_size = maxBufferSize;
  }
  return capabilities;
}

export function resizeCanvasToDisplaySize(canvas, device, context, format, metrics = null, options = {}) {
  const snapshot = metrics ?? canvasMetrics(canvas);
  const width = snapshot.framebufferWidth;
  const height = snapshot.framebufferHeight;
  const resized = canvas.width !== width || canvas.height !== height;
  const configured = configuredCanvasContexts.get(context) ?? null;
  const alphaMode = options.alphaMode ?? configured?.alphaMode ?? "opaque";
  if (alphaMode !== "opaque" && alphaMode !== "premultiplied") {
    throw new Error("unsupported canvas alpha mode");
  }
  const needsConfigure = (
    resized ||
    configured === null ||
    configured.device !== device ||
    configured.format !== format ||
    configured.alphaMode !== alphaMode
  );
  if (!needsConfigure) {
    return false;
  }
  if (resized) {
    canvas.width = width;
    canvas.height = height;
  }
  context.configure({
    device,
    format,
    alphaMode,
  });
  configuredCanvasContexts.set(context, { device, format, alphaMode });
  return resized;
}

export function resizeWebGpuCanvas(canvas, device, context, format, metrics = null, options = {}) {
  return resizeCanvasToDisplaySize(canvas, device, context, format, metrics, options);
}

export async function initWebGPU(canvas, options = {}) {
  const gpu = await acquireWebGPU(canvas, "initWebGPU");
  resizeCanvasToDisplaySize(canvas, gpu.device, gpu.context, gpu.format, null, options);
  return gpu;
}

// Internal (not re-exported by webgpu.js): acquire a device and canvas context without
// configuring the canvas. Device replacement uses this so an acquisition that is abandoned
// (timeout, disposal, superseded generation) never reconfigures a canvas that another device or
// session may own; the canvas is configured only when the device is installed.
export async function acquireWebGPU(canvas, label = "acquireWebGPU") {
  if (canvas === undefined || canvas === null) {
    throw new Error(`${label} needs a canvas`);
  }
  if (!navigator.gpu) {
    throw new Error("WebGPU is not available in this browser");
  }

  const adapter = await navigator.gpu.requestAdapter();
  if (!adapter) {
    throw new Error("no WebGPU adapter is available");
  }

  const device = await adapter.requestDevice();
  const context = canvas.getContext("webgpu");
  if (!context) {
    throw new Error("failed to create a WebGPU canvas context");
  }

  const format = navigator.gpu.getPreferredCanvasFormat();
  const capabilities = runtimeCapabilities(device, format, adapter);

  return { device, context, format, capabilities };
}
