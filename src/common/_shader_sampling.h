/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>


/**
 * Optional sample shading in the built-in fragment ABI. Pixel frequency is the default.
 * A coverage filter uses specialization constant 0 for its footprint in pixels.
 */
typedef enum
{
    DVZ_SHADER_SAMPLING_PIXEL,
    DVZ_SHADER_SAMPLING_PER_SAMPLE,
    DVZ_SHADER_SAMPLING_DEPTH_FILTER,
} DvzShaderSampling;


/**
 * Resolve the sampling contract for a versioned DRP2 built-in identity.
 *
 * @param family portable shader family
 * @param variant portable shader variant
 * @param version built-in contract revision
 * @return sampling policy for capable multisample backends
 */
static inline DvzShaderSampling
_dvz_shader_sampling(const char* family, const char* variant, uint32_t version)
{
    static const struct
    {
        const char* family;
        const char* variant;
        uint32_t version;
        DvzShaderSampling sampling;
    } contracts[] = {
        {"scene.mesh", "surface_quad", 1, DVZ_SHADER_SAMPLING_PER_SAMPLE},
        {"scene.path", "default", 1, DVZ_SHADER_SAMPLING_DEPTH_FILTER},
    };

    for (uint32_t i = 0; i < sizeof(contracts) / sizeof(contracts[0]); i++)
    {
        if (contracts[i].version == version && strcmp(contracts[i].family, family) == 0 &&
            strcmp(contracts[i].variant, variant) == 0)
            return contracts[i].sampling;
    }
    return DVZ_SHADER_SAMPLING_PIXEL;
}
