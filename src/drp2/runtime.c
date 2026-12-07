/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 runtime semantic validation                                                            */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <stdatomic.h>
#endif
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#if DVZ_DRP2_HAS_VKLITE
#include <volk.h>
#include "../vklite/_buffers.h"
#endif

#include "_alloc.h"
#include "_assertions.h"
#include "_base64.h"
#include "_log.h"
#include "_overflow.h"
#include "_runtime.h"
#include "_stream.h"
#include "datoviz/common/functions.h"
#include "datoviz/vk/gpu_ctx.h"

#if DVZ_DRP2_HAS_VKLITE
#include "datoviz/stream/frame_stream.h"
#include "datoviz/vk/device.h"
#include "datoviz/vklite/buffers.h"
#include "datoviz/vklite/compute.h"
#include "datoviz/vklite/commands.h"
#include "datoviz/vklite/descriptors.h"
#include "datoviz/vklite/graphics.h"
#include "datoviz/vklite/images.h"
#include "datoviz/vklite/rendering.h"
#include "datoviz/vklite/sampler.h"
#include "datoviz/vklite/shader.h"
#include "datoviz/vklite/slots.h"
#include "datoviz/vklite/sync.h"
#endif



/*************************************************************************************************/
/*  Macros                                                                                       */
/*************************************************************************************************/

#ifndef DVZ_DRP2_HAS_VKLITE
#define DVZ_DRP2_HAS_VKLITE 0
#endif



/*************************************************************************************************/
/*  Process state                                                                                */
/*************************************************************************************************/

/* Source of frame-token scopes; a scope is never reused, so tokens cannot match another runtime.
 */
#if defined(_MSC_VER)
__declspec(align(8)) static volatile __int64 _drp2_next_frame_runtime_id = 0;
#else
static atomic_uint_fast64_t _drp2_next_frame_runtime_id = 0;
#endif



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Consume a one-shot allocation failure at a selected internal runtime boundary.
 *
 * @param runtime runtime carrying the test control, or NULL to disable injection
 * @param site allocation boundary being reached
 * @return whether this allocation should fail
 */
bool _drp2_test_allocation_fail(DvzDrp2Runtime* runtime, Drp2TestAllocationSite site)
{
    if (runtime == NULL || site == DRP2_TEST_ALLOC_NONE ||
        runtime->test_alloc_site != site || runtime->test_alloc_fail_at == 0)
        return false;
    runtime->test_alloc_fail_at--;
    if (runtime->test_alloc_fail_at != 0)
        return false;
    runtime->test_alloc_site = DRP2_TEST_ALLOC_NONE;
    return true;
}



#if DVZ_DRP2_HAS_VKLITE
bool _dvz_drp2_runtime_vklite_download_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, uint64_t offset, uint64_t size, void* data);
#endif


#if DVZ_DRP2_HAS_VKLITE
/**
 * Ensure a runtime has a vklite backend state object ready for direct registration.
 *
 * @param runtime the runtime
 * @return whether the state object is available
 */
static bool _vklite_runtime_state_ensure(DvzDrp2Runtime* runtime)
{
    ANN(runtime);
    if (runtime->vklite_state != NULL)
        return true;
    runtime->vklite_state = (Drp2VkliteState*)dvz_calloc(1, sizeof(Drp2VkliteState));
    if (runtime->vklite_state == NULL)
        return false;
    runtime->vklite_state->runtime = runtime;
    return true;
}
#endif


/**
 * Allocate a process-unique frame-token scope.
 *
 * @return a non-zero scope that is not reused during the process lifetime
 */
static uint64_t _drp2_frame_runtime_id_next(void)
{
#if defined(_MSC_VER)
    for (;;)
    {
        __int64 previous = _InterlockedCompareExchange64(&_drp2_next_frame_runtime_id, 0, 0);
        if (previous == INT64_MAX)
            return 0;
        if (_InterlockedCompareExchange64(&_drp2_next_frame_runtime_id, previous + 1, previous) ==
            previous)
            return (uint64_t)(previous + 1);
    }
#else
    uint_fast64_t previous =
        atomic_load_explicit(&_drp2_next_frame_runtime_id, memory_order_relaxed);
    for (;;)
    {
        if (previous >= INT64_MAX)
            return 0;
        if (atomic_compare_exchange_weak_explicit(
                &_drp2_next_frame_runtime_id, &previous, previous + 1, memory_order_relaxed,
                memory_order_relaxed))
            return (uint64_t)(previous + 1);
    }
#endif
}



/**
 * Return the ring slot that stores one recording generation.
 *
 * @param runtime the runtime
 * @param generation a non-zero generation within the pending window
 * @return the record slot
 */
static Drp2FrameRecord* _drp2_frame_slot(DvzDrp2Runtime* runtime, uint64_t generation)
{
    ANN(runtime);
    ASSERT(generation != 0);
    return &runtime->frames[(generation - 1) % DVZ_DRP2_MAX_PENDING_FRAMES];
}



/**
 * Resolve a host token to its pending record, rejecting stale, foreign or unissued tokens.
 *
 * @param runtime the runtime, or NULL
 * @param token the host token
 * @return the matching pending record, or NULL
 */
static Drp2FrameRecord* _drp2_frame_lookup(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token)
{
    if (runtime == NULL || runtime->frame_runtime_id == 0 ||
        token.runtime_id != runtime->frame_runtime_id)
        return NULL;
    if (token.generation <= runtime->frame_frontier || token.generation > runtime->frame_latest)
        return NULL;
    Drp2FrameRecord* record = _drp2_frame_slot(runtime, token.generation);
    return record->generation == token.generation ? record : NULL;
}



