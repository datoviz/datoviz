/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 vklite runtime tests                                                                    */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !OS_WINDOWS
#include <unistd.h>
#endif

#include "_alloc.h"
#include "_assertions.h"
#include "../_stream.h"
#include "datoviz/drp2.h"
#include "datoviz_testing.h"
#include "test_drp2.h"
#include "test_drp2_helpers.h"
#include "testing.h"

#ifndef DVZ_TEST_HAS_THREAD
#define DVZ_TEST_HAS_THREAD 0
#endif

#if DVZ_DRP2_HAS_VKLITE
#include "_log.h"
#include "../_runtime.h"
#include "../../vk/_memory.h"
#include "../../vklite/_buffers.h"
#if DVZ_TEST_HAS_THREAD
#include "../../thread/atomic_internal.h"
#include "../../thread/thread_internal.h"
#include "_time_utils.h"
#endif
#include "datoviz/common/functions.h"
#include "datoviz/vk/device.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/vk/instance.h"
#include "datoviz/vk/memory_interop.h"
#include "datoviz/vk/queues.h"
#include "datoviz/vklite/buffers.h"
#include "datoviz/vklite/commands.h"
#include "datoviz/vklite/sync.h"

bool _dvz_drp2_runtime_vklite_download_buffer(
    DvzDrp2Runtime* runtime, uint64_t buffer_id, uint64_t offset, uint64_t size, void* data);
#endif

#if DVZ_DRP2_HAS_VKLITE && DVZ_HAS_CUDA
#include <cuda.h>
#include <cuda_runtime_api.h>
#endif



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/


/**
 * Return the smallest multisample count supported for an RGBA8 color attachment.
 *
 * @param ctx GPU context owning the selected physical device.
 * @return A supported multisample count, or one when multisampling is unavailable.
 */
static uint32_t _supported_color_sample_count(DvzGpuCtx* ctx)
{
    ANN(ctx);
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    if (device == NULL)
        return 1;
    VkPhysicalDevice physical_device = dvz_device_physical_device(device);
    if (physical_device == VK_NULL_HANDLE)
        return 1;

    VkImageFormatProperties props = {0};
    VkResult result = vkGetPhysicalDeviceImageFormatProperties(
        physical_device, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, 0, &props);
    if (result != VK_SUCCESS)
        return 1;

    const VkSampleCountFlagBits candidates[] = {
        VK_SAMPLE_COUNT_2_BIT,  VK_SAMPLE_COUNT_4_BIT,  VK_SAMPLE_COUNT_8_BIT,
        VK_SAMPLE_COUNT_16_BIT, VK_SAMPLE_COUNT_32_BIT, VK_SAMPLE_COUNT_64_BIT,
    };
    for (uint32_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++)
    {
        if ((props.sampleCounts & candidates[i]) != 0)
            return (uint32_t)candidates[i];
    }
    return 1;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/


#if DVZ_DRP2_HAS_VKLITE && DVZ_HAS_CUDA
/**
 * Report CUDA driver errors with a readable label.
 *
 * @param res CUDA driver result code
 * @param label operation label used in the diagnostic
 * @return 0 on success, 1 on CUDA error
 */
static int _drp2_cuda_check(CUresult res, const char* label)
{
    if (res != CUDA_SUCCESS)
    {
        const char* name = NULL;
        const char* desc = NULL;
        cuGetErrorName(res, &name);
        cuGetErrorString(res, &desc);
        log_error(
            "%s failed: %s (%s)", label, (name != NULL) ? name : "CUDA_ERROR",
            (desc != NULL) ? desc : "no description");
        return 1;
    }
    return 0;
}



/**
 * Find the Vulkan physical device that matches a CUDA device UUID.
 *
 * @param instance Vulkan instance used to enumerate physical devices
 * @param cu_device CUDA device whose UUID should be matched
 * @param[out] out_gpu_index matched Vulkan GPU index
 * @return true when a matching Vulkan device was found
 */
static bool _drp2_cuda_find_vulkan_gpu(
    DvzInstance* instance, CUdevice cu_device, uint32_t* out_gpu_index)
{
    ANN(instance);
    ANN(out_gpu_index);
    *out_gpu_index = UINT32_MAX;

    CUuuid cu_uuid = {0};
    if (_drp2_cuda_check(cuDeviceGetUuid(&cu_uuid, cu_device), "cuDeviceGetUuid"))
        return false;

    uint32_t gpu_count = dvz_instance_gpu_count(instance);
    for (uint32_t i = 0; i < gpu_count; i++)
    {
        VkPhysicalDevice pdevice = VK_NULL_HANDLE;
        if (!dvz_instance_gpu_handle(instance, i, &pdevice) || pdevice == VK_NULL_HANDLE)
            continue;

        VkPhysicalDeviceIDProperties id = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 props = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, .pNext = &id};
        vkGetPhysicalDeviceProperties2(pdevice, &props);

        if (memcmp(id.deviceUUID, cu_uuid.bytes, VK_UUID_SIZE) == 0)
        {
            *out_gpu_index = i;
            log_debug("matched CUDA device to Vulkan GPU %u (%s)", i, props.properties.deviceName);
            return true;
        }
    }

    return false;
}



/**
 * Wait for a CUDA signal and make its writes visible to Vulkan vertex input.
 *
 * @param device logical Vulkan device owning the main queue
 * @param buffer buffer whose contents were written by CUDA
 * @param size byte size of the synchronized buffer range
 * @param wait_semaphore timeline semaphore to wait on
 * @param wait_value timeline value signaled by CUDA
 * @return true on success
 */
static bool _drp2_cuda_wait_vertex_buffer(
    DvzDevice* device, DvzBuffer* buffer, VkDeviceSize size, VkSemaphore wait_semaphore,
    uint64_t wait_value)
{
    ANN(device);
    ANN(buffer);
    ASSERT(size > 0);
    ASSERT(wait_semaphore != VK_NULL_HANDLE);

    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    if (queue == NULL)
    {
        log_error("main Vulkan queue unavailable for CUDA vertex-buffer wait");
        return false;
    }

    DvzCommands* cmds = dvz_commands_create_wrapper();
    ANN(cmds);
    dvz_commands(device, queue, 1, cmds);
    if (dvz_commands_count(cmds) == 0)
    {
        log_error("failed to allocate command buffer for CUDA vertex-buffer wait");
        dvz_commands_free(cmds);
        return false;
    }

    bool ok = false;
    if (dvz_cmd_begin_result(cmds) == 0)
    {
        DvzBarriers barriers = {0};
        dvz_barriers(&barriers);
        DvzBarrierBuffer* bbuf =
            dvz_barriers_buffer(&barriers, dvz_buffer_handle(buffer), 0, size);
        dvz_barrier_buffer_stage(
            bbuf, VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT);
        dvz_barrier_buffer_access(
            bbuf, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT);
        dvz_cmd_barriers(cmds, &barriers);

        if (dvz_cmd_end_result(cmds) == 0)
        {
            DvzSubmit* submit = dvz_submit_create_wrapper();
            ANN(submit);
            dvz_submit(submit);
            dvz_submit_wait(
                submit, wait_semaphore, wait_value,
                VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT);
            dvz_submit_command(submit, dvz_commands_handle(cmds));
            VkResult res = (VkResult)dvz_submit_send(
                submit, dvz_queue_handle(queue), VK_NULL_HANDLE);
            if (res == VK_SUCCESS)
            {
                dvz_queue_wait(queue);
                ok = true;
            }
            else
            {
                log_error("Vulkan CUDA vertex-buffer wait submit failed (%d)", res);
            }
            dvz_submit_free(submit);
        }
    }

    dvz_commands_destroy(cmds);
    dvz_commands_free(cmds);
    return ok;
}
#endif



#if DVZ_DRP2_HAS_VKLITE
/**
 * Validate that the vklite runtime can sample from a DRP2 3D texture.
 *
 * @param suite the test suite.
 * @param item the test item.
 * @return 0 on success.
 */
int test_drp2_runtime_vklite_samples_3d_texture(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    static const uint8_t voxels[2 * 2 * 2 * 4] = {
        255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
        255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255,
    };

    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture3D tex;"
        "layout(set=0,binding=1)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){color=texture(sampler3D(tex,samp),vec3(0.5));}"));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group_layout(stream, 3));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(stream, 4, 1, 2, 0, 3));
    AT(dvz_drp2_stream_create_sampler(stream, 5));
    AT(dvz_drp2_stream_create_texture_3d_format_usage(
        stream, 6, 2, 2, 2, DVZ_FORMAT_R8G8B8A8_UNORM,
        DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_write_texture_3d_borrowed(
        stream, 6, 0, 0, 0, 0, 2, 2, 2, 8, 2, voxels));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group(stream, 7, 3, 6, 5));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 8, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 9, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass(stream, 11, 10, 8));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 4));
    AT(dvz_drp2_stream_set_bind_group(stream, 11, 0, 7));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 8, 9, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 9, 0, 16, downloaded));
    for (uint32_t i = 0; i < 16; i += 4)
    {
        AT(downloaded[i + 0] == 255);
        AT(downloaded[i + 1] == 0);
        AT(downloaded[i + 2] == 0);
        AT(downloaded[i + 3] == 255);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}
#endif



