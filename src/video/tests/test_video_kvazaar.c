/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Kvazaar (CPU fallback) video tests                                                           */
/*************************************************************************************************/

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <volk.h>

#include "../../vk/_device.h"
#include "../../vk/_gpu.h"
#include "../encoder.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "datoviz/common/macros.h"
#include "datoviz_testing.h"
#include "test_video.h"
#include "test_video_common.h"
#include "testing.h"

#if !DVZ_HAS_KVZ
#error "test_video_kvazaar.c should only be compiled when DVZ_HAS_KVZ=ON"
#endif

/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define KVZ_TEST_VIDEO_WIDTH   958
#define KVZ_TEST_VIDEO_HEIGHT  540
#define KVZ_TEST_VIDEO_FPS     15
#define KVZ_TEST_VIDEO_SECONDS 2
#define NFRAMES                (KVZ_TEST_VIDEO_FPS * KVZ_TEST_VIDEO_SECONDS)



typedef struct
{
    VkInstance instance;
    VkPhysicalDevice phys;
    VkDevice device;
    uint32_t queue_family;
    VkQueue queue;
    VkCommandPool cmd_pool;
    VkCommandBuffer cmd;
    VkImage image;
    VkDeviceMemory memory;
    VkDeviceSize memory_size;
    VkImageLayout image_layout;
} KvzCpuCtx;

static bool kvz_cpu_pick_memory(
    VkPhysicalDevice phys, uint32_t type_bits, VkMemoryPropertyFlags flags, uint32_t* index)
{
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(phys, &props);
    for (uint32_t i = 0; i < props.memoryTypeCount; ++i)
    {
        if ((type_bits & (1u << i)) && (props.memoryTypes[i].propertyFlags & flags) == flags)
        {
            *index = i;
            return true;
        }
    }
    return false;
}

static void kvz_cpu_ctx_destroy(KvzCpuCtx* ctx)
{
    if (!ctx)
    {
        return;
    }
    if (ctx->device != VK_NULL_HANDLE)
    {
        vkDeviceWaitIdle(ctx->device);
    }
    if (ctx->memory != VK_NULL_HANDLE)
    {
        vkFreeMemory(ctx->device, ctx->memory, NULL);
        ctx->memory = VK_NULL_HANDLE;
    }
    if (ctx->image != VK_NULL_HANDLE)
    {
        vkDestroyImage(ctx->device, ctx->image, NULL);
        ctx->image = VK_NULL_HANDLE;
    }
    if (ctx->cmd_pool != VK_NULL_HANDLE)
    {
        if (ctx->cmd != VK_NULL_HANDLE)
        {
            vkFreeCommandBuffers(ctx->device, ctx->cmd_pool, 1, &ctx->cmd);
            ctx->cmd = VK_NULL_HANDLE;
        }
        vkDestroyCommandPool(ctx->device, ctx->cmd_pool, NULL);
        ctx->cmd_pool = VK_NULL_HANDLE;
    }
    if (ctx->device != VK_NULL_HANDLE)
    {
        vkDestroyDevice(ctx->device, NULL);
        ctx->device = VK_NULL_HANDLE;
    }
    if (ctx->instance != VK_NULL_HANDLE)
    {
        vkDestroyInstance(ctx->instance, NULL);
        ctx->instance = VK_NULL_HANDLE;
    }
    dvz_memset(ctx, sizeof(*ctx), 0, sizeof(*ctx));
}



/**
 * Record the Vulkan initialization stage that prevented the kvazaar fixture from running.
 *
 * @param failure_reason output failure reason
 * @param message stage-specific failure message
 * @return false
 */
static bool kvz_cpu_init_failed(const char** failure_reason, const char* message)
{
    ANN(failure_reason);
    ANN(message);
    *failure_reason = message;
    return false;
}



/**
 * Initialize the minimal Vulkan context used by the kvazaar CPU-readback test.
 *
 * @param ctx output Vulkan context
 * @param failure_reason output stage-specific failure reason
 * @return true on success
 */
static bool kvz_cpu_ctx_init(
    KvzCpuCtx* ctx, uint32_t gpu_index, const char** failure_reason)
{
    ANN(ctx);
    ANN(failure_reason);
    *failure_reason = "unknown Vulkan initialization failure";
    if (volkInitialize() != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "Vulkan loader initialization failed");
    }
    dvz_memset(ctx, sizeof(*ctx), 0, sizeof(*ctx));

    VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "kvazaar_cpu_test";
    app.apiVersion = VK_API_VERSION_1_2;

    VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
