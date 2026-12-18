/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Device                                                                                       */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stddef.h>
#include <string.h>
#include <volk.h>

#include "_alloc.h"
#include "_assertions.h"
#include "_device.h"
#include "_gpu.h"
#include "_log.h"
#include "obj.h"
#include "datoviz/vk/device.h"
#include "datoviz/vk/instance.h"
#include "datoviz/vk/queues.h"
#include "macros.h"



/*************************************************************************************************/
/*  Utils                                                                                        */
/*************************************************************************************************/

static inline int32_t array_index_of(uint32_t n, uint32_t* array, uint32_t x)
{
    ANN(array);
    for (uint32_t i = 0; i < n; i++)
        if (array[i] == x)
            return (int32_t)i;
    return -1;
}



/**
 * Return whether a string is already present in a fixed-size string list.
 *
 * @param count number of strings in the list
 * @param values list of string values
 * @param value queried string value
 * @return true when the string exists in the list
 */
static bool _dvz_has_config_string(uint32_t count, const char* const* values, const char* value)
{
    ANN(values);
    ANN(value);
    for (uint32_t i = 0; i < count; i++)
    {
        if (values[i] != NULL && strcmp(values[i], value) == 0)
        {
            return true;
        }
    }
    return false;
}



static void queues_per_family(DvzQueues* queues, uint32_t* qfn, uint32_t* qfi, uint32_t* qfc)
{
    ANN(queues);
    ANN(qfn); // the number of different families
    ANN(qfi); // the queue family index of each kept family
    ANN(qfc); // the number of queues in each of the kept family

    // Initialize to a large value so it is properly initialized.
    for (uint32_t i = 0; i < DVZ_MAX_QUEUE_FAMILIES; i++)
        qfi[i] = 1024;

    // Go through all queues, and count the number of requested queues per queue family index,
    // keeping only the queue family indices for which there is at least 1 requested queue.
    for (uint32_t i = 0; i < queues->queue_count; i++)
    {
        ASSERT(i < DVZ_QUEUE_COUNT);
        DvzQueue* queue = &queues->queues[i];
        ANN(queue);

        uint32_t qf = queue->family_idx;
        ASSERT(qf < DVZ_MAX_QUEUE_FAMILIES);

        int32_t idx = array_index_of(*qfn, qfi, qf);
        // The queue family doesn't already exist in the list, append it.
        if (idx < 0)
        {
            idx = (int32_t)*qfn;
            qfi[(*qfn)++] = qf;
        }
        ASSERT(idx < DVZ_MAX_QUEUE_FAMILIES);
        // Register one more queue for that queue family.
        qfc[idx]++;
    }

    // Consistency check.
    uint32_t n = 0;
    for (uint32_t i = 0; i < *qfn; i++)
    {
        n += qfc[i];
    }
    ASSERT(n == queues->queue_count);
}



static void fill_queue_requests(
    uint32_t qfn, uint32_t* qfi, uint32_t* qfc, VkDeviceQueueCreateInfo* infos,
    float* priorities)
{
    ASSERT(qfn > 0);
    ASSERT(qfn < DVZ_MAX_QUEUE_FAMILIES);

    ANN(qfi);
    ANN(qfc);
    ANN(infos);
    ANN(priorities);

    VkDeviceQueueCreateInfo* info = NULL;

    // Go through all kept families, and create one VkDeviceQueueCreateInfo for each.
    for (uint32_t i = 0; i < qfn; i++)
    {
        uint32_t qf = qfi[i];
        uint32_t qc = qfc[i];

        info = &infos[i];
        ANN(info);
        info->sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        info->queueFamilyIndex = qf;
        info->queueCount = qc;
        info->pQueuePriorities = priorities;
    }
}



static void fill_features(DvzDevice* device)
{
    // Set up the chain of features to enable for the device creation.
    device->features11 = (VkPhysicalDeviceVulkan11Features){
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES,
    };
    device->features12 = (VkPhysicalDeviceVulkan12Features){
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,
        .pNext = &device->features11,
    };
    device->features13 = (VkPhysicalDeviceVulkan13Features){
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
        .pNext = &device->features12,
    };
    device->features = (VkPhysicalDeviceFeatures2){
        .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
        .pNext = &device->features13,
    };
}



