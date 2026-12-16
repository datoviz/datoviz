/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include "datoviz/vk/gpu_ctx.h"

DvzGpuCtx* _dvz_gpu_ctx_optional_sample_shading(const DvzGpuCtxConfig* cfg);
uint32_t _dvz_gpu_ctx_validation_mode(const DvzGpuCtx* ctx);
uint64_t _dvz_gpu_ctx_memory_layout(const DvzGpuCtx* ctx);
uint64_t _dvz_gpu_ctx_device_settings(const DvzGpuCtx* ctx);