#if OS_MACOS
    const char* instance_extensions[] = {VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME};
    ici.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    ici.enabledExtensionCount = 1;
    ici.ppEnabledExtensionNames = instance_extensions;
#endif
    if (vkCreateInstance(&ici, NULL, &ctx->instance) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "Vulkan instance creation failed");
    }
    volkLoadInstance(ctx->instance);

    uint32_t gpu_count = 0;
    if (vkEnumeratePhysicalDevices(ctx->instance, &gpu_count, NULL) != VK_SUCCESS ||
        gpu_count == 0)
    {
        return kvz_cpu_init_failed(failure_reason, "no Vulkan physical device is available");
    }
    VkPhysicalDevice* devices = (VkPhysicalDevice*)dvz_calloc(gpu_count, sizeof(VkPhysicalDevice));
    if (!devices)
    {
        return kvz_cpu_init_failed(failure_reason, "physical-device allocation failed");
    }
    if (vkEnumeratePhysicalDevices(ctx->instance, &gpu_count, devices) != VK_SUCCESS ||
        gpu_count == 0)
    {
        dvz_free(devices);
        return kvz_cpu_init_failed(failure_reason, "physical-device enumeration failed");
    }
    if (gpu_index >= gpu_count)
    {
        dvz_free(devices);
        return kvz_cpu_init_failed(failure_reason, "selected Vulkan GPU is unavailable");
    }
    ctx->phys = devices[gpu_index];
    dvz_free(devices);

    uint32_t queue_family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx->phys, &queue_family_count, NULL);
    VkQueueFamilyProperties* queue_props =
        (VkQueueFamilyProperties*)dvz_calloc(queue_family_count, sizeof(VkQueueFamilyProperties));
    if (!queue_props)
    {
        return kvz_cpu_init_failed(failure_reason, "queue-family allocation failed");
    }
    vkGetPhysicalDeviceQueueFamilyProperties(ctx->phys, &queue_family_count, queue_props);
    ctx->queue_family = 0;
    bool queue_found = false;
    for (uint32_t i = 0; i < queue_family_count; ++i)
    {
        if (queue_props[i].queueCount > 0 && (queue_props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        {
            ctx->queue_family = i;
            queue_found = true;
            break;
        }
    }
    dvz_free(queue_props);
    if (!queue_found)
    {
        return kvz_cpu_init_failed(failure_reason, "no Vulkan graphics queue is available");
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueFamilyIndex = ctx->queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;

    VkDeviceCreateInfo device_info = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device_info.queueCreateInfoCount = 1;
    device_info.pQueueCreateInfos = &queue_info;
#if OS_MACOS
    const char* device_extensions[] = {"VK_KHR_portability_subset"};
    device_info.enabledExtensionCount = 1;
    device_info.ppEnabledExtensionNames = device_extensions;
#endif
    if (vkCreateDevice(ctx->phys, &device_info, NULL, &ctx->device) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "Vulkan device creation failed");
    }
    volkLoadDevice(ctx->device);
    vkGetDeviceQueue(ctx->device, ctx->queue_family, 0, &ctx->queue);

    VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.queueFamilyIndex = ctx->queue_family;
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (vkCreateCommandPool(ctx->device, &pool_info, NULL, &ctx->cmd_pool) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "Vulkan command-pool creation failed");
    }

    VkCommandBufferAllocateInfo cmd_alloc = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cmd_alloc.commandPool = ctx->cmd_pool;
    cmd_alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_alloc.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(ctx->device, &cmd_alloc, &ctx->cmd) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "Vulkan command-buffer allocation failed");
    }

    VkImageCreateInfo image_info = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
    image_info.extent.width = KVZ_TEST_VIDEO_WIDTH;
    image_info.extent.height = KVZ_TEST_VIDEO_HEIGHT;
    image_info.extent.depth = 1;
    image_info.mipLevels = 1;
    image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_LINEAR;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(ctx->device, &image_info, NULL, &ctx->image) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "linear Vulkan capture image is unsupported");
    }

    VkMemoryRequirements mem_req;
    vkGetImageMemoryRequirements(ctx->device, ctx->image, &mem_req);
    uint32_t mem_index = 0;
    if (!kvz_cpu_pick_memory(
            ctx->phys, mem_req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, &mem_index))
    {
        return kvz_cpu_init_failed(failure_reason, "host-visible capture memory is unavailable");
    }
    VkMemoryAllocateInfo alloc_info = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    alloc_info.allocationSize = mem_req.size;
    alloc_info.memoryTypeIndex = mem_index;
    if (vkAllocateMemory(ctx->device, &alloc_info, NULL, &ctx->memory) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "capture-image memory allocation failed");
    }
    if (vkBindImageMemory(ctx->device, ctx->image, ctx->memory, 0) != VK_SUCCESS)
    {
        return kvz_cpu_init_failed(failure_reason, "capture-image memory binding failed");
    }
    ctx->memory_size = mem_req.size;
    ctx->image_layout = VK_IMAGE_LAYOUT_UNDEFINED;

    return true;
}

