drp2-fixtures *args='':
    @python3 tools/drp2_fixture_runner.py {{args}}
#

drp2-fixture-check *args='':
    @just drp2-fixtures {{args}}
#

webgpu-fixture-preflight *args='':
    @python3 tools/webgpu_fixture_preflight.py {{args}}
#

webgpu-fixture-check *args='':
    @just webgpu-fixture-preflight {{args}}
#

webgpu-runner-smoke:
    @node tools/webgpu_runner_smoke.mjs
#

webgpu-data-check:
    @node tools/webgpu_data_loader_smoke.mjs
    @node tools/webgpu_network_smoke.mjs
    @node tools/webgpu_loading_smoke.mjs
    @python3 tools/build_webgpu_data_bundles.py --check
#

webgpu-input-check:
    @node tools/webgpu_input_smoke.mjs
#

example-profiles:
    @python3 tools/example_profiles.py
#

example-profiles-check:
    @python3 tools/example_profiles.py --check
#

# Requires existing native and WASM libraries and the prepared cortical dataset.
example-state-parity-check:
    @python3 tools/check_example_state_parity.py
#

webgpu-browser-smoke *args='': wasm-scene-build
    @python3 tools/build_webgpu_data_bundles.py --include-local
    @node tools/webgpu_browser_smoke.mjs {{args}}
#

webgpu-gallery-check: wasm-scene-smoke webgpu-browser-smoke
#

# Fake-device checks for WebGPU device generations and loss replacement (R08).
webgpu-device-lifecycle-check:
    @node tools/webgpu_device_lifecycle_smoke.mjs
#

# WebGPU GTAO parity (R06): export native cases and replay them in Chrome; args go to the browser tool.
webgpu-gtao-check *args='':
    #!/usr/bin/env bash
    set -euo pipefail
    cases="$PWD/build/webgpu-gtao-cases"
    mkdir -p "$cases"
    DVZ_GTAO_WGSL_EXPORT_DIR="$cases" just test gtao_wgsl_parity
    node tools/webgpu_gtao_check.mjs --cases="$cases" --output=build/webgpu-gtao-check {{args}}
#

# WebGPU paint picking (R07): hover the live composites_polygon route and check polygon IDs.
# Needs a current WASM build; args go to the browser tool (e.g. --gpu-backend=vulkan --output=DIR).
[positional-arguments]
webgpu-paint-query-check *args:
    @node tools/webgpu_paint_query_check.mjs "$@"
#

webgpu-check: webgpu-gallery-check
#

wasm-env-check:
    @bash tasks/wasm_build.sh env-check
#

wasm-doctor: wasm-env-check
#

_wasm-scene-build-mode build_dir build_type flag_config c_flags='' cxx_flags='' linker_flags='':
    @bash tasks/wasm_build.sh build "{{build_dir}}" "{{build_type}}" "{{flag_config}}" "{{c_flags}}" "{{cxx_flags}}" "{{linker_flags}}"
#

wasm-scene-build:
    @python3 tools/example_profiles.py --check
    @just _wasm-scene-build-mode build-wasm-scene Release RELEASE
    @python3 tools/write_wasm_asset_manifest.py
#

wasm-scene-build-if-needed:
    @python3 tools/ensure_wasm_scene_build.py
#

wasm-scene-export-check module='build-wasm-scene/wasm/datoviz_wasm_scene.mjs':
    @node tools/check_wasm_module_exports.mjs "{{module}}"
    @python3 tools/write_wasm_asset_manifest.py --wasm-dir "$(dirname "{{module}}")" --check
#

wasm-scene-build-debug:
    @just _wasm-scene-build-mode build-wasm-scene-debug Debug DEBUG \
        "-O0 -g3 -fno-omit-frame-pointer" \
        "-O0 -g3 -fno-omit-frame-pointer" \
        "-sASSERTIONS=2 -sSTACK_OVERFLOW_CHECK=2 -sSTACK_SIZE=1048576 -gsource-map --source-map-base=/"
