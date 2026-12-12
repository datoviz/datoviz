# Math Text

## Status

Normative for the native formula engine (mathtext markup v1). Approved scope: `PLAN-MATH-1` with its scope amendment, and F11 option A for layout parameter sources (`PLAN-MATH-F11-1`, revision `78f9b711cc20370d`, approved 2026-12-12). General text rules live in [TEXT.md](TEXT.md); this document covers only what markup adds.

## Purpose

Labels, titles, legend entries and text visuals can contain Matplotlib mathtext formulas such as `$\alpha^2 + \frac{1}{2}$`. The engine parses them, lays them out with a TeX box model ported from Matplotlib 3.11.2, and draws them as glyph quads and rule quads in the existing glyph visual. It adds no new visual family, pipeline or runtime path.

## Markup Selection

| Rule | Behavior |
| --- | --- |
| Default | `dvz_text_style()` sets `markup = DVZ_TEXT_MARKUP_PLAIN`; strings draw as written |
| Opt in | `DVZ_TEXT_MARKUP_MATHTEXT` on `DvzTextStyle.markup`, or the guide setters `dvz_axis_set_label_markup`, `dvz_legend_set_title_markup`, `dvz_legend_set_entry_markup`, `dvz_colorbar_set_title_markup`; panel titles take it from their text style |
| Segments | Only `$…$` segments are formulas; text outside them is plain, `\$` is a literal dollar, and a string with no `$` is all plain text |
| Old callers | A `DvzTextStyle` whose `struct_size` is `DVZ_TEXT_STYLE_SIZE_V0` (40 bytes on 64-bit, 32 on wasm32) is read up to `markup` and drawn as plain text, whatever its trailing bytes hold |
| Reserved | `reserved0` must be zero; a nonzero value is an invalid style |
| Plain only | Tick labels and 3D axis labels stay plain; there is no 3D axis markup setter |

## Supported Constructs

Version 1 supports the approved scope: scripts and primes; `\frac`, `\dfrac`, `\sqrt`, `\sqrt[n]`; `\binom`, `\genfrac`, `\overset`, `\underset`; the Matplotlib `tex2uni` symbols and escapes; font groups and group switches, including `\mathbb`, `\mathfrak`, `\mathscr`, `\boldsymbol`; accents, `\overline`, `\underline`; `\left`/`\middle`/`\right` with Matplotlib's 37 delimiters; big operators with limits above and below or at the side; the 32 named functions and `\operatorname`; the spacing commands and `\hspace`; `\text`, `\phantom`, `\llap`, `\rlap`.

Refused, with a stable construct name: environments (`matrix`, `cases` and any `\begin…\end`), multiline input, `\substack`, wide accents (`\widehat` and related), and commands Matplotlib itself refuses (`unknown_command`), such as `\displaystyle`, `\limits` and `\tfrac`.

## Layout Parameter Sources

| Layout input | Source |
| --- | --- |
| Script shifts and drops, fraction numerator and denominator shifts, script space, delta corrections, script shrink factor 0.7 | Matplotlib 3.11.2 DejaVu Sans constants as ratios of the x-height, applied to the x-height measured from the role face |
| Fraction and radical rule thickness | 0.75/12 em by default; an explicit `\genfrac` thickness is in output pixels, as in Matplotlib |
| Stretchy delimiters, radicals, big operators | Noto Sans Math MATH size variants, then a MATH glyph assembly with the table's minimum connector overlap |
| Kerning | kern or GPOS pairs of the glyph's own face, between adjacent glyphs of the same face, size and font class |
| MATH placement constants (`SuperscriptShiftUp`, `AxisHeight`, and so on) | not used |

Letters and digits use the label's role face and its italic; other symbols, accents and stretchy pieces come from Noto Sans Math. The role face's x-height scales the placement constants. This does not guarantee identical Matplotlib output: text-style fraction placement and symbol glyphs can differ even with DejaVu Sans.

## Check, Measure And Refusal

| Function | Contract |
| --- | --- |
| `dvz_text_markup_check` | Parse only, GPU-free and font-free. Fills `DvzTextMarkupCheck` with `status`, a stable `code`, the refused `construct` and its `byte_offset` |
| `dvz_text_measure` | Logical-pixel `DvzTextExtent`: ink width, ascent and descent, plus the line box used for layout. A formula's line box is at least the plain-text line box of the same style |
| `dvz_text_measure_check` | Same as measure, and reports measure-time refusals (missing glyph, glyph, rule, assembly or space limits) in the same structured form |

Codes are `text.mathtext.syntax.*`, `text.mathtext.unsupported[.unknown_command]`, `text.mathtext.missing_glyph` and `text.mathtext.limit.{length,depth,nodes,glyphs,assembly,space}`. Input is limited to 1024 bytes, nesting depth 16, 512 nodes, 1024 glyphs, 256 rules, 64 assembly parts, 64 quads of `\hspace` and a 64 em `\genfrac` rule at the drawn size. A refused formula draws nothing and is logged once per text version; it never falls back to drawing raw TeX. Callers that need the reason call check or measure first.

## Layout Integration

Guides reserve space from the measured formula line box: axis labels, legend rows, colorbar titles and panel titles grow to fit a taller formula and keep their existing gaps, alignment, aligned-grid bands and polar clearances. DATA-anchored formulas follow the text's placement domains like plain text.

## Rendering

Glyphs come from a glyph-id atlas slot (MTSDF when MSDF is requested). Fraction bars and radical overbars are rule quads drawn by an analytic rule branch in the shared glyph shader, in GLSL and WGSL together. Plain-text glyph layout is unchanged, but the rule branch changes the shared shader bytes.

## Bindings And Browser Boundary

- `DvzTextStyle` grew once, to 48 bytes on 64-bit (40 on wasm32), with `markup` and `reserved0`. The scene-call schema encodes both fields; its digest changed, so packets with the old digest are refused. Calls, groups and structs are unchanged (43, 2, 20).
- The WASM module exports direct wrappers for check, measure and the text visual markup. They are not scene-call routes, and the browser does not advertise mathtext as a capability.
- A host detects support with three checks: `dvz_text_markup_check` exists, `dvz_text_style().struct_size` is at least 48 (40 on wasm32), and the check accepts a known formula.

## Non-Goals

No LaTeX or usetex, no environments or multiline layout, no public glyph-run API and no `text.glyph_run.v1` capability.