static bool kvz_cpu_record_clear(KvzCpuCtx* ctx, const VkClearColorValue* clr)
{
    ANN(ctx);
    ANN(clr);
    // The same command buffer records every frame after the previous submission completes.
    if (vkResetCommandBuffer(ctx->cmd, 0) != VK_SUCCESS)
    {
        return false;
    }
    VkCommandBufferBeginInfo begin_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(ctx->cmd, &begin_info) != VK_SUCCESS)
    {
        return false;
    }
    VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = ctx->image_layout;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.image = ctx->image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(
        ctx->cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0,
        NULL, 1, &barrier);

    VkImageSubresourceRange range = {
        .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1};
    vkCmdClearColorImage(
        ctx->cmd, ctx->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, clr, 1, &range);

    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    vkCmdPipelineBarrier(
        ctx->cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL,
        0, NULL, 1, &barrier);

    if (vkEndCommandBuffer(ctx->cmd) != VK_SUCCESS)
    {
        return false;
    }

    // Keep this Vulkan 1.2 fixture on the core submission path; synchronization2 is not enabled.
    VkSubmitInfo submit = {
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .commandBufferCount = 1,
        .pCommandBuffers = &ctx->cmd,
    };
    if (vkQueueSubmit(ctx->queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS)
    {
        return false;
    }
    if (vkQueueWaitIdle(ctx->queue) != VK_SUCCESS)
    {
        return false;
    }
    ctx->image_layout = VK_IMAGE_LAYOUT_GENERAL;
    return true;
}

/*************************************************************************************************/
/*  Test                                                                                         */
/*************************************************************************************************/

/**
 * Encode CPU RGBA frames with padding required on both axes.
 *
 * @param device borrowed Vulkan device required by the encoder
 * @return zero on successful encoding and nonempty output
 */
static int kvz_cpu_encode_padded_rgba(DvzDevice* device)
{
    const uint32_t width = 962;
    const uint32_t height = 542;
    const size_t stride = (size_t)width * 4;
    uint8_t* rgba = (uint8_t*)dvz_calloc(height, stride);
    FILE* bitstream = tmpfile();
    DvzVideoEncoderConfig cfg = dvz_video_encoder_config();
    cfg.backend = "kvazaar";
    cfg.width = width;
    cfg.height = height;
    cfg.fps = KVZ_TEST_VIDEO_FPS;
    cfg.mux = DVZ_VIDEO_MUX_NONE;
    DvzVideoEncoder* encoder = dvz_video_encoder_create(device, &cfg);
    int result = 1;
    if (!rgba || !bitstream || !encoder)
    {
        goto cleanup;
    }
    for (uint32_t row = 0; row < height; row++)
    {
        for (uint32_t col = 0; col < width; col++)
        {
            uint8_t* pixel = rgba + (size_t)row * stride + (size_t)col * 4;
            pixel[0] = (uint8_t)col;
            pixel[1] = (uint8_t)row;
            pixel[2] = 128;
            pixel[3] = 255;
        }
    }
    if (dvz_video_encoder_start(
            encoder, VK_NULL_HANDLE, VK_NULL_HANDLE, 0, -1, -1, bitstream) != 0)
    {
        goto cleanup;
    }
    for (uint32_t frame = 0; frame < 2; frame++)
    {
        if (dvz_video_encoder_submit_rgba(encoder, rgba, width, height, stride, frame) != 0)
        {
            goto cleanup;
        }
    }
    if (dvz_video_encoder_stop(encoder) == 0 && fflush(bitstream) == 0 && ftell(bitstream) > 0)
    {
        result = 0;
    }

cleanup:
    dvz_video_encoder_destroy(encoder);
    if (bitstream)
    {
        fclose(bitstream);
    }
    dvz_free(rgba);
    return result;
}



