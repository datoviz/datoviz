#!/usr/bin/env python3
"""Check the committed scene shader ABI source layout."""

from __future__ import annotations

import re
import sys
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
SCENE_SHADER_DIR = REPO_ROOT / "src" / "scene" / "shaders"
GLSL_DIR = SCENE_SHADER_DIR / "glsl"
WGSL_DIR = SCENE_SHADER_DIR / "wgsl"


def _shader_source(path: Path, seen: frozenset[Path] = frozenset()) -> str:
    """Read shared stock shader bodies while retaining include declarations for ABI checks."""
    if path in seen:
        raise ValueError(f"recursive shader include: {path}")
    text = path.read_text(encoding="utf8")
    for name in re.findall(r'^#include "([^"]+)"', text, re.MULTILINE):
        text += "\n" + _shader_source(path.parent / name, seen | {path})
    return text


def _path_dash_restored(text: str) -> str:
    """Return a dashed path shader with its dash blocks removed and its solid blocks restored.

    The dashed stroke shaders are the solid ones plus marked blocks: lines between
    `// DVZ_PATH_DASH begin` and `// DVZ_PATH_DASH end` are dash-only, and lines between
    `// DVZ_PATH_SOLID begin` and `// DVZ_PATH_SOLID end` are the solid code, commented out.
    """
    out: list[str] = []
    mode = None
    for line in text.splitlines():
        marker = line.strip()
        if marker in ("// DVZ_PATH_DASH begin", "// DVZ_PATH_SOLID begin"):
            mode = "dash" if "DASH" in marker else "solid"
            continue
        if marker in ("// DVZ_PATH_DASH end", "// DVZ_PATH_SOLID end"):
            mode = None
            continue
        if mode == "dash":
            continue
        if mode == "solid":
            line = line[3:] if line.startswith("// ") else line[2:] if line.startswith("//") else line
        out.append(line)
    return "\n".join(out)


MATERIAL_FIELDS = [
    "params",
    "model",
    "base_color_factor",
    "standard_params",
    "emissive_rim",
    "limb_params",
    "depth_cue",
    "depth_cue_color",
    "depth_cue_extra",
    "path_dash",
]

# WGSL variants intentionally supported by the current WebGPU-oriented scene slice.
SUPPORTED_WGSL_SHADER_PAIRS = [
    "fixture",
    "texture",
    "point",
    "point_cue",
    "point_style",
    "point_cue_style",
    "pixel",
    "pixel_cue",
    "marker",
    "segment",
    "path",
    "primitive",
    "primitive_lit",
    "image",
    "image_scaled",
    "mesh_textured",
    "sphere",
]

COMMON_GLSL_VERTEX_SHADERS = [
    "point.vert",
    "pixel.vert",
    "point_cue.vert",
    "pixel_cue.vert",
    "point_style.vert",
    "point_cue_style.vert",
    "point_pick.vert",
    "point_query_u32.vert",
    "marker_query_u32.vert",
    "pixel_query_u32.vert",
    "sphere_query_u32.vert",
    "primitive_query_valid_u32.vert",
    "pixel_pick.vert",
    "primitive.vert",
    "primitive_lit.vert",
    "image.vert",
    "image_scaled.vert",
    "marker.vert",
    "segment.vert",
    "sphere.vert",
    "sphere_gbuffer.vert",
    "volume_slice.vert",
]

COMMON_WGSL_VERTEX_SHADERS = [
    "point_query_u32.vert.wgsl",
    "marker_query_u32.vert.wgsl",
    "pixel_query_u32.vert.wgsl",
    "sphere_query_u32.vert.wgsl",
    "primitive_query_valid_u32.vert.wgsl",
    "point.vert.wgsl",
    "pixel.vert.wgsl",
    "point_cue.vert.wgsl",
    "pixel_cue.vert.wgsl",
    "point_style.vert.wgsl",
    "point_cue_style.vert.wgsl",
    "marker.vert.wgsl",
    "marker_item_state.vert.wgsl",
    "segment.vert.wgsl",
    "path.vert.wgsl",
    "primitive.vert.wgsl",
    "primitive_lit.vert.wgsl",
    "image.vert.wgsl",
    "image_scaled.vert.wgsl",
    "mesh_textured.vert.wgsl",
    "sphere.vert.wgsl",
]


