/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 vklite runtime backend                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include <volk.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_runtime.h"
#include "_stream.h"
#include "datoviz/vklite/sync.h"



#if DVZ_DRP2_HAS_VKLITE
/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static VkBufferUsageFlags _vklite_buffer_usage(uint32_t usage)
{
    VkBufferUsageFlags out = 0;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_COPY_SRC) != 0)
        out |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    // Borrowed-frame writes execute as GPU transfers so pending frame reads remain ordered.
    if ((usage & (DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE)) != 0)
        out |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_VERTEX) != 0)
        out |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_INDEX) != 0)
        out |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_UNIFORM) != 0)
        out |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_STORAGE) != 0)
        out |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    return out != 0 ? out : VK_BUFFER_USAGE_TRANSFER_DST_BIT;
}


/**
 * Derive allocation placement from explicit DRP2 mapping usages.
 *
 * MAP_READ and MAP_WRITE keep their host-visible, mappable placement. COPY_DST alone allows
 * transfer writes without requiring host access: it requests sequential host writes but lets the
 * allocator choose device-local memory that the host cannot map. Unified and resizable-BAR
 * memory then stay mappable, while a separate device heap is written through staging. Callers
 * map only when the selected memory type is host-visible.
 *
 * @param usage DRP2 buffer usage flags
 * @return allocation flags for the vklite buffer
 */
static DvzAllocationFlags _vklite_buffer_alloc_flags(uint32_t usage)
{
    if ((usage & DVZ_DRP2_BUFFER_USAGE_MAP_READ) != 0)
        return DVZ_ALLOC_HOST_ACCESS_RANDOM;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_MAP_WRITE) != 0)
        return DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_COPY_DST) != 0)
        return DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE |
               DVZ_ALLOC_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD;
    return DVZ_ALLOC_FLAGS_NONE;
}


static VkImageUsageFlags _vklite_texture_usage(uint32_t usage)
{
    VkImageUsageFlags out = 0;
    if ((usage & DVZ_DRP2_TEXTURE_USAGE_COPY_SRC) != 0)
        out |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if ((usage & DVZ_DRP2_TEXTURE_USAGE_COPY_DST) != 0)
        out |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if ((usage & DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING) != 0)
        out |= VK_IMAGE_USAGE_SAMPLED_BIT;
    if ((usage & DVZ_DRP2_TEXTURE_USAGE_STORAGE_BINDING) != 0)
        out |= VK_IMAGE_USAGE_STORAGE_BIT;
    if ((usage & DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT) != 0)
        out |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    return out != 0 ? out : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
}