int test_video_kvazaar(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    ANN(tstitem);

    KvzCpuCtx ctx = {0};
    const char* init_failure = NULL;
    if (!kvz_cpu_ctx_init(&ctx, dvz_testing_gpu_index(suite), &init_failure))
    {
        tst_skip(suite, init_failure);
        kvz_cpu_ctx_destroy(&ctx);
        return 0;
    }

    int rc = 0;
    const char* mp4_path = "video_kvazaar.mp4";
    DvzDevice* device = (DvzDevice*)dvz_calloc(1, sizeof(DvzDevice));
    DvzGpu* gpu = (DvzGpu*)dvz_calloc(1, sizeof(DvzGpu));
    if (!device || !gpu)
    {
        log_error("failed to allocate temporary dvz device for kvazaar test");
        dvz_free(device);
        dvz_free(gpu);
        kvz_cpu_ctx_destroy(&ctx);
        return 1;
    }
    device->vk_device = ctx.device;
    device->gpu = gpu;
    gpu->pdevice = ctx.phys;

    DvzVideoEncoderConfig cfg = dvz_video_encoder_config();
    cfg.width = KVZ_TEST_VIDEO_WIDTH;
    cfg.height = KVZ_TEST_VIDEO_HEIGHT;
    cfg.fps = KVZ_TEST_VIDEO_FPS;
    cfg.codec = DVZ_VIDEO_CODEC_HEVC;
    cfg.mux = DVZ_VIDEO_MUX_MP4_STREAMING;
    cfg.mp4_path = mp4_path;
    cfg.backend = "kvazaar";
    cfg.raw_path = NULL;

#if !(defined(DVZ_HAS_NVENC) && DVZ_HAS_NVENC)
    // Exercise the same unavailable-NVENC fallback used by the external canvas sink.
    cfg.backend = "nvenc";
#endif
    DvzVideoEncoder* encoder = dvz_video_encoder_create(device, &cfg);
    if (!encoder)
    {
        log_error("failed to create kvazaar encoder");
        rc = 1;
        goto cleanup;
    }
    // Even a mappable allocation must be rejected when supplied as external GPU capture.
    // Reusing the borrowed image and memory below also checks that failure preserves ownership.
    int external_rc = 0;
    AT_EXPECTED_ERROR_STRICT(
        suite, (external_rc = dvz_video_encoder_start(
                    encoder, ctx.image, ctx.memory, ctx.memory_size, 0, -1, NULL)) < 0);
    AT(!encoder->started);
    AT(encoder->backend_data == NULL);
    if (dvz_video_encoder_start(encoder, ctx.image, ctx.memory, ctx.memory_size, -1, -1, NULL) !=
        0)
    {
        rc = 1;
        goto cleanup;
    }
    for (uint32_t frame = 0; frame < NFRAMES; ++frame)
    {
        VkClearColorValue clr = dvz_test_video_clear_color(frame, NFRAMES);
        if (!kvz_cpu_record_clear(&ctx, &clr))
        {
            rc = 1;
            goto cleanup;
        }
        if (dvz_video_encoder_submit(encoder, 0) != 0)
        {
            rc = 1;
            goto cleanup;
        }
        dvz_test_video_progress((int)(frame + 1), NFRAMES);
    }
    dvz_video_encoder_stop(encoder);
    dvz_video_encoder_destroy(encoder);
    encoder = NULL;

    FILE* fp = fopen(mp4_path, "rb");
    if (!fp)
    {
        log_error("kvazaar CPU test missing mp4 output");
        rc = 1;
        goto cleanup;
    }
    if (fseek(fp, 0, SEEK_END) != 0)
    {
        fclose(fp);
        rc = 1;
        goto cleanup;
    }
    long size = ftell(fp);
    fclose(fp);
    if (size <= 0)
    {
        log_error("kvazaar CPU test wrote empty mp4");
        rc = 1;
        goto cleanup;
    }
    rc = kvz_cpu_encode_padded_rgba(device);

cleanup:
    if (encoder)
    {
        dvz_video_encoder_destroy(encoder);
    }
    dvz_free(device);
    dvz_free(gpu);
    kvz_cpu_ctx_destroy(&ctx);
    return rc;
}
