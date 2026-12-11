# Build Options

This page lists the CMake and `just` build options most relevant to source builds, packaging, and
release validation.

## Core CMake Options

| Option | Default | Meaning |
| --- | --- | --- |
| `DVZ_BUILD_CORE` | `ON` | Build common, data-structure, file I/O, math, and thread layers. |
| `DVZ_BUILD_CONTROLLER` | `ON` | Build scene-independent camera/controller primitives. |
| `DVZ_BUILD_VK` | `ON` | Build Vulkan and vklite layers. |
| `DVZ_BUILD_CANVAS` | `ON` | Build input, window, stream, video, and canvas layers. |
| `DVZ_BUILD_DRP2` | `ON` | Build the DRP2 command-stream layer. |
| `DVZ_BUILD_WEBGPU` | `OFF` | Build the native WebGPU layer where available. Browser WebGPU routes use the WASM/browser tooling. |
| `DVZ_BUILD_SCENE` | `ON` | Build retained scene, visuals, controllers, frame planning, and scene DRP2 emission. |
| `DVZ_BUILD_APP` | `ON` | Build app presentation helpers. |
| `DVZ_BUILD_GUI` | `ON` | Build the Dear ImGui app overlay layer. |
| `DVZ_BUILD_TESTING` | `PROJECT_IS_TOP_LEVEL` | Build Datoviz test executables. |
| `DVZ_BUILD_EXAMPLES` | `PROJECT_IS_TOP_LEVEL` | Build Datoviz example executables. |
| `DVZ_BUILD_IMPLOT_EXAMPLE` | `OFF` | Fetch pinned ImPlot v1.0 sources and build the Datoviz/ImPlot integration example when enabled. Set `DVZ_IMPLOT_SOURCE_DIR` to use a local ImPlot checkout. |
| `DVZ_INSTALL` | `PROJECT_IS_TOP_LEVEL` | Add install, CMake package export, pkg-config, and header install rules. |

The module switches are constrained, not independent: scene requires core, controller, and DRP2;
app requires scene, canvas, and Vulkan; canvas requires Vulkan; GUI requires app. CMake rejects
inconsistent combinations instead of silently building a partial API.

## Optional Feature Options

| Option | Default | Meaning |
| --- | --- | --- |
| `DVZ_ENABLE_CUDA` | platform-dependent | Enable CUDA external-memory hooks, examples, and tests when the toolkit is available. This is independent of NVENC availability. |
| `DVZ_ENABLE_KVAZAAR` | `ON` | Enable the optional Kvazaar software HEVC backend. |
| `DVZ_WITH_GLFW` | `ON` | Enable the GLFW window backend. |
| `DVZ_WITH_ZLIB` | `ON` | Enable zlib for gzip-compressed data files and the embedded MSDF text atlases, in native and WASM builds. Without it, text uses STB SDF atlases. WASM builds use the hash-pinned Emscripten zlib port, which is downloaded on the first build unless `EM_CACHE` already contains it. |
| `DVZ_WITH_FREETYPE` | `ON` | Enable FreeType-backed scene text atlases when available. |
| `DVZ_WITH_MSDF_ATLAS` | `ON` | Enable msdf-atlas-gen scene text atlases when available. |
| `DVZ_WITH_MSDF_SVG` | `ON` | Enable SVG path import through msdfgen when tinyxml2 is available. |
| `DVZ_ENABLE_QT_BRIDGE` | `AUTO` | Build the optional Qt bridge provider when Qt6 Gui development files are available. |
| `DVZ_ENABLE_SHADERC` | `AUTO` | Enable runtime GLSL compilation through lazy-loaded shaderc when headers/library are available. |
| `DVZ_VALIDATE_SPIRV` | `OFF` | Validate every generated native shader with `spirv-val`; CI and release builds enable this. |
| `DVZ_REQUIRE_PRECOMPILED_SHADERS` | `OFF` | Fail configuration when `glslc` is unavailable instead of allowing the scene embedded-GLSL fallback; release builds enable this. |
| `DVZ_GLSLC_EXECUTABLE` | empty | Use this explicit `glslc` executable instead of automatic discovery. |
| `DVZ_GLSLC_AUTO_DISCOVERY` | `ON` | Search the active Vulkan SDK and `PATH` for `glslc` when no explicit compiler is configured. Disable for hermetic configurations. |
| `DVZ_ENABLE_ASAN_IN_DEBUG` | `OFF` | Enable sanitizer instrumentation in Debug builds. |
| `DVZ_STACK_USAGE` | `OFF` | Emit GCC stack reports and size warnings, or enable MSVC stack analysis at 16 KiB. Run the production report checker and bounded worker tests as well. |
| `DVZ_ENABLE_COVERAGE` | `OFF` | Enable code coverage instrumentation for supported compilers. |
| `DVZ_ENABLE_GPROF` | `OFF` | Enable gprof instrumentation on supported compilers. |
| `DVZ_SANITIZER` | empty | Optional sanitizer override for Debug builds: `asan`, `msan`, `tsan`, or `off`. |

