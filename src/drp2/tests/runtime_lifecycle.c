/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 runtime lifecycle tests                                                                 */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "../_runtime.h"
#include "../_stream.h"
#include "datoviz/drp2.h"
#include "datoviz_testing.h"
#include "test_drp2.h"
#include "test_drp2_helpers.h"
#include "testing.h"
#include "vulkan_core.h"

#if DVZ_DRP2_HAS_VKLITE
#include "_log.h"
#include "datoviz/vk/device.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/vk/queues.h"
#include "datoviz/vklite/sync.h"
#endif



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

#if DVZ_DRP2_HAS_VKLITE
static void* _reject_deferred_realloc(void* pointer, DvzSize size)
{
    (void)pointer;
    (void)size;
    return NULL;
}
#endif



int test_drp2_runtime_vklite_skeleton_create_destroy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    AT(!cfg.semantic_only);
    AT(dvz_drp2_runtime_vklite(NULL) == NULL);
    AT(dvz_drp2_runtime_vklite(&cfg) == NULL);

    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    dvz_drp2_runtime_destroy(runtime);
    dvz_drp2_runtime_destroy(NULL);
    return 0;
}



int test_drp2_runtime_vklite_skeleton_execute_valid_stream(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);

    DvzDrp2CommandStream* stream = drp2_test_valid_render_stream();
    ANN(stream);
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}



int test_drp2_runtime_vklite_skeleton_execute_invalid_stream(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_write_buffer_base64(stream, 42, 0, 16, "AAAAAAAAAAAAAAAAAAAAAA=="));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(result.command_index == 2);

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}



int test_drp2_runtime_semantic_references_persist_transactionally(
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
    AT(dvz_drp2_stream_create_buffer(setup, 1, 64, DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(setup, 2, 64, DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(setup, 3));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(setup, 3, 1, 0, 2, 0, 16));
    AT(dvz_drp2_stream_finish_command_encoder(setup, 3, 4));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);

    DvzDrp2CommandStream* blocked = dvz_drp2_stream();
    ANN(blocked);
    AT(dvz_drp2_stream_destroy_buffer(blocked, 1));
    result = dvz_drp2_runtime_execute(runtime, blocked);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_USAGE);
    AT(result.command_index == 0);

    DvzDrp2CommandStream* failed_submit = dvz_drp2_stream();
    ANN(failed_submit);
    AT(dvz_drp2_stream_queue_submit(failed_submit, 4, 5));
    AT(dvz_drp2_stream_destroy_buffer(failed_submit, 999));
    result = dvz_drp2_runtime_execute(runtime, failed_submit);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(result.command_index == 1);

    DvzDrp2CommandStream* still_blocked = dvz_drp2_stream();
    ANN(still_blocked);
    AT(dvz_drp2_stream_destroy_buffer(still_blocked, 1));
    result = dvz_drp2_runtime_execute(runtime, still_blocked);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_USAGE);
    AT(result.command_index == 0);

    DvzDrp2CommandStream* submit = dvz_drp2_stream();
    ANN(submit);
    AT(dvz_drp2_stream_queue_submit(submit, 4, 5));
    result = dvz_drp2_runtime_execute(runtime, submit);
    AT(result.ok);

    DvzDrp2CommandStream* destroy = dvz_drp2_stream();
    ANN(destroy);
    AT(dvz_drp2_stream_destroy_buffer(destroy, 1));
    result = dvz_drp2_runtime_execute(runtime, destroy);
    AT(result.ok);

    dvz_drp2_stream_destroy(destroy);
    dvz_drp2_stream_destroy(submit);
    dvz_drp2_stream_destroy(still_blocked);
    dvz_drp2_stream_destroy(failed_submit);
    dvz_drp2_stream_destroy(blocked);
    dvz_drp2_stream_destroy(setup);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}



int test_drp2_runtime_vklite_skeleton_rejects_null_runtime(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2CommandStream* stream = drp2_test_valid_render_stream();
    ANN(stream);

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(NULL, stream);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_ARGUMENT);

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_frame_target_validation(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);

    DvzStreamFrame frame = drp2_test_stream_frame(0x100, 4, 4);
    AT(!dvz_drp2_runtime_attach_frame_target(NULL, 7, &frame));
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 0, &frame));
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, NULL));

    DvzStreamFrame invalid = frame;
    invalid.image = VK_NULL_HANDLE;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.image_view = VK_NULL_HANDLE;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.command_buffer = VK_NULL_HANDLE;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.extent.width = 0;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.color_format = VK_FORMAT_UNDEFINED;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.image_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.usage = DVZ_STREAM_FRAME_USAGE_COPY_DST;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.command_buffer_recording = false;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    invalid = frame;
    invalid.image_borrowed = false;
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 7, &invalid));

    frame.color_format = VK_FORMAT_B8G8R8A8_UNORM;
    frame.usage |= DVZ_STREAM_FRAME_USAGE_COPY_SRC;
    DvzDrp2FrameToken frame_token = {0};
    AT(dvz_drp2_runtime_attach_frame_target_ex(runtime, 7, &frame, &frame_token));
    Drp2Object* frame_target = _drp2_find_any_object(runtime->semantic_state, 7);
    ANN(frame_target);
    AT(frame_target->format == DVZ_FORMAT_B8G8R8A8_UNORM);
    AT(frame_target->sample_count == 1);
    AT((frame_target->usage & DVZ_DRP2_TEXTURE_USAGE_COPY_SRC) != 0);
    AT((frame_target->usage & DVZ_DRP2_TEXTURE_USAGE_COPY_DST) != 0);
    AT(dvz_drp2_runtime_frame_submitted(runtime, frame_token));
    AT(dvz_drp2_runtime_frame_completed(runtime, frame_token));
    frame_token = (DvzDrp2FrameToken){0};
    frame = drp2_test_stream_frame(0x200, 8, 4);
    AT(dvz_drp2_runtime_attach_frame_target_ex(runtime, 7, &frame, &frame_token));
    frame_target = _drp2_find_any_object(runtime->semantic_state, 7);
    ANN(frame_target);
    AT(frame_target->format == DVZ_FORMAT_R8G8B8A8_UNORM);
    AT(frame_target->sample_count == 1);
    AT((frame_target->usage & DVZ_DRP2_TEXTURE_USAGE_COPY_SRC) == 0);
    AT((frame_target->usage & DVZ_DRP2_TEXTURE_USAGE_COPY_DST) != 0);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module(stream, 1, "vertex", "@vertex fn main() {}"));
    AT(dvz_drp2_stream_create_shader_module(stream, 2, "fragment", "@fragment fn main() {}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 4));
    AT(dvz_drp2_stream_begin_render_pass(stream, 5, 4, 7));
    AT(dvz_drp2_stream_set_pipeline(stream, 5, 3));
    AT(dvz_drp2_stream_draw(stream, 5, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 5));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 4, 6));
    AT(dvz_drp2_stream_queue_submit(stream, 6, 8));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);

    AT(dvz_drp2_runtime_frame_submitted(runtime, frame_token));
    AT(dvz_drp2_runtime_frame_completed(runtime, frame_token));
    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}