static void create_queues(DvzDevice* device)
{
    ANN(device);
    ANNVK(device->vk_device);

    DvzQueues* queues = &device->queues;
    ANN(queues);

    for (uint32_t i = 0; i < queues->queue_count; i++)
    {
        ASSERT(i < DVZ_QUEUE_COUNT);
        vkGetDeviceQueue(
            device->vk_device, queues->queues[i].family_idx, queues->queues[i].queue_idx,
            &queues->queues[i].vk_queue);
    }
}



static void create_cpools(DvzDevice* device, uint32_t qfn, uint32_t* qfi, uint32_t* qfc)
{
    ANN(device);
    ANNVK(device->vk_device);

    VkCommandPoolCreateInfo info = {0};
    info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;

    uint32_t qf = 0;
    for (uint32_t i = 0; i < qfn; i++)
    {
        qf = qfi[i];
        ASSERT(qf < DVZ_MAX_QUEUE_FAMILIES);

        info.queueFamilyIndex = qf;
        VK_CHECK_RESULT(vkCreateCommandPool(device->vk_device, &info, NULL, &device->cpools[qf]));
    }
}



static void destroy_cpools(DvzDevice* device)
{
    ANN(device);
    log_trace("destroy command pool(s)");
    for (uint32_t i = 0; i < DVZ_MAX_QUEUE_FAMILIES; i++)
    {
        if (device->cpools[i] != VK_NULL_HANDLE)
        {
            vkDestroyCommandPool(device->vk_device, device->cpools[i], NULL);
            device->cpools[i] = VK_NULL_HANDLE;
        }
    }
}



typedef struct DvzDescriptorPoolPage
{
    VkDescriptorPool pool;
    uint32_t capacity[DVZ_DESCRIPTOR_TYPE_COUNT];
    uint32_t used[DVZ_DESCRIPTOR_TYPE_COUNT];
    uint32_t sets_used;
    struct DvzDescriptorPoolPage* next;
} DvzDescriptorPoolPage;

static VkResult _descriptor_pool_page(
    DvzDevice* device, const uint32_t demand[DVZ_DESCRIPTOR_TYPE_COUNT], DvzDescriptorPoolPage** out)
{
    DvzDescriptorPoolPage* page = dvz_calloc(1, sizeof(DvzDescriptorPoolPage));
    if (page == NULL)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkDescriptorPoolSize sizes[DVZ_DESCRIPTOR_TYPE_COUNT] = {0};
    for (uint32_t i = 0; i < DVZ_DESCRIPTOR_TYPE_COUNT; i++)
    {
        page->capacity[i] = demand != NULL && demand[i] > DVZ_MAX_DESCRIPTOR_SETS
                                ? demand[i] : DVZ_MAX_DESCRIPTOR_SETS;
        sizes[i] = (VkDescriptorPoolSize){(VkDescriptorType)i, page->capacity[i]};
    }
    VkDescriptorPoolCreateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT,
        .maxSets = DVZ_MAX_DESCRIPTOR_SETS * DVZ_DESCRIPTOR_TYPE_COUNT,
        .poolSizeCount = DVZ_DESCRIPTOR_TYPE_COUNT,
        .pPoolSizes = sizes,
    };
    VkResult result = vkCreateDescriptorPool(device->vk_device, &info, NULL, &page->pool);
    if (result != VK_SUCCESS)
    {
        dvz_free(page);
        return result;
    }
    page->next = device->descriptor_pages;
    device->descriptor_pages = page;
    *out = page;
    return VK_SUCCESS;
}

static void create_dpool(DvzDevice* device)
{
    DvzDescriptorPoolPage* page = NULL;
    VkResult result = _descriptor_pool_page(device, NULL, &page);
    if (result != VK_SUCCESS)
    {
        log_error("failed to create descriptor pool: %d", (int)result);
        return;
    }
    device->dpool = page->pool;
}

