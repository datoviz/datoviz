#!/usr/bin/env python3
"""Render a scene-call packet natively (Vulkan, offscreen) and pick items at figure pixels.

This is the native reference for the browser player: same packet, same logical size and
recorded SessionInfo device scale (the PNG is logical size x device scale), and the same click
request as the WASM player (`_scene_calls_click`: item target, frontmost hit, panel-local pixels
from the figure pixel).

Usage: scene_calls_native_render.py PACKET ARENA OUTDIR [--view PACKET ARENA]...
                                    [--click X Y]... [--click-data X Y]...
Writes OUTDIR/native.png, OUTDIR/view<N>.png after each view packet, and OUTDIR/native_render.json.
Picks run after every view packet: --click takes figure pixels, --click-data takes data
coordinates of the first panel and reports the figure pixel where they are drawn. Figure pixels
are logical pixels at every device scale.
"""

from __future__ import annotations

import argparse
import ctypes
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
sys.path.insert(0, str(ROOT / 'tools'))

import datoviz.raw as dvz  # noqa: E402
from datoviz import scene_calls as sc  # noqa: E402
from scene_calls_native import device_scale, figure_id, logical_size  # noqa: E402

PICK_REQUEST_ID = 0x5343


def panels(session):
    lib = sc._lib()
    out = []
    for object_id in range(1, lib.dvz_scene_call_session_object_count(session._ptr) + 1):
        t = ctypes.c_uint32()
        ptr = lib.dvz_scene_call_session_object(session._ptr, object_id, ctypes.byref(t))
        if ptr and t.value == sc._meta.OBJECTS['panel']:
            out.append((object_id, ctypes.cast(ptr, ctypes.POINTER(dvz.DvzPanel))))
    return out


def pick(app, view, scene, panel_list, x, y):
    for object_id, panel in panel_list:
        rect = dvz.DvzRect()
        if not dvz.dvz_panel_inner_rect_px(panel, ctypes.byref(rect)):
            continue
        if not (rect.x <= x < rect.x + rect.width and rect.y <= y < rect.y + rect.height):
            continue
        src = (ctypes.c_double * 2)(x, y)
        dst = (ctypes.c_double * 2)()
        if not dvz.dvz_panel_transform_point(
                panel, dvz.DVZ_PANEL_COORD_FIGURE_PX, dvz.DVZ_PANEL_COORD_PANEL_PX, src, dst):
            continue
        request = dvz.dvz_query_request()
        request.target = dvz.DVZ_SCENE_TARGET_ITEM
        request.hit_policy = dvz.DVZ_QUERY_HIT_FRONTMOST
        request.request_id = PICK_REQUEST_ID
        assert dvz.dvz_panel_query_px(panel, dst[0], dst[1], ctypes.byref(request)) == 0
        result = dvz.DvzQueryResult()
        for _ in range(8):
            dvz.dvz_view_render_once(view)
            if dvz.dvz_scene_poll_query(scene, ctypes.byref(result)):
                return {
                    'panel_object_id': object_id, 'status': int(result.status),
                    'hit': bool(result.hit), 'visualFamily': int(result.visual_family),
                    'resolvedTarget': int(result.resolved_target),
                    'visualId': str(result.visual_id), 'itemId': str(result.item_id),
                    'panelId': str(result.panel_id), 'figureId': str(result.figure_id),
                    'panel_position': [result.panel_position[0], result.panel_position[1]],
                }
        return {'panel_object_id': object_id, 'error': 'no query result after 8 frames'}
    return {'error': 'no panel under the pixel'}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('packet', type=Path)
    ap.add_argument('arena', type=Path)
    ap.add_argument('out', type=Path)
    ap.add_argument('--click', nargs=2, type=float, action='append', default=[])
    ap.add_argument('--view', nargs=2, type=Path, action='append', default=[])
    ap.add_argument('--click-data', nargs=2, type=float, action='append', default=[])
    args = ap.parse_args()
    packet = args.packet.read_bytes()
    args.out.mkdir(parents=True, exist_ok=True)
    width, height = logical_size(packet)
    scene = dvz.dvz_scene()
    session = sc.NativeSession(scene)
    session.apply(packet, args.arena.read_bytes())
    figure = ctypes.cast(session.figure(figure_id(packet)), ctypes.POINTER(dvz.DvzFigure))
    app = dvz.dvz_app(scene)
    view = dvz.dvz_view_offscreen(app, figure, width, height)
    scale = device_scale(packet)
    if scale != 1.0:
        assert dvz.dvz_view_resize_scaled(view, width, height, scale) == 0
    dvz.dvz_app_run(app, 2)
    png = args.out / 'native.png'
    assert dvz.dvz_view_capture_png(view, str(png).encode()) == 0
    report = {'logical_size': [width, height], 'device_scale': scale, 'png': str(png.name),
              'picks': []}
    panel_list = panels(session)
    report['views'] = []
    for index, (vp, va) in enumerate(args.view):
        session.apply(vp.read_bytes(), va.read_bytes())
        dvz.dvz_app_run(app, 2)
        path = args.out / f'view{index}.png'
        assert dvz.dvz_view_capture_png(view, str(path).encode()) == 0
        report['views'].append({'packet': str(vp), 'png': path.name})
    clicks = [(x, y, None) for x, y in args.click]
    for dx, dy in args.click_data:
        src = (ctypes.c_double * 2)(dx, dy)
        dst = (ctypes.c_double * 2)()
        assert dvz.dvz_panel_transform_point(
            panel_list[0][1], dvz.DVZ_PANEL_COORD_DATA, dvz.DVZ_PANEL_COORD_FIGURE_PX, src, dst)
        clicks.append((round(dst[0], 3), round(dst[1], 3), [dx, dy]))
    for x, y, data in clicks:
        entry = {'p': [x, y], 'pick': pick(app, view, scene, panel_list, x, y)}
        if data is not None:
            entry['data'] = data
        report['picks'].append(entry)
    (args.out / 'native_render.json').write_text(json.dumps(report, indent=1) + '\n')
    print(json.dumps(report, indent=1))
    session.destroy()
    dvz.dvz_app_destroy(app)
    dvz.dvz_scene_destroy(scene)


if __name__ == '__main__':
    main()
