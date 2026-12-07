#!/usr/bin/env python3
"""A 3D view of scattered sites linked to a 2D view of one slice through them."""

from __future__ import annotations

import ctypes

import numpy as np

import datoviz as dvz

from examples.python.gallery import common as ex


SITE_COUNT = 40
SLICE_SIZE = 160
SLICE_Y = 0.0
QUERY_HOVER_ID = 41
QUERY_CLICK_ID = 42

# Graphite-cyan style colors used by the C scenario.
ACCENT_PRIMARY = (76, 201, 240)
WARNING = (255, 183, 3)
ERROR = (239, 71, 111)
TEXT = (201, 209, 217)
PANEL_BG = (22, 27, 34)


def site_positions() -> np.ndarray:
    """Deterministic pseudo-random sites in [-0.85, 0.85]^3 (same 32-bit LCG as the C file)."""
    seed = 20261206
    values = np.empty(3 * SITE_COUNT, dtype=np.float32)
    for i in range(values.size):
        seed = (1664525 * seed + 1013904223) & 0xFFFFFFFF
        values[i] = 0.85 * (2.0 * (seed >> 8) / 16777216.0 - 1.0)
    return values.reshape(SITE_COUNT, 3)


def _site_colors(sites: np.ndarray) -> np.ndarray:
    """Cyan above the slice, pink below."""
    above = (sites[:, 1] >= SLICE_Y)[:, None]
    rgb = np.where(above, ACCENT_PRIMARY, ERROR)
    return np.concatenate((rgb, np.full((SITE_COUNT, 1), 255)), axis=1).astype(np.uint8)


def slice_pixels(sites: np.ndarray) -> np.ndarray:
    """Site density on a muted background inside a lobed mask; row 0 is the far edge (z = -1)."""
    c = 2.0 * (np.arange(SLICE_SIZE, dtype=np.float32) + 0.5) / SLICE_SIZE - 1.0
    x, z = np.meshgrid(c, c)
    s = 0.22 + 0.10 * np.sin(6.0 * x) * np.cos(5.0 * z)
    for sx, sy, sz in sites:
        # Sites close to the slice leave a bright footprint.
        dy = sy - SLICE_Y
        s = s + 0.9 * np.exp(-dy * dy / 0.03) * np.exp(-((x - sx) ** 2 + (z - sz) ** 2) / 0.010)
    stops = np.array([(18, 26, 44), (52, 96, 142), (214, 228, 240)], dtype=np.float32)
    s = np.clip(s, 0.0, 1.0) * 2.0
    k = (s >= 1.0).astype(np.int32)
    t = (s - k)[..., None]
    rgba = np.empty((SLICE_SIZE, SLICE_SIZE, 4), dtype=np.uint8)
    rgba[..., :3] = (stops[k] + t * (stops[k + 1] - stops[k])).astype(np.uint8)
    # Hard-edged lobed region; the outside is fully transparent.
    edge = 0.80 + 0.10 * np.sin(3.0 * np.arctan2(z, x) + 0.5)
    rgba[..., 3] = np.where(np.sqrt(x * x + z * z) < edge, 255, 0)
    return rgba


def _add_spheres(scene, panel, sites, channel, keys):
    sphere = dvz.dvz_sphere(scene, dvz.DVZ_SPHERE_FLAGS_LIGHTING)
    if not sphere:
        raise RuntimeError("dvz_sphere() failed")
    dvz.dvz_visual_set_query_capabilities(sphere, dvz.DVZ_QUERY_CAPABILITY_ITEM)
    material = dvz.dvz_standard_material_desc()
    material.standard.roughness = 0.38
    material.standard.specular = 0.42
    material.standard.rim_strength = 0.26
    radii = np.full(SITE_COUNT, 0.05, dtype=np.float32)
    if (
        dvz.dvz_sphere_set_mode(sphere, dvz.DVZ_SPHERE_MODE_RAYCAST_IMPOSTOR) != 0
        or dvz.dvz_visual_set_material(sphere, ctypes.byref(material)) != 0
        or dvz.dvz_visual_set_data_many(
            sphere, {"position": sites, "radius": radii, "color": _site_colors(sites)}
        )
        != 0
        or dvz.dvz_visual_set_link_keys(sphere, channel, keys) != 0
    ):
        raise RuntimeError("sphere setup failed")
    ex.add_visual(panel, sphere)
    return sphere


