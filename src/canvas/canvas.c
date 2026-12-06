/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Canvas public API                                                                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "canvas_internal.h"

#include <stdlib.h>
#include <string.h>
#if OS_UNIX
#include <unistd.h>
#endif

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_time_utils.h"
#include "../vklite/_images.h"
#include "datoviz/common/functions.h"
#include "datoviz/fileio/fileio.h"
#include "datoviz/video.h"
#include "datoviz/vk/enums.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/vk/queues.h"
#include "datoviz/vklite/buffers.h"
#include "datoviz/vklite/commands.h"
#include "datoviz/vklite/images.h"
#include "datoviz/vklite/rendering.h"
#include "datoviz/window/backend.h"



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_CANVAS_CONFIG_KNOWN_FLAGS DVZ_CANVAS_CONFIG_PRESENT_MODE_EXPLICIT
#define DVZ_CANVAS_LIVE_IMAGE_SINK_CONFIG_KNOWN_FLAGS 0u



static bool _canvas_config_validate(const DvzCanvasConfig* cfg)
{
    if (cfg == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(cfg, DvzCanvasConfig, DVZ_CANVAS_CONFIG_KNOWN_FLAGS))
    {
        log_error("invalid DvzCanvasConfig ABI prologue");
        return false;
    }
    if (!dvz_canvas_depth_format_valid(cfg->depth_format))
    {
        log_error("Canvas depth format must be undefined or a depth-capable Vulkan format");
        return false;
    }
    return true;
}



static bool _canvas_gpu_config_has_extension(const DvzGpuCtxConfig* config, const char* extension)
{
    ANN(config);
    ANN(extension);
    for (uint32_t i = 0; i < config->instance_extension_count; i++)
    {
        const char* existing = config->instance_extensions[i];
        if (existing != NULL && strcmp(existing, extension) == 0)
            return true;
    }
    return false;
}



bool dvz_canvas_live_image_sink_config_validate(
    const DvzCanvasLiveImageSinkConfig* cfg)
{
    if (cfg == NULL)
        return true;
    if (!DVZ_STRUCT_VALID(
            cfg, DvzCanvasLiveImageSinkConfig,
            DVZ_CANVAS_LIVE_IMAGE_SINK_CONFIG_KNOWN_FLAGS))
    {
        log_error("invalid DvzCanvasLiveImageSinkConfig ABI prologue");
        return false;
    }
    return true;
}

static DvzStreamConfig canvas_stream_config(const DvzCanvas* canvas)
{
    ANN(canvas);
    DvzStreamConfig cfg = dvz_stream_config();
    if (canvas->surface)
    {
        cfg.width = canvas->surface->extent.width;
        cfg.height = canvas->surface->extent.height;
    }
    if (canvas->cfg.color_format != VK_FORMAT_UNDEFINED)
    {
        cfg.color_format = canvas->cfg.color_format;
    }
    return cfg;
}


static VkExternalMemoryHandleTypeFlagsKHR canvas_external_memory_handle_type(void);
static void canvas_init_offscreen_frame(const DvzCanvas* canvas, DvzStreamFrame* frame);



static bool canvas_is_offscreen_mode(const DvzCanvas* canvas)
{
    ANN(canvas);
    return canvas->cfg.render_mode == DVZ_CANVAS_RENDER_MODE_OFFSCREEN;
}



bool dvz_canvas_depth_format_valid(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_UNDEFINED:
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}



VkImageAspectFlags dvz_canvas_depth_aspect(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
        return VK_IMAGE_ASPECT_DEPTH_BIT;
    default:
        return 0;
    }
}