static void destroy_dpool(DvzDevice* device)
{
    DvzDescriptorPoolPage* page = device->descriptor_pages;
    while (page != NULL)
    {
        DvzDescriptorPoolPage* next = page->next;
        if (device->vk_device != VK_NULL_HANDLE)
            vkDestroyDescriptorPool(device->vk_device, page->pool, NULL);
        dvz_free(page);
        page = next;
    }
    device->descriptor_pages = NULL;
    device->dpool = VK_NULL_HANDLE;
}

static void _descriptor_pool_discard(DvzDevice* device, DvzDescriptorPoolPage* page)
{
    // Only a newly-created page with no successful allocation can be rolled back here.
    ASSERT(page->sets_used == 0);
    DvzDescriptorPoolPage** link = &device->descriptor_pages;
    while (*link != NULL && *link != page)
        link = &(*link)->next;
    ASSERT(*link == page);
    *link = page->next;
    vkDestroyDescriptorPool(device->vk_device, page->pool, NULL);
    dvz_free(page);
}

VkResult _dvz_device_descriptors_allocate(
    DvzDevice* device, uint32_t count, const VkDescriptorSetLayout* layouts,
    const uint32_t demand[DVZ_DESCRIPTOR_TYPE_COUNT], VkDescriptorPool* pool, VkDescriptorSet* sets)
{
    DvzDescriptorPoolPage* created = NULL;
    DvzDescriptorPoolPage* page = device->descriptor_pages;
    for (; page != NULL; page = page->next)
    {
        bool fits = count <= DVZ_MAX_DESCRIPTOR_SETS * DVZ_DESCRIPTOR_TYPE_COUNT - page->sets_used;
        for (uint32_t i = 0; i < DVZ_DESCRIPTOR_TYPE_COUNT; i++)
            fits = fits && demand[i] <= page->capacity[i] - page->used[i];
        if (fits)
            break;
    }
    if (page == NULL)
    {
        VkResult result = _descriptor_pool_page(device, demand, &page);
        if (result != VK_SUCCESS)
            return result;
        created = page;
    }
    VkDescriptorSetAllocateInfo info = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool = page->pool,
        .descriptorSetCount = count,
        .pSetLayouts = layouts,
    };
    VkResult result = vkAllocateDescriptorSets(device->vk_device, &info, sets);
    // External raw pool users or fragmentation can defeat the managed budget. Retry once.
    if (result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL)
    {
        if (created != NULL)
            _descriptor_pool_discard(device, created);
        created = NULL;
        result = _descriptor_pool_page(device, demand, &page);
        if (result != VK_SUCCESS)
            return result;
        created = page;
        info.descriptorPool = page->pool;
        result = vkAllocateDescriptorSets(device->vk_device, &info, sets);
    }
    if (result != VK_SUCCESS)
    {
        if (created != NULL)
            _descriptor_pool_discard(device, created);
        return result;
    }
    page->sets_used += count;
    for (uint32_t i = 0; i < DVZ_DESCRIPTOR_TYPE_COUNT; i++)
        page->used[i] += demand[i];
    *pool = page->pool;
    return VK_SUCCESS;
}

VkResult _dvz_device_descriptors_free(
    DvzDevice* device, VkDescriptorPool pool, uint32_t count, const uint32_t demand[DVZ_DESCRIPTOR_TYPE_COUNT],
    const VkDescriptorSet* sets)
{
    VkResult result = vkFreeDescriptorSets(device->vk_device, pool, count, sets);
    if (result != VK_SUCCESS)
        return result;
    for (DvzDescriptorPoolPage* page = device->descriptor_pages; page != NULL; page = page->next)
    {
        if (page->pool != pool)
            continue;
        ASSERT(page->sets_used >= count);
        page->sets_used -= count;
        for (uint32_t i = 0; i < DVZ_DESCRIPTOR_TYPE_COUNT; i++)
        {
            ASSERT(page->used[i] >= demand[i]);
            page->used[i] -= demand[i];
        }
        break;
    }
    return result;
}



