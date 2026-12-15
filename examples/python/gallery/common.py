"""Shared helpers for Python gallery examples."""

from __future__ import annotations

import ctypes
import os
from pathlib import Path
import time

import datoviz as dvz
import numpy as np


WIDTH = 1280
HEIGHT = 720

BG = dvz.DvzColor(13, 18, 25, 255)
TEXT = dvz.DvzColor(217, 226, 236, 255)
CYAN = dvz.DvzColor(34, 211, 238, 255)
BLUE = dvz.DvzColor(96, 165, 250, 255)
GREEN = dvz.DvzColor(74, 222, 128, 255)
YELLOW = dvz.DvzColor(250, 204, 21, 255)
RED = dvz.DvzColor(248, 113, 113, 255)
WHITE = dvz.DvzColor(255, 255, 255, 255)

SMOKE_MODE = os.environ.get("DVZ_PYTHON_GALLERY_SMOKE", "") == "1"
SMOKE_FRAMES = max(1, int(os.environ.get("DVZ_PYTHON_GALLERY_SMOKE_FRAMES", "3")))


def color_array(*colors):
    return np.array([[c.r, c.g, c.b, c.a] for c in colors], dtype=np.uint8)


# Keep showcase tokens aligned with examples/c/example_style.c.
PANEL_BG = dvz.DvzColor(22, 27, 34, 255)
GRAPHITE_CYAN = (
    dvz.DvzColor(29, 43, 54, 255),
    dvz.DvzColor(76, 201, 240, 255),
    dvz.DvzColor(128, 255, 219, 255),
    dvz.DvzColor(255, 183, 3, 255),
)


def showcase_axis_style(tick_size=16, label_size=20, tick_gap=8, label_gap=0, grid_alpha=160, minor_alpha=220):
    style = dvz.dvz_axis_style()
    style.spine_width = style.major_tick_width = 1.5
    style.minor_tick_width = style.grid_width = 1.0
    style.tick_size_px = tick_size
    style.label_size_px = label_size
    style.tick_gap_px = tick_gap
    style.label_gap_px = label_gap
    style.grid_color[:] = (48, 54, 61, grid_alpha)
    style.spine_color[:] = style.major_tick_color[:] = (201, 209, 217, 255)
    style.minor_tick_color[:] = (140, 151, 165, minor_alpha)
    style.show_grid = True
    return style


def continuous_scale(scene, name: bytes = b"python_gallery_scale", *, palette=(BG, CYAN, GREEN, YELLOW)):
    colors = (dvz.DvzColor * len(palette))(*palette)
    colormap = dvz.dvz_colormap_custom(scene, name, colors, len(palette))
    if not colormap:
        raise RuntimeError("dvz_colormap_custom() failed")

    desc = dvz.dvz_scale_desc()
    desc.kind = dvz.DVZ_SCALE_CONTINUOUS
    scale = dvz.dvz_scale(scene, ctypes.byref(desc))
    if not scale:
        raise RuntimeError("dvz_scale() failed")
    dvz.dvz_scale_set_domain(scale, 0.0, 1.0)
    dvz.dvz_scale_set_colormap(scale, colormap)
    return scale


def categorical_scale(scene, categories, label: bytes = b"categories"):
    desc = dvz.dvz_scale_desc()
    desc.kind = dvz.DVZ_SCALE_CATEGORICAL
    desc.label = label
    scale = dvz.dvz_scale(scene, ctypes.byref(desc))
    if not scale:
        raise RuntimeError("dvz_scale() failed")

    c_categories = (dvz.DvzScaleCategory * len(categories))()
    for i, (category_id, name, color) in enumerate(categories):
        c_categories[i].category_id = int(category_id)
        c_categories[i].order = i
        c_categories[i].label = name.encode() if isinstance(name, str) else name
        c_categories[i].color = color
    if dvz.dvz_scale_set_categories(scale, c_categories, len(c_categories)) != 0:
        raise RuntimeError("dvz_scale_set_categories() failed")
    return scale


def image_quad():
    positions = np.array(
        [
            [-0.88, -0.66, 0.0],
            [-0.88, +0.66, 0.0],
            [+0.88, -0.66, 0.0],
            [+0.88, +0.66, 0.0],
        ],
        dtype=np.float32,
    )
    texcoords = np.array(
        [[0.0, 0.0], [0.0, 1.0], [1.0, 0.0], [1.0, 1.0]],
        dtype=np.float32,
    )
    return positions, texcoords