/**
 * Return whether any recording generation is open, or submitted but not declared completed.
 *
 * @param runtime the runtime, or NULL
 * @return whether borrowed work may still run before or alongside a standalone execution
 */
bool _drp2_frames_pending(const DvzDrp2Runtime* runtime)
{
    return runtime != NULL && runtime->frame_latest > runtime->frame_frontier;
}



/**
 * Return the open recording, if any.
 *
 * A new generation can start only while none is open, so only the newest one can be open.
 *
 * @param runtime the runtime, or NULL
 * @return the open record, or NULL
 */
const Drp2FrameRecord* _drp2_frame_open_record(const DvzDrp2Runtime* runtime)
{
    if (!_drp2_frames_pending(runtime))
        return NULL;
    const Drp2FrameRecord* record =
        &runtime->frames[(runtime->frame_latest - 1) % DVZ_DRP2_MAX_PENDING_FRAMES];
    if (record->generation != runtime->frame_latest || record->state != DRP2_FRAME_OPEN)
        return NULL;
    return record;
}



/**
 * Stop recording into the open generation until the host attaches it again.
 *
 * @param runtime the runtime
 */
static void _drp2_frame_disarm(DvzDrp2Runtime* runtime)
{
    ANN(runtime);
    runtime->frame_armed = false;
#if DVZ_DRP2_HAS_VKLITE
    if (runtime->vklite_state != NULL)
    {
        runtime->vklite_state->active_borrowed_command_buffer = VK_NULL_HANDLE;
        runtime->vklite_state->active_generation = 0;
    }
#endif
}



/**
 * Advance the finished frontier and release resources no pending generation can use.
 *
 * @param runtime the runtime
 */
static void _drp2_frames_advance(DvzDrp2Runtime* runtime)
{
    ANN(runtime);
    uint64_t frontier = runtime->frame_frontier;
    while (frontier < runtime->frame_latest)
    {
        Drp2FrameRecord* record = _drp2_frame_slot(runtime, frontier + 1);
        if (record->state != DRP2_FRAME_COMPLETED && record->state != DRP2_FRAME_DISCARDED)
            break;
        dvz_memset(record, sizeof(Drp2FrameRecord), 0, sizeof(Drp2FrameRecord));
        frontier++;
    }
    if (frontier == runtime->frame_frontier)
        return;
    runtime->frame_frontier = frontier;
#if DVZ_DRP2_HAS_VKLITE
    if (runtime->vklite_state != NULL)
        _vklite_retire_generations(runtime->vklite_state, frontier);
#endif
}



/**
 * Forget every recording after a reset, so that all earlier tokens stop matching.
 *
 * The runtime identity and generations stay monotonic; earlier generations remain retired.
 *
 * @param runtime the runtime
 */
static void _drp2_frames_reset(DvzDrp2Runtime* runtime)
{
    ANN(runtime);
    runtime->frame_frontier = runtime->frame_latest;
    runtime->frame_armed = false;
    dvz_memset(runtime->frames, sizeof(runtime->frames), 0, sizeof(runtime->frames));
}



/**
 * Report an open recording abandoned by reset or destroy.
 *
 * @param runtime the runtime
 * @param action "reset" or "destroy"
 */
static void _drp2_frames_warn_abandoned(const DvzDrp2Runtime* runtime, const char* action)
{
    const Drp2FrameRecord* open = _drp2_frame_open_record(runtime);
    if (open == NULL)
        return;
    log_warn(
        "DRP2 runtime %s abandons open borrowed recording %" PRIu64
        "; the host must not submit it",
        action, open->generation);
}



/**
 * Choose the generation for an attach request without changing any state.
 *
 * @param runtime the runtime
 * @param command_buffer borrowed command-buffer handle value
 * @param token explicit host token, or NULL for the compatibility entry
 * @param out_generation chosen generation
 * @param out_new whether the request starts a new generation
 * @return whether the attach is allowed
 */
static bool _drp2_frame_attach_check(
    DvzDrp2Runtime* runtime, uintptr_t command_buffer, const DvzDrp2FrameToken* token,
    uint64_t* out_generation, bool* out_new)
{
    ANN(runtime);
    ANN(out_generation);
    ANN(out_new);
    const Drp2FrameRecord* open = _drp2_frame_open_record(runtime);
    const bool request_new =
        token != NULL ? token->runtime_id == 0 && token->generation == 0 : open == NULL;

    if (!request_new)
    {
        if (token != NULL && (open == NULL || token->runtime_id != runtime->frame_runtime_id ||
                              token->generation != open->generation))
        {
            log_error("borrowed frame attach token does not name this runtime's open recording");
            return false;
        }
        if (open == NULL || open->command_buffer != command_buffer)
        {
            log_error(
                "borrowed frame attach must reuse the open recording's command buffer; submit or "
                "discard that recording first");
            return false;
        }
        *out_generation = open->generation;
        *out_new = false;
        return true;
    }

    if (open != NULL)
    {
        log_error(
            "borrowed recording %" PRIu64 " is still open; declare it submitted or discarded "
            "before attaching a new recording",
            open->generation);
        return false;
    }
    if (runtime->frame_latest - runtime->frame_frontier >= DVZ_DRP2_MAX_PENDING_FRAMES ||
        runtime->frame_latest == UINT64_MAX)
    {
        log_error(
            "%u borrowed recordings are pending; declare older recordings completed or discarded",
            (unsigned)DVZ_DRP2_MAX_PENDING_FRAMES);
        return false;
    }
    for (uint64_t generation = runtime->frame_frontier + 1; generation <= runtime->frame_latest;
         generation++)
    {
        const Drp2FrameRecord* pending = _drp2_frame_slot(runtime, generation);
        if (pending->state == DRP2_FRAME_SUBMITTED && pending->command_buffer == command_buffer)
        {
            log_error(
                "borrowed command buffer is still submitted; declare completion before reuse");
            return false;
        }
    }
    *out_generation = runtime->frame_latest + 1;
    *out_new = true;
    return true;
}



