/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  GPU context                                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_log.h"
#include "_gpu_ctx.h"
#include "_instance.h"
#include "_device.h"
#include <string.h>
#include <stdlib.h>
#include "datoviz/vk/device.h"
#include "datoviz/vk/gpu.h"
#include "datoviz/vk/gpu_ctx.h"
#include "datoviz/vk/instance.h"
#include "datoviz/vk/memory.h"
#include "datoviz/vk/memory_interop.h"
#include "datoviz/vk/queues.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

struct DvzGpuCtx
{
    DvzGpuCtxConfig cfg;
    uint32_t validation_error_count;
    DvzInstance* instance;
    DvzDevice* device;
    DvzVma* allocator;
    bool cost_unknown_chain;
    bool cost_loader_uncertain;
};



/**
 * Detect loader-layer overrides outside the explicit instance creation record.
 *
 * @return whether the environment makes the effective layer list uncertain
 */
static bool _gpu_ctx_loader_uncertain(void)
{
    const char* overrides[] = {"VK_INSTANCE_LAYERS", "VK_LOADER_LAYERS_ENABLE",
                                "VK_LOADER_LAYERS_DISABLE"};
    for (uint32_t i = 0; i < 3; i++)
    {
        const char* value = getenv(overrides[i]);
        if (value != NULL && value[0] != '\0')
            return true;
    }
    return false;
}



/**
 * Read validation from actual enabled layers and retained creation-time loader uncertainty.
 *
 * @param ctx executing GPU context
 * @return 0 when unknown, 1 disabled, 2 enabled
 */
uint32_t _dvz_gpu_ctx_validation_mode(const DvzGpuCtx* ctx)
{
    if (ctx == NULL || ctx->instance == NULL || ctx->instance->vk_instance == VK_NULL_HANDLE)
        return 0;
    // Creation-time uncertainty survives later environment changes. Current overrides are an
    // additional conservative rejection, not a reconstruction of instance creation.
    if (ctx->cost_loader_uncertain || _gpu_ctx_loader_uncertain())
        return 0;
    const VkInstanceCreateInfo* info = &ctx->instance->info_inst;
    for (uint32_t i = 0; i < info->enabledLayerCount; i++)
        if (strcmp(info->ppEnabledLayerNames[i], "VK_LAYER_KHRONOS_validation") == 0)
            return 2;
    return 1;
}



/**
 * Mix a scalar into a portable private execution-scope fingerprint.
 *
 * @param hash current fingerprint
 * @param value scalar
 * @return fingerprint
 */
static uint64_t _gpu_ctx_scope_mix(uint64_t hash, uint64_t value)
{
    for (uint32_t i = 0; i < 8; i++)
        hash = (hash ^ ((value >> (8u * i)) & 255u)) * UINT64_C(1099511628211);
    return hash;
}



/**
 * Fingerprint actual memory heaps and types, including host-visible device-local apertures.
 *
 * @param ctx executing context
 * @return nonzero fingerprint, or zero when unknown
 */
uint64_t _dvz_gpu_ctx_memory_layout(const DvzGpuCtx* ctx)
{
    if (ctx == NULL || ctx->instance == NULL || ctx->cfg.gpu_index >= ctx->instance->gpu_count)
        return 0;
    const VkPhysicalDeviceMemoryProperties* memory =
        &ctx->instance->gpus[ctx->cfg.gpu_index].memprops.memoryProperties;
    if (memory->memoryHeapCount == 0 || memory->memoryTypeCount == 0)
        return 0;
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = _gpu_ctx_scope_mix(hash, memory->memoryHeapCount);
    for (uint32_t i = 0; i < memory->memoryHeapCount; i++)
    {
        hash = _gpu_ctx_scope_mix(hash, memory->memoryHeaps[i].size);
        hash = _gpu_ctx_scope_mix(hash, memory->memoryHeaps[i].flags);
    }
    hash = _gpu_ctx_scope_mix(hash, memory->memoryTypeCount);
    for (uint32_t i = 0; i < memory->memoryTypeCount; i++)
    {
        hash = _gpu_ctx_scope_mix(hash, memory->memoryTypes[i].heapIndex);
        hash = _gpu_ctx_scope_mix(hash, memory->memoryTypes[i].propertyFlags);
    }
    return hash != 0 ? hash : 1;
}



