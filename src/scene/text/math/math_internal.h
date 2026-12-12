/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Native formula engine internals (Matplotlib mathtext subset, PLAN-MATH-SCOPE-1 V1)          */
/*************************************************************************************************/

/*
 * Pipeline: UTF-8 string -> parser (math list AST, no fonts) -> box builder (TeX box model ported
 * from Matplotlib 3.11.2 `_mathtext.py`, fonts through DvzMathFontSet) -> shipper -> glyph run
 * (glyph ids in role faces, em positions, rules, extent). Everything here is internal: there is
 * no public glyph-run API.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "glyph_run.h"

#ifdef __cplusplus
extern "C" {
#endif



/*************************************************************************************************/
/*  Limits                                                                                       */
/*************************************************************************************************/

#define DVZ_MATH_MAX_INPUT_BYTES    1024u
#define DVZ_MATH_MAX_DEPTH          16u
#define DVZ_MATH_MAX_NODES          512u
#define DVZ_MATH_MAX_GLYPHS         1024u
#define DVZ_MATH_MAX_RULES          256u
#define DVZ_MATH_MAX_ASSEMBLY_PARTS 64u
#define DVZ_MATH_MAX_HSPACE_QUADS   64.0
#define DVZ_MATH_MAX_BOXES          4096u
#define DVZ_MATH_MAX_RULE_EM        64.0 // explicit \genfrac rule, like \hspace's 64 quads



/*************************************************************************************************/
/*  Refusal codes                                                                                */
/*************************************************************************************************/

typedef enum
{
    DVZ_MATH_OK = 0,
    DVZ_MATH_LIMIT_LENGTH,
    DVZ_MATH_LIMIT_DEPTH,
    DVZ_MATH_LIMIT_NODES,
    DVZ_MATH_LIMIT_GLYPHS,
    DVZ_MATH_LIMIT_ASSEMBLY,
    DVZ_MATH_LIMIT_SPACE,
    DVZ_MATH_SYNTAX_UTF8,
    DVZ_MATH_SYNTAX_NUL,
    DVZ_MATH_SYNTAX_UNCLOSED_MATH,
    DVZ_MATH_SYNTAX_UNCLOSED_GROUP,
    DVZ_MATH_SYNTAX_UNEXPECTED_CLOSE,
    DVZ_MATH_SYNTAX_MISSING_ARGUMENT,
    DVZ_MATH_SYNTAX_EXPECTED_DELIMITER,
    DVZ_MATH_SYNTAX_MISSING_RIGHT,
    DVZ_MATH_SYNTAX_RIGHT_WITHOUT_LEFT,
    DVZ_MATH_SYNTAX_MIDDLE_OUTSIDE,
    DVZ_MATH_SYNTAX_DOUBLE_SUBSCRIPT,
    DVZ_MATH_SYNTAX_DOUBLE_SUPERSCRIPT,
    DVZ_MATH_SYNTAX_UNEXPECTED_CHARACTER,
    DVZ_MATH_SYNTAX_BAD_NUMBER,
    DVZ_MATH_UNSUPPORTED,
    DVZ_MATH_UNKNOWN_COMMAND,
    DVZ_MATH_MISSING_GLYPH,
    DVZ_MATH_INTERNAL,
    DVZ_MATH_ATLAS_SLOT_FULL,
    DVZ_MATH_CODE_COUNT,
} DvzMathCode;

/* Stable machine code string, e.g. "text.mathtext.limit.depth". */
const char* _math_code_name(DvzMathCode code);

typedef struct DvzMathError DvzMathError;
struct DvzMathError
{
    DvzMathCode code;
    uint32_t byte_offset;
    char construct[32];
    char message[128];
};



/*************************************************************************************************/
/*  Generated table entry types                                                                  */
/*************************************************************************************************/

typedef struct
{
    const char* name;
    uint32_t codepoint;
} DvzMathSymbolEntry;

typedef struct
{
    const char* name;
    float width;
} DvzMathSpaceEntry;

typedef struct
{
    const char* font;
    const char* font_class;
    uint32_t lo;
    uint32_t hi;
    const char* target_font;
    uint32_t target_start;
} DvzMathVirtualRange;



/*************************************************************************************************/
/*  Fonts (Matplotlib font names)                                                                */
/*************************************************************************************************/