/**
 * Record an accepted attach and arm the next execute.
 *
 * @param runtime the runtime
 * @param command_buffer borrowed command-buffer handle value
 * @param generation generation chosen by _drp2_frame_attach_check()
 * @param is_new whether the generation starts here
 * @param token output token, or NULL
 */
static void _drp2_frame_attach_commit(
    DvzDrp2Runtime* runtime, uintptr_t command_buffer, uint64_t generation, bool is_new,
    DvzDrp2FrameToken* token)
{
    ANN(runtime);
    if (is_new)
    {
        ASSERT(runtime->frame_runtime_id != 0);
        Drp2FrameRecord* record = _drp2_frame_slot(runtime, generation);
        record->generation = generation;
        record->state = DRP2_FRAME_OPEN;
        record->command_buffer = command_buffer;
        runtime->frame_latest = generation;
    }
    runtime->frame_armed = true;
    if (token != NULL)
    {
        token->runtime_id = runtime->frame_runtime_id;
        token->generation = generation;
    }
}



/**
 * Return the smaller of two 32-bit unsigned integers.
 *
 * @param a the first value
 * @param b the second value
 * @return the smaller value
 */
static uint32_t _min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}


#if DVZ_DRP2_HAS_VKLITE
/**
 * Wait for submitted vklite work before releasing runtime-owned backend resources.
 *
 * @param runtime the runtime
 * @return false when the wait failed without device loss, so GPU work may still use resources
 */
static bool _runtime_wait_backend_idle(DvzDrp2Runtime* runtime)
{
    ANN(runtime);
    if (runtime->semantic_only)
        return true;
    return _vklite_device_wait_proof(runtime->device);
}
#endif


/**
 * Return whether a borrowed stream frame can be exposed as a render target.
 *
 * @param texture_id the DRP2 texture id assigned to the frame
 * @param frame the borrowed stream frame
 * @return whether the frame has the required target handles and extent
 */
#if DVZ_DRP2_HAS_VKLITE
bool _drp2_frame_target_valid(uint64_t texture_id, const DvzStreamFrame* frame)
{
    if (texture_id == 0 || frame == NULL)
        return false;
    if (frame->image == VK_NULL_HANDLE || frame->image_view == VK_NULL_HANDLE ||
        frame->command_buffer == VK_NULL_HANDLE)
        return false;
    if (!frame->image_borrowed || !frame->image_view_borrowed || !frame->command_buffer_borrowed)
        return false;
    if (!frame->command_buffer_recording)
        return false;
    if (frame->color_format == VK_FORMAT_UNDEFINED)
        return false;
    if (frame->image_layout != VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL)
        return false;
    if ((frame->usage & DVZ_STREAM_FRAME_USAGE_RENDER_TARGET) == 0)
        return false;
    return frame->extent.width != 0 && frame->extent.height != 0;
}
#endif







/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

#define DVZ_DRP2_RUNTIME_CONFIG_KNOWN_FLAGS 0u
#define DVZ_DRP2_EXTERNAL_BUFFER_DESC_KNOWN_FLAGS 0u
#define DVZ_DRP2_EXTERNAL_BUFFER_TIMELINE_DESC_KNOWN_FLAGS 0u



static bool _drp2_runtime_config_validate(const DvzDrp2RuntimeConfig* cfg)
{
    if (cfg == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(cfg, DvzDrp2RuntimeConfig, DVZ_DRP2_RUNTIME_CONFIG_KNOWN_FLAGS))
    {
        log_error("invalid DvzDrp2RuntimeConfig ABI prologue");
        return false;
    }
    return true;
}



static bool _drp2_external_buffer_desc_validate(const DvzDrp2ExternalBufferDesc* desc)
{
    if (desc == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(
            desc, DvzDrp2ExternalBufferDesc, DVZ_DRP2_EXTERNAL_BUFFER_DESC_KNOWN_FLAGS))
    {
        log_error("invalid DvzDrp2ExternalBufferDesc ABI prologue");
        return false;
    }
    return true;
}



#if DVZ_DRP2_HAS_VKLITE
static VkBufferUsageFlags _drp2_external_buffer_required_vk_usage(uint32_t usage)
{
    VkBufferUsageFlags out = 0;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_COPY_SRC) != 0)
        out |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_COPY_DST) != 0)
        out |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_VERTEX) != 0)
        out |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_INDEX) != 0)
        out |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_UNIFORM) != 0)
        out |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if ((usage & DVZ_DRP2_BUFFER_USAGE_STORAGE) != 0)
        out |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    return out;
}
#endif



static bool _drp2_external_buffer_timeline_desc_validate(
    const DvzDrp2ExternalBufferTimelineDesc* desc)
{
    if (desc == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(
            desc, DvzDrp2ExternalBufferTimelineDesc,
            DVZ_DRP2_EXTERNAL_BUFFER_TIMELINE_DESC_KNOWN_FLAGS))
    {
        log_error("invalid DvzDrp2ExternalBufferTimelineDesc ABI prologue");
        return false;
    }
    if (desc->wait_value == 0 || desc->signal_value <= desc->wait_value)
    {
        log_error("external buffer timeline values must be strictly increasing and non-zero");
        return false;
    }
    return true;
}



