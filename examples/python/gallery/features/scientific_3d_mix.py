#!/usr/bin/env python3
"""Opaque, masked and translucent scientific 3D content with hover and click selection."""

from __future__ import annotations

import ctypes
import math

import numpy as np

import datoviz as dvz

from examples.python.gallery import common as ex


SITE_COUNT = 16
PATH_POINTS = 96
REGION_COUNT = 3
CLOUD_COUNT = 720
SLICE_SIZE = 128
QUERY_HOVER_ID = 31
QUERY_CLICK_ID = 32
TAU = 2.0 * math.pi

# Graphite-cyan style colors used by the C scenario.
ACCENT_PRIMARY = (76, 201, 240)
ACCENT_SECONDARY = (128, 255, 219)
WARNING = (255, 183, 3)
ERROR = (239, 71, 111)
TEXT = (201, 209, 217)
LABEL = b"Sites, trajectories, translucent regions and cloud, masked and translucent slices"


def _ramp(s: np.ndarray, alpha: np.ndarray) -> np.ndarray:
    """Map scalars in [0, 1] to a dark-blue, teal, amber RGBA8 ramp."""
    stops = np.array([(28, 52, 128), (40, 178, 170), (250, 214, 92)], dtype=np.float32)
    s = np.clip(s, 0.0, 1.0) * 2.0
    i = (s >= 1.0).astype(np.int32)
    t = (s - i)[..., None]
    rgba = np.empty(s.shape + (4,), dtype=np.uint8)
    rgba[..., :3] = (stops[i] + t * (stops[i + 1] - stops[i])).astype(np.uint8)
    rgba[..., 3] = alpha
    return rgba


def _slice_grid():
    c = 2.0 * (np.arange(SLICE_SIZE, dtype=np.float32) + 0.5) / SLICE_SIZE - 1.0
    return np.meshgrid(c, c)


def _mask_slice_pixels() -> np.ndarray:
    """Lobed region with a soft alpha edge and a transparent outside; row 0 is the far edge."""
    x, y = _slice_grid()
    r = np.sqrt(x * x + y * y)
    edge = 0.74 + 0.14 * np.sin(5.0 * np.arctan2(y, x))
    a = np.clip((edge - r) / 0.10 + 0.5, 0.0, 1.0)
    s = 0.5 + 0.5 * np.sin(5.0 * x + 1.0) * np.cos(4.0 * y)
    return _ramp(s, (255.0 * a).astype(np.uint8))


def _wboit_slice_pixels() -> np.ndarray:
    """Two Gaussian bumps with value-dependent alpha; row 0 is the top edge."""
    x, y = _slice_grid()
    b0 = np.exp(-((x + 0.35) ** 2 + (y + 0.20) ** 2) / 0.10)
    b1 = np.exp(-((x - 0.45) ** 2 + (y - 0.30) ** 2) / 0.06)
    s = np.minimum(b0 + 0.85 * b1, 1.0)
    return _ramp(s, (40.0 + 150.0 * s).astype(np.uint8))


def _standard_material(rim: float = 0.26):
    material = dvz.dvz_standard_material_desc()
    material.standard.roughness = 0.38
    material.standard.specular = 0.42
    material.standard.rim_strength = rim
    return material


def _add_sites(scene, panel):
    a = TAU * np.arange(SITE_COUNT, dtype=np.float32) / SITE_COUNT
    r = 0.66 + 0.14 * np.sin(3.0 * a)
    positions = np.stack(
        (r * np.cos(a), 0.32 * np.sin(2.0 * a) + 0.06, r * np.sin(a)), axis=1
    ).astype(np.float32)
    radii = (0.06 + 0.025 * (1.0 + np.sin(5.0 * a))).astype(np.float32)
    palette = (ACCENT_PRIMARY, ERROR, TEXT)
    colors = np.array([(*palette[i % 3], 255) for i in range(SITE_COUNT)], dtype=np.uint8)

    sphere = dvz.dvz_sphere(scene, dvz.DVZ_SPHERE_FLAGS_LIGHTING)
    if not sphere:
        raise RuntimeError("dvz_sphere() failed")
    dvz.dvz_visual_set_query_capabilities(sphere, dvz.DVZ_QUERY_CAPABILITY_ITEM)
    material = _standard_material()
    if (
        dvz.dvz_sphere_set_mode(sphere, dvz.DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) != 0
        or dvz.dvz_visual_set_material(sphere, ctypes.byref(material)) != 0
        or dvz.dvz_visual_set_data_many(
            sphere, {"position": positions, "radius": radii, "color": colors}
        )
        != 0
    ):
        raise RuntimeError("sphere setup failed")
    ex.add_visual(panel, sphere)
    return sphere