VkImageLayout dvz_canvas_depth_layout(VkFormat format)
{
    VkImageAspectFlags aspect = dvz_canvas_depth_aspect(format);
    if ((aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0)
        return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    if ((aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0)
        return VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    return VK_IMAGE_LAYOUT_UNDEFINED;
}



void dvz_canvas_depth_destroy(
    DvzImages** images, DvzImageViews** views, VkImage* image, VkImageView* view)
{
    if (views != NULL && *views != NULL)
    {
        dvz_image_views_destroy(*views);
        dvz_image_views_free(*views);
        *views = NULL;
    }
    if (images != NULL && *images != NULL)
    {
        dvz_images_destroy(*images);
        dvz_images_free(*images);
        *images = NULL;
    }
    if (image != NULL)
        *image = VK_NULL_HANDLE;
    if (view != NULL)
        *view = VK_NULL_HANDLE;
}



int dvz_canvas_depth_create(
    DvzCanvas* canvas, VkExtent2D extent, DvzImages** images, DvzImageViews** views,
    VkImage* image, VkImageView* view)
{
    ANN(canvas);
    ANN(images);
    ANN(views);
    ANN(image);
    ANN(view);
    *images = NULL;
    *views = NULL;
    *image = VK_NULL_HANDLE;
    *view = VK_NULL_HANDLE;
    VkFormat format = canvas->cfg.depth_format;
    if (format == VK_FORMAT_UNDEFINED)
        return 0;
    if (
        !dvz_canvas_depth_format_valid(format) || extent.width == 0 || extent.height == 0 ||
        canvas->allocator == NULL)
    {
        log_error("invalid Canvas depth attachment request");
        return -1;
    }

    *images = dvz_images_create_wrapper();
    *views = dvz_image_views_create_wrapper();
    ANN(*images);
    ANN(*views);
    dvz_images(canvas->device, canvas->allocator, VK_IMAGE_TYPE_2D, 1, *images);
    dvz_images_format(*images, format);
    dvz_images_size(*images, extent.width, extent.height, 1);
    dvz_images_usage(*images, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
    _dvz_images_external(*images, dvz_allocator_external(canvas->allocator));
    if (dvz_images_create(*images) != 0)
    {
        log_error("failed to create Canvas depth image");
        dvz_canvas_depth_destroy(images, views, image, view);
        return -1;
    }
    *image = dvz_image_handle(*images, 0);
    dvz_image_views(*images, *views);
    dvz_image_views_aspect(*views, dvz_canvas_depth_aspect(format));
    if (dvz_image_views_create(*views) != 0)
    {
        log_error("failed to create Canvas depth image view");
        dvz_canvas_depth_destroy(images, views, image, view);
        return -1;
    }
    *view = dvz_image_views_handle(*views, 0);
    if (*image == VK_NULL_HANDLE || *view == VK_NULL_HANDLE)
    {
        log_error("Canvas depth attachment returned null Vulkan handles");
        dvz_canvas_depth_destroy(images, views, image, view);
        return -1;
    }
    return 0;
}



/**
 * Return whether video capture currently requires external-handle synchronization.
 *
 * @param canvas canvas instance
 * @return true when effective video capture mode is external, false otherwise
 */
static bool canvas_uses_external_video_capture(const DvzCanvas* canvas)
{
    ANN(canvas);
    if (!canvas->video_sink_enabled)
    {
        return false;
    }
    if (canvas->video_capture_mode == DVZ_VIDEO_CAPTURE_EXTERNAL)
    {
        return true;
    }
    return canvas->video_capture_mode == DVZ_VIDEO_CAPTURE_AUTO;
}



static const char* canvas_offscreen_state_name(DvzCanvasOffscreenRuntimeState state)
{
    switch (state)
    {
    case DVZ_CANVAS_OFFSCREEN_STATE_UNINITIALIZED:
        return "UNINITIALIZED";
    case DVZ_CANVAS_OFFSCREEN_STATE_READY:
        return "READY";
    case DVZ_CANVAS_OFFSCREEN_STATE_DRAW_PENDING:
        return "DRAW_PENDING";
    case DVZ_CANVAS_OFFSCREEN_STATE_OUTPUT_PENDING:
        return "OUTPUT_PENDING";
    case DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST:
        return "FATAL_DEVICE_LOST";
    default:
        return "UNKNOWN";
    }
}



static void canvas_offscreen_transition(
    DvzCanvas* canvas, DvzCanvasOffscreenRuntimeState state, const char* reason)
{
    ANN(canvas);
    if (canvas->offscreen_runtime_state == state)
    {
        return;
    }
    log_debug(
        "canvas offscreen state %s -> %s (%s)",
        canvas_offscreen_state_name(canvas->offscreen_runtime_state),
        canvas_offscreen_state_name(state), reason ? reason : "no reason");
    canvas->offscreen_runtime_state = state;
}



static VkPipelineStageFlags2 canvas_stage_for_layout(VkImageLayout layout)
{
    switch (layout)
    {
    case VK_IMAGE_LAYOUT_UNDEFINED:
        return VK_PIPELINE_STAGE_2_NONE;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        return VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        return VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
               VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        return VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        return VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        return VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    case VK_IMAGE_LAYOUT_GENERAL:
        return VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    default:
        return VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }
}



static VkAccessFlags2 canvas_access_for_layout(VkImageLayout layout)
{
    switch (layout)
    {
    case VK_IMAGE_LAYOUT_UNDEFINED:
        return 0;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        return VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL:
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        return VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
               VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
        return VK_ACCESS_2_TRANSFER_READ_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
        return VK_ACCESS_2_TRANSFER_WRITE_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        return VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    case VK_IMAGE_LAYOUT_GENERAL:
        return VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    default:
        return 0;
    }
}



static void canvas_cmd_transition_image_aspect(
    DvzCanvas* canvas, VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
    VkImageLayout new_layout, VkImageAspectFlags aspect)
{
    ANN(canvas);
    if (cmd == VK_NULL_HANDLE || image == VK_NULL_HANDLE || old_layout == new_layout)
    {
        return;
    }

    DvzCommands* cmds = dvz_commands_create_wrapper();
    ANN(cmds);
    dvz_commands_wrap(canvas->device, cmd, cmds);
    DvzBarriers barriers = {0};
    dvz_barriers(&barriers);
    DvzBarrierImage* bimg = dvz_barriers_image(&barriers, image);
    dvz_barrier_image_stage(
        bimg, canvas_stage_for_layout(old_layout), canvas_stage_for_layout(new_layout));
    dvz_barrier_image_access(
        bimg, canvas_access_for_layout(old_layout), canvas_access_for_layout(new_layout));
    dvz_barrier_image_layout(bimg, old_layout, new_layout);
    dvz_barrier_image_aspect(bimg, aspect);
    dvz_cmd_barriers(cmds, &barriers);
    dvz_commands_free(cmds);
}



static void canvas_cmd_transition_image(
    DvzCanvas* canvas, VkCommandBuffer cmd, VkImage image, VkImageLayout old_layout,
    VkImageLayout new_layout)
{
    canvas_cmd_transition_image_aspect(
        canvas, cmd, image, old_layout, new_layout, VK_IMAGE_ASPECT_COLOR_BIT);
}



/**
 * Clear a render target that the canvas has just created, before any renderer sees it.
 *
 * Vulkan leaves the contents of a fresh image undefined, so a draw callback that records no
 * rendering, or one that loads instead of clearing, would otherwise read whatever the driver left
 * behind: black on some implementations, magenta on others, arbitrary data in principle. Clearing
 * once here makes every canvas-owned target start from a defined state on every platform, at the
 * cost of one empty rendering pass per image creation or resize. Per-frame contents remain entirely
 * governed by the renderer's own load operation.
 *
 * The color image must already be in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, and the depth image,
 * when present, in its expected depth layout.
 *
 * @param canvas the canvas owning the target
 * @param cmd recording command buffer
 * @param view color image view to clear
 * @param extent target size
 * @param depth_view optional depth image view to clear, or VK_NULL_HANDLE
 * @param depth_format depth format, or VK_FORMAT_UNDEFINED when there is no depth attachment
 */
void dvz_canvas_cmd_clear_new_target(
    DvzCanvas* canvas, VkCommandBuffer cmd, VkImageView view, VkExtent2D extent,
    VkImageView depth_view, VkFormat depth_format)
{
    ANN(canvas);
    if (cmd == VK_NULL_HANDLE || view == VK_NULL_HANDLE || extent.width == 0 || extent.height == 0)
    {
        return;
    }

    DvzCommands* cmds = dvz_commands_create_wrapper();
    ANN(cmds);
    dvz_commands_wrap(canvas->device, cmd, cmds);

    DvzRendering* rendering = dvz_rendering_create_wrapper();
    ANN(rendering);
    VkClearValue clear = {.color.float32 = {0.0f, 0.0f, 0.0f, 1.0f}};
    dvz_cmd_rendering_default(cmds, view, extent.width, extent.height, clear, rendering);
    if (depth_view != VK_NULL_HANDLE && depth_format != VK_FORMAT_UNDEFINED)
    {
        DvzAttachment* depth = dvz_rendering_depth(rendering);
        dvz_attachment_image(depth, depth_view, dvz_canvas_depth_layout(depth_format));
        dvz_attachment_ops(depth, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE);
        dvz_attachment_clear(depth, (VkClearValue){.depthStencil = {1.0f, 0}});
    }
    dvz_cmd_rendering_begin(cmds, rendering);
    dvz_cmd_rendering_end(cmds);

    dvz_rendering_free(rendering);
    dvz_commands_free(cmds);
    log_trace("cleared new canvas render target %ux%u", extent.width, extent.height);
}



/**
 * Save the active canvas resource aliases into their owned presentation slot.
 *
 * @param canvas source canvas
 */
static void canvas_presentation_store(DvzCanvas* canvas)
{
    ANN(canvas);
    DvzCanvasOffscreenResources* resources =
        &canvas->presentation_slots[canvas->presentation_active_slot].resources;
#define CANVAS_STORE(field) resources->field = canvas->offscreen_##field
    CANVAS_STORE(image);
    CANVAS_STORE(view);
    CANVAS_STORE(alloc);
    CANVAS_STORE(images);
    CANVAS_STORE(views);
    CANVAS_STORE(depth_images);
    CANVAS_STORE(depth_views);
    CANVAS_STORE(depth_image);
    CANVAS_STORE(depth_view);
    CANVAS_STORE(depth_layout);
    CANVAS_STORE(layout);
    CANVAS_STORE(command_buffer);
    CANVAS_STORE(extent);
    CANVAS_STORE(format);
    CANVAS_STORE(resource_generation);
    CANVAS_STORE(memory_fd);
    CANVAS_STORE(ready);
#undef CANVAS_STORE
}



/**
 * Select one owned presentation resource set through the existing canvas recording aliases.
 *
 * @param canvas source canvas
 * @param slot index of the resource set
 */
static void canvas_presentation_load(DvzCanvas* canvas, uint32_t slot)
{
    ANN(canvas);
    ASSERT(slot < DVZ_CANVAS_PRESENTATION_SLOT_COUNT);
    const DvzCanvasOffscreenResources* resources = &canvas->presentation_slots[slot].resources;
#define CANVAS_LOAD(field) canvas->offscreen_##field = resources->field
    CANVAS_LOAD(image);
    CANVAS_LOAD(view);
    CANVAS_LOAD(alloc);
    CANVAS_LOAD(images);
    CANVAS_LOAD(views);
    CANVAS_LOAD(depth_images);
    CANVAS_LOAD(depth_views);
    CANVAS_LOAD(depth_image);
    CANVAS_LOAD(depth_view);
    CANVAS_LOAD(depth_layout);
    CANVAS_LOAD(layout);
    CANVAS_LOAD(command_buffer);
    CANVAS_LOAD(extent);
    CANVAS_LOAD(format);
    CANVAS_LOAD(resource_generation);
    CANVAS_LOAD(memory_fd);
    CANVAS_LOAD(ready);
#undef CANVAS_LOAD
    canvas->presentation_active_slot = slot;
}



/**
 * Drain earlier MAIN work after abandoning an unsent frame that replaced shared runtime resources.
 *
 * The unsent frame's own timeline cannot prove completion of earlier owners of those resources.
 * This error-only drain must succeed before its command buffer can be reset, freed, or retired.
 * A failed drain remains pending so later admission or teardown can retry it safely.
 *
 * @param canvas offscreen canvas requiring recovery, or a canvas with no pending recovery
 * @return zero when recovery is complete, negative on a failed queue wait
 */
static int canvas_offscreen_recover_submission(DvzCanvas* canvas)
{
    ANN(canvas);
    if (!canvas->offscreen_recovery_pending)
        return 0;
    if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;
    VkResult result = VK_SUCCESS;
    if (canvas->test_force_offscreen_recovery_status_set)
    {
        result = (VkResult)canvas->test_force_offscreen_recovery_status;
        canvas->test_force_offscreen_recovery_status_set = false;
    }
    else
        result = vkQueueWaitIdle(canvas->offscreen_queue);
    if (result == VK_SUCCESS)
    {
        canvas->offscreen_recovery_pending = false;
        return 0;
    }
    if (result == VK_ERROR_DEVICE_LOST)
        canvas_offscreen_transition(
            canvas, DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST, "recovery device lost");
    log_error("offscreen abandoned-frame recovery failed (%d)", result);
    return -1;
}



static void canvas_offscreen_destroy_resources(DvzCanvas* canvas)
{
    if (!canvas)
    {
        return;
    }
    if (canvas_offscreen_recover_submission(canvas) < 0 &&
        canvas->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return;
    // Pool callers have already observed both source and host completion for this exact slot.
    if (!canvas->presentation_enabled)
        dvz_device_wait(canvas->device);
    _dvz_canvas_notify_commands_completed(canvas, canvas->offscreen_command_buffer);
    dvz_canvas_depth_destroy(
        &canvas->offscreen_depth_images, &canvas->offscreen_depth_views,
        &canvas->offscreen_depth_image, &canvas->offscreen_depth_view);
    if (canvas->offscreen_views != NULL)
    {
        dvz_image_views_destroy(canvas->offscreen_views);
        dvz_image_views_free(canvas->offscreen_views);
        canvas->offscreen_views = NULL;
    }
    if (canvas->offscreen_images != NULL)
    {
        dvz_images_free(canvas->offscreen_images);
        canvas->offscreen_images = NULL;
    }
    if (canvas->offscreen_image != VK_NULL_HANDLE)
    {
        if (canvas->allocator != NULL && canvas->offscreen_alloc != NULL)
        {
            dvz_allocator_destroy_image(
                canvas->allocator, canvas->offscreen_alloc, canvas->offscreen_image);
            dvz_allocation_free(canvas->offscreen_alloc);
            canvas->offscreen_alloc = NULL;
        }
        canvas->offscreen_image = VK_NULL_HANDLE;
    }
    if (canvas->offscreen_command_buffer != VK_NULL_HANDLE)
    {
        dvz_command_buffer_free(canvas->device, canvas->offscreen_queue_family, canvas->offscreen_command_buffer);
        canvas->offscreen_command_buffer = VK_NULL_HANDLE;
    }
    if (canvas->offscreen_memory_fd != DVZ_EXTERNAL_HANDLE_INVALID)
    {
        dvz_external_handle_close(canvas->offscreen_memory_fd);
        canvas->offscreen_memory_fd = DVZ_EXTERNAL_HANDLE_INVALID;
    }
    canvas->offscreen_view = VK_NULL_HANDLE;
    canvas->offscreen_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    canvas->offscreen_depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    canvas->offscreen_extent = (VkExtent2D){0, 0};
    canvas->offscreen_format = VK_FORMAT_UNDEFINED;
    canvas->offscreen_ready = false;
    canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_UNINITIALIZED, "resources destroyed");
}



/**
 * Destroy the previous offscreen resource generation after a replacement frame is published.
 *
 * @param canvas canvas owning the retired resources
 */
static void canvas_offscreen_destroy_retired_resources(DvzCanvas* canvas)
{
    if (canvas == NULL || canvas->retired_offscreen_image == VK_NULL_HANDLE)
        return;
    if (canvas_offscreen_recover_submission(canvas) < 0 &&
        canvas->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return;

    dvz_device_wait(canvas->device);
    if (canvas->retired_offscreen_views != NULL)
    {
        dvz_image_views_destroy(canvas->retired_offscreen_views);
        dvz_image_views_free(canvas->retired_offscreen_views);
        canvas->retired_offscreen_views = NULL;
    }
    dvz_canvas_depth_destroy(
        &canvas->retired_offscreen_depth_images, &canvas->retired_offscreen_depth_views,
        &canvas->retired_offscreen_depth_image, &canvas->retired_offscreen_depth_view);
    if (canvas->retired_offscreen_images != NULL)
    {
        dvz_images_free(canvas->retired_offscreen_images);
        canvas->retired_offscreen_images = NULL;
    }
    if (canvas->allocator != NULL && canvas->retired_offscreen_alloc != NULL)
    {
        dvz_allocator_destroy_image(
            canvas->allocator, canvas->retired_offscreen_alloc, canvas->retired_offscreen_image);
        dvz_allocation_free(canvas->retired_offscreen_alloc);
        canvas->retired_offscreen_alloc = NULL;
    }
    canvas->retired_offscreen_image = VK_NULL_HANDLE;
    canvas->retired_offscreen_view = VK_NULL_HANDLE;
    if (canvas->retired_offscreen_memory_fd != DVZ_EXTERNAL_HANDLE_INVALID)
    {
        dvz_external_handle_close(canvas->retired_offscreen_memory_fd);
        canvas->retired_offscreen_memory_fd = DVZ_EXTERNAL_HANDLE_INVALID;
    }
}



/**
 * Move the current offscreen resources into the retired slot during a resize/recreate.
 *
 * The live-image consumer may still hold a descriptor for the previous generation until the next
 * valid live-image callback, so resources are retained across the replacement frame publication.
 *
 * @param canvas canvas owning the active offscreen resources
 */
static void canvas_offscreen_retire_resources(DvzCanvas* canvas)
{
    if (!canvas || !canvas->offscreen_ready)
        return;

    canvas_offscreen_destroy_retired_resources(canvas);
    canvas->retired_offscreen_image = canvas->offscreen_image;
    canvas->retired_offscreen_view = canvas->offscreen_view;
    canvas->retired_offscreen_alloc = canvas->offscreen_alloc;
    canvas->retired_offscreen_images = canvas->offscreen_images;
    canvas->retired_offscreen_views = canvas->offscreen_views;
    canvas->retired_offscreen_depth_images = canvas->offscreen_depth_images;
    canvas->retired_offscreen_depth_views = canvas->offscreen_depth_views;
    canvas->retired_offscreen_depth_image = canvas->offscreen_depth_image;
    canvas->retired_offscreen_depth_view = canvas->offscreen_depth_view;
    canvas->retired_offscreen_memory_fd = canvas->offscreen_memory_fd;

    canvas->offscreen_image = VK_NULL_HANDLE;
    canvas->offscreen_view = VK_NULL_HANDLE;
    canvas->offscreen_alloc = NULL;
    canvas->offscreen_images = NULL;
    canvas->offscreen_views = NULL;
    canvas->offscreen_depth_images = NULL;
    canvas->offscreen_depth_views = NULL;
    canvas->offscreen_depth_image = VK_NULL_HANDLE;
    canvas->offscreen_depth_view = VK_NULL_HANDLE;
    canvas->offscreen_memory_fd = -1;
    canvas->offscreen_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    canvas->offscreen_depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    canvas->offscreen_extent = (VkExtent2D){0, 0};
    canvas->offscreen_format = VK_FORMAT_UNDEFINED;
    canvas->offscreen_ready = false;
    canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_UNINITIALIZED, "resources retired");
}



static int canvas_offscreen_create_resources(DvzCanvas* canvas, VkExtent2D extent, VkFormat format)
{
    ANN(canvas);
    if (extent.width == 0 || extent.height == 0)
    {
        log_error("offscreen canvas requires non-zero extent");
        return -1;
    }

    DvzQueue* queue_ref = dvz_device_queue(canvas->device, DVZ_QUEUE_MAIN);
    ANN(queue_ref);
    canvas->offscreen_queue_family = dvz_queue_family(queue_ref);
    canvas->offscreen_queue = dvz_queue_handle(queue_ref);
    /* Keep the command buffer across image generations so frame-local runtime IDs stay stable. */
    if (canvas->offscreen_command_buffer == VK_NULL_HANDLE)
        canvas->offscreen_command_buffer =
            dvz_command_buffer_alloc(canvas->device, canvas->offscreen_queue_family);
    if (canvas->offscreen_command_buffer == VK_NULL_HANDLE)
    {
        log_error("failed to allocate offscreen canvas command buffer");
        return -1;
    }

    VkExternalMemoryImageCreateInfoKHR external_info = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO_KHR};
    VkImageCreateInfo img_info = {
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType = VK_IMAGE_TYPE_2D,
        .format = format,
        .extent = {.width = extent.width, .height = extent.height, .depth = 1},
        .mipLevels = 1,
        .arrayLayers = 1,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                 VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        .pNext = NULL,
    };
    bool use_external = canvas->allocator != NULL && dvz_allocator_external(canvas->allocator) != 0;
    if (use_external)
    {
        external_info.handleTypes = dvz_allocator_external(canvas->allocator);
        img_info.pNext = &external_info;
    }

    canvas->offscreen_alloc = dvz_allocation_create();
    ANN(canvas->offscreen_alloc);
    DvzAllocationFlags alloc_flags = use_external ? DVZ_ALLOC_DEDICATED_MEMORY : 0;
    if (dvz_allocator_image(
            canvas->allocator, &img_info, alloc_flags, canvas->offscreen_alloc,
            &canvas->offscreen_image) != 0)
    {
        dvz_allocation_free(canvas->offscreen_alloc);
        canvas->offscreen_alloc = NULL;
        log_error("failed to allocate offscreen canvas image");
        return -1;
    }

    if (canvas->offscreen_images == NULL)
    {
        canvas->offscreen_images = dvz_images_create_wrapper();
        ANN(canvas->offscreen_images);
    }
    if (canvas->offscreen_views == NULL)
    {
        canvas->offscreen_views = dvz_image_views_create_wrapper();
        ANN(canvas->offscreen_views);
    }
    dvz_images_wrap(
        canvas->device, canvas->allocator, VK_IMAGE_TYPE_2D, canvas->offscreen_image,
        canvas->offscreen_images);
    dvz_images_format(canvas->offscreen_images, format);
    dvz_image_views(canvas->offscreen_images, canvas->offscreen_views);
    dvz_image_views_create(canvas->offscreen_views);
    canvas->offscreen_view = dvz_image_views_handle(canvas->offscreen_views, 0);
    if (canvas->offscreen_view == VK_NULL_HANDLE)
    {
        log_error("failed to create offscreen canvas image view");
        canvas_offscreen_destroy_resources(canvas);
        return -1;
    }
    if (
        dvz_canvas_depth_create(
            canvas, extent, &canvas->offscreen_depth_images, &canvas->offscreen_depth_views,
            &canvas->offscreen_depth_image, &canvas->offscreen_depth_view) != 0)
    {
        canvas_offscreen_destroy_resources(canvas);
        return -1;
    }

    canvas->offscreen_memory_fd = -1;
    if (use_external && dvz_allocator_export(
                            canvas->allocator, canvas->offscreen_alloc,
                            &canvas->offscreen_memory_fd) != 0)
    {
        log_warn("failed to export offscreen canvas image memory handle");
        canvas->offscreen_memory_fd = -1;
    }

    canvas->offscreen_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    canvas->offscreen_depth_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    canvas->offscreen_extent = extent;
    canvas->offscreen_format = format;
    if (canvas->presentation_enabled)
        canvas->offscreen_resource_generation = ++canvas->presentation_resource_generation;
    else
        canvas->offscreen_resource_generation++;
    if (canvas->offscreen_resource_generation == 0)
        canvas->offscreen_resource_generation = 1;
    canvas->offscreen_ready = true;
    return 0;
}



/**
 * Observe committed framebuffer-size changes separately from resource and submission generations.
 *
 * Intermediate requests observed by the owner invalidate earlier work even when a later request
 * returns to the same extent. Unobserved requests can coalesce before any source work is admitted.
 *
 * @param canvas pool-enabled source canvas
 * @return zero on success, negative when the request generation cannot advance
 */
static int canvas_presentation_observe_request(DvzCanvas* canvas)
{
    ANN(canvas);
    dvz_canvas_window_surface_refresh(canvas);
    const VkExtent2D extent = canvas->surface != NULL ? canvas->surface->extent : (VkExtent2D){0};
    if (canvas->presentation_request_generation != 0 &&
        extent.width == canvas->presentation_requested_extent.width &&
        extent.height == canvas->presentation_requested_extent.height)
        return 0;
    if (canvas->presentation_request_generation == UINT64_MAX)
    {
        log_error("canvas presentation request generation exhausted");
        return -1;
    }
    canvas->presentation_requested_extent = extent;
    canvas->presentation_request_generation++;
    return 0;
}



static int canvas_offscreen_prepare_frame(DvzCanvas* canvas, DvzStreamFrame* frame)
{
    ANN(canvas);
    ANN(frame);
    if (canvas_offscreen_recover_submission(canvas) < 0)
        return -1;
    if (canvas->presentation_enabled && !canvas->presentation_admitted)
    {
        int admission = _dvz_canvas_presentation_try_admit(canvas);
        if (admission != 1)
            return -1;
    }
    if (canvas->presentation_enabled)
    {
        if (canvas_presentation_observe_request(canvas) < 0)
            return -1;
        canvas->presentation_recorded_request_generation = canvas->presentation_request_generation;
    }
    VkExtent2D extent = canvas->surface ? canvas->surface->extent : (VkExtent2D){0, 0};
    VkFormat format =
        canvas->cfg.color_format != VK_FORMAT_UNDEFINED ? canvas->cfg.color_format : DVZ_DEFAULT_COLOR_FORMAT;
    bool resource_recreated =
        !canvas->offscreen_ready || canvas->offscreen_extent.width != extent.width ||
        canvas->offscreen_extent.height != extent.height || canvas->offscreen_format != format;
    /* The non-presentation path reuses one stable command buffer across resizes: prove the
     * previous submission completed before retiring its images or resetting that buffer. Pool
     * slots were already proven complete by admission, so presentation never blocks here. */
    if (!canvas->presentation_enabled && canvas->timeline_ready && canvas->timeline_value > 0 &&
        _dvz_canvas_wait_offscreen_frame(canvas) < 0)
        return -1;
    if (resource_recreated)
    {
        if (canvas->presentation_enabled)
        {
            canvas_offscreen_destroy_resources(canvas);
            canvas->presentation_slots[canvas->presentation_active_slot].source_value = 0;
            canvas_presentation_store(canvas);
        }
        else
            canvas_offscreen_retire_resources(canvas);
        if (canvas_offscreen_create_resources(canvas, extent, format) != 0)
        {
            if (canvas->presentation_enabled)
                canvas_presentation_store(canvas);
            return -1;
        }
    }
    if (!canvas->presentation_enabled)
        _dvz_canvas_notify_commands_completed(canvas, canvas->offscreen_command_buffer);

    DvzCommands* cmds = dvz_commands_create_wrapper();
    ANN(cmds);
    dvz_commands_wrap(canvas->device, canvas->offscreen_command_buffer, cmds);
    dvz_cmd_reset(cmds);
    dvz_cmd_begin(cmds);
    // An UNDEFINED layout means this image has not been used since it was created or recreated, so
    // its contents are undefined until the canvas defines them below.
    bool target_is_new = canvas->offscreen_layout == VK_IMAGE_LAYOUT_UNDEFINED;
    canvas_cmd_transition_image(
        canvas, canvas->offscreen_command_buffer, canvas->offscreen_image, canvas->offscreen_layout,
        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    canvas->offscreen_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (canvas->offscreen_depth_image != VK_NULL_HANDLE)
    {
        canvas_cmd_transition_image_aspect(
            canvas, canvas->offscreen_command_buffer, canvas->offscreen_depth_image,
            canvas->offscreen_depth_layout, dvz_canvas_depth_layout(canvas->cfg.depth_format),
            dvz_canvas_depth_aspect(canvas->cfg.depth_format));
        canvas->offscreen_depth_layout = dvz_canvas_depth_layout(canvas->cfg.depth_format);
    }
    if (target_is_new)
    {
        dvz_canvas_cmd_clear_new_target(
            canvas, canvas->offscreen_command_buffer, canvas->offscreen_view,
            canvas->offscreen_extent, canvas->offscreen_depth_view, canvas->cfg.depth_format);
    }

    canvas_init_offscreen_frame(canvas, frame);
    frame->image = canvas->offscreen_image;
    frame->image_view = canvas->offscreen_view;
    frame->command_buffer = canvas->offscreen_command_buffer;
    frame->extent = canvas->offscreen_extent;
    frame->color_format = canvas->offscreen_format;
    frame->image_layout = canvas->offscreen_layout;
    frame->depth_image = canvas->offscreen_depth_image;
    frame->depth_view = canvas->offscreen_depth_view;
    frame->depth_format = canvas->cfg.depth_format;
    frame->depth_layout = canvas->offscreen_depth_layout;
    frame->usage = DVZ_STREAM_FRAME_USAGE_RENDER_TARGET | DVZ_STREAM_FRAME_USAGE_COPY_SRC |
                   DVZ_STREAM_FRAME_USAGE_COPY_DST;
    frame->command_buffer_recording = true;
    frame->image_borrowed = true;
    frame->image_view_borrowed = true;
    frame->command_buffer_borrowed = true;
    frame->depth_image_borrowed = frame->depth_image != VK_NULL_HANDLE;
    frame->depth_view_borrowed = frame->depth_view != VK_NULL_HANDLE;
    frame->resource_generation = canvas->offscreen_resource_generation;
    frame->image_valid = frame->image != VK_NULL_HANDLE && frame->image_view != VK_NULL_HANDLE &&
                         frame->extent.width > 0 && frame->extent.height > 0;
    frame->depth_valid =
        frame->depth_format != VK_FORMAT_UNDEFINED && frame->depth_image != VK_NULL_HANDLE &&
        frame->depth_view != VK_NULL_HANDLE &&
        frame->depth_layout == dvz_canvas_depth_layout(frame->depth_format);
    frame->memory =
        canvas->offscreen_alloc != NULL ? dvz_allocation_memory(canvas->offscreen_alloc)
                                        : VK_NULL_HANDLE;
    frame->memory_size =
        canvas->offscreen_alloc != NULL ? dvz_allocation_size(canvas->offscreen_alloc) : 0;
    frame->memory_fd = canvas->offscreen_memory_fd;
    frame->handles_dirty = resource_recreated ||
        (canvas->presentation_enabled &&
         canvas->stream_resource_generation != canvas->offscreen_resource_generation);
    if (canvas->presentation_enabled)
        canvas_presentation_store(canvas);
    dvz_commands_free(cmds);
    return 0;
}

/**
 * Query export support for a timeline semaphore, independently of extension availability.
 *
 * @param physical_device Vulkan physical device.
 * @param handle_type Requested external handle type.
 * @return Whether the requested timeline handle can be exported.
 */
bool _dvz_canvas_timeline_export_supported(
    VkPhysicalDevice physical_device, VkExternalSemaphoreHandleTypeFlags handle_type)
{
    if (handle_type == 0)
    {
        return false;
    }
    VkSemaphoreTypeCreateInfo timeline = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
    };
    VkPhysicalDeviceExternalSemaphoreInfo info = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,
        .pNext = &timeline,
        .handleType = (VkExternalSemaphoreHandleTypeFlagBits)handle_type,
    };
    VkExternalSemaphoreProperties properties = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES,
    };
    vkGetPhysicalDeviceExternalSemaphoreProperties(physical_device, &info, &properties);
    return (properties.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT) &&
           (properties.compatibleHandleTypes & handle_type) == handle_type;
}