#

wasm-scene-build-asan:
    @just _wasm-scene-build-mode build-wasm-scene-asan Debug DEBUG \
        "-O1 -g -fsanitize=address -fno-omit-frame-pointer" \
        "-O1 -g -fsanitize=address -fno-omit-frame-pointer" \
        "-fsanitize=address -sASSERTIONS=2 -sSTACK_OVERFLOW_CHECK=2 -sSTACK_SIZE=1048576 -gsource-map --source-map-base=/"
#

wasm-scene-build-safeheap:
    @just _wasm-scene-build-mode build-wasm-scene-safeheap Debug DEBUG \
        "-O1 -g -fno-omit-frame-pointer" \
        "-O1 -g -fno-omit-frame-pointer" \
        "-sASSERTIONS=2 -sSAFE_HEAP=1 -sSTACK_OVERFLOW_CHECK=2 -sSTACK_SIZE=1048576 -gsource-map --source-map-base=/"
#

wasm-scene-stack-usage:
    @just _wasm-scene-build-mode build-wasm-scene-stackusage Release RELEASE \
        "-O3 -fstack-usage -Wframe-larger-than=32768" \
        "-O3 -fstack-usage -Wframe-larger-than=32768"
    @find build-wasm-scene-stackusage -name '*.su' -print0 | \
        xargs -0 awk '{print $2 "\t" $1}' | sort -nr | head -n 30
#

wasm-scene-smoke: wasm-scene-build webgpu-data-check webgpu-input-check
    @python3 tools/example_profiles.py --check
    @node tools/wasm_scene_smoke.mjs
    @node tools/wasm_query_packet_probe.mjs
    @node tools/wasm_color_text_probe.mjs
    @node tools/wasm_view3d_probe.mjs --style-stream-out build-wasm-scene/wasm/view3d_probe_axes3d_style_ticks.json
    @python3 tools/webgpu_fixture_preflight.py build-wasm-scene/wasm/wasm_api_scene_point_pixel_marker_segment_path_primitive_image_mesh_panzoom.json
    @python3 tools/webgpu_fixture_preflight.py build-wasm-scene/wasm/wasm_api_scene_sphere_textured_mesh3d_arcball.json
    @python3 tools/webgpu_fixture_preflight.py build-wasm-scene/wasm/wasm_api_scenario_timer_animation.json
    @python3 tools/webgpu_fixture_preflight.py build-wasm-scene/wasm/view3d_probe_axes3d_style_ticks.json
    @node tools/webgpu_runner_smoke.mjs --streams-only \
        build-wasm-scene/wasm/wasm_api_scene_point_pixel_marker_segment_path_primitive_image_mesh_panzoom.json \
        build-wasm-scene/wasm/wasm_api_scene_sphere_textured_mesh3d_arcball.json \
        build-wasm-scene/wasm/wasm_api_scenario_timer_animation.json \
        build-wasm-scene/wasm/view3d_probe_axes3d_style_ticks.json
#

# Compare the 3D-4 WASM wrappers (turntable, 3D view state, DATA box, 3D axes with style and
# ticks, emitted frames, layouts) with the native library in build/src. Needs `just build` and
# `just wasm-scene-build`.
wasm-view3d-check:
    @python3 tools/check_wasm_view3d.py
#

shader-abi-check:
    @python3 tools/check_scene_shader_abi.py
    @python3 tools/check_polar_shaders.py --no-naga
#

# Polar clip fragments: GLSL ordering plus naga validation of the polar and default WGSL variants.
polar-shader-check:
    @python3 tools/check_polar_shaders.py
#

scene-visual-boundary-check:
    @python3 tools/check_scene_visual_boundaries.py
#

spec-check: shader-abi-check scene-visual-boundary-check font-assets-check
    @python3 tasks/spec_check.py
#
