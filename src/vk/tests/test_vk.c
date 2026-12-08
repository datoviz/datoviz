/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing Vulkan                                                                               */
/*************************************************************************************************/



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "_assertions.h"
#include "_log.h"
#include "datoviz/vk/instance.h"

#include "test_vk.h"
#include "testing.h"



/*************************************************************************************************/
/*  Sanitizer detection                                                                          */
/*************************************************************************************************/

#ifndef DVZ_HAS_FEATURE
#if defined(__has_feature)
#define DVZ_HAS_FEATURE(x) __has_feature(x)
#else
#define DVZ_HAS_FEATURE(x) 0
#endif
#endif

#ifndef DVZ_USING_MSAN
#if DVZ_HAS_FEATURE(memory_sanitizer) || defined(__SANITIZE_MEMORY__)
#define DVZ_USING_MSAN 1
#else
#define DVZ_USING_MSAN 0
#endif
#endif

#ifndef DVZ_USING_TSAN
#if DVZ_HAS_FEATURE(thread_sanitizer) || defined(__SANITIZE_THREAD__)
#define DVZ_USING_TSAN 1
#else
#define DVZ_USING_TSAN 0
#endif
#endif



/*************************************************************************************************/
/*  Entry-point                                                                                  */
/*************************************************************************************************/

/**
 * Skip Vulkan tests when the current runtime cannot create a Vulkan instance.
 *
 * @param suite test context
 * @param item current test case
 * @returns NULL when Vulkan is available, otherwise a skip reason
 */
static const char* _vk_skip_unless_runtime(TstContext* suite, const TstCase* item)
{
    (void)suite;
    (void)item;

    DvzInstanceConfig cfg = dvz_instance_config();
    cfg.flags = 0;
    DvzInstance* instance = dvz_instance_create(&cfg);
    if (instance == NULL)
    {
        return "requires Vulkan runtime";
    }
    dvz_instance_destroy(instance);
    return NULL;
}



#define TST_VK_CASE(test)                                                                         \
    do                                                                                            \
    {                                                                                             \
        TstCaseDesc _tst_desc = tst_case_desc(#test, #test, (test));                              \
        _tst_desc.tags = tags;                                                                    \
        _tst_desc.resources = TST_RES_GPU | TST_RES_VULKAN;                                       \
        _tst_desc.run_flags = TST_RUN_CASE_ADAPTER_EXEMPT;                                        \
        _tst_desc.isolation = TST_ISOLATION_PROCESS;                                              \
        _tst_desc.skip = _vk_skip_unless_runtime;                                                 \
        tst_suite_add_case((suite), _tst_desc);                                                   \
    } while (0)

#define TST_VK_SELECTED_CASE(test)                                                                \
    do                                                                                            \
    {                                                                                             \
        TstCaseDesc _tst_desc = tst_case_desc(#test, #test, (test));                              \
        _tst_desc.tags = tags;                                                                    \
        _tst_desc.resources = TST_RES_GPU | TST_RES_VULKAN;                                       \
        _tst_desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;                                     \
        _tst_desc.isolation = TST_ISOLATION_PROCESS;                                              \
        _tst_desc.skip = _vk_skip_unless_runtime;                                                 \
        tst_suite_add_case((suite), _tst_desc);                                                   \
    } while (0)



int test_vk(TstSuite* suite)
{
    ANN(suite);

    const char* tags = "vk";
    TST_MODULE(suite, tags);

    // Preserve the public production-default constructor contract.
    TST_CASE(test_gpu_ctx_config_validation_default);
    TST_VK_SELECTED_CASE(test_gpu_ctx_loader_scope);

    // Instance enumeration and validation do not execute selected-device work.
    TST_VK_CASE(test_instance_layers);
    TST_VK_CASE(test_instance_extensions);
    TST_VK_CASE(test_instance_creation);
    TST_VK_CASE(test_instance_validation_features);
    TST_VK_CASE(test_instance_invalid_layer);

    TST_VK_SELECTED_CASE(test_gpu_props);
    TST_VK_SELECTED_CASE(test_gpu_memprops);
    TST_VK_SELECTED_CASE(test_gpu_features);
    TST_VK_SELECTED_CASE(test_gpu_extensions);

    TST_VK_SELECTED_CASE(test_queues_caps);
    // Remaining queue tests use synthetic capabilities and are device-independent.
    TST_CASE(test_queues_basic);
    TST_CASE(test_queues_single_family);
    TST_CASE(test_queues_multiple);
    TST_CASE(test_queues_tie_break);
    TST_CASE(test_queues_no_optional);
    TST_CASE(test_queues_video_roles);
    TST_CASE(test_queues_queue_limits);
    TST_CASE(test_queue_from_role);
    TST_CASE(test_queue_supports);

    TST_VK_SELECTED_CASE(test_device_1);
    TST_VK_SELECTED_CASE(test_device_2);
    // Invalid-index and instance-only device contracts are intentionally exempt.
    TST_VK_CASE(test_device_3);
    TST_VK_CASE(test_device_4);
    TST_VK_SELECTED_CASE(test_device_destroy_rebuild);
    TST_VK_SELECTED_CASE(test_device_build_requires_destroy);



    TST_VK_SELECTED_CASE(test_memory_1);
    TST_VK_SELECTED_CASE(test_memory_provider_allocation_failure);
    {
        TstCaseDesc desc = tst_case_desc(
            "test_memory_import_failure_preserves_create_info",
            "test_memory_import_failure_preserves_create_info",
            test_memory_import_failure_preserves_create_info);
        desc.tags = tags;
        desc.resources = TST_RES_CPU | TST_RES_GLOBAL_STATE;
        desc.isolation = TST_ISOLATION_EXCLUSIVE;
        tst_suite_add_case(suite, desc);
    }
    {
        TstCaseDesc desc = tst_case_desc(
            "test_memory_import_provider_failure", "test_memory_import_provider_failure",
            test_memory_import_provider_failure);
        desc.tags = tags;
        desc.resources = TST_RES_GPU | TST_RES_VULKAN | TST_RES_GLOBAL_STATE | TST_RES_LOG_CAPTURE;
        desc.isolation = TST_ISOLATION_EXCLUSIVE;
        desc.run_flags = TST_RUN_CASE_ADAPTER_SUPPORTED;
        desc.skip = _vk_skip_unless_runtime;
        tst_suite_add_case(suite, desc);
    }
    TST_VK_SELECTED_CASE(test_memory_external_allocator_image);
    TST_VK_SELECTED_CASE(test_memory_interop_buffer_timeline);
    // External-memory helper maintains independent GPU 0 selection pending its interop policy.
    TST_VK_CASE(test_memory_interop_buffer_export);

#if DVZ_HAS_CUDA && !DVZ_ENABLE_ASAN_IN_DEBUG && !DVZ_USING_MSAN && !DVZ_USING_TSAN
    // CUDA device-0 UUID matching owns identity and is exempt from Vulkan index selection.
    TST_VK_CASE(test_memory_cuda_1);
#endif


    return 0;
}
