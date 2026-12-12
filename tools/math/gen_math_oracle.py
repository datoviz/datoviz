#!/usr/bin/env python3
# Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
# Licensed under the MIT license. See LICENSE file in the project root for details.
# SPDX-License-Identifier: MIT

"""Matplotlib 3.11.2 mathtext extent oracle for the native formula engine.

Runs Matplotlib's own parser and box model (default `dejavusans` font set) and records, in em:
- the raw box extent (width, height above the baseline, depth below), before Matplotlib's ceil to
  whole pixels;
- every shipped glyph as [codepoint, x, y, scale, advance, ink_bottom, ink_top]: pen position
  relative to the baseline origin (y down), font size relative to the formula size, and the
  glyph's advance and ink extent (y up from its own baseline) at that size;
- every shipped rule as [x, y, w, h] (top-left corner, y down);
- the DejaVu Sans x-height Matplotlib scales its placement constants by (`x_height`, em);
- `genfrac_px`: an explicit \\genfrac rule thickness at several sizes and dpi, in output pixels
  (Matplotlib's unit for it), with the formula's raw box height plus depth in pixels.
Functional reference only: the native engine uses other fonts, so tests compare structure (glyph
sequence, script sizes, vertical placement, rules) with font-aware tolerances.

Usage: python -I tools/math/gen_math_oracle.py formulas.txt [...] --output oracle.json
"""

import argparse
import hashlib
import json
import sys

SIZE = 100.0  # px (fontsize in points at 72 dpi)
# Explicit \genfrac rule thickness: values, and (size in points, dpi) pairs. 12 pt at 144 dpi is a
# device pixel ratio of 2 for a 12 px size; 10 pt at 100 dpi is Matplotlib's default figure.
GENFRAC = "$\\genfrac{}{}{%s}{0}{\\dfrac{a}{b}}{\\dfrac{c}{d}}$"
GENFRAC_VALUES = ("1", "7", "12.5", "20", "100", "-1")
GENFRAC_SIZES = ((8, 72), (12, 72), (24, 72), (48, 72), (12, 144), (10, 100))


def r(v):
    return round(float(v), 5)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("inputs", nargs="+")
    ap.add_argument("--output", required=True)
    args = ap.parse_args()
    import matplotlib
    from matplotlib import _mathtext
    from matplotlib.font_manager import FontProperties
    from matplotlib.ft2font import LoadFlags

    if matplotlib.__version__ != "3.11.2":
        sys.exit("pinned Matplotlib 3.11.2 required, got " + matplotlib.__version__)
    src = _mathtext.__file__
    digest = hashlib.sha256(open(src, "rb").read()).hexdigest()
    out = {"schema": "math-oracle.v2", "matplotlib": matplotlib.__version__,
           "_mathtext_sha256": digest, "fontset": "dejavusans", "size_px": SIZE,
           "units": "em", "formulas": {}}
    parser = _mathtext.Parser()
    for path in args.inputs:
        for line in open(path, encoding="utf-8").read().splitlines():
            if not line:
                continue
            fonts = _mathtext.DejaVuSansFonts(FontProperties(size=SIZE), LoadFlags.NO_HINTING)
            try:
                box = parser.parse(line, fonts, SIZE, 72)
                shipped = _mathtext.ship(box)
                glyphs = []
                for ox, oy, info in shipped.glyphs:
                    m = info.metrics
                    num = info.num
                    # DejaVu fonts draw \prime from BaKoMa cmsy10, where it is character 0x30;
                    # record it as U+2032 PRIME, the codepoint the native engine draws.
                    if info.font.family_name == "cmsy10" and num == 0x30:
                        num = 0x2032
                    glyphs.append([num, r(ox / SIZE), r((oy - box.height) / SIZE),
                                   r(info.fontsize / SIZE), r(m.advance / SIZE),
                                   r(m.ymin / SIZE), r(m.ymax / SIZE)])
                # Rule.render stores (x, top, w, h) in top-down coordinates from the box top.
                rules = [[r(x / SIZE), r((y - box.height) / SIZE), r(w / SIZE), r(h / SIZE)]
                         for x, y, w, h in shipped.rects]
                out["formulas"][line] = {"status": "ok", "width": box.width / SIZE,
                                         "ascent": box.height / SIZE, "depth": box.depth / SIZE,
                                         "glyphs": glyphs, "rules": rules}
            except Exception as exc:  # Matplotlib refuses
                out["formulas"][line] = {"status": "refused",
                                         "message": str(exc).strip().splitlines()[-1][:200]}
    fonts = _mathtext.DejaVuSansFonts(FontProperties(size=SIZE), LoadFlags.NO_HINTING)
    out["x_height"] = r(fonts.get_xheight("it", SIZE, 72) / SIZE)
    rows = []
    for size_pt, dpi in GENFRAC_SIZES:
        for value in GENFRAC_VALUES:
            fonts = _mathtext.DejaVuSansFonts(FontProperties(size=size_pt), LoadFlags.NO_HINTING)
            box = parser.parse(GENFRAC % value, fonts, size_pt, dpi)
            rects = _mathtext.ship(box).rects
            # Ship order: numerator \dfrac rule, the \genfrac rule, denominator \dfrac rule. A
            # negative thickness is laid out but its rule is not drawn.
            rule_px = rects[1][3] if len(rects) == 3 else 0.0
            rows.append({"size_pt": size_pt, "dpi": dpi, "em_px": r(size_pt * dpi / 72.0),
                         "value": float(value), "rules": len(rects), "rule_px": r(rule_px),
                         "total_px": r(box.height + box.depth)})
    out["genfrac_px"] = {"formula": GENFRAC, "rows": rows}
    with open(args.output, "w", encoding="utf-8") as f:
        json.dump(out, f, indent=1, ensure_ascii=False, sort_keys=True)


if __name__ == "__main__":
    main()