/**
 * Return a DRP2 runtime configuration for a vklite-backed runtime.
 *
 * @param device the borrowed Vulkan device wrapper
 * @param allocator the borrowed Vulkan allocator wrapper
 * @return the runtime configuration
 */
DvzDrp2RuntimeConfig dvz_drp2_runtime_vklite_config(DvzDevice* device, DvzVma* allocator)
{
    DvzDrp2RuntimeConfig cfg = {DVZ_STRUCT_INIT_FIELDS(DvzDrp2RuntimeConfig)};
    cfg.device = device;
    cfg.allocator = allocator;
    return cfg;
}



DvzDrp2ExternalBufferDesc dvz_drp2_external_buffer_desc(void)
{
    return (DvzDrp2ExternalBufferDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzDrp2ExternalBufferDesc),
    };
}



DvzDrp2ExternalBufferTimelineDesc dvz_drp2_external_buffer_timeline_desc(void)
{
    return (DvzDrp2ExternalBufferTimelineDesc){
        DVZ_STRUCT_INIT_FIELDS(DvzDrp2ExternalBufferTimelineDesc),
    };
}



/**
 * Create a DRP2 runtime using the vklite backend boundary.
 *
 * @param cfg the runtime configuration
 * @return the runtime, or NULL on invalid configuration or allocation failure
 */
DvzDrp2Runtime* dvz_drp2_runtime_vklite(const DvzDrp2RuntimeConfig* cfg)
{
    if (!_drp2_runtime_config_validate(cfg))
        return NULL;
#if !DVZ_DRP2_HAS_VKLITE
    if (!cfg->semantic_only)
        return NULL;
#endif
    if (!cfg->semantic_only && (cfg->device == NULL || cfg->allocator == NULL))
        return NULL;

    DvzDrp2Runtime* runtime = (DvzDrp2Runtime*)dvz_calloc(1, sizeof(DvzDrp2Runtime));
    if (runtime == NULL)
        return NULL;
    runtime->frame_runtime_id = _drp2_frame_runtime_id_next();
    if (runtime->frame_runtime_id == 0)
    {
        log_error("DRP2 runtime identity space is exhausted");
        dvz_free(runtime);
        return NULL;
    }
    runtime->device = cfg->device;
    runtime->allocator = cfg->allocator;
    runtime->semantic_only = cfg->semantic_only;
    return runtime;
}



/**
 * Return the borrowed configuration that was used to create a DRP2 runtime.
 *
 * @param runtime the runtime
 * @return the runtime configuration, or zero-initialized fields when runtime is NULL
 */
DvzDrp2RuntimeConfig dvz_drp2_runtime_get_config(const DvzDrp2Runtime* runtime)
{
    DvzDrp2RuntimeConfig cfg = {DVZ_STRUCT_INIT_FIELDS(DvzDrp2RuntimeConfig)};
    if (runtime == NULL)
        return cfg;
    cfg.device = runtime->device;
    cfg.allocator = runtime->allocator;
    cfg.semantic_only = runtime->semantic_only;
    return cfg;
}



/**
 * Destroy a DRP2 runtime.
 *
 * @param runtime the runtime
 */
void dvz_drp2_runtime_destroy(DvzDrp2Runtime* runtime)
{
    if (runtime == NULL)
        return;
    _drp2_frames_warn_abandoned(runtime, "destroy");
#if DVZ_DRP2_HAS_VKLITE
    const bool backend_idle = _runtime_wait_backend_idle(runtime);
#endif
    _drp2_runtime_state_cleanup(runtime->semantic_state);
    dvz_free(runtime->semantic_state);
#if DVZ_DRP2_HAS_VKLITE
    if (backend_idle)
    {
        _vklite_state_cleanup(runtime->vklite_state);
        dvz_free(runtime->vklite_state);
    }
    else
    {
        // Without completion proof, destroying GPU objects could free memory still in use. Leak
        // them; the device owner must prove completion or handle device loss before teardown.
        log_error("leaking DRP2 GPU resources: device completion is unproven at destroy");
    }
#endif
    dvz_free(runtime);
}



/**
 * Reset a DRP2 runtime to its empty reusable state.
 *
 * @param runtime the runtime
 */
void dvz_drp2_runtime_reset(DvzDrp2Runtime* runtime)
{
    if (runtime == NULL)
        return;

    // The device wait below covers submitted recordings; open ones are abandoned by contract.
    _drp2_frames_warn_abandoned(runtime, "reset");
#if DVZ_DRP2_HAS_VKLITE
    if (!_runtime_wait_backend_idle(runtime))
    {
        // Keep every resource and stay poisoned. A later reset retries the checked wait.
        log_error("DRP2 reset refused: device completion is unproven");
        runtime->backend_failed = true;
        return;
    }
#endif

    if (runtime->semantic_state != NULL)
    {
        _drp2_runtime_state_cleanup(runtime->semantic_state);
        dvz_free(runtime->semantic_state);
        runtime->semantic_state = NULL;
    }

#if DVZ_DRP2_HAS_VKLITE
    if (runtime->vklite_state != NULL)
    {
        _vklite_state_cleanup(runtime->vklite_state);
        dvz_free(runtime->vklite_state);
        runtime->vklite_state = NULL;
    }
#endif

    runtime->backend_failed = false;
    runtime->test_alloc_site = DRP2_TEST_ALLOC_NONE;
    runtime->test_alloc_fail_at = 0;
    _drp2_frames_reset(runtime);
}


/**
 * Register a runtime-provided buffer under a DRP2 buffer id.
 *
 * @param runtime the runtime
 * @param buffer_id the DRP2 buffer id
 * @param desc the external buffer descriptor
 * @return true on success
 */