/**
 * Fingerprint context feature requests without pointer fields or structure padding.
 *
 * @param ctx executing context
 * @return nonzero settings fingerprint, or zero when unknown
 */
uint64_t _dvz_gpu_ctx_device_settings(const DvzGpuCtx* ctx)
{
    if (ctx == NULL || ctx->device == NULL || ctx->instance == NULL)
        return 0;
    // Unknown feature chains may refer to extension features not represented by these owned
    // scalar copies. Do not follow a borrowed pNext or qualify that context with an incomplete key.
    if (ctx->cost_unknown_chain)
        return 0;
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = _gpu_ctx_scope_mix(hash, ctx->cfg.has_features10);
    hash = _gpu_ctx_scope_mix(hash, ctx->cfg.has_features12);
    hash = _gpu_ctx_scope_mix(hash, ctx->cfg.has_features13);
    hash = _gpu_ctx_scope_mix(hash, ctx->cfg.export_handle_type);
    hash = _gpu_ctx_scope_mix(hash, ctx->cfg.enable_canvas_extensions);
    // Hash only named scalar features: no headers, pointers or padding enter the key.
#define DVZ_COST_FEATURE(version, field) \
    hash = _gpu_ctx_scope_mix(hash, ctx->cfg.features##version.field != VK_FALSE)
    if (ctx->cfg.has_features10)
    {
        DVZ_COST_FEATURE(10, robustBufferAccess);
        DVZ_COST_FEATURE(10, fullDrawIndexUint32);
        DVZ_COST_FEATURE(10, imageCubeArray);
        DVZ_COST_FEATURE(10, independentBlend);
        DVZ_COST_FEATURE(10, geometryShader);
        DVZ_COST_FEATURE(10, tessellationShader);
        DVZ_COST_FEATURE(10, sampleRateShading);
        DVZ_COST_FEATURE(10, dualSrcBlend);
        DVZ_COST_FEATURE(10, logicOp);
        DVZ_COST_FEATURE(10, multiDrawIndirect);
        DVZ_COST_FEATURE(10, drawIndirectFirstInstance);
        DVZ_COST_FEATURE(10, depthClamp);
        DVZ_COST_FEATURE(10, depthBiasClamp);
        DVZ_COST_FEATURE(10, fillModeNonSolid);
        DVZ_COST_FEATURE(10, depthBounds);
        DVZ_COST_FEATURE(10, wideLines);
        DVZ_COST_FEATURE(10, largePoints);
        DVZ_COST_FEATURE(10, alphaToOne);
        DVZ_COST_FEATURE(10, multiViewport);
        DVZ_COST_FEATURE(10, samplerAnisotropy);
        DVZ_COST_FEATURE(10, textureCompressionETC2);
        DVZ_COST_FEATURE(10, textureCompressionASTC_LDR);
        DVZ_COST_FEATURE(10, textureCompressionBC);
        DVZ_COST_FEATURE(10, occlusionQueryPrecise);
        DVZ_COST_FEATURE(10, pipelineStatisticsQuery);
        DVZ_COST_FEATURE(10, vertexPipelineStoresAndAtomics);
        DVZ_COST_FEATURE(10, fragmentStoresAndAtomics);
        DVZ_COST_FEATURE(10, shaderTessellationAndGeometryPointSize);
        DVZ_COST_FEATURE(10, shaderImageGatherExtended);
        DVZ_COST_FEATURE(10, shaderStorageImageExtendedFormats);
        DVZ_COST_FEATURE(10, shaderStorageImageMultisample);
        DVZ_COST_FEATURE(10, shaderStorageImageReadWithoutFormat);
        DVZ_COST_FEATURE(10, shaderStorageImageWriteWithoutFormat);
        DVZ_COST_FEATURE(10, shaderUniformBufferArrayDynamicIndexing);
        DVZ_COST_FEATURE(10, shaderSampledImageArrayDynamicIndexing);
        DVZ_COST_FEATURE(10, shaderStorageBufferArrayDynamicIndexing);
        DVZ_COST_FEATURE(10, shaderStorageImageArrayDynamicIndexing);
        DVZ_COST_FEATURE(10, shaderClipDistance);
        DVZ_COST_FEATURE(10, shaderCullDistance);
        DVZ_COST_FEATURE(10, shaderFloat64);
        DVZ_COST_FEATURE(10, shaderInt64);
        DVZ_COST_FEATURE(10, shaderInt16);
        DVZ_COST_FEATURE(10, shaderResourceResidency);
        DVZ_COST_FEATURE(10, shaderResourceMinLod);
        DVZ_COST_FEATURE(10, sparseBinding);
        DVZ_COST_FEATURE(10, sparseResidencyBuffer);
        DVZ_COST_FEATURE(10, sparseResidencyImage2D);
        DVZ_COST_FEATURE(10, sparseResidencyImage3D);
        DVZ_COST_FEATURE(10, sparseResidency2Samples);
        DVZ_COST_FEATURE(10, sparseResidency4Samples);
        DVZ_COST_FEATURE(10, sparseResidency8Samples);
        DVZ_COST_FEATURE(10, sparseResidency16Samples);
        DVZ_COST_FEATURE(10, sparseResidencyAliased);
        DVZ_COST_FEATURE(10, variableMultisampleRate);
        DVZ_COST_FEATURE(10, inheritedQueries);
    }
    if (ctx->cfg.has_features12)
    {
        DVZ_COST_FEATURE(12, samplerMirrorClampToEdge);
        DVZ_COST_FEATURE(12, drawIndirectCount);
        DVZ_COST_FEATURE(12, storageBuffer8BitAccess);
        DVZ_COST_FEATURE(12, uniformAndStorageBuffer8BitAccess);
        DVZ_COST_FEATURE(12, storagePushConstant8);
        DVZ_COST_FEATURE(12, shaderBufferInt64Atomics);
        DVZ_COST_FEATURE(12, shaderSharedInt64Atomics);
        DVZ_COST_FEATURE(12, shaderFloat16);
        DVZ_COST_FEATURE(12, shaderInt8);
        DVZ_COST_FEATURE(12, descriptorIndexing);
        DVZ_COST_FEATURE(12, shaderInputAttachmentArrayDynamicIndexing);
        DVZ_COST_FEATURE(12, shaderUniformTexelBufferArrayDynamicIndexing);
        DVZ_COST_FEATURE(12, shaderStorageTexelBufferArrayDynamicIndexing);
        DVZ_COST_FEATURE(12, shaderUniformBufferArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, shaderSampledImageArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, shaderStorageBufferArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, shaderStorageImageArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, shaderInputAttachmentArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, shaderUniformTexelBufferArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, shaderStorageTexelBufferArrayNonUniformIndexing);
        DVZ_COST_FEATURE(12, descriptorBindingUniformBufferUpdateAfterBind);
        DVZ_COST_FEATURE(12, descriptorBindingSampledImageUpdateAfterBind);
        DVZ_COST_FEATURE(12, descriptorBindingStorageImageUpdateAfterBind);
        DVZ_COST_FEATURE(12, descriptorBindingStorageBufferUpdateAfterBind);
        DVZ_COST_FEATURE(12, descriptorBindingUniformTexelBufferUpdateAfterBind);
        DVZ_COST_FEATURE(12, descriptorBindingStorageTexelBufferUpdateAfterBind);
        DVZ_COST_FEATURE(12, descriptorBindingUpdateUnusedWhilePending);
        DVZ_COST_FEATURE(12, descriptorBindingPartiallyBound);
        DVZ_COST_FEATURE(12, descriptorBindingVariableDescriptorCount);
        DVZ_COST_FEATURE(12, runtimeDescriptorArray);
        DVZ_COST_FEATURE(12, samplerFilterMinmax);
        DVZ_COST_FEATURE(12, scalarBlockLayout);
        DVZ_COST_FEATURE(12, imagelessFramebuffer);
        DVZ_COST_FEATURE(12, uniformBufferStandardLayout);
        DVZ_COST_FEATURE(12, shaderSubgroupExtendedTypes);
        DVZ_COST_FEATURE(12, separateDepthStencilLayouts);
        DVZ_COST_FEATURE(12, hostQueryReset);
        DVZ_COST_FEATURE(12, timelineSemaphore);
        DVZ_COST_FEATURE(12, bufferDeviceAddress);
        DVZ_COST_FEATURE(12, bufferDeviceAddressCaptureReplay);
        DVZ_COST_FEATURE(12, bufferDeviceAddressMultiDevice);
        DVZ_COST_FEATURE(12, vulkanMemoryModel);
        DVZ_COST_FEATURE(12, vulkanMemoryModelDeviceScope);
        DVZ_COST_FEATURE(12, vulkanMemoryModelAvailabilityVisibilityChains);
        DVZ_COST_FEATURE(12, shaderOutputViewportIndex);
        DVZ_COST_FEATURE(12, shaderOutputLayer);
        DVZ_COST_FEATURE(12, subgroupBroadcastDynamicId);
    }
    if (ctx->cfg.has_features13)
    {
        DVZ_COST_FEATURE(13, robustImageAccess);
        DVZ_COST_FEATURE(13, inlineUniformBlock);
        DVZ_COST_FEATURE(13, descriptorBindingInlineUniformBlockUpdateAfterBind);
        DVZ_COST_FEATURE(13, pipelineCreationCacheControl);
        DVZ_COST_FEATURE(13, privateData);
        DVZ_COST_FEATURE(13, shaderDemoteToHelperInvocation);
        DVZ_COST_FEATURE(13, shaderTerminateInvocation);
        DVZ_COST_FEATURE(13, subgroupSizeControl);
        DVZ_COST_FEATURE(13, computeFullSubgroups);
        DVZ_COST_FEATURE(13, synchronization2);
        DVZ_COST_FEATURE(13, textureCompressionASTC_HDR);
        DVZ_COST_FEATURE(13, shaderZeroInitializeWorkgroupMemory);
        DVZ_COST_FEATURE(13, dynamicRendering);
        DVZ_COST_FEATURE(13, shaderIntegerDotProduct);
        DVZ_COST_FEATURE(13, maintenance4);
    }
#undef DVZ_COST_FEATURE
    // Both enabled lists own their strings, unlike borrowed cfg extension names. Keep the
    // instance/device domains distinct and make ordering within each list irrelevant.
    const uint32_t counts[] = {ctx->instance->info_inst.enabledExtensionCount,
                               ctx->device->info.enabledExtensionCount};
    const char* const* names[] = {ctx->instance->info_inst.ppEnabledExtensionNames,
                                  ctx->device->info.ppEnabledExtensionNames};
    for (uint32_t kind = 0; kind < 2; kind++)
    {
        uint64_t extensions = 0;
        for (uint32_t i = 0; i < counts[kind]; i++)
        {
            uint64_t name = UINT64_C(1469598103934665603);
            const unsigned char* text = (const unsigned char*)names[kind][i];
            for (; *text != '\0'; text++)
                name = (name ^ *text) * UINT64_C(1099511628211);
            extensions += name;
        }
        hash = _gpu_ctx_scope_mix(hash, counts[kind]);
        hash = _gpu_ctx_scope_mix(hash, extensions);
    }
    return hash != 0 ? hash : 1;
}



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

#define DVZ_GPU_CTX_CONFIG_KNOWN_FLAGS 0u



static bool _gpu_ctx_config_validate(const DvzGpuCtxConfig* cfg)
{
    if (cfg == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(cfg, DvzGpuCtxConfig, DVZ_GPU_CTX_CONFIG_KNOWN_FLAGS))
    {
        log_error("invalid DvzGpuCtxConfig ABI prologue");
        return false;
    }
    return true;
}



/**
 * Request device extensions needed when exporting memory to external APIs.
 *
 * @param cfg GPU context configuration
 * @param dcfg device configuration being built
 */
static void _gpu_ctx_request_export_extensions(
    const DvzGpuCtxConfig* cfg, DvzDeviceConfig* dcfg)
{
    ANN(cfg);
    ANN(dcfg);

    if (cfg->export_handle_type == 0)
    {
        return;
    }

    dvz_device_config_request_extension(dcfg, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    dvz_device_config_request_extension(dcfg, VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
    dvz_device_config_request_extension(dcfg, VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME);
#if OS_LINUX
    dvz_device_config_request_extension(dcfg, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
    dvz_device_config_request_extension(dcfg, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
#elif OS_WINDOWS
    dvz_device_config_request_extension(dcfg, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
    dvz_device_config_request_extension(dcfg, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME);
#endif
}



/**
 * Create the default queue requests for a selected GPU.
 *
 * @param instance the source instance
 * @param gpu_index the selected GPU index
 * @param[out] dcfg the destination device configuration
 * @return whether the queue requests were populated
 */
static bool _gpu_ctx_configure_queues(
    DvzInstance* instance, uint32_t gpu_index, DvzDeviceConfig* dcfg)
{
    ANN(instance);
    ANN(dcfg);

    DvzQueueCaps qc = {0};
    if (!dvz_instance_gpu_queue_caps(instance, gpu_index, &qc))
    {
        log_error("unable to query queue capabilities for GPU %" PRIu32, gpu_index);
        return false;
    }

    DvzQueues queues = {0};
    dvz_queues(&qc, &queues);
    for (uint32_t i = 0; i < queues.queue_count; i++)
    {
        DvzQueue* queue = &queues.queues[i];
        if (!dvz_device_config_request_queue(dcfg, dvz_queue_family(queue), 1))
        {
            log_error("unable to request queue family %" PRIu32, dvz_queue_family(queue));
            return false;
        }
    }

    return true;
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the default GPU-context configuration.
 *
 * @return the default configuration
 */
DvzGpuCtxConfig dvz_gpu_ctx_config(void)
{
    DvzGpuCtxConfig cfg = {
        DVZ_STRUCT_INIT_FIELDS(DvzGpuCtxConfig),
        .enable_validation = ENABLE_VALIDATION_LAYERS != 0,
        .gpu_index = 0,
        .export_handle_type = 0,
        .has_features10 = false,
        .has_features13 = false,
        .features10 = {0},
        .features13 = {0},
    };
    return cfg;
}



/**
 * Toggle instance validation for a GPU-context configuration.
 *
 * @param cfg the GPU-context configuration
 * @param enable_validation whether validation should be enabled
 */
void dvz_gpu_ctx_config_validation(DvzGpuCtxConfig* cfg, bool enable_validation)
{
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->enable_validation = enable_validation;
}



/**
 * Select the GPU index to use for a GPU-context configuration.
 *
 * @param cfg the GPU-context configuration
 * @param gpu_index the selected GPU index
 */
void dvz_gpu_ctx_config_gpu(DvzGpuCtxConfig* cfg, uint32_t gpu_index)
{
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->gpu_index = gpu_index;
}



/**
 * Select the allocator external-memory export policy for a GPU-context configuration.
 *
 * @param cfg the GPU-context configuration
 * @param export_handle_type external memory export flags
 */
void dvz_gpu_ctx_config_alloc(
    DvzGpuCtxConfig* cfg, VkExternalMemoryHandleTypeFlagsKHR export_handle_type)
{
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->export_handle_type = export_handle_type;
}



/**
 * Copy Vulkan 1.0 features into a GPU-context configuration.
 *
 * @param cfg the GPU-context configuration
 * @param features the Vulkan 1.0 feature struct
 */
void dvz_gpu_ctx_config_features10(DvzGpuCtxConfig* cfg, const VkPhysicalDeviceFeatures* features)
{
    ANN(features);
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->features10 = *features;
    cfg->has_features10 = true;
}


/**
 * Copy Vulkan 1.2 features into a GPU-context configuration.
 *
 * @param cfg the GPU-context configuration
 * @param features the Vulkan 1.2 feature struct
 */
void dvz_gpu_ctx_config_features12(
    DvzGpuCtxConfig* cfg, const VkPhysicalDeviceVulkan12Features* features)
{
    ANN(features);
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->features12 = *features;
    cfg->has_features12 = true;
}



/**
 * Copy Vulkan 1.3 features into a GPU-context configuration.
 *
 * @param cfg the GPU-context configuration
 * @param features the Vulkan 1.3 feature struct
 */
void dvz_gpu_ctx_config_features13(
    DvzGpuCtxConfig* cfg, const VkPhysicalDeviceVulkan13Features* features)
{
    ANN(features);
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->features13 = *features;
    cfg->has_features13 = true;
}



/**
 * Request an additional Vulkan instance extension.
 */
void dvz_gpu_ctx_config_add_instance_extension(DvzGpuCtxConfig* cfg, const char* extension)
{
    ANN(extension);
    if (!_gpu_ctx_config_validate(cfg))
        return;
    if (cfg->instance_extension_count >= 16)
    {
        log_warn("too many instance extensions in DvzGpuCtxConfig");
        return;
    }
    cfg->instance_extensions[cfg->instance_extension_count++] = extension;
}



/**
 * Enable or disable canvas device extensions.
 */
void dvz_gpu_ctx_config_enable_canvas_extensions(DvzGpuCtxConfig* cfg, bool enable)
{
    if (!_gpu_ctx_config_validate(cfg))
        return;
    cfg->enable_canvas_extensions = enable;
}



/**
 * Create an owned GPU context, optionally enabling sample-rate shading when supported.
 *
 * @param cfg the GPU-context configuration
 * @param optional_sample_shading whether to enable sampleRateShading if the GPU supports it
 * @return allocated GPU context, or NULL on failure
 */
static DvzGpuCtx* _gpu_ctx_create(const DvzGpuCtxConfig* cfg, bool optional_sample_shading)
{
    if (!_gpu_ctx_config_validate(cfg))
        return NULL;

    DvzGpuCtx* ctx = (DvzGpuCtx*)dvz_calloc(1, sizeof(DvzGpuCtx));
    ANN(ctx);
    ctx->cfg = *cfg;
    ctx->cost_unknown_chain =
        (cfg->has_features12 && cfg->features12.pNext != NULL) ||
        (cfg->has_features13 && cfg->features13.pNext != NULL);
    ctx->cost_loader_uncertain = _gpu_ctx_loader_uncertain();

    DvzInstanceConfig icfg = dvz_instance_config();
    icfg.flags = cfg->enable_validation ? DVZ_INSTANCE_VALIDATION_FLAGS : 0;
    for (uint32_t i = 0; i < cfg->instance_extension_count; i++)
        dvz_instance_config_request_extension(&icfg, cfg->instance_extensions[i]);
    ctx->instance = dvz_instance_create(&icfg);
    if (ctx->instance == NULL)
    {
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }

    uint32_t gpu_count = dvz_instance_gpu_count(ctx->instance);
    if (gpu_count == 0 || cfg->gpu_index >= gpu_count)
    {
        log_error("invalid GPU index %" PRIu32 " for GPU context", cfg->gpu_index);
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }
    // Cache immutable topology while the physical device is live, outside frame timing.
    DvzGpu* gpu = &ctx->instance->gpus[cfg->gpu_index];
    dvz_gpu_probe_memprops(gpu);

    // Record the optional feature in the owned config so the settings fingerprint includes it.
    if (optional_sample_shading && dvz_gpu_features10(gpu)->sampleRateShading)
    {
        ctx->cfg.features10.sampleRateShading = VK_TRUE;
        ctx->cfg.has_features10 = true;
    }

    DvzDeviceConfig dcfg = dvz_device_config(ctx->instance);
    if (!dvz_device_config_set_gpu_index(&dcfg, cfg->gpu_index))
    {
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }
    if (!_gpu_ctx_configure_queues(ctx->instance, cfg->gpu_index, &dcfg))
    {
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }
    if (ctx->cfg.has_features10)
    {
        dvz_device_config_set_features10(&dcfg, &ctx->cfg.features10);
    }
    if (cfg->has_features12)
    {
        dvz_device_config_set_features12(&dcfg, &cfg->features12);
    }
    if (cfg->has_features13)
    {
        dvz_device_config_set_features13(&dcfg, &cfg->features13);
    }
    if (cfg->enable_canvas_extensions)
    {
        dvz_device_config_enable_canvas_extensions(&dcfg, true);
    }
    _gpu_ctx_request_export_extensions(cfg, &dcfg);

    ctx->device = dvz_device_create(&dcfg);
    if (ctx->device == NULL)
    {
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }

    ctx->allocator = dvz_allocator_create();
    if (ctx->allocator == NULL)
    {
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }
    if (dvz_device_allocator(ctx->device, cfg->export_handle_type, ctx->allocator) != 0)
    {
        dvz_gpu_ctx_destroy(ctx);
        return NULL;
    }

    return ctx;
}



/**
 * Create an owned GPU context from a configuration.
 *
 * @param cfg the GPU-context configuration
 * @return allocated GPU context, or NULL on failure
 */
DvzGpuCtx* dvz_gpu_ctx(const DvzGpuCtxConfig* cfg)
{
    return _gpu_ctx_create(cfg, false);
}



/**
 * Create an internally configured GPU context with sample-rate shading when supported.
 *
 * @param cfg the GPU-context configuration
 * @return allocated GPU context, or NULL on failure
 */
DvzGpuCtx* _dvz_gpu_ctx_optional_sample_shading(const DvzGpuCtxConfig* cfg)
{
    return _gpu_ctx_create(cfg, true);
}



/**
 * Create an advanced GPU context for Vulkan-owned CUDA/CuPy interop buffers.
 *
 * @param gpu_index Vulkan physical-device index to use
 * @param memory_handle_type external memory handle type for exported allocations
 * @return owned GPU context, or NULL on failure
 */
DvzGpuCtx* dvz_interop_gpu_ctx_ex(
    uint32_t gpu_index, VkExternalMemoryHandleTypeFlagsKHR memory_handle_type,
    uint32_t instance_extension_count, const char* const* instance_extensions,
    bool enable_canvas_extensions)
{
    if (memory_handle_type == 0)
    {
        log_error("interop GPU context requires an external memory handle type");
        return NULL;
    }
    if (instance_extension_count > 0 && instance_extensions == NULL)
    {
        log_error("interop GPU context requires an extension-name array when count is nonzero");
        return NULL;
    }
    if (instance_extension_count > 16)
    {
        log_error("interop GPU context supports at most 16 Vulkan instance extensions");
        return NULL;
    }

    DvzGpuCtxConfig cfg = dvz_gpu_ctx_config();
    dvz_gpu_ctx_config_validation(&cfg, false);
    dvz_gpu_ctx_config_gpu(&cfg, gpu_index);
    dvz_gpu_ctx_config_alloc(&cfg, memory_handle_type);
    for (uint32_t i = 0; i < instance_extension_count; i++)
    {
        if (instance_extensions[i] == NULL)
        {
            log_error("interop GPU context received a NULL Vulkan instance extension name");
            return NULL;
        }
        dvz_gpu_ctx_config_add_instance_extension(&cfg, instance_extensions[i]);
    }
    dvz_gpu_ctx_config_add_instance_extension(
        &cfg, VK_KHR_EXTERNAL_MEMORY_CAPABILITIES_EXTENSION_NAME);
    dvz_gpu_ctx_config_add_instance_extension(
        &cfg, VK_KHR_EXTERNAL_SEMAPHORE_CAPABILITIES_EXTENSION_NAME);
    if (enable_canvas_extensions)
        dvz_gpu_ctx_config_enable_canvas_extensions(&cfg, true);

    VkPhysicalDeviceFeatures features10 = {0};
    features10.independentBlend = true;
    dvz_gpu_ctx_config_features10(&cfg, &features10);

    VkPhysicalDeviceVulkan12Features features12 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .timelineSemaphore = true,
    };
    dvz_gpu_ctx_config_features12(&cfg, &features12);

    VkPhysicalDeviceVulkan13Features features13 = {
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .dynamicRendering = true,
        .synchronization2 = true,
    };
    dvz_gpu_ctx_config_features13(&cfg, &features13);

    return _dvz_gpu_ctx_optional_sample_shading(&cfg);
}



/**
 * Create an advanced GPU context for Vulkan-owned CUDA/CuPy interop buffers.
 *
 * @param gpu_index Vulkan physical-device index to use
 * @param memory_handle_type external memory handle type for exported allocations
 * @return owned GPU context, or NULL on failure
 */
DvzGpuCtx* dvz_interop_gpu_ctx(
    uint32_t gpu_index, VkExternalMemoryHandleTypeFlagsKHR memory_handle_type)
{
    return dvz_interop_gpu_ctx_ex(gpu_index, memory_handle_type, 0, NULL, false);
}



/**
 * Return the instance owned by a GPU context.
 *
 * @param ctx the GPU context
 * @return borrowed instance
 */
DvzInstance* dvz_gpu_ctx_instance(DvzGpuCtx* ctx)
{
    ANN(ctx);
    return ctx->instance;
}



/**
 * Return the selected GPU index of a GPU context.
 *
 * @param ctx the GPU context
 * @return the selected GPU index, or UINT32_MAX when unavailable
 */
uint32_t dvz_gpu_ctx_gpu_index(DvzGpuCtx* ctx)
{
    ANN(ctx);
    return ctx->cfg.gpu_index;
}



/**
 * Return the selected GPU descriptor of a GPU context.
 *
 * @param ctx the GPU context
 * @param[out] out_info destination GPU descriptor
 * @return whether the descriptor could be retrieved
 */
bool dvz_gpu_ctx_gpu_info(DvzGpuCtx* ctx, DvzGpuInfo* out_info)
{
    ANN(ctx);
    ANN(out_info);
    if (ctx->instance == NULL)
    {
        return false;
    }
    return dvz_instance_gpu_info(ctx->instance, ctx->cfg.gpu_index, out_info);
}



/**
 * Return the device owned by a GPU context.
 *
 * @param ctx the GPU context
 * @return borrowed device
 */
DvzDevice* dvz_gpu_ctx_device(DvzGpuCtx* ctx)
{
    ANN(ctx);
    return ctx->device;
}



/**
 * Return the allocator owned by a GPU context.
 *
 * @param ctx the GPU context
 * @return borrowed allocator
 */
DvzVma* dvz_gpu_ctx_alloc(DvzGpuCtx* ctx)
{
    ANN(ctx);
    return ctx->allocator;
}



/**
 * Return a queue owned by the GPU-context device.
 *
 * @param ctx the GPU context
 * @param role the requested queue role
 * @return borrowed queue, or NULL when unavailable
 */
DvzQueue* dvz_gpu_ctx_queue(DvzGpuCtx* ctx, DvzQueueRole role)
{
    ANN(ctx);
    if (ctx->device == NULL)
    {
        return NULL;
    }
    return dvz_device_queue(ctx->device, role);
}



/**
 * Return the validation error count associated with a GPU context.
 *
 * @param ctx the GPU context
 * @return the validation error count
 */
uint32_t dvz_gpu_ctx_error_count(DvzGpuCtx* ctx)
{
    ANN(ctx);
    if (ctx->instance != NULL)
    {
        return dvz_instance_error_count(ctx->instance);
    }
    return ctx->validation_error_count;
}



/**
 * Destroy a GPU context and all owned runtime objects.
 *
 * @param ctx the GPU context
 */
void dvz_gpu_ctx_destroy(DvzGpuCtx* ctx)
{
    if (ctx == NULL)
    {
        return;
    }

    ctx->validation_error_count = dvz_gpu_ctx_error_count(ctx);
    if (ctx->allocator != NULL)
    {
        dvz_allocator_destroy(ctx->allocator);
        dvz_allocator_free(ctx->allocator);
        ctx->allocator = NULL;
    }
    if (ctx->device != NULL)
    {
        dvz_device_destroy(ctx->device);
        ctx->device = NULL;
    }
    if (ctx->instance != NULL)
    {
        dvz_instance_destroy(ctx->instance);
        ctx->instance = NULL;
    }
    dvz_free(ctx);
}