/*************************************************************************************************/
/*  Device                                                                                       */
/*************************************************************************************************/

#define DVZ_DEVICE_CONFIG_KNOWN_FLAGS 0u



static bool _device_config_validate(const DvzDeviceConfig* cfg)
{
    if (cfg == NULL)
        return false;
    if (!DVZ_STRUCT_VALID(cfg, DvzDeviceConfig, DVZ_DEVICE_CONFIG_KNOWN_FLAGS))
    {
        log_error("invalid DvzDeviceConfig ABI prologue");
        return false;
    }
    return true;
}

/**
 * Return default configuration values for creating a device.
 *
 * @param instance source instance
 * @return initialized device configuration with sensible defaults
 */
DvzDeviceConfig dvz_device_config(DvzInstance* instance)
{
    INIT(DvzDeviceConfig, cfg);
    cfg.struct_size = DVZ_STRUCT_SIZE(DvzDeviceConfig);
    cfg.instance = instance;
    cfg.gpu_index = 0;
    return cfg;
}



/**
 * Select the GPU index used for device creation.
 *
 * @param cfg device configuration
 * @param gpu_index selected GPU index
 * @return true when the index has been stored
 */
bool dvz_device_config_set_gpu_index(DvzDeviceConfig* cfg, uint32_t gpu_index)
{
    if (!_device_config_validate(cfg))
        return false;
    cfg->gpu_index = gpu_index;
    return true;
}



/**
 * Add a queue request to a device configuration.
 *
 * @param cfg device configuration
 * @param family queue family index
 * @param count number of requested queues
 * @return true when the request has been applied
 */
bool dvz_device_config_request_queue(DvzDeviceConfig* cfg, uint32_t family, uint32_t count)
{
    if (!_device_config_validate(cfg))
        return false;
    if (count == 0)
    {
        return false;
    }
    if (family >= DVZ_MAX_QUEUE_FAMILIES)
    {
        return false;
    }
    for (uint32_t i = 0; i < cfg->queue_request_count; i++)
    {
        if (cfg->queue_requests[i].family == family)
        {
            cfg->queue_requests[i].count += count;
            return true;
        }
    }
    if (cfg->queue_request_count >= DVZ_MAX_QUEUE_FAMILIES)
    {
        return false;
    }
    cfg->queue_requests[cfg->queue_request_count++] = (DvzDeviceQueueRequest){
        .family = family,
        .count = count,
    };
    return true;
}



/**
 * Add an extension request to a device configuration.
 *
 * @param cfg device configuration
 * @param extension extension name to request
 * @return true when the request has been appended
 */
bool dvz_device_config_request_extension(DvzDeviceConfig* cfg, const char* extension)
{
    ANN(extension);
    if (!_device_config_validate(cfg))
        return false;

    if (cfg->extension_count >= DVZ_MAX_REQ_EXTENSIONS)
    {
        return false;
    }
    if (_dvz_has_config_string(cfg->extension_count, cfg->extensions, extension))
    {
        return false;
    }
    cfg->extensions[cfg->extension_count++] = extension;
    return true;
}



/**
 * Toggle canvas extension requests on a device configuration.
 *
 * @param cfg device configuration
 * @param enabled whether canvas extensions should be requested
 */
void dvz_device_config_enable_canvas_extensions(DvzDeviceConfig* cfg, bool enabled)
{
    if (!_device_config_validate(cfg))
        return;
    cfg->enable_canvas_extensions = enabled;
}



/**
 * Copy Vulkan 1.0 features into a device configuration.
 *
 * @param cfg device configuration
 * @param features Vulkan 1.0 features
 */
void dvz_device_config_set_features10(
    DvzDeviceConfig* cfg, const VkPhysicalDeviceFeatures* features)
{
    ANN(features);
    if (!_device_config_validate(cfg))
        return;
    dvz_memcpy(
        &cfg->features10, sizeof(VkPhysicalDeviceFeatures), features,
        sizeof(VkPhysicalDeviceFeatures));
    cfg->has_features10 = true;
}



