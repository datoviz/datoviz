/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Descriptors                                                                                  */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stddef.h>
#include <volk.h>

#include "_vk_utils.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_descriptors.h"
#include "_slots.h"
#include "_log.h"
#include "datoviz/vk/device.h"
#include "datoviz/vklite/commands.h"
#include "datoviz/vklite/descriptors.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

static bool _dvz_descriptors_allocated(DvzDescriptors* descriptors)
{
    ANN(descriptors);
    if (descriptors->slots != NULL || descriptors->device != NULL)
    {
        return true;
    }
    for (uint32_t i = 0; i < DVZ_MAX_SETS; i++)
    {
        if (descriptors->vk_descriptors[i] != VK_NULL_HANDLE)
        {
            return true;
        }
    }
    return false;
}

/**
 * Allocate an empty descriptor wrapper.
 *
 * @return allocated descriptor wrapper, or NULL on allocation failure
 */
DvzDescriptors* dvz_descriptors_create_wrapper(void)
{
    DvzDescriptors* descriptors = (DvzDescriptors*)dvz_calloc(1, sizeof(DvzDescriptors));
    return descriptors;
}



void dvz_descriptors(DvzSlots* slots, DvzDescriptors* descriptors)
{
    ANN(slots);
    ANN(descriptors);
    if (_dvz_descriptors_allocated(descriptors))
    {
        log_error("cannot allocate descriptors twice into the same wrapper");
        return;
    }

    dvz_memset(descriptors, sizeof(DvzDescriptors), 0, sizeof(DvzDescriptors));

    DvzDevice* device = dvz_slots_device(slots);
    ANN(device);

    VkDescriptorPool dpool = VK_NULL_HANDLE;
    const uint32_t set_count = dvz_slots_set_count(slots);
    ASSERT(set_count <= DVZ_MAX_SETS);
    if (set_count == 0)
        return;

    VkDescriptorSetLayout set_layouts[DVZ_MAX_SETS] = {0};
    for (uint32_t set = 0; set < set_count; set++)
    {
        set_layouts[set] = dvz_slots_set_layout(slots, set);
    }

    log_trace("allocate descriptor sets");
    VkDescriptorSet allocated[DVZ_MAX_SETS] = {0};
    uint32_t demand[DVZ_DESCRIPTOR_TYPE_COUNT] = {0};
    for (uint32_t set = 0; set < set_count; set++)
        for (uint32_t binding = 0; binding < DVZ_MAX_BINDINGS; binding++)
            if (slots->binding_configured[set][binding])
            {
                VkDescriptorSetLayoutBinding* row = &slots->bindings[set][binding];
                if ((uint32_t)row->descriptorType >= DVZ_DESCRIPTOR_TYPE_COUNT ||
                    UINT32_MAX - demand[row->descriptorType] < row->descriptorCount)
                {
                    log_error("unsupported descriptor pool demand");
                    return;
                }
                demand[row->descriptorType] += row->descriptorCount;
            }
    VkResult result = _dvz_device_descriptors_allocate(
        device, set_count, set_layouts, demand, &dpool, allocated);
    if (result != VK_SUCCESS)
    {
        log_error("failed to allocate descriptor sets: %d", (int)result);
        return;
    }

    dvz_memcpy(
        descriptors->vk_descriptors, sizeof(descriptors->vk_descriptors), allocated,
        sizeof(allocated));
    descriptors->device = device;
    descriptors->slots = slots;
    descriptors->vk_pool = dpool;
    dvz_memcpy(descriptors->demand, sizeof(descriptors->demand), demand, sizeof(demand));
    descriptors->set_count = set_count;
}



/**
 * Return the number of descriptor sets allocated by the wrapper.
 *
 * @param descriptors the descriptors
 * @return the descriptor set count
 */
uint32_t dvz_descriptors_set_count(DvzDescriptors* descriptors)
{
    ANN(descriptors);
    return descriptors->set_count;
}



/**
 * Return a Vulkan descriptor-set handle by set index.
 *
 * @param descriptors the descriptors
 * @param set the descriptor set index
 * @return the descriptor set handle
 */