def add_image(scene, panel, field, scale=None, alpha=False):
    image = dvz.dvz_image(scene, 0)
    if not image:
        raise RuntimeError("dvz_image() failed")

    positions, texcoords = image_quad()
    dvz.dvz_visual_set_data(image, "position", positions)
    dvz.dvz_visual_set_data(image, "texcoords", texcoords)
    if scale is not None:
        dvz.dvz_visual_set_scale(image, b"color", scale)
    if dvz.dvz_visual_set_field(image, b"field", field) != 0:
        raise RuntimeError("dvz_visual_set_field() failed")
    dvz.dvz_visual_set_depth_test(image, False)
    if alpha:
        dvz.dvz_visual_set_alpha_mode(image, dvz.DVZ_ALPHA_BLENDED)
    add_visual(panel, image)
    return image


def scene_panel(width: int = WIDTH, height: int = HEIGHT):
    scene = dvz.dvz_scene()
    if not scene:
        raise RuntimeError("dvz_scene() failed")
    figure = dvz.dvz_figure(scene, width, height, 0)
    if not figure:
        raise RuntimeError("dvz_figure() failed")
    panel = dvz.dvz_panel_full(figure)
    if not panel:
        raise RuntimeError("dvz_panel_full() failed")
    dvz.dvz_panel_set_background_color(panel, BG)
    return scene, figure, panel


def set_panel_directional_light(scene, panel, direction):
    """Install one panel-specific directional light while retaining scene ambient light."""
    desc = dvz.dvz_light_desc(dvz.DVZ_LIGHT_DIRECTIONAL)
    desc.direction[:] = direction
    light = dvz.dvz_light(scene, ctypes.byref(desc))
    if not light:
        raise RuntimeError("dvz_light() failed")
    lights = (ctypes.POINTER(dvz.DvzLight) * 2)()
    lights[0] = dvz.dvz_scene_default_ambient(scene)
    lights[1] = light
    if dvz.dvz_panel_set_lights(panel, lights, 2) != 0:
        raise RuntimeError("dvz_panel_set_lights() failed")
    return light


def panel_rect(figure, x: float, y: float, width: float, height: float):
    desc = dvz.dvz_panel_desc()
    desc.x = x
    desc.y = y
    desc.width = width
    desc.height = height
    panel = dvz.dvz_panel(figure, ctypes.byref(desc))
    if not panel:
        raise RuntimeError("dvz_panel() failed")
    dvz.dvz_panel_set_background_color(panel, BG)
    return panel


def _view(app, figure, title: str):
    if SMOKE_MODE:
        view = dvz.dvz_view_offscreen(app, figure, WIDTH, HEIGHT)
    else:
        view = dvz.dvz_view_window(app, figure, WIDTH, HEIGHT, title.encode())
    if not view:
        raise RuntimeError("failed to create gallery view")
    return view


def capture_smoke(view) -> None:
    """Capture and validate the current view when smoke capture is requested."""
    capture = os.environ.get("DVZ_PYTHON_GALLERY_CAPTURE", "")
    if SMOKE_MODE and capture:
        path = Path(capture)
        path.parent.mkdir(parents=True, exist_ok=True)
        rgba = dvz.dvz_view_capture_rgba(view)
        if rgba is None or rgba.size == 0:
            raise RuntimeError("dvz_view_capture_rgba() returned no pixels")
        if not np.any(rgba[..., :3] != rgba[0, 0, :3]):
            raise RuntimeError("gallery smoke capture is blank")
        if dvz.dvz_view_capture_png(view, str(path).encode()) != 0:
            raise RuntimeError(f"dvz_view_capture_png() failed: {path}")


def _run_app(app, view) -> None:
    dvz.dvz_app_run(app, SMOKE_FRAMES if SMOKE_MODE else 0)
    capture_smoke(view)


def run_app(app, view) -> None:
    """Run interactively, or for a bounded frame count in gallery smoke mode."""
    _run_app(app, view)


def run(scene, figure, title: str):
    app = dvz.dvz_app(scene)
    if not app:
        raise RuntimeError("dvz_app() failed")
    try:
        view = _view(app, figure, title)
        _run_app(app, view)
    finally:
        dvz.dvz_app_destroy(app)
        dvz.dvz_scene_destroy(scene)


def run_with_view(scene, figure, title: str, configure_view):
    app = dvz.dvz_app(scene)
    if not app:
        raise RuntimeError("dvz_app() failed")
    try:
        view = _view(app, figure, title)
        configure_view(view)
        _run_app(app, view)
    finally:
        dvz.dvz_app_destroy(app)
        dvz.dvz_scene_destroy(scene)


def run_with_frame_callback(scene, figure, title: str, on_frame, configure_view=None):
    run_with_input_callbacks(scene, figure, title, on_frame=on_frame, configure_view=configure_view)