#if DVZ_DRP2_HAS_VKLITE
int test_drp2_runtime_vklite_deferred_destroy_flush(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    Drp2VkliteState state = {0};
    Drp2VkliteObject object = {
        .id = 77,
        .kind = DRP2_OBJECT_TEXTURE,
        .image_view = (VkImageView)(uintptr_t)0x456,
        .borrowed_frame_target = true,
    };
    VkCommandBuffer command_buffer = (VkCommandBuffer)(uintptr_t)0x123;

    DvzDrp2Runtime runtime = {.vklite_state = &state};
    DvzDrp2CommandStream empty = {0};
    state.active_borrowed_command_buffer = command_buffer;
    state.active_generation = 1;
    DvzDrp2ValidationResult result = _vklite_execute(&runtime, &empty);
    AT(result.ok);
    AT(state.active_borrowed_command_buffer == VK_NULL_HANDLE);
    AT(state.active_generation == 0);

    Drp2VkliteObject* stale_target = _vklite_add(&state, 90, DRP2_OBJECT_TEXTURE);
    ANN(stale_target);
    stale_target->images = dvz_images_create_wrapper();
    ANN(stale_target->images);
    stale_target->image_view = (VkImageView)(uintptr_t)0x456;
    stale_target->borrowed_frame_target = true;
    stale_target->width = 4;
    stale_target->height = 4;
    stale_target->sample_count = 1;
    DvzDrp2Command begin = {.type = DVZ_DRP2_COMMAND_BEGIN_RENDER_PASS};
    begin.u.begin_render_pass.id = 91;
    begin.u.begin_render_pass.texture_id = 90;
    result = _vklite_begin_render_pass(&state, &empty, &begin, 0);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);

    AT(!_vklite_defer_destroy_object(&state, &object, 0));
    AT(!object.destroyed);
    AT(state.deferred_count == 0);

    AT(_vklite_defer_destroy_object(&state, &object, 2));
    AT(object.destroyed);
    AT(state.deferred_count == 1);
    AT(state.deferred[0].generation == 2);
    AT(state.deferred[0].object.id == 77);

    _vklite_retire_generations(&state, 1);
    AT(state.deferred_count == 1);

    _vklite_retire_generations(&state, 2);
    AT(state.deferred_count == 0);

    Drp2VkliteObject first = {
        .id = 78,
        .kind = DRP2_OBJECT_TEXTURE,
        .borrowed_frame_target = true,
    };
    Drp2VkliteObject second = {
        .id = 79,
        .kind = DRP2_OBJECT_TEXTURE,
        .borrowed_frame_target = true,
    };
    AT(_vklite_defer_destroy_object(&state, &first, 1));
    AT(_vklite_defer_destroy_object(&state, &second, 2));
    AT(state.deferred_count == 2);
    _vklite_flush_deferred(&state);
    AT(state.deferred_count == 0);

    Drp2VkliteObject retained = {
        .id = 80,
        .kind = DRP2_OBJECT_BUFFER,
    };
    Drp2VkliteObject queued = {
        .id = 81,
        .kind = DRP2_OBJECT_TEXTURE,
        .borrowed_frame_target = true,
    };
    AT(_vklite_defer_destroy_object(&state, &queued, 2));
    uint32_t live_count = state.deferred_count;
    state.deferred_count = state.deferred_capacity;
    const DvzAllocator* previous_allocator = dvz_get_allocator();
    DvzAllocator failing_allocator = *previous_allocator;
    failing_allocator.realloc_fn = _reject_deferred_realloc;
    dvz_set_allocator(&failing_allocator);
    bool deferred = _vklite_defer_destroy_object(&state, &retained, 2);
    dvz_set_allocator(previous_allocator);
    AT(!deferred);
    AT(!retained.destroyed);
    AT(retained.id == 80);
    AT(state.deferred_count == state.deferred_capacity);
    state.deferred_count = live_count;
    _vklite_flush_deferred(&state);

    _vklite_state_cleanup(&state);
    return 0;
}