typedef enum
{
    DVZ_MATH_FONT_RM = 0,
    DVZ_MATH_FONT_IT,
    DVZ_MATH_FONT_BF,
    DVZ_MATH_FONT_BFIT,
    DVZ_MATH_FONT_TT,
    DVZ_MATH_FONT_SF,
    DVZ_MATH_FONT_CAL,
    DVZ_MATH_FONT_DEFAULT,
    DVZ_MATH_FONT_REGULAR,
    DVZ_MATH_FONT_NORMAL,
    DVZ_MATH_FONT_BB,
    DVZ_MATH_FONT_FRAK,
    DVZ_MATH_FONT_SCR,
    DVZ_MATH_FONT_COUNT,
} DvzMathFont;

bool _math_font_from_name(const char* name, size_t len, DvzMathFont* out);



/*************************************************************************************************/
/*  Symbol tables                                                                                */
/*************************************************************************************************/

typedef enum
{
    DVZ_MATH_CLASS_BINARY = 0x0001u,
    DVZ_MATH_CLASS_RELATION = 0x0002u,
    DVZ_MATH_CLASS_ARROW = 0x0004u,
    DVZ_MATH_CLASS_PUNCT = 0x0008u,
    DVZ_MATH_CLASS_OVERUNDER = 0x0010u,
    DVZ_MATH_CLASS_DROPSUB = 0x0020u,
    DVZ_MATH_CLASS_LEFT_DELIM = 0x0040u,
    DVZ_MATH_CLASS_RIGHT_DELIM = 0x0080u,
    DVZ_MATH_CLASS_AMBI_DELIM = 0x0100u,
    DVZ_MATH_CLASS_SLANTED_SYM = 0x0200u,
} DvzMathClassFlag;

/* Look up a tex2uni name (no backslash). */
bool _math_symbol_lookup(const char* name, size_t len, uint32_t* out_codepoint);

/* Symbol table enumeration (tests and coverage tools). */
uint32_t _math_symbol_count(void);
const char* _math_symbol_name(uint32_t index, uint32_t* out_codepoint);

/* Class flags of a Matplotlib symbol token ("\\pm", "+", or the UTF-8 of U+2212). */
uint32_t _math_symbol_class(const char* token, size_t len);

bool _math_is_function_name(const char* name, size_t len);
bool _math_is_overunder_function(const char* name, size_t len);
bool _math_accent_lookup(const char* name, size_t len, uint32_t* out_codepoint);
bool _math_is_wide_accent(const char* name, size_t len);
bool _math_space_lookup(const char* token, size_t len, float* out_quads);
bool _math_is_delimiter(const char* token, size_t len);
bool _math_is_small_greek(const char* name, size_t len);

/* Matplotlib StixFonts virtual font mapping for bb, frak, scr, cal, sf, tt. */
bool _math_virtual_map(
    DvzMathFont font, DvzMathFont font_class, uint32_t codepoint, uint32_t* out_codepoint,
    DvzMathFont* out_font);

/* Delimiter token to codepoint, with the sized-alternatives fixes of Matplotlib. */
bool _math_delimiter_codepoint(const char* token, size_t len, uint32_t* out_codepoint);



/*************************************************************************************************/
/*  Math list (AST)                                                                              */
/*************************************************************************************************/

typedef enum
{
    DVZ_MATH_NODE_NONE = 0,
    DVZ_MATH_NODE_ROOT,        // children: TEXT and MATH segments
    DVZ_MATH_NODE_TEXT,        // plain text segment (src, len), `\$` unescaped at layout
    DVZ_MATH_NODE_MATH,        // children: tokens
    DVZ_MATH_NODE_GROUP,       // `{...}` or `\mathxx{...}`; font in `font` (or -1)
    DVZ_MATH_NODE_SYMBOL,      // codepoint, cls, token src/len
    DVZ_MATH_NODE_SPACE,       // value (quads)
    DVZ_MATH_NODE_FONT,        // font switch for the rest of the group
    DVZ_MATH_NODE_FUNCTION,    // name src/len; flags overunder
    DVZ_MATH_NODE_OPERATORNAME, // children: simple tokens
    DVZ_MATH_NODE_SUBSUPER,    // a = nucleus (or none), b = sub, c = super; count = primes
    DVZ_MATH_NODE_GENFRAC,     // a = num, b = den; ldelim/rdelim; value = rule (<0 default)
    DVZ_MATH_NODE_SQRT,        // a = root (or none), b = body
    DVZ_MATH_NODE_OVERLINE,    // a = body
    DVZ_MATH_NODE_UNDERLINE,   // a = body
    DVZ_MATH_NODE_ACCENT,      // a = placeable; codepoint = accent glyph; flags mathring
    DVZ_MATH_NODE_TEXTCMD,     // \text{...}: src/len raw text
    DVZ_MATH_NODE_AUTODELIM,   // children (with MIDDLE markers); ldelim/rdelim
    DVZ_MATH_NODE_MIDDLE,      // \middle d: ldelim
    DVZ_MATH_NODE_PHANTOM,     // a = group
    DVZ_MATH_NODE_LLAP,        // a = group
    DVZ_MATH_NODE_RLAP,        // a = group
    DVZ_MATH_NODE_OVERSET,     // a = annotation, b = body
    DVZ_MATH_NODE_UNDERSET,    // a = annotation, b = body
    DVZ_MATH_NODE_BOLDSYMBOL,  // children: simple tokens
    DVZ_MATH_NODE_KIND_COUNT,
} DvzMathNodeKind;

