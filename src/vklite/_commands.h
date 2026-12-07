/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Commands internals                                                                           */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "obj.h"
#include "datoviz/vklite/commands.h"



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

struct DvzCommands
{
    DvzObject obj;
    DvzDevice* device;
    DvzQueue* queue;

    uint32_t count;
    uint32_t current;
    VkCommandBuffer cmds[DVZ_MAX_SWAPCHAIN_IMAGES];
    bool blocked[DVZ_MAX_SWAPCHAIN_IMAGES];
    bool borrowed_recording;

    /* A submission succeeded but its queue wait failed without device loss, so the GPU may still
       execute these command buffers. They must not be reset, begun again or freed. */
    bool completion_unknown;
};



/*************************************************************************************************/
/*  Internal functions                                                                           */
/*************************************************************************************************/

bool _dvz_commands_completion_unknown(const DvzCommands* cmds);
void _dvz_commands_completion_proven(DvzCommands* cmds);
