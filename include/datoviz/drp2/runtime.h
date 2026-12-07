/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 runtime semantic validation                                                            */
/*************************************************************************************************/
/* Advanced/unstable runtime execution and validation API. */

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/common/macros.h"
#include "datoviz/drp2/types.h"



EXTERN_C_ON

/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

/* Most borrowed recordings a runtime tracks between the oldest unfinished one and the newest. */
#define DVZ_DRP2_MAX_PENDING_FRAMES 64



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct DvzDrp2ValidationResult DvzDrp2ValidationResult;
typedef struct DvzDrp2FrameToken DvzDrp2FrameToken;
typedef struct DvzDrp2RuntimeConfig DvzDrp2RuntimeConfig;
typedef struct DvzDrp2ExternalBufferDesc DvzDrp2ExternalBufferDesc;
typedef struct DvzDrp2ExternalBufferTimelineDesc DvzDrp2ExternalBufferTimelineDesc;
typedef struct DvzDevice DvzDevice;
typedef struct DvzStreamFrame DvzStreamFrame;
typedef struct DvzVma DvzVma;
typedef struct DvzBuffer DvzBuffer;
typedef struct DvzSemaphore DvzSemaphore;

struct DvzDrp2ValidationResult
{
    bool ok;
    DvzDrp2ValidationCode code;
    /* Index of the failing command. UINT32_MAX when validation succeeds or no command is blamed. */
    uint32_t command_index;
};


/*
 * Identity of one borrowed recording attached to one runtime.
 *
 * Treat both fields as opaque. Zero-initialize a token to start a new recording, and pass back only
 * values returned by dvz_drp2_runtime_attach_frame_target_ex() or
 * dvz_drp2_runtime_begin_frame_recording(). A token stops matching once its
 * recording is completed or discarded, or the runtime is reset or destroyed.
 */
struct DvzDrp2FrameToken
{
    uint64_t runtime_id;
    uint64_t generation;
};


struct DvzDrp2RuntimeConfig
{
    uint32_t struct_size;
    uint32_t flags;
    DvzDevice* device;
    DvzVma* allocator;
    bool semantic_only;
};


struct DvzDrp2ExternalBufferDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzBuffer* buffer;
    uint64_t size;
    uint32_t usage;
};


struct DvzDrp2ExternalBufferTimelineDesc
{
    uint32_t struct_size;
    uint32_t flags;
    DvzSemaphore* semaphore;
    uint64_t wait_value;
    uint64_t signal_value;
};



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return a DRP2 runtime configuration for a vklite-backed runtime.
 *
 * @param device the borrowed Vulkan device wrapper
 * @param allocator the borrowed Vulkan allocator wrapper
 * @return the runtime configuration
 */
DVZ_EXPORT DvzDrp2RuntimeConfig
dvz_drp2_runtime_vklite_config(DvzDevice* device, DvzVma* allocator);


/**
 * Return a default external-buffer descriptor.
 *
 * @return zeroed descriptor with a valid ABI prologue
 */
DVZ_EXPORT DvzDrp2ExternalBufferDesc dvz_drp2_external_buffer_desc(void);


/**
 * Return a default one-shot external-buffer timeline-handoff descriptor.
 *
 * @return zeroed descriptor with a valid ABI prologue
 */
DVZ_EXPORT DvzDrp2ExternalBufferTimelineDesc dvz_drp2_external_buffer_timeline_desc(void);



/**
 * Create a DRP2 runtime using the vklite backend boundary.
 *
 * The runtime copies the configuration but borrows its device and allocator. Both must remain live
 * until the runtime is destroyed. Set semantic_only to true and leave both pointers NULL to create
 * a runtime that validates streams without executing backend commands.
 *
 * @param cfg required runtime configuration
 * @return a newly allocated runtime, or NULL on invalid configuration or allocation failure
 */
DVZ_EXPORT DvzDrp2Runtime* dvz_drp2_runtime_vklite(const DvzDrp2RuntimeConfig* cfg);