def _add_projected(scene, panel, sites, channel, keys):
    """Sites projected onto the slice; 2D data coordinates are (x, -z)."""
    positions = np.stack(
        (sites[:, 0], -sites[:, 2], np.zeros(SITE_COUNT, dtype=np.float32)), axis=1
    ).astype(np.float32)
    dy = sites[:, 1] - SLICE_Y
    sizes = (9.0 + 17.0 * np.exp(-dy * dy / 0.08)).astype(np.float32)

    point = dvz.dvz_point(scene, 0)
    if not point:
        raise RuntimeError("dvz_point() failed")
    # Plain discs: GPU queries do not evaluate styled point coverage, so a point style would
    # make hover and click in this view fail closed.
    dvz.dvz_visual_set_query_capabilities(point, dvz.DVZ_QUERY_CAPABILITY_ITEM)
    if (
        dvz.dvz_visual_set_data_many(
            point, {"position": positions, "color": _site_colors(sites), "diameter_px": sizes}
        )
        != 0
        or dvz.dvz_visual_set_depth_test(point, False) != 0
        or dvz.dvz_visual_set_link_keys(point, channel, keys) != 0
        # Blended points on a higher z-layer draw after the blended image.
        or dvz.dvz_visual_set_alpha_mode(point, dvz.DVZ_ALPHA_BLENDED) != 0
    ):
        raise RuntimeError("point setup failed")
    attach = dvz.dvz_visual_attach_desc()
    attach.z_layer = 1
    if dvz.dvz_panel_add_visual(panel, point, ctypes.byref(attach)) != 0:
        raise RuntimeError("dvz_panel_add_visual() failed")
    return point


def _add_plane(scene, panel, field) -> None:
    """Opaque masked slice plane; corners are top-left, bottom-left, top-right, bottom-right."""
    corners = tuple((x, SLICE_Y, z) for x, z in ((-1, -1), (-1, 1), (1, -1), (1, 1)))
    uv = ((0.0, 0.0), (0.0, 1.0), (1.0, 0.0), (1.0, 1.0))
    order = (0, 1, 2, 2, 1, 3)
    mesh = dvz.dvz_mesh(scene, 0)
    if not mesh:
        raise RuntimeError("dvz_mesh() failed")
    material = dvz.dvz_material_desc()
    material.model = dvz.DVZ_MATERIAL_MODEL_UNLIT
    data = {
        "position": np.array([corners[k] for k in order], dtype=np.float32),
        "color": np.full((6, 4), 255, dtype=np.uint8),
        "normal": np.tile(np.array((0.0, 1.0, 0.0), dtype=np.float32), (6, 1)),
        "texcoords": np.array([uv[k] for k in order], dtype=np.float32),
    }
    if (
        dvz.dvz_visual_set_data_many(mesh, data) != 0
        or dvz.dvz_visual_set_field(mesh, b"texture", field) != 0
        or dvz.dvz_visual_set_material(mesh, ctypes.byref(material)) != 0
        or dvz.dvz_visual_set_alpha_mode(mesh, dvz.DVZ_ALPHA_MASK) != 0
        or dvz.dvz_visual_set_alpha_cutoff(mesh, 0.5) != 0
    ):
        raise RuntimeError("slice plane setup failed")
    ex.add_visual(panel, mesh)


def _add_image(scene, panel, field) -> None:
    """The slice texture as a 2D image over [-1, 1]^2 with row 0 at the top."""
    positions = np.array(((-1, 1, 0), (-1, -1, 0), (1, 1, 0), (1, -1, 0)), dtype=np.float32)
    texcoords = np.array(((0, 0), (0, 1), (1, 0), (1, 1)), dtype=np.float32)
    image = dvz.dvz_image(scene, 0)
    if (
        not image
        or dvz.dvz_visual_set_data(image, b"position", positions) != 0
        or dvz.dvz_visual_set_data(image, b"texcoords", texcoords) != 0
        or dvz.dvz_visual_set_field(image, b"field", field) != 0
        or dvz.dvz_visual_set_depth_test(image, False) != 0
        or dvz.dvz_visual_set_alpha_mode(image, dvz.DVZ_ALPHA_BLENDED) != 0
    ):
        raise RuntimeError("slice image setup failed")
    ex.add_visual(panel, image)