#if DVZ_DRP2_HAS_VKLITE
int test_drp2_runtime_vklite_executes_resource_commands(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 1, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_write_buffer_base64(stream, 1, 0, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 2, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_DST));
    AT(dvz_drp2_stream_destroy_buffer(stream, 1));
    AT(dvz_drp2_stream_destroy_texture(stream, 2));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_writes_buffer_contents(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 1, 32,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ |
            DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_write_buffer_base64(stream, 1, 8, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t expected[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 1, 8, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == expected[i]);
    }

    DvzDrp2CommandStream* no_map_read = dvz_drp2_stream();
    ANN(no_map_read);
    AT(dvz_drp2_stream_create_buffer(
        no_map_read, 2, 16,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    result = dvz_drp2_runtime_execute(runtime, no_map_read);
    AT(result.ok);
    AT(!dvz_drp2_runtime_download_buffer(runtime, 2, 0, 4, downloaded));

    dvz_drp2_stream_destroy(no_map_read);
    dvz_drp2_stream_destroy(stream);
    return 0;
}



/**
 * Recreate a quiescent, unbound DRP2 buffer without host access so writes must stage.
 *
 * COPY_DST buffers placed in host-visible device-local memory are mapped directly; this keeps
 * staged-path coverage on every memory topology.
 *
 * @param runtime vklite runtime without pending work
 * @param id DRP2 buffer id
 * @return whether the buffer now lacks mapping permission
 */
bool drp2_test_force_unmappable_buffer(DvzDrp2Runtime* runtime, uint64_t id)
{
    Drp2VkliteObject* object = _vklite_find(runtime->vklite_state, id);
    if (object == NULL || object->buffer == NULL)
        return false;
    if (!_dvz_buffer_host_writable(object->buffer))
        return true;
    dvz_buffer_destroy(object->buffer);
    dvz_buffer_flags(object->buffer, DVZ_ALLOC_FLAGS_NONE);
    return dvz_buffer_create(object->buffer) == 0 && !_dvz_buffer_host_writable(object->buffer);
}



/**
 * Check that mapping usages decide host access and actual memory properties decide mapping.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_buffer_placement_policy(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    const uint32_t usages[] = {
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_INDEX,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_STORAGE,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_UNIFORM,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_COPY_SRC,
        DVZ_DRP2_BUFFER_USAGE_MAP_WRITE | DVZ_DRP2_BUFFER_USAGE_COPY_SRC,
        DVZ_DRP2_BUFFER_USAGE_MAP_WRITE | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
            DVZ_DRP2_BUFFER_USAGE_UNIFORM,
        DVZ_DRP2_BUFFER_USAGE_MAP_READ | DVZ_DRP2_BUFFER_USAGE_COPY_DST,
    };
    const uint32_t count = (uint32_t)(sizeof(usages) / sizeof(usages[0]));
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    for (uint32_t i = 0; i < count; i++)
        AT(dvz_drp2_stream_create_buffer(stream, i + 1, 256, usages[i]));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);

    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    VkPhysicalDeviceMemoryProperties memory = {0};
    vkGetPhysicalDeviceMemoryProperties(dvz_device_physical_device(device), &memory);
    const DvzAllocationFlags transfer_instead =
        DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE | DVZ_ALLOC_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD;
    for (uint32_t i = 0; i < count; i++)
    {
        Drp2VkliteObject* object = _vklite_find(runtime->vklite_state, i + 1);
        ANN(object);
        ANN(object->buffer);
        const DvzAllocation* allocation = object->buffer->alloc;
        ANN(allocation);
        const bool map_read = (usages[i] & DVZ_DRP2_BUFFER_USAGE_MAP_READ) != 0;
        const bool map_write = (usages[i] & DVZ_DRP2_BUFFER_USAGE_MAP_WRITE) != 0;
        if (map_read || map_write)
        {
            const DvzAllocationFlags requested =
                map_read ? DVZ_ALLOC_HOST_ACCESS_RANDOM : DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE;
            AT((allocation->flags & requested) != 0);
            AT((allocation->memory_flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0);
            AT(_dvz_buffer_host_writable(object->buffer));
            continue;
        }
        // COPY_DST alone lets the allocator pick memory the host cannot map. Direct writes are
        // allowed exactly when the selected memory type is host-visible.
        AT(allocation->flags == transfer_instead);
        const bool host_visible =
            (allocation->memory_flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0;
        AT(_dvz_buffer_host_writable(object->buffer) == host_visible);
        VkMemoryRequirements requirements = {0};
        vkGetBufferMemoryRequirements(
            dvz_device_handle(device), dvz_buffer_handle(object->buffer), &requirements);
        bool device_local_allowed = false;
        for (uint32_t type = 0; type < memory.memoryTypeCount; type++)
        {
            const bool allowed = (requirements.memoryTypeBits & (1u << type)) != 0;
            const VkMemoryPropertyFlags flags = memory.memoryTypes[type].propertyFlags;
            if (allowed && (flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0)
                device_local_allowed = true;
        }
        // Buffers the GPU reads in shaders stay device-local when allowed. Transfer-only buffers
        // are staging-like, so the allocator may keep them in host memory.
        const uint32_t device_access = DVZ_DRP2_BUFFER_USAGE_VERTEX | DVZ_DRP2_BUFFER_USAGE_INDEX |
                                       DVZ_DRP2_BUFFER_USAGE_UNIFORM |
                                       DVZ_DRP2_BUFFER_USAGE_STORAGE;
        if (device_local_allowed && (usages[i] & device_access) != 0)
            AT((allocation->memory_flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0);
    }
    AT(drp2_test_vklite_validation_clean(suite, ctx));
    dvz_drp2_stream_destroy(stream);
    return 0;
}



/**
 * Copy a DRP2 buffer range into a MAP_READ buffer and download it at a standalone boundary.
 *
 * @param runtime vklite runtime without pending borrowed work
 * @param source source buffer id with COPY_SRC usage
 * @param readback MAP_READ destination buffer id
 * @param size number of bytes copied from offset zero
 * @param serial unique id seed for encoder, command buffer and submission ids
 * @param out destination CPU bytes
 * @return whether the copy and download succeeded
 */
static bool _staged_readback(
    DvzDrp2Runtime* runtime, uint64_t source, uint64_t readback, uint64_t size, uint64_t serial,
    uint8_t* out)
{
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    if (stream == NULL)
        return false;
    const uint64_t base = 1000 + 3 * serial;
    bool ok = dvz_drp2_stream_begin_command_encoder(stream, base) &&
              dvz_drp2_stream_copy_buffer_to_buffer(stream, base, source, 0, readback, 0, size) &&
              dvz_drp2_stream_finish_command_encoder(stream, base, base + 1) &&
              dvz_drp2_stream_queue_submit(stream, base + 1, base + 2);
    ok = ok && dvz_drp2_runtime_execute(runtime, stream).ok;
    dvz_drp2_stream_destroy(stream);
    return ok && dvz_drp2_runtime_download_buffer(runtime, readback, 0, size, out);
}



/**
 * Check standalone writes into unmappable storage: inline, staged, chunked and many small writes.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_standalone_staged_writes(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;

    // Larger than the backend's 16 MiB standalone staging chunk, so one write spans two chunks.
    const uint64_t size = (16u << 20) + 8192u;
    const uint64_t large_offset = 3, large_size = (16u << 20) + 4099u;
    uint8_t* oracle = (uint8_t*)dvz_calloc(size, 1);
    uint8_t* payload = (uint8_t*)dvz_calloc(size, 1);
    uint8_t* contents = (uint8_t*)dvz_calloc(size, 1);
    ANN(oracle);
    ANN(payload);
    ANN(contents);

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    const uint32_t device_usage = DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_COPY_SRC |
                                  DVZ_DRP2_BUFFER_USAGE_VERTEX;
    AT(dvz_drp2_stream_create_buffer(setup, 1, size, device_usage));
    AT(dvz_drp2_stream_create_buffer(
        setup, 2, size, DVZ_DRP2_BUFFER_USAGE_MAP_READ | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_create_buffer(
        setup, 3, 4096, DVZ_DRP2_BUFFER_USAGE_MAP_WRITE | DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    AT(drp2_test_force_unmappable_buffer(runtime, 1));

    // Initial full write: aligned, chunked through staging.
    for (uint64_t i = 0; i < size; i++)
        oracle[i] = (uint8_t)(i * 7 + 1);
    DvzDrp2CommandStream* initial = dvz_drp2_stream();
    ANN(initial);
    AT(dvz_drp2_stream_write_buffer_bytes(initial, 1, 0, size, oracle));
    result = dvz_drp2_runtime_execute(runtime, initial);
    AT(result.ok);
    AT(_staged_readback(runtime, 1, 2, size, 0, contents));
    AT(memcmp(contents, oracle, size) == 0);

    // One stream: inline aligned, small unaligned, large unaligned and many small writes.
    for (uint64_t i = 0; i < size; i++)
        payload[i] = (uint8_t)(i * 13 + 5);
    DvzDrp2CommandStream* writes = dvz_drp2_stream();
    ANN(writes);
    AT(dvz_drp2_stream_write_buffer_bytes(writes, 1, 64, 256, payload));
    dvz_memcpy(oracle + 64, size - 64, payload, 256);
    AT(dvz_drp2_stream_write_buffer_bytes(writes, 1, 5, 7, payload + 300));
    dvz_memcpy(oracle + 5, size - 5, payload + 300, 7);
    AT(dvz_drp2_stream_write_buffer_bytes(writes, 1, large_offset, large_size, payload + 11));
    dvz_memcpy(oracle + large_offset, size - large_offset, payload + 11, large_size);
    for (uint64_t i = 0; i < 64; i++)
    {
        const uint64_t offset = size - 6000 + 37 * i;
        AT(dvz_drp2_stream_write_buffer_bytes(writes, 1, offset, 12, payload + 2 * i));
        dvz_memcpy(oracle + offset, size - offset, payload + 2 * i, 12);
    }
    // A 1% range update at an unaligned offset.
    const uint64_t range_offset = size / 3 + 1, range_size = size / 100 + 3;
    AT(dvz_drp2_stream_write_buffer_bytes(writes, 1, range_offset, range_size, payload + 17));
    dvz_memcpy(oracle + range_offset, size - range_offset, payload + 17, range_size);
    result = dvz_drp2_runtime_execute(runtime, writes);
    AT(result.ok);
    AT(_staged_readback(runtime, 1, 2, size, 1, contents));
    AT(memcmp(contents, oracle, size) == 0);

    // MAP_WRITE without COPY_DST stays mappable and keeps direct standalone writes.
    Drp2VkliteObject* mapped = _vklite_find(runtime->vklite_state, 3);
    ANN(mapped);
    AT(_dvz_buffer_host_writable(mapped->buffer));
    DvzDrp2CommandStream* map_write = dvz_drp2_stream();
    ANN(map_write);
    AT(dvz_drp2_stream_write_buffer_bytes(map_write, 3, 0, 4096, payload + 1));
    AT(dvz_drp2_stream_write_buffer_bytes(map_write, 3, 7, 1001, payload + 9000));
    result = dvz_drp2_runtime_execute(runtime, map_write);
    AT(result.ok);
    uint8_t expected_mapped[4096] = {0};
    dvz_memcpy(expected_mapped, sizeof(expected_mapped), payload + 1, 4096);
    dvz_memcpy(expected_mapped + 7, sizeof(expected_mapped) - 7, payload + 9000, 1001);
    AT(_staged_readback(runtime, 3, 2, 4096, 2, contents));
    AT(memcmp(contents, expected_mapped, 4096) == 0);

    // Replacement gets fresh storage, unmappable unless memory is unified, that accepts writes.
    DvzDrp2CommandStream* replace = dvz_drp2_stream();
    ANN(replace);
    AT(dvz_drp2_stream_create_buffer(replace, 1, 4096, device_usage));
    AT(dvz_drp2_stream_write_buffer_bytes(replace, 1, 1, 4095, payload + 23));
    AT(dvz_drp2_stream_write_buffer_bytes(replace, 1, 0, 1, payload + 99));
    result = dvz_drp2_runtime_execute(runtime, replace);
    AT(result.ok);
    AT(_staged_readback(runtime, 1, 2, 4096, 3, contents));
    AT(contents[0] == payload[99]);
    AT(memcmp(contents + 1, payload + 23, 4095) == 0);

    // A destroyed buffer rejects later writes.
    DvzDrp2CommandStream* destroy = dvz_drp2_stream();
    ANN(destroy);
    AT(dvz_drp2_stream_destroy_buffer(destroy, 1));
    AT(dvz_drp2_runtime_execute(runtime, destroy).ok);
    DvzDrp2CommandStream* stale = dvz_drp2_stream();
    ANN(stale);
    AT(dvz_drp2_stream_write_buffer_bytes(stale, 1, 0, 16, payload));
    AT(!dvz_drp2_runtime_execute(runtime, stale).ok);

    // Reset discards every object; recreated storage accepts writes again.
    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);
    DvzDrp2CommandStream* again = dvz_drp2_stream();
    ANN(again);
    AT(dvz_drp2_stream_hello_renderer(again, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(again, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(again, 1, 4096, device_usage));
    AT(dvz_drp2_stream_create_buffer(
        again, 2, 4096, DVZ_DRP2_BUFFER_USAGE_MAP_READ | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_write_buffer_bytes(again, 1, 0, 4096, payload + 31));
    AT(dvz_drp2_runtime_execute(runtime, again).ok);
    AT(_staged_readback(runtime, 1, 2, 4096, 4, contents));
    AT(memcmp(contents, payload + 31, 4096) == 0);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(again);
    dvz_drp2_stream_destroy(stale);
    dvz_drp2_stream_destroy(destroy);
    dvz_drp2_stream_destroy(replace);
    dvz_drp2_stream_destroy(map_write);
    dvz_drp2_stream_destroy(writes);
    dvz_drp2_stream_destroy(initial);
    dvz_drp2_stream_destroy(setup);
    dvz_free(contents);
    dvz_free(payload);
    dvz_free(oracle);
    return 0;
}



int test_drp2_runtime_vklite_copies_buffer_contents(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 1, 32,
        DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
            DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_create_buffer(
        stream, 2, 32, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_write_buffer_base64(stream, 1, 4, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(stream, 10, 1, 4, 2, 12, 16));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit(stream, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t expected[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 2, 12, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == expected[i]);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}



/**
 * Preserve resource dependencies between borrowed owner submissions and immediate DRP2 copies.
 *
 * @param suite the test suite
 * @param item the test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_owned_copy_between_borrowed_reads(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    ANN(queue);

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, 16, DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
                          DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_create_buffer(
        setup, 2, 16, DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    for (uint64_t id = 3; id <= 4; id++)
        AT(dvz_drp2_stream_create_buffer(
            setup, id, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_write_buffer_base64(setup, 1, 0, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_write_buffer_base64(setup, 2, 0, 16, "EBAQEBAQEBAQEBAQEBAQEA=="));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);

    VkBuffer shared = dvz_buffer_handle(_vklite_find(runtime->vklite_state, 1)->buffer);
    VkBuffer before = dvz_buffer_handle(_vklite_find(runtime->vklite_state, 3)->buffer);
    VkBuffer after = dvz_buffer_handle(_vklite_find(runtime->vklite_state, 4)->buffer);
    VkBufferCopy region = {.size = 16};

    // The external owner submits a borrowed read without waiting for it to complete.
    DvzCommands* owner_before = _vklite_owned_commands_create(device);
    ANN(owner_before);
    AT(dvz_cmd_begin_result(owner_before) == 0);
    DvzCommands* borrowed = _vklite_borrowed_frame_commands_create(
        device, dvz_commands_handle(owner_before));
    ANN(borrowed);
    vkCmdCopyBuffer(dvz_commands_handle(borrowed), shared, before, 1, &region);
    _vklite_borrowed_frame_commands_free(borrowed);
    AT(dvz_cmd_end_result(owner_before) == 0);
    DvzSubmit* submit = dvz_submit_create_wrapper();
    ANN(submit);
    dvz_submit(submit);
    dvz_submit_command(submit, dvz_commands_handle(owner_before));
    AT(dvz_submit_send(submit, dvz_queue_handle(queue), VK_NULL_HANDLE) == VK_SUCCESS);

    // This write needs an incoming execution dependency on the earlier borrowed read.
    DvzDrp2CommandStream* copy = dvz_drp2_stream();
    ANN(copy);
    AT(dvz_drp2_stream_begin_command_encoder(copy, 10));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(copy, 10, 2, 0, 1, 0, 16));
    AT(dvz_drp2_stream_finish_command_encoder(copy, 10, 11));
    AT(dvz_drp2_stream_queue_submit(copy, 11, 12));
    result = dvz_drp2_runtime_execute(runtime, copy);
    AT(result.ok);

    // The next owner read relies on the immediate copy's outgoing device memory dependency.
    DvzCommands* owner_after = _vklite_owned_commands_create(device);
    ANN(owner_after);
    AT(dvz_cmd_begin_result(owner_after) == 0);
    borrowed = _vklite_borrowed_frame_commands_create(device, dvz_commands_handle(owner_after));
    ANN(borrowed);
    vkCmdCopyBuffer(dvz_commands_handle(borrowed), shared, after, 1, &region);
    _vklite_borrowed_frame_commands_free(borrowed);

    DvzBarriers barriers = {0};
    dvz_barriers(&barriers);
    DvzBarrierMemory* memory = dvz_barriers_memory(&barriers);
    ANN(memory);
    dvz_barrier_memory_stage(
        memory, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_PIPELINE_STAGE_2_HOST_BIT);
    dvz_barrier_memory_access(memory, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_ACCESS_2_HOST_READ_BIT);
    dvz_cmd_barriers(owner_after, &barriers);
    AT(dvz_cmd_end_result(owner_after) == 0);

    DvzFence* fence = dvz_fence_create_wrapper();
    ANN(fence);
    dvz_fence(device, false, fence);
    dvz_submit(submit);
    dvz_submit_command(submit, dvz_commands_handle(owner_after));
    VkFence handle = dvz_fence_handle(fence);
    AT(dvz_submit_send(submit, dvz_queue_handle(queue), handle) == VK_SUCCESS);
    AT(vkWaitForFences(dvz_device_handle(device), 1, &handle, VK_TRUE, UINT64_MAX) == VK_SUCCESS);

    uint8_t downloaded_before[16] = {0};
    uint8_t downloaded_after[16] = {0};
    AT(dvz_drp2_runtime_download_buffer(runtime, 3, 0, 16, downloaded_before));
    AT(dvz_drp2_runtime_download_buffer(runtime, 4, 0, 16, downloaded_after));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded_before[i] == i + 1);
        AT(downloaded_after[i] == 16);
    }
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_fence_destroy(fence);
    dvz_fence_free(fence);
    dvz_submit_free(submit);
    _vklite_owned_commands_destroy(owner_after);
    _vklite_owned_commands_destroy(owner_before);
    dvz_drp2_stream_destroy(copy);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



#if DVZ_TEST_HAS_THREAD
typedef struct Drp2WriteGate
{
    DvzSemaphore* semaphore;
    DvzAtomic finished;
} Drp2WriteGate;



/**
 * Release a blocked read if a regression accidentally waits while recording its later write.
 *
 * @param user_data test-owned gate, live until this thread is joined
 * @return NULL
 */
static void* _drp2_write_gate_release(void* user_data)
{
    Drp2WriteGate* gate = (Drp2WriteGate*)user_data;
    uint64_t start = dvz_time_monotonic_ns();
    while (!dvz_atomic_get(gate->finished))
    {
        if (dvz_time_monotonic_ns() - start >= UINT64_C(2000000000))
        {
            dvz_semaphore_signal(gate->semaphore, 1);
            break;
        }
        dvz_sleep(1);
    }
    return NULL;
}



/**
 * Exercise an inline or staged write between pending borrowed reads, copies and compute.
 *
 * @param suite active test context
 * @param size updated byte count
 * @param offset destination byte offset
 * @return zero on success
 */
static int _drp2_borrowed_write_case(TstContext* suite, uint64_t size, uint64_t offset)
{
    DvzGpuCtxConfig cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .timelineSemaphore = true,
    };
    dvz_gpu_ctx_config_features12(&cfg, &features12);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "borrowed transfer gate requires timeline semaphores and synchronization2");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    ANN(runtime);
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    uint8_t* old_data = (uint8_t*)dvz_malloc(size + offset);
    uint8_t* new_data = (uint8_t*)dvz_malloc(size);
    uint8_t* old_snapshot = (uint8_t*)dvz_calloc(size, 1);
    uint8_t* new_snapshot = (uint8_t*)dvz_calloc(size, 1);
    ANN(old_data);
    ANN(new_data);
    ANN(old_snapshot);
    ANN(new_snapshot);
    dvz_memset(old_data, size + offset, 3, size + offset);
    dvz_memset(new_data, size, 16, size);

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, size + offset, DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
                                    DVZ_DRP2_BUFFER_USAGE_MAP_READ | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_create_buffer(
        setup, 2, size, DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
                           DVZ_DRP2_BUFFER_USAGE_STORAGE));
    for (uint64_t id = 3; id <= 4; id++)
        AT(dvz_drp2_stream_create_buffer(
            setup, id, size, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_create_buffer(
        setup, 5, 16, DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_STORAGE));
    AT(dvz_drp2_stream_create_buffer(
        setup, 6, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_write_buffer_bytes(setup, 1, 0, size + offset, old_data));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 7, "COMPUTE", "glsl",
        "#version 450\nlayout(local_size_x=1)in;"
        "layout(set=0,binding=0,std430)readonly buffer A{uint x[];}a;"
        "layout(set=0,binding=1,std430)writeonly buffer B{uint x[];}b;"
        "void main(){b.x[0]=a.x[0]+1u;}"));
    AT(dvz_drp2_stream_create_storage_bind_group_layout(setup, 8));
    AT(dvz_drp2_stream_create_storage_bind_group(setup, 9, 8, 2, 5, 16));
    AT(dvz_drp2_stream_create_compute_pipeline_with_bind_group_layout(setup, 10, 7, 8));
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);

    DvzCommands* earlier = _vklite_owned_commands_create(device);
    DvzCommands* writing = _vklite_owned_commands_create(device);
    ANN(earlier);
    ANN(writing);
    AT(dvz_cmd_begin_result(earlier) == 0);
    DvzStreamFrame earlier_frame = {
        .command_buffer = dvz_commands_handle(earlier), .command_buffer_recording = true};
    DvzDrp2FrameToken earlier_token = {0};
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &earlier_frame, &earlier_token));
    VkBufferCopy read = {.srcOffset = offset, .size = size};
    VkBuffer shared = dvz_buffer_handle(_vklite_find(runtime->vklite_state, 1)->buffer);
    VkBuffer before = dvz_buffer_handle(_vklite_find(runtime->vklite_state, 3)->buffer);
    VkBuffer after = dvz_buffer_handle(_vklite_find(runtime->vklite_state, 4)->buffer);
    vkCmdCopyBuffer(dvz_commands_handle(earlier), shared, before, 1, &read);
    AT(dvz_cmd_end_result(earlier) == 0);
    AT(dvz_cmd_begin_result(writing) == 0);
    VkCommandBuffer write_command = dvz_commands_handle(writing);

    DvzDrp2CommandStream* updates = dvz_drp2_stream();
    if (size == 16 && offset == 0)
    {
        AT(dvz_drp2_stream_write_buffer_base64(updates, 1, 0, 16, "EBAQEBAQEBAQEBAQEBAQEA=="));
    }
    else
    {
        AT(dvz_drp2_stream_write_buffer_bytes(updates, 1, offset, size, new_data));
    }
    AT(dvz_drp2_stream_begin_command_encoder(updates, 20));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(updates, 20, 1, offset, 2, 0, size));
    AT(dvz_drp2_stream_begin_compute_pass(updates, 21, 20));
    AT(dvz_drp2_stream_set_pipeline(updates, 21, 10));
    AT(dvz_drp2_stream_set_bind_group(updates, 21, 0, 9));
    AT(dvz_drp2_stream_dispatch_workgroups(updates, 21, 1, 1, 1));
    AT(dvz_drp2_stream_end_compute_pass(updates, 21));
    AT(dvz_drp2_stream_resource_barrier(
        updates, 20, 5, "COMPUTE", "STORAGE_WRITE", "COPY", "COPY_READ", 0, 16));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(updates, 20, 5, 0, 6, 0, 16));
    AT(dvz_drp2_stream_finish_command_encoder(updates, 20, 22));
    AT(dvz_drp2_stream_queue_submit(updates, 22, 23));

    DvzSemaphore* timeline = dvz_semaphore_create_wrapper();
    dvz_semaphore_timeline(device, 0, timeline, 0);
    DvzSubmit* submit = dvz_submit_create_wrapper();
    dvz_submit(submit);
    dvz_submit_command(submit, dvz_commands_handle(earlier));
    dvz_submit_wait(submit, dvz_semaphore_handle(timeline), 1, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
    Drp2WriteGate gate = {.semaphore = timeline, .finished = dvz_atomic()};
    DvzThread* watchdog = dvz_thread(_drp2_write_gate_release, &gate);
    ANN(watchdog);
    const int32_t submitted = dvz_submit_send(submit, dvz_queue_handle(queue), VK_NULL_HANDLE);
    const bool earlier_declared =
        submitted == VK_SUCCESS && dvz_drp2_runtime_frame_submitted(runtime, earlier_token);

    Drp2VkliteState* state = runtime->vklite_state;
    DvzStreamFrame write_frame = {
        .command_buffer = write_command, .command_buffer_recording = true};
    DvzDrp2FrameToken write_token = {0};
    const bool write_armed =
        dvz_drp2_runtime_begin_frame_recording(runtime, &write_frame, &write_token);
    bool allocation_rejected_safely = true;
    if (size > 65536)
    {
        runtime->test_alloc_site = DRP2_TEST_ALLOC_DEFERRED_RESERVE;
        runtime->test_alloc_fail_at = 1;
        DvzDrp2ValidationResult failed = _vklite_write_buffer(state, &updates->commands[0], 0);
        allocation_rejected_safely = !failed.ok && state->deferred_count == 0;
    }
    result = dvz_drp2_runtime_execute(runtime, updates);
    const uint32_t retained = state->deferred_count;
    dvz_drp2_stream_destroy(updates);
    const uint64_t gate_at_recording = dvz_semaphore_query(timeline);
    dvz_atomic_set(gate.finished, 1);
    dvz_thread_join(watchdog);
    if (dvz_semaphore_query(timeline) == 0)
        dvz_semaphore_signal(timeline, 1);

    vkCmdCopyBuffer(write_command, shared, after, 1, &read);
    DvzBarriers barriers = {0};
    dvz_barriers(&barriers);
    DvzBarrierMemory* memory = dvz_barriers_memory(&barriers);
    dvz_barrier_memory_stage(
        memory, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_2_HOST_BIT);
    dvz_barrier_memory_access(memory, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_ACCESS_2_HOST_READ_BIT);
    dvz_cmd_barriers(writing, &barriers);
    const int ended = dvz_cmd_end_result(writing);
    DvzFence* fence = dvz_fence_create_wrapper();
    dvz_fence(device, false, fence);
    VkFence fence_handle = dvz_fence_handle(fence);
    dvz_submit(submit);
    dvz_submit_command(submit, write_command);
    const int32_t write_submitted = dvz_submit_send(submit, dvz_queue_handle(queue), fence_handle);
    const VkResult waited = write_submitted == VK_SUCCESS ?
        vkWaitForFences(dvz_device_handle(device), 1, &fence_handle, VK_TRUE, UINT64_MAX) :
        (VkResult)write_submitted;
    AT(write_submitted == VK_SUCCESS);
    AT(dvz_drp2_runtime_frame_submitted(runtime, write_token));
    AT(waited == VK_SUCCESS);
    AT(dvz_drp2_runtime_frame_completed(runtime, write_token));
    AT(state->deferred_count == retained);
    AT(dvz_drp2_runtime_frame_completed(runtime, earlier_token));
    uint32_t computed = 0;
    const bool downloaded =
        dvz_drp2_runtime_download_buffer(runtime, 3, 0, size, old_snapshot) &&
        dvz_drp2_runtime_download_buffer(runtime, 4, 0, size, new_snapshot) &&
        dvz_drp2_runtime_download_buffer(runtime, 6, 0, sizeof(computed), &computed);
    const bool released = state->deferred_count == 0;
    const bool clean = drp2_test_vklite_validation_clean(suite, ctx);
    bool bytes_match = true;
    for (uint64_t i = 0; i < size; i++)
        bytes_match = bytes_match && old_snapshot[i] == 3 && new_snapshot[i] == 16;

    dvz_fence_destroy(fence);
    dvz_fence_free(fence);
    dvz_submit_free(submit);
    dvz_atomic_destroy(gate.finished);
    dvz_semaphore_destroy(timeline);
    dvz_semaphore_free(timeline);
    _vklite_owned_commands_destroy(writing);
    _vklite_owned_commands_destroy(earlier);
    dvz_drp2_stream_destroy(setup);
    dvz_free(old_data);
    dvz_free(new_data);
    dvz_free(old_snapshot);
    dvz_free(new_snapshot);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    AT(submitted == VK_SUCCESS);
    AT(earlier_declared);
    AT(write_armed);
    AT(result.ok);
    AT(ended == 0);
    AT(write_submitted == VK_SUCCESS);
    AT(waited == VK_SUCCESS);
    AT(gate_at_recording == 0);
    AT(allocation_rejected_safely);
    AT(retained == (size > 65536 ? 1u : 0u));
    AT(downloaded);
    AT(bytes_match);
    AT(computed == UINT32_C(0x10101011));
    AT(released);
    AT(clean);
    return 0;
}
#endif