def _add_trajectories(scene, panel) -> None:
    t = np.linspace(0.0, 1.0, PATH_POINTS, dtype=np.float32)
    # Rising helix that shrinks toward the top.
    a = TAU * 1.5 * t
    r = 0.92 - 0.30 * t
    helix = np.stack((r * np.cos(a), -0.55 + 1.15 * t, r * np.sin(a)), axis=1)
    # Lissajous loop through the region cluster.
    loop = np.stack(
        (0.70 * np.sin(TAU * t + 0.4), 0.40 * np.sin(2.0 * TAU * t), 0.70 * np.cos(TAU * t)),
        axis=1,
    )
    positions = np.concatenate((helix, loop)).astype(np.float32)
    colors = np.array(
        [(*WARNING, 255)] * PATH_POINTS + [(*ACCENT_SECONDARY, 255)] * PATH_POINTS,
        dtype=np.uint8,
    )
    widths = np.array([4.0] * PATH_POINTS + [3.0] * PATH_POINTS, dtype=np.float32)
    lengths = (ctypes.c_uint32 * 2)(PATH_POINTS, PATH_POINTS)

    path = dvz.dvz_path(scene, 0)
    if not path:
        raise RuntimeError("dvz_path() failed")
    if (
        dvz.dvz_visual_set_data_many(
            path, {"position": positions, "color": colors, "stroke_width_px": widths}
        )
        != 0
        or dvz.dvz_path_set_subpaths(path, 2, lengths) != 0
        or dvz.dvz_path_set_caps(path, dvz.DVZ_SEGMENT_CAP_ROUND, dvz.DVZ_SEGMENT_CAP_ROUND) != 0
        or dvz.dvz_path_set_join(path, dvz.DVZ_PATH_JOIN_ROUND, 4.0) != 0
    ):
        raise RuntimeError("path setup failed")
    ex.add_visual(panel, path)


def _add_regions(scene, panel):
    desc = dvz.dvz_geometry_sphere_desc()
    desc.radius = 1.0
    desc.rings = 24
    desc.sectors = 48
    desc.color = dvz.DvzColor(*ACCENT_SECONDARY, 96)
    geometry = dvz.dvz_geometry_sphere(ctypes.byref(desc))
    if not geometry:
        raise RuntimeError("dvz_geometry_sphere() failed")
    try:
        mesh = dvz.dvz_mesh(scene, 0)
        if not mesh or dvz.dvz_mesh_set_geometry(mesh, geometry) != 0:
            raise RuntimeError("dvz_mesh_set_geometry() failed")
    finally:
        dvz.dvz_geometry_destroy(geometry)

    # Center (x, y, z) and axis scales of each ellipsoid instance.
    shapes = (
        (-0.34, +0.08, +0.06, 0.40, 0.28, 0.32),
        (+0.38, -0.06, -0.22, 0.28, 0.36, 0.26),
        (+0.06, +0.34, +0.40, 0.26, 0.20, 0.28),
    )
    transforms = np.zeros((REGION_COUNT, 4, 4), dtype=np.float32)
    for i, (x, y, z, sx, sy, sz) in enumerate(shapes):
        # Column-major layout: rows of this array are matrix columns.
        transforms[i] = np.diag((sx, sy, sz, 1.0))
        transforms[i, 3, :3] = (x, y, z)

    # A weak rim keeps the region color readable through the translucent surfaces.
    material = _standard_material(rim=0.08)
    material.alpha_mode = dvz.DVZ_ALPHA_WBOIT
    dvz.dvz_visual_set_query_capabilities(mesh, dvz.DVZ_QUERY_CAPABILITY_ITEM)
    if (
        dvz.dvz_visual_set_data(mesh, b"instance_transform", transforms) != 0
        or dvz.dvz_visual_set_material(mesh, ctypes.byref(material)) != 0
        or dvz.dvz_visual_set_alpha_mode(mesh, dvz.DVZ_ALPHA_WBOIT) != 0
    ):
        raise RuntimeError("region mesh setup failed")
    ex.add_visual(panel, mesh)
    return mesh


def _add_cloud(scene, panel) -> None:
    # Golden-angle shell samples with deterministic radial jitter.
    i = np.arange(CLOUD_COUNT, dtype=np.float64)
    y = 1.0 - 2.0 * (i + 0.5) / CLOUD_COUNT
    ring = np.sqrt(np.maximum(1.0 - y * y, 0.0))
    phi = 2.39996323 * i
    rad = 0.55 + 0.45 * np.mod(0.6180339887 * i, 1.0)
    positions = np.stack(
        (rad * ring * np.cos(phi), 0.80 * rad * y, rad * ring * np.sin(phi)), axis=1
    ).astype(np.float32)
    colors = np.tile(np.array((*ACCENT_PRIMARY, 110), dtype=np.uint8), (CLOUD_COUNT, 1))
    sizes = np.full(CLOUD_COUNT, 5.0, dtype=np.float32)

    point = dvz.dvz_point(scene, 0)
    if not point:
        raise RuntimeError("dvz_point() failed")
    if dvz.dvz_visual_set_data_many(
        point, {"position": positions, "color": colors, "diameter_px": sizes}
    ) != 0:
        raise RuntimeError("dvz_visual_set_data_many(point) failed")
    ex.set_filled_point_style(point)
    if dvz.dvz_visual_set_alpha_mode(point, dvz.DVZ_ALPHA_WBOIT) != 0:
        raise RuntimeError("dvz_visual_set_alpha_mode(point) failed")
    ex.add_visual(panel, point)