def run_with_input_callbacks(
    scene,
    figure,
    title: str,
    *,
    on_pointer=None,
    on_frame=None,
    configure_view=None,
):
    app = dvz.dvz_app(scene)
    if not app:
        raise RuntimeError("dvz_app() failed")
    view = None
    router = None
    input_subscription = 0
    frame_callback_set = False
    failure = None

    def checked(callback):
        # ctypes cannot unwind through C. Stop the loop and re-raise on the Python side.
        def invoke(*args):
            nonlocal failure
            if failure is not None:
                return
            try:
                callback(*args)
            except BaseException as exc:
                failure = exc
                dvz.dvz_app_stop(app)

        return invoke

    try:
        view = _view(app, figure, title)
        if configure_view is not None:
            configure_view(view)

        if on_pointer is not None:
            router = dvz.dvz_view_input(view)
            if not router:
                raise RuntimeError("dvz_view_input() failed")

            @checked
            def input_callback(_router, event_ptr, _user_data):
                event = event_ptr.contents
                if event.type != dvz.DVZ_INPUT_EVENT_POINTER:
                    return
                on_pointer(event.content.pointer)
                dvz.dvz_view_request_frame(view)

            input_subscription = dvz.dvz_input_subscribe_event(router, input_callback, None)
            if input_subscription == 0:
                raise RuntimeError("dvz_input_subscribe_event() failed")

        if on_frame is not None:
            state = {"index": 0, "start": time.monotonic()}

            @checked
            def frame_callback(view_arg, _user_data):
                frame_index = state["index"]
                elapsed = time.monotonic() - state["start"]
                on_frame(view_arg, frame_index, elapsed)
                state["index"] = frame_index + 1
                dvz.dvz_view_request_frame(view_arg)

            if dvz.dvz_view_set_frame_callback(view, frame_callback, None) != 0:
                raise RuntimeError("dvz_view_set_frame_callback() failed")
            frame_callback_set = True

        dvz.dvz_app_run(app, SMOKE_FRAMES if SMOKE_MODE else 0)
        if failure is not None:
            raise failure
        capture_smoke(view)
    finally:
        if input_subscription and router:
            dvz.dvz_input_unsubscribe(router, input_subscription)
        if frame_callback_set and view:
            dvz.dvz_view_set_frame_callback(view, None, None)
        dvz.dvz_app_destroy(app)
        dvz.dvz_scene_destroy(scene)


def figure_to_panel_px(panel, x: float, y: float):
    src = (ctypes.c_double * 2)(float(x), float(y))
    dst = (ctypes.c_double * 2)()
    ok = dvz.dvz_panel_transform_point(
        panel,
        dvz.DVZ_PANEL_COORD_FIGURE_PX,
        dvz.DVZ_PANEL_COORD_PANEL_PX,
        src,
        dst,
    )
    if not ok:
        return None
    return float(dst[0]), float(dst[1])


def panel_px_to_data(panel, x: float, y: float):
    src = (ctypes.c_double * 2)(float(x), float(y))
    dst = (ctypes.c_double * 2)()
    ok = dvz.dvz_panel_position_to_data(panel, dvz.DVZ_PANEL_COORD_PANEL_PX, src, dst)
    if not ok:
        return None
    return float(dst[0]), float(dst[1])


def queue_panel_query(panel, x: float, y: float, request_id: int, target, *, hit_policy=None):
    request = dvz.dvz_query_request()
    request.request_id = request_id
    request.target = target
    if hit_policy is not None:
        request.hit_policy = hit_policy
    return dvz.dvz_panel_query_px(panel, float(x), float(y), ctypes.byref(request))


def poll_queries(scene):
    while True:
        result = dvz.DvzQueryResult()
        if not dvz.dvz_scene_poll_query(scene, ctypes.byref(result)):
            break
        yield result


def create_item_selection(scene, tint=YELLOW):
    desc = dvz.dvz_selection_desc()
    desc.mode = dvz.DVZ_SELECT_TOGGLE
    desc.target = dvz.DVZ_SCENE_TARGET_ITEM
    selection = dvz.dvz_selection(scene, ctypes.byref(desc))
    if not selection:
        raise RuntimeError("dvz_selection() failed")

    style = dvz.dvz_selection_visual_style()
    style.selected_visual_flags = dvz.DVZ_ITEM_STATE_VISUAL_TINT
    style.selected_tint = tint
    style.selected_tint_mix = 1.0
    style.unselected_visual_flags = dvz.DVZ_ITEM_STATE_VISUAL_NONE
    if dvz.dvz_selection_set_visual_style(selection, ctypes.byref(style)) != 0:
        raise RuntimeError("dvz_selection_set_visual_style() failed")
    return selection