/**
 * Read a canvas timeline with checked errors, without waiting for pending work.
 *
 * @param canvas canvas owning the timeline
 * @param value completed timeline value
 * @return zero on success, negative on invalid state or Vulkan failure
 */
static int canvas_presentation_query(DvzCanvas* canvas, uint64_t* value)
{
    ANN(canvas);
    ANN(value);
    if (!canvas->timeline_ready || canvas->timeline_semaphore == NULL)
        return -1;
    VkResult result = vkGetSemaphoreCounterValue(
        dvz_device_handle(canvas->device), dvz_semaphore_handle(canvas->timeline_semaphore), value);
    if (result != VK_SUCCESS)
    {
        if (result == VK_ERROR_DEVICE_LOST)
            canvas_offscreen_transition(
                canvas, DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST, "presentation device lost");
        log_error("canvas presentation completion query failed (%d)", result);
        return -1;
    }
    return 0;
}



/**
 * Wait for an exact submitted canvas timeline token during retirement or teardown.
 *
 * @param canvas canvas owning the token
 * @param value submitted timeline value, or zero for no outstanding work
 * @return zero on success, negative on Vulkan failure
 */
static int canvas_presentation_wait(DvzCanvas* canvas, uint64_t value)
{
    ANN(canvas);
    if (value == 0)
        return 0;
    VkSemaphore semaphore = dvz_semaphore_handle(canvas->timeline_semaphore);
    VkSemaphoreWaitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1,
        .pSemaphores = &semaphore,
        .pValues = &value,
    };
    VkResult result = vkWaitSemaphores(dvz_device_handle(canvas->device), &wait, UINT64_MAX);
    if (result != VK_SUCCESS)
    {
        if (result == VK_ERROR_DEVICE_LOST)
            canvas_offscreen_transition(
                canvas, DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST, "retirement device lost");
        log_error("canvas presentation retirement wait failed (%d)", result);
        return -1;
    }
    return 0;
}



