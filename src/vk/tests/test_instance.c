/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing instance                                                                             */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include "../_gpu_ctx.h"
#include "../macros.h"
#include "../validation.h"
#include "_assertions.h"
#include "_log.h"
#include "datoviz/vk/instance.h"
#include "datoviz_testing.h"
#include "test_vk.h"
#include "testing.h"
#include "vulkan_core.h"



/*************************************************************************************************/
/*  Instance tests                                                                               */
/*************************************************************************************************/

/**
 * Preserve loader uncertainty even when the process later removes the creation override.
 *
 * @param suite test context
 * @param tstitem test case
 * @return zero on success
 */
int test_gpu_ctx_loader_scope(TstContext* suite, const TstCase* tstitem)
{
    (void)tstitem;
    const char* names[] = {"VK_INSTANCE_LAYERS", "VK_LOADER_LAYERS_ENABLE",
                           "VK_LOADER_LAYERS_DISABLE"};
    char* saved[3] = {0};
    for (uint32_t i = 0; i < 3; i++)
    {
        const char* value = getenv(names[i]);
        if (value != NULL)
        {
            saved[i] = (char*)malloc(strlen(value) + 1);
            if (saved[i] == NULL)
            {
                for (uint32_t j = 0; j < i; j++)
                    free(saved[j]);
                AT(false);
            }
            memcpy(saved[i], value, strlen(value) + 1);
        }
    }
    bool env_ok = true;
    for (uint32_t i = 0; i < 3; i++)
        env_ok = tst_unsetenv(names[i]) == 0 && env_ok;
    DvzGpuCtxConfig cfg = dvz_gpu_ctx_config();
    cfg.enable_validation = false;
    cfg.gpu_index = dvz_testing_gpu_index(suite);
    DvzGpuCtx* clean = dvz_gpu_ctx(&cfg);
    uint32_t clean_before = _dvz_gpu_ctx_validation_mode(clean);
    // Disabling all loader layers is a valid override without requiring an installed layer.
    env_ok = tst_setenv(names[2], "*") == 0 && env_ok;
    DvzGpuCtx* uncertain = dvz_gpu_ctx(&cfg);
    uint32_t clean_during = _dvz_gpu_ctx_validation_mode(clean);
    env_ok = tst_unsetenv(names[2]) == 0 && env_ok;
    uint32_t clean_after = _dvz_gpu_ctx_validation_mode(clean);
    uint32_t uncertain_after = _dvz_gpu_ctx_validation_mode(uncertain);
    bool contexts_ok = clean != NULL && uncertain != NULL;
    dvz_gpu_ctx_destroy(uncertain);
    dvz_gpu_ctx_destroy(clean);
    for (uint32_t i = 0; i < 3; i++)
    {
        env_ok = (saved[i] != NULL ? tst_setenv(names[i], saved[i]) : tst_unsetenv(names[i])) == 0 &&
                 env_ok;
        free(saved[i]);
    }
    AT(env_ok && contexts_ok);
    AT(clean_before == 1 && clean_during == 0 && clean_after == 1);
    AT(uncertain_after == 0);
    return 0;
}



int test_instance_layers(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    ANN(tstitem);

    DvzInstanceConfig cfg = dvz_instance_config();
    cfg.flags = 0;
    DvzInstance* instance = dvz_instance_create(&cfg);
    AT(instance != NULL);
    dvz_instance_probe_layers(instance);

    // Call the function under test.
    uint32_t count = 0;
    char** layers = dvz_instance_supported_layers(instance, &count);
    AT(count > 0);
    log_debug("Found %u supported Vulkan layers:", count);

    for (uint32_t i = 0; i < count; i++)
    {
        log_debug("  [%02u] %s", i, layers[i]);
    }

    // Free.
    dvz_instance_destroy(instance);

    return 0;
}



int test_instance_extensions(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    ANN(tstitem);

    DvzInstanceConfig cfg = dvz_instance_config();
    cfg.flags = 0;
    DvzInstance* instance = dvz_instance_create(&cfg);
    AT(instance != NULL);
    dvz_instance_probe_extensions(instance);

    // Call the function under test.
    uint32_t count = 0;
    char** extensions = dvz_instance_supported_extensions(instance, &count);
    AT(count > 0);
    log_debug("Found %u supported Vulkan instance extensions:", count);

    for (uint32_t i = 0; i < count; i++)
    {
        log_debug("  [%02u] %s", i, extensions[i]);
    }

    // Free the array of strings.
    dvz_instance_destroy(instance);

    return 0;
}



int test_instance_creation(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    ANN(tstitem);

    DvzInstanceConfig cfg = dvz_instance_config();
    cfg.flags = DVZ_INSTANCE_VALIDATION_FLAGS;
    cfg.app_name = "Instance test";
    cfg.app_version = 42;
    AT(dvz_instance_config_request_extension(&cfg, VK_EXT_DEBUG_UTILS_EXTENSION_NAME));
    DvzInstance* instance = dvz_instance_create(&cfg);
    AT(instance != NULL);

    // Get Vulkan instance handle.
    VkInstance vk_instance = dvz_instance_handle(instance);
    ANNVK(vk_instance);

    // Destroy the instance.
    dvz_instance_destroy(instance);

    return 0;
}



int test_instance_validation_features(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    ANN(tstitem);

    AT(tst_unsetenv("DVZ_VK_DEBUG_PRINTF") == 0);
    VkValidationFeaturesEXT features = {0};
    _fill_validation_features(&features);
    AT(features.sType == VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT);
    AT(features.enabledValidationFeatureCount == 2);
    AT(features.pEnabledValidationFeatures[0] == VK_VALIDATION_FEATURE_ENABLE_BEST_PRACTICES_EXT);
    AT(
        features.pEnabledValidationFeatures[1] ==
        VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT);

    AT(tst_setenv("DVZ_VK_DEBUG_PRINTF", "1") == 0);
    _fill_validation_features(&features);
    AT(features.enabledValidationFeatureCount == 3);
    AT(
        features.pEnabledValidationFeatures[2] ==
        VK_VALIDATION_FEATURE_ENABLE_DEBUG_PRINTF_EXT);
    AT(tst_unsetenv("DVZ_VK_DEBUG_PRINTF") == 0);
    return 0;
}



int test_instance_invalid_layer(TstContext* suite, const TstCase* tstitem)
{
    ANN(suite);
    ANN(tstitem);

    DvzInstanceConfig cfg = dvz_instance_config();
    cfg.flags = 0;
    cfg.app_name = "Invalid layer test";
    cfg.app_version = 1;
    AT(dvz_instance_config_request_layer(&cfg, "VK_LAYER_DATOVIZ_DOES_NOT_EXIST"));
    DvzInstance* instance = NULL;
    AT_EXPECTED_ERROR(suite, (instance = dvz_instance_create(&cfg)) == NULL);
    return 0;
}
