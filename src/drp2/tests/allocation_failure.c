/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 allocation-failure tests                                                                */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>
#include <string.h>

#include "_alloc.h"
#include "_assertions.h"
#include "../_runtime.h"
#include "../_stream.h"
#include "datoviz/drp2.h"
#include "datoviz_testing.h"
#include "test_drp2.h"
#include "test_drp2_helpers.h"
#include "testing.h"

#if DVZ_DRP2_HAS_VKLITE
#include <volk.h>

#include "../../vklite/_buffers.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/vk/memory.h"
#include "datoviz/vklite/buffers.h"
#include "datoviz/vklite/descriptors.h"
#endif



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Reject a calloc request made through the process allocator.
 *
 * @param count allocation element count
 * @param size allocation element size
 * @return always NULL
 */
static void* _reject_calloc(DvzSize count, DvzSize size)
{
    (void)count;
    (void)size;
    return NULL;
}



#if DVZ_DRP2_HAS_VKLITE
/**
 * Reject a realloc request made through the process allocator.
 *
 * @param pointer previous allocation
 * @param size requested byte size
 * @return always NULL
 */
static void* _reject_realloc(void* pointer, DvzSize size)
{
    (void)pointer;
    (void)size;
    return NULL;
}



/**
 * Read device storage through an independent owned transfer, bypassing a poisoned runtime.
 *
 * @param ctx GPU context owning the device and allocator
 * @param source buffer with transfer-source usage
 * @param size number of bytes to read from offset zero
 * @param out destination CPU bytes
 * @return whether the copy and download succeeded
 */
static bool _read_device_buffer(DvzGpuCtx* ctx, DvzBuffer* source, DvzSize size, void* out)
{
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    DvzBuffer* readback = dvz_buffer_create_wrapper();
    if (readback == NULL)
        return false;
    dvz_buffer(device, dvz_gpu_ctx_alloc(ctx), readback);
    dvz_buffer_size(readback, size);
    dvz_buffer_usage(readback, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    dvz_buffer_flags(readback, DVZ_ALLOC_HOST_ACCESS_RANDOM);
    bool ok = dvz_buffer_create(readback) == 0;
    DvzCommands* cmds = ok ? _vklite_owned_commands_create(device) : NULL;
    ok = cmds != NULL && _vklite_owned_commands_begin(cmds) == 0;
    if (ok)
    {
        VkBufferCopy copy = {.size = size};
        vkCmdCopyBuffer(
            dvz_commands_handle(cmds), dvz_buffer_handle(source), dvz_buffer_handle(readback), 1,
            &copy);
        ok = _vklite_owned_commands_end_submit(cmds, 0).ok;
    }
    _vklite_owned_commands_destroy(cmds);
    ok = ok && _dvz_buffer_download_result(readback, 0, size, out) == 0;
    dvz_buffer_destroy(readback);
    dvz_buffer_free(readback);
    return ok;
}
#endif



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

/**
 * Keep every label available when optional ID-index growth fails, then recover indexing.
 *
 * @param suite test suite
 * @param item test item
 * @return zero on success
 */
int test_drp2_stream_label_index_allocation_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    for (uint64_t id = 1; id <= 64; id++)
        AT(dvz_drp2_stream_set_label(stream, id, "before"));
    AT(stream->label_index != NULL);
    const DvzAllocator* previous_allocator = dvz_get_allocator();
    DvzAllocator failing_allocator = *previous_allocator;
    failing_allocator.calloc_fn = _reject_calloc;
    dvz_set_allocator(&failing_allocator);
    bool appended = dvz_drp2_stream_set_label(stream, UINT64_MAX, "during");
    bool replaced = dvz_drp2_stream_set_label(stream, 1, "updated");
    dvz_set_allocator(previous_allocator);
    AT(appended && replaced);
    AT(stream->label_index == NULL);
    AT(stream->label_count == 65);
    for (uint64_t id = 1; id <= 64; id++)
    {
        const char* label = dvz_drp2_stream_label(stream, id);
        AT(label != NULL && strcmp(label, id == 1 ? "updated" : "before") == 0);
    }
    AT(strcmp(dvz_drp2_stream_label(stream, UINT64_MAX), "during") == 0);
    AT(dvz_drp2_stream_label(stream, 12345) == NULL);
    AT(dvz_drp2_stream_set_label(stream, 66, "after"));
    AT(stream->label_index != NULL);
    AT(strcmp(dvz_drp2_stream_label(stream, UINT64_MAX), "during") == 0);
    AT(strcmp(dvz_drp2_stream_label(stream, 1), "updated") == 0);
    dvz_drp2_stream_destroy(stream);
    return 0;
}