/**
 * Return the borrowed configuration that was used to create a DRP2 runtime.
 *
 * @param runtime the runtime, or NULL
 * @return the runtime configuration, or zero-initialized fields when runtime is NULL
 */
DVZ_EXPORT DvzDrp2RuntimeConfig dvz_drp2_runtime_get_config(const DvzDrp2Runtime* runtime);



/**
 * Destroy a DRP2 runtime.
 *
 * Vklite-backed runtimes wait for submitted device work before releasing owned backend resources.
 * The host must first discard every open borrowed recording, or never submit it afterwards:
 * destruction frees the objects it refers to. A remaining open recording is logged as abandoned.
 * If the device wait fails without device loss, completion remains unproven. Destruction releases
 * CPU semantic state but deliberately leaks backend GPU resources rather than freeing in-use objects.
 *
 * @param runtime the runtime
 */
DVZ_EXPORT void dvz_drp2_runtime_destroy(DvzDrp2Runtime* runtime);



/**
 * Reset a DRP2 runtime to an empty semantic and backend state.
 *
 * This releases runtime-owned objects while keeping the runtime itself and its borrowed
 * device/allocator configuration alive for reuse. Vklite-backed runtimes wait for submitted device
 * work before releasing owned backend resources. Reset also recovers a runtime that rejected
 * further operations after a backend execution failure.
 *
 * Reset invalidates every frame token. The host must first discard every open borrowed recording,
 * or never submit it afterwards: reset frees the objects it refers to. A remaining open recording
 * is logged as abandoned. Submitted recordings are covered by the device wait.
 * If that wait fails without device loss, reset retains all resources and the runtime stays
 * poisoned until a later reset proves completion. Frame tokens remain valid after a refused reset.
 *
 * @param runtime the runtime
 */
DVZ_EXPORT void dvz_drp2_runtime_reset(DvzDrp2Runtime* runtime);


/**
 * Register a runtime-provided buffer under a DRP2 buffer id.
 *
 * The registration is live-runtime state and is not portable DRP2 stream data. Semantic-only
 * runtimes use `size` and `usage` without requiring a backend buffer. Vklite-backed runtimes borrow
 * `desc->buffer`; the caller must keep it alive until the runtime is reset or destroyed.
 *
 * @param runtime the runtime
 * @param buffer_id the DRP2 buffer id to register
 * @param desc the external buffer descriptor
 * @return true on success
 */
DVZ_EXPORT bool dvz_drp2_runtime_register_external_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, const DvzDrp2ExternalBufferDesc* desc);


/**
 * Arm one externally-written buffer handoff for the next BufferToTexture copy from this buffer.
 *
 * The runtime borrows `desc->semaphore`. A vklite-backed runtime waits for `wait_value` at the
 * transfer stage, acquires the source buffer for transfer reads, copies it, releases transfer-read
 * access, and signals `signal_value` from that same submission. A second arm is rejected until the
 * pending handoff is consumed. Semantic-only runtimes validate the one-shot state without requiring
 * a semaphore wrapper.
 *
 * @param runtime the runtime
 * @param buffer_id registered external buffer id
 * @param desc timeline handoff values and borrowed semaphore
 * @return true when the handoff was armed
 */
DVZ_EXPORT bool dvz_drp2_runtime_arm_external_buffer_timeline(
    DvzDrp2Runtime* runtime, uint64_t buffer_id,
    const DvzDrp2ExternalBufferTimelineDesc* desc);


/**
 * Return whether an external buffer has an armed handoff awaiting its next BufferToTexture copy.
 *
 * @param runtime the runtime
 * @param buffer_id registered external buffer id
 * @return true when one handoff is pending
 */
DVZ_EXPORT bool dvz_drp2_runtime_external_buffer_timeline_pending(
    const DvzDrp2Runtime* runtime, uint64_t buffer_id);



/**
 * Validate a DRP2 command stream against the backend-agnostic semantic rules.
 *
 * @param stream the command stream
 * @return the validation result
 */
DVZ_EXPORT DvzDrp2ValidationResult
dvz_drp2_validate_stream(const DvzDrp2CommandStream* stream);



