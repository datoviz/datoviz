/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 vklite runtime objects                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "../vk/_device.h"
#include "../vklite/_commands.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_overflow.h"
#include "_runtime.h"
#include "datoviz/vk/device.h"



#if DVZ_DRP2_HAS_VKLITE
/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Ensure deferred-destruction storage can append one more retired backend object.
 *
 * @param state vklite runtime state
 * @return whether append capacity is available
 */
static bool _vklite_deferred_ensure_capacity(Drp2VkliteState* state)
{
    ANN(state);
    if (state->deferred == NULL || state->deferred_capacity == 0)
    {
        uint32_t capacity = 8;
        Drp2DeferredDestroy* deferred =
            (Drp2DeferredDestroy*)dvz_calloc(capacity, sizeof(Drp2DeferredDestroy));
        if (deferred == NULL)
            return false;
        state->deferred = deferred;
        state->deferred_capacity = capacity;
        return true;
    }
    if (state->deferred_count < state->deferred_capacity)
        return true;
    if (state->deferred_capacity > UINT32_MAX / 2)
        return false;

    uint32_t capacity = 2 * state->deferred_capacity;
    Drp2DeferredDestroy* deferred = (Drp2DeferredDestroy*)dvz_realloc(
        state->deferred, (uint64_t)capacity * sizeof(Drp2DeferredDestroy));
    if (deferred == NULL)
        return false;

    dvz_memset(
        deferred + state->deferred_capacity,
        (uint64_t)(capacity - state->deferred_capacity) * sizeof(Drp2DeferredDestroy), 0,
        (uint64_t)(capacity - state->deferred_capacity) * sizeof(Drp2DeferredDestroy));
    state->deferred = deferred;
    state->deferred_capacity = capacity;
    return true;
}



/**
 * Reserve storage for a batch of deferred backend-object retirements.
 *
 * @param state vklite runtime state
 * @param additional_count number of additional retirements to reserve
 * @return whether the requested capacity is available
 */
bool _vklite_deferred_reserve(Drp2VkliteState* state, uint32_t additional_count)
{
    ANN(state);
    if (additional_count > UINT32_MAX - state->deferred_count)
        return false;
    uint32_t required = state->deferred_count + additional_count;
    if (required <= state->deferred_capacity)
        return true;

    if (_drp2_test_allocation_fail(state->runtime, DRP2_TEST_ALLOC_DEFERRED_RESERVE))
        return false;

    uint32_t capacity = state->deferred_capacity > 0 ? state->deferred_capacity : 8;
    while (capacity < required)
    {
        if (capacity > UINT32_MAX / 2)
            return false;
        capacity *= 2;
    }

    Drp2DeferredDestroy* deferred = (Drp2DeferredDestroy*)dvz_realloc(
        state->deferred, (uint64_t)capacity * sizeof(Drp2DeferredDestroy));
    if (deferred == NULL)
        return false;
    dvz_memset(
        deferred + state->deferred_capacity,
        (uint64_t)(capacity - state->deferred_capacity) * sizeof(Drp2DeferredDestroy), 0,
        (uint64_t)(capacity - state->deferred_capacity) * sizeof(Drp2DeferredDestroy));
    state->deferred = deferred;
    state->deferred_capacity = capacity;
    return true;
}


/**
 * Remove destroyed objects from the end of a vklite object table.
 *
 * @param state vklite runtime state
 */