#define DVZ_MATH_NIL 0xFFFFu

typedef struct DvzMathNode DvzMathNode;
struct DvzMathNode
{
    uint16_t kind;
    uint16_t first;  // first child (lists)
    uint16_t next;   // next sibling
    uint16_t a, b, c;
    uint32_t src;    // byte offset in the full string
    uint32_t len;    // byte length of the token or raw text
    uint32_t codepoint;
    uint32_t cls;    // DvzMathClassFlag for symbols; overunder for functions
    int32_t font;    // DvzMathFont or -1
    uint32_t count;  // apostrophes
    uint32_t ldelim; // delimiter codepoint, 0 for none ('.')
    uint32_t rdelim;
    int32_t style;   // genfrac style 0..3
    double value;    // space width (quads), rule thickness (<0 default), etc.
    uint32_t math_src; // byte offset of the enclosing math segment start (inside `$`)
};

typedef struct DvzMathList DvzMathList;
struct DvzMathList
{
    const char* string;
    uint32_t length;
    uint32_t node_count;
    uint16_t root;
    bool has_math;
    bool px_rule; // an explicit nonzero \genfrac rule (output pixels): layout depends on size
    DvzMathNode nodes[DVZ_MATH_MAX_NODES];
};

/* Parse `length` bytes of `string`. Returns false and fills `err` on refusal. No font access. */
bool _math_parse(const char* string, uint32_t length, DvzMathList* out, DvzMathError* err);

/* Whether a string has at least one unescaped `$` (W1: no `$` means all plain text). */
bool _math_string_has_math(const char* string, uint32_t length);



/*************************************************************************************************/
/*  Fonts used by the box builder                                                                */
/*************************************************************************************************/

typedef struct DvzMathFace DvzMathFace;
struct DvzMathFace
{
    const uint8_t* bytes;
    uint64_t size;
    void* impl;          // opaque stb font info, owned
    float units_per_em;
    float ascent;        // hhea, in em
    float descent;       // hhea, positive below the baseline, in em
    uint64_t digest;     // FNV-1a 64 of the font bytes
    uint32_t math_table; // byte offset of the MATH table (0 when absent)
    uint32_t math_length;
    uint32_t cmap14;     // byte offset of the format-14 cmap subtable (0 when absent)
    uint32_t cmap14_length;
    uint32_t num_glyphs; // maxp glyph count; ids read from font tables are checked against it
};

bool _math_face_init(DvzMathFace* face, const void* bytes, uint64_t size);

/* Number of _math_face_init() calls since start-up (every formula font open goes through it). */
uint64_t _math_face_init_count(void);
void _math_face_release(DvzMathFace* face);
uint32_t _math_face_glyph_index(const DvzMathFace* face, uint32_t codepoint);
/* Advance and outline box (xmin, ymin, xmax, ymax), in em, y up. */
bool _math_face_glyph_metrics(
    const DvzMathFace* face, uint32_t glyph_id, float* out_advance, float out_box[4]);
float _math_face_kern(const DvzMathFace* face, uint32_t glyph1, uint32_t glyph2);
/* Variation sequence lookup (cmap format 14, non-default UVS only). */
uint32_t _math_face_variant_index(const DvzMathFace* face, uint32_t codepoint, uint32_t selector);
/* Raster one glyph as single-channel SDF. Caller frees with _math_face_free_bitmap(). */
uint8_t* _math_face_glyph_sdf(
    const DvzMathFace* face, uint32_t glyph_id, float em_px, int padding, uint8_t onedge,
    float dist_scale, int* out_w, int* out_h, int* out_xoff, int* out_yoff);