/**
 * Copy Vulkan 1.1 features into a device configuration.
 *
 * @param cfg device configuration
 * @param features Vulkan 1.1 features
 */
void dvz_device_config_set_features11(
    DvzDeviceConfig* cfg, const VkPhysicalDeviceVulkan11Features* features)
{
    ANN(features);
    if (!_device_config_validate(cfg))
        return;
    dvz_memcpy(
        &cfg->features11, sizeof(VkPhysicalDeviceVulkan11Features), features,
        sizeof(VkPhysicalDeviceVulkan11Features));
    cfg->has_features11 = true;
}



/**
 * Copy Vulkan 1.2 features into a device configuration.
 *
 * @param cfg device configuration
 * @param features Vulkan 1.2 features
 */
void dvz_device_config_set_features12(
    DvzDeviceConfig* cfg, const VkPhysicalDeviceVulkan12Features* features)
{
    ANN(features);
    if (!_device_config_validate(cfg))
        return;
    dvz_memcpy(
        &cfg->features12, sizeof(VkPhysicalDeviceVulkan12Features), features,
        sizeof(VkPhysicalDeviceVulkan12Features));
    cfg->has_features12 = true;
}



/**
 * Copy Vulkan 1.3 features into a device configuration.
 *
 * @param cfg device configuration
 * @param features Vulkan 1.3 features
 */
void dvz_device_config_set_features13(
    DvzDeviceConfig* cfg, const VkPhysicalDeviceVulkan13Features* features)
{
    ANN(features);
    if (!_device_config_validate(cfg))
        return;
    dvz_memcpy(
        &cfg->features13, sizeof(VkPhysicalDeviceVulkan13Features), features,
        sizeof(VkPhysicalDeviceVulkan13Features));
    cfg->has_features13 = true;
}



/**
 * Create a logical device from a configuration in one step.
 *
 * @param cfg device configuration
 * @return created device, or `NULL` on failure
 */
DvzDevice* dvz_device_create(const DvzDeviceConfig* cfg)
{
    if (!_device_config_validate(cfg))
        return NULL;
    ANN(cfg->instance);

    uint32_t gpu_count = 0;
    DvzGpu* gpus = dvz_instance_gpus(cfg->instance, &gpu_count);
    if (gpus == NULL || gpu_count == 0)
    {
        log_error("cannot create device because no GPU is available");
        return NULL;
    }
    if (cfg->gpu_index >= gpu_count)
    {
        log_error(
            "cannot create device because GPU index %u is out of range (count=%u)", cfg->gpu_index,
            gpu_count);
        return NULL;
    }
    DvzGpu* gpu = &gpus[cfg->gpu_index];

    DvzDevice* device = (DvzDevice*)dvz_calloc(1, sizeof(DvzDevice));
    if (device == NULL)
    {
        log_error("unable to allocate device");
        return NULL;
    }

    dvz_gpu_device(gpu, device);
    device->is_heap_allocated = true;

    for (uint32_t i = 0; i < cfg->queue_request_count; i++)
    {
        dvz_device_request_queues(
            device, cfg->queue_requests[i].family, cfg->queue_requests[i].count);
    }
    for (uint32_t i = 0; i < cfg->extension_count; i++)
    {
        dvz_device_request_extension(device, cfg->extensions[i]);
    }
    if (cfg->enable_canvas_extensions)
    {
        dvz_device_request_canvas_extensions(device);
    }

    if (cfg->has_features10)
    {
        dvz_memcpy(
            dvz_device_request_features10(device), sizeof(VkPhysicalDeviceFeatures),
            &cfg->features10,
            sizeof(VkPhysicalDeviceFeatures));
    }
    if (cfg->has_features11)
    {
        VkPhysicalDeviceVulkan11Features* features11 = dvz_device_request_features11(device);
        dvz_memcpy(
            features11, sizeof(VkPhysicalDeviceVulkan11Features), &cfg->features11,
            sizeof(VkPhysicalDeviceVulkan11Features));
        features11->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        features11->pNext = NULL;
    }
    if (cfg->has_features12)
    {
        VkPhysicalDeviceVulkan12Features* features12 = dvz_device_request_features12(device);
        dvz_memcpy(
            features12, sizeof(VkPhysicalDeviceVulkan12Features), &cfg->features12,
            sizeof(VkPhysicalDeviceVulkan12Features));
        features12->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        features12->pNext = dvz_device_request_features11(device);
    }
    if (cfg->has_features13)
    {
        VkPhysicalDeviceVulkan13Features* features13 = dvz_device_request_features13(device);
        dvz_memcpy(
            features13, sizeof(VkPhysicalDeviceVulkan13Features), &cfg->features13,
            sizeof(VkPhysicalDeviceVulkan13Features));
        features13->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        features13->pNext = dvz_device_request_features12(device);
    }

    if (dvz_device_build(device) != 0)
    {
        dvz_device_destroy(device);
        return NULL;
    }
    return device;
}