/**
 * Execute a command stream through a DRP2 runtime skeleton.
 *
 * A backend execution failure may occur after earlier commands have changed backend state, so the
 * runtime rejects subsequent operations until dvz_drp2_runtime_reset() restores an empty,
 * synchronized state.
 *
 * An execution records into a borrowed frame only after that recording was armed with
 * dvz_drp2_runtime_attach_frame_target_ex() or dvz_drp2_runtime_begin_frame_recording().
 * While any recording is open or submitted but not declared completed, a nonempty stream without
 * an armed recording is rejected before changing state. The result has `ok == false`,
 * `DVZ_DRP2_VALIDATION_INVALID_STATE` and command index zero. This rejection does not poison the
 * runtime. Record the work into the next borrowed recording, or retry after all recordings finish.
 * Replaced or destroyed backend objects remain alive until recordings that may use them finish.
 *
 * @param runtime the runtime
 * @param stream the command stream
 * @return the semantic-validation result for semantic-only runtimes, otherwise the backend
 * execution result; `ok` is false when either stage fails
 */
DVZ_EXPORT DvzDrp2ValidationResult
dvz_drp2_runtime_execute(DvzDrp2Runtime* runtime, const DvzDrp2CommandStream* stream);


/**
 * Attach a borrowed stream frame as a runtime render target.
 *
 * Compatibility entry for dvz_drp2_runtime_attach_frame_target_ex() that does not return the
 * frame token. Without the token, the host cannot declare the recording submitted, completed or
 * discarded, so it stays open until the runtime is reset or destroyed. Attaching the same command
 * buffer again continues that recording; attaching another command buffer is rejected while it
 * stays open. Hosts that render more than one recording between resets must use the token form.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to expose for render passes
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @return whether the frame target was attached
 */
DVZ_EXPORT bool dvz_drp2_runtime_attach_frame_target(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame);


/**
 * Attach a borrowed stream frame as a runtime render target and identify its recording.
 *
 * The runtime retains the frame's borrowed color image, optional depth image, image views, and
 * command-buffer handles under `texture_id`. They must remain valid while the target retains them
 * and until every recording that uses them has completed or been permanently abandoned. Replacing
 * the target does not release outstanding GPU references. The command buffer must be recording.
 * The next dvz_drp2_runtime_execute() records into it. The runtime never begins, ends, resets,
 * submits or destroys it.
 *
 * Pass a zero-initialized token to start a new recording. The runtime allows one open recording
 * at a time, and at most DVZ_DRP2_MAX_PENDING_FRAMES recordings between the oldest one not yet
 * completed or discarded and the newest. Pass the open recording's token back, with the same
 * command buffer, to attach it again before a later execution into the same recording. Any other
 * token value is rejected.
 *
 * After attaching, the host declares the recording's fate exactly once with
 * dvz_drp2_runtime_frame_submitted() or dvz_drp2_runtime_frame_discarded(), and declares a
 * submitted recording finished with dvz_drp2_runtime_frame_completed().
 *
 * A live runtime-owned texture id cannot be replaced by a borrowed target. Destroy it first or
 * choose another id. Reattaching an existing borrowed target is allowed.
 * On failure, the runtime state and `*token` are unchanged.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to expose for render passes
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @param token in: zero for a new recording, or the open recording's token; out: its token
 * @return whether the frame target was attached
 */
DVZ_EXPORT bool dvz_drp2_runtime_attach_frame_target_ex(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame,
    DvzDrp2FrameToken* token);


/**
 * Open or continue a borrowed recording without attaching a render target.
 *
 * Use this for transfer-only or offscreen work and dvz_drp2_runtime_copy_texture_to_frame().
 * Only the frame's command buffer is used; it must already be recording. The token and lifecycle
 * rules match dvz_drp2_runtime_attach_frame_target_ex(). This arms the next runtime execution.
 *
 * @param runtime the runtime
 * @param frame the borrowed frame with a recording command buffer
 * @param token in: zero for a new recording, or the open recording's token; out: its token
 * @return whether the recording was armed
 */
