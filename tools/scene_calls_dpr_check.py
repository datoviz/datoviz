#!/usr/bin/env python3
"""Check scene-call presentation in Chrome WebGPU from real screenshots and measured-ink clicks.

The recorded SessionInfo logical size and device scale set the canvas backing store; the display
device pixel ratio only scales the canvas on screen. For one packet and one display ratio this:

1. Plays the packet (tools/scene_calls_browser_probe.mjs) and takes a Page.captureScreenshot.
   The ink (pixels away from the screenshot background) and the centroid of each fixture colour
   class, in CSS pixels, must match the native render at the recorded scale (logical pixels), so
   a frame drawn into part of the canvas fails. The backing store must equal logical x recorded
   scale whatever the display ratio.
2. Measures click points on the screenshot: one interior pixel per mark of each colour class
   (marker, segment, path), a padding pixel left of the plot, and a background pixel inside the
   plot far from any ink. A fresh session clicks those CSS points: marks must hit the expected
   visual (and item, for points and segments ranked left to right); padding and background miss.
3. Drags (panzoom), measures the moved ink, then a fresh session applies the polled view packet
   and clicks the moved marks (view round trip).
4. Changes the display ratio and then the CSS box mid-session (resize observer): the backing
   store keeps the recorded size, the ink follows the CSS box, and clicks scaled to the narrow
   box still hit.
5. For multi-figure fixtures, selects the other figure: same presentation, picks come from the
   selected figure.

Usage: scene_calls_dpr_check.py --fixture {s1_pick,two_figures} --packet P --arena A
           --native-png PNG --dpr N --out DIR [--icd JSON] [--headed]
The native PNG is tools/scene_calls_native_render.py output for the same packet (rendered at the
recorded device scale). Writes DIR/dpr_check.json and every screenshot; exits 1 on failure.
Run from the repository root with the GPU lock held (it starts Chrome several times). Headless
Chrome may leave the WebGPU canvas out of screenshots (a blank canvas box fails the geometry
checks); then run under a private virtual display with --headed, for example
`env -u DISPLAY xvfb-run -a python tools/scene_calls_dpr_check.py ... --headed`.
"""

from __future__ import annotations

import argparse
import json
import os
import struct
import subprocess
import sys
from pathlib import Path

import numpy as np
from PIL import Image
from scipy import ndimage

HEADER_SIZE, RECORD_SIZE = 56, 32
INK_DELTA = 40  # max channel distance from the background colour for a pixel to count as ink
CLASS_DELTA = 48  # max channel distance from a class colour
GEOMETRY_TOL = 1.5  # CSS px: bbox and centroid agreement with the native reference

FIXTURES = {
    # tools: s1_pick_scene (GSP leaf export). Visual ids are the engine ids the picks report.
    "s1_pick": {
        "classes": [
            {"name": "path", "rgb": (214, 38, 41), "visual": "13", "rank_items": False},
            {"name": "point", "rgb": (43, 161, 43), "visual": "14", "rank_items": True},
            {"name": "segment", "rgb": (31, 120, 181), "visual": "15", "rank_items": True},
        ],
        # Right and slightly down: no mark leaves the plot, so left-to-right item ranks hold.
        "drag": (300, 240, 340, 250),
        "select": None,
    },
    # Two full-size figures with five pickable points each (same pixels, different domains);
    # figure 5 is the second one. Packets: dpr-repair make_packets_dpr.py two_figures_pick_s*.
    "two_figures": {
        "classes": [{"name": "point", "rgb": (200, 40, 40), "visual": None, "rank_items": True}],
        "drag": (300, 240, 340, 250),
        "select": 5,
    },
}


def recorded_presentation(packet: bytes):
    """Return the SessionInfo logical width, height and device scale of a packet."""
    body = HEADER_SIZE + RECORD_SIZE
    width, height = struct.unpack_from("<QQ", packet, body + 32)
    scale = struct.unpack_from("<f", packet, body + 48)[0]
    return int(width), int(height), float(scale)


def load_rgb(path: Path) -> np.ndarray:
    """Load an image as an int16 RGB array."""
    return np.asarray(Image.open(path).convert("RGB")).astype(np.int16)