bool dvz_drp2_runtime_register_external_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, const DvzDrp2ExternalBufferDesc* desc)
{
    if (!_drp2_external_buffer_desc_validate(desc))
        return false;
    if (runtime == NULL || runtime->backend_failed || buffer_id == 0 || desc->size == 0 ||
        desc->usage == DVZ_DRP2_BUFFER_USAGE_NONE)
    {
        return false;
    }
    if (!runtime->frame_armed && _drp2_frames_pending(runtime))
    {
        log_error("external buffer registration requires an attached or quiescent runtime");
        return false;
    }
    if (!_drp2_runtime_state_ensure(runtime))
        return false;

    Drp2Object* existing = _drp2_find_any_object(runtime->semantic_state, buffer_id);
    if (existing != NULL && !existing->destroyed)
        return false;

#if DVZ_DRP2_HAS_VKLITE
    if (!runtime->semantic_only)
    {
        if (desc->buffer == NULL)
            return false;
        if (desc->size > dvz_buffer_size_value(desc->buffer))
            return false;
        VkBufferUsageFlags required_usage =
            _drp2_external_buffer_required_vk_usage(desc->usage);
        if ((dvz_buffer_usage_value(desc->buffer) & required_usage) != required_usage)
            return false;
        if (!_vklite_runtime_state_ensure(runtime))
            return false;
        if (_vklite_find(runtime->vklite_state, buffer_id) != NULL)
            return false;
    }
#else
    if (!runtime->semantic_only)
        return false;
#endif

    Drp2Object* semantic = _drp2_add_object(runtime->semantic_state, buffer_id, DRP2_OBJECT_BUFFER);
    if (semantic == NULL)
        return false;
    semantic->size = desc->size;
    semantic->usage = desc->usage;

#if DVZ_DRP2_HAS_VKLITE
    if (!runtime->semantic_only)
    {
        Drp2VkliteObject* object = _vklite_add(
            runtime->vklite_state, buffer_id, DRP2_OBJECT_BUFFER);
        if (object == NULL)
        {
            semantic->destroyed = true;
            return false;
        }
        object->buffer = desc->buffer;
        object->borrowed_buffer = true;
    }
#endif
    return true;
}



bool dvz_drp2_runtime_arm_external_buffer_timeline(
    DvzDrp2Runtime* runtime, uint64_t buffer_id,
    const DvzDrp2ExternalBufferTimelineDesc* desc)
{
    if (runtime == NULL || runtime->backend_failed ||
        !_drp2_external_buffer_timeline_desc_validate(desc) ||
        runtime->semantic_state == NULL)
    {
        return false;
    }

    Drp2Object* semantic = _drp2_find_any_object(runtime->semantic_state, buffer_id);
    if (semantic == NULL || semantic->destroyed || semantic->kind != DRP2_OBJECT_BUFFER ||
        (semantic->usage & DVZ_DRP2_BUFFER_USAGE_COPY_SRC) == 0 ||
        semantic->external_timeline_pending ||
        desc->wait_value <= semantic->external_timeline_last_signal_value)
    {
        return false;
    }

#if DVZ_DRP2_HAS_VKLITE
    if (!runtime->semantic_only)
    {
        if (desc->semaphore == NULL || runtime->vklite_state == NULL)
            return false;
        Drp2VkliteObject* object = _vklite_find(runtime->vklite_state, buffer_id);
        if (object == NULL || object->buffer == NULL || object->external_timeline_pending ||
            dvz_semaphore_handle(desc->semaphore) == VK_NULL_HANDLE ||
            dvz_semaphore_query(desc->semaphore) >= desc->signal_value)
        {
            return false;
        }
        uint64_t timeline_value = 0;
        if (vkGetSemaphoreCounterValue(
                dvz_device_handle(runtime->device), dvz_semaphore_handle(desc->semaphore),
                &timeline_value) != VK_SUCCESS)
        {
            log_error("external buffer handoff requires a timeline semaphore");
            return false;
        }
        object->external_timeline_semaphore = desc->semaphore;
        object->external_timeline_pending = true;
    }
#else
    if (!runtime->semantic_only)
        return false;
#endif

    semantic->external_timeline_pending = true;
    semantic->external_timeline_wait_value = desc->wait_value;
    semantic->external_timeline_signal_value = desc->signal_value;
    return true;
}



bool dvz_drp2_runtime_external_buffer_timeline_pending(
    const DvzDrp2Runtime* runtime, uint64_t buffer_id)
{
    if (runtime == NULL || runtime->backend_failed || runtime->semantic_state == NULL ||
        buffer_id == 0)
        return false;
    Drp2Object* semantic = _drp2_find_any_object(runtime->semantic_state, buffer_id);
    return semantic != NULL && !semantic->destroyed && semantic->kind == DRP2_OBJECT_BUFFER &&
           semantic->external_timeline_pending;
}


#if DVZ_DRP2_HAS_VKLITE
/**
 * Download bytes from a live vklite buffer owned by a DRP2 runtime.
 *
 * @param runtime the DRP2 runtime
 * @param buffer_id the DRP2 buffer id
 * @param offset the byte offset
 * @param size the byte count to download
 * @param data the output buffer
 * @return true when the buffer exists and the download was requested
 */