/**
 * Require nonblocking inline and large unaligned borrowed writes with ordered copy/compute uses.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_drp2_runtime_vklite_borrowed_writes_order_copy_compute(
    TstContext* suite, const TstCase* item)
{
    (void)item;
#if DVZ_TEST_HAS_THREAD
    AT(_drp2_borrowed_write_case(suite, 16, 0) == 0);
    AT(_drp2_borrowed_write_case(suite, 65537, 1) == 0);
#else
    tst_skip(suite, "borrowed transfer gate requires the thread component");
#endif
    return 0;
}



/**
 * Finalize failed borrowed render/compute passes safely, retaining submitted transient depth.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_drp2_runtime_vklite_borrowed_render_failure_closes_rendering(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        setup, 1, 8, 8, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_runtime_execute(runtime, setup).ok);

    DvzDrp2CommandStream* frame = dvz_drp2_stream();
    ANN(frame);
    AT(dvz_drp2_stream_begin_render_pass(frame, 11, 10, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_depth(frame, 1.0f));
    // Invoke the backend directly to model a backend failure after semantic validation.
    AT(dvz_drp2_stream_set_pipeline(frame, 11, 999));
    DvzDrp2CommandStream* compute = dvz_drp2_stream();
    ANN(compute);
    AT(dvz_drp2_stream_begin_compute_pass(compute, 12, 10));
    AT(dvz_drp2_stream_set_pipeline(compute, 12, 999));
    for (uint32_t attempt = 0; attempt < 3; attempt++)
    {
        DvzCommands* owner = _vklite_owned_commands_create(dvz_gpu_ctx_device(ctx));
        ANN(owner);
        AT(_vklite_owned_commands_begin(owner) == 0);
        VkCommandBuffer command = dvz_commands_handle(owner);
        DvzStreamFrame borrowed = {.command_buffer = command, .command_buffer_recording = true};
        DvzDrp2FrameToken token = {0};
        AT(dvz_drp2_runtime_begin_frame_recording(runtime, &borrowed, &token));
        if (attempt == 0)
        {
            runtime->test_alloc_site = DRP2_TEST_ALLOC_DEFERRED_RESERVE;
            runtime->test_alloc_fail_at = 1;
        }
        DvzDrp2ValidationResult result =
            _vklite_execute(runtime, attempt == 2 ? compute : frame);
        AT(!result.ok);
        AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);
        AT(runtime->test_alloc_site == DRP2_TEST_ALLOC_NONE);
        AT(_vklite_find(runtime->vklite_state, 11) == NULL);
        AT(_vklite_find(runtime->vklite_state, 12) == NULL);
        AT(runtime->vklite_state->deferred_count == (attempt == 1 ? 1u : 0u));
        if (attempt == 1)
        {
            Drp2DeferredDestroy* depth = &runtime->vklite_state->deferred[0];
            AT(depth->generation == token.generation);
            AT(depth->object.depth_images != NULL);
            AT(depth->object.depth_views != NULL);
        }
        // Mimic the canvas finalizing a rejected frame. This must be legal even when a
        // command failed after BeginRendering, and recorded depth must remain live.
        AT(_vklite_owned_commands_end_submit(owner, 0).ok);
        AT(dvz_drp2_runtime_frame_submitted(runtime, token));
        AT(dvz_drp2_runtime_frame_completed(runtime, token));
        AT(runtime->vklite_state->deferred_count == 0);
        _vklite_owned_commands_destroy(owner);
    }
    AT(drp2_test_vklite_validation_clean(suite, ctx));
    dvz_drp2_stream_destroy(compute);
    dvz_drp2_stream_destroy(frame);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



/**
 * Destroy an owned buffer after the command buffer that captured it has been submitted.
 *
 * @param suite the test suite.
 * @param item the test item.
 * @return 0 on success.
 */
int test_drp2_runtime_vklite_destroys_submitted_buffer(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* submit_stream = dvz_drp2_stream();
    ANN(submit_stream);
    AT(dvz_drp2_stream_hello_renderer(submit_stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(submit_stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        submit_stream, 1, 16,
        DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_create_buffer(
        submit_stream, 2, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(submit_stream, 10));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(submit_stream, 10, 1, 0, 2, 0, 16));
    AT(dvz_drp2_stream_finish_command_encoder(submit_stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit(submit_stream, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, submit_stream);
    AT(result.ok);

    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(_vklite_find(runtime->vklite_state, 1) != NULL);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    DvzDrp2CommandStream* destroy_stream = dvz_drp2_stream();
    ANN(destroy_stream);
    AT(dvz_drp2_stream_destroy_buffer(destroy_stream, 1));

    result = dvz_drp2_runtime_execute(runtime, destroy_stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(_vklite_find(runtime->vklite_state, 1) == NULL);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(destroy_stream);
    dvz_drp2_stream_destroy(submit_stream);
    return 0;
}



/**
 * Keep readback buffers live until their requested bytes have been consumed.
 *
 * @param suite the test suite.
 * @param item the test item.
 * @return 0 on success.
 */
int test_drp2_runtime_vklite_releases_readback_buffer_after_download(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* submit_stream = dvz_drp2_stream();
    ANN(submit_stream);
    AT(dvz_drp2_stream_hello_renderer(submit_stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(submit_stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        submit_stream, 1, 16,
        DVZ_DRP2_BUFFER_USAGE_MAP_READ | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(submit_stream, 10));
    AT(dvz_drp2_stream_finish_command_encoder(submit_stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit_readback(submit_stream, 11, 12, 1, 0, 8));
    AT(dvz_drp2_stream_begin_command_encoder(submit_stream, 20));
    AT(dvz_drp2_stream_finish_command_encoder(submit_stream, 20, 21));
    AT(dvz_drp2_stream_queue_submit_readback(submit_stream, 21, 22, 1, 8, 8));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, submit_stream);
    AT(result.ok);

    DvzDrp2CommandStream* duplicate_submission = dvz_drp2_stream();
    ANN(duplicate_submission);
    AT(dvz_drp2_stream_begin_command_encoder(duplicate_submission, 30));
    AT(dvz_drp2_stream_finish_command_encoder(duplicate_submission, 30, 31));
    AT(dvz_drp2_stream_queue_submit_readback(duplicate_submission, 31, 12, 1, 0, 8));
    result = dvz_drp2_runtime_execute(runtime, duplicate_submission);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);

    DvzDrp2CommandStream* blocked = dvz_drp2_stream();
    ANN(blocked);
    AT(dvz_drp2_stream_destroy_buffer(blocked, 1));
    result = dvz_drp2_runtime_execute(runtime, blocked);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_USAGE);

    uint8_t downloaded[16] = {0};
    AT(dvz_drp2_runtime_download_buffer(runtime, 1, 4, 8, downloaded));
    result = dvz_drp2_runtime_execute(runtime, blocked);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_USAGE);

    AT(dvz_drp2_runtime_download_buffer(runtime, 1, 8, 8, downloaded));
    result = dvz_drp2_runtime_execute(runtime, blocked);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_USAGE);

    AT(dvz_drp2_runtime_download_buffer(runtime, 1, 0, 8, downloaded));
    result = dvz_drp2_runtime_execute(runtime, blocked);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_USAGE);

    AT(dvz_drp2_runtime_download_buffer(runtime, 1, 8, 8, downloaded));

    DvzDrp2CommandStream* destroy_stream = dvz_drp2_stream();
    ANN(destroy_stream);
    AT(dvz_drp2_stream_destroy_buffer(destroy_stream, 1));
    result = dvz_drp2_runtime_execute(runtime, destroy_stream);
    AT(result.ok);
    AT(_vklite_find(runtime->vklite_state, 1) == NULL);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(destroy_stream);
    dvz_drp2_stream_destroy(blocked);
    dvz_drp2_stream_destroy(duplicate_submission);
    dvz_drp2_stream_destroy(submit_stream);
    return 0;
}



int test_drp2_runtime_vklite_uses_external_buffer(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);
    DvzBuffer* external = dvz_buffer_create_wrapper();
    ANN(external);
    dvz_buffer(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx), external);
    dvz_buffer_size(external, 32);
    dvz_buffer_usage(external, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    dvz_buffer_flags(external, DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE);
    AT(dvz_buffer_create(external) == 0);

    uint8_t source[16] = {
        31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16};
    dvz_buffer_upload(external, 4, 16, source);

    DvzDrp2ExternalBufferDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzDrp2ExternalBufferDesc),
        .buffer = external,
        .size = 32,
        .usage = DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_VERTEX,
    };
    AT(dvz_drp2_runtime_register_external_buffer(runtime, 1, &desc));

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 2, 32, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(stream, 10, 1, 4, 2, 8, 16));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit(stream, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 2, 8, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == source[i]);
    }

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_reset(runtime);
    dvz_buffer_destroy(external);
    dvz_buffer_free(external);
    return 0;
}



int test_drp2_runtime_vklite_external_buffer_timeline_copy(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtxConfig cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .timelineSemaphore = true,
    };
    dvz_gpu_ctx_config_features12(&cfg, &features12);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&cfg);
    if (ctx == NULL)
    {
        tst_skip(suite, "Vulkan timeline semaphore or synchronization2 context unavailable");
        return 0;
    }
    DvzDrp2RuntimeConfig runtime_cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
    DvzDrp2Runtime* runtime = dvz_drp2_runtime_vklite(&runtime_cfg);
    if (runtime == NULL)
    {
        dvz_gpu_ctx_destroy(ctx);
        tst_skip(suite, "DRP2 vklite runtime unavailable for timeline context");
        return 0;
    }

    DvzBuffer* external = dvz_buffer_create_wrapper();
    ANN(external);
    dvz_buffer(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx), external);
    dvz_buffer_size(external, 16);
    dvz_buffer_usage(external, VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    dvz_buffer_flags(external, DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE);
    AT(dvz_buffer_create(external) == 0);
    const uint8_t source[] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    dvz_buffer_upload(external, 0, sizeof(source), source);

    DvzDrp2ExternalBufferDesc buffer = dvz_drp2_external_buffer_desc();
    buffer.buffer = external;
    buffer.size = sizeof(source);
    buffer.usage = DVZ_DRP2_BUFFER_USAGE_VERTEX;
    AT(!dvz_drp2_runtime_register_external_buffer(runtime, 9, &buffer));
    buffer.usage = DVZ_DRP2_BUFFER_USAGE_COPY_SRC;
    AT(dvz_drp2_runtime_register_external_buffer(runtime, 1, &buffer));

    DvzSemaphore* semaphore = dvz_semaphore_create_wrapper();
    ANN(semaphore);
    dvz_semaphore_timeline(dvz_gpu_ctx_device(ctx), 0, semaphore, 0);
    dvz_semaphore_signal(semaphore, 4);
    DvzDrp2ExternalBufferTimelineDesc timeline =
        dvz_drp2_external_buffer_timeline_desc();
    timeline.semaphore = semaphore;
    timeline.wait_value = 4;
    timeline.signal_value = 5;
    AT(dvz_drp2_runtime_arm_external_buffer_timeline(runtime, 1, &timeline));
    AT(dvz_drp2_runtime_external_buffer_timeline_pending(runtime, 1));

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 2, 2, 2, DVZ_DRP2_TEXTURE_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 3));
    AT(dvz_drp2_stream_copy_buffer_to_texture(stream, 3, 1, 0, 2, 2, 1, 8, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 3, 4));
    AT(dvz_drp2_stream_queue_submit(stream, 4, 5));
    AT(dvz_drp2_runtime_execute(runtime, stream).ok);
    dvz_semaphore_wait(semaphore, 5);
    AT(dvz_semaphore_query(semaphore) >= 5);
    AT(!dvz_drp2_runtime_external_buffer_timeline_pending(runtime, 1));
    dvz_semaphore_signal(semaphore, 10);
    timeline.wait_value = 6;
    timeline.signal_value = 7;
    AT(!dvz_drp2_runtime_arm_external_buffer_timeline(runtime, 1, &timeline));
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_semaphore_destroy(semaphore);
    dvz_semaphore_free(semaphore);
    dvz_buffer_destroy(external);
    dvz_buffer_free(external);
    uint32_t err_count = dvz_gpu_ctx_error_count(ctx);
    dvz_gpu_ctx_destroy(ctx);
    return err_count > 0;
}