def _failures() -> list[str]:
    failures: list[str] = []
    for rel in ["common.glsl", "scene_material.glsl"]:
        if not (GLSL_DIR / rel).exists():
            failures.append(f"missing GLSL shared file: {rel}")
    for rel in ["common.wgsl", "scene_material.wgsl"]:
        if not (WGSL_DIR / rel).exists():
            failures.append(f"missing WGSL shared file: {rel}")

    glsl_common = (GLSL_DIR / "common.glsl").read_text(encoding="utf8")
    wgsl_common = (WGSL_DIR / "common.wgsl").read_text(encoding="utf8")
    if (
        "sceneClipToDeviceClip" not in glsl_common
        or "sceneClip.y = -sceneClip.y" not in glsl_common
        or "sceneClip.z = 0.5 * (sceneClip.z + sceneClip.w)" not in glsl_common
    ):
        failures.append("GLSL scene-to-device clip conversion must lower Y and depth explicitly")
    if (
        "scene_clip_to_device_clip" not in wgsl_common
        or "vec4f(scene_clip.xy, 0.5 * (scene_clip.z + scene_clip.w), scene_clip.w)"
        not in wgsl_common
        or "-scene_clip.y" in wgsl_common
    ):
        failures.append("WGSL scene-to-device clip conversion must lower depth without flipping Y")
    if (
        "deviceClipToTopLeftPixel" not in glsl_common
        or "topLeftPixelToDeviceClip" not in glsl_common
    ):
        failures.append("GLSL common shader is missing explicit device-clip/pixel conversion")
    if (
        "device_clip_to_top_left_pixel" not in wgsl_common
        or "top_left_pixel_to_device_clip" not in wgsl_common
        or "0.5 - 0.5 * ndc.y" not in wgsl_common
    ):
        failures.append("WGSL common shader is missing top-left pixel conversion")

    for path in GLSL_DIR.glob("*.vert"):
        if path.name in {"fixture.vert", "fullscreen.vert", "texture.vert"}:
            continue
        for line_number, line in enumerate(path.read_text(encoding="utf8").splitlines(), start=1):
            if "mvp.proj *" in line and "sceneClipToDeviceClip" not in line:
                failures.append(
                    f"raw GLSL scene clip bypasses backend conversion: {path.name}:{line_number}"
                )

    for path in WGSL_DIR.glob("*.vert.wgsl"):
        if path.name in {"fixture.vert.wgsl", "fullscreen.vert.wgsl", "texture.vert.wgsl"}:
            continue
        for line_number, line in enumerate(path.read_text(encoding="utf8").splitlines(), start=1):
            if "mvp.proj *" in line and "scene_clip_to_device_clip" not in line:
                failures.append(
                    f"raw WGSL scene clip bypasses backend conversion: {path.name}:{line_number}"
                )

    for name in ["path.vert", "path_query_u32.vert", "segment.vert", "segment_query_u32.vert"]:
        text = _shader_source(GLSL_DIR / name)
        if "deviceClipToTopLeftPixel" not in text or "topLeftPixelToDeviceClip" not in text:
            failures.append(f"GLSL screen-space shader bypasses common pixel conversion: {name}")
        if "clipToPixel" in text or "pixelToClip" in text:
            failures.append(f"GLSL screen-space shader redeclares pixel conversion: {name}")

    for name in ["path.vert.wgsl", "segment.vert.wgsl"]:
        text = (WGSL_DIR / name).read_text(encoding="utf8")
        if (
            "device_clip_to_top_left_pixel" not in text
            or "top_left_pixel_to_device_clip" not in text
        ):
            failures.append(f"WGSL screen-space shader bypasses common pixel conversion: {name}")
        if "fn clip_to_pixel" in text or "fn pixel_to_clip" in text:
            failures.append(f"WGSL screen-space shader redeclares pixel conversion: {name}")

    for name in ["sphere.frag.wgsl", "sphere_query_u32.frag.wgsl"]:
        # Shared helpers and local variable names do not change the depth-conversion contract.
        text = _shader_source(WGSL_DIR / name)
        if '#include "common.wgsl"' not in text:
            failures.append(f"WGSL sphere depth helper has no common declarations: {name}")
        if not re.search(r"scene_clip_to_device_clip\s*\(\s*mvp\.proj\s*\*", text):
            failures.append(f"WGSL sphere depth bypasses backend clip conversion: {name}")
        if "clip.y = -clip.y" in text or "-input.coord.y" in text:
            failures.append(f"WGSL sphere shader contains a stale Vulkan Y flip: {name}")

    glsl_material = (GLSL_DIR / "scene_material.glsl").read_text(encoding="utf8")
    wgsl_material = (WGSL_DIR / "scene_material.wgsl").read_text(encoding="utf8")
    glsl_fields = [
        "params",
        "model",
        "baseColorFactor",
        "standardParams",
        "emissiveRim",
        "limbParams",
        "depthCue",
        "depthCueColor",
        "depthCueExtra",
        "pathDash",
    ]
    if any(
        glsl_material.find(field) >= glsl_material.find(next_field)
        for field, next_field in zip(glsl_fields, glsl_fields[1:])
    ):
        failures.append("GLSL SceneMaterial field order does not match the C payload")
    if any(
        wgsl_material.find(field) >= wgsl_material.find(next_field)
        for field, next_field in zip(MATERIAL_FIELDS, MATERIAL_FIELDS[1:])
    ):
        failures.append("WGSL SceneMaterial field order does not match the C payload")
    if "layout(set = 1, binding = 4) uniform ScenePanelLights" not in glsl_material:
        failures.append("GLSL ScenePanelLights is not declared at set 1 binding 4")
    if "@group(1) @binding(4) var<uniform> panel_lights: ScenePanelLights;" not in wgsl_material:
        failures.append("WGSL ScenePanelLights is not declared at group 1 binding 4")
    if "active_count: vec4u" not in wgsl_material:
        failures.append("WGSL ScenePanelLights active-count lane is missing or uses an invalid name")
    for text, language in [(glsl_material, "GLSL"), (wgsl_material, "WGSL")]:
        if "SceneLight" not in text or "ScenePanelLights" not in text:
            failures.append(f"{language} panel-light payload declarations are incomplete")

    for name in COMMON_GLSL_VERTEX_SHADERS:
        text = _shader_source(GLSL_DIR / name)
        if '#include "common.glsl"' not in text:
            failures.append(f"missing common.glsl include: src/scene/shaders/glsl/{name}")

    for name in COMMON_WGSL_VERTEX_SHADERS:
        text = (WGSL_DIR / name).read_text(encoding="utf8")
        if '#include "common.wgsl"' not in text:
            failures.append(f"missing common.wgsl include: src/scene/shaders/wgsl/{name}")

    for stem in SUPPORTED_WGSL_SHADER_PAIRS:
        for stage in ["vert", "frag"]:
            if not (WGSL_DIR / f"{stem}.{stage}.wgsl").exists():
                failures.append(f"missing supported WGSL shader: {stem}.{stage}.wgsl")

    for stage in ["vert", "frag"]:
        name = f"primitive_query_u32.{stage}.wgsl"
        text = (WGSL_DIR / name).read_text(encoding="utf8")
        if "@location(0) @interpolate(flat) id: u32" not in text:
            failures.append(f"integer query id is not flat-interpolated: {name}")

    for name in ["image.frag", "image_scaled.frag", "image_projected.frag"]:
        image_frag = _shader_source(GLSL_DIR / name)
        if "uniform sampler2D tex" in image_frag:
            failures.append(f"{name} still uses combined sampler2D binding")
        if "uniform texture2D tex" not in image_frag or "uniform sampler samp" not in image_frag:
            failures.append(f"{name} does not use split texture/sampler bindings")
    clip_vertices = ["primitive", "primitive_lit", "primitive_indexed_item_state",
                     "primitive_lit_indexed_item_state", "primitive_query_valid_u32"]
    for stem in clip_vertices:
        glsl = _shader_source(GLSL_DIR / f"{stem}_clip.vert")
        wgsl = _shader_source(WGSL_DIR / f"{stem}_clip.vert.wgsl")
        if not all(token in glsl for token in ["location = 8", "location = 5",
                                               "location = 6) flat out uint"]):
            failures.append(f"GLSL mesh clip vertex ABI differs: {stem}")
        if not all(token in wgsl for token in ["@location(8) fragment_clip: vec2f",
                                               "@location(5) clip_distance: f32",
                                               "@location(6) @interpolate(flat) clip_include_zero: u32"]):
            failures.append(f"WGSL mesh clip vertex ABI differs: {stem}")
    for stem in ["primitive", "primitive_lit", "wboit_accum", "wboit_accum_lit",
                 "primitive_query_valid_u32"]:
        glsl = _shader_source(GLSL_DIR / f"{stem}_clip.frag")
        wgsl = _shader_source(WGSL_DIR / f"{stem}_clip.frag.wgsl")
        if "applyFragmentClip();" not in glsl or "fragClipDistance == 0.0" not in glsl:
            failures.append(f"GLSL mesh clip predicate missing: {stem}")
        if "mesh_fragment_covered(input.clip_distance, input.clip_include_zero)" not in wgsl or \
                "distance == 0.0 && include_zero != 0u" not in wgsl:
            failures.append(f"WGSL mesh clip predicate missing: {stem}")

    # Pulled segments: set 1 bindings 5-8 hold the start, end, color-or-id and width rows read by
    # vertex_index >> 2 (DVZ_SCENE_SHADER_BINDING_STORAGE_INPUT_0); no vertex attribute remains.
    for name, slot in [("segment.vert", "colorRows"), ("segment_query_u32.vert", "idRows")]:
        text = (GLSL_DIR / name).read_text(encoding="utf8")
        tokens = ["set = 1, binding = 5) readonly buffer", "set = 1, binding = 6) readonly buffer",
                  "set = 1, binding = 7) readonly buffer", "set = 1, binding = 8) readonly buffer",
                  slot, "uint(gl_VertexIndex) >> 2", "gl_VertexIndex & 3"]
        if not all(token in text for token in tokens) or re.search(r"layout\(location = \d+\) in ", text):
            failures.append(f"GLSL pulled segment layout differs: {name}")
    for name, slot in [("segment.vert.wgsl", "segment_color_rows"),
                       ("segment_query_u32.vert.wgsl", "segment_id_rows")]:
        text = (WGSL_DIR / name).read_text(encoding="utf8")
        tokens = [f"@group(1) @binding({b}) var<storage, read>" for b in range(5, 9)]
        tokens += [slot, "segment_pull(vertex_index >> 2u)", "vertex_index & 3u"]
        if not all(token in text for token in tokens) or "@location(0) position_start" in text:
            failures.append(f"WGSL pulled segment layout differs: {name}")
    # Owned GTAO products are padded panel allocations. Reconstruction must use the geometry
    # viewport in product pixels, and every consumer must read texels through its origin O - C
    # (binding 2 of the ambient-visibility group) instead of rescaling viewport UVs.
    gtao = (GLSL_DIR / "gtao.frag").read_text(encoding="utf8")
    if "gtao.viewport.xy" not in gtao or "geometryViewportExtent()" not in gtao or \
            "/ max(vec2(size), vec2(1.0))" in gtao:
        failures.append("GTAO reconstruction does not use the product-local geometry viewport")
    if "gtao.viewport.zw" not in (GLSL_DIR / "gtao_denoise.frag").read_text(encoding="utf8"):
        failures.append("GTAO denoise projection does not use the product-local geometry viewport")
    ambient_consumers = [
        ("scene_material.glsl", "layout(set = 3, binding = 2) uniform AmbientVisibilityMapping",
         "gl_FragCoord.xy - ambientVisibilityMapping.origin.xy"),
        ("gtao_visibility_present.frag",
         "layout(set = 0, binding = 2) uniform AmbientVisibilityMapping",
         "gl_FragCoord.xy - ambientMapping.origin.xy"),
    ]
    for name, binding, read in ambient_consumers:
        text = (GLSL_DIR / name).read_text(encoding="utf8")
        if binding not in text or read not in text or "localUv * vec2(extent)" in text:
            failures.append(f"ambient visibility consumer bypasses its product origin: {name}")

    # Stroked paths: binding 5 packs the segment's widths and its neighbours' widths at the
    # joints (DVZ_PATH_VERTEX_WIDTH_FLOATS); render and query stages must read the same layout.
    for name in ["path.vert", "path_dash.vert", "path_query_u32.vert"]:
        text = (GLSL_DIR / name).read_text(encoding="utf8")
        if "layout(location = 5) in vec4 inWidths;" not in text or \
                "layout(location = 10) in vec2 inNextWidths;" not in text:
            failures.append(f"GLSL path width layout differs: {name}")
    for name in ["path.vert.wgsl", "path_dash.vert.wgsl", "path_query_u32.vert.wgsl"]:
        text = (WGSL_DIR / name).read_text(encoding="utf8")
        if "@location(5) widths: vec4f" not in text or \
                "@location(10) next_widths: vec2f" not in text:
            failures.append(f"WGSL path width layout differs: {name}")
    # Dashed strokes reuse the solid stroke shaders: outside their marked blocks they must stay
    # identical, so joins, caps, clipping and widths cannot drift between the two.
    for directory, solid, dashed in [
        (GLSL_DIR, "path.vert", "path_dash.vert"),
        (GLSL_DIR, "path.frag", "path_dash.frag"),
        (WGSL_DIR, "path.vert.wgsl", "path_dash.vert.wgsl"),
        (WGSL_DIR, "path.frag.wgsl", "path_dash.frag.wgsl"),
    ]:
        base = (directory / solid).read_text(encoding="utf8").splitlines()
        restored = _path_dash_restored((directory / dashed).read_text(encoding="utf8"))
        if restored.splitlines() != base:
            failures.append(f"dashed path shader drifted from {solid}: {dashed}")
    return failures


def main() -> int:
    failures = _failures()
    if failures:
        for failure in failures:
            print(f"FAIL: {failure}", file=sys.stderr)
        return 1
    print("scene shader ABI check passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
