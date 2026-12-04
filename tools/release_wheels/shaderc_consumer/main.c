/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <inttypes.h>
#include <stdio.h>

#include <datoviz/shader.h>

/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Compile GLSL through the installed C API and validate the returned SPIR-V.
 * @return 0 on success, 1 if compilation fails or the result is invalid.
 */
int main(void)
{
    const char source[] = "#version 450\nvoid main() { gl_Position = vec4(0.0); }\n";
    DvzShaderCompileRequest request = {0};
    request.stage = DVZ_SHADER_STAGE_VERTEX;
    request.profile = DVZ_SHADER_PROFILE_GRAPHICS;
    request.source = source;
    request.source_size = sizeof(source) - 1;
    request.source_name = "installed_consumer.vert";
    request.entry_point = "main";

    DvzShaderCompileResult result = {0};
    DvzShaderCompileStatus status = dvz_shader_compile(&request, &result);
    bool valid = status == DVZ_SHADER_COMPILE_SUCCESS && result.spirv != NULL &&
                 result.spirv_size >= sizeof(uint32_t) && result.spirv_size % sizeof(uint32_t) == 0 &&
                 result.spirv[0] == 0x07230203;
    if (valid)
        printf("installed shaderc compile: OK (%" PRIu64 " SPIR-V bytes)\n", result.spirv_size);
    else
        fprintf(stderr, "installed shaderc compile failed (%d): %s\n", (int)status,
                result.diagnostics != NULL ? result.diagnostics : "invalid SPIR-V result");
    dvz_shader_compile_result_destroy(&result);
    return valid ? 0 : 1;
}