static void _vklite_trim_destroyed_tail(Drp2VkliteState* state)
{
    ANN(state);
    while (state->count > 0 && state->objects[state->count - 1].destroyed)
    {
        state->count--;
        dvz_memset(
            &state->objects[state->count], sizeof(Drp2VkliteObject), 0,
            sizeof(Drp2VkliteObject));
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Ensure vklite object storage can append one more object.
 *
 * @param state vklite runtime state
 * @return whether append capacity is available
 */
bool _vklite_ensure_capacity(Drp2VkliteState* state)
{
    ANN(state);
    if (state->objects == NULL || state->capacity == 0)
    {
        state->capacity = DVZ_DRP2_RUNTIME_INITIAL_OBJECT_CAPACITY;
        state->objects = (Drp2VkliteObject*)dvz_calloc(
            state->capacity, sizeof(Drp2VkliteObject));
        return state->objects != NULL;
    }
    if (state->count < state->capacity)
        return true;

    if (state->capacity > UINT32_MAX / 2)
        return false;
    uint32_t capacity = state->capacity * 2;
    uint64_t bytes = 0;
    if (_dvz_mul_u64_overflows(capacity, sizeof(Drp2VkliteObject), &bytes))
        return false;

    Drp2VkliteObject* objects = (Drp2VkliteObject*)dvz_realloc(state->objects, bytes);
    if (objects == NULL)
        return false;

    state->capacity = capacity;
    state->objects = objects;
    return true;
}



/**
 * Find a live vklite object by DRP2 id.
 *
 * @param state vklite runtime state
 * @param id DRP2 object id
 * @return matching live object, or NULL when not found
 */
Drp2VkliteObject* _vklite_find(Drp2VkliteState* state, uint64_t id)
{
    ANN(state);
    for (uint32_t i = state->count; i > 0; i--)
    {
        Drp2VkliteObject* object = &state->objects[i - 1];
        if (object->id == id && !object->destroyed)
            return object;
    }
    return NULL;
}



/**
 * Add or reuse a vklite object slot.
 *
 * @param state vklite runtime state
 * @param id DRP2 object id
 * @param kind object kind to assign
 * @return initialized object slot, or NULL on allocation failure
 */
Drp2VkliteObject* _vklite_add(Drp2VkliteState* state, uint64_t id, Drp2ObjectKind kind)
{
    ANN(state);
    for (uint32_t i = 0; i < state->count; i++)
    {
        if (state->objects[i].destroyed)
        {
            Drp2VkliteObject* object = &state->objects[i];
            dvz_memset(object, sizeof(Drp2VkliteObject), 0, sizeof(Drp2VkliteObject));
            object->id = id;
            object->kind = kind;
            return object;
        }
    }

    if (!_vklite_ensure_capacity(state))
        return NULL;

    Drp2VkliteObject* object = &state->objects[state->count++];
    dvz_memset(object, sizeof(Drp2VkliteObject), 0, sizeof(Drp2VkliteObject));
    object->id = id;
    object->kind = kind;
    return object;
}



/**
 * Destroy resources owned by one vklite object slot.
 *
 * @param object vklite object slot to destroy
 */
void _vklite_destroy_object(Drp2VkliteObject* object)
{
    if (object == NULL || object->destroyed)
        return;
    if (object->buffer != NULL)
    {
        if (!object->borrowed_buffer)
        {
            dvz_buffer_destroy(object->buffer);
            dvz_buffer_free(object->buffer);
        }
        object->buffer = NULL;
    }
    if (object->commands != NULL)
    {
        if (!object->borrowed_commands)
            _vklite_owned_commands_destroy(object->commands);
        else
            _vklite_borrowed_frame_commands_free(object->commands);
        object->commands = NULL;
    }
    if (object->rendering != NULL)
    {
        dvz_rendering_free(object->rendering);
        object->rendering = NULL;
    }
    if (object->depth_views != NULL)
    {
        dvz_image_views_destroy(object->depth_views);
        dvz_image_views_free(object->depth_views);
        object->depth_views = NULL;
    }
    if (object->depth_images != NULL)
    {
        dvz_images_destroy(object->depth_images);
        dvz_images_free(object->depth_images);
        object->depth_images = NULL;
    }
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
    if (object->combined_pipeline_layout != VK_NULL_HANDLE &&
        object->combined_layout_device != VK_NULL_HANDLE)
    {
        vkDestroyPipelineLayout(
            object->combined_layout_device, object->combined_pipeline_layout, NULL);
        object->combined_pipeline_layout = VK_NULL_HANDLE;
    }
    if (object->graphics != NULL)
    {
        dvz_graphics_destroy(object->graphics);
        dvz_graphics_free(object->graphics);
        object->graphics = NULL;
    }
    if (object->compute != NULL)
    {
        dvz_compute_destroy(object->compute);
        dvz_compute_free(object->compute);
        object->compute = NULL;
    }
    if (object->slots != NULL && !object->borrowed_slots)
    {
        dvz_slots_destroy(object->slots);
        dvz_slots_free(object->slots);
        object->slots = NULL;
    }
    if (object->descriptors != NULL)
    {
        dvz_descriptors_free(object->descriptors);
        object->descriptors = NULL;
    }
    if (object->sampler != NULL)
    {
        dvz_sampler_destroy(object->sampler);
        dvz_sampler_free(object->sampler);
        object->sampler = NULL;
    }
    if (object->shader != NULL)
    {
        dvz_shader_destroy(object->shader);
        dvz_shader_free(object->shader);
        object->shader = NULL;
    }
    object->destroyed = true;
}


/**
 * Destroy resources owned by one vklite object table slot and trim trailing destroyed slots.
 *
 * @param state vklite runtime state
 * @param object vklite object slot to destroy
 */
void _vklite_destroy_object_slot(Drp2VkliteState* state, Drp2VkliteObject* object)
{
    ANN(state);
    ANN(object);
    // An owned pass whose queue wait failed may still execute: keep it and its resources.
    if (!object->destroyed && object->commands != NULL && !object->borrowed_commands &&
        _dvz_commands_completion_unknown(object->commands) &&
        !_vklite_retain_unproven(state, object))
    {
        log_error("leaking a DRP2 pass whose submitted work has unproven completion");
        dvz_memset(object, sizeof(Drp2VkliteObject), 0, sizeof(Drp2VkliteObject));
        object->destroyed = true;
    }
    _vklite_destroy_object(object);
    _vklite_trim_destroyed_tail(state);
}



/**
 * Return the image view associated with a vklite texture object.
 *
 * @param object vklite texture object
 * @return Vulkan image view handle, or VK_NULL_HANDLE when unavailable
 */
VkImageView _vklite_object_image_view(const Drp2VkliteObject* object)
{
    if (object == NULL)
        return VK_NULL_HANDLE;
    if (object->borrowed_frame_target && object->image_view != VK_NULL_HANDLE)
        return object->image_view;
    if (object->views == NULL)
        return VK_NULL_HANDLE;
    return dvz_image_views_handle(object->views, 0);
}



/**
 * Destroy one deferred object after its completion is proven or device loss permits teardown.
 *
 * @param deferred deferred record whose object to destroy
 */
static void _vklite_destroy_deferred(Drp2DeferredDestroy* deferred)
{
    ANN(deferred);
    // Callers hold a checked wait proof, so unproven owned commands may now be freed.
    if (deferred->generation == DRP2_UNPROVEN_GENERATION && !deferred->object.borrowed_commands)
        _dvz_commands_completion_proven(deferred->object.commands);
    _vklite_destroy_object(&deferred->object);
}



/**
 * Destroy all vklite runtime objects and deferred objects.
 *
 * @param state vklite runtime state to clean up
 */
void _vklite_state_cleanup(Drp2VkliteState* state)
{
    if (state == NULL)
        return;
    for (uint32_t i = state->deferred_count; i > 0; i--)
        _vklite_destroy_deferred(&state->deferred[i - 1]);
    dvz_free(state->deferred);
    state->deferred = NULL;
    state->deferred_capacity = 0;
    state->deferred_count = 0;
    state->active_borrowed_command_buffer = VK_NULL_HANDLE;
    state->active_generation = 0;
    for (uint32_t i = state->count; i > 0; i--)
    {
        _vklite_destroy_object(&state->objects[i - 1]);
    }
    dvz_free(state->objects);
    state->objects = NULL;
    state->capacity = 0;
    state->count = 0;
    state->runtime = NULL;
}



/**
 * Move one backend object into deferred destruction until a recording generation finishes.
 *
 * @param state vklite runtime state
 * @param object backend object to retire later
 * @param generation newest recording generation that may still use the object
 * @return whether the object was queued successfully
 */
bool _vklite_defer_destroy_object(
    Drp2VkliteState* state, Drp2VkliteObject* object, uint64_t generation)
{
    ANN(state);
    ANN(object);
    if (generation == 0)
        return false;
    if (!_vklite_deferred_ensure_capacity(state))
        return false;

    Drp2DeferredDestroy* deferred = &state->deferred[state->deferred_count++];
    deferred->generation = generation;
    deferred->object = *object;
    dvz_memset(object, sizeof(Drp2VkliteObject), 0, sizeof(Drp2VkliteObject));
    object->destroyed = true;
    _vklite_trim_destroyed_tail(state);
    return true;
}



/**
 * Return the generation that replaced or destroyed objects must outlive.
 *
 * Any pending recording up to the newest issued one may refer to a live object, so the object is
 * retired only after every generation up to the newest one is completed or discarded.
 *
 * @param state vklite runtime state
 * @return newest issued generation while any recording is pending, otherwise 0
 */
uint64_t _vklite_retirement_generation(const Drp2VkliteState* state)
{
    ANN(state);
    const DvzDrp2Runtime* runtime = state->runtime;
    if (runtime == NULL || !_drp2_frames_pending(runtime))
        return 0;
    return runtime->frame_latest;
}



/**
 * Release resources whose recordings are all completed or discarded.
 *
 * The caller has advanced the frontier from host declarations: every generation up to `frontier`
 * was completed after host proof or discarded unsubmitted. This function does not wait or inspect
 * Vulkan state, and never touches borrowed images, command buffers or their ownership.
 *
 * @param state vklite runtime state
 * @param frontier newest generation such that it and all earlier ones are finished
 */
void _vklite_retire_generations(Drp2VkliteState* state, uint64_t frontier)
{
    ANN(state);
    if (frontier == 0)
        return;

    for (uint32_t i = 0; i < state->count; i++)
    {
        Drp2VkliteObject* object = &state->objects[i];
        if (object->destroyed || !object->borrowed_frame_target || object->frame_generation == 0 ||
            object->frame_generation > frontier)
            continue;

        // Transient target depth may still be attached when its last recording finishes. Retire it
        // now without allocating a deferred record.
        Drp2VkliteObject depth = {
            .kind = DRP2_OBJECT_TEXTURE,
            .depth_images = object->depth_images,
            .depth_views = object->depth_views,
        };
        object->depth_images = NULL;
        object->depth_views = NULL;
        object->depth_image = VK_NULL_HANDLE;
        object->depth_image_view = VK_NULL_HANDLE;
        object->depth_image_layout = VK_IMAGE_LAYOUT_UNDEFINED;
        object->depth_texture_access = DRP2_TEXTURE_ACCESS_NONE;
        object->borrowed_frame_depth = false;
        object->command_buffer = VK_NULL_HANDLE;
        object->frame_generation = 0;
        _vklite_destroy_object(&depth);
    }

    uint32_t write_idx = 0;
    for (uint32_t i = 0; i < state->deferred_count; i++)
    {
        Drp2DeferredDestroy* deferred = &state->deferred[i];
        if (deferred->generation <= frontier)
        {
            _vklite_destroy_object(&deferred->object);
            dvz_memset(deferred, sizeof(Drp2DeferredDestroy), 0, sizeof(Drp2DeferredDestroy));
            continue;
        }
        if (write_idx != i)
            state->deferred[write_idx] = state->deferred[i];
        write_idx++;
    }
    for (uint32_t i = write_idx; i < state->deferred_count; i++)
    {
        dvz_memset(
            &state->deferred[i], sizeof(Drp2DeferredDestroy), 0, sizeof(Drp2DeferredDestroy));
    }
    state->deferred_count = write_idx;
}



/**
 * Wait for a device to become idle and report whether resources may be released.
 *
 * VK_SUCCESS proves completion of all submitted work. VK_ERROR_DEVICE_LOST permits device-loss
 * teardown. Any other result proves nothing, so callers must keep resources that pending work
 * may use.
 *
 * @param device the device, or NULL when there is no GPU work to wait for
 * @return whether completion is proven or device loss permits teardown
 */
bool _vklite_device_wait_proof(DvzDevice* device)
{
    if (device == NULL)
        return true;
    VkResult res = _dvz_device_wait_result(device);
    if (res == VK_SUCCESS)
        return true;
    if (res == VK_ERROR_DEVICE_LOST)
    {
        log_error("device lost while waiting for DRP2 work; releasing its resources");
        return true;
    }
    log_error("device wait failed (VkResult %d); keeping resources pending work may use", res);
    return false;
}



/**
 * Keep an owned object used by a submission whose completion is unproven.
 *
 * The object is retired only by a checked device wait, through _vklite_flush_deferred(), runtime
 * reset or runtime destroy. Frame frontiers never retire it. Callers that reserve one deferred
 * slot before submitting make retention infallible.
 *
 * @param state vklite runtime state
 * @param object owned object to keep, cleared on success
 * @return whether the object was retained
 */
bool _vklite_retain_unproven(Drp2VkliteState* state, Drp2VkliteObject* object)
{
    ANN(state);
    ANN(object);
    if (!_vklite_deferred_ensure_capacity(state))
        return false;
    Drp2DeferredDestroy* deferred = &state->deferred[state->deferred_count++];
    deferred->generation = DRP2_UNPROVEN_GENERATION;
    deferred->object = *object;
    dvz_memset(object, sizeof(Drp2VkliteObject), 0, sizeof(Drp2VkliteObject));
    object->destroyed = true;
    return true;
}



/**
 * Prove that no submitted work uses runtime objects before an immediate release.
 *
 * Flushes deferred objects when there are any, otherwise waits for the device.
 *
 * @param state vklite runtime state
 * @return false when the device wait failed without device loss
 */
bool _vklite_quiescent_proof(Drp2VkliteState* state)
{
    ANN(state);
    if (state->deferred_count > 0)
        return _vklite_flush_deferred(state);
    return state->runtime == NULL || _vklite_device_wait_proof(state->runtime->device);
}



/**
 * Destroy every deferred backend object after a checked device completion wait.
 *
 * @param state vklite runtime state
 * @return false when the wait failed without device loss; deferred objects are then kept
 */
bool _vklite_flush_deferred(Drp2VkliteState* state)
{
    ANN(state);
    if (state->deferred_count == 0)
        return true;
    if (state->runtime != NULL && !_vklite_device_wait_proof(state->runtime->device))
        return false;
    for (uint32_t i = state->deferred_count; i > 0; i--)
    {
        _vklite_destroy_deferred(&state->deferred[i - 1]);
        state->deferred[i - 1] = (Drp2DeferredDestroy){0};
    }
    state->deferred_count = 0;
    return true;
}
#endif