#if DVZ_HAS_CUDA
int test_drp2_runtime_vklite_draws_cuda_external_vertex_buffer(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

#if !OS_UNIX
    log_warn("DRP2 CUDA external vertex-buffer test skipped: opaque FD path is Unix-only");
    tst_skip(suite, "opaque FD path is Unix-only");
    return 0;
#else
    if (!drp2_test_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return 0;
    }

    cudaError_t cerr;
    CUdevice cu_device = 0;
    int device_count = 0;
    cerr = cudaGetDeviceCount(&device_count);
    if (cerr != cudaSuccess || device_count == 0)
    {
        log_warn(
            "DRP2 CUDA external vertex-buffer test skipped: no CUDA devices found (%s)",
            cudaGetErrorString(cerr));
        tst_skip(suite, "no CUDA devices found");
        return 0;
    }
    if (_drp2_cuda_check(cuInit(0), "cuInit"))
        return 1;
    if (_drp2_cuda_check(cuDeviceGet(&cu_device, 0), "cuDeviceGet"))
        return 1;

    typedef struct DvzDrp2CudaVertex
    {
        float pos[2];
    } DvzDrp2CudaVertex;

    const DvzDrp2CudaVertex vertices[3] = {
        {{-1.0f, -1.0f}},
        {{3.0f, -1.0f}},
        {{-1.0f, 3.0f}},
    };
    const uint64_t vertex_size = sizeof(vertices);

    int out = 0;
    int memory_fd = -1;
    int semaphore_fd = -1;
    DvzExternalHandle memory_handle = DVZ_EXTERNAL_HANDLE_INVALID;
    DvzInstance* instance = NULL;
    DvzDevice* device = NULL;
    DvzVma* allocator = NULL;
    DvzBuffer* external = NULL;
    DvzDrp2Runtime* runtime = NULL;
    DvzDrp2CommandStream* stream = NULL;
    DvzSemaphore* interop_semaphore = NULL;
    cudaExternalMemory_t cuda_mem = NULL;
    cudaExternalSemaphore_t cuda_semaphore = NULL;
    void* cuda_ptr = NULL;

    DvzInstanceConfig icfg = dvz_instance_config();
    icfg.flags = 0;
    dvz_instance_config_request_extension(
        &icfg, VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME);
    instance = dvz_instance_create(&icfg);
    if (instance == NULL)
    {
        out = 1;
        goto cleanup;
    }

    uint32_t vk_gpu_index = UINT32_MAX;
    if (!_drp2_cuda_find_vulkan_gpu(instance, cu_device, &vk_gpu_index))
    {
        log_warn(
            "DRP2 CUDA external vertex-buffer test skipped: no Vulkan GPU matches CUDA device 0");
        tst_skip(suite, "no Vulkan GPU matches CUDA device 0");
        goto cleanup;
    }

    DvzQueueCaps qc = {0};
    AT(dvz_instance_gpu_queue_caps(instance, vk_gpu_index, &qc));
    DvzQueues queues = {0};
    dvz_queues(&qc, &queues);

    DvzDeviceConfig dcfg = dvz_device_config(instance);
    dvz_device_config_set_gpu_index(&dcfg, vk_gpu_index);
    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.timelineSemaphore = true;
    dvz_device_config_set_features12(&dcfg, &features12);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_device_config_set_features13(&dcfg, &features13);
    for (uint32_t i = 0; i < queues.queue_count; i++)
    {
        DvzQueue* queue = &queues.queues[i];
        dvz_device_config_request_queue(&dcfg, queue->family_idx, 1);
    }
    dvz_device_config_request_extension(&dcfg, VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
    dvz_device_config_request_extension(&dcfg, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
    dvz_device_config_request_extension(&dcfg, VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME);
    dvz_device_config_request_extension(&dcfg, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    device = dvz_device_create(&dcfg);
    if (device == NULL)
    {
        out = 1;
        goto cleanup;
    }
    if (!dvz_device_has_extension(device, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME))
    {
        log_warn("DRP2 CUDA external vertex-buffer test skipped: external semaphore FD missing");
        tst_skip(suite, "external semaphore FD missing");
        goto cleanup;
    }

    allocator = dvz_allocator_create();
    ANN(allocator);
    if (dvz_device_allocator(
            device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT, allocator) != 0)
    {
        out = 1;
        goto cleanup;
    }

    external = dvz_buffer_create_wrapper();
    ANN(external);
    dvz_buffer(device, allocator, external);
    dvz_buffer_size(external, vertex_size);
    dvz_buffer_usage(external, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    dvz_buffer_flags(external, DVZ_ALLOC_DEDICATED_MEMORY);
    if (dvz_buffer_create(external) != 0)
    {
        log_error("failed to create exportable DRP2 CUDA vertex buffer");
        out = 1;
        goto cleanup;
    }

    interop_semaphore = dvz_semaphore_create_wrapper();
    ANN(interop_semaphore);
    dvz_semaphore_timeline(
        device, 0, interop_semaphore, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT);
    semaphore_fd =
        dvz_semaphore_export_fd(interop_semaphore, VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT);
    if (semaphore_fd < 0)
    {
        log_error("failed to export DRP2 CUDA timeline semaphore FD");
        out = 1;
        goto cleanup;
    }

    struct cudaExternalSemaphoreHandleDesc sem_desc = {0};
    sem_desc.type = cudaExternalSemaphoreHandleTypeTimelineSemaphoreFd;
    sem_desc.handle.fd = semaphore_fd;
    cerr = cudaImportExternalSemaphore(&cuda_semaphore, &sem_desc);
    if (cerr != cudaSuccess)
    {
        log_error("cudaImportExternalSemaphore failed: %s", cudaGetErrorString(cerr));
        out = 1;
        goto cleanup;
    }
    semaphore_fd = -1;

    if (
        dvz_allocator_export(allocator, external->alloc, &memory_handle) != 0 ||
        memory_handle == DVZ_EXTERNAL_HANDLE_INVALID)
    {
        log_error("failed to export DRP2 CUDA vertex-buffer memory FD");
        out = 1;
        goto cleanup;
    }
    memory_fd = (int)memory_handle;

    struct cudaExternalMemoryHandleDesc mem_desc = {0};
    mem_desc.type = cudaExternalMemoryHandleTypeOpaqueFd;
    mem_desc.handle.fd = memory_fd;
    mem_desc.size = dvz_buffer_allocated_size(external);
    cerr = cudaImportExternalMemory(&cuda_mem, &mem_desc);
    if (cerr != cudaSuccess)
    {
        log_error("cudaImportExternalMemory failed: %s", cudaGetErrorString(cerr));
        out = 1;
        goto cleanup;
    }
    memory_fd = -1;

    struct cudaExternalMemoryBufferDesc buffer_desc = {0};
    buffer_desc.offset = 0;
    buffer_desc.size = vertex_size;
    cerr = cudaExternalMemoryGetMappedBuffer(&cuda_ptr, cuda_mem, &buffer_desc);
    if (cerr != cudaSuccess)
    {
        log_error("cudaExternalMemoryGetMappedBuffer failed: %s", cudaGetErrorString(cerr));
        out = 1;
        goto cleanup;
    }

    cerr = cudaMemcpy(cuda_ptr, vertices, vertex_size, cudaMemcpyHostToDevice);
    if (cerr != cudaSuccess)
    {
        log_error("cudaMemcpy to external vertex buffer failed: %s", cudaGetErrorString(cerr));
        out = 1;
        goto cleanup;
    }
    struct cudaExternalSemaphoreSignalParams signal_params = {0};
    signal_params.params.fence.value = 1;
    cerr = cudaSignalExternalSemaphoresAsync(&cuda_semaphore, &signal_params, 1, 0);
    if (cerr != cudaSuccess)
    {
        log_error("cudaSignalExternalSemaphoresAsync failed: %s", cudaGetErrorString(cerr));
        out = 1;
        goto cleanup;
    }
    cerr = cudaDeviceSynchronize();
    if (cerr != cudaSuccess)
    {
        log_error("cudaDeviceSynchronize failed: %s", cudaGetErrorString(cerr));
        out = 1;
        goto cleanup;
    }
    if (!_drp2_cuda_wait_vertex_buffer(
            device, external, vertex_size, dvz_semaphore_handle(interop_semaphore), 1))
    {
        out = 1;
        goto cleanup;
    }

    DvzDrp2RuntimeConfig cfg = dvz_drp2_runtime_vklite_config(device, allocator);
    runtime = dvz_drp2_runtime_vklite(&cfg);
    ANN(runtime);
    DvzDrp2ExternalBufferDesc desc = {
        DVZ_STRUCT_INIT_FIELDS(DvzDrp2ExternalBufferDesc),
        .buffer = external,
        .size = vertex_size,
        .usage = DVZ_DRP2_BUFFER_USAGE_VERTEX,
    };
    AT(dvz_drp2_runtime_register_external_buffer(runtime, 1, &desc));

    uint32_t binding_stride = sizeof(DvzDrp2CudaVertex);
    uint32_t binding_step = DVZ_DRP2_VERTEX_STEP_MODE_VERTEX;
    uint32_t attr_binding = 0;
    uint32_t attr_location = 0;
    DvzFormat attr_format = DVZ_FORMAT_R32G32_SFLOAT;
    uint32_t attr_offset = 0;

    stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "VERTEX", "glsl",
        "#version 450\nlayout(location=0)in vec2 pos;"
        "void main(){gl_Position=vec4(pos,0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 3, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;"
        "void main(){color=vec4(1,0,0,1);}"));
    DvzDrp2RenderPipelineDesc pipeline = dvz_drp2_render_pipeline_desc();
    pipeline.id = 4;
    pipeline.vertex_shader_module_id = 2;
    pipeline.fragment_shader_module_id = 3;
    pipeline.vertex_buffer_slots = 1;
    pipeline.binding_count = 1;
    pipeline.binding_strides = &binding_stride;
    pipeline.binding_step_modes = &binding_step;
    pipeline.attr_count = 1;
    pipeline.attr_bindings = &attr_binding;
    pipeline.attr_locations = &attr_location;
    pipeline.attr_formats = &attr_format;
    pipeline.attr_offsets = &attr_offset;
    AT(dvz_drp2_stream_create_render_pipeline(stream, &pipeline));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 5, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 6, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 11, 10, 5, 0, 0, 0, 1));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 4));
    AT(dvz_drp2_stream_set_vertex_buffer(stream, 11, 0, 1, 0));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 5, 6, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);

    uint8_t downloaded[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 6, 0, 4, downloaded));
    AT(downloaded[0] == 255);
    AT(downloaded[1] == 0);
    AT(downloaded[2] == 0);
    AT(downloaded[3] == 255);

cleanup:
    if (stream != NULL)
        dvz_drp2_stream_destroy(stream);
    if (runtime != NULL)
        dvz_drp2_runtime_destroy(runtime);
    if (cuda_ptr != NULL)
        cudaFree(cuda_ptr);
    if (cuda_mem != NULL)
        cudaDestroyExternalMemory(cuda_mem);
    if (cuda_semaphore != NULL)
        cudaDestroyExternalSemaphore(cuda_semaphore);
    if (memory_fd >= 0)
        close(memory_fd);
    if (semaphore_fd >= 0)
        close(semaphore_fd);
    if (interop_semaphore != NULL)
    {
        dvz_semaphore_destroy(interop_semaphore);
        dvz_semaphore_free(interop_semaphore);
    }
    if (external != NULL)
    {
        dvz_buffer_destroy(external);
        dvz_buffer_free(external);
    }
    if (allocator != NULL)
    {
        dvz_allocator_destroy(allocator);
        dvz_allocator_free(allocator);
    }
    if (device != NULL)
        dvz_device_destroy(device);
    if (instance != NULL)
        dvz_instance_destroy(instance);
    return out;
#endif
}
#endif



int test_drp2_runtime_vklite_writes_texture_contents(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 1, 2, 2, DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_write_texture_2d_base64(
        stream, 1, 0, 2, 2, 8, 2, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_create_buffer(
        stream, 2, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 1, 2, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit(stream, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t expected[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 2, 0, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == expected[i]);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_copies_buffer_to_texture(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 1, 16,
        DVZ_DRP2_BUFFER_USAGE_COPY_SRC | DVZ_DRP2_BUFFER_USAGE_COPY_DST |
            DVZ_DRP2_BUFFER_USAGE_MAP_WRITE));
    AT(dvz_drp2_stream_write_buffer_base64(stream, 1, 0, 16, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 2, 2, 2, DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 3, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_copy_buffer_to_texture(stream, 10, 1, 0, 2, 2, 2, 8, 2));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 2, 3, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit(stream, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t expected[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 3, 0, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == expected[i]);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_copies_texture_to_texture(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 1, 2, 2, DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 2, 2, 2, DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_write_texture_2d_base64(
        stream, 1, 0, 2, 2, 8, 2, "AQIDBAUGBwgJCgsMDQ4PEA=="));
    AT(dvz_drp2_stream_create_buffer(
        stream, 3, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_copy_texture_to_texture(stream, 10, 1, 2, 2, 2));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 2, 3, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 11));
    AT(dvz_drp2_stream_queue_submit(stream, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t expected[16] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 3, 0, 16, downloaded));
    for (uint32_t i = 0; i < 16; i++)
    {
        AT(downloaded[i] == expected[i]);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_creates_glsl_shader_modules(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvoid main(){gl_Position=vec4(0.0,0.0,0.0,1.0);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;void main(){color=vec4(1.0);}"));
    AT(dvz_drp2_stream_destroy_shader_module(stream, 1));
    AT(dvz_drp2_stream_destroy_shader_module(stream, 2));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_creates_render_pipeline(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvoid main(){gl_Position=vec4(0.0,0.0,0.0,1.0);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;void main(){color=vec4(1.0);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_destroy_render_pipeline(stream, 3));
    AT(dvz_drp2_stream_destroy_shader_module(stream, 1));
    AT(dvz_drp2_stream_destroy_shader_module(stream, 2));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_rejects_invalid_glsl_shader(TstContext* suite, const TstCase* item)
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
        log_warn("test_drp2_runtime_vklite_rejects_invalid_glsl_shader skipped: no GPU");
        tst_skip(suite, "no GPU");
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
    /* Intentionally broken GLSL — missing version directive and garbled syntax. */
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl", "this is not valid glsl {}}}}}"));

    tst_log_capture_begin(suite);
    tst_expect_error_begin(suite);
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(tst_expect_error_end(suite) == 0);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_ARGUMENT);
    AT(drp2_test_captured_log_contains(suite, "GLSL compilation failed"));

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_drp2_runtime_vklite_rejects_pipeline_with_failed_shader(TstContext* suite, const TstCase* item)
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
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        log_warn(
            "test_drp2_runtime_vklite_rejects_pipeline_with_failed_shader skipped: no GPU");
        tst_skip(suite, "no GPU");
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
    /* Valid fragment, broken vertex — pipeline creation must fail cleanly. */
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl", "this is not valid glsl {}}}}}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 c;void main(){c=vec4(1.0);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));

    tst_log_capture_begin(suite);
    tst_expect_error_begin(suite);
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(tst_expect_error_end(suite) == 0);
    AT(!result.ok);
    /* Runtime must not crash or leave a NULL pipeline object registered. */
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_drp2_runtime_vklite_destroy_after_partial_failure(TstContext* suite, const TstCase* item)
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
        log_warn("test_drp2_runtime_vklite_destroy_after_partial_failure skipped: no GPU");
        tst_skip(suite, "no GPU");
        return 0;
    }

    DvzDrp2RuntimeConfig cfg =
        dvz_drp2_runtime_vklite_config(dvz_gpu_ctx_device(ctx), dvz_gpu_ctx_alloc(ctx));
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
    AT(dvz_drp2_stream_queue_submit(setup, 4, 5));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    Drp2VkliteObject* initial = _vklite_find(runtime->vklite_state, 1);
    ANN(initial);
    DvzBuffer* initial_buffer = initial->buffer;

    /* The replacement succeeds in the backend before the invalid shader fails. */
    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_create_buffer(stream, 1, 128, DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 6, "VERTEX", "glsl", "this is not valid glsl {}}}}}"));

    tst_log_capture_begin(suite);
    tst_expect_error_begin(suite);
    result = dvz_drp2_runtime_execute(runtime, stream);
    AT(tst_expect_error_end(suite) == 0);
    AT(!result.ok);
    AT(runtime->backend_failed);
    AT(_drp2_find_any_object(runtime->semantic_state, 1)->size == 64);
    AT(_vklite_find(runtime->vklite_state, 1)->buffer != initial_buffer);

    DvzDrp2CommandStream* rejected = dvz_drp2_stream();
    ANN(rejected);
    AT(dvz_drp2_stream_destroy_buffer(rejected, 1));
    result = dvz_drp2_runtime_execute(runtime, rejected);
    AT(!result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_INVALID_STATE);

    dvz_drp2_runtime_reset(runtime);
    AT(!runtime->backend_failed);
    result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);

    dvz_drp2_stream_destroy(rejected);
    dvz_drp2_stream_destroy(stream);
    dvz_drp2_stream_destroy(setup);
    dvz_drp2_runtime_destroy(runtime);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



int test_drp2_runtime_vklite_reallocates_object_table_safely(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;void main(){color=vec4(1.0);}"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 4, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));

    /* Fill the initial 64-slot table; the pipeline created below must grow it. */
    for (uint64_t id = 100; id < 161; id++)
    {
        AT(dvz_drp2_stream_create_sampler(stream, id));
    }

    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_create_buffer(
        stream, 5, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));

    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass(stream, 11, 10, 4));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 3));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 4, 5, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 5, 0, 4, downloaded));
    AT(downloaded[0] == 255);
    AT(downloaded[1] == 255);
    AT(downloaded[2] == 255);
    AT(downloaded[3] == 255);

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_draws_render_pass(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;void main(){color=vec4(1.0);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 4, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 5, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass(stream, 11, 10, 4));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 3));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 4, 5, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 5, 0, 4, downloaded));
    AT(downloaded[0] == 255);
    AT(downloaded[1] == 255);
    AT(downloaded[2] == 255);
    AT(downloaded[3] == 255);

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_render_area_independent_from_viewport(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    static const uint8_t magenta[16] = {
        255, 0, 255, 255, 255, 0, 255, 255,
        255, 0, 255, 255, 255, 0, 255, 255,
    };

    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 4, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_DST |
            DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_write_texture_2d_borrowed(stream, 4, 0, 2, 2, 8, 2, magenta));
    AT(dvz_drp2_stream_create_buffer(
        stream, 5, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    DvzDrp2RenderPassDesc desc = dvz_drp2_render_pass_desc();
    desc.id = 11;
    desc.encoder_id = 10;
    desc.render_area_px[2] = 2;
    desc.render_area_px[3] = 2;
    desc.viewport_px[0] = 1.0f;
    desc.viewport_px[2] = 1.0f;
    desc.viewport_px[3] = 2.0f;
    desc.scissor_px[0] = 1.0f;
    desc.scissor_px[2] = 1.0f;
    desc.scissor_px[3] = 2.0f;
    desc.color_attachments[0].texture_id = 4;
    desc.color_attachments[0].load_op = DVZ_DRP2_ATTACHMENT_LOAD_CLEAR;
    desc.color_attachments[0].store_op = DVZ_DRP2_ATTACHMENT_STORE_STORE;
    desc.color_attachments[0].access = DVZ_DRP2_ATTACHMENT_ACCESS_WRITE;
    desc.color_attachments[0].clear = true;
    desc.color_attachments[0].clear_color[0] = 1.0f;
    desc.color_attachments[0].clear_color[3] = 1.0f;
    AT(dvz_drp2_stream_begin_render_pass_desc(stream, &desc));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 4, 5, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 5, 0, 16, downloaded));
    for (uint32_t i = 0; i < sizeof(downloaded); i += 4)
    {
        AT(downloaded[i + 0] == 255);
        AT(downloaded[i + 1] == 0);
        AT(downloaded[i + 2] == 0);
        AT(downloaded[i + 3] == 255);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}


int test_drp2_runtime_vklite_draws_named_depth_render_pass(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;void main(){color=vec4(1.0);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, true, DVZ_COMPARE_OP_LESS_OR_EQUAL));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 4, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 5, 2, 2, DVZ_FORMAT_D32_SFLOAT, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_stream_create_buffer(
        stream, 6, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 11, 10, 4, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 5, 1.0f));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 3));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 4, 6, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 6, 0, 4, downloaded));
    AT(downloaded[0] == 255);
    AT(downloaded[1] == 255);
    AT(downloaded[2] == 255);
    AT(downloaded[3] == 255);

    dvz_drp2_stream_destroy(stream);
    return 0;
}