/**
 * Enable a bounded presentation pool before submission, or drain and release an existing pool.
 *
 * @param canvas offscreen source canvas
 * @param enabled whether to enable nonblocking presentation
 * @return zero on success, negative on invalid configuration or completion failure
 */
int _dvz_canvas_presentation_configure(DvzCanvas* canvas, bool enabled)
{
    ANN(canvas);
    if (canvas->presentation_enabled == enabled)
        return 0;
    if (!canvas_is_offscreen_mode(canvas))
        return -1;
    if (enabled)
    {
        if (canvas->timeline_value != 0 || canvas->video_sink_enabled)
        {
            log_error("presentation pool must be enabled before source submission without video");
            return -1;
        }
        canvas->presentation_active_slot = 0;
        canvas->presentation_display_slot = UINT32_MAX;
        canvas->presentation_resource_generation = canvas->offscreen_resource_generation;
        for (uint32_t i = 0; i < DVZ_CANVAS_PRESENTATION_SLOT_COUNT; i++)
            canvas->presentation_slots[i].resources.memory_fd = DVZ_EXTERNAL_HANDLE_INVALID;
        canvas_presentation_store(canvas);
        canvas->presentation_enabled = true;
        return canvas_presentation_observe_request(canvas);
    }
    if (canvas_offscreen_recover_submission(canvas) < 0 &&
        canvas->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;
    canvas_presentation_store(canvas);
    if (canvas_presentation_wait(canvas, canvas->timeline_value) < 0 &&
        canvas->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;
    for (uint32_t i = 0; i < DVZ_CANVAS_PRESENTATION_SLOT_COUNT; i++)
    {
        DvzCanvasPresentationSlot* slot = &canvas->presentation_slots[i];
        if (slot->host != NULL && canvas_presentation_wait(slot->host, slot->host_value) < 0)
        {
            if (slot->host->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
                return -1;
        }
    }
    for (uint32_t i = 0; i < DVZ_CANVAS_PRESENTATION_SLOT_COUNT; i++)
    {
        canvas_presentation_load(canvas, i);
        canvas_offscreen_destroy_resources(canvas);
        dvz_memset(&canvas->presentation_slots[i], sizeof(canvas->presentation_slots[i]), 0,
                   sizeof(canvas->presentation_slots[i]));
        canvas->presentation_slots[i].resources.memory_fd = DVZ_EXTERNAL_HANDLE_INVALID;
    }
    canvas->presentation_enabled = false;
    canvas->presentation_admitted = false;
    canvas->presentation_display_slot = UINT32_MAX;
    canvas_presentation_load(canvas, 0);
    canvas->offscreen_resource_generation = canvas->presentation_resource_generation;
    return 0;
}



/**
 * Admit one source frame only when a non-displayed slot has completed source and host use.
 *
 * @param canvas pool-enabled source canvas
 * @return one when admitted, zero when all slots remain in use, negative on error
 */
int _dvz_canvas_presentation_try_admit(DvzCanvas* canvas)
{
    ANN(canvas);
    if (!canvas->presentation_enabled ||
        canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;
    if (canvas_offscreen_recover_submission(canvas) < 0)
        return -1;
    if (canvas_presentation_observe_request(canvas) < 0)
        return -1;
    if (canvas->presentation_admitted)
        return 1;
    uint64_t completed = 0;
    if (canvas_presentation_query(canvas, &completed) < 0)
        return -1;
    canvas_presentation_store(canvas);
    for (uint32_t offset = 1; offset <= DVZ_CANVAS_PRESENTATION_SLOT_COUNT; offset++)
    {
        uint32_t index = (canvas->presentation_active_slot + offset) %
                         DVZ_CANVAS_PRESENTATION_SLOT_COUNT;
        DvzCanvasPresentationSlot* slot = &canvas->presentation_slots[index];
        if (index == canvas->presentation_display_slot || slot->source_value > completed)
            continue;
        if (slot->host != NULL && slot->host_value > 0)
        {
            uint64_t host_completed = 0;
            if (canvas_presentation_query(slot->host, &host_completed) < 0)
                return -1;
            if (slot->host_value > host_completed)
                continue;
        }
        slot->host = NULL;
        slot->host_value = 0;
        slot->publishable = false;
        _dvz_canvas_notify_commands_completed(canvas, slot->resources.command_buffer);
        canvas_presentation_load(canvas, index);
        canvas->presentation_admitted = true;
        canvas->presentation_admission_value = canvas->timeline_value;
        return 1;
    }
    return 0;
}



/**
 * Return the completed command buffer selected for reuse, before recording or resize replaces it.
 *
 * @param canvas pool-enabled source canvas with an admitted slot
 * @return borrowed completed command buffer, or NULL when the slot has no resources yet
 */
VkCommandBuffer _dvz_canvas_presentation_admitted_command(DvzCanvas* canvas)
{
    ANN(canvas);
    return canvas->presentation_enabled && canvas->presentation_admitted ?
        canvas->offscreen_command_buffer : VK_NULL_HANDLE;
}



/**
 * Enumerate a bounded owned command buffer for retirement after source completion is proven.
 *
 * @param canvas pool-enabled source canvas
 * @param slot pool slot index
 * @return borrowed command buffer, or NULL for an unused or invalid slot
 */
VkCommandBuffer _dvz_canvas_presentation_slot_command(DvzCanvas* canvas, uint32_t slot)
{
    ANN(canvas);
    if (!canvas->presentation_enabled || slot >= DVZ_CANVAS_PRESENTATION_SLOT_COUNT)
        return VK_NULL_HANDLE;
    return slot == canvas->presentation_active_slot ? canvas->offscreen_command_buffer :
        canvas->presentation_slots[slot].resources.command_buffer;
}



/**
 * Find the newest completed source frame matching the currently requested framebuffer extent.
 *
 * @param canvas pool-enabled source canvas
 * @param frame completed frame metadata borrowed until slot retirement
 * @return one when a frame is available, zero when none is compatible, negative on error
 */
int _dvz_canvas_presentation_latest_completed(
    DvzCanvas* canvas, DvzCanvasPresentationFrame* frame)
{
    ANN(canvas);
    ANN(frame);
    if (!canvas->presentation_enabled ||
        canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;
    if (canvas_presentation_observe_request(canvas) < 0)
        return -1;
    uint64_t completed = 0;
    if (canvas_presentation_query(canvas, &completed) < 0)
        return -1;
    uint32_t latest = UINT32_MAX;
    for (uint32_t i = 0; i < DVZ_CANVAS_PRESENTATION_SLOT_COUNT; i++)
    {
        DvzCanvasPresentationSlot* slot = &canvas->presentation_slots[i];
        if (!slot->publishable || slot->source_value == 0 || slot->source_value > completed ||
            slot->request_generation != canvas->presentation_request_generation ||
            canvas->surface == NULL || slot->frame.extent.width != canvas->surface->extent.width ||
            slot->frame.extent.height != canvas->surface->extent.height)
            continue;
        if (latest == UINT32_MAX || slot->source_value > canvas->presentation_slots[latest].source_value)
            latest = i;
    }
    if (latest == UINT32_MAX)
        return 0;
    frame->slot = latest;
    frame->serial = canvas->presentation_slots[latest].source_value;
    frame->frame = canvas->presentation_slots[latest].frame;
    return 1;
}



/**
 * Pin a completed slot for display, replacing the previous display pin atomically.
 *
 * @param canvas pool-enabled source canvas
 * @param slot completed slot index, or UINT32_MAX to release the display pin
 * @return zero on success, negative on invalid or incomplete slot
 */
int _dvz_canvas_presentation_pin_display(DvzCanvas* canvas, uint32_t slot)
{
    ANN(canvas);
    if (!canvas->presentation_enabled)
        return -1;
    if (slot != UINT32_MAX)
    {
        if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
            return -1;
        if (slot >= DVZ_CANVAS_PRESENTATION_SLOT_COUNT)
            return -1;
        uint64_t completed = 0;
        if (canvas_presentation_query(canvas, &completed) < 0 ||
            !canvas->presentation_slots[slot].publishable ||
            canvas->presentation_slots[slot].source_value > completed)
            return -1;
    }
    canvas->presentation_display_slot = slot;
    return 0;
}



/**
 * Retain a displayed source image until the exact submitted host frame finishes sampling it.
 *
 * @param canvas pool-enabled source canvas
 * @param slot displayed slot referenced by the submitted host frame
 * @param host borrowed host canvas, kept live until release_host is called
 * @param value actual successfully submitted host timeline token
 * @return zero on success, negative on invalid host or slot
 */
int _dvz_canvas_presentation_mark_host_use(
    DvzCanvas* canvas, uint32_t slot, DvzCanvas* host, uint64_t value)
{
    ANN(canvas);
    ANN(host);
    if (!canvas->presentation_enabled || slot >= DVZ_CANVAS_PRESENTATION_SLOT_COUNT ||
        host == canvas || host->device != canvas->device || value == 0 || value > host->timeline_value)
        return -1;
    DvzCanvasPresentationSlot* resource = &canvas->presentation_slots[slot];
    if (resource->host != NULL && resource->host != host)
        return -1;
    resource->host = host;
    if (value > resource->host_value)
        resource->host_value = value;
    return 0;
}



/**
 * Drain outstanding host sampling references before that host canvas can be destroyed.
 *
 * @param canvas source canvas
 * @param host host whose references must be released
 * @return zero on success, negative on completion failure
 */
int _dvz_canvas_presentation_release_host(DvzCanvas* canvas, DvzCanvas* host)
{
    ANN(canvas);
    ANN(host);
    if (!canvas->presentation_enabled)
        return 0;
    for (uint32_t i = 0; i < DVZ_CANVAS_PRESENTATION_SLOT_COUNT; i++)
    {
        DvzCanvasPresentationSlot* slot = &canvas->presentation_slots[i];
        if (slot->host != host)
            continue;
        if (canvas_presentation_wait(host, slot->host_value) < 0)
            return -1;
        slot->host = NULL;
        slot->host_value = 0;
    }
    return 0;
}



/**
 * Report source work requiring a later host completion poll.
 *
 * @param canvas pool-enabled source canvas
 * @return one while compatible work remains to complete or promote, zero when idle, negative on error
 */
int _dvz_canvas_presentation_pending(DvzCanvas* canvas)
{
    ANN(canvas);
    if (!canvas->presentation_enabled)
        return 0;
    if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;
    if (canvas_presentation_observe_request(canvas) < 0)
        return -1;
    uint64_t completed = 0;
    if (canvas_presentation_query(canvas, &completed) < 0)
        return -1;
    if (canvas->timeline_value > completed)
        return 1;
    const uint64_t displayed = canvas->presentation_display_slot <
        DVZ_CANVAS_PRESENTATION_SLOT_COUNT ?
        canvas->presentation_slots[canvas->presentation_display_slot].source_value : 0;
    for (uint32_t i = 0; i < DVZ_CANVAS_PRESENTATION_SLOT_COUNT; i++)
    {
        const DvzCanvasPresentationSlot* slot = &canvas->presentation_slots[i];
        if (slot->publishable && slot->source_value > displayed &&
            slot->request_generation == canvas->presentation_request_generation &&
            canvas->surface != NULL &&
            slot->frame.extent.width == canvas->surface->extent.width &&
            slot->frame.extent.height == canvas->surface->extent.height)
            return 1;
    }
    return 0;
}



/**
 * Reject failed frame contents without discarding their submitted GPU lifetime token.
 *
 * @param canvas pool-enabled source canvas
 */
void _dvz_canvas_presentation_reject_submission(DvzCanvas* canvas)
{
    ANN(canvas);
    if (!canvas->presentation_enabled)
        return;
    DvzCanvasPresentationSlot* slot = &canvas->presentation_slots[canvas->presentation_active_slot];
    slot->publishable = false;
    if (slot->source_value <= canvas->presentation_admission_value)
    {
        canvas->offscreen_layout = slot->source_value > 0 ? VK_IMAGE_LAYOUT_GENERAL :
                                                          VK_IMAGE_LAYOUT_UNDEFINED;
        canvas->offscreen_depth_layout = slot->source_value > 0 ?
            dvz_canvas_depth_layout(canvas->cfg.depth_format) : VK_IMAGE_LAYOUT_UNDEFINED;
    }
    canvas_presentation_store(canvas);
    canvas->presentation_admitted = false;
}



static bool canvas_device_check_extensions(DvzCanvas* canvas)
{
    ANN(canvas);
    ANN(canvas->device);

    const char* const required_extensions[] = {
        canvas_is_offscreen_mode(canvas) ? NULL : VK_KHR_SWAPCHAIN_EXTENSION_NAME,
    };
    const size_t required_count = sizeof(required_extensions) / sizeof(required_extensions[0]);
    bool ok = true;
    for (size_t i = 0; i < required_count; ++i)
    {
        const char* name = required_extensions[i];
        if (!name || name[0] == '\0')
        {
            continue;
        }
        if (!dvz_device_has_extension(canvas->device, name))
        {
            log_error("canvas device missing required extension '%s'", name);
            ok = false;
        }
    }

    canvas->supports_external_memory = false;
    VkExternalMemoryHandleTypeFlagsKHR mem_handle = canvas_external_memory_handle_type();
    if (mem_handle != 0 &&
        dvz_device_has_extension(canvas->device, VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME))
    {
        if (
#if OS_UNIX
            dvz_device_has_extension(canvas->device, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME)
#elif OS_WINDOWS
            dvz_device_has_extension(canvas->device, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME)
#endif
        )
        {
            canvas->supports_external_memory = true;
        }
    }

    canvas->supports_external_semaphore = false;
    VkExternalSemaphoreHandleTypeFlags sem_handle = dvz_canvas_timeline_handle_type();
    if (sem_handle != 0 &&
        dvz_device_has_extension(canvas->device, VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME))
    {
        if (
#if OS_UNIX
            dvz_device_has_extension(canvas->device, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)
#elif OS_WINDOWS
            dvz_device_has_extension(
                canvas->device, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME)
#endif
        )
        {
            canvas->supports_external_semaphore = _dvz_canvas_timeline_export_supported(
                dvz_device_physical_device(canvas->device), sem_handle);
        }
    }

    if (canvas->cfg.enable_video_sink &&
        (!canvas->supports_external_memory || !canvas->supports_external_semaphore))
    {
        log_warn("video sink requested but required external memory/semaphore extensions missing");
    }

    return ok;
}



static VkExternalMemoryHandleTypeFlagsKHR canvas_external_memory_handle_type(void)
{
#if OS_MACOS
    return 0;
#elif OS_LINUX
    return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
#elif OS_WINDOWS
    return VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
#else
    return 0;
#endif
}



VkExternalSemaphoreHandleTypeFlags dvz_canvas_timeline_handle_type(void)
{
#if OS_MACOS
    return 0;
#elif OS_LINUX
    return VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
#elif OS_WINDOWS
    return VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_WIN32_BIT;
#else
    return 0;
#endif
}



/**
 * Create the primary and readback allocators owned by a canvas.
 *
 * @param canvas canvas whose allocators should be created
 * @return zero on success, -1 on failure
 */
int _dvz_canvas_allocator_create(DvzCanvas* canvas)
{
    ANN(canvas);
    if (canvas->allocator_ready)
    {
        return 0;
    }
    if (canvas->allocator == NULL)
    {
        canvas->allocator = dvz_allocator_create();
        if (canvas->allocator == NULL)
        {
            log_error("failed to allocate canvas allocator wrapper");
            return -1;
        }
    }
    VkExternalMemoryHandleTypeFlagsKHR handle_type =
        canvas->supports_external_memory ? canvas_external_memory_handle_type() : 0;
    if (dvz_device_allocator(canvas->device, handle_type, canvas->allocator) != 0)
    {
        log_error("failed to create canvas allocator");
        goto fail;
    }
    bool fail_readback_wrapper = canvas->test_force_readback_allocator_wrapper_failure;
    canvas->test_force_readback_allocator_wrapper_failure = false;
    canvas->readback_allocator = fail_readback_wrapper ? NULL : dvz_allocator_create();
    if (canvas->readback_allocator == NULL)
    {
        log_error("failed to allocate canvas readback allocator wrapper");
        goto fail;
    }
    if (dvz_device_allocator(canvas->device, 0, canvas->readback_allocator) != 0)
    {
        log_error("failed to create canvas readback allocator");
        goto fail;
    }
    canvas->allocator_ready = true;
    return 0;

fail:
    dvz_allocator_destroy(canvas->allocator);
    dvz_allocator_free(canvas->allocator);
    canvas->allocator = NULL;
    if (canvas->readback_allocator != NULL)
    {
        dvz_allocator_destroy(canvas->readback_allocator);
        dvz_allocator_free(canvas->readback_allocator);
        canvas->readback_allocator = NULL;
    }
    return -1;
}



/**
 * Destroy the primary and readback allocators owned by a canvas.
 *
 * @param canvas canvas whose allocators should be destroyed
 */
void _dvz_canvas_allocator_destroy(DvzCanvas* canvas)
{
    if (!canvas || !canvas->allocator_ready)
    {
        return;
    }
    if (canvas->allocator != NULL)
    {
        dvz_allocator_destroy(canvas->allocator);
        dvz_allocator_free(canvas->allocator);
        canvas->allocator = NULL;
    }
    if (canvas->readback_allocator != NULL)
    {
        dvz_allocator_destroy(canvas->readback_allocator);
        dvz_allocator_free(canvas->readback_allocator);
        canvas->readback_allocator = NULL;
    }
    canvas->allocator_ready = false;
}



static int canvas_create_timeline(DvzCanvas* canvas)
{
    ANN(canvas);
    if (canvas->timeline_ready)
    {
        return 0;
    }

    VkExternalSemaphoreHandleTypeFlags handle_type =
        canvas->supports_external_semaphore ? dvz_canvas_timeline_handle_type() : 0;
    if (canvas->timeline_semaphore == NULL)
    {
        canvas->timeline_semaphore = dvz_semaphore_create_wrapper();
        ANN(canvas->timeline_semaphore);
    }
    dvz_semaphore_timeline(canvas->device, 0, canvas->timeline_semaphore, handle_type);
    if (dvz_semaphore_handle(canvas->timeline_semaphore) == VK_NULL_HANDLE)
    {
        log_error("canvas timeline semaphore creation failed");
        return -1;
    }
    if (handle_type != 0)
    {
#if OS_UNIX
        DvzExternalHandle probe_fd = dvz_semaphore_export(canvas->timeline_semaphore, handle_type);
        if (probe_fd != DVZ_EXTERNAL_HANDLE_INVALID)
        {
            dvz_external_handle_close(probe_fd);
        }
        else
        {
            log_warn("canvas timeline semaphore export probe failed; disabling external semaphore path");
            canvas->supports_external_semaphore = false;
        }
#elif OS_WINDOWS
        // Keep the first OPAQUE_WIN32 export for the actual CUDA consumer. On NVIDIA Windows,
        // exporting and closing a disposable probe handle first can make a later CUDA timeline
        // semaphore import fail even though both Win32 handles are valid.
#endif
    }


    canvas->timeline_ready = true;
    canvas->timeline_value = 0;
    return 0;
}



static int canvas_prepare_video_wait_semaphore_fd(DvzCanvas* canvas, DvzStreamFrame* frame)
{
    ANN(canvas);
    ANN(frame);

    if (!canvas_uses_external_video_capture(canvas))
    {
        return 0;
    }
    if (!canvas->timeline_ready || !canvas->supports_external_semaphore)
    {
        log_error("video sink timeline export unavailable");
        return -1;
    }

    VkExternalSemaphoreHandleTypeFlags handle_type = dvz_canvas_timeline_handle_type();
    DvzExternalHandle fd = DVZ_EXTERNAL_HANDLE_INVALID;
    if (!canvas->test_force_wait_semaphore_export_failure)
    {
        fd = dvz_semaphore_export(canvas->timeline_semaphore, handle_type);
    }
    if (frame->wait_semaphore_fd != DVZ_EXTERNAL_HANDLE_INVALID)
    {
        dvz_external_handle_close(frame->wait_semaphore_fd);
        frame->wait_semaphore_fd = DVZ_EXTERNAL_HANDLE_INVALID;
    }
    if (fd == DVZ_EXTERNAL_HANDLE_INVALID)
    {
        if (!canvas->test_force_wait_semaphore_export_failure)
        {
            log_warn("video sink timeline export failed, continuing without wait semaphore handle");
        }
        return 0;
    }
    frame->wait_semaphore_fd = fd;
    return 0;
}



/**
 * Force timeline wait-semaphore FD export failure in tests.
 *
 * @param canvas canvas whose test flag should be updated
 * @param enabled true to force export failure, false to restore normal behavior
 */
void dvz_canvas_test_force_wait_semaphore_export_failure(DvzCanvas* canvas, bool enabled)
{
    if (!canvas)
    {
        return;
    }
    canvas->test_force_wait_semaphore_export_failure = enabled;
}



/**
 * Force one abandoned-submission recovery result for instance-scoped failure testing.
 *
 * @param canvas canvas whose next recovery attempt should fail
 * @param status Vulkan result returned by that recovery attempt
 */
void _dvz_canvas_test_force_offscreen_recovery_status(DvzCanvas* canvas, int32_t status)
{
    ANN(canvas);
    canvas->test_force_offscreen_recovery_status = status;
    canvas->test_force_offscreen_recovery_status_set = true;
}



/**
 * Force an offscreen submit status in tests.
 *
 * @param canvas canvas whose submit hook should be updated
 * @param status VkResult value encoded as int32_t, or -1 to disable forcing
 */
void dvz_canvas_test_force_offscreen_submit_status(DvzCanvas* canvas, int32_t status)
{
    if (!canvas)
    {
        return;
    }
    canvas->test_force_offscreen_submit_status = status;
    canvas->test_force_offscreen_submit_status_set = true;
}



static void canvas_destroy_timeline(DvzCanvas* canvas)
{
    if (!canvas || !canvas->timeline_ready)
    {
        return;
    }
    dvz_semaphore_destroy(canvas->timeline_semaphore);
    dvz_semaphore_free(canvas->timeline_semaphore);
    canvas->timeline_semaphore = NULL;
    canvas->timeline_ready = false;
}



/*************************************************************************************************/
/*  Frame pool                                                                                   */
/*************************************************************************************************/

void dvz_canvas_frame_pool_init(DvzCanvasFramePool* pool, uint32_t frame_count)
{
    ANN(pool);
    dvz_canvas_frame_pool_release(pool);
    pool->frame_count = frame_count > 0 ? frame_count : 1;
    pool->frames = (DvzStreamFrame*)dvz_calloc(pool->frame_count, sizeof(DvzStreamFrame));
    ANN(pool->frames);
    for (uint32_t i = 0; i < pool->frame_count; i++)
    {
        pool->frames[i].memory_fd = -1;
        pool->frames[i].wait_semaphore_fd = -1;
    }
    pool->current_index = 0;
}



void dvz_canvas_frame_pool_release(DvzCanvasFramePool* pool)
{
    if (!pool)
    {
        return;
    }
    if (pool->frames)
    {
        for (uint32_t i = 0; i < pool->frame_count; i++)
        {
            if (pool->frames[i].wait_semaphore_fd != DVZ_EXTERNAL_HANDLE_INVALID)
            {
                dvz_external_handle_close(pool->frames[i].wait_semaphore_fd);
                pool->frames[i].wait_semaphore_fd = DVZ_EXTERNAL_HANDLE_INVALID;
            }
        }
        dvz_free(pool->frames);
        pool->frames = NULL;
    }
    pool->frame_count = 0;
    pool->current_index = 0;
}



DvzStreamFrame* dvz_canvas_frame_pool_current(DvzCanvasFramePool* pool)
{
    ANN(pool);
    if (!pool->frames || pool->frame_count == 0)
    {
        return NULL;
    }
    return &pool->frames[pool->current_index];
}



DvzStreamFrame* dvz_canvas_frame_pool_rotate(DvzCanvasFramePool* pool)
{
    ANN(pool);
    if (!pool->frames || pool->frame_count == 0)
    {
        return NULL;
    }
    pool->current_index = (pool->current_index + 1) % pool->frame_count;
    return &pool->frames[pool->current_index];
}



/*************************************************************************************************/
/*  Timings                                                                                      */
/*************************************************************************************************/

void dvz_canvas_timings_init(DvzCanvasTimingState* timings, size_t capacity)
{
    ANN(timings);
    dvz_canvas_timings_release(timings);
    timings->capacity = capacity;
    timings->count = 0;
    timings->head = 0;
    if (capacity > 0)
    {
        timings->samples = (DvzFrameTiming*)dvz_calloc(capacity, sizeof(DvzFrameTiming));
        ANN(timings->samples);
    }
}



void dvz_canvas_timings_release(DvzCanvasTimingState* timings)
{
    if (!timings)
    {
        return;
    }
    if (timings->samples)
    {
        dvz_free(timings->samples);
        timings->samples = NULL;
    }
    timings->capacity = 0;
    timings->count = 0;
    timings->head = 0;
}



void dvz_canvas_timings_record(
    DvzCanvasTimingState* timings, uint64_t frame_id, double cpu_submit_us, double slot_wait_us,
    double acquire_wait_us)
{
    ANN(timings);
    if (!timings->samples || timings->capacity == 0)
    {
        return;
    }
    DvzFrameTiming* timing = &timings->samples[timings->head];
    *timing = (DvzFrameTiming){
        .frame_id = frame_id,
        .cpu_submit_us = cpu_submit_us,
        .slot_wait_us = slot_wait_us,
        .acquire_wait_us = acquire_wait_us,
        .gpu_complete_us = 0.0,
        .present_start_us = 0.0,
        .present_done_us = 0.0,
    };
    timings->head = (timings->head + 1) % timings->capacity;
    if (timings->count < timings->capacity)
    {
        timings->count++;
    }
}



const DvzFrameTiming* dvz_canvas_timings_view(const DvzCanvasTimingState* timings, size_t* count)
{
    ANN(timings);
    if (count)
    {
        *count = timings->count;
    }
    return timings->samples;
}



static void canvas_init_offscreen_frame(const DvzCanvas* canvas, DvzStreamFrame* frame)
{
    ANN(canvas);
    ANN(frame);
    dvz_memset(frame, sizeof(*frame), 0, sizeof(*frame));
    frame->memory_fd = -1;
    frame->wait_semaphore_fd = -1;
    frame->color_format = VK_FORMAT_UNDEFINED;
    frame->image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    frame->usage = DVZ_STREAM_FRAME_USAGE_NONE;
    if (canvas->surface)
    {
        frame->extent = canvas->surface->extent;
    }
}



static int canvas_offscreen_capture_rgba_into(
    DvzCanvas* canvas, uint32_t width, uint32_t height, uint8_t* out_rgba,
    DvzSize out_size_bytes)
{
    ANN(canvas);
    ANN(out_rgba);
    if (!canvas->offscreen_ready || canvas->offscreen_image == VK_NULL_HANDLE)
    {
        log_error("offscreen canvas capture requires a prepared frame");
        return -1;
    }
    if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_DRAW_PENDING)
    {
        log_error("offscreen canvas capture requires a submitted frame");
        return -1;
    }
    if (width != canvas->offscreen_extent.width || height != canvas->offscreen_extent.height)
    {
        log_error(
            "offscreen capture dimension mismatch, expected %ux%u but got %ux%u",
            canvas->offscreen_extent.width, canvas->offscreen_extent.height, width, height);
        return -1;
    }
    size_t expected_size = (size_t)width * (size_t)height * 4;
    if (out_size_bytes < expected_size)
    {
        log_error(
            "offscreen capture destination buffer too small (%zu < %zu)",
            (size_t)out_size_bytes,
            expected_size);
        return -1;
    }
    if (canvas->timeline_value > 0)
    {
        dvz_semaphore_wait(canvas->timeline_semaphore, canvas->timeline_value);
    }

    DvzBuffer* staging = dvz_buffer_create_wrapper();
    ANN(staging);
    dvz_buffer(canvas->device, canvas->readback_allocator, staging);
    dvz_buffer_size(staging, expected_size);
    dvz_buffer_flags(staging, DVZ_ALLOC_HOST_ACCESS_RANDOM | DVZ_ALLOC_MAPPED);
    dvz_buffer_usage(staging, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (dvz_buffer_create(staging) != 0)
    {
        dvz_buffer_free(staging);
        log_error("failed to allocate staging buffer for offscreen capture");
        return -1;
    }

    VkCommandBuffer cmd = dvz_command_buffer_alloc(canvas->device, canvas->offscreen_queue_family);
    if (cmd == VK_NULL_HANDLE)
    {
        dvz_buffer_destroy(staging);
        dvz_buffer_free(staging);
        log_error("failed to allocate command buffer for offscreen capture");
        return -1;
    }

    DvzCommands* cmds = dvz_commands_create_wrapper();
    ANN(cmds);
    dvz_commands_wrap(canvas->device, cmd, cmds);
    dvz_cmd_reset(cmds);
    dvz_cmd_begin(cmds);
    VkImageLayout original_layout = canvas->offscreen_layout;
    if (original_layout == VK_IMAGE_LAYOUT_UNDEFINED)
    {
        original_layout = VK_IMAGE_LAYOUT_GENERAL;
    }
    canvas_cmd_transition_image(
        canvas, cmd, canvas->offscreen_image, original_layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    DvzImageRegion region = {0};
    dvz_image_region(&region);
    dvz_image_region_extent(&region, width, height, 1);
    dvz_cmd_copy_image_to_buffer(
        cmds, canvas->offscreen_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, &region,
        dvz_buffer_handle(staging), 0);
    canvas_cmd_transition_image(
        canvas, cmd, canvas->offscreen_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, original_layout);
    dvz_cmd_end(cmds);
    dvz_commands_free(cmds);

    DvzFence* fence = dvz_fence_create_wrapper();
    DvzSubmit* submit = dvz_submit_create_wrapper();
    ANN(fence);
    ANN(submit);
    dvz_fence(canvas->device, false, fence);
    dvz_submit(submit);
    dvz_submit_command(submit, cmd);
    int32_t submit_rc = dvz_submit_send(submit, canvas->offscreen_queue, dvz_fence_handle(fence));
    if (submit_rc != VK_SUCCESS)
    {
        dvz_fence_destroy(fence);
        dvz_fence_free(fence);
        dvz_submit_free(submit);
        dvz_command_buffer_free(canvas->device, canvas->offscreen_queue_family, cmd);
        dvz_buffer_destroy(staging);
        dvz_buffer_free(staging);
        log_error("failed to submit offscreen capture copy commands (%d)", submit_rc);
        return -1;
    }
    dvz_fence_wait(fence);
    dvz_fence_destroy(fence);
    dvz_fence_free(fence);
    dvz_submit_free(submit);
    dvz_command_buffer_free(canvas->device, canvas->offscreen_queue_family, cmd);

    dvz_buffer_download(staging, 0, expected_size, out_rgba);
    dvz_buffer_destroy(staging);
    dvz_buffer_free(staging);
    return 0;
}



/*************************************************************************************************/
/*  Public API                                                                                   */
/*************************************************************************************************/

/**
 * Return the default canvas configuration.
 *
 * @returns a configuration initialized with sensible defaults
 */
DvzCanvasConfig dvz_canvas_config(void)
{
    DvzCanvasConfig cfg = {
        DVZ_STRUCT_INIT_FIELDS(DvzCanvasConfig),
        .window = NULL,
        .device = NULL,
        .render_mode = DVZ_CANVAS_RENDER_MODE_PRESENT,
        .color_format = VK_FORMAT_UNDEFINED,
        .depth_format = VK_FORMAT_UNDEFINED,
        .present_mode = VK_PRESENT_MODE_FIFO_KHR,
        .frame_slot_count = DVZ_CANVAS_FRAME_SLOT_COUNT_PRESENT_MODE_DEFAULT,
        .enable_video_sink = false,
        .timing_history = DVZ_CANVAS_DEFAULT_TIMING_HISTORY,
    };
    return cfg;
}



DvzCanvasLiveImageSinkConfig dvz_canvas_live_image_sink_config(void)
{
    return (DvzCanvasLiveImageSinkConfig){
        DVZ_STRUCT_INIT_FIELDS(DvzCanvasLiveImageSinkConfig),
    };
}



/**
 * Augment a GPU-context configuration with the selected Canvas route requirements.
 *
 * @param host window host that owns the selected backend
 * @param backend selected window backend
 * @param render_mode intended Canvas render mode
 * @param config caller-owned GPU-context configuration to augment
 * @return DVZ_OK on success or DVZ_ERROR on invalid input or unavailable requirements
 */
DvzResult dvz_canvas_configure_gpu_ctx(
    DvzWindowHost* host, DvzBackend backend, DvzCanvasRenderMode render_mode,
    DvzGpuCtxConfig* config)
{
    if (host == NULL || !DVZ_STRUCT_VALID(config, DvzGpuCtxConfig, 0) ||
        (render_mode != DVZ_CANVAS_RENDER_MODE_PRESENT &&
         render_mode != DVZ_CANVAS_RENDER_MODE_OFFSCREEN))
    {
        log_error("invalid Canvas GPU-context configuration request");
        return DVZ_ERROR;
    }
    if (render_mode == DVZ_CANVAS_RENDER_MODE_PRESENT && backend == DVZ_BACKEND_OFFSCREEN)
    {
        log_error("present Canvas mode requires a presentation-capable window backend");
        return DVZ_ERROR;
    }
    if (config->instance_extension_count > 16)
    {
        log_error("invalid GPU-context instance extension count");
        return DVZ_ERROR;
    }

    uint32_t required_count = dvz_window_host_required_extension_count(host, backend);
    if (required_count > 16)
    {
        log_error("Canvas backend requires too many Vulkan instance extensions");
        return DVZ_ERROR;
    }
    const char* required_extensions[16] = {0};
    int written = dvz_window_host_required_extensions(
        host, backend, required_count, required_count > 0 ? required_extensions : NULL);
    if (written != (int)required_count)
    {
        log_error("selected Canvas window backend is unavailable");
        return DVZ_ERROR;
    }

    DvzGpuCtxConfig resolved = *config;
    if (!resolved.has_features12)
    {
        resolved.features12 = (VkPhysicalDeviceVulkan12Features){
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        };
        resolved.has_features12 = true;
    }
    resolved.features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    resolved.features12.timelineSemaphore = VK_TRUE;

    if (!resolved.has_features13)
    {
        resolved.features13 = (VkPhysicalDeviceVulkan13Features){
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        };
        resolved.has_features13 = true;
    }
    resolved.features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
    resolved.features13.dynamicRendering = VK_TRUE;
    resolved.features13.synchronization2 = VK_TRUE;

    if (render_mode == DVZ_CANVAS_RENDER_MODE_PRESENT)
    {
        for (uint32_t i = 0; i < required_count; i++)
        {
            const char* extension = required_extensions[i];
            if (extension == NULL)
            {
                log_error("Canvas backend returned a NULL Vulkan instance extension");
                return DVZ_ERROR;
            }
            if (_canvas_gpu_config_has_extension(&resolved, extension))
                continue;
            if (resolved.instance_extension_count >= 16)
            {
                log_error("Canvas GPU-context instance extension capacity exceeded");
                return DVZ_ERROR;
            }
            resolved.instance_extensions[resolved.instance_extension_count++] = extension;
        }
        resolved.enable_canvas_extensions = true;
    }

    *config = resolved;
    return DVZ_OK;
}



/**
 * Create a canvas instance associated with the provided window/device pair.
 *
 * @param cfg configuration describing the canvas requirements
 */
DvzCanvas* dvz_canvas_create(const DvzCanvasConfig* cfg)
{
    if (!_canvas_config_validate(cfg))
        return NULL;

    DvzCanvasConfig resolved = cfg ? *cfg : dvz_canvas_config();
    if (
        resolved.render_mode != DVZ_CANVAS_RENDER_MODE_PRESENT &&
        resolved.render_mode != DVZ_CANVAS_RENDER_MODE_OFFSCREEN)
    {
        resolved.render_mode = DVZ_CANVAS_RENDER_MODE_PRESENT;
    }
    if (!resolved.window)
    {
        log_error("canvas creation requires a valid window handle");
        return NULL;
    }
    if (!resolved.device)
    {
        log_error("canvas creation requires a valid device handle");
        return NULL;
    }
    if (
        resolved.render_mode == DVZ_CANVAS_RENDER_MODE_PRESENT &&
        dvz_window_backend_type(resolved.window) == DVZ_BACKEND_OFFSCREEN)
    {
        log_error("present render mode requires a presentation-capable window backend");
        return NULL;
    }

    DvzCanvas* canvas = (DvzCanvas*)dvz_calloc(1, sizeof(DvzCanvas));
    ANN(canvas);
    canvas->cfg = resolved;
    canvas->window = resolved.window;
    canvas->device = resolved.device;
    canvas->sink_registry = NULL;
    canvas->draw_callback = NULL;
    canvas->draw_user_data = NULL;
    canvas->frame_id = 0;
    canvas->video_sink_enabled = false;
    canvas->video_sink_cfg_valid = false;
    canvas->live_image_sink_enabled = false;
    canvas->stream_started = false;
    canvas->stream_resource_generation = 0;
    canvas->primary_sink_attached = false;
    canvas->offscreen_memory_fd = -1;
    canvas->retired_offscreen_memory_fd = -1;
    canvas->offscreen_ready = false;
    canvas->offscreen_resource_generation = 0;
    canvas->offscreen_runtime_state = DVZ_CANVAS_OFFSCREEN_STATE_UNINITIALIZED;
    canvas->test_force_wait_semaphore_export_failure = false;
    canvas->test_force_offscreen_submit_status = -1;
    canvas->test_force_offscreen_submit_status_set = false;

    if (!canvas_device_check_extensions(canvas))
    {
        log_error("canvas device missing required extensions");
        dvz_canvas_destroy(canvas);
        return NULL;
    }

    if (_dvz_canvas_allocator_create(canvas) != 0 || canvas_create_timeline(canvas) != 0)
    {
        dvz_canvas_destroy(canvas);
        return NULL;
    }

    dvz_canvas_window_surface_refresh(canvas);
    canvas->sink_registry = dvz_stream_sink_registry_create();
    if (canvas->sink_registry == NULL)
    {
        log_error("failed to create canvas sink registry");
        dvz_canvas_destroy(canvas);
        return NULL;
    }
    DvzStreamConfig stream_cfg = canvas_stream_config(canvas);
    canvas->stream = dvz_stream_create(canvas->device, canvas->sink_registry, &stream_cfg);
    if (!canvas->stream)
    {
        log_error("failed to allocate stream for canvas");
        dvz_canvas_destroy(canvas);
        return NULL;
    }

    dvz_canvas_frame_pool_init(&canvas->frame_pool, 1);
    size_t timing_history =
        resolved.timing_history > 0 ? resolved.timing_history : DVZ_CANVAS_DEFAULT_TIMING_HISTORY;
    dvz_canvas_timings_init(&canvas->timings, timing_history);

    if (dvz_canvas_stream_prepare(canvas) != 0)
    {
        log_warn("canvas stream preparation failed; primary sink unavailable");
    }

    if (resolved.enable_video_sink)
    {
        dvz_canvas_configure_video_sink(canvas, true, NULL);
    }

    if (
        !canvas_is_offscreen_mode(canvas) &&
        dvz_canvas_swapchain_init(canvas) != 0)
    {
        log_error("failed to initialize canvas swapchain state");
        dvz_canvas_destroy(canvas);
        return NULL;
    }
    if (canvas_is_offscreen_mode(canvas))
    {
        canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_READY, "initialized");
    }
    return canvas;
}



/**
 * Destroy a canvas and its owned resources.
 *
 * @param canvas canvas returned by dvz_canvas_create()
 */
void dvz_canvas_destroy(DvzCanvas* canvas)
{
    if (!canvas)
    {
        return;
    }
    if (canvas_offscreen_recover_submission(canvas) < 0 &&
        canvas->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
    {
        log_error("retaining canvas until abandoned-frame recovery can complete");
        return;
    }
    if (canvas->device != NULL)
    {
        dvz_device_wait(canvas->device);
    }
    dvz_canvas_swapchain_destroy(canvas);
    if (canvas->stream)
    {
        dvz_stream_stop(canvas->stream);
    }
    if (canvas->stream)
    {
        dvz_canvas_stream_enable_video(canvas, false, NULL);
        dvz_stream_destroy(canvas->stream);
        canvas->stream = NULL;
    }
    if (canvas->sink_registry != NULL)
    {
        dvz_stream_sink_registry_destroy(canvas->sink_registry);
        canvas->sink_registry = NULL;
    }
    if (canvas->presentation_enabled)
        (void)_dvz_canvas_presentation_configure(canvas, false);
    canvas_offscreen_destroy_retired_resources(canvas);
    canvas_offscreen_destroy_resources(canvas);
    canvas_destroy_timeline(canvas);
    _dvz_canvas_allocator_destroy(canvas);
    dvz_canvas_frame_pool_release(&canvas->frame_pool);
    dvz_canvas_timings_release(&canvas->timings);
    dvz_free(canvas);
}



/**
 * Return the stable resource slot of the currently recording canvas frame.
 *
 * @param canvas canvas owning the active frame
 * @return bounded slot index, or UINT32_MAX when no present slot is acquired
 */
uint32_t _dvz_canvas_frame_slot(const DvzCanvas* canvas)
{
    ANN(canvas);
    if (canvas_is_offscreen_mode(canvas))
        return canvas->presentation_enabled ? canvas->presentation_active_slot : 0;
    return _dvz_canvas_swapchain_active_slot_index(canvas);
}



/**
 * Set an owner-thread callback that retires borrowed runtime references after GPU completion.
 *
 * @param canvas canvas owning command-buffer lifetimes
 * @param callback internal completion callback, or NULL to clear it
 * @param user_data borrowed callback state retained until callback removal or canvas destruction
 */
void _dvz_canvas_set_commands_completed_callback(
    DvzCanvas* canvas, DvzCanvasCommandsCompletedCallback callback, void* user_data)
{
    ANN(canvas);
    canvas->commands_completed_callback = callback;
    canvas->commands_completed_user_data = user_data;
}



/**
 * Notify the runtime before reusing or freeing an owned command buffer proven no longer pending.
 *
 * @param canvas canvas owning the completed command buffer
 * @param command_buffer completed or never-submitted owned handle
 */
void _dvz_canvas_notify_commands_completed(DvzCanvas* canvas, VkCommandBuffer command_buffer)
{
    ANN(canvas);
    if (canvas->offscreen_recovery_pending &&
        canvas->offscreen_runtime_state != DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return;
    if (command_buffer != VK_NULL_HANDLE && canvas->commands_completed_callback != NULL)
        canvas->commands_completed_callback(command_buffer, canvas->commands_completed_user_data);
}



/**
 * Register a draw callback invoked during dvz_canvas_frame().
 *
 * @param canvas canvas whose callback should be updated
 * @param callback draw callback pointer
 * @param user_data user data forwarded to the callback
 */
void dvz_canvas_set_draw_callback(DvzCanvas* canvas, DvzCanvasDraw callback, void* user_data)
{
    ANN(canvas);
    canvas->draw_callback = callback;
    canvas->draw_user_data = user_data;
}



/**
 * Restore the canvas runtime after frame preparation fails before submission.
 *
 * @param canvas canvas whose prepared frame failed
 * @param reason transition reason used for offscreen diagnostics
 * @return -1 for direct propagation from dvz_canvas_frame()
 */
static int canvas_abort_prepared_frame(DvzCanvas* canvas, const char* reason)
{
    ANN(canvas);
    if (canvas_is_offscreen_mode(canvas))
        canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_READY, reason);
    else
        dvz_canvas_swapchain_abort_acquired(canvas);
    return -1;
}



/**
 * Acquire the next frame and execute the registered draw callback.
 *
 * @param canvas canvas to update
 * @returns 0 when the frame is ready or -1 on error
 */
int dvz_canvas_frame(DvzCanvas* canvas)
{
    ANN(canvas);
    dvz_canvas_window_surface_refresh(canvas);
    if (dvz_canvas_stream_prepare(canvas) != 0)
    {
        return -1;
    }

    DvzStreamFrame* frame = NULL;
    if (canvas_is_offscreen_mode(canvas))
    {
        if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        {
            log_error("offscreen canvas frame aborted after device loss");
            return -1;
        }
        frame = dvz_canvas_frame_pool_rotate(&canvas->frame_pool);
        if (!frame)
        {
            log_error("canvas frame pool unavailable");
            return canvas_abort_prepared_frame(canvas, "frame pool unavailable");
        }
        canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_DRAW_PENDING, "frame begin");
        if (canvas_offscreen_prepare_frame(canvas, frame) != 0)
        {
            canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_READY, "frame prepare failed");
            log_error("failed to prepare offscreen canvas frame");
            return -1;
        }
    }
    else
    {
        DvzStreamFrame frame_data = {0};
        int acquire_rc = dvz_canvas_swapchain_acquire(canvas, &frame_data);
        if (acquire_rc == DVZ_CANVAS_FRAME_WAIT_SURFACE)
        {
            return DVZ_CANVAS_FRAME_WAIT_SURFACE;
        }
        if (acquire_rc != 0)
        {
            log_warn("unable to acquire canvas frame from swapchain");
            return -1;
        }
        frame = dvz_canvas_frame_pool_rotate(&canvas->frame_pool);
        if (!frame)
        {
            log_error("canvas frame pool unavailable");
            return -1;
        }
        *frame = frame_data;
    }

    // Sync-handle ordering contract: prepare the timeline wait handle before stream start/update so
    // video sinks always see the latest semaphore handle during their start/update callback.
    bool needs_video_sync_refresh =
        canvas_uses_external_video_capture(canvas) &&
        (!canvas->stream_started || frame->handles_dirty);
    if (needs_video_sync_refresh && canvas_prepare_video_wait_semaphore_fd(canvas, frame) != 0)
    {
        return canvas_abort_prepared_frame(canvas, "video wait handle preparation failed");
    }

    bool stream_was_started = canvas->stream_started;
    if (dvz_canvas_stream_start(canvas, frame) != 0)
    {
        return canvas_abort_prepared_frame(canvas, "stream start failed");
    }
    // If the stream starts on this frame, sinks consumed the frame in start(); otherwise a handle
    // refresh must be propagated through update() before the next submit().
    bool stream_started_now = !stream_was_started && canvas->stream_started;
    if (canvas_is_offscreen_mode(canvas))
    {
        if (stream_started_now && frame->handles_dirty)
        {
            frame->handles_dirty = false;
        }
        else if (frame->handles_dirty)
        {
            if (dvz_stream_update(canvas->stream, frame) != 0)
            {
                canvas->stream_started = false;
                log_error("failed to refresh offscreen canvas stream frame handles");
                return canvas_abort_prepared_frame(canvas, "stream update failed");
            }
            frame->handles_dirty = false;
        }
    }
    else if (stream_started_now)
    {
        dvz_canvas_swapchain_handles_refreshed(canvas);
        frame->handles_dirty = false;
    }
    else if (canvas->stream_started && frame->handles_dirty)
    {
        if (dvz_stream_update(canvas->stream, frame) != 0)
        {
            canvas->stream_started = false;
            log_error("failed to refresh canvas stream frame handles");
            return canvas_abort_prepared_frame(canvas, "stream update failed");
        }
        dvz_canvas_swapchain_handles_refreshed(canvas);
        frame->handles_dirty = false;
    }
    if (canvas->stream_started)
        canvas->stream_resource_generation = frame->resource_generation;

    if (canvas->draw_callback)
    {
        canvas->draw_callback(canvas, frame, canvas->draw_user_data);
    }
    canvas->frame_id++;
    return DVZ_CANVAS_FRAME_READY;
}



/**
 * Submit the current frame to the canvas stream.
 *
 * @param canvas canvas to submit
 * @returns 0 on success, negative error otherwise
 */
int dvz_canvas_submit(DvzCanvas* canvas)
{
    ANN(canvas);
    DvzStreamFrame* frame = dvz_canvas_frame_pool_current(&canvas->frame_pool);
    if (!frame)
    {
        log_error("no canvas frame available for submission");
        return -1;
    }

    DvzClock clock = dvz_clock();
    dvz_clock_tick(&clock);
    uint64_t wait_value = canvas->timeline_value + 1;
    bool offscreen_submit_signaled = false;
    if (canvas_is_offscreen_mode(canvas))
    {
        if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        {
            log_error("offscreen canvas submit aborted after device loss");
            return -1;
        }
        if (!canvas->offscreen_ready || canvas->offscreen_command_buffer == VK_NULL_HANDLE)
        {
            log_error("offscreen canvas submit requires prepared offscreen resources");
            return -1;
        }
        canvas_offscreen_transition(
            canvas, DVZ_CANVAS_OFFSCREEN_STATE_OUTPUT_PENDING, "submit begin");
        canvas_cmd_transition_image(
            canvas, canvas->offscreen_command_buffer, canvas->offscreen_image, canvas->offscreen_layout,
            VK_IMAGE_LAYOUT_GENERAL);
        canvas->offscreen_layout = VK_IMAGE_LAYOUT_GENERAL;
        DvzCommands* cmds = dvz_commands_create_wrapper();
        ANN(cmds);
        dvz_commands_wrap(canvas->device, canvas->offscreen_command_buffer, cmds);
        dvz_cmd_end(cmds);
        dvz_commands_free(cmds);

        DvzSubmit* submit = dvz_submit_create_wrapper();
        ANN(submit);
        dvz_submit(submit);
        dvz_submit_command(submit, canvas->offscreen_command_buffer);
        dvz_submit_signal(
            submit, dvz_semaphore_handle(canvas->timeline_semaphore), wait_value,
            VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
        int32_t submit_rc = 0;
        if (canvas->test_force_offscreen_submit_status_set)
        {
            submit_rc = canvas->test_force_offscreen_submit_status;
            canvas->test_force_offscreen_submit_status_set = false;
            canvas->test_force_offscreen_submit_status = -1;
        }
        else
        {
            submit_rc = dvz_submit_send(submit, canvas->offscreen_queue, VK_NULL_HANDLE);
        }
        dvz_submit_free(submit);
        if (submit_rc != VK_SUCCESS)
        {
            if (submit_rc == VK_ERROR_DEVICE_LOST)
            {
                canvas_offscreen_transition(
                    canvas, DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST, "submit device lost");
            }
            else
            {
                canvas_offscreen_transition(
                    canvas, DVZ_CANVAS_OFFSCREEN_STATE_DRAW_PENDING, "submit failed");
                canvas->offscreen_recovery_pending = true;
                (void)canvas_offscreen_recover_submission(canvas);
            }
            log_error("offscreen canvas submit failed (%d)", submit_rc);
            return -1;
        }
        offscreen_submit_signaled = true;
        if (canvas->presentation_enabled)
        {
            DvzCanvasPresentationSlot* slot =
                &canvas->presentation_slots[canvas->presentation_active_slot];
            slot->source_value = wait_value;
            slot->request_generation = canvas->presentation_recorded_request_generation;
            slot->publishable = false;
            slot->frame = (DvzCanvasLiveImageFrame){
                .frame_id = canvas->frame_id,
                .wait_value = wait_value,
                .color_format = canvas->offscreen_format,
                .image = canvas->offscreen_image,
                .image_view = canvas->offscreen_view,
                .command_buffer = canvas->offscreen_command_buffer,
                .extent = canvas->offscreen_extent,
                .resource_generation = canvas->offscreen_resource_generation,
                .image_valid = true,
                .memory_fd = canvas->offscreen_memory_fd,
                .wait_semaphore_fd = DVZ_EXTERNAL_HANDLE_INVALID,
            };
            canvas_presentation_store(canvas);
        }
    }
    int result = dvz_canvas_stream_submit(canvas, wait_value);
    if (canvas_is_offscreen_mode(canvas))
    {
        if (offscreen_submit_signaled)
        {
            canvas->timeline_value = wait_value;
        }
        if (result == 0)
        {
            canvas_offscreen_transition(canvas, DVZ_CANVAS_OFFSCREEN_STATE_READY, "submit done");
            if (canvas->presentation_enabled)
                canvas->presentation_slots[canvas->presentation_active_slot].publishable = true;
            else
                canvas_offscreen_destroy_retired_resources(canvas);
        }
        else
        {
            canvas_offscreen_transition(
                canvas, DVZ_CANVAS_OFFSCREEN_STATE_DRAW_PENDING, "stream submit failed");
        }
        canvas->presentation_admitted = false;
    }
    else if (result == 0)
    {
        canvas->timeline_value = wait_value;
    }
    double elapsed = dvz_clock_interval(&clock) * 1e6;
    dvz_canvas_timings_record(
        &canvas->timings, canvas->frame_id, elapsed, canvas->current_slot_wait_us,
        canvas->current_acquire_wait_us);
    return result;
}



/**
 * Wait for the last submitted offscreen frame without draining unrelated device work.
 *
 * The source's existing image barriers still own GPU memory visibility. This wait only proves
 * completion of the source submission; it does not retire images or descriptors used by a host.
 *
 * @param canvas offscreen canvas with a successfully submitted frame
 * @return 0 on success, negative when no submitted frame exists or completion fails
 */
int _dvz_canvas_wait_offscreen_frame(DvzCanvas* canvas)
{
    ANN(canvas);
    if (canvas_offscreen_recover_submission(canvas) < 0)
        return -1;
    if (!canvas_is_offscreen_mode(canvas) || !canvas->timeline_ready ||
        canvas->timeline_semaphore == NULL || canvas->timeline_value == 0)
    {
        log_error("offscreen frame completion requires a submitted source frame");
        return -1;
    }
    if (canvas->offscreen_runtime_state == DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST)
        return -1;

    VkSemaphore semaphore = dvz_semaphore_handle(canvas->timeline_semaphore);
    const uint64_t value = canvas->timeline_value;
    VkSemaphoreWaitInfo wait = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1,
        .pSemaphores = &semaphore,
        .pValues = &value,
    };
    VkResult result = vkWaitSemaphores(dvz_device_handle(canvas->device), &wait, UINT64_MAX);
    if (result != VK_SUCCESS)
    {
        if (result == VK_ERROR_DEVICE_LOST)
            canvas_offscreen_transition(
                canvas, DVZ_CANVAS_OFFSCREEN_STATE_FATAL_DEVICE_LOST, "completion device lost");
        log_error("offscreen source frame completion failed (%d)", result);
        return -1;
    }
    return 0;
}



/**
 * Return the render mode currently configured on the canvas.
 *
 * @param canvas canvas handle
 * @returns canvas render mode
 */
DvzCanvasRenderMode dvz_canvas_render_mode(const DvzCanvas* canvas)
{
    ANN(canvas);
    return canvas->cfg.render_mode;
}



/**
 * Return the resolved color-attachment format used by Canvas frames.
 *
 * @param canvas canvas handle
 * @returns resolved frame format, or VK_FORMAT_UNDEFINED while unavailable
 */
VkFormat dvz_canvas_frame_format(const DvzCanvas* canvas)
{
    if (canvas == NULL)
        return VK_FORMAT_UNDEFINED;
    if (canvas_is_offscreen_mode(canvas))
    {
        if (canvas->offscreen_format != VK_FORMAT_UNDEFINED)
            return canvas->offscreen_format;
        return canvas->cfg.color_format != VK_FORMAT_UNDEFINED ? canvas->cfg.color_format
                                                               : DVZ_DEFAULT_COLOR_FORMAT;
    }
    if (canvas->cfg.color_format != VK_FORMAT_UNDEFINED)
        return canvas->cfg.color_format;
    return dvz_canvas_swapchain_frame_format(canvas);
}



/**
 * Return the current present runtime state for diagnostics/tests.
 *
 * @param canvas canvas handle
 * @returns present runtime state or UNINITIALIZED when unavailable
 */
DvzCanvasPresentRuntimeState dvz_canvas_present_runtime_state(const DvzCanvas* canvas)
{
    if (!canvas)
    {
        return DVZ_CANVAS_PRESENT_STATE_UNINITIALIZED;
    }
    return dvz_canvas_swapchain_runtime_state(canvas);
}



/**
 * Return the current offscreen runtime state for diagnostics/tests.
 *
 * @param canvas canvas handle
 * @returns offscreen runtime state or UNINITIALIZED when canvas is null
 */
DvzCanvasOffscreenRuntimeState dvz_canvas_offscreen_runtime_state(const DvzCanvas* canvas)
{
    if (!canvas)
    {
        return DVZ_CANVAS_OFFSCREEN_STATE_UNINITIALIZED;
    }
    return canvas->offscreen_runtime_state;
}



/**
 * Return the input router tied to the canvas window.
 *
 * @param canvas canvas owning the router
 */
DvzInputRouter* dvz_canvas_input(DvzCanvas* canvas)
{
    ANN(canvas);
    if (!canvas->window)
    {
        return NULL;
    }
    return dvz_window_router(canvas->window);
}



/**
 * Capture the latest presented frame into caller-managed RGBA storage.
 *
 * @param canvas canvas to capture
 * @param width expected frame width
 * @param height expected frame height
 * @param out_rgba destination RGBA buffer
 * @param out_size_bytes destination buffer size in bytes
 * @returns 0 on success or a negative error code
 */
int dvz_canvas_capture_rgba_into(
    DvzCanvas* canvas, uint32_t width, uint32_t height, uint8_t* out_rgba,
    DvzSize out_size_bytes)
{
    ANN(canvas);
    ANN(out_rgba);
    if (canvas_is_offscreen_mode(canvas))
    {
        return canvas_offscreen_capture_rgba_into(
            canvas, width, height, out_rgba, out_size_bytes);
    }
    if (width == 0 || height == 0)
    {
        log_error("canvas capture requires non-zero dimensions");
        return -1;
    }
    return dvz_canvas_swapchain_capture_rgba_into(
        canvas, width, height, out_rgba, out_size_bytes);
}



/**
 * Capture the latest presented frame into a newly allocated RGBA buffer.
 *
 * @param canvas canvas to capture
 * @param out_width destination width
 * @param out_height destination height
 * @param out_rgba destination pointer receiving allocated RGBA pixels
 * @returns 0 on success or a negative error code
 */
int dvz_canvas_capture_rgba(
    DvzCanvas* canvas, uint32_t* out_width, uint32_t* out_height, uint8_t** out_rgba)
{
    ANN(canvas);
    ANN(out_width);
    ANN(out_height);
    ANN(out_rgba);
    *out_width = 0;
    *out_height = 0;
    *out_rgba = NULL;

    DvzCanvasSurfaceInfo surface = dvz_canvas_window_surface_info(canvas);
    uint32_t width = surface.extent.width;
    uint32_t height = surface.extent.height;
    if (width == 0 || height == 0)
    {
        log_error("canvas capture requires a non-zero surface extent");
        return -1;
    }

    size_t byte_count = (size_t)width * (size_t)height * 4;
    uint8_t* rgba = (uint8_t*)dvz_calloc(byte_count, sizeof(uint8_t));
    ANN(rgba);
    if (dvz_canvas_capture_rgba_into(canvas, width, height, rgba, byte_count) != 0)
    {
        dvz_free(rgba);
        return -1;
    }

    *out_width = width;
    *out_height = height;
    *out_rgba = rgba;
    return 0;
}



/**
 * Capture the latest presented frame into a PNG file.
 *
 * @param canvas canvas to capture
 * @param path output png path
 * @returns 0 on success or a negative error code
 */
int dvz_canvas_capture_png(DvzCanvas* canvas, const char* path)
{
    ANN(canvas);
    ANN(path);

    uint32_t width = 0;
    uint32_t height = 0;
    uint8_t* rgba = NULL;
    if (dvz_canvas_capture_rgba(canvas, &width, &height, &rgba) != 0)
    {
        return -1;
    }

    int rc = dvz_write_png(path, width, height, rgba);
    dvz_free(rgba);
    return rc;
}



/**
 * Enable or disable the video sink on the canvas stream.
 *
 * @param canvas canvas associated with the stream
 * @param enable true to enable, false to disable
 * @param cfg optional sink configuration
 */
int dvz_canvas_configure_video_sink(DvzCanvas* canvas, bool enable, const DvzVideoSinkConfig* cfg)
{
    ANN(canvas);
    return dvz_canvas_stream_enable_video(canvas, enable, cfg);
}



/**
 * Enable or disable the live-image sink on the canvas stream.
 *
 * @param canvas canvas associated with the stream
 * @param enable true to enable, false to disable
 * @param cfg required sink configuration when enabling
 * @returns 0 on success or a negative sink error
 */
int dvz_canvas_configure_live_image_sink(
    DvzCanvas* canvas, bool enable, const DvzCanvasLiveImageSinkConfig* cfg)
{
    ANN(canvas);
    if (!dvz_canvas_live_image_sink_config_validate(cfg))
        return -1;
    return dvz_canvas_stream_enable_live_image(canvas, enable, cfg);
}



/**
 * Return the underlying stream pointer.
 *
 * @param canvas target canvas
 */
DvzStream* dvz_canvas_stream(DvzCanvas* canvas)
{
    ANN(canvas);
    return canvas->stream;
}



/**
 * Return the recorded timings collected so far.
 *
 * @param canvas canvas handle
 * @param count optional destination for the number of samples
 */
const DvzFrameTiming* dvz_canvas_timings(const DvzCanvas* canvas, size_t* count)
{
    ANN(canvas);
    return dvz_canvas_timings_view(&canvas->timings, count);
}