def create_item_hover(scene, scale: float):
    desc = dvz.dvz_hover_desc()
    desc.target = dvz.DVZ_SCENE_TARGET_ITEM
    desc.hit_policy = dvz.DVZ_QUERY_HIT_FRONTMOST
    hover = dvz.dvz_hover(scene, ctypes.byref(desc))
    if not hover:
        raise RuntimeError("dvz_hover() failed")

    style = dvz.dvz_item_state_visual_style()
    style.visual_flags = dvz.DVZ_ITEM_STATE_VISUAL_SCALE
    style.scale = float(scale)
    if dvz.dvz_hover_set_visual_style(hover, ctypes.byref(style)) != 0:
        raise RuntimeError("dvz_hover_set_visual_style() failed")
    return hover


def query_item_hit(query, visual_family, item_count: int) -> bool:
    return (
        query.status == dvz.DVZ_QUERY_STATUS_HIT
        and bool(query.hit)
        and query.visual_family == visual_family
        and query.resolved_target == dvz.DVZ_SCENE_TARGET_ITEM
        and query.resolved_id < item_count
    )


def bind_panzoom(view, scene, panel, dims):
    controller = dvz.dvz_panzoom(scene, None)
    if not controller:
        raise RuntimeError("dvz_panzoom() failed")
    if dvz.dvz_view_bind_controller(view, panel, controller, dims) != 0:
        raise RuntimeError("dvz_view_bind_controller() failed")
    panzoom = dvz.dvz_controller_panzoom(controller)
    if not panzoom:
        raise RuntimeError("dvz_controller_panzoom() failed")
    return controller, panzoom


def manual_camera(panel):
    camera = dvz.dvz_camera_desc()
    camera.view.eye[:] = (2.60, 3.20, 2.40)
    camera.view.target[:] = (0.0, 0.0, 0.0)
    camera.view.up[:] = (0.0, 1.0, 0.0)
    camera.projection.fov_y = 0.66
    camera.projection.near_clip = 0.05
    camera.projection.far_clip = 100.0
    if dvz.dvz_panel_set_camera_desc(panel, ctypes.byref(camera)) != 0:
        raise RuntimeError("dvz_panel_set_camera_desc() failed")
    return camera


def add_cube_mesh(scene, panel, size: float = 1.25):
    face_colors = (dvz.DvzColor * 6)(CYAN, GREEN, YELLOW, RED, TEXT, BLUE)
    desc = dvz.dvz_geometry_cube_desc()
    desc.size = size
    desc.face_colors = face_colors
    desc.face_color_count = len(face_colors)
    geometry = dvz.dvz_geometry_cube(ctypes.byref(desc))
    if not geometry:
        raise RuntimeError("dvz_geometry_cube() failed")

    try:
        mesh = dvz.dvz_mesh(scene, 0)
        if not mesh:
            raise RuntimeError("dvz_mesh() failed")
        if dvz.dvz_mesh_set_geometry(mesh, geometry) != 0:
            raise RuntimeError("dvz_mesh_set_geometry() failed")
    finally:
        dvz.dvz_geometry_destroy(geometry)

    material = dvz.dvz_material_desc()
    material.model = dvz.DVZ_MATERIAL_MODEL_UNLIT
    if dvz.dvz_visual_set_material(mesh, ctypes.byref(material)) != 0:
        raise RuntimeError("dvz_visual_set_material() failed")
    add_visual(panel, mesh)
    return mesh


def set_filled_point_style(visual):
    style = dvz.dvz_point_style_desc()
    style.aspect = dvz.DVZ_SHAPE_ASPECT_FILLED
    style.stroke_width_px = 0.0
    if dvz.dvz_point_set_style(visual, ctypes.byref(style)) != 0:
        raise RuntimeError("dvz_point_set_style() failed")


def set_outline_marker_style(visual, edge_color=TEXT):
    style = dvz.dvz_marker_style()
    style.aspect = dvz.DVZ_SHAPE_ASPECT_OUTLINE
    style.edge_color = edge_color
    style.stroke_width_px = 2.25
    if dvz.dvz_marker_set_style(visual, ctypes.byref(style)) != 0:
        raise RuntimeError("dvz_marker_set_style() failed")


def add_visual(panel, visual):
    if dvz.dvz_panel_add_visual(panel, visual, None) != 0:
        raise RuntimeError("dvz_panel_add_visual() failed")


def add_points(scene, panel, positions, colors, diameters):
    point = dvz.dvz_point(scene, 0)
    if not point:
        raise RuntimeError("dvz_point() failed")
    dvz.dvz_visual_set_data_many(
        point,
        {
            "position": positions,
            "color": colors,
            "diameter_px": diameters,
        },
    )
    set_filled_point_style(point)
    dvz.dvz_visual_set_depth_test(point, False)
    add_visual(panel, point)
    return point