def _add_slice(scene, panel, corners, normal, pixels, mode) -> None:
    """Add one textured two-triangle plane; corners are top-left, bottom-left, top-right,
    bottom-right and texture row 0 is the top edge."""
    order = (0, 1, 2, 2, 1, 3)
    uv = ((0.0, 0.0), (0.0, 1.0), (1.0, 0.0), (1.0, 1.0))
    positions = np.array([corners[k] for k in order], dtype=np.float32)
    texcoords = np.array([uv[k] for k in order], dtype=np.float32)
    normals = np.tile(np.array(normal, dtype=np.float32), (6, 1))
    colors = np.full((6, 4), 255, dtype=np.uint8)

    field = dvz.dvz_sampled_field_from_array(scene, pixels)
    mesh = dvz.dvz_mesh(scene, 0)
    if not mesh:
        raise RuntimeError("dvz_mesh() failed")
    material = dvz.dvz_material_desc()
    material.model = dvz.DVZ_MATERIAL_MODEL_UNLIT
    sampling = dvz.dvz_field_sampling_desc()
    sampling.min_filter = dvz.DVZ_FIELD_FILTER_LINEAR
    sampling.mag_filter = dvz.DVZ_FIELD_FILTER_LINEAR
    if (
        dvz.dvz_visual_set_data_many(
            mesh,
            {"position": positions, "color": colors, "normal": normals, "texcoords": texcoords},
        )
        != 0
        or dvz.dvz_visual_set_field(mesh, b"texture", field) != 0
        or dvz.dvz_visual_set_field_sampling(mesh, b"texture", ctypes.byref(sampling)) != 0
        or dvz.dvz_visual_set_material(mesh, ctypes.byref(material)) != 0
        or dvz.dvz_visual_set_alpha_mode(mesh, mode) != 0
    ):
        raise RuntimeError("slice setup failed")
    if mode == dvz.DVZ_ALPHA_MASK and dvz.dvz_visual_set_alpha_cutoff(mesh, 0.5) != 0:
        raise RuntimeError("dvz_visual_set_alpha_cutoff() failed")
    ex.add_visual(panel, mesh)


def _add_slices(scene, panel) -> None:
    # Floor slice at y = -0.72; the far edge (-z) is texture row 0.
    floor = ((-1.0, -0.72, -1.0), (-1.0, -0.72, +1.0), (+1.0, -0.72, -1.0), (+1.0, -0.72, +1.0))
    _add_slice(scene, panel, floor, (0.0, 1.0, 0.0), _mask_slice_pixels(), dvz.DVZ_ALPHA_MASK)
    # Back slice at z = -0.95; the top edge (+y) is texture row 0.
    back = ((-1.0, +0.85, -0.95), (-1.0, -0.72, -0.95), (+1.0, +0.85, -0.95), (+1.0, -0.72, -0.95))
    _add_slice(scene, panel, back, (0.0, 0.0, 1.0), _wboit_slice_pixels(), dvz.DVZ_ALPHA_WBOIT)


def _add_label(panel) -> None:
    desc = dvz.dvz_label_desc()
    desc.text = LABEL
    style = dvz.dvz_text_style()
    style.size_px = 18.0
    style.renderer = dvz.DVZ_TEXT_RENDERER_MSDF_ATLAS
    style.color[:] = (*TEXT, 255)
    placement = dvz.dvz_text_placement()
    placement.mode = dvz.DVZ_TEXT_PLACEMENT_SCREEN
    placement.anchor = dvz.DVZ_SCENE_ANCHOR_PANEL_TOP_LEFT
    placement.position[:] = (18.0, 18.0, 0.0)
    placement.text_anchor[:] = (0.0, 0.0)
    placement.has_text_anchor = True
    annotation = dvz.dvz_annotation_label(panel, ctypes.byref(desc))
    if (
        not annotation
        or dvz.dvz_annotation_set_style(annotation, ctypes.byref(style)) != 0
        or dvz.dvz_annotation_set_placement(annotation, ctypes.byref(placement)) != 0
    ):
        raise RuntimeError("label setup failed")