#if DVZ_DRP2_HAS_VKLITE
/**
 * Verify lightweight wrapper constructors report heap allocation failure.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_wrapper_allocation_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    const DvzAllocator* previous_allocator = dvz_get_allocator();
    DvzAllocator failing_allocator = *previous_allocator;
    failing_allocator.calloc_fn = _reject_calloc;
    dvz_set_allocator(&failing_allocator);
    DvzBuffer* buffer = dvz_buffer_create_wrapper();
    DvzDescriptors* descriptors = dvz_descriptors_create_wrapper();
    DvzAllocation* allocation = dvz_allocation_create();
    DvzVma* allocator = dvz_allocator_create();
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    dvz_set_allocator(previous_allocator);

    AT(buffer == NULL);
    AT(descriptors == NULL);
    AT(allocation == NULL);
    AT(allocator == NULL);
    AT(runtime == NULL);

    // Both constructors remain usable after restoring allocation.
    allocator = dvz_allocator_create();
    runtime = dvz_drp2_runtime_vklite(&cfg);
    AT(allocator != NULL);
    AT(runtime != NULL);
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_allocator_free(allocator);
    return 0;
}



/**
 * Preserve deferred-storage invariants when initial allocation fails, then allow retry.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_deferred_initial_allocation_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    Drp2VkliteState state = {0};
    Drp2VkliteObject object = {
        .id = 1, .kind = DRP2_OBJECT_TEXTURE, .borrowed_frame_target = true};
    const uint64_t token = 1;
    const DvzAllocator* previous_allocator = dvz_get_allocator();
    DvzAllocator failing_allocator = *previous_allocator;
    failing_allocator.calloc_fn = _reject_calloc;
    failing_allocator.realloc_fn = _reject_realloc;
    dvz_set_allocator(&failing_allocator);
    bool deferred = _vklite_defer_destroy_object(&state, &object, token);
    bool reserved = _vklite_deferred_reserve(&state, 1);
    dvz_set_allocator(previous_allocator);

    AT(!deferred);
    AT(!reserved);
    AT(object.id == 1);
    AT(!object.destroyed);
    AT(state.deferred == NULL);
    AT(state.deferred_count == 0);
    AT(state.deferred_capacity == 0);

    AT(_vklite_deferred_reserve(&state, 1));
    AT(state.deferred != NULL);
    AT(_vklite_defer_destroy_object(&state, &object, token));
    AT(state.deferred_count == 1);
    _vklite_state_cleanup(&state);
    return 0;
}
#endif



/**
 * Preserve all committed semantic arrays when cloning one of them fails.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_semantic_clone_allocation_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, 64, DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_create_buffer(setup, 2, 64, DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(setup, 3));
    AT(dvz_drp2_stream_finish_command_encoder(setup, 3, 4));
    AT(dvz_drp2_stream_queue_submit_readback(setup, 4, 5, 1, 0, 16));
    AT(dvz_drp2_stream_begin_command_encoder(setup, 6));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(setup, 6, 1, 0, 2, 0, 16));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);

    const Drp2TestAllocationSite sites[] = {
        DRP2_TEST_ALLOC_SEMANTIC_OBJECTS,
        DRP2_TEST_ALLOC_SEMANTIC_REFERENCES,
        DRP2_TEST_ALLOC_SEMANTIC_READBACKS,
    };
    for (uint32_t i = 0; i < sizeof(sites) / sizeof(sites[0]); i++)
    {
        Drp2RuntimeState* state = runtime->semantic_state;
        Drp2Object* objects = state->objects;
        Drp2WorkReference* references = state->references;
        Drp2PendingReadback* readbacks = state->pending_readbacks;
        runtime->test_alloc_site = sites[i];
        runtime->test_alloc_fail_at = 1;
        DvzDrp2CommandStream* empty = dvz_drp2_stream();
        ANN(empty);
        if (i == 0)
        {
            DvzDrp2Runtime* other = dvz_drp2_runtime_vklite(&cfg);
            ANN(other);
            result = dvz_drp2_runtime_execute(other, empty);
            AT(result.ok);
            AT(runtime->test_alloc_site == sites[i]);
            AT(runtime->test_alloc_fail_at == 1);
            dvz_drp2_runtime_destroy(other);
        }
        result = dvz_drp2_runtime_execute(runtime, empty);
        AT(!result.ok);
        AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
        AT(runtime->semantic_state == state);
        AT(state->objects == objects);
        AT(state->references == references);
        AT(state->pending_readbacks == readbacks);
        AT(state->reference_count == 2);
        AT(state->pending_readback_count == 1);
        AT(_drp2_find_any_object(state, 1)->size == 64);
        AT(references[0].owner_id == 6 && references[0].resource_id == 1);
        AT(references[1].owner_id == 6 && references[1].resource_id == 2);
        AT(readbacks[0].submission_id == 5 && readbacks[0].buffer_id == 1);
        AT(readbacks[0].offset == 0 && readbacks[0].size == 16);
        result = dvz_drp2_runtime_execute(runtime, empty);
        AT(result.ok);
        AT(runtime->semantic_state->reference_count == 2);
        AT(runtime->semantic_state->pending_readback_count == 1);
        dvz_drp2_stream_destroy(empty);
    }

    DvzDrp2CommandStream* submit = dvz_drp2_stream();
    ANN(submit);
    AT(dvz_drp2_stream_finish_command_encoder(submit, 6, 7));
    AT(dvz_drp2_stream_queue_submit(submit, 7, 8));
    result = dvz_drp2_runtime_execute(runtime, submit);
    AT(result.ok);
    AT(runtime->semantic_state->reference_count == 0);
    AT(_drp2_pending_readback_release(runtime->semantic_state, 1, 0, 16));
    DvzDrp2CommandStream* destroy = dvz_drp2_stream();
    ANN(destroy);
    AT(dvz_drp2_stream_destroy_buffer(destroy, 1));
    AT(dvz_drp2_stream_destroy_buffer(destroy, 2));
    result = dvz_drp2_runtime_execute(runtime, destroy);
    AT(result.ok);

    runtime->test_alloc_site = DRP2_TEST_ALLOC_SEMANTIC_OBJECTS;
    runtime->test_alloc_fail_at = 1;
    dvz_drp2_runtime_reset(runtime);
    AT(runtime->test_alloc_site == DRP2_TEST_ALLOC_NONE);
    AT(runtime->test_alloc_fail_at == 0);
    dvz_drp2_stream_destroy(destroy);
    dvz_drp2_stream_destroy(submit);
    dvz_drp2_stream_destroy(setup);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}



#if DVZ_DRP2_HAS_VKLITE
/**
 * Reject a Vulkan descriptor allocation before bind-group replacement can publish it.
 *
 * @param device unused logical device
 * @param info allocation request
 * @param descriptors output descriptor handles
 * @return deterministic pool exhaustion
 */
