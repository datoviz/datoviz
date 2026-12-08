/* Private calibration fixture. Timings are end-to-end wall time, NOT GPU timestamps.
 * Actual Vulkan submissions/waits/barriers/draws are counted on this fixture-owned context.
 * No production function, borrowed handle, or scene source is modified by the probe. */
#include "_alloc.h"
#include "_scene.h"
#include "_visual_internal.h"
#include "core/figure_emit_internal.h"
#include "datoviz/app.h"
#include "datoviz/canvas.h"
#include "datoviz/drp2.h"
#include "datoviz/scene.h"
#include "datoviz/vk/device.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/window.h"
#include "datoviz/window/backend.h"
#include "frame_plan/emit.h"
#include "path/auto_core.h"
#include "path/envelope.h"
#include "src/vk/_gpu_ctx.h"
#include "src/vk/_memory.h"
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <volk.h>

static void need(bool ok, const char* why)
{
    if (!ok)
    {
        fprintf(stderr, "FAIL %s\n", why);
        exit(2);
    }
}
static uint64_t now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
static struct
{
    uint64_t submit, submit2, wait_fence, wait_semaphore, wait_queue, barrier, barrier2, dispatch,
        draw, indexed, instances, wait_device, submit_cpu_ns, completion_cpu_ns, create_buffers,
        create_buffer_bytes, allocations, allocation_bytes, copy_bytes;
} counts;
static PFN_vkQueueSubmit real_submit;
static PFN_vkQueueSubmit2 real_submit2;
static PFN_vkWaitForFences real_wait_fence;
static PFN_vkWaitSemaphores real_wait_semaphore;
static PFN_vkQueueWaitIdle real_wait_queue;
static PFN_vkCmdPipelineBarrier real_barrier;
static PFN_vkCmdPipelineBarrier2 real_barrier2;
static PFN_vkCmdDispatch real_dispatch;
static PFN_vkCmdDraw real_draw;
static PFN_vkCmdDrawIndexed real_indexed;
static PFN_vkDeviceWaitIdle real_wait_device;
static PFN_vkCreateBuffer real_create_buffer;
static PFN_vkAllocateMemory real_allocate;
static PFN_vkCmdCopyBuffer real_copy;
static PFN_vkCmdCopyBuffer2 real_copy2;
static VkResult VKAPI_PTR count_submit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f)
{
    counts.submit += n;
    uint64_t t = now();
    VkResult r = real_submit(q, n, s, f);
    counts.submit_cpu_ns += now() - t;
    return r;
}
static VkResult VKAPI_PTR count_submit2(VkQueue q, uint32_t n, const VkSubmitInfo2* s, VkFence f)
{
    counts.submit2 += n;
    uint64_t t = now();
    VkResult r = real_submit2(q, n, s, f);
    counts.submit_cpu_ns += now() - t;
    return r;
}
static VkResult VKAPI_PTR
count_wait_fence(VkDevice d, uint32_t n, const VkFence* f, VkBool32 all, uint64_t t)
{
    counts.wait_fence++;
    uint64_t start = now();
    VkResult r = real_wait_fence(d, n, f, all, t);
    counts.completion_cpu_ns += now() - start;
    return r;
}
static VkResult VKAPI_PTR
count_wait_semaphore(VkDevice d, const VkSemaphoreWaitInfo* w, uint64_t t)
{
    counts.wait_semaphore++;
    uint64_t start = now();
    VkResult r = real_wait_semaphore(d, w, t);
    counts.completion_cpu_ns += now() - start;
    return r;
}
static VkResult VKAPI_PTR count_wait_queue(VkQueue q)
{
    counts.wait_queue++;
    uint64_t start = now();
    VkResult r = real_wait_queue(q);
    counts.completion_cpu_ns += now() - start;
    return r;
}
static void VKAPI_PTR count_barrier(
    VkCommandBuffer c, VkPipelineStageFlags s, VkPipelineStageFlags d, VkDependencyFlags f,
    uint32_t mn, const VkMemoryBarrier* m, uint32_t bn, const VkBufferMemoryBarrier* b,
    uint32_t in, const VkImageMemoryBarrier* i)
{
    counts.barrier++;
    real_barrier(c, s, d, f, mn, m, bn, b, in, i);
}
static void VKAPI_PTR count_barrier2(VkCommandBuffer c, const VkDependencyInfo* d)
{
    counts.barrier2++;
    real_barrier2(c, d);
}
static void VKAPI_PTR count_dispatch(VkCommandBuffer c, uint32_t x, uint32_t y, uint32_t z)
{
    counts.dispatch++;
    real_dispatch(c, x, y, z);
}
static void VKAPI_PTR
count_draw(VkCommandBuffer c, uint32_t v, uint32_t i, uint32_t fv, uint32_t fi)
{
    counts.draw++;
    counts.instances += i;
    real_draw(c, v, i, fv, fi);
}
static void VKAPI_PTR count_indexed(
    VkCommandBuffer c, uint32_t n, uint32_t i, uint32_t first, int32_t offset, uint32_t fi)
{
    counts.indexed++;
    counts.instances += i;
    real_indexed(c, n, i, first, offset, fi);
}
static VkResult VKAPI_PTR count_wait_device(VkDevice d)
{
    counts.wait_device++;
    uint64_t t = now();
    VkResult r = real_wait_device(d);
    counts.completion_cpu_ns += now() - t;
    return r;
}
static VkResult VKAPI_PTR count_create_buffer(
    VkDevice d, const VkBufferCreateInfo* info, const VkAllocationCallbacks* a, VkBuffer* b)
{
    VkResult r = real_create_buffer(d, info, a, b);
    if (r == VK_SUCCESS)
    {
        counts.create_buffers++;
        counts.create_buffer_bytes += info->size;
    }
    return r;
}
static VkResult VKAPI_PTR count_allocate(
    VkDevice d, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* a,
    VkDeviceMemory* m)
{
    VkResult r = real_allocate(d, info, a, m);
    if (r == VK_SUCCESS)
    {
        counts.allocations++;
        counts.allocation_bytes += info->allocationSize;
    }
    return r;
}
static void VKAPI_PTR
count_copy(VkCommandBuffer c, VkBuffer s, VkBuffer d, uint32_t n, const VkBufferCopy* regions)
{
    for (uint32_t i = 0; i < n; i++)
        counts.copy_bytes += regions[i].size;
    real_copy(c, s, d, n, regions);
}
static void VKAPI_PTR count_copy2(VkCommandBuffer c, const VkCopyBufferInfo2* info)
{
    for (uint32_t i = 0; i < info->regionCount; i++)
        counts.copy_bytes += info->pRegions[i].size;
    real_copy2(c, info);
}
#define HOOK(name, field)                                                                         \
    do                                                                                            \
    {                                                                                             \
        real_##field = vk##name;                                                                  \
        need(real_##field != NULL, "hook " #name);                                                \
        vk##name = count_##field;                                                                 \
    } while (0)
#define UNHOOK(name, field)                                                                       \
    do                                                                                            \
    {                                                                                             \
        vk##name = real_##field;                                                                  \
    } while (0)
static void hook(void)
{
    HOOK(QueueSubmit, submit);
    HOOK(QueueSubmit2, submit2);
    HOOK(WaitForFences, wait_fence);
    HOOK(WaitSemaphores, wait_semaphore);
    HOOK(QueueWaitIdle, wait_queue);
    HOOK(CmdPipelineBarrier, barrier);
    HOOK(CmdPipelineBarrier2, barrier2);
    HOOK(CmdDispatch, dispatch);
    HOOK(CmdDraw, draw);
    HOOK(CmdDrawIndexed, indexed);
    HOOK(DeviceWaitIdle, wait_device);
    HOOK(CreateBuffer, create_buffer);
    HOOK(AllocateMemory, allocate);
    HOOK(CmdCopyBuffer, copy);
    HOOK(CmdCopyBuffer2, copy2);
}
static void unhook(void)
{
    UNHOOK(QueueSubmit, submit);
    UNHOOK(QueueSubmit2, submit2);
    UNHOOK(WaitForFences, wait_fence);
    UNHOOK(WaitSemaphores, wait_semaphore);
    UNHOOK(QueueWaitIdle, wait_queue);
    UNHOOK(CmdPipelineBarrier, barrier);
    UNHOOK(CmdPipelineBarrier2, barrier2);
    UNHOOK(CmdDispatch, dispatch);
    UNHOOK(CmdDraw, draw);
    UNHOOK(CmdDrawIndexed, indexed);
    UNHOOK(DeviceWaitIdle, wait_device);
    UNHOOK(CreateBuffer, create_buffer);
    UNHOOK(AllocateMemory, allocate);
    UNHOOK(CmdCopyBuffer, copy);
    UNHOOK(CmdCopyBuffer2, copy2);
}

/* Copy the actual planner inputs inside the timed emit. Never resolve a view or series here. */
static DvzPathAutoInput observed_auto[2];
static uint32_t observed_auto_count;
static void record_auto(
    DvzId visual_id, uint64_t serial, DvzPathLineMode requested, const DvzPathAutoInput* input,
    void* user)
{
    (void)visual_id;
    (void)serial;
    (void)requested;
    (void)user;
    need(observed_auto_count < 2, "bounded observer storage");
    observed_auto[observed_auto_count++] = *input;
}
static void write_auto_input(FILE* out, const DvzPathAutoInput* a)
{
    const DvzPathAutoRenderFacts* r = &a->render;
    fprintf(
        out, "{\"attachment_count\":%u,\"setup_draws\":%u,", a->attachment_count, a->setup_draws);
    fprintf(
        out,
        "\"reason\":%u,\"work_known\":%s,\"span_samples\":%" PRIu64 ",\"slots\":%" PRIu64
        ",\"windows\":%" PRIu64 ",\"stroke_segments\":%" PRIu64
        ",\"cache_hit\":%s,\"committed_envelope\":%s,\"cold_bytes\":%" PRIu64
        ",\"cold_alloc\":%s,\"capacity\":%" PRIu64 ",\"prepare_samples\":%" PRIu64
        ",\"style_samples\":%" PRIu64 ",\"allocation_bytes\":%" PRIu64
        ",\"allocation_count\":%u,\"stroke_rebuild_samples\":%" PRIu64
        ",\"stroke_upload_bytes\":%" PRIu64 ",\"stroke_allocation_bytes\":%" PRIu64
        ",\"stroke_allocation_count\":%u,\"render\":{\"known\":%s,\"draws\":%u,\"flags\":%u,"
        "\"pass_mask\":%u,\"sample_mask\":%u,\"depth_compare_mask\":%u,\"max_color_attachments\":%"
        "u,\"raster_pixels\":%" PRIu64 ",\"width_px\":%.17g,\"settings_signature\":\"%" PRIu64
        "\",\"tuple_signature\":\"%" PRIu64 "\",\"styled\":%s,\"colors\":[",
        (uint32_t)a->reason, a->work_known ? "true" : "false", a->span_samples, a->slots,
        a->windows, a->stroke_segments, a->cache_hit ? "true" : "false",
        a->committed_envelope ? "true" : "false", a->cold_bytes, a->cold_alloc ? "true" : "false",
        a->capacity, a->prepare_samples, a->style_samples, a->allocation_bytes,
        a->allocation_count, a->stroke_rebuild_samples, a->stroke_upload_bytes,
        a->stroke_allocation_bytes, a->stroke_allocation_count, r->known ? "true" : "false",
        r->draws, r->flags, r->pass_mask, r->sample_mask, r->depth_compare_mask,
        r->max_color_attachments, r->raster_pixels, r->width_px, r->settings_signature,
        r->tuple_signature, r->styled ? "true" : "false");
    for (uint32_t i = 0; i < r->color_count; i++)
        fprintf(out, "%s%u", i ? "," : "", r->colors[i]);
    fprintf(out, "],\"depths\":[");
    for (uint32_t i = 0; i < r->depth_count; i++)
        fprintf(out, "%s%u", i ? "," : "", r->depths[i]);
    fprintf(
        out,
        "],\"raster_width_min\":%.17g,\"raster_width_max\":%.17g,\"raster_height_min\":%.17g,"
        "\"raster_height_max\":%.17g}}",
        r->raster_width_min, r->raster_width_max, r->raster_height_min, r->raster_height_max);
}

static void write_auto(FILE* out)
{
    fprintf(out, "\"planner_observations\":%u,\"auto_input\":", observed_auto_count);
    if (!observed_auto_count)
    {
        fprintf(
            out, "null,\"auto_inputs\":[],\"auto_input_reason\":\"requested mode does not collect "
                 "envelope costs\"");
        return;
    }
    write_auto_input(out, &observed_auto[0]);
    fprintf(out, ",\"auto_inputs\":[");
    for (uint32_t i = 0; i < observed_auto_count; i++)
    {
        if (i)
            fprintf(out, ",");
        write_auto_input(out, &observed_auto[i]);
    }
    fprintf(out, "]");
}

/* Recreate only the owner/view around a fixture-owned context and runtime. */
static void open_borrowed(
    DvzScene* scene, DvzFigure* figure, DvzGpuCtx* ctx, DvzDrp2Runtime* runtime,
    DvzWindowHost* host, uint32_t width, uint32_t height, DvzApp** app, DvzView** view)
{
    DvzAppConfig ac = dvz_app_config();
    ac.enable_glfw_extensions = false;
    ac.enable_canvas_extensions = false;
    DvzAppResources resources = dvz_app_resources();
    resources.gpu_ctx = ctx;
    resources.runtime = runtime;
    resources.window_host = host;
    *app = dvz_app_with_resources(scene, &ac, &resources);
    need(*app != NULL, "app");
    *view = dvz_view_offscreen(*app, figure, width, height);
    need(*view != NULL, "view");
}

int main(int argc, char** argv)
{
    need(argc == 11, "route gpu mode rows columns runs pattern phase iterations output");
    const bool borrowed = strcmp(argv[1], "borrowed") == 0;
    need(borrowed || strcmp(argv[1], "owned") == 0, "route");
    uint32_t gpu = (uint32_t)strtoul(argv[2], NULL, 10),
             mode = (uint32_t)strtoul(argv[3], NULL, 10);
    uint32_t n = (uint32_t)strtoul(argv[4], NULL, 10),
             columns = (uint32_t)strtoul(argv[5], NULL, 10);
    uint32_t runs = (uint32_t)strtoul(argv[6], NULL, 10),
             iterations = (uint32_t)strtoul(argv[9], NULL, 10);
    const char* pattern = argv[7];
    const char* phase = argv[8];
    const bool warm_stroked = mode == 3 && getenv("DVZ_CALIBRATION_WARM_STROKED") != NULL;
    const float zoom_x = strncmp(pattern, "zoom", 4) == 0 ? strtof(pattern + 4, NULL) : 1.0f;
    need(isfinite(zoom_x) && zoom_x >= 1 && zoom_x <= 100, "declared zoom factor");
    const uint32_t attachments =
        getenv("DVZ_CALIBRATION_ATTACHMENTS")
            ? (uint32_t)strtoul(getenv("DVZ_CALIBRATION_ATTACHMENTS"), NULL, 10)
            : 1;
    need(attachments == 1 || attachments == 2, "attachment bound");
    const uint32_t height = getenv("DVZ_CALIBRATION_HEIGHT")
                                ? (uint32_t)strtoul(getenv("DVZ_CALIBRATION_HEIGHT"), NULL, 10)
                                : 192;
    const float stroke_width =
        getenv("DVZ_CALIBRATION_WIDTH") ? strtof(getenv("DVZ_CALIBRATION_WIDTH"), NULL) : 1.5f;
    need(
        height >= 32 && height <= 4096 && isfinite(stroke_width) && stroke_width > 0 &&
            stroke_width <= 16,
        "style domain");
    need(
        n >= 2 && n <= 12000000 && columns >= 32 && columns <= 4096 && runs > 0 && runs <= n / 2 &&
            iterations >= 1 && iterations <= 100,
        "bounds");
    need(mode <= 3, "mode");
    need(
        strcmp(pattern, "wave") == 0 || strcmp(pattern, "gaps") == 0 ||
            strcmp(pattern, "flat") == 0 || strcmp(pattern, "offscreen") == 0 ||
            strcmp(pattern, "ramp") == 0 || strcmp(pattern, "steps") == 0 ||
            strcmp(pattern, "alternating") == 0 || strcmp(pattern, "clipfill") == 0 ||
            strncmp(pattern, "zoom", 4) == 0,
        "pattern");
    need(
        strcmp(phase, "changed") == 0 || strcmp(phase, "cached") == 0 ||
            strcmp(phase, "update") == 0 || strcmp(phase, "partial") == 0 ||
            strcmp(phase, "style") == 0 || strcmp(phase, "cpuwarm") == 0 ||
            strcmp(phase, "stylewarm") == 0 || strcmp(phase, "resize") == 0 ||
            strcmp(phase, "reset") == 0,
        "phase");
    vec3* positions = dvz_calloc(n, sizeof(vec3));
    DvzColor* colors = dvz_calloc(n, sizeof(DvzColor));
    float* widths = dvz_calloc(n, sizeof(float));
    uint32_t* lengths = dvz_calloc(runs, sizeof(uint32_t));
    need(positions && colors && widths && lengths, "source allocation");
    uint32_t offset = 0;
    for (uint32_t r = 0; r < runs; r++)
    {
        uint32_t count = n / runs + (r < n % runs);
        lengths[r] = count;
        for (uint32_t j = 0; j < count; j++)
        {
            uint32_t i = offset + j;
            positions[i][0] = -.96f + 1.92f * (float)i / (float)(n - 1);
            positions[i][1] = (sinf(12.0f * (float)i / (float)(n - 1)) +
                               .13f * sinf(10800.0f * (float)i / (float)(n - 1))) /
                              1.5f;
            if (strcmp(pattern, "flat") == 0)
                positions[i][1] = 0;
            if (strcmp(pattern, "offscreen") == 0)
                positions[i][1] = 100;
            if (strcmp(pattern, "ramp") == 0)
                positions[i][1] = -.7f + 1.4f * (float)j / (float)(count - 1);
            if (strcmp(pattern, "steps") == 0)
                positions[i][1] = (j / 127) % 2 ? .7f : -.7f;
            if (strcmp(pattern, "alternating") == 0)
                positions[i][1] = j % 2 ? .7f : -.7f;
            if (strcmp(pattern, "clipfill") == 0)
                positions[i][1] = j % 2 ? 100.0f : -100.0f;
            if (strcmp(pattern, "gaps") == 0 && j > 0 && j % 4093 == 0)
                positions[i][1] = NAN;
            colors[i] = (DvzColor){40, 120, 200, 255};
            widths[i] = stroke_width;
        }
        offset += count;
    }
    const bool desktop = getenv("DVZ_CALIBRATION_DESKTOP") != NULL;
    DvzWindowHost* desktop_host = desktop ? dvz_window_host() : NULL;
    DvzGpuCtxConfig gc = dvz_gpu_ctx_config();
    gc.gpu_index = gpu;
    gc.enable_validation = getenv("DVZ_CALIBRATION_VALIDATION") != NULL;
    VkPhysicalDeviceFeatures f10 = {.independentBlend = true};
    dvz_gpu_ctx_config_features10(&gc, &f10);
    VkPhysicalDeviceVulkan12Features f12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, .timelineSemaphore = true};
    dvz_gpu_ctx_config_features12(&gc, &f12);
    VkPhysicalDeviceVulkan13Features f13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true};
    dvz_gpu_ctx_config_features13(&gc, &f13);
    if (desktop)
    {
        need(desktop_host && dvz_window_glfw_init(), "desktop GLFW context support");
        uint32_t ext_count =
            dvz_window_host_required_extension_count(desktop_host, DVZ_BACKEND_GLFW);
        need(ext_count > 0 && ext_count <= 16, "desktop extension count");
        const char* extensions[16] = {0};
        need(
            dvz_window_host_required_extensions(
                desktop_host, DVZ_BACKEND_GLFW, ext_count, extensions) == (int)ext_count,
            "desktop extension list");
        for (uint32_t i = 0; i < ext_count; i++)
            dvz_gpu_ctx_config_add_instance_extension(&gc, extensions[i]);
        dvz_gpu_ctx_config_enable_canvas_extensions(&gc, true);
    }
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gc);
    need(ctx != NULL, "GPU context");
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    VkPhysicalDeviceProperties props = {0};
    VkPhysicalDeviceMemoryProperties memory = {0};
    vkGetPhysicalDeviceProperties(dvz_device_physical_device(device), &props);
    vkGetPhysicalDeviceMemoryProperties(dvz_device_physical_device(device), &memory);
    const uint32_t initial_columns =
        strcmp(phase, "resize") == 0 && columns >= 64 ? columns / 2 : columns;
    DvzSceneExecKey owned_exec = {
        .executor = DVZ_SCENE_EXECUTOR_VKLITE,
        .regime = DVZ_SCENE_EXEC_REGIME_NATIVE_OWNED,
        .vendor_id = props.vendorID,
        .device_id = props.deviceID,
        .driver_version = props.driverVersion,
        .api_version = props.apiVersion,
        .validation = _dvz_gpu_ctx_validation_mode(ctx),
        .memory_layout = _dvz_gpu_ctx_memory_layout(ctx),
        .device_settings = _dvz_gpu_ctx_device_settings(ctx)};
    DvzScene* scene = dvz_scene();
    DvzFigure* figure = dvz_figure(scene, initial_columns, height, 0);
    DvzPanelDesc first_desc = {0, 0, attachments == 2 ? .5f : 1, 1};
    DvzPanel* panel = dvz_panel(figure, &first_desc);
    DvzPanel* second =
        attachments == 2 ? dvz_panel(figure, &(DvzPanelDesc){.5f, 0, .5f, 1}) : NULL;
    need(scene && figure && panel, "scene");
    DvzVisual* path = dvz_path(scene, 0);
    need(path != NULL, "path");
    need(
        dvz_figure_set_color_pipeline(figure, DVZ_COLOR_PIPELINE_LEGACY_SRGB_BLEND) == DVZ_OK,
        "consumer pipeline");
    need(
        dvz_panel_set_background_color(panel, dvz_color_rgba(255, 255, 255, 255)) == DVZ_OK,
        "background");
    need(
        dvz_path_set_caps(path, DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_SQUARE) == DVZ_OK,
        "consumer caps");
    need(dvz_path_set_join(path, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK, "consumer joins");

    need(dvz_visual_set_data(path, "position", positions, n) == DVZ_OK, "position");
    need(dvz_visual_set_data(path, "color", colors, n) == DVZ_OK, "color");
    need(dvz_visual_set_data(path, "line_width", widths, n) == DVZ_OK, "width");
    if (runs > 1)
        need(dvz_path_set_subpaths(path, runs, lengths) == DVZ_OK, "subpaths");
    need(dvz_visual_set_alpha_mode(path, DVZ_ALPHA_OPAQUE) == DVZ_OK, "opaque");
    mat4 initial_model;
    glm_mat4_identity(initial_model);
    initial_model[0][0] = zoom_x;
    need(dvz_visual_set_transform(path, initial_model) == DVZ_OK, "declared initial view");
    need(
        dvz_path_set_line_mode(path, (DvzPathLineMode)(warm_stroked ? 0 : mode)) == DVZ_OK,
        "mode accepted");
    DvzVisualAttachDesc attach = dvz_visual_attach_desc();
    attach.controller_mode = DVZ_CONTROLLER_APPLY;
    need(dvz_panel_add_visual(panel, path, &attach) == DVZ_OK, "attach");
    if (attachments == 2)
        need(second && dvz_panel_add_visual(second, path, &attach) == DVZ_OK, "second attach");
    DvzVisual* sparse = dvz_path(scene, 0);
    vec3 reference[4] = {
        {-.96f, .4f, 0}, {-.32f, .2666667f, 0}, {.32f, .5333333f, 0}, {.96f, .4f, 0}};
    DvzColor reference_colors[4];
    float reference_widths[4];
    for (uint32_t i = 0; i < 4; i++)
    {
        reference_colors[i] = (DvzColor){212, 84, 54, 255};
        reference_widths[i] = stroke_width;
    }
    need(sparse != NULL, "sparse reference");
    need(
        dvz_path_set_caps(sparse, DVZ_SEGMENT_CAP_SQUARE, DVZ_SEGMENT_CAP_SQUARE) == DVZ_OK,
        "reference caps");
    need(dvz_path_set_join(sparse, DVZ_PATH_JOIN_ROUND, 4.0f) == DVZ_OK, "reference joins");
    need(dvz_visual_set_data(sparse, "position", reference, 4) == DVZ_OK, "reference positions");
    need(dvz_visual_set_data(sparse, "color", reference_colors, 4) == DVZ_OK, "reference colors");
    need(
        dvz_visual_set_data(sparse, "line_width", reference_widths, 4) == DVZ_OK,
        "reference widths");
    need(dvz_panel_add_visual(panel, sparse, &attach) == DVZ_OK, "reference attachment");
    need(dvz_panel_set_axes_2d(panel, NULL) == DVZ_OK, "native axes guides");
    DvzApp* app = NULL;
    DvzView* view = NULL;
    DvzDrp2Runtime* runtime = NULL;
    DvzCapabilitySnapshot caps = dvz_capability_snapshot();
    caps.max_buffer_size = 268435456;
    caps.supports_color_blending = true;
    caps.render_target_format_rgba16float = true;
    DvzFramePlanEmitConfig cfg = dvz_frame_plan_emit_config();
    cfg.shader_format = DVZ_SCENE_SHADER_FORMAT_GLSL;
    cfg.target_width = initial_columns;
    cfg.target_height = height;
    DvzDrp2RuntimeConfig rc = dvz_drp2_runtime_vklite_config(device, dvz_gpu_ctx_alloc(ctx));
    runtime = dvz_drp2_runtime_vklite(&rc);
    need(runtime != NULL, "fixture runtime");
    if (borrowed)
        open_borrowed(
            scene, figure, ctx, runtime, desktop_host, initial_columns, height, &app, &view);
    figure->emit_timing_enabled = true;
    scene->test.auto_observe = record_auto;
    FILE* out = fopen(argv[10], "w");
    need(out != NULL, "output");
    fprintf(
        out,
        "{\"desktop_context\":%s,\"route\":\"%s\",\"gpu\":%u,\"mode\":%u,\"rows\":%u,\"columns\":%"
        "u,\"runs\":%u,\"pattern\":\"%s\",\"phase\":\"%s\",\"validation\":%s,\"vendor_id\":%u,"
        "\"device_id\":%u,\"driver_version\":%u,\"api_version\":%u,\"device_type\":%u,\"device_"
        "name\":\"%s\",\"memory_heaps\":[",
        desktop ? "true" : "false", argv[1], gpu, mode, n, columns, runs, pattern, phase,
        gc.enable_validation ? "true" : "false", props.vendorID, props.deviceID,
        props.driverVersion, props.apiVersion, props.deviceType, props.deviceName);
    for (uint32_t i = 0; i < memory.memoryHeapCount; i++)
        fprintf(
            out, "%s{\"size\":%" PRIu64 ",\"flags\":%u}", i ? "," : "", memory.memoryHeaps[i].size,
            memory.memoryHeaps[i].flags);
    fprintf(out, "],\"memory_types\":[");
    for (uint32_t i = 0; i < memory.memoryTypeCount; i++)
        fprintf(
            out, "%s{\"heap\":%u,\"flags\":%u}", i ? "," : "", memory.memoryTypes[i].heapIndex,
            memory.memoryTypes[i].propertyFlags);
    fprintf(
        out,
        "],\"schema_version\":2,\"height\":%u,\"stroke_width\":%.9g,\"sample_count\":1,\"alpha_"
        "mode\":\"opaque\",\"measurement_method\":\"completed_frame_wall_clock\",\"presentation_"
        "included\":false,\"readback_included\":false,\"gpu_timestamp_ns\":null,\"gpu_timestamp_"
        "reason\":\"wall-clock fixture only\",\"samples\":[",
        height, (double)stroke_width);
    hook();
    for (uint32_t frame = 0; frame < iterations + 3; frame++)
    {
        const uint64_t authoring_start_ns = now();
        if (warm_stroked && frame == 3)
            need(dvz_path_set_line_mode(path, DVZ_PATH_LINE_AUTO) == DVZ_OK, "warm AUTO entry");
        if (frame > 0 && strcmp(phase, "changed") == 0)
        {
            mat4 model;
            glm_mat4_identity(model);
            model[0][0] = zoom_x;
            model[3][0] = (frame % 2 ? .007f : -.007f);
            need(dvz_visual_set_transform(path, model) == DVZ_OK, "view change");
        }
        if (frame > 0 && (strcmp(phase, "update") == 0 || strcmp(phase, "cpuwarm") == 0))
        {
            positions[n / 2][1] += (frame % 2 ? .001f : -.001f);
            need(dvz_visual_set_data(path, "position", positions, n) == DVZ_OK, "source change");
        }
        if (frame > 0 && strcmp(phase, "partial") == 0)
        {
            positions[n / 2][1] += (frame % 2 ? .001f : -.001f);
            need(
                dvz_visual_set_data_range(path, "position", n / 2, &positions[n / 2], 1) == DVZ_OK,
                "partial source change");
        }
        if (frame > 0 && (strcmp(phase, "style") == 0 || strcmp(phase, "stylewarm") == 0))
        {
            for (uint32_t i = 0; i < n; i++)
                colors[i] = (DvzColor){(uint8_t)(frame % 2 ? 220 : 255), 255, 255, 255};
            need(dvz_visual_set_data(path, "color", colors, n) == DVZ_OK, "uniform style change");
        }
        if (frame > 0 && strcmp(phase, "resize") == 0)
        {
            uint32_t w = frame % 2 ? columns : initial_columns;
            if (borrowed)
                need(dvz_view_resize(view, w, height) == DVZ_OK, "view resize");
            else
            {
                need(dvz_figure_resize(figure, w, height) == DVZ_OK, "figure resize");
                cfg.target_width = w;
            }
        }
        uint64_t preframe_query_ns = 0;
        if (frame > 0 && (strcmp(phase, "cpuwarm") == 0 || strcmp(phase, "stylewarm") == 0))
        {
            uint64_t qstart = now();
            DvzPathEnvelopeQueryResolve resolve = {0};
            need(
                _path_envelope_query_resolve(figure, panel, path, &resolve),
                "declared pre-frame query");
            preframe_query_ns = now() - qstart;
        }
        uint64_t preframe_reset_ns = 0;
        if (frame > 0 && strcmp(phase, "reset") == 0)
        {
            uint64_t reset_start = now();
            if (app)
            {
                dvz_app_destroy(app);
                app = NULL;
                view = NULL;
            }
            dvz_drp2_runtime_reset(runtime);
            need(_scene_runtime_emitter_reset(scene), "declared emitter reset");
            if (borrowed)
                open_borrowed(
                    scene, figure, ctx, runtime, desktop_host, columns, height, &app, &view);
            preframe_reset_ns = now() - reset_start;
        }
        const uint64_t authoring_ns =
            now() - authoring_start_ns - preframe_query_ns - preframe_reset_ns;
        observed_auto_count = 0;
        const uint64_t before_stroke_serial = _visual_family_state(path)->path.gpu.content_serial;
        memset(&counts, 0, sizeof(counts));
        uint64_t start = now(), emit_ns = 0;
        if (borrowed)
            need(dvz_view_render_once(view) == DVZ_CANVAS_FRAME_READY, "borrowed frame");
        else
        {
            DvzDiagnosticReport report = {0};
            dvz_diagnostic_report_init(&report);
            DvzSceneFrameArtifact* artifact =
                _scene_figure_emit_frame_exec(figure, &caps, &report, &cfg, &owned_exec);
            if (!artifact)
                for (uint32_t i = 0; i < report.count; i++)
                    fprintf(stderr, "%s\n", report.messages[i]);
            need(artifact != NULL, "owned artifact");
            emit_ns = now() - start;
            DvzDrp2ValidationResult result =
                dvz_drp2_runtime_execute(runtime, dvz_scene_frame_artifact_stream(artifact));
            need(result.ok, "owned execute");
            dvz_scene_frame_artifact_destroy(artifact);
        }
        need(vkDeviceWaitIdle(dvz_device_handle(device)) == VK_SUCCESS, "completed-frame wait");
        uint64_t elapsed = now() - start;
        VmaTotalStatistics physical_memory = {0};
        vmaCalculateStatistics(dvz_gpu_ctx_alloc(ctx)->vma, &physical_memory);
        DvzPathLineStatus status = {0};
        need(dvz_panel_path_line_status(panel, path, &status) == DVZ_OK, "line status");
        need(
            mode == 3 ? (status.effective == DVZ_PATH_LINE_STROKED ||
                         status.effective == DVZ_PATH_LINE_ENVELOPE)
                      : status.effective == (DvzPathLineMode)mode,
            "no silent fallback");
        need(counts.draw + counts.indexed > 0, "actual draw recording");
        uint64_t expected_dispatches =
            status.effective == DVZ_PATH_LINE_ENVELOPE ? status.compute_passes : 0;
        DvzPathLineStatus second_status = {0};
        if (second)
        {
            need(
                dvz_panel_path_line_status(second, path, &second_status) == DVZ_OK,
                "second line status");
            need(
                mode == 3 ? (second_status.effective == DVZ_PATH_LINE_STROKED ||
                             second_status.effective == DVZ_PATH_LINE_ENVELOPE)
                          : second_status.effective == (DvzPathLineMode)mode,
                "second no silent fallback");
            if (second_status.effective == DVZ_PATH_LINE_ENVELOPE)
                expected_dispatches += second_status.compute_passes;
        }
        need(counts.dispatch == expected_dispatches, "aggregate dispatch receipt");
        {
            fprintf(
                out,
                "%s{\"frame\":%u,\"warmup\":%s,\"end_to_end_wall_ns\":%" PRIu64
                ",\"emit_wall_ns\":",
                frame ? "," : "", frame, frame < 3 ? "true" : "false", elapsed);
            if (borrowed)
                fprintf(out, "null");
            else
                fprintf(out, "%" PRIu64, emit_ns);
            fprintf(
                out,
                ",\"submits\":%" PRIu64 ",\"submits2\":%" PRIu64 ",\"wait_fences\":%" PRIu64
                ",\"wait_semaphores\":%" PRIu64 ",\"wait_queue_idle\":%" PRIu64
                ",\"barriers\":%" PRIu64 ",\"barriers2\":%" PRIu64 ",\"dispatches\":%" PRIu64
                ",\"draws\":%" PRIu64 ",\"indexed_draws\":%" PRIu64
                ",\"actual_instances\":%" PRIu64 ",\"submitted_segments\":%" PRIu64
                ",\"span_samples\":%" PRIu64 ",\"span_runs\":%" PRIu64 ",\"slots\":%" PRIu64
                ",\"instances\":%" PRIu64 ",\"compute_passes\":%" PRIu64
                ",\"envelope_gpu_bytes\":%" PRIu64 ",",
                counts.submit, counts.submit2, counts.wait_fence, counts.wait_semaphore,
                counts.wait_queue, counts.barrier, counts.barrier2, counts.dispatch, counts.draw,
                counts.indexed, counts.instances, status.submitted_segments, status.span_samples,
                status.span_runs, status.envelope_slots, status.submitted_instances,
                status.compute_passes, status.envelope_gpu_bytes);
            fprintf(
                out, "\"stroke_rebuilt\":%s,",
                _visual_family_state(path)->path.gpu.content_serial != before_stroke_serial
                    ? "true"
                    : "false");
            const DvzSceneExecKey* key = &figure->committed_render_exec;
            fprintf(
                out,
                "\"execution_key\":{\"executor\":%u,\"regime\":%u,\"vendor_id\":%u,\"device_id\":%"
                "u,\"driver_version\":%u,\"api_version\":%u,\"validation\":%u,\"memory_layout\":"
                "\"%" PRIu64 "\",\"device_settings\":\"%" PRIu64 "\"},",
                key->executor, key->regime, key->vendor_id, key->device_id, key->driver_version,
                key->api_version, key->validation, key->memory_layout, key->device_settings);
            fprintf(
                out, "\"preframe_query_ns\":%" PRIu64 ",\"frame_width\":%u,", preframe_query_ns,
                figure->width);
            fprintf(out, "\"preframe_reset_ns\":%" PRIu64 ",", preframe_reset_ns);
            fprintf(out, "\"attachments\":%u,\"secondary_effective\":", attachments);
            if (second)
                fprintf(out, "%u", (uint32_t)second_status.effective);
            else
                fprintf(out, "null");
            fprintf(out, ",");
            write_auto(out);
            fprintf(out, ",");
            fprintf(
                out, "\"authoring_setters_ns\":%" PRIu64 ",\"vma_memory_type_bytes\":[",
                authoring_ns);
            for (uint32_t mi = 0; mi < memory.memoryTypeCount; mi++)
                fprintf(
                    out, "%s%" PRIu64, mi ? "," : "",
                    (uint64_t)physical_memory.memoryType[mi].statistics.allocationBytes);
            fprintf(out, "],");
            uint64_t resident = 0;
            if (scene->emitter)
                for (uint32_t ri = 0; ri < scene->emitter->resources.count; ri++)
                {
                    const ResourceId* resource = &scene->emitter->resources.resources[ri];
                    if (resource->kind == DVZ_FRAME_PLAN_RESOURCE_KIND_BUFFER)
                        resident += resource->byte_size;
                }
            fprintf(
                out,
                "\"created_buffers\":null,\"created_buffer_bytes\":null,\"device_allocations\":"
                "null,\"device_allocation_bytes\":null,\"allocation_probe_reason\":\"VMA imports "
                "cached Vulkan dispatch; global hooks report only calls routed through globals, "
                "not all allocation "
                "operations\",\"vma_resident_allocations\":%u,\"vma_resident_allocation_bytes\":"
                "%" PRIu64 ",\"vma_resident_blocks\":%u,\"vma_resident_block_bytes\":%" PRIu64 ",",
                physical_memory.total.statistics.allocationCount,
                (uint64_t)physical_memory.total.statistics.allocationBytes,
                physical_memory.total.statistics.blockCount,
                (uint64_t)physical_memory.total.statistics.blockBytes);
            const DvzSceneEmitTiming* timing = &figure->last_emit_timing;
            fprintf(
                out,
                "\"requested\":%u,\"effective\":%u,\"reason\":%u,\"status_flags\":%u,\"device_"
                "waits\":%" PRIu64 ",\"cpu_submit_api_ns\":%" PRIu64
                ",\"cpu_completion_wait_api_ns\":%" PRIu64 ",",
                (uint32_t)status.requested, (uint32_t)status.effective, (uint32_t)status.reason,
                status.status_flags, counts.wait_device, counts.submit_cpu_ns,
                counts.completion_cpu_ns);
            if (figure->emit_timing_enabled)
                fprintf(
                    out,
                    "\"cpu_prepare_ns\":%" PRIu64 ",\"cpu_plan_ns\":%" PRIu64
                    ",\"cpu_contract_ns\":%" PRIu64 ",\"cpu_emit_ns\":%" PRIu64
                    ",\"cpu_cleanup_ns\":%" PRIu64 ",",
                    timing->prepare_ns, timing->plan_ns, timing->contract_ns, timing->emit_ns,
                    timing->cleanup_ns);
            else
                fprintf(
                    out, "\"cpu_prepare_ns\":null,\"cpu_plan_ns\":null,\"cpu_contract_ns\":null,"
                         "\"cpu_emit_ns\":null,\"cpu_cleanup_ns\":null,\"cpu_phase_reason\":"
                         "\"direct render_once does not enable app phase instrumentation\",");
            fprintf(
                out,
                "\"global_dispatch_create_buffer_calls\":%" PRIu64
                ",\"global_dispatch_create_buffer_bytes\":%" PRIu64
                ",\"global_dispatch_allocate_memory_calls\":%" PRIu64
                ",\"global_dispatch_allocate_memory_bytes\":%" PRIu64
                ",\"gpu_copy_bytes\":%" PRIu64 ",\"typed_resource_entry_buffer_bytes\":%" PRIu64
                ",\"logical_resident_buffer_bytes\":null,\"logical_resident_reason\":\"converter "
                "kind metadata is absent for source and compute buffers; typed subtotal is not "
                "total residency\",\"host_write_bytes\":null,\"host_write_reason\":\"mapped "
                "writes not independently "
                "instrumented\",\"cpu_index_ns\":null,\"cpu_index_reason\":\"not timed "
                "separately; included in frame wall "
                "time\",\"peak_temporary_bytes\":null,\"peak_temporary_reason\":\"not "
                "instrumented\"}",
                counts.create_buffers, counts.create_buffer_bytes, counts.allocations,
                counts.allocation_bytes, counts.copy_bytes, resident);
        }
    }
    unhook();
    need(dvz_gpu_ctx_error_count(ctx) == 0, "validation diagnostics");
    fprintf(out, "],\"validation_errors\":%u}\n", dvz_gpu_ctx_error_count(ctx));
    need(fclose(out) == 0, "close output");
    if (getenv("DVZ_CALIBRATION_CAPTURE"))
    {
        uint32_t w = 0, h = 0;
        uint8_t* pixels = NULL;
        need(borrowed && view != NULL, "capture needs borrowed view");
        need(dvz_canvas_capture_rgba(dvz_view_canvas(view), &w, &h, &pixels) == DVZ_OK, "capture");
        char path_out[4096];
        snprintf(path_out, sizeof(path_out), "%s.rgba", argv[10]);
        FILE* file = fopen(path_out, "wb");
        need(file != NULL, "capture output");
        need(fwrite(pixels, 1, (size_t)w * h * 4, file) == (size_t)w * h * 4, "capture write");
        need(fclose(file) == 0, "capture close");
        dvz_free(pixels);
    }
    if (app)
        dvz_app_destroy(app);
    dvz_drp2_runtime_destroy(runtime);
    dvz_scene_destroy(scene);
    dvz_gpu_ctx_destroy(ctx);
    if (desktop_host)
        dvz_window_host_destroy(desktop_host);
    dvz_free(positions);
    dvz_free(colors);
    dvz_free(widths);
    dvz_free(lengths);
    return 0;
}
