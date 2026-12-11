"""Generate saved Matplotlib expectations for native minor ticks (linear AutoMinorLocator, fixed
minors, symlog SymmetricalLogLocator majors/minors/labels).

Usage: python -I tools/gen_axis_minor_cases.py <out_header.h> <out_json>

Runs against a trusted installed Matplotlib (3.11.x) with the Agg backend. Only the locators,
formatters and Axis.get_minorticklocs are exercised; ticks are filtered to the view like
Axis._update_ticks (_interval_contains_close).
"""

import json
import re
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
import matplotlib.ticker as mticker  # noqa: E402
import matplotlib.transforms as mtransforms  # noqa: E402
import numpy as np  # noqa: E402

OUT_H, OUT_JSON = sys.argv[1], sys.argv[2]
SUP = str.maketrans("0123456789-", "⁰¹²³⁴⁵⁶⁷⁸⁹⁻")


def visible(axis, locs):
    lo, hi = axis.get_view_interval()
    tr = axis.get_transform()
    interval_t = tr.transform([lo, hi])
    out = []
    for loc in locs:
        loc_t = tr.transform([loc])[0]
        if np.isfinite(loc_t) and mtransforms._interval_contains_close(interval_t, loc_t):
            out.append(float(loc))
    return out


def unicode_label(text):
    m = re.fullmatch(r"\$\\mathdefault\{(.*)\}\$", text)
    assert m, text
    body = m.group(1)
    body = body.replace("\\times", "×")
    body = re.sub(r"\^\{(-?\d+)\}", lambda g: g.group(1).translate(SUP), body)
    assert "\\" not in body and "{" not in body, text
    return body


def linear_case(name, xlim, ndivs="auto", majors=None, fixed_minors=None):
    fig, ax = plt.subplots()
    ax.set_xlim(*xlim)
    if majors is not None:
        ax.xaxis.set_major_locator(mticker.FixedLocator(majors))
    if fixed_minors is not None:
        ax.xaxis.set_minor_locator(mticker.FixedLocator(fixed_minors))
    else:
        ax.xaxis.set_minor_locator(mticker.AutoMinorLocator(None if ndivs == "auto" else ndivs))
    major_all = [float(v) for v in ax.xaxis.get_majorticklocs()]
    minors = sorted(visible(ax.xaxis, ax.xaxis.get_minorticklocs()))
    plt.close(fig)
    return {"name": name, "xlim": list(xlim), "ndivs": 0 if ndivs == "auto" else ndivs,
            "majors": major_all, "fixed_minors": fixed_minors, "minors": minors}


def symlog_case(name, xlim, linthresh=2.0, linscale=1.0, base=10.0, subs=None):
    fig, ax = plt.subplots()
    ax.set_xscale("symlog", linthresh=linthresh, linscale=linscale, base=base, subs=subs)
    ax.set_xlim(*xlim)
    majors_raw = ax.xaxis.get_majorticklocs()
    majors = visible(ax.xaxis, majors_raw)
    fmt = ax.xaxis.get_major_formatter()
    labels_all = fmt.format_ticks(list(majors_raw))
    label_of = {float(v): lab for v, lab in zip(majors_raw, labels_all)}
    labels = [unicode_label(label_of[v]) for v in majors]
    minors = sorted(visible(ax.xaxis, ax.xaxis.get_minorticklocs()))
    plt.close(fig)
    return {"name": name, "xlim": list(xlim), "linthresh": linthresh, "linscale": linscale,
            "base": base, "subs": [] if subs is None else [float(s) for s in subs],
            "majors": majors, "labels": labels, "minors": minors}