def load_screen(path: Path, presentation, dpr: float) -> np.ndarray:
    """Screenshot pixels of the canvas box only (the page around it is not part of the frame)."""
    rgb = load_rgb(path)
    r = presentation["rect"]
    x0, y0 = int(round(r["x"] * dpr)), int(round(r["y"] * dpr))
    x1, y1 = int(round((r["x"] + r["width"]) * dpr)), int(round((r["y"] + r["height"]) * dpr))
    return rgb[y0:y1, x0:x1]


def background(rgb: np.ndarray) -> np.ndarray:
    """Return the most frequent colour of an image."""
    colours, counts = np.unique(rgb.reshape(-1, 3), axis=0, return_counts=True)
    return colours[np.argmax(counts)]


def near(rgb: np.ndarray, colour, delta: int) -> np.ndarray:
    """Return the mask of pixels within delta of a colour on every channel."""
    return np.max(np.abs(rgb - np.asarray(colour, np.int16)), axis=-1) <= delta


def ink_mask(rgb: np.ndarray, bg: np.ndarray) -> np.ndarray:
    """Return the mask of pixels that differ from the background."""
    return ~near(rgb, bg, INK_DELTA)


def bbox(mask: np.ndarray, px_per_unit: float):
    """Return the [x0, y0, x1, y1] bounding box of a mask in CSS or logical units."""
    ys, xs = np.nonzero(mask)
    if len(xs) == 0:
        return None
    return [float(xs.min()) / px_per_unit, float(ys.min()) / px_per_unit,
            float(xs.max() + 1) / px_per_unit, float(ys.max() + 1) / px_per_unit]


def geometry(rgb: np.ndarray, px_per_unit: float, classes):
    """Ink bbox and per-class centroids, in units of 1/px_per_unit pixels (CSS or logical)."""
    bg = background(rgb)
    out = {"background": [int(v) for v in bg], "ink_bbox": bbox(ink_mask(rgb, bg), px_per_unit),
           "classes": {}}
    for c in classes:
        mask = near(rgb, c["rgb"], CLASS_DELTA)
        ys, xs = np.nonzero(mask)
        out["classes"][c["name"]] = None if len(xs) == 0 else {
            "pixels": int(len(xs)),
            "centroid": [
                float(xs.mean() + 0.5) / px_per_unit,
                float(ys.mean() + 0.5) / px_per_unit,
            ],
            "bbox": bbox(mask, px_per_unit),
        }
    return out


def max_gap(got, ref):
    """Return the largest absolute difference between two coordinate lists."""
    return max(abs(a - b) for a, b in zip(got, ref, strict=False))


def compare_geometry(got, ref):
    """Largest absolute difference (CSS vs logical px) between screenshot and native geometry."""
    worst = 0.0
    if got["ink_bbox"] is None or ref["ink_bbox"] is None:
        return float("inf")
    worst = max(worst, max_gap(got["ink_bbox"], ref["ink_bbox"]))
    for name, r in ref["classes"].items():
        g = got["classes"].get(name)
        if r is None or g is None:
            return float("inf")
        worst = max(worst, max_gap(g["centroid"], r["centroid"]), max_gap(g["bbox"], r["bbox"]))
    return worst


def interior_points(rgb: np.ndarray, colour, dpr: float):
    """One interior pixel per connected mark of a colour class, as CSS points, left to right."""
    mask = near(rgb, colour, CLASS_DELTA)
    radius = max(1, int(round(dpr)))
    core = ndimage.binary_erosion(mask, structure=np.ones((2 * radius + 1,) * 2, bool))
    if not core.any():
        core = mask
    labels, count = ndimage.label(mask, structure=np.ones((3, 3), bool))
    points = []
    for label in range(1, count + 1):
        ys, xs = np.nonzero(core & (labels == label))
        if len(xs) == 0:
            continue
        # The core pixel nearest the core centroid (always on the mark, even for curved paths).
        cx, cy = xs.mean(), ys.mean()
        i = int(np.argmin((xs - cx) ** 2 + (ys - cy) ** 2))
        points.append(((float(xs[i]) + 0.5) / dpr, (float(ys[i]) + 0.5) / dpr, int(len(xs))))
    points.sort()
    return points