def _add_label(panel, text: bytes) -> None:
    desc = dvz.dvz_label_desc()
    desc.text = text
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


def _add_panels(figure):
    """Two side-by-side panels: 3D (left) and 2D slice (right)."""
    grid = dvz.dvz_figure_grid(figure, 1, 2)
    margins = dvz.DvzPanelReserve(left_px=56.0, right_px=56.0, top_px=56.0, bottom_px=56.0)
    if (
        not grid
        or dvz.dvz_grid_set_margins(grid, ctypes.byref(margins)) != 0
        or dvz.dvz_grid_set_gutter(grid, 34.0, 0.0) != 0
    ):
        raise RuntimeError("grid setup failed")
    panels = (dvz.dvz_grid_panel(grid, 0, 0), dvz.dvz_grid_panel(grid, 0, 1))
    for panel in panels:
        if not panel:
            raise RuntimeError("dvz_grid_panel() failed")
        dvz.dvz_panel_set_background_color(panel, dvz.DvzColor(*PANEL_BG, 255))

    # Same view as the C scenario's default 3D camera with extent 0.95.
    camera = dvz.dvz_camera_desc()
    camera.view.eye[:] = (-0.25 * 0.95, 2.0 * 0.95, 4.0 * 0.95)
    camera.view.target[:] = (0.0, 0.0, 0.0)
    camera.view.up[:] = (0.0, 1.0, 0.0)
    camera.projection.fov_y = 0.66
    camera.projection.near_clip = 0.05
    camera.projection.far_clip = 95.0
    if dvz.dvz_panel_set_camera_desc(panels[0], ctypes.byref(camera)) != 0:
        raise RuntimeError("dvz_panel_set_camera_desc() failed")

    view2d = dvz.dvz_panel_view2d_desc()
    view2d.aspect = dvz.DVZ_PANEL_VIEW2D_ASPECT_EQUAL
    view2d.padding = 0.04
    if (
        dvz.dvz_panel_set_domain(panels[1], dvz.DVZ_DIM_X, -1.0, 1.0) != 0
        or dvz.dvz_panel_set_domain(panels[1], dvz.DVZ_DIM_Y, -1.0, 1.0) != 0
        or dvz.dvz_panel_set_view2d(panels[1], ctypes.byref(view2d)) != 0
    ):
        raise RuntimeError("2D panel setup failed")
    _add_label(panels[0], b"3D sites and masked slice plane")
    _add_label(panels[1], b"Slice with projected sites")
    return panels


def build_scene():
    """Build the scene and return the scene, figure, panels and interaction state."""
    scene = dvz.dvz_scene()
    figure = dvz.dvz_figure(scene, ex.WIDTH, ex.HEIGHT, 0)
    if not scene or not figure:
        raise RuntimeError("scene setup failed")
    panels = _add_panels(figure)
    sites = site_positions()

    field = dvz.dvz_sampled_field_from_array(scene, slice_pixels(sites))
    _add_plane(scene, panels[0], field)
    _add_image(scene, panels[1], field)

    # Both site visuals share link keys on one channel: hover and selection show in both panels.
    channel = dvz.dvz_link_channel(scene, b"sites")
    if not channel:
        raise RuntimeError("dvz_link_channel() failed")
    # Signed site ids: sites below the slice get negative ids. A link key holds the 64-bit
    # pattern of the signed id, so queries return it unchanged.
    ids = np.arange(1, SITE_COUNT + 1, dtype=np.int64)
    keys = np.where(sites[:, 1] >= SLICE_Y, ids, -ids).astype(np.int64).view(np.uint64)
    spheres = _add_spheres(scene, panels[0], sites, channel, keys)
    points = _add_projected(scene, panels[1], sites, channel, keys)
    state = {
        "selection": ex.create_item_selection(scene, dvz.DvzColor(*WARNING, 255)),
        "hover": ex.create_item_hover(scene, 1.4),
        "views": {dvz.dvz_visual_id(spheres): "3d", dvz.dvz_visual_id(points): "2d"},
        "hover_key": None,
        "sites": sites,
    }
    return scene, figure, panels, state