static VKAPI_ATTR VkResult VKAPI_CALL _reject_bind_group_descriptors(
    VkDevice device, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* descriptors)
{
    (void)device;
    for (uint32_t i = 0; i < info->descriptorSetCount; i++)
        descriptors[i] = VK_NULL_HANDLE;
    return VK_ERROR_OUT_OF_POOL_MEMORY;
}



/**
 * Preserve an existing bind group when replacement allocation or retirement reserve fails.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_bind_group_replacement_allocation_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, 64, DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_create_buffer(
        setup, 4, 64, DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_create_uniform_bind_group_layout(setup, 2));
    AT(dvz_drp2_stream_create_uniform_bind_group(setup, 3, 2, 1, 0, 64));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    Drp2VkliteState* state = runtime->vklite_state;
    Drp2VkliteObject* initial = _vklite_find(state, 3);
    ANN(initial);
    DvzDescriptors* initial_descriptors = initial->descriptors;
    uint32_t initial_deferred_count = state->deferred_count;

    DvzDrp2CommandStream* replacement = dvz_drp2_stream();
    ANN(replacement);
    AT(dvz_drp2_stream_create_uniform_bind_group(replacement, 3, 2, 4, 0, 64));
    runtime->test_alloc_site = DRP2_TEST_ALLOC_DESCRIPTOR_WRAPPER;
    runtime->test_alloc_fail_at = 1;
    result = _vklite_create_bind_group(state, &replacement->commands[0], 0);
    AT(!result.ok);
    Drp2VkliteObject* retained = _vklite_find(state, 3);
    ANN(retained);
    AT(retained->descriptors == initial_descriptors);
    AT(retained->bind_group_entries[0].resource_id == 1);
    AT(state->deferred_count == initial_deferred_count);

    PFN_vkAllocateDescriptorSets previous = vkAllocateDescriptorSets;
    tst_expect_error_begin(suite);
    vkAllocateDescriptorSets = _reject_bind_group_descriptors;
    result = _vklite_create_bind_group(state, &replacement->commands[0], 0);
    vkAllocateDescriptorSets = previous;
    int expected_errors = tst_expect_error_end(suite);
    AT(expected_errors == 0);
    AT(!result.ok);
    retained = _vklite_find(state, 3);
    ANN(retained);
    AT(retained->descriptors == initial_descriptors);
    AT(retained->bind_group_entries[0].resource_id == 1);
    AT(state->deferred_count == initial_deferred_count);

    result = _vklite_create_bind_group(state, &replacement->commands[0], 0);
    AT(result.ok);
    Drp2VkliteObject* replaced = _vklite_find(state, 3);
    ANN(replaced);
    AT(replaced->bind_group_entries[0].resource_id == 4);

    DvzDescriptors* replacement_descriptors = replaced->descriptors;
    DvzDrp2CommandStream* replacement_back = dvz_drp2_stream();
    ANN(replacement_back);
    AT(dvz_drp2_stream_create_uniform_bind_group(replacement_back, 3, 2, 1, 0, 64));
    const uint64_t generation = runtime->frame_latest + 1;
    runtime->frame_latest = generation;
    runtime->test_alloc_site = DRP2_TEST_ALLOC_DEFERRED_RESERVE;
    runtime->test_alloc_fail_at = 1;
    result = _vklite_create_bind_group(state, &replacement_back->commands[0], 0);
    AT(!result.ok);
    retained = _vklite_find(state, 3);
    ANN(retained);
    AT(retained->descriptors == replacement_descriptors);
    AT(retained->bind_group_entries[0].resource_id == 4);
    AT(state->deferred_count == initial_deferred_count);
    result = _vklite_create_bind_group(state, &replacement_back->commands[0], 0);
    AT(result.ok);
    AT(_vklite_find(state, 3)->bind_group_entries[0].resource_id == 1);
    AT(state->deferred_count == initial_deferred_count + 1);
    _vklite_retire_generations(state, generation);
    runtime->frame_frontier = generation;
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(replacement_back);
    dvz_drp2_stream_destroy(replacement);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



/**
 * Preserve a buffer and all dependent descriptors across injected replacement failures.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_buffer_replacement_allocation_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, 16,
        DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_SRC |
            DVZ_DRP2_BUFFER_USAGE_COPY_DST |
            DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_write_buffer_base64(setup, 1, 0, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_create_uniform_bind_group_layout(setup, 2));
    AT(dvz_drp2_stream_create_uniform_bind_group_layout(setup, 3));
    AT(dvz_drp2_stream_create_uniform_bind_group(setup, 4, 2, 1, 0, 16));
    AT(dvz_drp2_stream_create_uniform_bind_group(setup, 5, 3, 1, 0, 16));
    AT(dvz_drp2_stream_create_buffer(setup, 6, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(setup, 7));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(setup, 7, 1, 0, 6, 0, 16));
    AT(dvz_drp2_stream_finish_command_encoder(setup, 7, 8));
    AT(dvz_drp2_stream_queue_submit(setup, 8, 9));

    DvzDrp2CommandStream* replacement = dvz_drp2_stream();
    ANN(replacement);
    AT(dvz_drp2_stream_create_buffer(
        replacement, 1, 32,
        DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
            DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    const Drp2TestAllocationSite sites[] = {
        DRP2_TEST_ALLOC_BUFFER_WRAPPER,
        DRP2_TEST_ALLOC_DESCRIPTOR_REPLACEMENTS,
        DRP2_TEST_ALLOC_DESCRIPTOR_WRAPPER,
        DRP2_TEST_ALLOC_DEFERRED_RESERVE,
    };
    const uint32_t ordinals[] = {1, 1, 2, 1};
    for (uint32_t i = 0; i < sizeof(sites) / sizeof(sites[0]); i++)
    {
        dvz_drp2_runtime_reset(runtime);
        DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
        AT(result.ok);
        Drp2VkliteState* state = runtime->vklite_state;
        Drp2VkliteObject* buffer = _vklite_find(state, 1);
        Drp2VkliteObject* first_group = _vklite_find(state, 4);
        Drp2VkliteObject* second_group = _vklite_find(state, 5);
        ANN(buffer);
        ANN(first_group);
        ANN(second_group);
        DvzBuffer* old_buffer = buffer->buffer;
        DvzDescriptors* old_first_descriptors = first_group->descriptors;
        DvzDescriptors* old_second_descriptors = second_group->descriptors;
        uint32_t old_deferred_count = state->deferred_count;
        if (sites[i] == DRP2_TEST_ALLOC_DEFERRED_RESERVE)
        {
            runtime->frame_latest++;
            runtime->frame_armed = true;
        }
        runtime->test_alloc_site = sites[i];
        runtime->test_alloc_fail_at = ordinals[i];
        result = dvz_drp2_runtime_execute(runtime, replacement);
        AT(!result.ok);
        AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
        AT(result.command_index == 0);
        AT(runtime->backend_failed);
        AT(runtime->test_alloc_site == DRP2_TEST_ALLOC_NONE);
        AT(runtime->test_alloc_fail_at == 0);
        AT(_drp2_find_any_object(runtime->semantic_state, 1)->size == 16);
        AT(_vklite_find(state, 1)->buffer == old_buffer);
        AT(_vklite_find(state, 4)->descriptors == old_first_descriptors);
        AT(_vklite_find(state, 5)->descriptors == old_second_descriptors);
        AT(state->deferred_count == old_deferred_count);
        uint8_t downloaded[16] = {0};
        dvz_buffer_download(old_buffer, 0, sizeof(downloaded), downloaded);
        for (uint32_t j = 0; j < sizeof(downloaded); j++)
            AT(downloaded[j] == j + 1);
        runtime->frame_frontier = runtime->frame_latest;

        DvzDrp2CommandStream* rejected = dvz_drp2_stream();
        ANN(rejected);
        result = dvz_drp2_runtime_execute(runtime, rejected);
        AT(!result.ok);
        AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
        dvz_drp2_stream_destroy(rejected);
        dvz_drp2_runtime_reset(runtime);
        AT(!runtime->backend_failed);
        result = dvz_drp2_runtime_execute(runtime, setup);
        AT(result.ok);
    }
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(replacement);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



/**
 * Keep a configured buffer wrapper reusable when allocation-wrapper creation fails.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_buffer_allocation_wrapper_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    if (!drp2_test_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return 0;
    }
    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "no GPU");
        return 0;
    }
    DvzBuffer* buffer = dvz_buffer_create_wrapper();
    ANN(buffer);
    dvz_buffer(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx), buffer);
    dvz_buffer_size(buffer, 64);
    dvz_buffer_usage(buffer, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    const DvzAllocator* previous_allocator = dvz_get_allocator();
    DvzAllocator failing_allocator = *previous_allocator;
    failing_allocator.calloc_fn = _reject_calloc;
    dvz_set_allocator(&failing_allocator);
    int create_result = dvz_buffer_create(buffer);
    dvz_set_allocator(previous_allocator);
    AT(create_result != 0);
    AT(dvz_buffer_handle(buffer) == VK_NULL_HANDLE);
    AT(dvz_buffer_create(buffer) == 0);
    AT(dvz_buffer_handle(buffer) != VK_NULL_HANDLE);
    dvz_buffer_destroy(buffer);
    dvz_buffer_free(buffer);
    AT(drp2_test_vklite_validation_clean(suite, ctx));
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Poison the runtime and keep storage intact when a standalone staged write fails before effects.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_standalone_write_failure_poisons(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    enum
    {
        SIZE = 4096
    };
    uint8_t initial[SIZE] = {0};
    uint8_t update[100] = {0};
    uint8_t contents[SIZE] = {0};
    for (uint32_t i = 0; i < SIZE; i++)
        initial[i] = (uint8_t)(i * 3 + 1);
    for (uint32_t i = 0; i < sizeof(update); i++)
        update[i] = (uint8_t)(255 - i);

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, SIZE,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_COPY_SRC |
            DVZ_DRP2_BUFFER_USAGE_VERTEX));
    DvzDrp2CommandStream* fill = dvz_drp2_stream();
    ANN(fill);
    AT(dvz_drp2_stream_write_buffer_bytes(fill, 1, 0, SIZE, initial));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    AT(drp2_test_force_unmappable_buffer(runtime, 1));
    AT(dvz_drp2_runtime_execute(runtime, fill).ok);
    Drp2VkliteObject* object = _vklite_find(runtime->vklite_state, 1);
    ANN(object);
    ANN(object->buffer);

    // The unaligned write needs staging; its allocation fails before any transfer is recorded.
    DvzDrp2CommandStream* write = dvz_drp2_stream();
    ANN(write);
    AT(dvz_drp2_stream_write_buffer_bytes(write, 1, 1, sizeof(update), update));
    runtime->test_alloc_site = DRP2_TEST_ALLOC_BUFFER_WRAPPER;
    runtime->test_alloc_fail_at = 1;
    tst_expect_error_begin(suite);
    result = dvz_drp2_runtime_execute(runtime, write);
    const int expected_errors = tst_expect_error_end(suite);
    AT(expected_errors == 0);
    AT(runtime->test_alloc_site == DRP2_TEST_ALLOC_NONE);
    AT(runtime->test_alloc_fail_at == 0);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(result.command_index == 0);
    AT(runtime->backend_failed);
    AT(_read_device_buffer(ctx, object->buffer, SIZE, contents));
    AT(memcmp(contents, initial, SIZE) == 0);

    DvzDrp2CommandStream* rejected = dvz_drp2_stream();
    ANN(rejected);
    tst_expect_error_begin(suite);
    result = dvz_drp2_runtime_execute(runtime, rejected);
    (void)tst_expect_error_end(suite);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);

    // After reset, the same staged write succeeds.
    AT(dvz_drp2_runtime_execute(runtime, setup).ok);
    AT(drp2_test_force_unmappable_buffer(runtime, 1));
    AT(dvz_drp2_runtime_execute(runtime, fill).ok);
    AT(dvz_drp2_runtime_execute(runtime, write).ok);
    object = _vklite_find(runtime->vklite_state, 1);
    ANN(object);
    AT(_read_device_buffer(ctx, object->buffer, SIZE, contents));
    bool updated = true;
    for (uint32_t i = 0; i < SIZE; i++)
    {
        const uint8_t expected = i >= 1 && i < 1 + sizeof(update) ? update[i - 1] : initial[i];
        updated = updated && contents[i] == expected;
    }
    AT(updated);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(rejected);
    dvz_drp2_stream_destroy(write);
    dvz_drp2_stream_destroy(fill);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



/*************************************************************************************************/
/*  Checked-completion injection                                                                 */
/*************************************************************************************************/