VkDescriptorSet dvz_descriptors_handle(DvzDescriptors* descriptors, uint32_t set)
{
    ANN(descriptors);
    ASSERT(set < dvz_descriptors_set_count(descriptors));
    return descriptors->vk_descriptors[set];
}



void dvz_descriptors_buffer(
    DvzDescriptors* descriptors, uint32_t set, uint32_t binding, uint32_t array_idx,
    VkBuffer vk_buffer, DvzSize offset, DvzSize size)
{
    ANN(descriptors);

    DvzDevice* device = descriptors->device;
    ANN(device);
    VkDevice vkd = dvz_device_handle(device);
    ANNVK(vkd);

    DvzSlots* slots = descriptors->slots;
    ANN(slots);

    VkDescriptorBufferInfo buf_info = {0};
    buf_info.buffer = vk_buffer;
    buf_info.offset = offset;
    buf_info.range = size;

    VkWriteDescriptorSet dsw = {0};
    dsw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    dsw.descriptorType = dvz_slots_descriptor_type(slots, set, binding);
    dsw.dstSet = dvz_descriptors_handle(descriptors, set);
    dsw.dstBinding = binding;
    dsw.dstArrayElement = array_idx;
    dsw.descriptorCount = 1;
    dsw.pBufferInfo = &buf_info;

    vkUpdateDescriptorSets(vkd, 1, &dsw, 0, NULL);
}



void dvz_descriptors_image(
    DvzDescriptors* descriptors, uint32_t set, uint32_t binding, uint32_t array_idx,
    VkImageLayout layout, VkImageView view, VkSampler sampler)
{
    ANN(descriptors);

    DvzDevice* device = descriptors->device;
    ANN(device);
    VkDevice vkd = dvz_device_handle(device);
    ANNVK(vkd);

    DvzSlots* slots = descriptors->slots;
    ANN(slots);

    VkDescriptorImageInfo img_info = {0};
    img_info.imageLayout = layout;
    img_info.imageView = view;
    img_info.sampler = sampler;

    VkWriteDescriptorSet dsw = {0};
    dsw.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    dsw.dstSet = dvz_descriptors_handle(descriptors, set);
    dsw.dstBinding = binding;
    dsw.dstArrayElement = array_idx;
    dsw.descriptorCount = 1;
    dsw.descriptorType = dvz_slots_descriptor_type(slots, set, binding);
    dsw.pImageInfo = &img_info;

    vkUpdateDescriptorSets(vkd, 1, &dsw, 0, NULL);
}



void dvz_cmd_bind_descriptors(
    DvzCommands* cmds, VkPipelineBindPoint bind_point, DvzDescriptors* descriptors,
    uint32_t first_set, uint32_t set_count, uint32_t dynamic_count, uint32_t* dynamic_idxs)
{
    ANN(cmds);
    ANN(descriptors);

    DvzSlots* slots = descriptors->slots;
    ANN(slots);
    ASSERT(first_set + set_count <= dvz_descriptors_set_count(descriptors));

    VkCommandBuffer cmd = dvz_commands_handle(cmds);
    ANNVK(cmd);

    vkCmdBindDescriptorSets(
        cmd, bind_point, dvz_slots_handle(slots), //
        first_set, set_count, &descriptors->vk_descriptors[first_set], dynamic_count,
        dynamic_idxs);
}



/**
 * Free a descriptor wrapper allocated by dvz_descriptors_create().
 *
 * @param descriptors descriptor wrapper to free
 */
void dvz_descriptors_free(DvzDescriptors* descriptors)
{
    if (descriptors == NULL)
    {
        return;
    }
    if (descriptors->device != NULL && descriptors->vk_pool != VK_NULL_HANDLE &&
        descriptors->set_count > 0)
    {
        VkDevice vkd = dvz_device_handle(descriptors->device);
        if (vkd != VK_NULL_HANDLE)
        {
            VkResult res = _dvz_device_descriptors_free(
                descriptors->device, descriptors->vk_pool, descriptors->set_count,
                descriptors->demand, descriptors->vk_descriptors);
            if (res != VK_SUCCESS)
                log_error("failed to free descriptor sets: %d", (int)res);
        }
    }
    dvz_free(descriptors);
}