DVZ_EXPORT bool dvz_drp2_runtime_begin_frame_recording(
    DvzDrp2Runtime* runtime, const DvzStreamFrame* frame, DvzDrp2FrameToken* token);


/**
 * Declare that the host submitted an open borrowed recording.
 *
 * Call after the host's queue submission of the recording's command buffer on the runtime device's
 * main queue returned success, and before any later attach. Recordings are submitted in the order
 * they were attached. The runtime makes no Vulkan call here.
 *
 * Stale, repeated or foreign tokens are ignored. This call is accepted on a runtime that rejects
 * operations after a backend failure, because the host may still submit the failed recording.
 *
 * @param runtime the runtime
 * @param token the open recording's token
 * @return true when an open recording became submitted
 */
DVZ_EXPORT bool dvz_drp2_runtime_frame_submitted(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token);


/**
 * Declare that a submitted borrowed recording finished executing on the device.
 *
 * Call only after the host has proof of completion, such as a waited fence or timeline value from
 * that submission. Objects the runtime kept alive for this recording are freed once every earlier
 * recording is also completed or discarded. Completion of one recording is never inferred from
 * another.
 *
 * Stale, repeated or foreign tokens are ignored, and so are tokens of recordings not yet declared
 * submitted.
 *
 * @param runtime the runtime
 * @param token the submitted recording's token
 * @return true when a submitted recording became completed
 */
DVZ_EXPORT bool dvz_drp2_runtime_frame_completed(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token);


/**
 * Declare that the host will never submit an open borrowed recording.
 *
 * The runtime requires dvz_drp2_runtime_reset() before further work because discarded commands
 * did not apply their uploads or layout transitions. Completion notifications for earlier submitted
 * recordings remain accepted. The host must permanently abandon this recording before resetting,
 * re-recording or freeing its command buffer. Objects the runtime kept
 * alive for this recording are freed once every earlier recording is also completed or discarded,
 * so discarding a newer recording never frees objects an older pending recording still uses.
 *
 * Stale, repeated or foreign tokens are ignored, and so are tokens of submitted recordings.
 *
 * @param runtime the runtime
 * @param token the open recording's token
 * @return true when an open recording became discarded
 */
DVZ_EXPORT bool dvz_drp2_runtime_frame_discarded(DvzDrp2Runtime* runtime, DvzDrp2FrameToken token);


/**
 * Record a copy from a runtime-owned texture into a borrowed stream frame.
 *
 * The destination frame must declare `DVZ_STREAM_FRAME_USAGE_COPY_DST`, and its command buffer must
 * be the command buffer of the runtime's open recording, so that the source texture stays alive
 * until that recording completes or is discarded. This call records into the borrowed command
 * buffer without ending, submitting, resetting, or destroying it.
 *
 * @param runtime the runtime
 * @param texture_id the DRP2 texture id to copy from
 * @param frame the borrowed stream frame whose command buffer is currently recording
 * @return whether the copy commands were recorded
 */
DVZ_EXPORT bool dvz_drp2_runtime_copy_texture_to_frame(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame);


/**
 * Download bytes from a DRP2 buffer into CPU memory.
 *
 * Must be called after dvz_drp2_runtime_execute() has completed. Returns false without changing
 * state while any borrowed recording is open, or submitted but not declared completed: its writes
 * may not have run yet. The requested byte range must fit
 * in a live buffer created with `DVZ_DRP2_BUFFER_USAGE_MAP_READ`. A successful download whose
 * buffer id, offset, and size exactly match the oldest pending QueueSubmit readback acknowledges
 * and consumes that request; an ad-hoc or out-of-order download of another valid range does not
 * release a pending readback pin.
 *
 * @param runtime the vklite runtime
 * @param buffer_id the DRP2 buffer id used in the stream
 * @param offset byte offset within the buffer
 * @param size number of bytes to read
 * @param dst destination CPU buffer (caller-allocated, at least size bytes)
 * @return true when the live buffer and byte range are valid and the bytes were copied
 */
DVZ_EXPORT bool dvz_drp2_runtime_download_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, uint64_t offset, uint64_t size, void* dst);

EXTERN_C_OFF