void dvz_gpu_device(DvzGpu* gpu, DvzDevice* device)
{
    ANN(gpu);
    ANN(device);

    device->gpu = gpu;
    device->is_heap_allocated = false;

    // Features using v2 API with features structs chain.
    fill_features(device);

    dvz_obj_init(&device->obj);
}



void dvz_device_request_queues(DvzDevice* device, uint32_t family, uint32_t count)
{
    ANN(device);
    if (family >= DVZ_MAX_QUEUE_FAMILIES)
    {
        log_warn("invalid requested queue family: %d", family);
        return;
    }
    ASSERT(family < DVZ_MAX_QUEUE_FAMILIES);

    uint32_t max = device->gpu->queue_caps.queue_count[family];
    if (count > max)
    {
        log_error(
            "cannot request %d queues on family %d which only supports %d queues", //
            count, family, max);
        return;
    }

    uint32_t queue_idx = 0; // local to each family
    for (uint32_t i = 0; i < count; i++)
    {
        ASSERT(device->queues.queue_count < DVZ_QUEUE_COUNT);
        DvzQueue* queue = &device->queues.queues[device->queues.queue_count++];
        queue->family_idx = family;
        queue->queue_idx = queue_idx++;
    }
}



int dvz_device_build(DvzDevice* device)
{
    ANN(device);

    if (device->vk_device != VK_NULL_HANDLE || dvz_obj_is_created(&device->obj))
    {
        log_error("cannot build a device twice without destroying it first");
        return 1;
    }

    // NOTE: if the GPU supports extension VK_KHR_portability_subset, it must be requested
    if (dvz_gpu_has_extension(device->gpu, "VK_KHR_portability_subset"))
    {
        dvz_device_request_extension(device, "VK_KHR_portability_subset");
    }

    // From the requested queues, get the number of queues per queue family.
    uint32_t qfn = 0;
    uint32_t qfi[DVZ_MAX_QUEUE_FAMILIES] = {0};
    uint32_t qfc[DVZ_MAX_QUEUE_FAMILIES] = {0};
    queues_per_family(&device->queues, &qfn, qfi, qfc);
    ASSERT(qfn > 0);

    // Device creation info structure.
    device->info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;

    // Queue family info.
    VkDeviceQueueCreateInfo queue_families_info[DVZ_MAX_QUEUE_FAMILIES] = {0};
    float priorities[DVZ_QUEUE_COUNT] = {0};
    for (uint32_t i = 0; i < device->queues.queue_count; i++)
        priorities[i] = 1.0f;
    fill_queue_requests(qfn, qfi, qfc, queue_families_info, priorities);
    if (qfn == 0)
    {
        log_error("at least one queue must be requested to create the device");
        return 1;
    }
    ASSERT(qfn > 0);
    device->info.queueCreateInfoCount = qfn;
    device->info.pQueueCreateInfos = queue_families_info;

    // Extensions.
    device->info.enabledExtensionCount = device->req_extension_count;
    device->info.ppEnabledExtensionNames = (const char* const*)device->req_extensions;

    // Features using v2 API with features structs chain.
    device->info.pNext = &device->features;

    // Create the device.
    log_trace("creating the Vulkan device");
    VK_RETURN_RESULT(
        vkCreateDevice(device->gpu->pdevice, &device->info, NULL, &device->vk_device));
    if (out)
        return out;
    volkLoadDevice(device->vk_device);
    log_trace("Vulkan device created");

    // Create the Vulkan queues.
    create_queues(device);

    // Create the command pools for each queue family.
    create_cpools(device, qfn, qfi, qfc);

    // Create the descriptor pool.
    create_dpool(device);
    if (device->dpool == VK_NULL_HANDLE)
        return -1;

    dvz_obj_created(&device->obj);
    log_trace("DvzDevice created");
    return out;
}