## Dependency Source

| Option | Default | Meaning |
| --- | --- | --- |
| `DVZ_VENDORED_DEPS` | `ON` | Prefer bundled third-party source trees when source mode is `AUTO`. Set to `OFF` to prefer supported dependencies from the host package manager. |
| `DVZ_WITH_GLFW` | `ON` | Enable the GLFW window backend. An embedding project's existing `glfw::glfw` or `glfw` target takes precedence over dependency discovery. With `DVZ_VENDORED_DEPS=OFF`, CMake otherwise looks for a system `glfw3` package. If absent, non-GUI builds fall back to the headless backend; GUI builds fail because ImGui needs GLFW. |
| `DVZ_CGLM_SOURCE` | `AUTO` | Select cglm source: `AUTO`, `SYSTEM`, `VENDORED`, or `OFF`. cglm is required by the active math stack, so `OFF` is currently rejected. |
| `DVZ_KVAZAAR_SOURCE` | `AUTO` | Select Kvazaar source: `AUTO`, `SYSTEM`, `VENDORED`, or `OFF`. `OFF` disables the optional software HEVC backend. |
| `DVZ_BUILD_TESTING` | `PROJECT_IS_TOP_LEVEL` | Build Datoviz test executables. Package/install smoke presets and FetchContent consumers normally disable this. |
| `DVZ_BUILD_EXAMPLES` | `PROJECT_IS_TOP_LEVEL` | Build Datoviz example executables. Package/install smoke presets and FetchContent consumers normally disable this. |
| `DVZ_INSTALL` | `PROJECT_IS_TOP_LEVEL` | Add install, CMake package export, pkg-config, and header install rules. FetchContent consumers normally leave this disabled. |

Explicit `SYSTEM` or `VENDORED` source modes fail configuration if the requested source is not
available. Only `AUTO` may fall back to the other source.

Defaults shown here are source defaults from the current top-level CMake configuration. Package
builders and `FetchContent` consumers may override them; inspect the CMake configure summary for the
effective `DVZ_BUILD_*`, `DVZ_WITH_*`, and `DVZ_HAS_*` values.

`msdf-atlas-gen` remains source/vendored-only. It is too niche to rely on as a package-manager
dependency across supported distributions.

## Shader Tools

`glslc` and shaderc serve different build paths. One shared CMake helper uses `glslc` for scene and native test shaders with the named graphics profile (Vulkan 1.0 and SPIR-V 1.0) or compute profile (Vulkan 1.3 and SPIR-V 1.6). Set the `DVZ_GLSLC_EXECUTABLE` cache path or `DVZ_GLSLC` environment variable to select an explicit compiler; discovery otherwise checks the active Vulkan SDK and `PATH`, and hermetic configurations may disable that search with `DVZ_GLSLC_AUTO_DISCOVERY=OFF`. Canvas has no built-in shader compilation dependency. Native shader fixtures require `glslc`, while scene-only developer configurations may retain the embedded-GLSL runtime fallback when `DVZ_REQUIRE_PRECOMPILED_SHADERS=OFF` and the runtime shaderc adapter is available.

`DVZ_VALIDATE_SPIRV=ON` discovers `spirv-val` through `DVZ_SPIRV_VAL_EXECUTABLE`, `DVZ_SPIRV_VAL`, the Vulkan SDK, or `PATH` and validates each generated file against its profile environment. CI and release builds enable both validation and required precompilation. `glslangValidator` is optional and is not used by the normal native scene or fixture build.