int test_drp2_runtime_vklite_draws_msaa_resolve_render_pass(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;"
        "void main(){color=vec4(0,0,1,1);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    uint32_t sample_count = _supported_color_sample_count(ctx);
    if (sample_count == 1)
    {
        tst_skip(suite, "multisampled RGBA8 color attachments are unsupported");
        dvz_drp2_stream_destroy(stream);
        return 0;
    }
    AT(dvz_drp2_stream_pipeline_set_multisampling(stream, sample_count, false));
    DvzDrp2TextureDesc msaa_desc = dvz_drp2_texture_desc();
    msaa_desc.id = 4;
    msaa_desc.width = 2;
    msaa_desc.height = 2;
    msaa_desc.depth = 1;
    msaa_desc.format = DVZ_FORMAT_R8G8B8A8_UNORM;
    msaa_desc.usage = DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT;
    msaa_desc.sample_count = sample_count;
    AT(dvz_drp2_stream_create_texture(stream, &msaa_desc));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 5, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 6, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 11, 10, 4, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_color_attachment_resolve(
        stream, 0, 5, VK_RESOLVE_MODE_AVERAGE_BIT));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 3));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 5, 6, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 6, 0, 4, downloaded));
    AT(downloaded[0] == 0);
    AT(downloaded[1] == 0);
    AT(downloaded[2] == 255);
    AT(downloaded[3] == 255);

    dvz_drp2_stream_destroy(stream);
    return 0;
}


/**
 * Execute a rendered rg32uint query-style payload and verify its 8-byte readback.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_draws_rg32uint_readback(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out uvec2 query;"
        "void main(){query=uvec2(0x11223344u,0x55667788u);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_pipeline_set_color_target(stream, 0, DVZ_FORMAT_R32G32_UINT));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 4, 1, 1, DVZ_FORMAT_R32G32_UINT,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 5, 8, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 11, 10, 4, 0, 0, 0, 0));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 3));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 4, 5, 0, 1, 1, 8, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit_readback(stream, 12, 13, 5, 0, 8));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint32_t downloaded[2] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 5, 0, sizeof(downloaded), downloaded));
    AT(downloaded[0] == 0x11223344u);
    AT(downloaded[1] == 0x55667788u);

    dvz_drp2_stream_destroy(stream);
    return 0;
}


int test_drp2_runtime_vklite_draws_multi_color_render_pass(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 c0;layout(location=1)out vec4 c1;"
        "void main(){c0=vec4(1,0,0,1);c1=vec4(0,1,0,1);}"));
    AT(drp2_test_create_render_pipeline(stream, 3, 1, 2, 0));
    AT(dvz_drp2_stream_pipeline_set_color_target(stream, 1, DVZ_FORMAT_R8G8B8A8_UNORM));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 4, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 5, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 6, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_create_buffer(
        stream, 7, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 11, 10, 4, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_add_color_attachment(
        stream, 5, 0, 0, 0, 1, true));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 3));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 4, 6, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 5, 7, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t red[4] = {0};
    uint8_t green[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 6, 0, 4, red));
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 7, 0, 4, green));
    AT(red[0] == 255);
    AT(red[1] == 0);
    AT(green[0] == 0);
    AT(green[1] == 255);

    dvz_drp2_stream_destroy(stream);
    return 0;
}



/**
 * Execute WBOIT-shaped RGBA16F/R16F accumulation and resolve passes through vklite.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_draws_wboit_format_passes(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    if (!drp2_test_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return 0;
    }

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceFeatures features10 = {0};
    features10.independentBlend = true;
    dvz_gpu_ctx_config_features10(&gpu_cfg, &features10);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        log_warn("DRP2 WBOIT format pass test skipped because GPU context creation failed");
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

    AT(dvz_drp2_stream_create_sampler(stream, 2));

    DvzDrp2BindGroupLayoutEntry layout_entries[3] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 2,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_layout_entries(stream, 3, 3, layout_entries));

    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 10, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 11, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 accum;"
        "layout(location=1)out float reveal;"
        "void main(){accum=vec4(1,0,0,1);reveal=1;}"));
    AT(drp2_test_create_render_pipeline(stream, 12, 10, 11, 0));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 0, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_color_target(stream, 1, DVZ_FORMAT_R16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_color_blend(
        stream, 0, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_OP_ADD,
        DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_OP_ADD,
        DVZ_MASK_COLOR_R | DVZ_MASK_COLOR_G | DVZ_MASK_COLOR_B |
            DVZ_MASK_COLOR_A));
    AT(dvz_drp2_stream_pipeline_set_color_blend(
        stream, 1, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_OP_ADD,
        DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_FACTOR_ONE, DVZ_BLEND_OP_ADD, DVZ_MASK_COLOR_R));

    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 20, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 21, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture2D accum_tex;"
        "layout(set=0,binding=1)uniform texture2D reveal_tex;"
        "layout(set=0,binding=2)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){vec4 a=texelFetch(sampler2D(accum_tex,samp),ivec2(0),0);"
        "float r=texelFetch(sampler2D(reveal_tex,samp),ivec2(0),0).r;"
        "color=vec4(a.r,r,0,1);}"));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(
        stream, 22, 20, 21, 0, 3));

    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 30, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 31, 2, 2, DVZ_FORMAT_R16_SFLOAT,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 32, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 33, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));

    DvzDrp2BindGroupEntry bind_entries[3] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 30,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 31,
        },
        {
            .binding = 2,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = 2,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_entries(stream, 34, 3, 3, bind_entries));

    AT(dvz_drp2_stream_begin_command_encoder(stream, 40));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 41, 40, 30, 0, 0, 0, 0));
    AT(dvz_drp2_stream_begin_render_pass_add_color_attachment(
        stream, 31, 0, 0, 0, 0, true));
    AT(dvz_drp2_stream_set_pipeline(stream, 41, 12));
    AT(dvz_drp2_stream_draw(stream, 41, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 41));

    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 42, 40, 32, 0, 0, 0, 1));
    AT(dvz_drp2_stream_set_pipeline(stream, 42, 22));
    AT(dvz_drp2_stream_set_bind_group(stream, 42, 0, 34));
    AT(dvz_drp2_stream_draw(stream, 42, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 42));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 40, 32, 33, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 40, 43));
    AT(dvz_drp2_stream_queue_submit(stream, 43, 44));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t resolved[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 33, 0, 4, resolved));
    AT(resolved[0] == 255);
    AT(resolved[1] == 255);
    AT(resolved[2] == 0);
    AT(resolved[3] == 255);

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Execute a depth-peeling-shaped ping/pong multi-pass stream through vklite.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_draws_depth_peeling_shape(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    if (!drp2_test_vklite_runtime_available())
    {
        tst_skip(suite, "Vulkan instance creation failed");
        return 0;
    }

    DvzGpuCtxConfig gpu_cfg = dvz_testing_gpu_ctx_config(suite);
    VkPhysicalDeviceFeatures features10 = {0};
    features10.independentBlend = true;
    dvz_gpu_ctx_config_features10(&gpu_cfg, &features10);
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        log_warn("DRP2 depth peeling shape test skipped because GPU context creation failed");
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

    AT(dvz_drp2_stream_create_sampler(stream, 2));

    DvzDrp2BindGroupLayoutEntry sampled_entries[4] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 2,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 3,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_layout_entries(stream, 3, 4, sampled_entries));

    const char* fullscreen_vs =
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}";
    AT(dvz_drp2_stream_create_shader_module_format(stream, 10, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 11, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;"
        "void main(){color=vec4(0.05,0.05,0.05,1.0);}"));
    AT(drp2_test_create_render_pipeline(stream, 12, 10, 11, 0));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, true, DVZ_COMPARE_OP_LESS_OR_EQUAL));

    AT(dvz_drp2_stream_create_shader_module_format(stream, 20, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 21, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 front_accum;"
        "layout(location=1)out vec4 back_accum;layout(location=2)out vec4 depth_pair;"
        "void main(){front_accum=vec4(0.25,0,0,1);back_accum=vec4(0,0.25,0,1);"
        "depth_pair=vec4(gl_FragCoord.z,1.0-gl_FragCoord.z,0,1);}"));
    AT(drp2_test_create_render_pipeline(stream, 22, 20, 21, 0));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 0, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 1, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, false, DVZ_COMPARE_OP_LESS_OR_EQUAL));
    AT(dvz_drp2_stream_pipeline_set_raster_state(
        stream, DVZ_CULL_MODE_BACK, DVZ_FRONT_FACE_COUNTER_CLOCKWISE));

    AT(dvz_drp2_stream_create_shader_module_format(stream, 30, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 31, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture2D prev_front;"
        "layout(set=0,binding=1)uniform texture2D prev_back;"
        "layout(set=0,binding=2)uniform texture2D prev_depth;"
        "layout(set=0,binding=3)uniform sampler samp;"
        "layout(location=0)out vec4 front_accum;layout(location=1)out vec4 back_accum;"
        "layout(location=2)out vec4 depth_pair;"
        "void main(){ivec2 uv=ivec2(gl_FragCoord.xy);"
        "vec4 f=texelFetch(sampler2D(prev_front,samp),uv,0);"
        "vec4 b=texelFetch(sampler2D(prev_back,samp),uv,0);"
        "vec4 d=texelFetch(sampler2D(prev_depth,samp),uv,0);"
        "front_accum=f+vec4(0.25,0,0,0);back_accum=b+vec4(0,0.25,0,0);"
        "depth_pair=d+vec4(0.05,0.05,0,0);}"));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(
        stream, 32, 30, 31, 0, 3));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 0, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 1, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_color_target(
        stream, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, false, DVZ_COMPARE_OP_LESS_OR_EQUAL));
    AT(dvz_drp2_stream_pipeline_set_raster_state(
        stream, DVZ_CULL_MODE_FRONT, DVZ_FRONT_FACE_COUNTER_CLOCKWISE));

    AT(dvz_drp2_stream_create_shader_module_format(stream, 40, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 41, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture2D front_accum;"
        "layout(set=0,binding=1)uniform texture2D back_accum;"
        "layout(set=0,binding=2)uniform texture2D depth_pair;"
        "layout(set=0,binding=3)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){ivec2 uv=ivec2(gl_FragCoord.xy);"
        "vec4 f=texelFetch(sampler2D(front_accum,samp),uv,0);"
        "vec4 b=texelFetch(sampler2D(back_accum,samp),uv,0);"
        "vec4 d=texelFetch(sampler2D(depth_pair,samp),uv,0);"
        "color=vec4(f.r,b.g,d.r,1.0);}"));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(
        stream, 42, 40, 41, 0, 3));

    uint32_t sampled_attachment =
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING;
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 50, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 51, 2, 2, DVZ_FORMAT_D32_SFLOAT, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 52, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT, sampled_attachment));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 53, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT, sampled_attachment));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 54, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT, sampled_attachment));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 55, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT, sampled_attachment));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 56, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT, sampled_attachment));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 57, 2, 2, DVZ_FORMAT_R16G16B16A16_SFLOAT, sampled_attachment));
    AT(dvz_drp2_stream_create_buffer(
        stream, 70, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));

    DvzDrp2BindGroupEntry peel_entries[4] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 52,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 53,
        },
        {
            .binding = 2,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 54,
        },
        {
            .binding = 3,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = 2,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_entries(stream, 60, 3, 4, peel_entries));

    DvzDrp2BindGroupEntry composite_entries[4] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 55,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 56,
        },
        {
            .binding = 2,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 57,
        },
        {
            .binding = 3,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = 2,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_entries(stream, 61, 3, 4, composite_entries));

    AT(dvz_drp2_stream_begin_command_encoder(stream, 80));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 81, 80, 50, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 51, 1.0f));
    AT(dvz_drp2_stream_set_pipeline(stream, 81, 12));
    AT(dvz_drp2_stream_draw(stream, 81, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 81));

    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 82, 80, 52, 0, 0, 0, 0));
    AT(dvz_drp2_stream_begin_render_pass_add_color_attachment(stream, 53, 0, 0, 0, 0, true));
    AT(dvz_drp2_stream_begin_render_pass_add_color_attachment(stream, 54, 0, 0, 0, 0, true));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 51, 1.0f));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_ops(
        stream, DVZ_DRP2_ATTACHMENT_LOAD_LOAD, DVZ_DRP2_ATTACHMENT_STORE_DONT_CARE));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_access(
        stream, DVZ_DRP2_ATTACHMENT_ACCESS_READ));
    AT(dvz_drp2_stream_set_pipeline(stream, 82, 22));
    AT(dvz_drp2_stream_draw(stream, 82, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 82));

    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 83, 80, 55, 0, 0, 0, 0));
    AT(dvz_drp2_stream_begin_render_pass_add_color_attachment(stream, 56, 0, 0, 0, 0, true));
    AT(dvz_drp2_stream_begin_render_pass_add_color_attachment(stream, 57, 0, 0, 0, 0, true));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 51, 1.0f));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_ops(
        stream, DVZ_DRP2_ATTACHMENT_LOAD_LOAD, DVZ_DRP2_ATTACHMENT_STORE_DONT_CARE));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_access(
        stream, DVZ_DRP2_ATTACHMENT_ACCESS_READ));
    AT(dvz_drp2_stream_set_pipeline(stream, 83, 32));
    AT(dvz_drp2_stream_set_bind_group(stream, 83, 0, 60));
    AT(dvz_drp2_stream_draw(stream, 83, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 83));

    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 84, 80, 50, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_color_attachment_ops(
        stream, 0, DVZ_DRP2_ATTACHMENT_LOAD_LOAD, DVZ_DRP2_ATTACHMENT_STORE_STORE));
    AT(dvz_drp2_stream_set_pipeline(stream, 84, 42));
    AT(dvz_drp2_stream_set_bind_group(stream, 84, 0, 61));
    AT(dvz_drp2_stream_draw(stream, 84, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 84));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 80, 50, 70, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 80, 85));
    AT(dvz_drp2_stream_queue_submit(stream, 85, 86));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t resolved[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 70, 0, 4, resolved));
    AT(resolved[0] > 0);
    AT(resolved[1] > 0);
    AT(resolved[2] > 0);
    AT(resolved[3] == 255);

    Drp2VkliteObject* resolved_target = _vklite_find(runtime->vklite_state, 50);
    Drp2VkliteObject* opaque_depth = _vklite_find(runtime->vklite_state, 51);
    Drp2VkliteObject* front_ping = _vklite_find(runtime->vklite_state, 52);
    Drp2VkliteObject* back_ping = _vklite_find(runtime->vklite_state, 53);
    Drp2VkliteObject* depth_ping = _vklite_find(runtime->vklite_state, 54);
    Drp2VkliteObject* front_pong = _vklite_find(runtime->vklite_state, 55);
    Drp2VkliteObject* back_pong = _vklite_find(runtime->vklite_state, 56);
    Drp2VkliteObject* depth_pong = _vklite_find(runtime->vklite_state, 57);
    ANN(resolved_target);
    ANN(opaque_depth);
    ANN(front_ping);
    ANN(back_ping);
    ANN(depth_ping);
    ANN(front_pong);
    ANN(back_pong);
    ANN(depth_pong);
    AT(resolved_target->texture_access == DRP2_TEXTURE_ACCESS_TRANSFER_READ);
    AT(resolved_target->image_layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    AT(opaque_depth->texture_access == DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT_READ);
    AT(opaque_depth->image_layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL);
    AT(front_ping->texture_access == DRP2_TEXTURE_ACCESS_SAMPLED_READ);
    AT(back_ping->texture_access == DRP2_TEXTURE_ACCESS_SAMPLED_READ);
    AT(depth_ping->texture_access == DRP2_TEXTURE_ACCESS_SAMPLED_READ);
    AT(front_pong->texture_access == DRP2_TEXTURE_ACCESS_SAMPLED_READ);
    AT(back_pong->texture_access == DRP2_TEXTURE_ACCESS_SAMPLED_READ);
    AT(depth_pong->texture_access == DRP2_TEXTURE_ACCESS_SAMPLED_READ);

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}



/**
 * Execute a pass that samples a named depth texture while attaching it read-only after object-table
 * growth.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_samples_read_only_active_depth(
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
    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.dynamicRendering = true;
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&gpu_cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&gpu_cfg);
    if (ctx == NULL)
    {
        log_warn("DRP2 active depth sampling test skipped because GPU context creation failed");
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

    const char* fullscreen_vs =
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0.25,1);}";
    AT(dvz_drp2_stream_create_shader_module_format(stream, 10, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 11, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;"
        "void main(){color=vec4(1,0,0,1);}"));
    AT(drp2_test_create_render_pipeline(stream, 12, 10, 11, 0));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, true, DVZ_COMPARE_OP_LESS_OR_EQUAL));

    AT(dvz_drp2_stream_create_shader_module_format(stream, 20, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 21, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture2D depth_tex;"
        "layout(set=0,binding=1)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){float d=texelFetch(sampler2D(depth_tex,samp),ivec2(0),0).r;"
        "color=vec4(d,d,d,1);}"));

    DvzDrp2BindGroupLayoutEntry layout_entries[2] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_layout_entries(stream, 30, 2, layout_entries));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(
        stream, 22, 20, 21, 0, 30));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, false, DVZ_COMPARE_OP_ALWAYS));

    AT(dvz_drp2_stream_create_sampler(stream, 31));
    uint32_t depth_usage =
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING;
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 50, 2, 2, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 51, 2, 2, DVZ_FORMAT_D32_SFLOAT, depth_usage));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 52, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 60, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));

    DvzDrp2BindGroupEntry bind_entries[2] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 51,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = 31,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_entries(stream, 32, 30, 2, bind_entries));

    /* Fill the initial 64-slot table so the first render pass grows it after resolving depth. */
    for (uint64_t id = 100; id < 151; id++)
    {
        AT(dvz_drp2_stream_create_sampler(stream, id));
    }

    AT(dvz_drp2_stream_begin_command_encoder(stream, 70));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 71, 70, 50, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 51, 1.0f));
    AT(dvz_drp2_stream_set_pipeline(stream, 71, 12));
    AT(dvz_drp2_stream_draw(stream, 71, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 71));

    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 72, 70, 52, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 51, 1.0f));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_ops(
        stream, DVZ_DRP2_ATTACHMENT_LOAD_LOAD, DVZ_DRP2_ATTACHMENT_STORE_DONT_CARE));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_access(
        stream, DVZ_DRP2_ATTACHMENT_ACCESS_READ));
    AT(dvz_drp2_stream_set_pipeline(stream, 72, 22));
    AT(dvz_drp2_stream_set_bind_group(stream, 72, 0, 32));
    AT(dvz_drp2_stream_draw(stream, 72, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 72));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 70, 52, 60, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 70, 73));
    AT(dvz_drp2_stream_queue_submit(stream, 73, 74));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(runtime->vklite_state->capacity > DVZ_DRP2_RUNTIME_INITIAL_OBJECT_CAPACITY);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t resolved[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 60, 0, 4, resolved));
    AT(resolved[0] > 0);
    AT(resolved[3] == 255);

    Drp2VkliteObject* depth = _vklite_find(runtime->vklite_state, 51);
    ANN(depth);
    AT(depth->texture_access == DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT_READ);
    AT(depth->image_layout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL);

    dvz_drp2_stream_destroy(stream);
    dvz_drp2_runtime_destroy(runtime);
    dvz_gpu_ctx_destroy(ctx);
    return 0;
}