/**
 * Reclaim one completed owner's transient resources without consuming another pending owner.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_drp2_runtime_vklite_owner_completed_frame_retirement(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    Drp2VkliteState state = {0};
    DvzDrp2Runtime runtime = {.vklite_state = &state, .frame_runtime_id = 17, .frame_latest = 2};
    state.runtime = &runtime;
    runtime.frames[0] = (Drp2FrameRecord){.generation = 1, .state = DRP2_FRAME_SUBMITTED};
    runtime.frames[1] = (Drp2FrameRecord){.generation = 2, .state = DRP2_FRAME_OPEN};
    DvzDrp2FrameToken first = {.runtime_id = 17, .generation = 1};
    DvzDrp2FrameToken second = {.runtime_id = 17, .generation = 2};
    Drp2VkliteObject a = {.id = 1, .kind = DRP2_OBJECT_TEXTURE};
    Drp2VkliteObject b = {.id = 2, .kind = DRP2_OBJECT_RENDER_PASS};
    AT(_vklite_defer_destroy_object(&state, &a, 1));
    AT(_vklite_defer_destroy_object(&state, &b, 2));
    Drp2VkliteObject* target = _vklite_add(&state, 4, DRP2_OBJECT_TEXTURE);
    ANN(target);
    target->borrowed_frame_target = true;
    target->frame_generation = 1;
    target->command_buffer = (VkCommandBuffer)(uintptr_t)0x123;
    target->image_view = (VkImageView)(uintptr_t)0x789;
    target->depth_images = dvz_images_create_wrapper();
    target->depth_views = dvz_image_views_create_wrapper();
    ANN(target->depth_images);
    ANN(target->depth_views);
    Drp2VkliteObject* newer = _vklite_add(&state, 5, DRP2_OBJECT_TEXTURE);
    ANN(newer);
    newer->borrowed_frame_target = true;
    newer->frame_generation = 2;
    newer->borrowed_frame_depth = true;
    newer->depth_image = (VkImage)(uintptr_t)0xabc;
    newer->depth_image_view = (VkImageView)(uintptr_t)0xdef;
    // Abandoning a newer recording cannot free resources still used by the earlier submission.
    AT(dvz_drp2_runtime_frame_discarded(&runtime, second));
    AT(runtime.backend_failed);
    AT(state.deferred_count == 2);
    AT(runtime.frame_frontier == 0);
    AT(_vklite_find(&state, 4)->depth_images != NULL);
    AT(_vklite_find(&state, 5)->depth_image == (VkImage)(uintptr_t)0xabc);
    AT(!dvz_drp2_runtime_frame_completed(&runtime, second));
    DvzDrp2FrameToken foreign = {.runtime_id = 18, .generation = 1};
    AT(!dvz_drp2_runtime_frame_completed(&runtime, foreign));
    AT(!dvz_drp2_runtime_frame_completed(NULL, first));
    AT(state.deferred_count == 2);
    // Cleanup remains possible after cancellation has required a runtime reset.
    AT(dvz_drp2_runtime_frame_completed(&runtime, first));
    AT(runtime.frame_frontier == 2);
    AT(state.deferred_count == 0);
    target = _vklite_find(&state, 4);
    newer = _vklite_find(&state, 5);
    AT(target->depth_images == NULL && target->depth_views == NULL);
    AT(target->command_buffer == VK_NULL_HANDLE);
    AT(target->image_view == (VkImageView)(uintptr_t)0x789);
    AT(newer->depth_image == VK_NULL_HANDLE && newer->depth_image_view == VK_NULL_HANDLE);
    AT(!dvz_drp2_runtime_frame_completed(&runtime, first));
    AT(!dvz_drp2_runtime_frame_discarded(&runtime, second));
    _vklite_state_cleanup(&state);
    return 0;
}


/**
 * Keep live resources recoverable when their borrowed-owner retirement cannot be allocated.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_drp2_runtime_vklite_destroy_retirement_allocation_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    const Drp2ObjectKind kinds[] = {
        DRP2_OBJECT_RENDER_PIPELINE, DRP2_OBJECT_COMPUTE_PIPELINE, DRP2_OBJECT_TEXTURE,
        DRP2_OBJECT_BIND_GROUP, DRP2_OBJECT_SHADER_VERTEX};
    const uint64_t owner = 2;
    for (uint32_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++)
    {
        Drp2VkliteState state = {0};
        DvzDrp2Runtime runtime = {.vklite_state = &state};
        state.runtime = &runtime;
        runtime.frame_latest = owner;
        ANN(_vklite_add(&state, 1, kinds[i]));
        DvzDrp2Command command = {0};
        switch (kinds[i])
        {
        case DRP2_OBJECT_RENDER_PIPELINE:
            command.type = DVZ_DRP2_COMMAND_DESTROY_RENDER_PIPELINE;
            command.u.destroy_render_pipeline.render_pipeline_id = 1;
            break;
        case DRP2_OBJECT_COMPUTE_PIPELINE:
            command.type = DVZ_DRP2_COMMAND_DESTROY_COMPUTE_PIPELINE;
            command.u.destroy_compute_pipeline.compute_pipeline_id = 1;
            break;
        case DRP2_OBJECT_TEXTURE:
            command.type = DVZ_DRP2_COMMAND_DESTROY_TEXTURE;
            command.u.destroy_texture.texture_id = 1;
            break;
        case DRP2_OBJECT_BIND_GROUP:
            command.type = DVZ_DRP2_COMMAND_DESTROY_BIND_GROUP;
            command.u.destroy_bind_group.bind_group_id = 1;
            break;
        default:
            command.type = DVZ_DRP2_COMMAND_DESTROY_SHADER_MODULE;
            command.u.destroy_shader_module.shader_module_id = 1;
            break;
        }
        DvzDrp2CommandStream stream = {.commands = &command, .count = 1};
        runtime.test_alloc_site = DRP2_TEST_ALLOC_DEFERRED_RESERVE;
        runtime.test_alloc_fail_at = 1;
        DvzDrp2ValidationResult result = _vklite_execute(&runtime, &stream);
        AT(!result.ok);
        AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
        AT(runtime.test_alloc_site == DRP2_TEST_ALLOC_NONE);
        Drp2VkliteObject* retained = _vklite_find(&state, 1);
        ANN(retained);
        AT(retained->kind == kinds[i]);
        AT(!retained->destroyed);
        AT(state.deferred_count == 0);

        result = _vklite_execute(&runtime, &stream);
        AT(result.ok);
        AT(_vklite_find(&state, 1) == NULL);
        AT(state.deferred_count == 1);
        AT(state.deferred[0].object.kind == kinds[i]);
        AT(state.deferred[0].generation == owner);
        _vklite_retire_generations(&state, owner);
        AT(state.deferred_count == 0);
        _vklite_state_cleanup(&state);
    }
    return 0;
}



/**
 * Allocate borrowed transient-depth ownership before recording, preserving it on failure.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_drp2_runtime_vklite_depth_retirement_allocation_failure(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    Drp2VkliteState state = {0};
    DvzDrp2Runtime runtime = {.vklite_state = &state};
    state.runtime = &runtime;
    VkCommandBuffer owner = (VkCommandBuffer)(uintptr_t)0x123;
    state.active_borrowed_command_buffer = owner;
    state.active_generation = 2;
    Drp2VkliteObject* pass = _vklite_add(&state, 1, DRP2_OBJECT_RENDER_PASS);
    ANN(pass);
    pass->borrowed_commands = true;
    // Uncreated wrappers make this a CPU test of the pre-recording ownership boundary.
    pass->commands = dvz_commands_create_wrapper();
    pass->depth_images = dvz_images_create_wrapper();
    pass->depth_views = dvz_image_views_create_wrapper();
    ANN(pass->commands);
    ANN(pass->depth_images);
    ANN(pass->depth_views);
    DvzCommands* commands = pass->commands;
    DvzImages* depth = pass->depth_images;
    DvzImageViews* views = pass->depth_views;
    runtime.test_alloc_site = DRP2_TEST_ALLOC_DEFERRED_RESERVE;
    runtime.test_alloc_fail_at = 1;
    AT(_vklite_defer_render_pass_depth(&state, pass) == NULL);
    AT(runtime.test_alloc_site == DRP2_TEST_ALLOC_NONE);
    AT(_vklite_find(&state, 1) == pass);
    AT(!pass->destroyed);
    AT(pass->commands == commands);
    AT(pass->depth_images == depth);
    AT(pass->depth_views == views);
    AT(state.deferred_count == 0);
    Drp2VkliteObject* deferred_depth = _vklite_defer_render_pass_depth(&state, pass);
    ANN(deferred_depth);
    AT(state.deferred_count == 1);
    AT(state.deferred[0].generation == 2);
    AT(deferred_depth->depth_images == depth);
    AT(deferred_depth->depth_views == views);
    AT(pass->depth_images == NULL);
    AT(pass->depth_views == NULL);
    // Ending/freeing the pass cannot consume depth already referenced by its owner's recording.
    _vklite_destroy_object_slot(&state, pass);
    AT(state.deferred_count == 1);
    _vklite_retire_generations(&state, 1);
    AT(state.deferred_count == 1);
    _vklite_retire_generations(&state, 2);
    AT(state.deferred_count == 0);
    _vklite_state_cleanup(&state);
    return 0;
}



int test_drp2_runtime_vklite_trims_destroyed_tail_slots(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    Drp2VkliteState state = {0};
    Drp2VkliteObject* persistent = _vklite_add(&state, 1, DRP2_OBJECT_BUFFER);
    ANN(persistent);
    Drp2VkliteObject* transient = _vklite_add(&state, 2, DRP2_OBJECT_RENDER_PASS);
    ANN(transient);
    AT(state.count == 2);

    _vklite_destroy_object_slot(&state, transient);
    AT(state.count == 1);
    AT(state.objects[0].id == 1);
    AT(state.objects[1].id == 0);

    Drp2VkliteObject* inner = _vklite_add(&state, 3, DRP2_OBJECT_TEXTURE);
    ANN(inner);
    Drp2VkliteObject* tail = _vklite_add(&state, 4, DRP2_OBJECT_SHADER_VERTEX);
    ANN(tail);
    AT(state.count == 3);
    _vklite_destroy_object_slot(&state, inner);
    AT(state.count == 3);
    AT(state.objects[1].destroyed);
    _vklite_destroy_object_slot(&state, tail);
    AT(state.count == 1);

    Drp2VkliteObject* deferred = _vklite_add(&state, 5, DRP2_OBJECT_TEXTURE);
    ANN(deferred);
    AT(state.count == 2);
    AT(_vklite_defer_destroy_object(&state, deferred, 2));
    AT(state.count == 1);
    AT(state.deferred_count == 1);
    AT(state.deferred[0].object.id == 5);

    _vklite_retire_generations(&state, 2);
    AT(state.deferred_count == 0);

    _vklite_state_cleanup(&state);
    return 0;
}
#endif



int test_drp2_runtime_download_buffer_rejects_out_of_range(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    if (!drp2_test_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return 0;
    }

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        log_warn(
            "DRP2 vklite out-of-range download test skipped because GPU context creation failed");
        tst_skip(suite, "GPU context creation failed");
        return 0;
    }

    DvzDrp2RuntimeConfig cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 1, 32,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ |
            DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_write_buffer_base64(stream, 1, 0, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);

    uint8_t downloaded[16] = {0};
    tst_log_capture_begin(suite);
    AT_EXPECTED_ERROR_STRICT(
        suite, !dvz_drp2_runtime_download_buffer(runtime, 1, 24, 12, downloaded));
    AT(drp2_test_captured_log_contains(
        suite, "runtime buffer download [24, 36) exceeds buffer 1 size 32"));

    uint8_t expected[16] = {
        1, 2, 3, 4, 5, 6, 7, 8,
        9, 10, 11, 12, 13, 14, 15, 16,
    };
    AT(dvz_drp2_runtime_download_buffer(runtime, 1, 0, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == expected[i]);
    }

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_drp2_runtime_frame_lifecycle_edge_cases(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);

    // Attaching must preserve a live owned texture, even when its kind matches the target.
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "renderer"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 9, 4, 4,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);

    DvzStreamFrame frame = drp2_test_stream_frame(0x100, 4, 4);
    DvzDrp2FrameToken token = {0};
    AT(!dvz_drp2_runtime_attach_frame_target_ex(runtime, 9, &frame, &token));
    AT(token.runtime_id == 0 && token.generation == 0);

    /* Attach fails for a non-texture runtime object. */
    DvzDrp2CommandStream* stream2 = dvz_drp2_stream();
    ANN(stream2);
    AT(dvz_drp2_stream_create_buffer(
        stream2, 11, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    result = dvz_drp2_runtime_execute(runtime, stream2);
    AT(result.ok);
    AT(!dvz_drp2_runtime_attach_frame_target(runtime, 11, &frame));

    // Failed attaches leave the runtime usable and the owned texture unchanged.
    DvzDrp2CommandStream* stream3 = dvz_drp2_stream();
    ANN(stream3);
    AT(dvz_drp2_stream_destroy_buffer(stream3, 11));
    AT(dvz_drp2_stream_destroy_texture(stream3, 9));
    result = dvz_drp2_runtime_execute(runtime, stream3);
    AT(result.ok);

    AT(dvz_drp2_runtime_attach_frame_target_ex(runtime, 9, &frame, &token));
    DvzDrp2CommandStream* use = dvz_drp2_stream();
    AT(dvz_drp2_stream_begin_command_encoder(use, 30));
    AT(dvz_drp2_stream_begin_render_pass(use, 31, 30, 9));
    AT(dvz_drp2_stream_end_render_pass(use, 31));
    AT(dvz_drp2_stream_finish_command_encoder(use, 30, 32));
    AT(dvz_drp2_stream_queue_submit(use, 32, 33));
    AT(dvz_drp2_runtime_execute(runtime, use).ok);
    dvz_drp2_stream_destroy(use);
    AT(dvz_drp2_runtime_frame_submitted(runtime, token));
    AT(dvz_drp2_runtime_frame_completed(runtime, token));
    DvzDrp2CommandStream* owned = dvz_drp2_stream();
    AT(dvz_drp2_stream_create_texture_2d_usage(
        owned, 9, 8, 8, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_runtime_execute(runtime, owned).ok);
    token = (DvzDrp2FrameToken){0};
    AT(!dvz_drp2_runtime_attach_frame_target_ex(runtime, 9, &frame, &token));
    AT(token.runtime_id == 0 && token.generation == 0);
    dvz_drp2_stream_destroy(owned);

    /* copy_texture_to_frame rejects NULL in semantic-only mode. */
    AT(!dvz_drp2_runtime_copy_texture_to_frame(NULL, 9, &frame));
    AT(!dvz_drp2_runtime_copy_texture_to_frame(runtime, 9, NULL));

    dvz_drp2_stream_destroy(stream3);
    dvz_drp2_stream_destroy(stream2);
    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}


#if DVZ_DRP2_HAS_VKLITE
/**
 * Exercise host-visible recording identity, bounded reuse and cancellation recovery.
 */
int test_drp2_runtime_frame_tokens(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    DvzDrp2Runtime* foreign = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    ANN(foreign);
    DvzStreamFrame frame = drp2_test_stream_frame(0x100, 4, 4);
    DvzDrp2FrameToken a = {0};
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &a));
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &a));
    AT(!dvz_drp2_runtime_frame_completed(runtime, a));
    AT(!dvz_drp2_runtime_frame_submitted(foreign, a));
    DvzDrp2FrameToken b = {0};
    AT_EXPECTED_ERROR_STRICT(suite, !dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &b));
    AT(b.runtime_id == 0 && b.generation == 0);
    AT(dvz_drp2_runtime_frame_submitted(runtime, a));
    AT(!dvz_drp2_runtime_frame_submitted(runtime, a));
    AT(!dvz_drp2_runtime_frame_discarded(runtime, a));
    // Reusing the same raw handle cannot masquerade as proof that its previous work finished.
    AT_EXPECTED_ERROR_STRICT(suite, !dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &b));
    frame.command_buffer = (VkCommandBuffer)(uintptr_t)0x200;
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &b));
    AT(dvz_drp2_runtime_frame_submitted(runtime, b));
    // Out-of-order notifications are accepted but cannot advance past earlier work.
    AT(dvz_drp2_runtime_frame_completed(runtime, b));
    AT(!dvz_drp2_runtime_frame_completed(runtime, b));
    AT(dvz_drp2_runtime_frame_completed(runtime, a));
    a = (DvzDrp2FrameToken){0};
    frame.command_buffer = (VkCommandBuffer)(uintptr_t)0x100;
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &a));
    AT(dvz_drp2_runtime_frame_discarded(runtime, a));
    DvzDrp2CommandStream* empty = dvz_drp2_stream();
    AT(!dvz_drp2_runtime_execute(runtime, empty).ok);
    dvz_drp2_runtime_reset(runtime);
    AT(!dvz_drp2_runtime_frame_submitted(runtime, a));
    AT(dvz_drp2_runtime_execute(runtime, empty).ok);

    DvzDrp2FrameToken tickets[DVZ_DRP2_MAX_PENDING_FRAMES] = {0};
    for (uint32_t i = 0; i < DVZ_DRP2_MAX_PENDING_FRAMES; i++)
    {
        frame.command_buffer = (VkCommandBuffer)(uintptr_t)(0x1000 + i);
        AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &tickets[i]));
        AT(dvz_drp2_runtime_frame_submitted(runtime, tickets[i]));
    }
    DvzDrp2FrameToken overflow = {0};
    frame.command_buffer = (VkCommandBuffer)(uintptr_t)0x2000;
    AT_EXPECTED_ERROR_STRICT(
        suite, !dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &overflow));
    for (uint32_t i = DVZ_DRP2_MAX_PENDING_FRAMES; i > 0; i--)
        AT(dvz_drp2_runtime_frame_completed(runtime, tickets[i - 1]));
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &overflow));
    AT(!dvz_drp2_runtime_frame_completed(runtime, tickets[0]));
    AT(dvz_drp2_runtime_frame_submitted(runtime, overflow));
    AT(dvz_drp2_runtime_frame_completed(runtime, overflow));
    dvz_drp2_stream_destroy(empty);
    dvz_drp2_runtime_destroy(foreign);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}