static PFN_vkQueueWaitIdle _real_queue_wait_idle = NULL;
static PFN_vkDeviceWaitIdle _real_device_wait_idle = NULL;
static VkResult _injected_wait_result = VK_SUCCESS;



/**
 * Reject a queue submission before the queue receives any work.
 *
 * @param queue unused queue
 * @param count unused submit count
 * @param submits unused submit infos
 * @param fence unused fence
 * @return deterministic device-memory exhaustion
 */
static VKAPI_ATTR VkResult VKAPI_CALL
_reject_queue_submit2(VkQueue queue, uint32_t count, const VkSubmitInfo2* submits, VkFence fence)
{
    (void)queue;
    (void)count;
    (void)submits;
    (void)fence;
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}



/**
 * Wait for the queue, then report the injected result instead of success.
 *
 * The real wait keeps the GPU state valid for later checks; the caller only sees the failure.
 *
 * @param queue queue to wait on
 * @return the injected result when the real wait succeeded
 */
static VKAPI_ATTR VkResult VKAPI_CALL _queue_wait_then_fail(VkQueue queue)
{
    VkResult res = _real_queue_wait_idle(queue);
    return res != VK_SUCCESS ? res : _injected_wait_result;
}



/**
 * Wait for the device, then report the injected result instead of success.
 *
 * @param device device to wait on
 * @return the injected result when the real wait succeeded
 */