bool _dvz_drp2_runtime_vklite_download_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, uint64_t offset, uint64_t size, void* data)
{
    if (runtime == NULL || runtime->backend_failed || runtime->vklite_state == NULL ||
        data == NULL || size == 0)
        return false;
    if (_drp2_frames_pending(runtime))
    {
        log_error("runtime buffer download requires every borrowed recording to be completed or "
                  "discarded");
        return false;
    }

    Drp2VkliteObject* object = _vklite_find(runtime->vklite_state, buffer_id);
    if (object == NULL || object->buffer == NULL)
        return false;
    if (runtime->semantic_state == NULL)
        return false;

    Drp2Object* semantic = _drp2_find_any_object(runtime->semantic_state, buffer_id);
    if (semantic == NULL || semantic->kind != DRP2_OBJECT_BUFFER ||
        (semantic->usage & DVZ_DRP2_BUFFER_USAGE_MAP_READ) == 0)
        return false;
    if (_drp2_range_overflows(offset, size, semantic->size))
    {
        log_error(
            "runtime buffer download [%" PRIu64 ", %" PRIu64 ") exceeds buffer %" PRIu64
            " size %" PRIu64,
            offset, offset + size, buffer_id, semantic->size);
        return false;
    }

    if (_dvz_buffer_download_result(object->buffer, offset, size, data) != 0)
        return false;
    _drp2_pending_readback_release(runtime->semantic_state, buffer_id, offset, size);
    return true;
}
#endif



/**
 * Execute a command stream through a DRP2 runtime.
 *
 * @param runtime the runtime
 * @param stream the command stream
 * @return the validation result after semantic validation and backend execution
 */
DvzDrp2ValidationResult
dvz_drp2_runtime_execute(DvzDrp2Runtime* runtime, const DvzDrp2CommandStream* stream)
{
    if (runtime == NULL)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_ARGUMENT, 0);
    if (stream == NULL)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_ARGUMENT, 0);
    if (runtime->backend_failed)
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, 0);
    // Preflight: reject before validation or backend effects, without poisoning the runtime.
    if (!runtime->frame_armed && _drp2_frames_pending(runtime) && stream->count != 0)
    {
        log_error("standalone DRP2 execution requires borrowed recordings to be completed or "
                  "discarded; attach the next recording before emitting its resource work");
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, 0);
    }

    if (runtime->timing_enabled)
        dvz_memset(
            &runtime->last_timing, sizeof(DvzDrp2RuntimeTiming), 0,
            sizeof(DvzDrp2RuntimeTiming));

    uint64_t start_ns = runtime->timing_enabled ? dvz_time_monotonic_ns() : 0;
    Drp2RuntimeState next_state = {0};
    DvzDrp2ValidationResult result = _drp2_runtime_validate_stream(runtime, stream, &next_state);
    if (runtime->timing_enabled)
        runtime->last_timing.semantic_validation_ns = dvz_time_monotonic_ns() - start_ns;
    if (!result.ok)
    {
        _drp2_runtime_state_cleanup(&next_state);
        return result;
    }

    if (!_drp2_runtime_state_ensure(runtime))
    {
        _drp2_runtime_state_cleanup(&next_state);
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, 0);
    }

    if (runtime->semantic_only)
    {
        if (!_drp2_runtime_state_commit(runtime, &next_state))
        {
            _drp2_runtime_state_cleanup(&next_state);
            return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, 0);
        }
        runtime->frame_armed = false;
        return result;
    }

#if DVZ_DRP2_HAS_VKLITE
    start_ns = runtime->timing_enabled ? dvz_time_monotonic_ns() : 0;
    DvzDrp2ValidationResult backend_result = _vklite_execute(runtime, stream);
    // Like the backend's active recording slot, one attach authorizes one backend execution.
    runtime->frame_armed = false;
    if (runtime->timing_enabled)
        runtime->last_timing.backend_ns = dvz_time_monotonic_ns() - start_ns;
    if (!backend_result.ok)
    {
        runtime->backend_failed = true;
        _drp2_runtime_state_cleanup(&next_state);
        return backend_result;
    }
    start_ns = runtime->timing_enabled ? dvz_time_monotonic_ns() : 0;
    if (!_drp2_runtime_state_commit(runtime, &next_state))
    {
        runtime->backend_failed = true;
        _drp2_runtime_state_cleanup(&next_state);
        return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, 0);
    }
    if (runtime->timing_enabled)
        runtime->last_timing.semantic_commit_ns = dvz_time_monotonic_ns() - start_ns;
    return backend_result;
#else
    _drp2_runtime_state_cleanup(&next_state);
    return _drp2_fail(DVZ_DRP2_VALIDATION_INVALID_STATE, 0);
#endif
}



void _dvz_drp2_runtime_timing_enable(DvzDrp2Runtime* runtime, bool enabled)
{
    if (runtime == NULL)
        return;
    runtime->timing_enabled = enabled;
    dvz_memset(
        &runtime->last_timing, sizeof(DvzDrp2RuntimeTiming), 0,
        sizeof(DvzDrp2RuntimeTiming));
}



bool _dvz_drp2_runtime_timing_get(
    const DvzDrp2Runtime* runtime, DvzDrp2RuntimeTiming* timing)
{
    if (runtime == NULL || timing == NULL || !runtime->timing_enabled)
        return false;
    *timing = runtime->last_timing;
    return true;
}


/**
 * Attach a borrowed stream frame and open or continue its recording generation.
 *
 * Every lifecycle and target check runs before any state changes.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to expose for render passes
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @param token_in explicit host token, or NULL for the compatibility entry
 * @param token_out output token, or NULL
 * @return whether the frame target was attached
 */