/**
 * Ensure unused bind groups do not transition textures for unrelated render passes.
 *
 * @param suite the active test suite
 * @param item the active test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_ignores_unused_render_pass_bind_groups(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));

    const char* fullscreen_vs =
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0.25,1);}";
    AT(dvz_drp2_stream_create_shader_module_format(stream, 10, "VERTEX", "glsl", fullscreen_vs));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 11, "FRAGMENT", "glsl",
        "#version 450\nlayout(location=0)out vec4 color;"
        "void main(){color=vec4(1,0,0,1);}"));
    AT(drp2_test_create_render_pipeline(stream, 12, 10, 11, 0));
    AT(dvz_drp2_stream_pipeline_set_depth_state(stream, true, DVZ_COMPARE_OP_LESS_OR_EQUAL));
    AT(drp2_test_create_render_pipeline(stream, 13, 10, 11, 0));

    DvzDrp2BindGroupLayoutEntry layout_entries[2] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
            .access = DVZ_DRP2_BINDING_ACCESS_READ,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_layout_entries(stream, 30, 2, layout_entries));
    AT(dvz_drp2_stream_create_sampler(stream, 31));
    uint32_t depth_usage =
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING;
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 50, 2, 2, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_stream_create_texture_2d_format_usage(
        stream, 51, 2, 2, DVZ_FORMAT_D32_SFLOAT, depth_usage));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 52, 2, 2, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));

    DvzDrp2BindGroupEntry bind_entries[2] = {
        {
            .binding = 0,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLED_TEXTURE,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_TEXTURE,
            .resource_id = 51,
        },
        {
            .binding = 1,
            .binding_type = DVZ_DRP2_BINDING_TYPE_SAMPLER,
            .resource_kind = DVZ_DRP2_BINDING_RESOURCE_SAMPLER,
            .resource_id = 31,
        },
    };
    AT(dvz_drp2_stream_create_bind_group_entries(stream, 32, 30, 2, bind_entries));

    AT(dvz_drp2_stream_begin_command_encoder(stream, 70));
    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 71, 70, 50, 0, 0, 0, 1));
    AT(dvz_drp2_stream_begin_render_pass_set_depth_texture(stream, 51, 1.0f));
    AT(dvz_drp2_stream_set_pipeline(stream, 71, 12));
    AT(dvz_drp2_stream_draw(stream, 71, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 71));

    AT(dvz_drp2_stream_begin_render_pass_clear(stream, 72, 70, 52, 0, 0, 0, 1));
    AT(dvz_drp2_stream_set_pipeline(stream, 72, 13));
    AT(dvz_drp2_stream_draw(stream, 72, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 72));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 70, 73));
    AT(dvz_drp2_stream_queue_submit(stream, 73, 74));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    Drp2VkliteObject* depth = _vklite_find(runtime->vklite_state, 51);
    ANN(depth);
    AT(depth->texture_access == DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT);
    AT(depth->image_layout == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL);

    dvz_drp2_stream_destroy(stream);
    return 0;
}



int test_drp2_runtime_vklite_samples_then_copies_texture(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        stream, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture2D tex;"
        "layout(set=0,binding=1)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){color=texture(sampler2D(tex,samp),vec2(0.5));}"));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group_layout(stream, 3));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(stream, 4, 1, 2, 0, 3));
    AT(dvz_drp2_stream_create_sampler(stream, 5));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 6, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC |
            DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_write_texture_2d_base64(
        stream, 6, 0, 2, 2, 8, 2, "/wAA//8AAP//AAD//wAA/w=="));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group(stream, 7, 3, 6, 5));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 8, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        stream, 9, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(stream, 10));
    AT(dvz_drp2_stream_begin_render_pass(stream, 11, 10, 8));
    AT(dvz_drp2_stream_set_pipeline(stream, 11, 4));
    AT(dvz_drp2_stream_set_bind_group(stream, 11, 0, 7));
    AT(dvz_drp2_stream_draw(stream, 11, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(stream, 11));
    AT(dvz_drp2_stream_copy_texture_to_buffer(stream, 10, 6, 9, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(stream, 10, 12));
    AT(dvz_drp2_stream_queue_submit(stream, 12, 13));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 9, 0, 16, downloaded));
    for (uint32_t i = 0; i < 16; i += 4)
    {
        AT(downloaded[i + 0] == 255);
        AT(downloaded[i + 1] == 0);
        AT(downloaded[i + 2] == 0);
        AT(downloaded[i + 3] == 255);
    }

    dvz_drp2_stream_destroy(stream);
    return 0;
}



/**
 * Ensure texture recreation refreshes descriptors for existing dependent bind groups.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_refreshes_bind_group_after_texture_recreate(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    uint8_t red[16] = {0};
    for (uint32_t i = 0; i < sizeof(red); i += 4)
    {
        red[i + 0] = 255;
        red[i + 3] = 255;
    }

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 2, "FRAGMENT", "glsl",
        "#version 450\nlayout(set=0,binding=0)uniform texture2D tex;"
        "layout(set=0,binding=1)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){color=texture(sampler2D(tex,samp),vec2(0.5));}"));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group_layout(setup, 3));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(setup, 4, 1, 2, 0, 3));
    AT(dvz_drp2_stream_create_sampler(setup, 5));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        setup, 6, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_write_texture_2d_borrowed(setup, 6, 0, 2, 2, 8, 2, red));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group(setup, 7, 3, 6, 5));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        setup, 8, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_begin_command_encoder(setup, 9));
    AT(dvz_drp2_stream_begin_render_pass(setup, 10, 9, 8));
    AT(dvz_drp2_stream_set_pipeline(setup, 10, 4));
    AT(dvz_drp2_stream_set_bind_group(setup, 10, 0, 7));
    AT(dvz_drp2_stream_draw(setup, 10, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(setup, 10));
    AT(dvz_drp2_stream_finish_command_encoder(setup, 9, 11));
    AT(dvz_drp2_stream_queue_submit(setup, 11, 12));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);

    uint8_t green[64] = {0};
    for (uint32_t i = 0; i < sizeof(green); i += 4)
    {
        green[i + 1] = 255;
        green[i + 3] = 255;
    }

    DvzDrp2CommandStream* resized = dvz_drp2_stream();
    ANN(resized);
    AT(dvz_drp2_stream_create_texture_2d_usage(
        resized, 6, 4, 4,
        DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_write_texture_2d_borrowed(resized, 6, 0, 4, 4, 16, 4, green));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        resized, 18, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        resized, 19, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(resized, 20));
    AT(dvz_drp2_stream_begin_render_pass(resized, 21, 20, 18));
    AT(dvz_drp2_stream_set_pipeline(resized, 21, 4));
    AT(dvz_drp2_stream_set_bind_group(resized, 21, 0, 7));
    AT(dvz_drp2_stream_draw(resized, 21, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(resized, 21));
    AT(dvz_drp2_stream_copy_texture_to_buffer(resized, 20, 18, 19, 0, 2, 2, 8, 2));
    AT(dvz_drp2_stream_finish_command_encoder(resized, 20, 22));
    AT(dvz_drp2_stream_queue_submit(resized, 22, 23));

    result = dvz_drp2_runtime_execute(runtime, resized);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[16] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 19, 0, 16, downloaded));
    for (uint32_t i = 0; i < sizeof(downloaded); i += 4)
    {
        AT(downloaded[i + 0] == 0);
        AT(downloaded[i + 1] == 255);
        AT(downloaded[i + 2] == 0);
        AT(downloaded[i + 3] == 255);
    }

    dvz_drp2_stream_destroy(resized);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



/**
 * Ensure buffer and sampler recreation refresh descriptors for existing bind groups.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_refreshes_bind_group_after_buffer_sampler_recreate(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    DvzDrp2BindGroupLayoutEntry storage_layout = {
        .binding = 0,
        .binding_type = DVZ_DRP2_BINDING_TYPE_STORAGE_BUFFER,
        .visibility = DVZ_DRP2_SHADER_STAGE_FRAGMENT,
        .access = DVZ_DRP2_BINDING_ACCESS_READ,
    };
    DvzDrp2BindGroupEntry storage_entry = {
        .binding = 0,
        .binding_type = DVZ_DRP2_BINDING_TYPE_STORAGE_BUFFER,
        .resource_kind = DVZ_DRP2_BINDING_RESOURCE_BUFFER,
        .resource_id = 6,
        .offset = 0,
        .size = 16,
    };
    const uint64_t bind_group_layouts[3] = {3, 4, 10};

    float zero[4] = {0};
    uint8_t blue_texture[16] = {0};
    for (uint32_t i = 0; i < sizeof(blue_texture); i += 4)
    {
        blue_texture[i + 2] = 255;
        blue_texture[i + 3] = 255;
    }

    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 1, "VERTEX", "glsl",
        "#version 450\nvec2 p[3]=vec2[](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
        "void main(){gl_Position=vec4(p[gl_VertexIndex],0,1);}"));
    AT(dvz_drp2_stream_create_shader_module_format(
        setup, 2, "FRAGMENT", "glsl",
        "#version 450\n"
        "layout(set=0,binding=0)uniform Ubo{vec4 u_color;}ubo;"
        "layout(set=1,binding=0)readonly buffer Sbo{vec4 s_color;}sbo;"
        "layout(set=2,binding=0)uniform texture2D tex;"
        "layout(set=2,binding=1)uniform sampler samp;"
        "layout(location=0)out vec4 color;"
        "void main(){vec4 t=texture(sampler2D(tex,samp),vec2(0.5));"
        "color=vec4(ubo.u_color.r,sbo.s_color.g,t.b,1.0);}"));
    AT(dvz_drp2_stream_create_uniform_bind_group_layout(setup, 3));
    AT(dvz_drp2_stream_create_bind_group_layout_entries(setup, 4, 1, &storage_layout));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group_layout(setup, 10));
    AT(drp2_test_create_render_pipeline_with_bind_group_layout(setup, 11, 1, 2, 0, 3));
    AT(dvz_drp2_stream_pipeline_set_bind_group_layouts(setup, 3, bind_group_layouts));
    AT(dvz_drp2_stream_create_buffer(
        setup, 5, 16, DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_write_buffer_bytes(setup, 5, 0, sizeof(zero), zero));
    AT(dvz_drp2_stream_create_buffer(
        setup, 6, 16, DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_write_buffer_bytes(setup, 6, 0, sizeof(zero), zero));
    AT(dvz_drp2_stream_create_sampler(setup, 7));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        setup, 8, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_write_texture_2d_borrowed(setup, 8, 0, 2, 2, 8, 2, blue_texture));
    AT(dvz_drp2_stream_create_uniform_bind_group(setup, 12, 3, 5, 0, 16));
    AT(dvz_drp2_stream_create_bind_group_entries(setup, 13, 4, 1, &storage_entry));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group(setup, 14, 10, 8, 7));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        setup, 15, 2, 2, DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT));
    AT(dvz_drp2_stream_begin_command_encoder(setup, 16));
    AT(dvz_drp2_stream_begin_render_pass(setup, 17, 16, 15));
    AT(dvz_drp2_stream_set_pipeline(setup, 17, 11));
    AT(dvz_drp2_stream_set_bind_group(setup, 17, 0, 12));
    AT(dvz_drp2_stream_set_bind_group(setup, 17, 1, 13));
    AT(dvz_drp2_stream_set_bind_group(setup, 17, 2, 14));
    AT(dvz_drp2_stream_draw(setup, 17, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(setup, 17));
    AT(dvz_drp2_stream_finish_command_encoder(setup, 16, 18));
    AT(dvz_drp2_stream_queue_submit(setup, 18, 19));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);

    float red[4] = {1, 0, 0, 1};
    float green[4] = {0, 1, 0, 1};

    DvzDrp2CommandStream* recreated = dvz_drp2_stream();
    ANN(recreated);
    AT(dvz_drp2_stream_create_buffer(
        recreated, 5, 16, DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_write_buffer_bytes(recreated, 5, 0, sizeof(red), red));
    AT(dvz_drp2_stream_create_buffer(
        recreated, 6, 16, DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_write_buffer_bytes(recreated, 6, 0, sizeof(green), green));
    AT(dvz_drp2_stream_create_sampler(recreated, 7));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        recreated, 20, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_RENDER_ATTACHMENT | DVZ_DRP2_TEXTURE_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_buffer(
        recreated, 21, 4, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_begin_command_encoder(recreated, 30));
    AT(dvz_drp2_stream_begin_render_pass(recreated, 31, 30, 20));
    AT(dvz_drp2_stream_set_pipeline(recreated, 31, 11));
    AT(dvz_drp2_stream_set_bind_group(recreated, 31, 0, 12));
    AT(dvz_drp2_stream_set_bind_group(recreated, 31, 1, 13));
    AT(dvz_drp2_stream_set_bind_group(recreated, 31, 2, 14));
    AT(dvz_drp2_stream_draw(recreated, 31, 3, 1, 0, 0));
    AT(dvz_drp2_stream_end_render_pass(recreated, 31));
    AT(dvz_drp2_stream_copy_texture_to_buffer(recreated, 30, 20, 21, 0, 1, 1, 4, 1));
    AT(dvz_drp2_stream_finish_command_encoder(recreated, 30, 32));
    AT(dvz_drp2_stream_queue_submit(recreated, 32, 33));

    result = dvz_drp2_runtime_execute(runtime, recreated);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    uint8_t downloaded[4] = {0};
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 21, 0, sizeof(downloaded), downloaded));
    AT(downloaded[0] == 255);
    AT(downloaded[1] == 255);
    AT(downloaded[2] == 255);
    AT(downloaded[3] == 255);

    dvz_drp2_stream_destroy(recreated);
    dvz_drp2_stream_destroy(setup);
    return 0;
}



/**
 * Ensure descriptor refresh defers retired descriptors while a borrowed frame is active.
 *
 * @param suite test suite
 * @param item test item
 * @return 0 on success
 */