static VKAPI_ATTR VkResult VKAPI_CALL _device_wait_then_fail(VkDevice device)
{
    VkResult res = _real_device_wait_idle(device);
    return res != VK_SUCCESS ? res : _injected_wait_result;
}



/**
 * Count deferred objects retained because their submitted work has unproven completion.
 *
 * @param runtime runtime to inspect
 * @param staging_count output count of retained objects holding a buffer
 * @return number of unproven deferred objects
 */
static uint32_t _unproven_count(const DvzDrp2Runtime* runtime, uint32_t* staging_count)
{
    uint32_t count = 0;
    *staging_count = 0;
    const Drp2VkliteState* state = runtime->vklite_state;
    for (uint32_t i = 0; state != NULL && i < state->deferred_count; i++)
    {
        if (state->deferred[i].generation != DRP2_UNPROVEN_GENERATION)
            continue;
        count++;
        if (state->deferred[i].object.buffer != NULL)
            (*staging_count)++;
    }
    return count;
}



/**
 * Create buffer 1 as unmappable transfer storage and fill it with known bytes.
 *
 * @param runtime runtime without buffer 1
 * @param size buffer size in bytes
 * @param initial initial bytes
 * @return whether setup succeeded
 */
static bool _setup_staged_buffer(DvzDrp2Runtime* runtime, uint64_t size, const uint8_t* initial)
{
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    DvzDrp2CommandStream* fill = dvz_drp2_stream();
    bool ok = setup != NULL && fill != NULL &&
              dvz_drp2_stream_hello_renderer(setup, "test-client") &&
              dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer") &&
              dvz_drp2_stream_create_buffer(
                  setup, 1, size,
                  DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_COPY_SRC |
                      DVZ_DRP2_BUFFER_USAGE_VERTEX) &&
              dvz_drp2_stream_write_buffer_bytes(fill, 1, 0, size, initial);
    ok = ok && dvz_drp2_runtime_execute(runtime, setup).ok;
    ok = ok && drp2_test_force_unmappable_buffer(runtime, 1);
    ok = ok && dvz_drp2_runtime_execute(runtime, fill).ok;
    dvz_drp2_stream_destroy(fill);
    dvz_drp2_stream_destroy(setup);
    return ok;
}