def _set_camera(panel) -> None:
    # Same view as the C scenario's default 3D camera with extent 0.82.
    camera = dvz.dvz_camera_desc()
    camera.view.eye[:] = (-0.25 * 0.82, 2.0 * 0.82, 4.0 * 0.82)
    camera.view.target[:] = (0.0, 0.0, 0.0)
    camera.view.up[:] = (0.0, 1.0, 0.0)
    camera.projection.fov_y = 0.66
    camera.projection.near_clip = 0.05
    camera.projection.far_clip = 82.0
    if dvz.dvz_panel_set_camera_desc(panel, ctypes.byref(camera)) != 0:
        raise RuntimeError("dvz_panel_set_camera_desc() failed")


def build_scene():
    """Build the scene and return the scene, figure, panel and interaction state."""
    scene, figure, panel = ex.scene_panel()
    _set_camera(panel)
    _add_label(panel)
    sites = _add_sites(scene, panel)
    regions = _add_regions(scene, panel)
    _add_trajectories(scene, panel)
    _add_cloud(scene, panel)
    _add_slices(scene, panel)
    state = {
        "selection": ex.create_item_selection(scene, dvz.DvzColor(*WARNING, 255)),
        "hover": ex.create_item_hover(scene, 1.25),
        "items": {
            dvz.dvz_visual_id(sites): ("site", SITE_COUNT),
            dvz.dvz_visual_id(regions): ("region", REGION_COUNT),
        },
        "cursor_valid": False,
        "latest_hover": None,
    }
    return scene, figure, panel, state


def _item_name(state, query):
    """Return "site" or "region" for a selectable item hit, otherwise None."""
    if query.status != dvz.DVZ_QUERY_STATUS_HIT or not query.hit:
        return None
    if query.resolved_target != dvz.DVZ_SCENE_TARGET_ITEM:
        return None
    name, count = state["items"].get(query.visual_id, (None, 0))
    return name if query.resolved_id < count else None


def handle_query(state, query) -> None:
    """Apply one polled query: clicks toggle selection, hovers enlarge the frontmost item."""
    name = _item_name(state, query)
    if query.request_id == QUERY_CLICK_ID:
        if name is None:
            dvz.dvz_selection_clear(state["selection"])
            return
        if dvz.dvz_selection_apply_query(state["selection"], query) != 0:
            raise RuntimeError("dvz_selection_apply_query() failed")
        print(f"toggle {name} id={query.resolved_id}")
    elif query.request_id == QUERY_HOVER_ID and state["cursor_valid"]:
        latest = state["latest_hover"]
        if name is None:
            if latest is not None:
                dvz.dvz_hover_clear(state["hover"])
            state["latest_hover"] = None
            return
        if latest != (query.visual_id, query.resolved_id):
            if dvz.dvz_hover_apply_query(state["hover"], query) != 0:
                raise RuntimeError("dvz_hover_apply_query() failed")
            print(f"hover {name} id={query.resolved_id}")
        state["latest_hover"] = (query.visual_id, query.resolved_id)


def main() -> None:
    scene, figure, panel, state = build_scene()

    def configure_view(view) -> None:
        arcball = dvz.dvz_view_arcball(view, panel, None)
        if not arcball:
            raise RuntimeError("dvz_view_arcball() failed")
        angles = (ctypes.c_float * 3)(-0.10, -0.30, 0.0)
        if dvz.dvz_arcball_set(arcball, angles) != 0:
            raise RuntimeError("dvz_arcball_set() failed")

    def on_pointer(event) -> None:
        click = (
            event.type == dvz.DVZ_POINTER_EVENT_CLICK
            and event.button == dvz.DVZ_POINTER_BUTTON_LEFT
        )
        if event.type != dvz.DVZ_POINTER_EVENT_MOVE and not click:
            return
        pos = ex.figure_to_panel_px(panel, event.pos[0], event.pos[1])
        state["cursor_valid"] = pos is not None
        if pos is None:
            if state["latest_hover"] is not None:
                dvz.dvz_hover_clear(state["hover"])
            state["latest_hover"] = None
            if click:
                dvz.dvz_selection_clear(state["selection"])
            return
        ex.queue_panel_query(
            panel,
            pos[0],
            pos[1],
            QUERY_CLICK_ID if click else QUERY_HOVER_ID,
            dvz.DVZ_SCENE_TARGET_ITEM,
            hit_policy=dvz.DVZ_QUERY_HIT_FRONTMOST,
        )

    def on_frame(_view, _frame_index: int, _elapsed: float) -> None:
        for query in ex.poll_queries(scene):
            handle_query(state, query)

    ex.run_with_input_callbacks(
        scene,
        figure,
        "Scientific 3D Mix",
        on_pointer=on_pointer,
        on_frame=on_frame,
        configure_view=configure_view,
    )


if __name__ == "__main__":
    main()