S29 = list(np.arange(2, 10))
linear = [
    linear_case("auto_0_10", (0, 10)),
    linear_case("auto_edges", (-0.37, 7.9)),
    linear_case("auto_step_0p2", (0.13, 1.07)),
    linear_case("auto_inverted", (10, 0)),
    linear_case("auto_step_10", (-3.3, 47)),
    linear_case("auto_step_0p5", (0, 2.5)),
    linear_case("fixed_step_2p5", (-1, 11), majors=[0, 2.5, 5, 7.5, 10]),
    linear_case("n2", (0, 10), ndivs=2),
    linear_case("n3", (0, 10), ndivs=3),
    linear_case("n10", (0.5, 9.5), ndivs=10),
    linear_case("nonuniform_majors", (-0.5, 8), majors=[0, 1, 3, 7]),
    linear_case("large_offset", (1e6, 1e6 + 5)),
    linear_case("tiny", (0, 0.003)),
    linear_case("negative", (-250, -30)),
    linear_case("single_major", (0, 10), majors=[5]),
    linear_case("pan_past_majors", (12, 20), majors=[0, 2, 4, 6, 8, 10]),
    linear_case("zoom_partial", (3.3, 4.1), majors=[0, 2, 4, 6, 8, 10]),
    linear_case("step_3", (0, 12), majors=[0, 3, 6, 9, 12]),
    linear_case("fixed_minors", (0, 10), majors=[0, 2, 4, 6, 8, 10],
                fixed_minors=[0.5, 1.5, 2.0, 3.25, 9.999999, 11.0, -1.0]),
]
symlog = [
    symlog_case("demo0_default", (-50, 50)),
    symlog_case("lt1_subs29", (-60, 60), linthresh=1, subs=S29),
    symlog_case("lt5_subs29", (-60, 60), linthresh=5, subs=S29),
    symlog_case("lt1_ls0p1_subs29", (-60, 60), linthresh=1, linscale=0.1, subs=S29),
    symlog_case("ls0p05_subs29", (-60, 60), linscale=0.05, subs=S29),
    symlog_case("linear_only", (-1.5, 1.5), subs=S29),
    symlog_case("linear_only_asym", (-0.5, 1.25)),
    symlog_case("inverted", (60, -60), linthresh=1, subs=S29),
    symlog_case("partial", (-30, 700), linthresh=1, subs=S29),
    symlog_case("zero_edge", (0, 1000), linthresh=1, subs=S29),
    symlog_case("negative_only", (-1000, -3), linthresh=1, subs=S29),
    symlog_case("base2", (-40, 40), linthresh=1, base=2, subs=[1.5]),
    symlog_case("positive", (5, 5000), linthresh=1, subs=S29),
    symlog_case("wide_stride", (-1e8, 1e8), linthresh=1, subs=S29),
    symlog_case("subs_with_one", (-200, 200), linthresh=1, subs=[1, 2, 5]),
    symlog_case("small_linthresh", (-1.05, 1.05), linthresh=0.015),
]

json.dump({"matplotlib": matplotlib.__version__, "linear": linear, "symlog": symlog},
          open(OUT_JSON, "w"), indent=1)


def arr(values):
    return "{" + ", ".join(repr(float(v)) for v in values) + "}" if values else "{0}"


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


lines = [
    "/*",
    " * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.",
    " * Licensed under the MIT license. See LICENSE file in the project root for details.",
    " * SPDX-License-Identifier: MIT",
    " */",
    "",
    f"/* Generated from Matplotlib {matplotlib.__version__} by tools/gen_axis_minor_cases.py:",
    " * visible minor ticks of AutoMinorLocator, FixedLocator and SymmetricalLogLocator, and",
    " * visible symlog majors with their LogFormatterSciNotation labels in Unicode.",
    " * Do not edit by hand. */",
    "",
    "#pragma once",
    "",
    "#include <stdint.h>",
    "",
    "typedef struct",
    "{",
    "    const char* name;",
    "    double xlim[2];",
    "    uint32_t ndivs;",
    "    uint32_t major_count;",
    "    double majors[64];",
    "    int32_t fixed_count; /* -1: AutoMinorLocator */",
    "    double fixed[16];",
    "    uint32_t minor_count;",
    "    double minors[128];",
    "} AxmLinearCase;",
    "",
    "typedef struct",
    "{",
    "    const char* name;",
    "    double xlim[2];",
    "    double linthresh, linscale, base;",
    "    uint32_t sub_count;",
    "    double subs[16];",
    "    uint32_t major_count;",
    "    double majors[64];",
    "    const char* labels[64];",
    "    uint32_t minor_count;",
    "    double minors[128];",
    "} AxmSymlogCase;",
    "",
    "static const AxmLinearCase AXM_LINEAR_CASES[] = {",
]
for c in linear:
    fixed = c["fixed_minors"]
    lines.append(
        f"    {{{cstr(c['name'])}, {arr(c['xlim'])}, {c['ndivs']}, {len(c['majors'])}, "
        f"{arr(c['majors'])}, {-1 if fixed is None else len(fixed)}, {arr(fixed or [])}, "
        f"{len(c['minors'])}, {arr(c['minors'])}}},")
lines += ["};", "", "static const AxmSymlogCase AXM_SYMLOG_CASES[] = {"]
for c in symlog:
    labels = "{" + ", ".join(cstr(s) for s in c["labels"]) + "}"
    lines.append(
        f"    {{{cstr(c['name'])}, {arr(c['xlim'])}, {c['linthresh']!r}, {c['linscale']!r}, "
        f"{float(c['base'])!r}, {len(c['subs'])}, {arr(c['subs'])}, {len(c['majors'])}, "
        f"{arr(c['majors'])}, {labels}, {len(c['minors'])}, {arr(c['minors'])}}},")
lines += ["};", ""]
open(OUT_H, "w").write("\n".join(lines))
print(f"{len(linear)} linear, {len(symlog)} symlog cases from Matplotlib {matplotlib.__version__}")