void _math_face_free_bitmap(uint8_t* bitmap);
uint64_t _math_fnv1a(const void* bytes, uint64_t size, uint64_t seed);

/* MATH table (bounds checked). */
typedef struct DvzMathVariant DvzMathVariant;
struct DvzMathVariant
{
    uint32_t glyph_id;
    float advance; // in em, along the stretch direction
};

typedef struct DvzMathAssemblyPart DvzMathAssemblyPart;
struct DvzMathAssemblyPart
{
    uint32_t glyph_id;
    float start_connector; // em
    float end_connector;   // em
    float full_advance;    // em
    bool extender;
};

bool _math_table_constant(const DvzMathFace* face, uint32_t index, float* out_em);
uint32_t _math_table_vertical_variants(
    const DvzMathFace* face, uint32_t glyph_id, DvzMathVariant* out, uint32_t capacity);
uint32_t _math_table_vertical_assembly(
    const DvzMathFace* face, uint32_t glyph_id, DvzMathAssemblyPart* out, uint32_t capacity,
    float* out_italic, bool* out_truncated);
float _math_table_min_connector_overlap(const DvzMathFace* face);
bool _math_table_top_accent(const DvzMathFace* face, uint32_t glyph_id, float* out_em);

/* MathConstants record indices (OpenType MATH, in table order). */
#define DVZ_MATH_CONST_SCRIPT_PERCENT_SCALE_DOWN 0u
#define DVZ_MATH_CONST_AXIS_HEIGHT              5u
#define DVZ_MATH_CONST_ACCENT_BASE_HEIGHT       6u
#define DVZ_MATH_CONST_STACK_TOP_SHIFT_UP       22u
#define DVZ_MATH_CONST_STACK_BOTTOM_SHIFT_DOWN  24u
#define DVZ_MATH_CONST_STACK_GAP_MIN            26u
#define DVZ_MATH_CONST_FRACTION_RULE_THICKNESS  38u
#define DVZ_MATH_CONST_COUNT                    56u

/* Locate the MATH table and the format-14 cmap subtable (fills face offsets). */
void _math_table_locate(DvzMathFace* face);

/* Role faces of one formula. */
typedef enum
{
    DVZ_MATH_FACE_REGULAR = 0,
    DVZ_MATH_FACE_ITALIC = 1,
    DVZ_MATH_FACE_BOLD = 2,
    DVZ_MATH_FACE_BOLD_ITALIC = 3,
    DVZ_MATH_FACE_MONO = 4,
    DVZ_MATH_FACE_MATH = 5,
    DVZ_MATH_FACE_COUNT = 6,
} DvzMathFaceSlot;

typedef struct DvzMathFontSet DvzMathFontSet;
struct DvzMathFontSet
{
    const DvzMathFace* faces[DVZ_MATH_FACE_COUNT];
    uint64_t digest; // combined digest of the faces
};



/*************************************************************************************************/
/*  Layout                                                                                       */
/*************************************************************************************************/

typedef struct DvzMathLayoutStats DvzMathLayoutStats;
struct DvzMathLayoutStats
{
    uint32_t missing_glyphs;   // glyphs drawn as the dummy symbol (Matplotlib's U+00A4)
    uint32_t assemblies;       // delimiters drawn as MATH assemblies
    uint32_t scaled_variants;  // delimiters drawn as a scaled size variant
    uint32_t box_count;
};

/*
 * Lay out a parsed math list into a glyph run (em units). `px_per_em` is the drawn size in output
 * (physical) pixels per em: only an explicit \genfrac rule thickness, given in output pixels as in
 * Matplotlib, depends on it (`list->px_rule`, copied to `out->px_sensitive`).
 */
bool _math_layout(
    const DvzMathList* list, const DvzMathFontSet* fonts, double px_per_em, DvzGlyphRun* out,
    DvzMathLayoutStats* stats, DvzMathError* err);

/* Parse and lay out one string (see _math_layout). */
bool _math_layout_string(
    const char* string, uint32_t length, const DvzMathFontSet* fonts, double px_per_em,
    DvzGlyphRun* out, DvzMathLayoutStats* stats, DvzMathError* err);

void _math_error_set(
    DvzMathError* err, DvzMathCode code, uint32_t offset, const char* construct,
    const char* message);

#ifdef __cplusplus
}
#endif