def empty_points(rgb: np.ndarray, dpr: float, classes):
    """CSS points of a padding pixel (left of all ink) and a background pixel inside the plot."""
    bg = background(rgb)
    ink = ink_mask(rgb, bg)
    distance = ndimage.distance_transform_edt(~ink)
    marks = np.zeros(ink.shape, bool)
    for c in classes:
        marks |= near(rgb, c["rgb"], CLASS_DELTA)
    ys, xs = np.nonzero(marks)
    x0, y0, x1, y1 = xs.min(), ys.min(), xs.max(), ys.max()
    left = np.nonzero(ink.any(axis=0))[0].min()  # first ink column (axis labels or ticks)
    # Padding: the middle column of the margin left of all ink, at the row (within the vertical
    # extent of the marks) farthest from any ink; never a canvas edge pixel.
    px = max(0, left // 2)
    rows = distance[y0: y1 + 1, px]
    py = y0 + int(np.argmax(rows))
    strip = distance
    inner = distance[y0: y1 + 1, x0: x1 + 1]
    by, bx = np.unravel_index(np.argmax(inner), inner.shape)
    return {
        "padding": ((px + 0.5) / dpr, (py + 0.5) / dpr, float(strip[py, px]) / dpr),
        "background": ((x0 + bx + 0.5) / dpr, (y0 + by + 0.5) / dpr, float(inner[by, bx]) / dpr),
    }


def probe(args, out: Path, steps, env, figure=None):
    """Run the browser probe once with the given steps and return its report."""
    cmd = ["node", "tools/scene_calls_browser_probe.mjs", "--packet", str(args.packet),
           "--arena", str(args.arena), "--out", str(out), "--gpu-backend=vulkan",
           "--dpr", str(args.dpr)]
    if args.headed:
        cmd.append("--headed")
    if figure is not None:
        cmd += ["--figure", str(figure)]
    cmd += [str(s) for s in steps]
    with open(str(out) + ".err", "w") as err:
        subprocess.run(  # noqa: S603
            cmd, check=True, env=env, stdout=subprocess.DEVNULL, stderr=err
        )
    return json.loads((out / "browser.json").read_text())


def click_targets(rgb, dpr, fixture):
    """Measured click targets: (label, css x, css y, expectation)."""
    targets = []
    for c in fixture["classes"]:
        marks = interior_points(rgb, c["rgb"], dpr)
        chosen = list(enumerate(marks))
        if c["name"] == "path":
            chosen = chosen[:1] + chosen[-1:] if len(chosen) > 1 else chosen
        else:
            chosen = chosen[1:2] + chosen[-1:] if len(chosen) > 2 else chosen
        for rank, (x, y, area) in chosen:
            targets.append({
                "label": f"{c['name']}{rank}", "css": [round(x, 3), round(y, 3)], "core_px": area,
                "expect": "hit", "visual": c["visual"],
                "item": str(rank) if c["rank_items"] else None,
            })
    for label, (x, y, clearance) in empty_points(rgb, dpr, fixture["classes"]).items():
        targets.append({"label": label, "css": [round(x, 3), round(y, 3)],
                        "clearance_css": round(clearance, 2), "expect": "miss"})
    return targets


def judge(targets, report, scale=1.0):
    """Compare probe click results with the expected hit or miss per target."""
    clicks = [s for s in report["steps"] if s["kind"] == "click"]
    rows, ok = [], len(clicks) == len(targets)
    sequences = [c["pick"].get("sequence") for c in clicks]
    ok &= sequences == sorted(set(sequences))
    ok &= all(isinstance(s, int) and s > 0 for s in sequences)
    for t, c in zip(targets, clicks, strict=False):
        p = c["pick"]
        hit = p.get("status") == 1 and p.get("hit") is True
        good = hit if t["expect"] == "hit" else not hit
        if good and t["expect"] == "hit":
            if t.get("visual") is not None:
                good &= p.get("visualId") == t["visual"]
            if t.get("item") is not None:
                good &= p.get("itemId") == t["item"]
        ok &= good
        rows.append({**t, "clicked_css": c["p"], "scale": scale,
                     "pick": {k: p.get(k) for k in ("sequence", "status", "hit", "visualFamily",
                                                    "figureId", "panelId", "visualId", "itemId")},
                     "ok": bool(good)})
    return rows, bool(ok)


def click_steps(targets, factor=1.0):
    """Return probe --click arguments for targets, scaled to the current CSS size."""
    steps = []
    for t in targets:
        steps += ["--click", round(t["css"][0] * factor, 3), round(t["css"][1] * factor, 3)]
    return steps


def main():
    """Run the presentation check for one fixture, recorded scale and display ratio."""
    ap = argparse.ArgumentParser()
    ap.add_argument("--fixture", choices=sorted(FIXTURES), required=True)
    ap.add_argument("--packet", type=Path, required=True)
    ap.add_argument("--arena", type=Path, required=True)
    ap.add_argument("--native-png", type=Path, required=True)
    ap.add_argument("--dpr", type=float, required=True)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--icd")
    ap.add_argument("--headed", action="store_true", help="headed Chrome (use a virtual display)")
    args = ap.parse_args()
    fixture = FIXTURES[args.fixture]
    args.out.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    if args.icd:
        env["VK_ICD_FILENAMES"] = args.icd
    width, height, scale = recorded_presentation(args.packet.read_bytes())
    fb = [int(round(width * scale)), int(round(height * scale))]
    dpr = args.dpr
    result = {"fixture": args.fixture, "packet": str(args.packet), "logical": [width, height],
              "recorded_scale": scale, "display_dpr": dpr, "expected_backing_store": fb,
              "checks": {}}
    checks = result["checks"]

    native = load_rgb(args.native_png)
    checks["native_size"] = list(native.shape[1::-1]) == fb
    ref = geometry(native, scale, fixture["classes"])
    result["native_geometry"] = ref

    # 1. Initial presentation from a real screenshot.
    first = probe(args, args.out / "initial", [], env)
    result["adapter"] = first.get("adapter")
    pres = first["presentation"]
    result["presentation"] = pres
    checks["backing_store"] = [pres["canvas"]["width"], pres["canvas"]["height"]] == fb
    checks["css_box"] = [pres["rect"]["width"], pres["rect"]["height"]] == [width, height]
    checks["capture_size"] = [first["capture"]["width"], first["capture"]["height"]] == fb
    full = load_rgb(args.out / "initial" / "screen.png")
    expected_shot = [round(width * dpr), round(height * dpr)]
    checks["screenshot_size"] = list(full.shape[1::-1]) == expected_shot
    shot = load_screen(args.out / "initial" / "screen.png", pres, dpr)
    got = geometry(shot, dpr, fixture["classes"])
    result["screen_geometry"] = got
    result["screen_vs_native_css_px"] = compare_geometry(got, ref)
    checks["screen_matches_native_geometry"] = result["screen_vs_native_css_px"] <= GEOMETRY_TOL
    capture = load_rgb(args.out / "initial" / "browser.png")
    capture_geometry = geometry(capture, scale, fixture["classes"])
    result["capture_vs_native_css_px"] = compare_geometry(capture_geometry, ref)
    checks["capture_matches_native_geometry"] = result["capture_vs_native_css_px"] <= GEOMETRY_TOL

    # 2. Clicks at measured ink, padding and background (fresh session).
    targets = click_targets(shot, dpr, fixture)
    picked = probe(args, args.out / "clicks", click_steps(targets), env)
    result["clicks"], checks["clicks"] = judge(targets, picked)

    # 3. Drag, then the view round trip in a fresh session.
    dragged = probe(args, args.out / "drag", ["--drag", *fixture["drag"]], env)
    drag_step = dragged["steps"][0]
    checks["drag_view_packet"] = "view" in drag_step
    view = [args.out / "drag" / "view0.packet", args.out / "drag" / "view0.arena"]
    moved = load_screen(args.out / "drag" / "screen0.png", pres, dpr)
    moved_targets = click_targets(moved, dpr, fixture)
    replay = probe(args, args.out / "view", ["--view", *view, *click_steps(moved_targets)], env)
    replay_shot = load_screen(args.out / "view" / "screen0.png", pres, dpr)
    result["view_vs_drag_css_px"] = compare_geometry(
        geometry(replay_shot, dpr, fixture["classes"]), geometry(moved, dpr, fixture["classes"]))
    checks["view_matches_drag"] = result["view_vs_drag_css_px"] <= GEOMETRY_TOL
    moved_geometry = geometry(moved, dpr, fixture["classes"])
    checks["drag_moved_ink"] = compare_geometry(moved_geometry, got) > 2.0
    result["after_view"], checks["after_view_clicks"] = judge(moved_targets, replay)
    result["view_packet_sha256"] = drag_step.get("view", {}).get("packet_sha256")

    # 4. Display ratio change, then a narrow CSS box, mid-session.
    other = 1.0 if dpr != 1.0 else 2.0
    narrow = [width // 2, height // 2]
    resize = probe(args, args.out / "resize",
                   ["--set-dpr", other, "--css", *narrow, *click_steps(targets, 0.5)], env)
    s_dpr, s_css = resize["steps"][0], resize["steps"][1]
    result["resize"] = {"after_dpr": s_dpr["presentation"], "after_css": s_css["presentation"]}
    checks["resize_dpr_backing_store"] = [s_dpr["presentation"]["canvas"]["width"],
                                          s_dpr["presentation"]["canvas"]["height"]] == fb
    checks["resize_css_backing_store"] = [s_css["presentation"]["canvas"]["width"],
                                          s_css["presentation"]["canvas"]["height"]] == fb
    dpr_shot = load_screen(args.out / "resize" / "screen0.png", s_dpr["presentation"], other)
    result["resize_dpr_vs_native_css_px"] = compare_geometry(
        geometry(dpr_shot, other, fixture["classes"]), ref)
    checks["resize_dpr_geometry"] = result["resize_dpr_vs_native_css_px"] <= GEOMETRY_TOL
    css_shot = load_screen(args.out / "resize" / "screen1.png", s_css["presentation"], other)
    # The narrow box shows the same frame at half size in the top-left of the viewport: one
    # logical pixel is half a CSS pixel, that is other / 2 screenshot pixels.
    half = geometry(css_shot, other / 2.0, fixture["classes"])
    result["resize_css_vs_native_logical_px"] = compare_geometry(half, ref)
    checks["resize_css_geometry"] = result["resize_css_vs_native_logical_px"] <= 2 * GEOMETRY_TOL
    result["narrow_clicks"], checks["narrow_clicks"] = judge(targets, resize, 0.5)
    for row in result["narrow_clicks"]:
        row["css"] = [round(v * 0.5, 3) for v in row["css"]]

    # 5. Selected figure (multi-figure fixtures).
    if fixture["select"] is not None:
        sel = probe(args, args.out / "select",
                    ["--select", fixture["select"], *click_steps(targets)], env)
        step = sel["steps"][0]
        checks["select_backing_store"] = [step["presentation"]["canvas"]["width"],
                                          step["presentation"]["canvas"]["height"]] == fb
        sel_shot = load_screen(args.out / "select" / "screen0.png", step["presentation"], dpr)
        result["select_vs_native_css_px"] = compare_geometry(
            geometry(sel_shot, dpr, fixture["classes"]), ref)
        checks["select_geometry"] = result["select_vs_native_css_px"] <= GEOMETRY_TOL
        result["select_clicks"], checks["select_clicks"] = judge(targets, sel)
        first_figure = {r["pick"]["figureId"] for r in result["clicks"] if r["expect"] == "hit"}
        hits = [r for r in result["select_clicks"] if r["expect"] == "hit"]
        selected_figure = {r["pick"]["figureId"] for r in hits}
        result["figures"] = {"initial": sorted(first_figure), "selected": sorted(selected_figure)}
        checks["select_routes_picks"] = (len(first_figure) == 1 and len(selected_figure) == 1
                                         and first_figure != selected_figure)

    errors = []
    for name in ("initial", "clicks", "drag", "view", "resize", "select"):
        path = args.out / name / "browser.json"
        if path.exists():
            r = json.loads(path.read_text())
            messages = r.get("page_errors", []) + r.get("console_errors", [])
            errors += [f"{name}: {e}" for e in messages]
    result["errors"] = errors
    checks["no_page_errors"] = not errors
    result["pass"] = all(bool(v) for v in checks.values())
    (args.out / "dpr_check.json").write_text(json.dumps(result, indent=1) + "\n")
    print(json.dumps({"fixture": args.fixture, "scale": scale, "dpr": dpr, "pass": result["pass"],
                      "failed": [k for k, v in checks.items() if not v],
                      "screen_vs_native": result["screen_vs_native_css_px"]}))
    return 0 if result["pass"] else 1


if __name__ == "__main__":
    sys.exit(main())