Runtime shaderc remains independent: `DVZ_ENABLE_SHADERC=AUTO` enables runtime GLSL compilation when shaderc headers and a loadable provider are found, while `ON` makes their absence a configuration error. Release-wheel builds require and package shaderc so installed external-shader consumers do not depend on a developer-machine provider.

CUDA discovery is also independent from video encoding. A Linux system with the CUDA toolkit but no NVENC SDK can build the [CUDA external-memory path](../advanced/cuda-external-memory.md); only the NVENC backend is disabled.

## Package Smoke Presets

| Preset | Purpose |
| --- | --- |
| `package-smoke-vendored` | Narrow Release build using the default vendored dependency preference. |
| `package-install-vendored` | Install-tree smoke using the default vendored dependency preference. |
| `package-smoke-system-auto` | Narrow Release build with `DVZ_VENDORED_DEPS=OFF`, preferring system packages while allowing `AUTO` fallback. |
| `package-install-system-auto` | Install-tree smoke with `DVZ_VENDORED_DEPS=OFF`, preferring system packages while allowing `AUTO` fallback. |
| `package-smoke-system-required` | Package CI preset requiring system cglm, Kvazaar, and GLFW. Use only in an environment that installs those development packages first. |
| `package-install-system-required` | Install-tree smoke requiring system cglm, Kvazaar, and GLFW. Use only in an environment that installs those development packages first. |

## Package CI Matrix

| Platform | System dependencies to install | Expected preset lane | Dependency policy |
| --- | --- | --- | --- |
| Ubuntu 24.04 | `libglfw3-dev libcglm-dev` | `package-smoke-system-auto`, then `package-install-system-auto` | Prefer system GLFW and cglm. Leave Kvazaar as `AUTO` or set `DVZ_KVAZAAR_SOURCE=VENDORED` unless the builder provides `libkvazaar-dev`. |
| Fedora | `glfw-devel` plus any available cglm/Kvazaar development packages | `package-smoke-system-auto`, then `package-install-system-auto` | Prefer system packages that exist in the target Fedora/EPEL release. Keep cglm and Kvazaar as `AUTO` unless the packaging environment explicitly provides them. |
| macOS / Homebrew | `glfw cglm kvazaar` | `package-smoke-system-required`, then `package-install-system-required` | Homebrew has all three package-manager candidates, so this is the strict system-dependency lane. |

`msdf-atlas-gen` is intentionally absent from the matrix. Treat it as source/vendored-only for
v0.4 packaging; do not add it as a distro package requirement.

Useful local checks:

```sh
cmake --preset package-smoke-vendored
cmake --build --preset package-smoke-vendored

cmake --preset package-smoke-system-auto
cmake --build --preset package-smoke-system-auto

cmake --build --preset package-install-system-auto
```

Out-of-tree CMake consumer checks:

```sh
just c-integration-smoke
```

## FetchContent

Datoviz can be embedded as a CMake subproject. Tests, examples, and install/package export rules
default to disabled when Datoviz is not the top-level project:

```cmake
include(FetchContent)

FetchContent_Declare(datoviz
    GIT_REPOSITORY https://github.com/datoviz/datoviz.git
    GIT_TAG main  # replace with an exact release tag or commit when available
)

FetchContent_MakeAvailable(datoviz)

add_executable(my_datoviz_app main.c)
target_link_libraries(my_datoviz_app PRIVATE datoviz::datoviz)
```

FetchContent builds Datoviz from source and still needs the native toolchain and SDK dependencies.
For the current RC sources, pin `main` or a known commit. After an RC or final tag is published,
pin the exact release tag you tested. For installed-user workflows after packages are published,
prefer `find_package(datoviz)` from a wheel or package-manager install.

## Package-Manager Status

The repository contains a draft vcpkg overlay and a draft conda-forge split recipe. They are release
engineering inputs, not published install channels. The vcpkg overlay still needs the stable source
bundle URL and checksum; the conda recipe has local source-bundle build proof but no public feedstock
is claimed. Native pip wheels use their own validated vendored/runtime-bundling policy.