static bool _drp2_runtime_attach(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame,
    const DvzDrp2FrameToken* token_in, DvzDrp2FrameToken* token_out)
{
#if DVZ_DRP2_HAS_VKLITE
    if (runtime == NULL || runtime->backend_failed ||
        !_drp2_frame_target_valid(texture_id, frame))
        return false;

    const uintptr_t command_buffer = (uintptr_t)frame->command_buffer;
    uint64_t generation = 0;
    bool is_new = false;
    if (!_drp2_frame_attach_check(runtime, command_buffer, token_in, &generation, &is_new))
        return false;

    if (runtime->semantic_state == NULL)
    {
        runtime->semantic_state = (Drp2RuntimeState*)dvz_calloc(1, sizeof(Drp2RuntimeState));
        if (runtime->semantic_state == NULL)
            return false;
    }

    Drp2Object* object = _drp2_find_any_object(runtime->semantic_state, texture_id);
    if (object != NULL && (object->kind != DRP2_OBJECT_TEXTURE ||
                           (!object->destroyed && !object->borrowed_frame_target)))
        return false;
    if (object == NULL && !_drp2_runtime_state_ensure_capacity(runtime->semantic_state))
        return false;

    if (!runtime->semantic_only)
    {
        if (!_vklite_attach_frame_target(runtime, texture_id, frame, generation))
            return false;
    }

    object = _drp2_find_any_object(runtime->semantic_state, texture_id);
    if (object == NULL)
        object = _drp2_add_object(runtime->semantic_state, texture_id, DRP2_OBJECT_TEXTURE);
    // Kind and capacity were checked above, so this cannot fail after the backend attach.
    ANN(object);
    ASSERT(object->kind == DRP2_OBJECT_TEXTURE);

    object->destroyed = false;
    object->borrowed_frame_target = true;
    object->width = frame->extent.width;
    object->height = frame->extent.height;
    object->depth = 1;
    object->format = (uint32_t)frame->color_format;
    object->sample_count = 1;
    object->usage = DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT;
    if ((frame->usage & DVZ_STREAM_FRAME_USAGE_COPY_SRC) != 0)
        object->usage |= DVZ_DRP2_TEXTURE_USAGE_COPY_SRC;
    if ((frame->usage & DVZ_STREAM_FRAME_USAGE_COPY_DST) != 0)
        object->usage |= DVZ_DRP2_TEXTURE_USAGE_COPY_DST;
    _drp2_frame_attach_commit(runtime, command_buffer, generation, is_new, token_out);
    return true;
#else
    (void)runtime;
    (void)texture_id;
    (void)frame;
    (void)token_in;
    (void)token_out;
    return false;
#endif
}



/**
 * Attach a borrowed stream frame as a runtime render target.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to expose for render passes
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @return whether the frame target was attached
 */
bool dvz_drp2_runtime_attach_frame_target(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame)
{
    return _drp2_runtime_attach(runtime, texture_id, frame, NULL, NULL);
}



/**
 * Attach a borrowed stream frame as a runtime render target and identify its recording.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to expose for render passes
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @param token in: zero for a new recording, or the open recording's token; out: its token
 * @return whether the frame target was attached
 */
bool dvz_drp2_runtime_attach_frame_target_ex(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame,
    DvzDrp2FrameToken* token)
{
    if (token == NULL)
        return false;
    const DvzDrp2FrameToken token_in = *token;
    return _drp2_runtime_attach(runtime, texture_id, frame, &token_in, token);
}



#if DVZ_DRP2_HAS_VKLITE
/**
 * Open or continue a borrowed recording that has no frame target, and arm the next execute.
 *
 * This follows the same lifecycle rules as dvz_drp2_runtime_attach_frame_target_ex() for hosts
 * and tests that record only transfers or offscreen passes into a borrowed command buffer.
 *
 * @param runtime the vklite runtime
 * @param command_buffer borrowed command buffer that is currently recording
 * @param token in: zero for a new recording, or the open recording's token; out: its token
 * @return whether the recording was armed
 */
bool _dvz_drp2_runtime_begin_borrowed_recording(
    DvzDrp2Runtime* runtime, VkCommandBuffer command_buffer, DvzDrp2FrameToken* token)
{
    if (runtime == NULL || runtime->backend_failed || runtime->semantic_only ||
        command_buffer == VK_NULL_HANDLE || token == NULL)
        return false;
    uint64_t generation = 0;
    bool is_new = false;
    if (!_drp2_frame_attach_check(runtime, (uintptr_t)command_buffer, token, &generation, &is_new))
        return false;
    if (!_vklite_runtime_state_ensure(runtime))
        return false;
    runtime->vklite_state->active_borrowed_command_buffer = command_buffer;
    runtime->vklite_state->active_generation = generation;
    _drp2_frame_attach_commit(runtime, (uintptr_t)command_buffer, generation, is_new, token);
    return true;
}
#endif



/**
 * Open or continue a borrowed recording without attaching a render target.
 *
 * @param runtime the runtime
 * @param frame the borrowed frame with a recording command buffer
 * @param token in/out opaque recording identity
 * @return whether the recording was armed
 */
bool dvz_drp2_runtime_begin_frame_recording(
    DvzDrp2Runtime* runtime, const DvzStreamFrame* frame, DvzDrp2FrameToken* token)
{
#if DVZ_DRP2_HAS_VKLITE
    if (runtime == NULL || runtime->backend_failed || frame == NULL || token == NULL ||
        frame->command_buffer == VK_NULL_HANDLE || !frame->command_buffer_recording)
        return false;
    if (!runtime->semantic_only)
        return _dvz_drp2_runtime_begin_borrowed_recording(runtime, frame->command_buffer, token);
    uint64_t generation = 0;
    bool is_new = false;
    if (!_drp2_frame_attach_check(
            runtime, (uintptr_t)frame->command_buffer, token, &generation, &is_new))
        return false;
    _drp2_frame_attach_commit(
        runtime, (uintptr_t)frame->command_buffer, generation, is_new, token);
    return true;
#else
    (void)runtime;
    (void)frame;
    (void)token;
    return false;
#endif
}