static bool _vklite_format_has_depth(uint32_t format)
{
    switch ((VkFormat)format)
    {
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


/**
 * Convert a DRP2 sample count to a Vulkan sample count flag.
 *
 * @param sample_count raster sample count, with 0 treated as 1
 * @return Vulkan sample-count flag
 */
VkSampleCountFlagBits _vklite_sample_count(uint32_t sample_count)
{
    switch (sample_count)
    {
    case 2:
        return VK_SAMPLE_COUNT_2_BIT;
    case 4:
        return VK_SAMPLE_COUNT_4_BIT;
    case 8:
        return VK_SAMPLE_COUNT_8_BIT;
    case 16:
        return VK_SAMPLE_COUNT_16_BIT;
    case 1:
    case 0:
    default:
        return VK_SAMPLE_COUNT_1_BIT;
    }
}



static VkImageUsageFlags _vklite_texture_usage_for_format(uint32_t usage, uint32_t format)
{
    VkImageUsageFlags out = _vklite_texture_usage(usage);
    if ((usage & DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT) != 0 &&
        _vklite_format_has_depth(format))
    {
        out &= (VkImageUsageFlags)(~(VkImageUsageFlags)VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        out |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    }
    return out;
}


/**
 * Destroy a partially-created vklite object and return a validation failure.
 *
 * @param object vklite object slot to clean up
 * @param code validation failure code
 * @param command_index command index used for validation reporting
 * @return DRP2 validation failure result
 */
DvzDrp2ValidationResult _vklite_fail_destroy_object(
    Drp2VkliteObject* object, DvzDrp2ValidationCode code, uint32_t command_index)
{
    _vklite_destroy_object(object);
    return _drp2_fail(code, command_index);
}



static DvzDrp2ValidationResult _vklite_create_buffer(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index)
{
    ANN(state);
    ANN(command);

    Drp2VkliteObject* previous = _vklite_find(state, command->u.create_buffer.id);
    if (previous != NULL)
    {
        if (previous->kind != DRP2_OBJECT_BUFFER)
            return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    }

    Drp2VkliteObject replacement = {
        .id = command->u.create_buffer.id, .kind = DRP2_OBJECT_BUFFER};
    DvzBuffer* buffer =
        _drp2_test_allocation_fail(state->runtime, DRP2_TEST_ALLOC_BUFFER_WRAPPER)
            ? NULL
            : dvz_buffer_create_wrapper();
    if (buffer == NULL)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    replacement.buffer = buffer;

    dvz_buffer(state->runtime->device, state->runtime->allocator, buffer);
    dvz_buffer_size(buffer, command->u.create_buffer.size);
    dvz_buffer_usage(buffer, _vklite_buffer_usage(command->u.create_buffer.usage));
    dvz_buffer_flags(buffer, _vklite_buffer_alloc_flags(command->u.create_buffer.usage));
    if (dvz_buffer_create(buffer) != 0)
        return _vklite_fail_destroy_object(
            &replacement, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);

    if (previous == NULL)
    {
        Drp2VkliteObject* object =
            _vklite_add(state, command->u.create_buffer.id, DRP2_OBJECT_BUFFER);
        if (object == NULL)
            return _vklite_fail_destroy_object(
                &replacement, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        *object = replacement;
        return _drp2_ok();
    }

    // Pending recordings may still read the previous buffer; keep it until all of them finish.
    const uint64_t retire_after = _vklite_retirement_generation(state);
    if (retire_after != 0)
    {
        if (state->count == UINT32_MAX)
            return _vklite_fail_destroy_object(
                &replacement, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        if (!_vklite_deferred_reserve(state, state->count + 1))
            return _vklite_fail_destroy_object(
                &replacement, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    }
    else if (!_vklite_quiescent_proof(state))
        return _vklite_fail_destroy_object(
            &replacement, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);

    Drp2VkliteObject retired = *previous;
    *previous = replacement;
    DvzDrp2ValidationResult result = _vklite_refresh_dependent_bind_groups(
        state, command->u.create_buffer.id, command_index);
    if (!result.ok)
    {
        *previous = retired;
        _vklite_destroy_object(&replacement);
        return result;
    }

    if (retire_after != 0)
    {
        bool deferred = _vklite_defer_destroy_object(state, &retired, retire_after);
        ASSERT(deferred);
    }
    else
        _vklite_destroy_object(&retired);
    return _drp2_ok();
}


static DvzDrp2ValidationResult _vklite_create_texture(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index)
{
    ANN(state);
    ANN(command);
    Drp2VkliteObject* previous = _vklite_find(state, command->u.create_texture.id);
    bool replaced = false;
    if (previous != NULL)
    {
        if (previous->kind != DRP2_OBJECT_TEXTURE)
            return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        replaced = true;
        const uint64_t retire_after = _vklite_retirement_generation(state);
        if (retire_after != 0)
        {
            if (!_vklite_defer_destroy_object(state, previous, retire_after))
                return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        }
        else
            _vklite_destroy_object_slot(state, previous);
    }

    Drp2VkliteObject* object =
        _vklite_add(state, command->u.create_texture.id, DRP2_OBJECT_TEXTURE);
    if (object == NULL)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);

    DvzImages* images = dvz_images_create_wrapper();
    if (images == NULL)
        return _vklite_fail_destroy_object(
            object, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    object->images = images;

    uint32_t depth = command->u.create_texture.depth > 1 ? command->u.create_texture.depth : 1;
    VkFormat format = command->u.create_texture.format != 0 ?
                          (VkFormat)command->u.create_texture.format :
                          VK_FORMAT_R8G8B8A8_UNORM;
    VkImageType img_type = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    dvz_images(state->runtime->device, state->runtime->allocator, img_type, 1, images);
    dvz_images_format(images, format);
    dvz_images_size(
        images, command->u.create_texture.width, command->u.create_texture.height, depth);
    dvz_images_mip(images, 1);
    dvz_images_layers(images, 1);
    dvz_images_samples(images, _vklite_sample_count(command->u.create_texture.sample_count));
    dvz_images_usage(
        images, _vklite_texture_usage_for_format(command->u.create_texture.usage, format));
    if (dvz_images_create(images) != 0)
        return _vklite_fail_destroy_object(
            object, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);

    if ((command->u.create_texture.usage &
         (DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING |
          DVZ_DRP2_TEXTURE_USAGE_STORAGE_BINDING |
          DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT)) != 0)
    {
        DvzImageViews* views = dvz_image_views_create_wrapper();
        if (views == NULL)
            return _vklite_fail_destroy_object(
                object, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        object->views = views;
        dvz_image_views(images, views);
        dvz_image_views_type(
            views, depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D);
        if (_vklite_format_has_depth(format))
            dvz_image_views_aspect(views, VK_IMAGE_ASPECT_DEPTH_BIT);
        dvz_image_views_create(views);
        if (dvz_image_views_handle(views, 0) == VK_NULL_HANDLE)
            return _vklite_fail_destroy_object(
                object, DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    }

    object->image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    object->texture_access = DRP2_TEXTURE_ACCESS_NONE;
    object->usage = command->u.create_texture.usage;
    object->format = (uint32_t)format;
    object->width = command->u.create_texture.width;
    object->height = command->u.create_texture.height;
    object->depth = depth;
    object->sample_count =
        command->u.create_texture.sample_count != 0 ? command->u.create_texture.sample_count : 1;
    if (replaced)
    {
        DvzDrp2ValidationResult result = _vklite_refresh_dependent_bind_groups(
            state, command->u.create_texture.id, command_index);
        if (!result.ok)
            return result;
    }
    return _drp2_ok();
}



/**
 * Retire a borrowed frame target's previous depth attachment after its recording finishes.
 *
 * @param state vklite runtime state
 * @param object borrowed frame target object that owns the depth attachment pointers
 * @return whether the previous depth attachment was retired
 */
bool _vklite_retire_frame_target_depth(
    Drp2VkliteState* state, Drp2VkliteObject* object)
{
    ANN(state);
    ANN(object);
    if (object->depth_images == NULL && object->depth_views == NULL)
        return true;

    Drp2VkliteObject retired = {0};
    retired.kind = DRP2_OBJECT_TEXTURE;
    retired.depth_images = object->depth_images;
    retired.depth_views = object->depth_views;
    object->depth_images = NULL;
    object->depth_views = NULL;

    // A nonzero generation is still pending: finished generations were cleared on retirement.
    const uint64_t previous_generation = object->frame_generation;
    if (previous_generation != 0)
    {
        if (_vklite_defer_destroy_object(state, &retired, previous_generation))
            return true;
        object->depth_images = retired.depth_images;
        object->depth_views = retired.depth_views;
        return false;
    }

    _vklite_destroy_object(&retired);
    return true;
}



/**
 * Attach a borrowed frame image as a vklite texture object.
 *
 * Every fallible step runs before the target object changes, so a failed attach leaves the
 * previous target, its depth and the deferred list unchanged.
 *
 * @param runtime the DRP2 runtime
 * @param texture_id the DRP2 texture id
 * @param frame the borrowed stream frame
 * @param generation recording generation that the next execute records into
 * @return true when the frame target was attached
 */
bool _vklite_attach_frame_target(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame, uint64_t generation)
{
    ANN(runtime);
    if (generation == 0 || !_drp2_frame_target_valid(texture_id, frame))
        return false;

    if (runtime->vklite_state == NULL)
    {
        runtime->vklite_state = (Drp2VkliteState*)dvz_calloc(1, sizeof(Drp2VkliteState));
        if (runtime->vklite_state == NULL)
            return false;
        runtime->vklite_state->runtime = runtime;
    }
    // Completion belongs to the frame owner. Attaching another recording does not prove that
    // earlier borrowed command buffers have finished, so retain their deferred resources here.
    Drp2VkliteObject* existing = _vklite_find(runtime->vklite_state, texture_id);
    if (existing != NULL && (existing->kind != DRP2_OBJECT_TEXTURE ||
                             (!existing->destroyed && !existing->borrowed_frame_target)))
        return false;
    // Reserve the previous depth retirement before any change, so retirement cannot fail later.
    if (!_vklite_deferred_reserve(runtime->vklite_state, 1))
        return false;

    DvzImages* images = dvz_images_create_wrapper();
    if (images == NULL)
        return false;
    dvz_images_wrap(runtime->device, runtime->allocator, VK_IMAGE_TYPE_2D, frame->image, images);
    dvz_images_format(images, frame->color_format);
    dvz_images_size(images, frame->extent.width, frame->extent.height, 1);

    Drp2VkliteObject* object = existing;
    if (object == NULL)
        object = _vklite_add(runtime->vklite_state, texture_id, DRP2_OBJECT_TEXTURE);
    if (object == NULL)
    {
        dvz_images_free(images);
        return false;
    }

    bool depth_retired = _vklite_retire_frame_target_depth(runtime->vklite_state, object);
    ASSERT(depth_retired);
    object->depth_image = VK_NULL_HANDLE;
    object->depth_image_view = VK_NULL_HANDLE;
    object->borrowed_frame_depth = false;

    if (object->views != NULL)
    {
        dvz_image_views_destroy(object->views);
        dvz_image_views_free(object->views);
        object->views = NULL;
    }
    object->image_view = VK_NULL_HANDLE;
    if (object->images != NULL)
    {
        dvz_images_destroy(object->images);
        dvz_images_free(object->images);
        object->images = NULL;
    }

    object->images = images;
    object->image_layout = frame->image_layout;
    object->texture_access = DRP2_TEXTURE_ACCESS_COLOR_ATTACHMENT;
    object->command_buffer = frame->command_buffer;
    object->frame_generation = generation;
    object->image_view = frame->image_view;
    object->width = frame->extent.width;
    object->height = frame->extent.height;
    object->format = (uint32_t)frame->color_format;
    object->usage = DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT;
    if ((frame->usage & DVZ_STREAM_FRAME_USAGE_COPY_SRC) != 0)
        object->usage |= DVZ_DRP2_TEXTURE_USAGE_COPY_SRC;
    if ((frame->usage & DVZ_STREAM_FRAME_USAGE_COPY_DST) != 0)
        object->usage |= DVZ_DRP2_TEXTURE_USAGE_COPY_DST;
    object->sample_count = 1;
    object->borrowed_frame_target = true;
    if (
        frame->depth_valid && frame->depth_image_borrowed && frame->depth_view_borrowed &&
        frame->depth_image != VK_NULL_HANDLE && frame->depth_view != VK_NULL_HANDLE)
    {
        object->depth_image = frame->depth_image;
        object->depth_image_view = frame->depth_view;
        object->depth_image_layout = frame->depth_layout;
        object->depth_texture_access = DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT;
        object->borrowed_frame_depth = true;
    }
    object->destroyed = false;
    runtime->vklite_state->active_borrowed_command_buffer = frame->command_buffer;
    runtime->vklite_state->active_generation = generation;
    return true;
}


/**
 * Create an owned command-buffer wrapper for immediate DRP2 runtime work.
 *
 * @param device the borrowed Vulkan device wrapper
 * @return owned command-buffer wrapper, or NULL on failure
 */
DvzCommands* _vklite_owned_commands_create(DvzDevice* device)
{
    ANN(device);

    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    if (queue == NULL)
        return NULL;

    DvzCommands* cmds = dvz_commands_create_wrapper();
    if (cmds == NULL)
        return NULL;

    dvz_commands(device, queue, 1, cmds);
    if (dvz_commands_count(cmds) == 0 || dvz_commands_handle(cmds) == VK_NULL_HANDLE)
    {
        dvz_commands_free(cmds);
        return NULL;
    }
    return cmds;
}


/**
 * Destroy an owned DRP2 command-buffer wrapper.
 *
 * @param cmds owned command-buffer wrapper to destroy and free
 */
void _vklite_owned_commands_destroy(DvzCommands* cmds)
{
    if (cmds == NULL)
        return;
    dvz_commands_destroy(cmds);
    dvz_commands_free(cmds);
}



/**
 * Order immediate DRP2 work against earlier and later work on the same main queue.
 *
 * These conservative scopes preserve GPU resource dependencies across owned submissions and
 * borrowed canvas submissions without idling unrelated queues. Cross-queue handoffs still require
 * their explicit semaphore and ownership-transfer contracts.
 *
 * @param cmds owned command buffer currently recording outside a render pass
 */
static void _vklite_commands_barrier(DvzCommands* cmds)
{
    ANN(cmds);
    DvzBarriers barriers = {0};
    dvz_barriers(&barriers);
    DvzBarrierMemory* memory = dvz_barriers_memory(&barriers);
    ANN(memory);
    dvz_barrier_memory_stage(
        memory, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    dvz_barrier_memory_access(
        memory, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT,
        VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
    dvz_cmd_barriers(cmds, &barriers);
}



/**
 * Begin owned immediate DRP2 commands after dependencies on preceding main-queue work.
 *
 * @param cmds owned command-buffer wrapper; never a borrowed frame wrapper
 * @return 0 on success, non-zero on command-buffer state or Vulkan failure
 */
int _vklite_owned_commands_begin(DvzCommands* cmds)
{
    ANN(cmds);
    int result = dvz_cmd_begin_result(cmds);
    if (result != 0)
        return result;
    _vklite_commands_barrier(cmds);
    return 0;
}



/**
 * End owned immediate DRP2 commands with dependencies for subsequent main-queue work.
 *
 * The caller must have begun this owned wrapper and ended any active rendering scope.
 * This barrier covers device accesses; host readback requires its own host access dependency.
 *
 * @param cmds owned command-buffer wrapper currently recording outside a render pass
 * @return 0 on success, non-zero on command-buffer state or Vulkan failure
 */
int _vklite_owned_commands_end(DvzCommands* cmds)
{
    ANN(cmds);
    _vklite_commands_barrier(cmds);
    return dvz_cmd_end_result(cmds);
}



/**
 * Wrap a borrowed frame command buffer that is already recording.
 *
 * DRP2 may record commands into the returned wrapper, but must not begin, end,
 * reset, submit, or destroy the borrowed command buffer.
 *
 * @param device the borrowed Vulkan device wrapper
 * @param command_buffer borrowed recording command buffer
 * @return borrowed command-buffer wrapper, or NULL on failure
 */
DvzCommands*
_vklite_borrowed_frame_commands_create(DvzDevice* device, VkCommandBuffer command_buffer)
{
    ANN(device);
    if (command_buffer == VK_NULL_HANDLE)
        return NULL;

    DvzCommands* cmds = dvz_commands_create_wrapper();
    if (cmds == NULL)
        return NULL;

    dvz_commands_wrap_borrowed_recording(device, command_buffer, cmds);
    return cmds;
}


/**
 * Free a borrowed frame command-buffer wrapper without touching the Vulkan command buffer.
 *
 * @param cmds borrowed command-buffer wrapper to free
 */
void _vklite_borrowed_frame_commands_free(DvzCommands* cmds)
{
    dvz_commands_free(cmds);
}


/**
 * End and submit an owned vklite command buffer, surfacing Vulkan failures to DRP2.
 *
 * @param cmds owned command-buffer wrapper
 * @param command_index command index used for validation reporting
 * @return DRP2 validation result
 */
DvzDrp2ValidationResult
_vklite_owned_commands_end_submit(DvzCommands* cmds, uint32_t command_index)
{
    ANN(cmds);
    if (_vklite_owned_commands_end(cmds) != 0)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    if (dvz_cmd_submit_result(cmds) != 0)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    return _drp2_ok();
}


/**
 * Select the active borrowed frame recording, or begin synchronous owned commands.
 *
 * Invoke outside rendering. Only the active frame scope authorizes borrowed recording; earlier
 * generations may already be submitted and never authorize new commands.
 *
 * @param state backend state
 * @param borrowed output indicating owner-managed command-buffer lifetime
 * @return recording wrapper, or NULL on failure
 */
DvzCommands* _vklite_commands_begin(Drp2VkliteState* state, bool* borrowed)
{
    ANN(state);
    ANN(borrowed);
    *borrowed = state->active_borrowed_command_buffer != VK_NULL_HANDLE;
    DvzCommands* cmds = *borrowed
                            ? _vklite_borrowed_frame_commands_create(
                                  state->runtime->device, state->active_borrowed_command_buffer)
                            : _vklite_owned_commands_create(state->runtime->device);
    if (cmds == NULL)
        return NULL;
    if (*borrowed)
        _vklite_commands_barrier(cmds);
    else if (_vklite_owned_commands_begin(cmds) != 0)
    {
        _vklite_owned_commands_destroy(cmds);
        return NULL;
    }
    return cmds;
}



/**
 * Publish commands to later main-queue accesses, submitting only an owned recording.
 *
 * @param cmds recording wrapper outside rendering
 * @param borrowed whether the frame owner retains recording and submission responsibility
 * @param command_index DRP2 command index for error reporting
 * @return backend validation result
 */
DvzDrp2ValidationResult _vklite_commands_end_submit(
    DvzCommands* cmds, bool borrowed, uint32_t command_index)
{
    ANN(cmds);
    if (!borrowed)
        return _vklite_owned_commands_end_submit(cmds, command_index);
    _vklite_commands_barrier(cmds);
    return _drp2_ok();
}



/**
 * Release a recording wrapper without changing a borrowed owner's Vulkan lifecycle.
 *
 * @param cmds recording wrapper, or NULL
 * @param borrowed whether the wrapped command buffer belongs to the frame owner
 */
void _vklite_commands_destroy(DvzCommands* cmds, bool borrowed)
{
    if (borrowed)
        _vklite_borrowed_frame_commands_free(cmds);
    else
        _vklite_owned_commands_destroy(cmds);
}



static DvzDrp2ValidationResult _vklite_destroy_backend_object(
    Drp2VkliteState* state, uint64_t id, Drp2ObjectKind kind, uint32_t command_index)
{
    ANN(state);
    Drp2VkliteObject* object = _vklite_find(state, id);
    if (object == NULL || object->kind != kind)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    const uint64_t retire_after = _vklite_retirement_generation(state);
    if (retire_after != 0)
    {
        if (!_vklite_deferred_reserve(state, 1) ||
            !_vklite_defer_destroy_object(state, object, retire_after))
            return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        return _drp2_ok();
    }
    else if (kind == DRP2_OBJECT_BUFFER && state->runtime != NULL &&
             state->runtime->device != NULL)
    {
        if (!_vklite_quiescent_proof(state))
            return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    }
    _vklite_destroy_object_slot(state, object);
    return _drp2_ok();
}


/**
 * Destroy a vklite shader module object by DRP2 object id.
 *
 * @param state vklite runtime state
 * @param id DRP2 shader module object id
 * @param command_index command index used for validation reporting
 * @return DRP2 validation result
 */
static DvzDrp2ValidationResult _vklite_destroy_shader_module(
    Drp2VkliteState* state, uint64_t id, uint32_t command_index)
{
    ANN(state);
    Drp2VkliteObject* object = _vklite_find(state, id);
    if (object == NULL)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    if (object->kind != DRP2_OBJECT_SHADER_VERTEX &&
        object->kind != DRP2_OBJECT_SHADER_FRAGMENT &&
        object->kind != DRP2_OBJECT_SHADER_COMPUTE)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
    const uint64_t retire_after = _vklite_retirement_generation(state);
    if (retire_after != 0)
    {
        if (!_vklite_deferred_reserve(state, 1) ||
            !_vklite_defer_destroy_object(state, object, retire_after))
            return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, command_index);
        return _drp2_ok();
    }
    _vklite_destroy_object_slot(state, object);
    return _drp2_ok();
}


DvzDrp2ValidationResult
_vklite_execute(DvzDrp2Runtime* runtime, const DvzDrp2CommandStream* stream)
{
    ANN(runtime);
    ANN(stream);
    if (runtime->vklite_state == NULL)
    {
        runtime->vklite_state = (Drp2VkliteState*)dvz_calloc(1, sizeof(Drp2VkliteState));
        ANN(runtime->vklite_state);
    }

    Drp2VkliteState* state = runtime->vklite_state;
    state->runtime = runtime;
    DvzDrp2ValidationResult result = _drp2_ok();

    for (uint32_t i = 0; i < stream->count; i++)
    {
        const DvzDrp2Command* command = &stream->commands[i];
        switch (command->type)
        {
        case DVZ_DRP2_COMMAND_CREATE_BUFFER:
            result = _vklite_create_buffer(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_BUFFER:
            result = _vklite_destroy_backend_object(
                state, command->u.destroy_buffer.buffer_id, DRP2_OBJECT_BUFFER, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_TEXTURE:
            result = _vklite_create_texture(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_TEXTURE:
            result = _vklite_destroy_backend_object(
                state, command->u.destroy_texture.texture_id, DRP2_OBJECT_TEXTURE, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_SHADER_MODULE:
            result = _vklite_create_shader_module(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_SHADER_MODULE:
            result = _vklite_destroy_shader_module(
                state, command->u.destroy_shader_module.shader_module_id, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_RENDER_PIPELINE:
            result = _vklite_create_render_pipeline(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_COMPUTE_PIPELINE:
            result = _vklite_create_compute_pipeline(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_RENDER_PIPELINE:
            result = _vklite_destroy_backend_object(
                state, command->u.destroy_render_pipeline.render_pipeline_id,
                DRP2_OBJECT_RENDER_PIPELINE, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_COMPUTE_PIPELINE:
            result = _vklite_destroy_backend_object(
                state, command->u.destroy_compute_pipeline.compute_pipeline_id,
                DRP2_OBJECT_COMPUTE_PIPELINE, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_SAMPLER:
            result = _vklite_create_sampler(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_BIND_GROUP_LAYOUT:
            result = _vklite_create_bind_group_layout(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_BIND_GROUP_LAYOUT:
            result = _vklite_destroy_backend_object(
                state, command->u.destroy_bind_group_layout.bind_group_layout_id,
                DRP2_OBJECT_BIND_GROUP_LAYOUT, i);
            break;
        case DVZ_DRP2_COMMAND_CREATE_BIND_GROUP:
            result = _vklite_create_bind_group(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DESTROY_BIND_GROUP:
            result = _vklite_destroy_backend_object(
                state, command->u.destroy_bind_group.bind_group_id, DRP2_OBJECT_BIND_GROUP, i);
            break;
        case DVZ_DRP2_COMMAND_WRITE_BUFFER:
            result = _vklite_write_buffer(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_WRITE_TEXTURE:
            result = _vklite_write_texture(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_COPY_BUFFER_TO_BUFFER:
            result = _vklite_copy_buffer_to_buffer(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_COPY_BUFFER_TO_TEXTURE:
            result = _vklite_copy_buffer_to_texture(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_COPY_TEXTURE_TO_BUFFER:
            result = _vklite_copy_texture_to_buffer(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_COPY_TEXTURE_TO_TEXTURE:
            result = _vklite_copy_texture_to_texture(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS:
            result = _vklite_begin_render_pass(state, stream, command, i);
            break;
        case DVZ_DRP2_COMMAND_BEGIN_COMPUTE_PASS:
            result = _vklite_begin_compute_pass(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_SET_VIEWPORT:
            result = _vklite_set_viewport(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_SET_SCISSOR:
            result = _vklite_set_scissor(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_SET_PIPELINE:
            result = _vklite_set_pipeline(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_SET_VERTEX_BUFFER:
            result = _vklite_set_vertex_buffer(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_SET_INDEX_BUFFER:
            result = _vklite_set_index_buffer(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_SET_BIND_GROUP:
            result = _vklite_set_bind_group(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DRAW:
            result = _vklite_draw(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DRAW_INDEXED:
            result = _vklite_draw_indexed(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_DISPATCH_WORKGROUPS:
            result = _vklite_dispatch_workgroups(state, command, i);
            break;
        case DVZ_DRP2_COMMAND_END_RENDER_PASS:
            result = _vklite_end_render_pass(state, command->u.end_render_pass.pass_id, i);
            break;
        case DVZ_DRP2_COMMAND_END_COMPUTE_PASS:
            result = _vklite_end_compute_pass(state, command->u.end_compute_pass.pass_id, i);
            break;
        case DVZ_DRP2_COMMAND_RESOURCE_BARRIER:
            result = _vklite_resource_barrier(state, command, i);
            break;
        default:
            result = _drp2_ok();
            break;
        }

        if (!result.ok)
            break;
    }

    if (!result.ok)
    {
        // The canvas still owns finalization/submission of this recording on stream failure.
        // Close dynamic rendering so its final image barriers remain legal. Transient depth
        // was transferred to deferred ownership before BeginRendering and stays alive.
        for (uint32_t i = state->count; i > 0; i--)
        {
            Drp2VkliteObject* pass = &state->objects[i - 1];
            if (pass->destroyed ||
                (pass->kind != DRP2_OBJECT_RENDER_PASS &&
                 pass->kind != DRP2_OBJECT_COMPUTE_PASS) ||
                !pass->borrowed_commands || pass->commands == NULL)
                continue;
            if (pass->rendering_active)
            {
                dvz_cmd_rendering_end(pass->commands);
                pass->rendering_active = false;
            }
            _vklite_destroy_object_slot(state, pass);
        }
    }
    state->active_borrowed_command_buffer = VK_NULL_HANDLE;
    state->active_generation = 0;
    return result;
}
#endif