def _site_view(state, query):
    """Return "3d" or "2d" for a site hit, otherwise None."""
    if query.status != dvz.DVZ_QUERY_STATUS_HIT or not query.hit:
        return None
    if query.resolved_target != dvz.DVZ_SCENE_TARGET_ITEM or query.resolved_id >= SITE_COUNT:
        return None
    return state["views"].get(query.visual_id)


def handle_query(state, query) -> None:
    """Apply one polled query to the shared hover or selection."""
    view = _site_view(state, query)
    if query.request_id == QUERY_CLICK_ID:
        if view is None:
            dvz.dvz_selection_clear(state["selection"])
            return
        if dvz.dvz_selection_apply_query(state["selection"], query) != 0:
            raise RuntimeError("dvz_selection_apply_query() failed")
        print(f"toggle site {query.resolved_id} from {view} view")
    elif query.request_id == QUERY_HOVER_ID:
        if view is None:
            if state["hover_key"] is not None:
                dvz.dvz_hover_clear(state["hover"])
            state["hover_key"] = None
            return
        if state["hover_key"] != query.link_key:
            if dvz.dvz_hover_apply_query(state["hover"], query) != 0:
                raise RuntimeError("dvz_hover_apply_query() failed")
            print(f"hover site {query.resolved_id} from {view} view")
        state["hover_key"] = query.link_key


def queue_pointer_query(panels, x: float, y: float, click: bool) -> bool:
    """Queue a query in the panel under a figure-pixel position; return False outside both."""
    for panel in panels:
        rect = dvz.DvzRect()
        if not dvz.dvz_panel_inner_rect_px(panel, ctypes.byref(rect)):
            continue
        if not (rect.x <= x < rect.x + rect.width and rect.y <= y < rect.y + rect.height):
            continue
        pos = ex.figure_to_panel_px(panel, x, y)
        if pos is None:
            continue
        ex.queue_panel_query(
            panel,
            pos[0],
            pos[1],
            QUERY_CLICK_ID if click else QUERY_HOVER_ID,
            dvz.DVZ_SCENE_TARGET_ITEM,
            hit_policy=dvz.DVZ_QUERY_HIT_FRONTMOST,
        )
        return True
    return False


def main() -> None:
    scene, figure, panels, state = build_scene()

    def configure_view(view) -> None:
        arcball = dvz.dvz_view_arcball(view, panels[0], None)
        if not arcball:
            raise RuntimeError("dvz_view_arcball() failed")
        angles = (ctypes.c_float * 3)(0.40, -0.35, 0.0)
        if dvz.dvz_arcball_set(arcball, angles) != 0:
            raise RuntimeError("dvz_arcball_set() failed")
        ex.bind_panzoom(view, scene, panels[1], dvz.DVZ_DIM_MASK_XY)

    def on_pointer(event) -> None:
        click = (
            event.type == dvz.DVZ_POINTER_EVENT_CLICK
            and event.button == dvz.DVZ_POINTER_BUTTON_LEFT
        )
        if event.type != dvz.DVZ_POINTER_EVENT_MOVE and not click:
            return
        if queue_pointer_query(panels, event.pos[0], event.pos[1], click):
            return
        # Outside both panels: clear the hover, and the selection on click.
        if state["hover_key"] is not None:
            dvz.dvz_hover_clear(state["hover"])
        state["hover_key"] = None
        if click:
            dvz.dvz_selection_clear(state["selection"])

    def on_frame(_view, _frame_index: int, _elapsed: float) -> None:
        for query in ex.poll_queries(scene):
            handle_query(state, query)

    ex.run_with_input_callbacks(
        scene,
        figure,
        "Scientific Linked Views",
        on_pointer=on_pointer,
        on_frame=on_frame,
        configure_view=configure_view,
    )


if __name__ == "__main__":
    main()