/**
 * A rejected standalone batch has no partial effects and does not prevent attached updates.
 */
int test_drp2_runtime_frame_preflight(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(NULL, NULL);
    cfg.semantic_only = true;
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    AT(dvz_drp2_stream_hello_renderer(setup, "client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "renderer"));
    AT(dvz_drp2_runtime_execute(runtime, setup).ok);
    DvzDrp2CommandStream* update = dvz_drp2_stream();
    AT(dvz_drp2_stream_create_buffer(update, 1, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    DvzStreamFrame frame = drp2_test_stream_frame(0x100, 4, 4);
    DvzDrp2FrameToken a = {0};
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &a));
    AT(dvz_drp2_runtime_frame_submitted(runtime, a));
    DvzDrp2ValidationResult rejected = {0};
    AT_EXPECTED_ERROR_STRICT(suite, !(rejected = dvz_drp2_runtime_execute(runtime, update)).ok);
    AT(rejected.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
    AT(rejected.command_index == 0);
    AT(_drp2_find_any_object(runtime->semantic_state, 1) == NULL);
    frame.command_buffer = (VkCommandBuffer)(uintptr_t)0x200;
    DvzDrp2FrameToken b = {0};
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &b));
    AT(dvz_drp2_runtime_execute(runtime, update).ok);
    AT(dvz_drp2_runtime_frame_submitted(runtime, b));
    AT(dvz_drp2_runtime_frame_completed(runtime, b));
    AT(dvz_drp2_runtime_frame_completed(runtime, a));
    AT(dvz_drp2_runtime_execute(runtime, update).ok);
    dvz_drp2_stream_destroy(update);
    dvz_drp2_stream_destroy(setup);
    dvz_drp2_runtime_destroy(runtime);
    return 0;
}
#endif

#if DVZ_DRP2_HAS_VKLITE
/* Owned submissions complete before return; retiring each group must release its real state. */
int test_drp2_runtime_vklite_buffer_group_retirement_cycles(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    AT(setup != NULL && dvz_drp2_stream_hello_renderer(setup, "client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "renderer"));
    AT(dvz_drp2_stream_create_storage_bind_group_layout(setup, 100));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 9000, "COMPUTE", "glsl",
        "#version 450\nlayout(local_size_x=1)in;"
        "layout(set=0,binding=0,std430)readonly buffer A{uint x[];}a;"
        "layout(set=0,binding=1,std430)writeonly buffer B{uint x[];}b;"
        "void main(){b.x[0]=a.x[0]+1u;}"));
    AT(dvz_drp2_stream_create_compute_pipeline_with_bind_group_layout(setup, 10, 9000, 100));
    AT(dvz_drp2_runtime_execute(runtime, setup).ok);
    dvz_drp2_stream_destroy(setup);
    const uint32_t base_objects = runtime->vklite_state->count;
    for (uint32_t cycle = 0; cycle < 20; cycle++)
    {
        const uint32_t input = 100 + cycle;
        const uint64_t source_id = 1000 + 2 * cycle;
        const uint64_t output_id = source_id + 1;
        DvzDrp2CommandStream* draw = dvz_drp2_stream();
        AT(draw != NULL);
        AT(dvz_drp2_stream_create_buffer(
            draw, source_id, 16, DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
        AT(dvz_drp2_stream_create_buffer(
            draw, output_id, 16, DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_SRC |
                             DVZ_DRP2_BUFFER_USAGE_MAP_READ));
        AT(dvz_drp2_stream_write_buffer_bytes(draw, source_id, 0, sizeof(input), &input));
        AT(dvz_drp2_stream_create_storage_bind_group(draw, 200 + cycle, 100, source_id, output_id, 16));
        AT(dvz_drp2_stream_begin_command_encoder(draw, 20));
        AT(dvz_drp2_stream_begin_compute_pass(draw, 21, 20));
        AT(dvz_drp2_stream_set_pipeline(draw, 21, 10));
        AT(dvz_drp2_stream_set_bind_group(draw, 21, 0, 200 + cycle));
        AT(dvz_drp2_stream_dispatch_workgroups(draw, 21, 1, 1, 1));
        AT(dvz_drp2_stream_end_compute_pass(draw, 21));
        AT(dvz_drp2_stream_finish_command_encoder(draw, 20, 22));
        AT(dvz_drp2_stream_queue_submit(draw, 22, 23));
        DvzDrp2ValidationResult drawn = dvz_drp2_runtime_execute(runtime, draw);
        if (!drawn.ok)
            log_error("group retirement cycle %u failed at command %u with code %u", cycle,
                      drawn.command_index, (uint32_t)drawn.code);
        AT(drawn.ok);
        dvz_drp2_stream_destroy(draw);
        uint32_t actual = 0;
        AT(dvz_drp2_runtime_download_buffer(runtime, output_id, 0, sizeof(actual), &actual));
        AT(actual == input + 1);
        DvzDrp2CommandStream* retire = dvz_drp2_stream();
        AT(retire != NULL && dvz_drp2_stream_destroy_bind_group(retire, 200 + cycle));
        AT(dvz_drp2_stream_destroy_buffer(retire, source_id));
        AT(dvz_drp2_stream_destroy_buffer(retire, output_id));
        AT(dvz_drp2_runtime_execute(runtime, retire).ok);
        dvz_drp2_stream_destroy(retire);
        AT(_vklite_find(runtime->vklite_state, 200 + cycle) == NULL);
        AT(runtime->vklite_state->deferred_count == 0);
        // Bound actual backend table growth across cycles, without requiring an exact layout.
        AT(runtime->vklite_state->count <= base_objects + 4);
        AT(drp2_test_vklite_validation_clean(suite, ctx));
    }
    return 0;
}
#endif

#if DVZ_DRP2_HAS_VKLITE
static PFN_vkFreeDescriptorSets _group_retirement_real_free;
static VkDescriptorSet _group_retirement_sets[2];
static uint32_t _group_retirement_frees[2];
static PFN_vkDeviceWaitIdle _group_retirement_device_wait;
static PFN_vkQueueWaitIdle _group_retirement_queue_wait;
static PFN_vkWaitForFences _group_retirement_fence_wait;
static PFN_vkWaitSemaphores _group_retirement_semaphore_wait;
static uint32_t _group_retirement_waits;

static VkResult VKAPI_PTR _group_retirement_wait_device(VkDevice device)
{
    _group_retirement_waits++;
    return _group_retirement_device_wait(device);
}
static VkResult VKAPI_PTR _group_retirement_wait_queue(VkQueue queue)
{
    _group_retirement_waits++;
    return _group_retirement_queue_wait(queue);
}
static VkResult VKAPI_PTR _group_retirement_wait_fences(
    VkDevice device, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t timeout)
{
    _group_retirement_waits++;
    return _group_retirement_fence_wait(device, count, fences, all, timeout);
}
static VkResult VKAPI_PTR _group_retirement_wait_semaphores(
    VkDevice device, const VkSemaphoreWaitInfo* info, uint64_t timeout)
{
    _group_retirement_waits++;
    return _group_retirement_semaphore_wait(device, info, timeout);
}


/* Observe the actual driver frees of the two owned descriptor sets, without changing behavior. */
static VkResult VKAPI_PTR _group_retirement_free_sets(
    VkDevice device, VkDescriptorPool pool, uint32_t count, const VkDescriptorSet* sets)
{
    VkResult result = _group_retirement_real_free(device, pool, count, sets);
    if (result == VK_SUCCESS)
        for (uint32_t i = 0; i < count; i++)
            for (uint32_t j = 0; j < 2; j++)
                if (_group_retirement_sets[j] != VK_NULL_HANDLE &&
                    sets[i] == _group_retirement_sets[j])
                    _group_retirement_frees[j]++;
    return result;
}

static int _group_retirement_borrowed(
    TstContext* suite, DvzGpuCtx* ctx, bool reverse, bool discard_second, bool fail_retire)
{
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(device, dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    AT(setup != NULL && dvz_drp2_stream_hello_renderer(setup, "client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "renderer"));
    AT(dvz_drp2_stream_create_storage_bind_group_layout(setup, 100));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 9000, "COMPUTE", "glsl",
        "#version 450\nlayout(local_size_x=1)in;"
        "layout(set=0,binding=0,std430)readonly buffer A{uint x[];}a;"
        "layout(set=0,binding=1,std430)writeonly buffer B{uint x[];}b;"
        "void main(){b.x[0]=a.x[0]+1u;}"));
    AT(dvz_drp2_stream_create_compute_pipeline_with_bind_group_layout(setup, 10, 9000, 100));
    for (uint64_t id = 1; id <= 4; id++)
    {
        bool source = id == 1 || id == 4;
        uint32_t usage = DVZ_DRP2_BUFFER_USAGE_STORAGE |
                         (source ? DVZ_DRP2_BUFFER_USAGE_COPY_DST :
                                   DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_MAP_READ);
        AT(dvz_drp2_stream_create_buffer(setup, id, 16, usage));
    }
    const uint32_t a = 3, b = 7;
    AT(dvz_drp2_stream_write_buffer_bytes(setup, 1, 0, sizeof(a), &a));
    AT(dvz_drp2_stream_write_buffer_bytes(setup, 4, 0, sizeof(b), &b));
    AT(dvz_drp2_stream_create_storage_bind_group(setup, 201, 100, 1, 2, 16));
    AT(dvz_drp2_stream_create_storage_bind_group(setup, 202, 100, 4, 3, 16));
    AT(dvz_drp2_runtime_execute(runtime, setup).ok);
    dvz_drp2_stream_destroy(setup);
    for (uint32_t i = 0; i < 2; i++)
    {
        Drp2VkliteObject* group = _vklite_find(runtime->vklite_state, 201 + i);
        AT(group != NULL && group->descriptors != NULL);
        AT(dvz_descriptors_set_count(group->descriptors) == 1);
        _group_retirement_sets[i] = dvz_descriptors_handle(group->descriptors, 0);
    }
    DvzCommands* commands[2] = {0};
    DvzFence* fences[2] = {0};
    DvzDrp2FrameToken tokens[2] = {0};
    DvzSubmit* submit = dvz_submit_create_wrapper();
    for (uint32_t i = 0; i < 2; i++)
    {
        commands[i] = _vklite_owned_commands_create(device);
        ANN(commands[i]);
        AT(dvz_cmd_begin_result(commands[i]) == 0);
        DvzStreamFrame frame = {
            .command_buffer = dvz_commands_handle(commands[i]), .command_buffer_recording = true};
        AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &tokens[i]));
        uint64_t encoder = 20 + 10 * i;
        DvzDrp2CommandStream* work = dvz_drp2_stream();
        AT(work != NULL && dvz_drp2_stream_begin_command_encoder(work, encoder));
        AT(dvz_drp2_stream_begin_compute_pass(work, encoder + 1, encoder));
        AT(dvz_drp2_stream_set_pipeline(work, encoder + 1, 10));
        // Both recordings use A; B also uses its own distinct group and output.
        for (uint32_t gi = 0; gi <= i; gi++)
        {
            AT(dvz_drp2_stream_set_bind_group(work, encoder + 1, 0, 201 + gi));
            AT(dvz_drp2_stream_dispatch_workgroups(work, encoder + 1, 1, 1, 1));
        }
        AT(dvz_drp2_stream_end_compute_pass(work, encoder + 1));
        AT(dvz_drp2_stream_finish_command_encoder(work, encoder, encoder + 2));
        AT(dvz_drp2_stream_queue_submit(work, encoder + 2, encoder + 3));
        AT(dvz_drp2_runtime_execute(runtime, work).ok);
        dvz_drp2_stream_destroy(work);
        if (i == 1)
        {
            AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &tokens[i]));
            DvzDrp2CommandStream* retire = dvz_drp2_stream();
            AT(retire != NULL && dvz_drp2_stream_destroy_bind_group(retire, 201));
            AT(dvz_drp2_stream_destroy_bind_group(retire, 202));
            AT(dvz_drp2_stream_destroy_buffer(retire, 1));
            AT(dvz_drp2_stream_destroy_buffer(retire, 4));
            const uint32_t waits_before_retire = _group_retirement_waits;
            if (fail_retire)
            {
                // Force the existing reserve fault at this real destruction boundary.
                const uint32_t capacity = runtime->vklite_state->deferred_capacity;
                const uint32_t count = runtime->vklite_state->deferred_count;
                runtime->vklite_state->deferred_capacity = count;
                runtime->test_alloc_site = DRP2_TEST_ALLOC_DEFERRED_RESERVE;
                runtime->test_alloc_fail_at = 1;
                DvzDrp2ValidationResult failed = dvz_drp2_runtime_execute(runtime, retire);
                runtime->vklite_state->deferred_capacity = capacity;
                AT(!failed.ok && failed.command_index == 0);
                AT(runtime->test_alloc_fail_at == 0);
                AT(runtime->vklite_state->deferred_count == count);
                for (uint32_t gi = 0; gi < 2; gi++)
                {
                    Drp2VkliteObject* retained = _vklite_find(runtime->vklite_state, 201 + gi);
                    AT(retained != NULL && retained->descriptors != NULL);
                    AT(dvz_descriptors_handle(retained->descriptors, 0) == _group_retirement_sets[gi]);
                    const Drp2Object* semantic = _drp2_find_any_object(runtime->semantic_state, 201 + gi);
                    AT(semantic != NULL && !semantic->destroyed);
                }
            }
            else
            {
                AT(dvz_drp2_runtime_execute(runtime, retire).ok);
                AT(_vklite_find(runtime->vklite_state, 201) == NULL);
                AT(_vklite_find(runtime->vklite_state, 202) == NULL);
            }
            AT(_group_retirement_waits == waits_before_retire);
            dvz_drp2_stream_destroy(retire);
            AT(_group_retirement_frees[0] == 0 && _group_retirement_frees[1] == 0);
        }
        AT(dvz_cmd_end_result(commands[i]) == 0);
        if (i == 1 && discard_second)
            continue;
        fences[i] = dvz_fence_create_wrapper();
        dvz_fence(device, false, fences[i]);
        dvz_submit(submit);
        dvz_submit_command(submit, dvz_commands_handle(commands[i]));
        AT(dvz_submit_send(submit, dvz_queue_handle(queue), dvz_fence_handle(fences[i])) ==
           VK_SUCCESS);
        AT(dvz_drp2_runtime_frame_submitted(runtime, tokens[i]));
    }
    const uint32_t first = reverse || discard_second ? 1u : 0u;
    if (discard_second)
    {
        dvz_cmd_reset(commands[1]);
        AT(dvz_drp2_runtime_frame_discarded(runtime, tokens[1]));
    }
    else
    {
        VkFence fence = dvz_fence_handle(fences[first]);
        AT(vkWaitForFences(dvz_device_handle(device), 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
        AT(dvz_drp2_runtime_frame_completed(runtime, tokens[first]));
    }
    // A is used by both recordings: neither newer completion nor discard can release it early.
    AT(_group_retirement_frees[0] == 0);
    AT(_group_retirement_frees[1] <= 1);
    uint32_t second = 1 - first;
    VkFence fence = dvz_fence_handle(fences[second]);
    AT(vkWaitForFences(dvz_device_handle(device), 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
    AT(dvz_drp2_runtime_frame_completed(runtime, tokens[second]));
    if (fail_retire)
    {
        // Failed backend execution keeps the groups physically owned and requires reset.
        AT(_group_retirement_frees[0] == 0 && _group_retirement_frees[1] == 0);
        uint32_t ignored = 0;
        AT(!dvz_drp2_runtime_download_buffer(runtime, 2, 0, sizeof(ignored), &ignored));
        dvz_drp2_runtime_reset(runtime);
    }
    AT(_group_retirement_frees[0] == 1 && _group_retirement_frees[1] == 1);
    if (fail_retire)
    {
        AT(runtime->vklite_state == NULL);
    }
    else
    {
        AT(runtime->vklite_state->deferred_count == 0);
    }
    uint32_t actual = 0;
    if (discard_second || fail_retire)
    {
        // Discard leaves semantic effects unexecuted: the existing contract requires reset.
        AT(!dvz_drp2_runtime_download_buffer(runtime, 2, 0, sizeof(actual), &actual));
        if (!fail_retire)
            dvz_drp2_runtime_reset(runtime);
    }
    else
    {
        AT(dvz_drp2_runtime_download_buffer(runtime, 2, 0, sizeof(actual), &actual));
        AT(actual == a + 1);
        AT(dvz_drp2_runtime_download_buffer(runtime, 3, 0, sizeof(actual), &actual));
        AT(actual == b + 1);
    }
    AT(drp2_test_vklite_validation_clean(suite, ctx));
    for (uint32_t i = 0; i < 2; i++)
    {
        if (fences[i] != NULL)
        {
            dvz_fence_destroy(fences[i]);
            dvz_fence_free(fences[i]);
        }
        _vklite_owned_commands_destroy(commands[i]);
    }
    dvz_submit_free(submit);
    dvz_drp2_runtime_destroy(runtime);
    // Teardown must not free a descriptor set for a second time.
    AT(_group_retirement_frees[0] == 1 && _group_retirement_frees[1] == 1);
    return 0;
}

int test_drp2_runtime_vklite_buffer_group_borrowed_frontier(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    if (drp2_test_vklite_fixture_runtime(suite, &ctx) == NULL)
        return 0;
    for (uint32_t variant = 0; variant < 4; variant++)
    {
        _group_retirement_sets[0] = _group_retirement_sets[1] = VK_NULL_HANDLE;
        _group_retirement_frees[0] = _group_retirement_frees[1] = 0;
        _group_retirement_real_free = vkFreeDescriptorSets;
        vkFreeDescriptorSets = _group_retirement_free_sets;
        _group_retirement_device_wait = vkDeviceWaitIdle;
        _group_retirement_queue_wait = vkQueueWaitIdle;
        _group_retirement_fence_wait = vkWaitForFences;
        _group_retirement_semaphore_wait = vkWaitSemaphores;
        vkDeviceWaitIdle = _group_retirement_wait_device;
        vkQueueWaitIdle = _group_retirement_wait_queue;
        vkWaitForFences = _group_retirement_wait_fences;
        vkWaitSemaphores = _group_retirement_wait_semaphores;
        int result = _group_retirement_borrowed(suite, ctx, variant == 1, variant == 2, variant == 3);
        vkFreeDescriptorSets = _group_retirement_real_free;
        vkDeviceWaitIdle = _group_retirement_device_wait;
        vkQueueWaitIdle = _group_retirement_queue_wait;
        vkWaitForFences = _group_retirement_fence_wait;
        vkWaitSemaphores = _group_retirement_semaphore_wait;
        if (result != 0)
            log_error("borrowed group retirement variant %u failed", variant);
        AT(result == 0);
    }
    return 0;
}
#endif