/**
 * Declare that the host submitted an open borrowed recording.
 *
 * @param runtime the runtime
 * @param token the open recording's token
 * @return true when an open recording became submitted
 */
bool dvz_drp2_runtime_frame_submitted(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token)
{
    Drp2FrameRecord* record = _drp2_frame_lookup(runtime, token);
    if (record == NULL || record->state != DRP2_FRAME_OPEN)
        return false;
    record->state = DRP2_FRAME_SUBMITTED;
    // A submitted command buffer is executable or pending; nothing may record into it.
    _drp2_frame_disarm(runtime);
    return true;
}



/**
 * Declare that a submitted borrowed recording finished executing on the device.
 *
 * @param runtime the runtime
 * @param token the submitted recording's token
 * @return true when a submitted recording became completed
 */
bool dvz_drp2_runtime_frame_completed(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token)
{
    Drp2FrameRecord* record = _drp2_frame_lookup(runtime, token);
    if (record == NULL || record->state != DRP2_FRAME_SUBMITTED)
        return false;
    record->state = DRP2_FRAME_COMPLETED;
    _drp2_frames_advance(runtime);
    return true;
}



/**
 * Declare that the host will never submit an open borrowed recording.
 *
 * @param runtime the runtime
 * @param token the open recording's token
 * @return true when an open recording became discarded
 */
bool dvz_drp2_runtime_frame_discarded(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token)
{
    Drp2FrameRecord* record = _drp2_frame_lookup(runtime, token);
    if (record == NULL || record->state != DRP2_FRAME_OPEN)
        return false;
    record->state = DRP2_FRAME_DISCARDED;
    // Semantic state and tracked layouts describe recorded commands, not executed commands.
    // Abandoning those commands requires rebuilding state; completion notifications remain valid.
    runtime->backend_failed = true;
    _drp2_frame_disarm(runtime);
    _drp2_frames_advance(runtime);
    return true;
}



/**
 * Record a copy from a runtime-owned texture into a borrowed stream frame.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to copy from
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @return whether the copy commands were recorded
 */
bool dvz_drp2_runtime_copy_texture_to_frame(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame)
{
#if DVZ_DRP2_HAS_VKLITE
    if (runtime == NULL || runtime->backend_failed || runtime->vklite_state == NULL ||
        frame == NULL)
        return false;
    if (!_drp2_frame_target_valid(texture_id, frame))
        return false;
    if ((frame->usage & DVZ_STREAM_FRAME_USAGE_COPY_DST) == 0)
        return false;
    const Drp2FrameRecord* open = _drp2_frame_open_record(runtime);
    if (open == NULL || open->command_buffer != (uintptr_t)frame->command_buffer)
    {
        log_error("frame texture copies must record into the runtime's open recording");
        return false;
    }

    Drp2VkliteObject* source = _vklite_find(runtime->vklite_state, texture_id);
    if (source == NULL || source->images == NULL)
        return false;

    uint32_t width = _min_u32(source->width, frame->extent.width);
    uint32_t height = _min_u32(source->height, frame->extent.height);
    if (width == 0 || height == 0)
        return false;

    DvzCommands* cmds =
        _vklite_borrowed_frame_commands_create(runtime->device, frame->command_buffer);
    if (cmds == NULL)
        return false;

    DvzImageCopy* copy = dvz_image_copy_create();
    if (copy == NULL)
    {
        _vklite_borrowed_frame_commands_free(cmds);
        return false;
    }

    _vklite_transition_image_access(cmds, source, DRP2_TEXTURE_ACCESS_TRANSFER_READ);

    DvzBarriers barriers = {0};
    dvz_barriers(&barriers);
    DvzBarrierImage* dst = dvz_barriers_image(&barriers, frame->image);
    ANN(dst);
    dvz_barrier_image_stage(
        dst, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT);
    dvz_barrier_image_access(
        dst, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    dvz_barrier_image_layout(
        dst, frame->image_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    dvz_cmd_barriers(cmds, &barriers);

    dvz_cmd_copy_source(
        copy, dvz_image_handle(source->images, 0),
        _vklite_texture_access_layout(DRP2_TEXTURE_ACCESS_TRANSFER_READ), 0, 0, 0, width,
        height, 1);
    dvz_cmd_copy_destination(
        copy, frame->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, 0, 0);
    dvz_cmd_copy_image(cmds, copy);
    dvz_image_copy_free(copy);

    dvz_barriers(&barriers);
    dst = dvz_barriers_image(&barriers, frame->image);
    ANN(dst);
    dvz_barrier_image_stage(
        dst, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT);
    dvz_barrier_image_access(
        dst, VK_ACCESS_2_TRANSFER_WRITE_BIT,
        VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    dvz_barrier_image_layout(
        dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, frame->image_layout);
    dvz_cmd_barriers(cmds, &barriers);

    _vklite_borrowed_frame_commands_free(cmds);
    return true;
#else
    (void)runtime;
    (void)texture_id;
    (void)frame;
    return false;
#endif
}



bool dvz_drp2_runtime_download_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, uint64_t offset, uint64_t size, void* dst)
{
#if DVZ_DRP2_HAS_VKLITE
    if (runtime == NULL || runtime->backend_failed)
        return false;
    return _dvz_drp2_runtime_vklite_download_buffer(runtime, buffer_id, offset, size, dst);
#else
    (void)runtime;
    (void)buffer_id;
    (void)offset;
    (void)size;
    (void)dst;
    return false;
#endif
}
