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