VkDevice dvz_device_handle(DvzDevice* device)
{
    ANN(device);
    return device->vk_device;
}



/**
 * Return the Vulkan physical device used by this logical device.
 *
 * @param device the device
 * @return the Vulkan physical device handle
 */
VkPhysicalDevice dvz_device_physical_device(DvzDevice* device)
{
    ANN(device);
    ANN(device->gpu);
    return device->gpu->pdevice;
}



/**
 * Return the Vulkan 1.0 feature set enabled on this device.
 *
 * @param device the device
 * @return immutable pointer to enabled Vulkan 1.0 features
 */
const VkPhysicalDeviceFeatures* dvz_device_features10(DvzDevice* device)
{
    ANN(device);
    return &device->features.features;
}



DvzQueue* dvz_device_queue(DvzDevice* device, DvzQueueRole role)
{
    ANN(device);
    ANN(&device->queues);
    if (device->queues.queue_count == 0)
    {
        log_warn("there are no queues in DvzDevice.queues (DvzQueues struct)");
        return NULL;
    }
    return dvz_queue_from_role(&device->queues, role);
}



VkCommandPool dvz_device_command_pool(DvzDevice* device, uint32_t queue_family)
{
    ANN(device);
    ASSERT(queue_family < DVZ_MAX_QUEUE_FAMILIES);
    return device->cpools[queue_family];
}



/**
 * Return the descriptor pool associated to a device.
 *
 * @param device the device
 * @return the Vulkan descriptor pool
 */
VkDescriptorPool dvz_device_descriptor_pool(DvzDevice* device)
{
    ANN(device);
    return device->dpool;
}



/**
 * Wait for a device to become idle and return the Vulkan result.
 *
 * Only VK_SUCCESS proves that submitted work completed. VK_ERROR_DEVICE_LOST permits device-loss
 * teardown; any other failure proves nothing about pending work.
 *
 * @param device the device
 * @return the vkDeviceWaitIdle() result
 */
VkResult _dvz_device_wait_result(DvzDevice* device)
{
    ANN(device);
    return vkDeviceWaitIdle(device->vk_device);
}



void dvz_device_wait(DvzDevice* device)
{
    ANN(device);
    VkResult res = _dvz_device_wait_result(device);
    if (res != VK_SUCCESS)
        log_error("device wait failed (VkResult %d)", res);
}



void dvz_device_destroy(DvzDevice* device)
{
    if (device == NULL)
    {
        return;
    }
    if (device->obj.status == DVZ_OBJECT_STATUS_DESTROYED)
    {
        return;
    }
    bool is_heap_allocated = device->is_heap_allocated;

    if (device->vk_device != VK_NULL_HANDLE)
    {
        // Destroy pools.
        destroy_dpool(device);
        destroy_cpools(device);

        // Destroy device.
        log_trace("destroying the device");
        vkDestroyDevice(device->vk_device, NULL);
        device->vk_device = VK_NULL_HANDLE;
        log_trace("device destroyed");
    }
    else
    {
        device->dpool = VK_NULL_HANDLE;
        for (uint32_t i = 0; i < DVZ_MAX_QUEUE_FAMILIES; i++)
        {
            device->cpools[i] = VK_NULL_HANDLE;
        }
    }

    dvz_free_strings(device->req_extension_count, device->req_extensions);
    for (uint32_t i = 0; i < DVZ_MAX_REQ_EXTENSIONS; i++)
    {
        device->req_extensions[i] = NULL;
    }
    device->req_extension_count = 0;
    dvz_obj_destroyed(&device->obj);

    if (is_heap_allocated)
    {
        dvz_free(device);
    }
}



