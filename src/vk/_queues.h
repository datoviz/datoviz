/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Internal queues helpers                                                                      */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "datoviz/vk/queues.h"
#include "_gpu.h"



/*************************************************************************************************/
/*  Internal functions                                                                           */
/*************************************************************************************************/

DvzQueueCaps* dvz_gpu_queue_caps(DvzGpu* gpu);
VkResult _dvz_queue_wait_result(DvzQueue* queue);
