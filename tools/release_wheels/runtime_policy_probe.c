/* Installed-artifact policy probe. Never submits the deliberately invalid command buffer. */
#include <stdio.h>
#include <string.h>
#include <datoviz.h>
#include <datoviz/advanced.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/**
 * Check Release defaults or prove explicit synchronization validation is active.
 * @param argc number of arguments
 * @param argv mode and Vulkan loader path for the validation control
 * @return zero on the required policy result, nonzero on missing capability or failure
 */
int main(int argc, char** argv)
{
    DvzGpuCtxConfig cfg = dvz_gpu_ctx_config();
    if (cfg.enable_validation || strstr(dvz_version(), "DEBUG") != NULL)
        return 1;
    if (argc == 2 && strcmp(argv[1], "default") == 0)
    {
        printf("default-validation: off\n");
        return 0;
    }
    if (argc != 3 || strcmp(argv[1], "validation") != 0)
        return 2;
#ifdef _WIN32
    HMODULE loader = LoadLibraryA(argv[2]);
    PFN_vkGetInstanceProcAddr get_proc = loader ?
        (PFN_vkGetInstanceProcAddr)(void*)GetProcAddress(loader, "vkGetInstanceProcAddr") : NULL;
#else
    void* loader = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    PFN_vkGetInstanceProcAddr get_proc = loader ?
        (PFN_vkGetInstanceProcAddr)dlsym(loader, "vkGetInstanceProcAddr") : NULL;
#endif
    if (!get_proc)
        return 3;
    dvz_gpu_ctx_config_validation(&cfg, true);
    VkPhysicalDeviceVulkan12Features features12 = {0};
    features12.timelineSemaphore = true;
    dvz_gpu_ctx_config_features12(&cfg, &features12);
    VkPhysicalDeviceVulkan13Features features13 = {0};
    features13.synchronization2 = true;
    dvz_gpu_ctx_config_features13(&cfg, &features13);
    DvzGpuCtx* ctx = dvz_gpu_ctx(&cfg);
    if (!ctx)
        return 4;
    DvzDevice* device = dvz_gpu_ctx_device(ctx);
    PFN_vkCmdFillBuffer fill = (PFN_vkCmdFillBuffer)get_proc(
        dvz_instance_handle(dvz_gpu_ctx_instance(ctx)), "vkCmdFillBuffer");
    if (!fill)
    {
        dvz_gpu_ctx_destroy(ctx);
        return 5;
    }
    DvzBuffer* buffer = dvz_buffer_create_wrapper();
    dvz_buffer(device, dvz_gpu_ctx_alloc(ctx), buffer);
    dvz_buffer_size(buffer, 16);
    dvz_buffer_usage(buffer, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    if (dvz_buffer_create(buffer) != 0)
    {
        dvz_buffer_free(buffer);
        dvz_gpu_ctx_destroy(ctx);
        return 6;
    }
    DvzCommands* commands = dvz_commands_create_wrapper();
    dvz_commands(device, dvz_device_queue(device, DVZ_QUEUE_MAIN), 1, commands);
    dvz_cmd_begin(commands);
    VkCommandBuffer command = dvz_commands_handle(commands);
    fill(command, dvz_buffer_handle(buffer), 0, 16, 0);
    fill(command, dvz_buffer_handle(buffer), 0, 16, 1);
    dvz_cmd_end(commands);
    /* The commands belong to this probe. Destroy them without submitting invalid work. */
    dvz_commands_destroy(commands);
    dvz_commands_free(commands);
    dvz_buffer_destroy(buffer);
    dvz_buffer_free(buffer);
    uint32_t errors = dvz_gpu_ctx_error_count(ctx);
    dvz_gpu_ctx_destroy(ctx);
    printf("validation-positive-control-errors: %u\n", errors);
    return errors > 0 ? 0 : 7;
}