/*************************************************************************************************/
/*  Extensions & features                                                                        */
/*************************************************************************************************/

bool dvz_device_request_extension(DvzDevice* device, const char* extension)
{
    ANN(device);
    ANN(extension);

    ANN(device->req_extensions);
    ASSERT(device->req_extension_count < DVZ_MAX_REQ_EXTENSIONS - 1);

    if (device->gpu != NULL && !dvz_gpu_has_extension(device->gpu, extension))
    {
        log_trace("skip unsupported device extension %s", extension);
        return false;
    }

#if defined(VK_KHR_present_mode_fifo_latest_ready)
    const bool fifo_latest_ready =
        strcmp(extension, VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME) == 0 ||
        strcmp(extension, VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME) == 0;
    if (fifo_latest_ready)
    {
        if (device->gpu->features.sType == 0)
            dvz_gpu_probe_features(device->gpu);
        if (!device->gpu->present_mode_fifo_latest_ready.presentModeFifoLatestReady)
        {
            log_trace("skip device extension %s because its feature is unsupported", extension);
            return false;
        }
        if (device->present_mode_fifo_latest_ready.sType == 0)
        {
            device->present_mode_fifo_latest_ready =
                (VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR){
                    .sType =
                        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR,
                    .pNext = device->features.pNext,
                    .presentModeFifoLatestReady = VK_TRUE,
                };
            device->features.pNext = &device->present_mode_fifo_latest_ready;
        }
    }
#endif

    log_trace("request device extensions %s", extension);

    if (!dvz_strings_contains(device->req_extension_count, device->req_extensions, extension))
    {
        device->req_extensions[device->req_extension_count++] = dvz_strdup(extension);
        return true;
    }

    return false;
}



bool dvz_device_has_extension(DvzDevice* device, const char* extension)
{
    ANN(device);
    ANN(extension);

    ANN(device->req_extensions);
    ASSERT(device->req_extension_count < DVZ_MAX_REQ_EXTENSIONS - 1);

    return dvz_strings_contains(device->req_extension_count, device->req_extensions, extension);
}



void dvz_device_request_canvas_extensions(DvzDevice* device)
{
    ANN(device);

    dvz_device_request_extension(device, VK_KHR_SWAPCHAIN_EXTENSION_NAME);

#if defined(VK_KHR_present_mode_fifo_latest_ready)
    if (dvz_gpu_has_extension(device->gpu, VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME))
    {
        dvz_device_request_extension(
            device, VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
    }
    else if (
        dvz_gpu_has_extension(device->gpu, VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME))
    {
        dvz_device_request_extension(
            device, VK_EXT_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
    }
#endif

    // NOTE: already core in Vulkan 1.3, so not needed.
    dvz_device_request_extension(device, VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    dvz_device_request_extension(device, VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME);
    dvz_device_request_extension(device, VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME);

#if OS_LINUX
    dvz_device_request_extension(device, VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
    dvz_device_request_extension(device, VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
#elif OS_WINDOWS
    dvz_device_request_extension(device, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME);
    dvz_device_request_extension(device, VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME);
#endif
}



VkPhysicalDeviceFeatures* dvz_device_request_features10(DvzDevice* device)
{
    ANN(device);
    return &device->features.features;
}



VkPhysicalDeviceVulkan11Features* dvz_device_request_features11(DvzDevice* device)
{
    ANN(device);
    return &device->features11;
}



VkPhysicalDeviceVulkan12Features* dvz_device_request_features12(DvzDevice* device)
{
    ANN(device);
    return &device->features12;
}



VkPhysicalDeviceVulkan13Features* dvz_device_request_features13(DvzDevice* device)
{
    ANN(device);
    return &device->features13;
}