int test_drp2_runtime_vklite_refresh_defers_retired_descriptors(
    TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    uint8_t rgba[16] = {0};
    for (uint32_t i = 0; i < sizeof(rgba); i += 4)
    {
        rgba[i + 0] = 255;
        rgba[i + 3] = 255;
    }

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group_layout(stream, 3));
    AT(dvz_drp2_stream_create_sampler(stream, 5));
    AT(dvz_drp2_stream_create_texture_2d_usage(
        stream, 6, 2, 2,
        DVZ_DRP2_TEXTURE_USAGE_COPY_DST | DVZ_DRP2_TEXTURE_USAGE_TEXTURE_BINDING));
    AT(dvz_drp2_stream_write_texture_2d_borrowed(stream, 6, 0, 2, 2, 8, 2, rgba));
    AT(dvz_drp2_stream_create_texture_sampler_bind_group(stream, 7, 3, 6, 5));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(runtime->vklite_state != NULL);

    Drp2VkliteState* state = runtime->vklite_state;
    Drp2VkliteObject* bind_group = _vklite_find(state, 7);
    ANN(bind_group);
    AT(bind_group->descriptors != NULL);
    DvzDescriptors* previous = bind_group->descriptors;

    const uint64_t generation = ++runtime->frame_latest;
    result = _vklite_refresh_dependent_bind_groups(state, 6, 99);
    AT(result.ok);
    AT(bind_group->descriptors != NULL);
    AT(bind_group->descriptors != previous);
    AT(state->deferred_count == 1);
    AT(state->deferred[0].generation == generation);
    AT(state->deferred[0].object.descriptors == previous);

    _vklite_retire_generations(state, runtime->frame_latest);
    AT(state->deferred_count == 0);
    runtime->frame_frontier = runtime->frame_latest;

    DvzDrp2CommandStream* buffer_setup = dvz_drp2_stream();
    ANN(buffer_setup);
    AT(dvz_drp2_stream_create_buffer(
        buffer_setup, 8, 64,
        DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
    AT(dvz_drp2_stream_create_uniform_bind_group_layout(buffer_setup, 9));
    AT(dvz_drp2_stream_create_uniform_bind_group(buffer_setup, 10, 9, 8, 0, 64));
    AT(dvz_drp2_stream_create_buffer(buffer_setup, 11, 64, DVZ_DRP2_BUFFER_USAGE_COPY_DST));
    AT(dvz_drp2_stream_begin_command_encoder(buffer_setup, 12));
    AT(dvz_drp2_stream_copy_buffer_to_buffer(buffer_setup, 12, 8, 0, 11, 0, 16));
    AT(dvz_drp2_stream_finish_command_encoder(buffer_setup, 12, 13));
    AT(dvz_drp2_stream_queue_submit(buffer_setup, 13, 14));
    result = dvz_drp2_runtime_execute(runtime, buffer_setup);
    AT(result.ok);

    Drp2VkliteObject* old_buffer = _vklite_find(state, 8);
    Drp2VkliteObject* buffer_bind_group = _vklite_find(state, 10);
    ANN(old_buffer);
    ANN(buffer_bind_group);
    DvzBuffer* previous_buffer = old_buffer->buffer;
    DvzDescriptors* previous_buffer_descriptors = buffer_bind_group->descriptors;

    const uint64_t replacement_generation = ++runtime->frame_latest;
    runtime->frame_armed = true;
    DvzDrp2CommandStream* replacement = dvz_drp2_stream();
    ANN(replacement);
    AT(dvz_drp2_stream_create_buffer(
        replacement, 8, 128,
        DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
    result = dvz_drp2_runtime_execute(runtime, replacement);
    AT(result.ok);
    AT(state->active_borrowed_command_buffer == VK_NULL_HANDLE);
    AT(_vklite_retirement_generation(state) == replacement_generation);
    Drp2VkliteObject* new_buffer = _vklite_find(state, 8);
    ANN(new_buffer);
    AT(new_buffer->buffer != previous_buffer);
    AT(buffer_bind_group->descriptors != previous_buffer_descriptors);
    AT(state->deferred_count == 2);

    _vklite_retire_generations(state, runtime->frame_latest);
    AT(state->deferred_count == 0);
    state->active_borrowed_command_buffer = VK_NULL_HANDLE;
    runtime->frame_frontier = runtime->frame_latest;

    dvz_drp2_stream_destroy(replacement);
    dvz_drp2_stream_destroy(buffer_setup);
    dvz_drp2_stream_destroy(stream);
    return 0;
}
#endif



/*************************************************************************************************/
/*  Buffer placement probe                                                                       */
/*************************************************************************************************/

#if DVZ_DRP2_HAS_VKLITE

#define DRP2_PLACEMENT_PROBE_DEFAULT_ITEMS UINT64_C(100000)
#define DRP2_PLACEMENT_PROBE_MAX_ITEMS     UINT64_C(50000000)
#define DRP2_PLACEMENT_PROBE_SCHEMA        "datoviz.drp2.vklite.buffer_placement_probe/1"

typedef struct Drp2PlacementProbeBuffer
{
    uint64_t id;
    const char* label;
    const char* usage_source;
    uint32_t usage;
    uint64_t bytes_per_item;
    uint64_t fixed_size;
    bool write;
} Drp2PlacementProbeBuffer;

/* DRP2 usage flags match the scene emit sites named in usage_source. Per-item byte layouts are
 * representative sizes for each visual family, not extracted from the visual implementations. */
static const Drp2PlacementProbeBuffer DRP2_PLACEMENT_PROBE_BUFFERS[] = {
    {1, "point.position", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 12, 0, true},
    {2, "point.color", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 4, 0, true},
    {3, "point.size", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 4, 0, true},
    {4, "segment.endpoints", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 24, 0, true},
    {5, "segment.color", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 4, 0, true},
    {6, "path.position", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 12, 0, true},
    {7, "path.item_state", "visuals/item_state/core.c(STORAGE)+_scene_buffer_drp2_usage",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_STORAGE, 16, 0, true},
    {8, "mesh.position", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 12, 0, true},
    {9, "mesh.normal", "scene_emit/upload_support.c:_scene_buffer_drp2_usage(VERTEX)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_VERTEX, 12, 0, true},
    {10, "mesh.index", "scene_emit/upload_support.c(mesh index upload)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_INDEX, 12, 0, true},
    {11, "panel.uniform", "runtime/bind_groups.c(uniform block)",
     DVZ_DRP2_BUFFER_USAGE_UNIFORM | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE |
         DVZ_DRP2_BUFFER_USAGE_COPY_DST,
     0, 256, true},
    {12, "compute.output", "runtime/upload.c(compute output)",
     DVZ_DRP2_BUFFER_USAGE_STORAGE | DVZ_DRP2_BUFFER_USAGE_VERTEX, 12, 0, false},
    {13, "render.readback", "runtime/render_pass.c(readback)",
     DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ, 0, 256 * 256 * 4, false},
};

#define DRP2_PLACEMENT_PROBE_COUNT                                                                \
    (sizeof(DRP2_PLACEMENT_PROBE_BUFFERS) / sizeof(DRP2_PLACEMENT_PROBE_BUFFERS[0]))



/**
 * Return the probe item count from DVZ_DRP2_PLACEMENT_PROBE_ITEMS, clamped to a safe range.
 *
 * @return the number of logical items per item-sized buffer
 */
static uint64_t _drp2_placement_probe_items(void)
{
    const char* env = getenv("DVZ_DRP2_PLACEMENT_PROBE_ITEMS");
    if (env == NULL || env[0] == '\0')
        return DRP2_PLACEMENT_PROBE_DEFAULT_ITEMS;
    unsigned long long value = strtoull(env, NULL, 10);
    if (value == 0)
        return DRP2_PLACEMENT_PROBE_DEFAULT_ITEMS;
    return value > DRP2_PLACEMENT_PROBE_MAX_ITEMS ? DRP2_PLACEMENT_PROBE_MAX_ITEMS
                                                  : (uint64_t)value;
}



/**
 * Return the byte size of one probe buffer.
 *
 * @param probe probe buffer description
 * @param items logical item count
 * @return requested buffer size in bytes
 */
static uint64_t _drp2_placement_probe_size(const Drp2PlacementProbeBuffer* probe, uint64_t items)
{
    ANN(probe);
    return probe->fixed_size != 0 ? probe->fixed_size : probe->bytes_per_item * items;
}



/**
 * Write a string as a JSON string literal.
 *
 * @param out output file
 * @param value NUL-terminated string, or NULL for an empty string
 */
static void _drp2_placement_json_string(FILE* out, const char* value)
{
    ANN(out);
    fputc('"', out);
    for (const char* c = value != NULL ? value : ""; *c != '\0'; c++)
    {
        const unsigned char ch = (unsigned char)*c;
        if (ch == '"' || ch == '\\')
            dvz_fprintf(out, "\\%c", ch);
        else if (ch < 0x20)
            dvz_fprintf(out, "\\u%04x", ch);
        else
            fputc(ch, out);
    }
    fputc('"', out);
}



/**
 * Write a JSON array naming the set bits of a flag mask.
 *
 * @param out output file
 * @param mask flag mask
 * @param bits flag bit values
 * @param names flag names, parallel to bits
 * @param count number of known flags
 */
static void _drp2_placement_json_flags(
    FILE* out, uint32_t mask, const uint32_t* bits, const char* const* names, uint32_t count)
{
    ANN(out);
    fputc('[', out);
    bool first = true;
    uint32_t known = 0;
    for (uint32_t i = 0; i < count; i++)
    {
        known |= bits[i];
        if ((mask & bits[i]) == 0)
            continue;
        dvz_fprintf(out, "%s\"%s\"", first ? "" : ",", names[i]);
        first = false;
    }
    if ((mask & ~known) != 0)
        dvz_fprintf(out, "%s\"0x%x\"", first ? "" : ",", mask & ~known);
    fputc(']', out);
}



/**
 * Write the names of Vulkan memory property flags.
 *
 * @param out output file
 * @param flags memory property flags
 */
static void _drp2_placement_json_memory_flags(FILE* out, VkMemoryPropertyFlags flags)
{
    static const uint32_t bits[] = {
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,       VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
        VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT,    VK_MEMORY_PROPERTY_PROTECTED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD, VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD,
    };
    static const char* const names[] = {
        "DEVICE_LOCAL",     "HOST_VISIBLE", "HOST_COHERENT",       "HOST_CACHED",
        "LAZILY_ALLOCATED", "PROTECTED",    "DEVICE_COHERENT_AMD", "DEVICE_UNCACHED_AMD",
    };
    _drp2_placement_json_flags(out, (uint32_t)flags, bits, names, 8);
}



/**
 * Write the names of DRP2 buffer usage flags.
 *
 * @param out output file
 * @param usage DRP2 buffer usage flags
 */
static void _drp2_placement_json_drp2_usage(FILE* out, uint32_t usage)
{
    static const uint32_t bits[] = {
        DVZ_DRP2_BUFFER_USAGE_COPY_SRC, DVZ_DRP2_BUFFER_USAGE_COPY_DST,
        DVZ_DRP2_BUFFER_USAGE_MAP_READ, DVZ_DRP2_BUFFER_USAGE_MAP_WRITE,
        DVZ_DRP2_BUFFER_USAGE_VERTEX,   DVZ_DRP2_BUFFER_USAGE_INDEX,
        DVZ_DRP2_BUFFER_USAGE_UNIFORM,  DVZ_DRP2_BUFFER_USAGE_STORAGE,
    };
    static const char* const names[] = {
        "COPY_SRC", "COPY_DST", "MAP_READ", "MAP_WRITE", "VERTEX", "INDEX", "UNIFORM", "STORAGE",
    };
    _drp2_placement_json_flags(out, usage, bits, names, 8);
}



/**
 * Write the names of Datoviz allocation flags.
 *
 * @param out output file
 * @param flags Datoviz allocation flags
 */
static void _drp2_placement_json_alloc_flags(FILE* out, DvzAllocationFlags flags)
{
    static const uint32_t bits[] = {
        DVZ_ALLOC_DEDICATED_MEMORY,
        DVZ_ALLOC_MAPPED,
        DVZ_ALLOC_HOST_ACCESS_SEQUENTIAL_WRITE,
        DVZ_ALLOC_HOST_ACCESS_RANDOM,
        DVZ_ALLOC_HOST_ACCESS_ALLOW_TRANSFER_INSTEAD,
    };
    static const char* const names[] = {
        "DEDICATED_MEMORY",
        "MAPPED",
        "HOST_ACCESS_SEQUENTIAL_WRITE",
        "HOST_ACCESS_RANDOM",
        "HOST_ACCESS_ALLOW_TRANSFER_INSTEAD",
    };
    _drp2_placement_json_flags(out, flags, bits, names, 5);
}



/**
 * Return the VMA memory usage name used by the allocator.
 *
 * @param usage VMA memory usage
 * @return a stable name
 */
static const char* _drp2_placement_vma_usage_name(VmaMemoryUsage usage)
{
    switch (usage)
    {
    case VMA_MEMORY_USAGE_UNKNOWN:
        return "UNKNOWN";
    case VMA_MEMORY_USAGE_AUTO:
        return "AUTO";
    case VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE:
        return "AUTO_PREFER_DEVICE";
    case VMA_MEMORY_USAGE_AUTO_PREFER_HOST:
        return "AUTO_PREFER_HOST";
    default:
        return "OTHER";
    }
}



/**
 * Check portable allocation invariants for one live buffer.
 *
 * @param vma allocator owning the buffer
 * @param mem physical-device memory properties
 * @param buffer live buffer wrapper
 * @param requested requested byte size
 * @param drp2_usage DRP2 usage flags, or zero for internal staging
 * @return whether the reported placement is self-consistent
 */
static bool _drp2_placement_allocation_valid(
    DvzVma* vma, const VkPhysicalDeviceMemoryProperties* mem, DvzBuffer* buffer,
    uint64_t requested, uint32_t drp2_usage)
{
    if (vma == NULL || mem == NULL || buffer == NULL || buffer->alloc == NULL)
        return false;
    const DvzAllocation* alloc = buffer->alloc;
    const uint32_t type = alloc->info.memoryType;
    if (type >= mem->memoryTypeCount)
        return false;
    if (alloc->memory_flags != mem->memoryTypes[type].propertyFlags)
        return false;
    if (mem->memoryTypes[type].heapIndex >= mem->memoryHeapCount)
        return false;
    if (alloc->info.size < requested)
        return false;
    // Explicit map access is an existing contract; placement of other buffers is not fixed yet.
    const uint32_t map = DVZ_DRP2_BUFFER_USAGE_MAP_READ | DVZ_DRP2_BUFFER_USAGE_MAP_WRITE;
    if ((drp2_usage & map) != 0 &&
        (alloc->memory_flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0)
        return false;
    return true;
}



/**
 * Write the actual allocation properties of one buffer as JSON object members.
 *
 * @param out output file
 * @param vma allocator owning the buffer
 * @param mem physical-device memory properties
 * @param buffer live buffer wrapper
 */
static void _drp2_placement_json_allocation(
    FILE* out, DvzVma* vma, const VkPhysicalDeviceMemoryProperties* mem, DvzBuffer* buffer)
{
    ANN(out);
    ANN(vma);
    ANN(mem);
    ANN(buffer);
    ANN(buffer->alloc);
    const DvzAllocation* alloc = buffer->alloc;
    VmaAllocationInfo2 info2 = {0};
    vmaGetAllocationInfo2(vma->vma, alloc->alloc, &info2);
    const uint32_t type = alloc->info.memoryType;
    const uint32_t heap = type < mem->memoryTypeCount ? mem->memoryTypes[type].heapIndex : 0;

    dvz_fprintf(out, "\"vk_usage\":%u,", (uint32_t)buffer->req_usage);
    dvz_fprintf(out, "\"alloc_flags\":");
    _drp2_placement_json_alloc_flags(out, buffer->req_alloc_flags);
    dvz_fprintf(out, ",\"vma_usage\":\"%s\",", _drp2_placement_vma_usage_name(alloc->usage));
    dvz_fprintf(
        out, "\"allocation_size\":%llu,\"allocation_offset\":%llu,",
        (unsigned long long)alloc->info.size, (unsigned long long)alloc->info.offset);
    dvz_fprintf(
        out, "\"dedicated\":%s,\"block_size\":%llu,", info2.dedicatedMemory ? "true" : "false",
        (unsigned long long)info2.blockSize);
    dvz_fprintf(
        out, "\"persistently_mapped\":%s,\"memory_type\":%u,\"memory_property_flags\":%u,",
        alloc->info.pMappedData != NULL ? "true" : "false", type, (uint32_t)alloc->memory_flags);
    dvz_fprintf(out, "\"memory_properties\":");
    _drp2_placement_json_memory_flags(out, alloc->memory_flags);
    dvz_fprintf(
        out, ",\"heap\":%u,\"heap_flags\":%u,\"heap_device_local\":%s", heap,
        (uint32_t)mem->memoryHeaps[heap].flags,
        (mem->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 ? "true" : "false");
}



/**
 * Return whether the physical device advertises one device extension.
 *
 * @param physical_device physical device
 * @param name extension name
 * @return whether the extension is supported
 */
static bool _drp2_placement_device_supports(VkPhysicalDevice physical_device, const char* name)
{
    uint32_t count = 0;
    if (vkEnumerateDeviceExtensionProperties(physical_device, NULL, &count, NULL) != VK_SUCCESS ||
        count == 0)
        return false;
    VkExtensionProperties* props =
        (VkExtensionProperties*)dvz_calloc(count, sizeof(VkExtensionProperties));
    if (props == NULL)
        return false;
    bool found = false;
    if (vkEnumerateDeviceExtensionProperties(physical_device, NULL, &count, props) == VK_SUCCESS)
    {
        for (uint32_t i = 0; i < count && !found; i++)
            found = strcmp(props[i].extensionName, name) == 0;
    }
    dvz_free(props);
    return found;
}



/**
 * Write device identity, memory types, heaps and budgets as JSON object members.
 *
 * @param out output file
 * @param device logical device
 * @param mem physical-device memory properties
 * @param before heap budgets before the probe allocations
 * @param after heap budgets while the probe allocations are live
 */
static void _drp2_placement_json_device(
    FILE* out, DvzDevice* device, const VkPhysicalDeviceMemoryProperties* mem,
    const VmaBudget* before, const VmaBudget* after)
{
    VkPhysicalDevice physical_device = dvz_device_physical_device(device);
    VkPhysicalDeviceProperties props = {0};
    vkGetPhysicalDeviceProperties(physical_device, &props);
    VkPhysicalDeviceDriverProperties driver = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES,
    };
    bool has_driver = false;
    if (props.apiVersion >= VK_API_VERSION_1_2 && vkGetPhysicalDeviceProperties2 != NULL)
    {
        VkPhysicalDeviceProperties2 props2 = {
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,
            .pNext = &driver,
        };
        vkGetPhysicalDeviceProperties2(physical_device, &props2);
        has_driver = true;
    }

    dvz_fprintf(out, "\"device\":{\"name\":");
    _drp2_placement_json_string(out, props.deviceName);
    dvz_fprintf(
        out,
        ",\"vendor_id\":%u,\"device_id\":%u,\"device_type\":%u,\"api_version\":\"%u.%u.%u\","
        "\"driver_version\":%u",
        props.vendorID, props.deviceID, (uint32_t)props.deviceType,
        VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
        VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion);
    if (has_driver)
    {
        dvz_fprintf(out, ",\"driver_id\":%u,\"driver_name\":", (uint32_t)driver.driverID);
        _drp2_placement_json_string(out, driver.driverName);
        dvz_fprintf(out, ",\"driver_info\":");
        _drp2_placement_json_string(out, driver.driverInfo);
    }
    dvz_fprintf(
        out, ",\"non_coherent_atom_size\":%llu},",
        (unsigned long long)props.limits.nonCoherentAtomSize);

    // The allocator always requests VMA budget queries. The budget structure is
    // physical-device-level functionality, so the driver reports it whenever the physical device
    // supports the extension, even if the logical device did not enable it.
    const bool budget_supported =
        _drp2_placement_device_supports(physical_device, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    const bool budget_enabled =
        dvz_device_has_extension(device, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    dvz_fprintf(
        out,
        "\"memory_budget\":{\"extension_supported\":%s,\"extension_enabled\":%s,"
        "\"source\":\"%s\"},",
        budget_supported ? "true" : "false", budget_enabled ? "true" : "false",
        budget_supported ? "VK_EXT_memory_budget" : "vma_estimate");

    dvz_fprintf(out, "\"memory_types\":[");
    for (uint32_t i = 0; i < mem->memoryTypeCount; i++)
    {
        dvz_fprintf(
            out,
            "%s{\"index\":%u,\"heap\":%u,\"property_flags\":%u,\"properties\":", i == 0 ? "" : ",",
            i, mem->memoryTypes[i].heapIndex, (uint32_t)mem->memoryTypes[i].propertyFlags);
        _drp2_placement_json_memory_flags(out, mem->memoryTypes[i].propertyFlags);
        fputc('}', out);
    }
    dvz_fprintf(out, "],\"memory_heaps\":[");
    for (uint32_t i = 0; i < mem->memoryHeapCount; i++)
    {
        dvz_fprintf(
            out,
            "%s{\"index\":%u,\"size\":%llu,\"flags\":%u,\"device_local\":%s,"
            "\"before\":{\"usage\":%llu,\"budget\":%llu,\"block_bytes\":%llu,"
            "\"allocation_bytes\":%llu},"
            "\"after\":{\"usage\":%llu,\"budget\":%llu,\"block_bytes\":%llu,"
            "\"allocation_bytes\":%llu}}",
            i == 0 ? "" : ",", i, (unsigned long long)mem->memoryHeaps[i].size,
            (uint32_t)mem->memoryHeaps[i].flags,
            (mem->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 ? "true" : "false",
            (unsigned long long)before[i].usage, (unsigned long long)before[i].budget,
            (unsigned long long)before[i].statistics.blockBytes,
            (unsigned long long)before[i].statistics.allocationBytes,
            (unsigned long long)after[i].usage, (unsigned long long)after[i].budget,
            (unsigned long long)after[i].statistics.blockBytes,
            (unsigned long long)after[i].statistics.allocationBytes);
    }
    dvz_fprintf(out, "],");
}



/**
 * Record VMA placement for modeled scene usages and in-frame staging.
 *
 * This probe models buffer usages; it does not lower or render a scene. It covers point,
 * segment, path and mesh data, uniforms, compute outputs and readback. It records the memory type,
 * heap, property flags and sizes chosen by the allocator. Assertions are limited to portable
 * invariants because buffer placement policy is not fixed yet. Set
 * DVZ_DRP2_PLACEMENT_PROBE_JSON to write a JSON report and DVZ_DRP2_PLACEMENT_PROBE_ITEMS to
 * change the item count.
 *
 * @param suite active test context
 * @param item active test descriptor
 * @return zero on success
 */
int test_drp2_runtime_vklite_probes_buffer_placement(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    DvzVma* vma = runtime->allocator;
    ANN(device);
    ANN(vma);
    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    ANN(queue);

    const VkPhysicalDeviceMemoryProperties* mem = NULL;
    vmaGetMemoryProperties(vma->vma, &mem);
    ANN(mem);

    // Preflight: keep all probe buffers, staging and CPU data well inside host-visible memory.
    const uint64_t items = _drp2_placement_probe_items();
    uint64_t total = 0;
    uint64_t largest = 0;
    for (uint32_t i = 0; i < DRP2_PLACEMENT_PROBE_COUNT; i++)
    {
        const uint64_t size = _drp2_placement_probe_size(&DRP2_PLACEMENT_PROBE_BUFFERS[i], items);
        total += size;
        largest = size > largest ? size : largest;
    }
    uint64_t host_heap = 0;
    for (uint32_t i = 0; i < mem->memoryTypeCount; i++)
    {
        if ((mem->memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0)
            continue;
        const uint64_t heap_size = mem->memoryHeaps[mem->memoryTypes[i].heapIndex].size;
        host_heap = heap_size > host_heap ? heap_size : host_heap;
    }
    if (host_heap == 0 || total + largest > host_heap / 4)
    {
        tst_skip(suite, "placement probe exceeds a quarter of the largest host-visible heap");
        return 0;
    }

    uint8_t* data = (uint8_t*)dvz_malloc(largest);
    ANN(data);
    for (uint64_t i = 0; i < largest; i++)
        data[i] = (uint8_t)(i * 31u + 7u);

    VmaBudget before[VK_MAX_MEMORY_HEAPS] = {0};
    VmaBudget after[VK_MAX_MEMORY_HEAPS] = {0};
    vmaGetHeapBudgets(vma->vma, before);

    // Out-of-frame creation and upload, as for retained scene data.
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    ANN(setup);
    AT(dvz_drp2_stream_hello_renderer(setup, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "test-renderer"));
    for (uint32_t i = 0; i < DRP2_PLACEMENT_PROBE_COUNT; i++)
    {
        const Drp2PlacementProbeBuffer* probe = &DRP2_PLACEMENT_PROBE_BUFFERS[i];
        const uint64_t size = _drp2_placement_probe_size(probe, items);
        AT(dvz_drp2_stream_create_buffer(setup, probe->id, size, probe->usage));
        if (probe->write)
            AT(dvz_drp2_stream_write_buffer_bytes(setup, probe->id, 0, size, data));
    }
    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, setup);
    AT(result.ok);
    vmaGetHeapBudgets(vma->vma, after);
    // The backend state exists once the runtime has executed its first stream.
    Drp2VkliteState* state = runtime->vklite_state;
    ANN(state);

    bool all_valid = true;
    for (uint32_t i = 0; i < DRP2_PLACEMENT_PROBE_COUNT; i++)
    {
        const Drp2PlacementProbeBuffer* probe = &DRP2_PLACEMENT_PROBE_BUFFERS[i];
        Drp2VkliteObject* object = _vklite_find(state, probe->id);
        const bool valid =
            object != NULL &&
            _drp2_placement_allocation_valid(
                vma, mem, object->buffer, _drp2_placement_probe_size(probe, items), probe->usage);
        if (!valid)
            log_error("placement probe buffer %s has inconsistent allocation data", probe->label);
        all_valid = all_valid && valid;
    }

    // In-frame upload of the largest point attribute, recorded into a borrowed command buffer.
    const Drp2PlacementProbeBuffer* frame_probe = &DRP2_PLACEMENT_PROBE_BUFFERS[0];
    const uint64_t frame_size = _drp2_placement_probe_size(frame_probe, items);
    DvzCommands* frame = _vklite_owned_commands_create(device);
    ANN(frame);
    AT(dvz_cmd_begin_result(frame) == 0);
    VkCommandBuffer frame_cb = dvz_commands_handle(frame);
    const uint32_t deferred_before = state->deferred_count;
    DvzStreamFrame borrowed = {.command_buffer = frame_cb, .command_buffer_recording = true};
    DvzDrp2FrameToken token = {0};
    AT(dvz_drp2_runtime_begin_frame_recording(runtime, &borrowed, &token));
    DvzDrp2CommandStream* in_frame = dvz_drp2_stream();
    ANN(in_frame);
    AT(dvz_drp2_stream_write_buffer_bytes(in_frame, frame_probe->id, 0, frame_size, data));
    DvzDrp2ValidationResult frame_result = dvz_drp2_runtime_execute(runtime, in_frame);
    AT(frame_result.ok);
    AT(state->active_borrowed_command_buffer == VK_NULL_HANDLE);
    const uint32_t deferred_after = state->deferred_count;
    for (uint32_t i = deferred_before; i < deferred_after; i++)
    {
        const bool valid = state->deferred[i].object.kind == DRP2_OBJECT_BUFFER &&
                           _drp2_placement_allocation_valid(
                               vma, mem, state->deferred[i].object.buffer, frame_size, 0);
        all_valid = all_valid && valid;
    }
    AT(all_valid);

    FILE* out = NULL;
    const char* json_path = getenv("DVZ_DRP2_PLACEMENT_PROBE_JSON");
    if (json_path != NULL && json_path[0] != '\0')
    {
        out = fopen(json_path, "w");
        if (out == NULL)
            log_error("cannot open placement probe output %s", json_path);
        AT(out != NULL);
    }
    if (out != NULL)
    {
        dvz_fprintf(
            out, "{\"schema\":\"%s\",\"items\":%llu,", DRP2_PLACEMENT_PROBE_SCHEMA,
            (unsigned long long)items);
        _drp2_placement_json_device(out, device, mem, before, after);
        dvz_fprintf(out, "\"buffers\":[");
        for (uint32_t i = 0; i < DRP2_PLACEMENT_PROBE_COUNT; i++)
        {
            const Drp2PlacementProbeBuffer* probe = &DRP2_PLACEMENT_PROBE_BUFFERS[i];
            Drp2VkliteObject* object = _vklite_find(state, probe->id);
            dvz_fprintf(out, "%s{\"label\":", i == 0 ? "" : ",");
            _drp2_placement_json_string(out, probe->label);
            dvz_fprintf(out, ",\"usage_source\":");
            _drp2_placement_json_string(out, probe->usage_source);
            dvz_fprintf(
                out, ",\"id\":%llu,\"drp2_usage\":%u,\"drp2_usage_names\":",
                (unsigned long long)probe->id, probe->usage);
            _drp2_placement_json_drp2_usage(out, probe->usage);
            dvz_fprintf(
                out, ",\"requested_size\":%llu,\"written_out_of_frame\":%s,",
                (unsigned long long)_drp2_placement_probe_size(probe, items),
                probe->write ? "true" : "false");
            if (object != NULL && object->buffer != NULL && object->buffer->alloc != NULL)
                _drp2_placement_json_allocation(out, vma, mem, object->buffer);
            else
                dvz_fprintf(out, "\"missing\":true");
            fputc('}', out);
        }
        dvz_fprintf(out, "],\"in_frame_write\":{\"label\":");
        _drp2_placement_json_string(out, frame_probe->label);
        dvz_fprintf(
            out, ",\"bytes\":%llu,\"recorded\":\"%s\",\"staging\":[",
            (unsigned long long)frame_size,
            deferred_after > deferred_before ? "staged_copy" : "inline_update");
        for (uint32_t i = deferred_before; i < deferred_after; i++)
        {
            dvz_fprintf(
                out, "%s{\"requested_size\":%llu,", i == deferred_before ? "" : ",",
                (unsigned long long)frame_size);
            _drp2_placement_json_allocation(out, vma, mem, state->deferred[i].object.buffer);
            fputc('}', out);
        }
        dvz_fprintf(out, "]}}\n");
        AT(ferror(out) == 0);
        AT(fclose(out) == 0);
    }

    // Complete the borrowed frame, then let the owner retire its staging.
    AT(dvz_cmd_end_result(frame) == 0);
    DvzFence* fence = dvz_fence_create_wrapper();
    ANN(fence);
    dvz_fence(device, false, fence);
    DvzSubmit* submit = dvz_submit_create_wrapper();
    ANN(submit);
    dvz_submit(submit);
    dvz_submit_command(submit, frame_cb);
    VkFence fence_handle = dvz_fence_handle(fence);
    AT(dvz_submit_send(submit, dvz_queue_handle(queue), fence_handle) == VK_SUCCESS);
    AT(vkWaitForFences(dvz_device_handle(device), 1, &fence_handle, VK_TRUE, UINT64_MAX) ==
       VK_SUCCESS);
    AT(dvz_drp2_runtime_frame_submitted(runtime, token));
    AT(dvz_drp2_runtime_frame_completed(runtime, token));
    AT(state->deferred_count == deferred_before);
    AT(_vklite_retirement_generation(state) == 0);

    DvzDrp2CommandStream* teardown = dvz_drp2_stream();
    ANN(teardown);
    for (uint32_t i = 0; i < DRP2_PLACEMENT_PROBE_COUNT; i++)
        AT(dvz_drp2_stream_destroy_buffer(teardown, DRP2_PLACEMENT_PROBE_BUFFERS[i].id));
    result = dvz_drp2_runtime_execute(runtime, teardown);
    AT(result.ok);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    dvz_fence_destroy(fence);
    dvz_fence_free(fence);
    dvz_submit_free(submit);
    _vklite_owned_commands_destroy(frame);
    dvz_drp2_stream_destroy(teardown);
    dvz_drp2_stream_destroy(in_frame);
    dvz_drp2_stream_destroy(setup);
    dvz_free(data);
    return 0;
}

#undef DRP2_PLACEMENT_PROBE_COUNT
#endif



/* ---- New regression tests ---- */

#if DVZ_DRP2_HAS_VKLITE
int test_drp2_write_buffer_bytes_large_payload_executes(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;

    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    ANN(ctx);

    /* 3000 floats = 12000 bytes — well above the old 4096-byte dvz_strdup cap. */
    const uint32_t N    = 3000;
    const uint64_t SIZE = N * sizeof(float);
    float* upload = (float*)dvz_malloc(SIZE);
    ANN(upload);
    for (uint32_t i = 0; i < N; i++)
        upload[i] = (float)i;

    DvzDrp2CommandStream* stream = dvz_drp2_stream();
    ANN(stream);
    AT(dvz_drp2_stream_hello_renderer(stream, "test-client"));
    AT(dvz_drp2_stream_renderer_hello_reply(stream, "test-renderer"));
    AT(dvz_drp2_stream_create_buffer(
        stream, 1, SIZE,
        DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_write_buffer_bytes(stream, 1, 0, SIZE, upload));

    DvzDrp2ValidationResult result = dvz_drp2_runtime_execute(runtime, stream);
    AT(result.ok);
    AT(result.code == DVZ_DRP2_VALIDATION_OK);
    AT(drp2_test_vklite_validation_clean(suite, ctx));

    float* downloaded = (float*)dvz_malloc(SIZE);
    ANN(downloaded);
    AT(_dvz_drp2_runtime_vklite_download_buffer(runtime, 1, 0, SIZE, downloaded));
    for (uint32_t i = 0; i < N; i++)
    {
        AT(downloaded[i] == upload[i]);
    }

    dvz_free(downloaded);
    dvz_free(upload);
    dvz_drp2_stream_destroy(stream);
    return 0;
}
#endif


#if DVZ_DRP2_HAS_VKLITE
/**
 * Preserve bytes and retired storage across overlapping borrowed recordings.
 */
int test_drp2_runtime_vklite_frame_ordering(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    (void)item;
    DvzGpuCtx* ctx = NULL;
    DvzDrp2Runtime* runtime = drp2_test_vklite_fixture_runtime(suite, &ctx);
    if (runtime == NULL)
        return 0;
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    DvzQueue* queue = dvz_device_queue(device, DVZ_QUEUE_MAIN);
    uint8_t before[16], after[16];
    dvz_memset(before, sizeof(before), 3, sizeof(before));
    dvz_memset(after, sizeof(after), 7, sizeof(after));
    DvzDrp2CommandStream* setup = dvz_drp2_stream();
    AT(dvz_drp2_stream_hello_renderer(setup, "client"));
    AT(dvz_drp2_stream_renderer_hello_reply(setup, "renderer"));
    AT(dvz_drp2_stream_create_buffer(
        setup, 1, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
    for (uint64_t id = 2; id <= 3; id++)
        AT(dvz_drp2_stream_create_buffer(
            setup, id, 16, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_MAP_READ));
    AT(dvz_drp2_stream_write_buffer_bytes(setup, 1, 0, 16, before));
    AT(dvz_drp2_runtime_execute(runtime, setup).ok);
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
        DvzDrp2CommandStream* stream = dvz_drp2_stream();
        if (i == 1)
            AT(dvz_drp2_stream_write_buffer_bytes(stream, 1, 0, 16, after));
        uint64_t encoder = 20 + i * 3;
        AT(dvz_drp2_stream_begin_command_encoder(stream, encoder));
        AT(dvz_drp2_stream_copy_buffer_to_buffer(stream, encoder, 1, 0, 2 + i, 0, 16));
        AT(dvz_drp2_stream_finish_command_encoder(stream, encoder, encoder + 1));
        AT(dvz_drp2_stream_queue_submit(stream, encoder + 1, encoder + 2));
        AT(dvz_drp2_runtime_execute(runtime, stream).ok);
        dvz_drp2_stream_destroy(stream);
        if (i == 1)
        {
            // Replacing storage must not invalidate either already-recorded copy.
            AT(dvz_drp2_runtime_begin_frame_recording(runtime, &frame, &tokens[i]));
            stream = dvz_drp2_stream();
            AT(dvz_drp2_stream_create_buffer(
                stream, 1, 32, DVZ_DRP2_BUFFER_USAGE_COPY_DST | DVZ_DRP2_BUFFER_USAGE_COPY_SRC));
            AT(dvz_drp2_runtime_execute(runtime, stream).ok);
            dvz_drp2_stream_destroy(stream);
            AT(runtime->vklite_state->deferred_count > 0);
        }
        AT(dvz_cmd_end_result(commands[i]) == 0);
        fences[i] = dvz_fence_create_wrapper();
        dvz_fence(device, false, fences[i]);
        dvz_submit(submit);
        dvz_submit_command(submit, dvz_commands_handle(commands[i]));
        AT(dvz_submit_send(submit, dvz_queue_handle(queue), dvz_fence_handle(fences[i])) ==
           VK_SUCCESS);
        AT(dvz_drp2_runtime_frame_submitted(runtime, tokens[i]));
    }
    uint8_t actual[16] = {0};
    AT_EXPECTED_ERROR_STRICT(suite, !dvz_drp2_runtime_download_buffer(runtime, 2, 0, 16, actual));
    VkFence fence = dvz_fence_handle(fences[1]);
    AT(vkWaitForFences(dvz_device_handle(device), 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
    const uint32_t retained = runtime->vklite_state->deferred_count;
    AT(dvz_drp2_runtime_frame_completed(runtime, tokens[1]));
    AT(runtime->vklite_state->deferred_count == retained);
    AT_EXPECTED_ERROR_STRICT(suite, !dvz_drp2_runtime_download_buffer(runtime, 3, 0, 16, actual));
    fence = dvz_fence_handle(fences[0]);
    AT(vkWaitForFences(dvz_device_handle(device), 1, &fence, VK_TRUE, UINT64_MAX) == VK_SUCCESS);
    AT(dvz_drp2_runtime_frame_completed(runtime, tokens[0]));
    AT(runtime->vklite_state->deferred_count == 0);
    AT(dvz_drp2_runtime_download_buffer(runtime, 2, 0, 16, actual));
    AT(memcmp(actual, before, sizeof(actual)) == 0);
    AT(dvz_drp2_runtime_download_buffer(runtime, 3, 0, 16, actual));
    AT(memcmp(actual, after, sizeof(actual)) == 0);
    AT(drp2_test_vklite_validation_clean(suite, ctx));
    for (uint32_t i = 0; i < 2; i++)
    {
        dvz_fence_destroy(fences[i]);
        dvz_fence_free(fences[i]);
        _vklite_owned_commands_destroy(commands[i]);
    }
    dvz_submit_free(submit);
    dvz_drp2_stream_destroy(setup);
    return 0;
}
#endif