/**
 * Read buffer 1 through an independent transfer and compare it with expected bytes.
 *
 * @param ctx GPU context
 * @param runtime runtime owning buffer 1
 * @param size number of bytes to compare
 * @param expected expected bytes
 * @return whether the buffer holds exactly the expected bytes
 */
static bool
_buffer_matches(DvzGpuCtx* ctx, DvzDrp2Runtime* runtime, uint64_t size, const uint8_t* expected)
{
    Drp2VkliteObject* object =
        runtime->vklite_state != NULL ? _vklite_find(runtime->vklite_state, 1) : NULL;
    uint8_t* contents = (uint8_t*)dvz_calloc(1, size);
    bool ok = object != NULL && object->buffer != NULL && contents != NULL &&
              _read_device_buffer(ctx, object->buffer, size, contents) &&
              memcmp(contents, expected, size) == 0;
    dvz_free(contents);
    return ok;
}



/**
 * Execute one stream while expecting the failure to log errors.
 *
 * @param suite test suite collecting expected errors
 * @param runtime runtime to execute on
 * @param stream stream to execute
 * @param logged output whether the expected errors were logged
 * @return validation result
 */
static DvzDrp2ValidationResult _execute_expect_errors(
    TstContext* suite, DvzDrp2Runtime* runtime, const DvzDrp2CommandStream* stream, bool* logged)
{
    tst_expect_error_begin(suite);
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    *logged = tst_expect_error_end(suite) == 0;
    return result;
}



/**
 * Keep staged-write resources until a checked wait proves completion after injected failures.
 *
 * Covers a rejected submission, a failed queue wait without device loss, a refused reset after a
 * failed device wait, a queue wait reporting device loss, and an inline update whose wait fails.
 * Every replaced Vulkan function is restored before the assertions that follow it.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_standalone_write_checked_completion(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    enum
    {
        SIZE = 4096,
        OFFSET = 1,
        COUNT = 100
    };
    uint8_t initial[SIZE] = {0};
    uint8_t updated[SIZE] = {0};
    uint8_t update[COUNT] = {0};
    for (uint32_t i = 0; i < SIZE; i++)
        initial[i] = (uint8_t)(i * 3 + 1);
    for (uint32_t i = 0; i < COUNT; i++)
        update[i] = (uint8_t)(255 - i);
    dvz_memcpy(updated, sizeof(updated), initial, SIZE);
    dvz_memcpy(updated + OFFSET, sizeof(updated) - OFFSET, update, COUNT);

    // The unaligned write needs staging and one owned submission.
    DvzDrp2CommandStream* write = dvz_drp2_stream();
    ANN(write);
    AT(dvz_drp2_stream_write_buffer_bytes(write, 1, OFFSET, COUNT, update));
    uint32_t staging = 0;
    bool logged = false;

    // A rejected submission leaves resources unaffected: staging is freed, bytes are unchanged.
    AT(_setup_staged_buffer(runtime, SIZE, initial));
    const uint32_t deferred_before = runtime->vklite_state->deferred_count;
    PFN_vkQueueSubmit2 real_submit = vkQueueSubmit2;
    vkQueueSubmit2 = _reject_queue_submit2;
    DvzDrp2ValidationResult result = _execute_expect_errors(suite, runtime, write, &logged);
    vkQueueSubmit2 = real_submit;
    AT(logged);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 0);
    AT(runtime->vklite_state->deferred_count == deferred_before);
    AT(_buffer_matches(ctx, runtime, SIZE, initial));
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);

    // A failed queue wait proves nothing: staging stays retained and the runtime is poisoned.
    AT(_setup_staged_buffer(runtime, SIZE, initial));
    _real_queue_wait_idle = vkQueueWaitIdle;
    _injected_wait_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    vkQueueWaitIdle = _queue_wait_then_fail;
    result = _execute_expect_errors(suite, runtime, write, &logged);
    vkQueueWaitIdle = _real_queue_wait_idle;
    AT(logged);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 1);
    AT(staging == 1);

    // A reset whose device wait fails keeps every resource and stays poisoned.
    _real_device_wait_idle = vkDeviceWaitIdle;
    vkDeviceWaitIdle = _device_wait_then_fail;
    tst_expect_error_begin(suite);
    dvz_drp2_runtime_reset(runtime);
    logged = tst_expect_error_end(suite) == 0;
    vkDeviceWaitIdle = _real_device_wait_idle;
    AT(logged);
    AT(runtime->backend_failed);
    AT(runtime->vklite_state != NULL);
    AT(_unproven_count(runtime, &staging) == 1);
    AT(staging == 1);
    // The injected wait really completed, so the retained copy ran to completion.
    AT(_buffer_matches(ctx, runtime, SIZE, updated));
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 0);

    // Device loss reported by the queue wait permits teardown: staging is released.
    AT(_setup_staged_buffer(runtime, SIZE, initial));
    _injected_wait_result = VK_ERROR_DEVICE_LOST;
    vkQueueWaitIdle = _queue_wait_then_fail;
    result = _execute_expect_errors(suite, runtime, write, &logged);
    vkQueueWaitIdle = _real_queue_wait_idle;
    AT(logged);
    AT(!result.ok);
    AT(runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 0);
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);

    // An inline update has no staging; its unproven command buffer stays in the pool.
    DvzDrp2CommandStream* inline_write = dvz_drp2_stream();
    ANN(inline_write);
    AT(dvz_drp2_stream_write_buffer_bytes(inline_write, 1, 0, 64, update));
    AT(_setup_staged_buffer(runtime, SIZE, initial));
    _injected_wait_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
    vkQueueWaitIdle = _queue_wait_then_fail;
    result = _execute_expect_errors(suite, runtime, inline_write, &logged);
    vkQueueWaitIdle = _real_queue_wait_idle;
    _injected_wait_result = VK_SUCCESS;
    AT(logged);
    AT(!result.ok);
    AT(runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 0);
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);

    // After recovery the same staged write completes and reports success.
    AT(_setup_staged_buffer(runtime, SIZE, initial));
    AT(dvz_drp2_runtime_execute(runtime, write).ok);
    AT(_buffer_matches(ctx, runtime, SIZE, updated));
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(inline_write);
    dvz_drp2_stream_destroy(write);
    return 0;
}



/**
 * Fail owned command allocation before the first chunk and after a completed chunk.
 *
 * Also checks that the commands wrapper allocator reports NULL instead of asserting.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_standalone_chunk_command_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    // A rejected wrapper allocation returns NULL through the owned helper.
    const DvzAllocator* previous_allocator = dvz_get_allocator();
    DvzAllocator failing_allocator = *previous_allocator;
    failing_allocator.calloc_fn = _reject_calloc;
    dvz_set_allocator(&failing_allocator);
    DvzCommands* wrapper = dvz_commands_create_wrapper();
    DvzCommands* owned = _vklite_owned_commands_create(dvz_gpu_ctx_device(ctx));
    dvz_set_allocator(previous_allocator);
    AT(wrapper == NULL);
    AT(owned == NULL);

    // Two staging chunks: 16 MiB, then the 4099-byte tail.
    const uint64_t chunk = 16u * 1024u * 1024u;
    const uint64_t size = chunk + 8192u;
    const uint64_t offset = 3;
    const uint64_t count = chunk + 4099u;
    uint8_t* initial = (uint8_t*)dvz_calloc(1, size);
    uint8_t* update = (uint8_t*)dvz_calloc(1, count);
    uint8_t* expected = (uint8_t*)dvz_calloc(1, size);
    ANN(initial);
    ANN(update);
    ANN(expected);
    for (uint64_t i = 0; i < size; i++)
        initial[i] = (uint8_t)(i * 7 + 5);
    for (uint64_t i = 0; i < count; i++)
        update[i] = (uint8_t)(i * 13 + 11);
    DvzDrp2CommandStream* write = dvz_drp2_stream();
    ANN(write);
    AT(dvz_drp2_stream_write_buffer_bytes(write, 1, offset, count, update));
    uint32_t staging = 0;
    bool logged = false;

    // Before the first transfer: nothing changes.
    AT(_setup_staged_buffer(runtime, size, initial));
    runtime->test_alloc_site = DRP2_TEST_ALLOC_OWNED_COMMANDS;
    runtime->test_alloc_fail_at = 1;
    DvzDrp2ValidationResult result = _execute_expect_errors(suite, runtime, write, &logged);
    AT(logged);
    AT(runtime->test_alloc_site == DRP2_TEST_ALLOC_NONE);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 0);
    AT(_buffer_matches(ctx, runtime, size, initial));
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);

    // After the first chunk completed: only that chunk is written, and the runtime is poisoned.
    AT(_setup_staged_buffer(runtime, size, initial));
    runtime->test_alloc_site = DRP2_TEST_ALLOC_OWNED_COMMANDS;
    runtime->test_alloc_fail_at = 2;
    result = _execute_expect_errors(suite, runtime, write, &logged);
    AT(logged);
    AT(runtime->test_alloc_site == DRP2_TEST_ALLOC_NONE);
    AT(!result.ok);
    AT(runtime->backend_failed);
    AT(_unproven_count(runtime, &staging) == 0);
    dvz_memcpy(expected, size, initial, size);
    dvz_memcpy(expected + offset, size - offset, update, chunk);
    AT(_buffer_matches(ctx, runtime, size, expected));
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);

    // After reset, the whole write succeeds.
    AT(_setup_staged_buffer(runtime, size, initial));
    AT(dvz_drp2_runtime_execute(runtime, write).ok);
    dvz_memcpy(expected + offset, size - offset, update, count);
    AT(_buffer_matches(ctx, runtime, size, expected));
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(write);
    dvz_free(expected);
    dvz_free(update);
    dvz_free(initial);
    return 0;
}
#endif
