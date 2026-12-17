/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT AND matplotlib-2.0
 */

/*************************************************************************************************/
/*  Formula engine lexer and parser                                                              */
/*************************************************************************************************/

/*
 * Recursive-descent port of the Matplotlib 3.11.2 mathtext grammar (`Parser.__init__` in
 * `_mathtext.py`), restricted to the approved V1 scope. It builds a math list (AST) and knows no
 * fonts. Every refusal carries a stable machine code, a construct name and a byte offset. The
 * grammar structure follows Matplotlib, Copyright (c) 2012- Matplotlib Development Team,
 * Matplotlib License (PSF-based); see licenses/MATPLOTLIB-LICENSE.txt.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "math_internal.h"



/*************************************************************************************************/
/*  Codes                                                                                        */
/*************************************************************************************************/

static const char* const DVZ_MATH_CODE_NAMES[DVZ_MATH_CODE_COUNT] = {
    "ok",
    "text.mathtext.limit.length",
    "text.mathtext.limit.depth",
    "text.mathtext.limit.nodes",
    "text.mathtext.limit.glyphs",
    "text.mathtext.limit.assembly",
    "text.mathtext.limit.space",
    "text.mathtext.syntax.utf8",
    "text.mathtext.syntax.nul",
    "text.mathtext.syntax.unclosed_math",
    "text.mathtext.syntax.unclosed_group",
    "text.mathtext.syntax.unexpected_close",
    "text.mathtext.syntax.missing_argument",
    "text.mathtext.syntax.expected_delimiter",
    "text.mathtext.syntax.missing_right",
    "text.mathtext.syntax.right_without_left",
    "text.mathtext.syntax.middle_outside",
    "text.mathtext.syntax.double_subscript",
    "text.mathtext.syntax.double_superscript",
    "text.mathtext.syntax.unexpected_character",
    "text.mathtext.syntax.bad_number",
    "text.mathtext.unsupported",
    "text.mathtext.unsupported.unknown_command",
    "text.mathtext.missing_glyph",
    "text.mathtext.internal",
    "text.atlas.glyph_slot_full",
};



const char* _math_code_name(DvzMathCode code)
{
    if ((uint32_t)code >= (uint32_t)DVZ_MATH_CODE_COUNT)
        return "text.mathtext.internal";
    return DVZ_MATH_CODE_NAMES[code];
}



void _math_error_set(
    DvzMathError* err, DvzMathCode code, uint32_t offset, const char* construct,
    const char* message)
{
    if (err == NULL || err->code != DVZ_MATH_OK)
        return;
    err->code = code;
    err->byte_offset = offset;
    snprintf(err->construct, sizeof(err->construct), "%s", construct != NULL ? construct : "");
    snprintf(err->message, sizeof(err->message), "%s", message != NULL ? message : "");
}



/*************************************************************************************************/
/*  UTF-8                                                                                        */
/*************************************************************************************************/

/* Strict UTF-8 decoding (no overlongs, no surrogates, max U+10FFFF). Returns bytes consumed. */
static uint32_t _utf8_decode(const char* s, uint32_t len, uint32_t i, uint32_t* out)
{
    const unsigned char* u = (const unsigned char*)s;
    if (i >= len)
        return 0;
    unsigned char c = u[i];
    if (c < 0x80)
    {
        *out = c;
        return 1;
    }
    uint32_t n = 0;
    uint32_t cp = 0;
    uint32_t min = 0;
    if ((c & 0xE0) == 0xC0)
    {
        n = 2;
        cp = c & 0x1Fu;
        min = 0x80;
    }
    else if ((c & 0xF0) == 0xE0)
    {
        n = 3;
        cp = c & 0x0Fu;
        min = 0x800;
    }
    else if ((c & 0xF8) == 0xF0)
    {
        n = 4;
        cp = c & 0x07u;
        min = 0x10000;
    }
    else
        return 0;
    if (i + n > len)
        return 0;
    for (uint32_t k = 1; k < n; k++)
    {
        unsigned char cc = u[i + k];
        if ((cc & 0xC0) != 0x80)
            return 0;
        cp = (cp << 6) | (cc & 0x3Fu);
    }
    if (cp < min || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu))
        return 0;
    *out = cp;
    return n;
}



/*************************************************************************************************/
/*  Parser state                                                                                 */
/*************************************************************************************************/

typedef struct
{
    const char* s;
    uint32_t len;  // full string length
    uint32_t pos;
    uint32_t end;  // end of the current math segment
    uint32_t math_src;
    uint32_t depth;
    DvzMathList* list;
    DvzMathError* err;
} P;

static bool _failed(const P* p) { return p->err->code != DVZ_MATH_OK; }

static void _fail(P* p, DvzMathCode code, uint32_t offset, const char* construct, const char* msg)
{
    _math_error_set(p->err, code, offset, construct, msg);
}

static uint16_t _node(P* p, DvzMathNodeKind kind, uint32_t src)
{
    if (_failed(p))
        return DVZ_MATH_NIL;
    if (p->list->node_count >= DVZ_MATH_MAX_NODES)
    {
        _fail(p, DVZ_MATH_LIMIT_NODES, src, "nodes", "formula has more than 512 math list nodes");
        return DVZ_MATH_NIL;
    }
    uint16_t idx = (uint16_t)p->list->node_count++;
    DvzMathNode* n = &p->list->nodes[idx];
    memset(n, 0, sizeof(*n));
    n->kind = (uint16_t)kind;
    n->first = n->next = n->a = n->b = n->c = DVZ_MATH_NIL;
    n->src = src;
    n->font = -1;
    n->value = -1.0;
    n->math_src = p->math_src;
    return idx;
}

static DvzMathNode* _n(P* p, uint16_t idx) { return &p->list->nodes[idx]; }

static void _append(P* p, uint16_t parent, uint16_t* last, uint16_t child)
{
    if (child == DVZ_MATH_NIL)
        return;
    if (*last == DVZ_MATH_NIL)
        _n(p, parent)->first = child;
    else
        _n(p, *last)->next = child;
    // A returned node may already head a sibling chain (never in practice); cut it.
    *last = child;
    while (_n(p, *last)->next != DVZ_MATH_NIL)
        *last = _n(p, *last)->next;
}

static bool _enter_group(P* p, uint32_t src)
{
    if (++p->depth > DVZ_MATH_MAX_DEPTH)
    {
        _fail(p, DVZ_MATH_LIMIT_DEPTH, src, "depth", "formula nests deeper than 16 levels");
        return false;
    }
    return true;
}

static void _leave_group(P* p) { p->depth--; }

static void _skip_ws(P* p)
{
    while (p->pos < p->end &&
           (p->s[p->pos] == ' ' || p->s[p->pos] == '\t' || p->s[p->pos] == '\r'))
        p->pos++;
}

static char _peek(P* p)
{
    _skip_ws(p);
    return p->pos < p->end ? p->s[p->pos] : '\0';
}

static bool _is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

/* Read a control sequence at p->pos (which is '\\'). Returns name (without '\\') and length. */
static void _read_cs(P* p, uint32_t at, const char** name, uint32_t* len)
{
    uint32_t i = at + 1;
    if (i < p->end && _is_alpha(p->s[i]))
    {
        while (i < p->end && _is_alpha(p->s[i]))
            i++;
    }
    else if (i < p->end)
    {
        uint32_t cp = 0;
        uint32_t n = _utf8_decode(p->s, p->end, i, &cp);
        i += n > 0 ? n : 1;
    }
    *name = p->s + at + 1;
    *len = i - at - 1;
}

static bool _name_is(const char* name, uint32_t len, const char* lit)
{
    size_t l = strlen(lit);
    return l == len && memcmp(name, lit, l) == 0;
}



/*************************************************************************************************/
/*  Forward declarations                                                                         */
/*************************************************************************************************/

static uint16_t _parse_token(P* p);
static uint16_t _parse_placeable(P* p, bool required, const char* context);
static uint16_t _parse_simple(P* p);
static uint16_t _parse_auto_delim(P* p);



/*************************************************************************************************/
/*  Refusal classification                                                                       */
/*************************************************************************************************/

static void _refuse_command(P* p, uint32_t at, const char* name, uint32_t len)
{
    char construct[32] = {0};
    char msg[128] = {0};
    uint32_t n = len < sizeof(construct) - 1 ? len : (uint32_t)sizeof(construct) - 1;
    memcpy(construct, name, n);
    if (_name_is(name, len, "begin"))
    {
        // Environment: refuse with the environment name (matrix, cases, array, aligned...).
        uint32_t i = at + 1 + len;
        while (i < p->end && p->s[i] == ' ')
            i++;
        if (i < p->end && p->s[i] == '{')
        {
            uint32_t j = i + 1;
            while (j < p->end && p->s[j] != '}' && j - i < sizeof(construct))
                j++;
            uint32_t m = j - i - 1;
            if (m > 0 && m < sizeof(construct))
            {
                memset(construct, 0, sizeof(construct));
                memcpy(construct, p->s + i + 1, m);
                // Starred environments share the plain name.
                if (construct[m - 1] == '*')
                    construct[m - 1] = '\0';
            }
        }
        snprintf(msg, sizeof(msg), "environments (\\begin{%s}) are not supported", construct);
        _fail(p, DVZ_MATH_UNSUPPORTED, at, construct, msg);
        return;
    }
    if (_name_is(name, len, "end"))
    {
        _fail(p, DVZ_MATH_UNSUPPORTED, at, "end", "environments are not supported");
        return;
    }
    if (_name_is(name, len, "newcommand") || _name_is(name, len, "renewcommand") ||
        _name_is(name, len, "def") || _name_is(name, len, "providecommand"))
    {
        _fail(p, DVZ_MATH_UNSUPPORTED, at, "newcommand", "user macros are not supported");
        return;
    }
    if (_name_is(name, len, "\\"))
    {
        _fail(p, DVZ_MATH_UNSUPPORTED, at, "multiline", "multi-line formulas are not supported");
        return;
    }
    if (_name_is(name, len, "substack"))
    {
        _fail(p, DVZ_MATH_UNSUPPORTED, at, "substack", "\\substack is deferred (N4)");
        return;
    }
    if (_math_is_wide_accent(name, len))
    {
        snprintf(msg, sizeof(msg), "\\%s is deferred (N5 wide accents)", construct);
        _fail(p, DVZ_MATH_UNSUPPORTED, at, construct, msg);
        return;
    }
    if (_name_is(name, len, "right"))
    {
        _fail(p, DVZ_MATH_SYNTAX_RIGHT_WITHOUT_LEFT, at, "right", "\\right without \\left");
        return;
    }
    if (_name_is(name, len, "middle"))
    {
        _fail(p, DVZ_MATH_SYNTAX_MIDDLE_OUTSIDE, at, "middle", "\\middle outside \\left...\\right");
        return;
    }
    snprintf(msg, sizeof(msg), "unknown command \\%s", construct);
    _fail(p, DVZ_MATH_UNKNOWN_COMMAND, at, "unknown_command", msg);
}



/*************************************************************************************************/
/*  Groups                                                                                       */
/*************************************************************************************************/

/* `{` tokens `}`; p->pos at '{'. `min_tokens` 1 for Matplotlib required groups. */
static uint16_t _parse_group_body(P* p, int32_t font, uint32_t min_tokens, const char* context)
{
    uint32_t open = p->pos;
    if (!_enter_group(p, open))
        return DVZ_MATH_NIL;
    p->pos++; // '{'
    uint16_t g = _node(p, DVZ_MATH_NODE_GROUP, open);
    if (g == DVZ_MATH_NIL)
        return DVZ_MATH_NIL;
    _n(p, g)->font = font;
    uint16_t last = DVZ_MATH_NIL;
    uint32_t count = 0;
    for (;;)
    {
        char c = _peek(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        if (c == '\0')
        {
            _fail(p, DVZ_MATH_SYNTAX_UNCLOSED_GROUP, p->end, "group", "expected '}'");
            return DVZ_MATH_NIL;
        }
        if (c == '}')
        {
            p->pos++;
            break;
        }
        uint16_t t = _parse_token(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _append(p, g, &last, t);
        count++;
    }
    if (count < min_tokens)
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "%s needs a non-empty group", context);
        _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, open, context, msg);
        return DVZ_MATH_NIL;
    }
    _n(p, g)->len = p->pos - open;
    _leave_group(p);
    return g;
}

static uint16_t _require_group(P* p, uint32_t min_tokens, const char* context)
{
    if (_peek(p) != '{')
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "expected \\%s{...}", context);
        _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, context, msg);
        return DVZ_MATH_NIL;
    }
    return _parse_group_body(p, -1, min_tokens, context);
}

/* `{` ZeroOrMore(simple) `}` for \operatorname and \boldsymbol. */
static uint16_t _parse_simple_list(P* p, DvzMathNodeKind kind, uint32_t at, const char* context)
{
    if (_peek(p) != '{')
    {
        char msg[128];
        snprintf(msg, sizeof(msg), "expected \\%s{...}", context);
        _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, context, msg);
        return DVZ_MATH_NIL;
    }
    if (!_enter_group(p, p->pos))
        return DVZ_MATH_NIL;
    p->pos++;
    uint16_t node = _node(p, kind, at);
    uint16_t last = DVZ_MATH_NIL;
    for (;;)
    {
        char c = _peek(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        if (c == '}')
        {
            p->pos++;
            break;
        }
        if (c == '\0')
        {
            _fail(p, DVZ_MATH_SYNTAX_UNCLOSED_GROUP, p->end, context, "expected '}'");
            return DVZ_MATH_NIL;
        }
        uint16_t t = _parse_simple(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        if (t == DVZ_MATH_NIL)
        {
            char msg[128];
            snprintf(msg, sizeof(msg), "unexpected content in \\%s{...}", context);
            _fail(p, DVZ_MATH_SYNTAX_UNEXPECTED_CHARACTER, p->pos, context, msg);
            return DVZ_MATH_NIL;
        }
        _append(p, node, &last, t);
    }
    _n(p, node)->len = p->pos - at;
    _leave_group(p);
    return node;
}

/* Float literal [-+]?([0-9]+\.?[0-9]*|\.[0-9]+) inside braces. */
static bool _parse_braced_float(P* p, const char* context, double* out)
{
    if (_peek(p) != '{')
    {
        _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, context, "expected {number}");
        return false;
    }
    p->pos++;
    _skip_ws(p);
    uint32_t start = p->pos;
    uint32_t i = p->pos;
    if (i < p->end && (p->s[i] == '-' || p->s[i] == '+'))
        i++;
    uint32_t digits = 0;
    while (i < p->end && p->s[i] >= '0' && p->s[i] <= '9')
    {
        i++;
        digits++;
    }
    if (i < p->end && p->s[i] == '.')
    {
        i++;
        while (i < p->end && p->s[i] >= '0' && p->s[i] <= '9')
        {
            i++;
            digits++;
        }
    }
    if (digits == 0 || i - start > 32)
    {
        _fail(p, DVZ_MATH_SYNTAX_BAD_NUMBER, start, context, "expected a number");
        return false;
    }
    char buf[40] = {0};
    memcpy(buf, p->s + start, i - start);
    *out = strtod(buf, NULL);
    p->pos = i;
    if (_peek(p) != '}')
    {
        _fail(p, DVZ_MATH_SYNTAX_BAD_NUMBER, p->pos, context, "expected '}' after the number");
        return false;
    }
    p->pos++;
    return isfinite(*out);
}

/* Delimiter (one of Matplotlib's 37). Returns codepoint (0 for '.'). */
static bool _parse_delim(P* p, const char* context, uint32_t* out_cp, bool optional_in_braces)
{
    _skip_ws(p);
    uint32_t at = p->pos;
    if (at >= p->end)
    {
        if (!optional_in_braces)
            _fail(p, DVZ_MATH_SYNTAX_EXPECTED_DELIMITER, at, context, "expected a delimiter");
        return false;
    }
    const char* tok = p->s + at;
    uint32_t tlen = 1;
    if (p->s[at] == '\\')
    {
        const char* name = NULL;
        uint32_t nlen = 0;
        _read_cs(p, at, &name, &nlen);
        tlen = nlen + 1;
    }
    if (!_math_is_delimiter(tok, tlen))
    {
        if (!optional_in_braces)
            _fail(p, DVZ_MATH_SYNTAX_EXPECTED_DELIMITER, at, context, "expected a delimiter");
        return false;
    }
    p->pos = at + tlen;
    if (tlen == 1 && tok[0] == '.')
    {
        *out_cp = 0;
        return true;
    }
    if (!_math_delimiter_codepoint(tok, tlen, out_cp))
    {
        _fail(p, DVZ_MATH_SYNTAX_EXPECTED_DELIMITER, at, context, "unknown delimiter");
        return false;
    }
    return true;
}



/*************************************************************************************************/
/*  Symbols                                                                                      */
/*************************************************************************************************/

static bool _is_symbol_char(uint32_t cp)
{
    if (cp >= 0x80u)
        return cp <= 0x1FFFFu;
    if ((cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z') || (cp >= '0' && cp <= '9'))
        return true;
    return strchr("+-*/<>=:,.;!?&'@()[]|", (int)cp) != NULL && cp != 0;
}

static uint16_t _symbol_node(P* p, uint32_t at, uint32_t tlen, uint32_t cp)
{
    uint16_t n = _node(p, DVZ_MATH_NODE_SYMBOL, at);
    if (n == DVZ_MATH_NIL)
        return n;
    _n(p, n)->len = tlen;
    // Matplotlib replaces '-' by U+2212 before the class test.
    if (tlen == 1 && p->s[at] == '-')
    {
        _n(p, n)->codepoint = 0x2212u;
        _n(p, n)->cls = _math_symbol_class("\xe2\x88\x92", 3);
    }
    else
    {
        _n(p, n)->codepoint = cp;
        _n(p, n)->cls = _math_symbol_class(p->s + at, tlen);
    }
    return n;
}



/*************************************************************************************************/
/*  Placeables                                                                                   */
/*************************************************************************************************/

static uint16_t _parse_command_placeable(P* p, bool required, const char* context)
{
    uint32_t at = p->pos;
    const char* name = NULL;
    uint32_t len = 0;
    _read_cs(p, at, &name, &len);
    if (len == 0)
    {
        _fail(p, DVZ_MATH_SYNTAX_UNEXPECTED_CHARACTER, at, "backslash", "lone backslash");
        return DVZ_MATH_NIL;
    }
    uint32_t after = at + 1 + len;

    // Not placeables: spaces, font switches (simple tokens), \left handled by caller.
    float quads = 0.0f;
    char tok[64] = {0};
    if (len + 1 < sizeof(tok))
    {
        tok[0] = '\\';
        memcpy(tok + 1, name, len);
    }
    DvzMathFont font = DVZ_MATH_FONT_RM;
    if (_math_space_lookup(tok, len + 1, &quads) || _name_is(name, len, "hspace") ||
        _math_font_from_name(name, len, &font))
    {
        if (required)
        {
            char msg[128];
            snprintf(msg, sizeof(msg), "expected a symbol or group after %s", context);
            _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, at, context, msg);
        }
        return DVZ_MATH_NIL;
    }

    // phantom, llap, rlap
    if (_name_is(name, len, "phantom") || _name_is(name, len, "llap") ||
        _name_is(name, len, "rlap"))
    {
        DvzMathNodeKind kind = name[0] == 'p'   ? DVZ_MATH_NODE_PHANTOM
                               : name[0] == 'l' ? DVZ_MATH_NODE_LLAP
                                                : DVZ_MATH_NODE_RLAP;
        p->pos = after;
        uint16_t g = _require_group(p, 0, name[0] == 'p' ? "phantom" : name[0] == 'l' ? "llap" : "rlap");
        uint16_t n = _node(p, kind, at);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _n(p, n)->a = g;
        return n;
    }

    // Accents (before symbols).
    uint32_t accent_cp = 0;
    if (_math_is_wide_accent(name, len))
    {
        _refuse_command(p, at, name, len);
        return DVZ_MATH_NIL;
    }
    if (_math_accent_lookup(name, len, &accent_cp))
    {
        if (!_enter_group(p, at))
            return DVZ_MATH_NIL;
        p->pos = after;
        char ctx[32] = {0};
        snprintf(ctx, sizeof(ctx), "%.*s", (int)(len < 24 ? len : 24), name);
        uint16_t sym = _parse_placeable(p, true, ctx);
        if (_failed(p))
            return DVZ_MATH_NIL;
        uint16_t n = _node(p, DVZ_MATH_NODE_ACCENT, at);
        if (n == DVZ_MATH_NIL)
            return n;
        _n(p, n)->a = sym;
        _n(p, n)->codepoint = accent_cp;
        _n(p, n)->cls = _name_is(name, len, "mathring") ? 1u : 0u;
        _n(p, n)->len = p->pos - at;
        _leave_group(p);
        return n;
    }

    // Escaped symbols and tex2uni names.
    uint32_t cp = 0;
    if (len == 1 && strchr("%${}[]_|", name[0]) != NULL && name[0] != '\0')
    {
        switch (name[0])
        {
        case '|':
            cp = 0x2016u;
            break;
        default:
            cp = (uint32_t)(unsigned char)name[0];
            break;
        }
        p->pos = after;
        return _symbol_node(p, at, len + 1, cp);
    }
    if (_is_alpha(name[0]) && _math_symbol_lookup(name, len, &cp))
    {
        p->pos = after;
        return _symbol_node(p, at, len + 1, cp);
    }

    // Named functions.
    if (_is_alpha(name[0]) && _math_is_function_name(name, len))
    {
        p->pos = after;
        uint16_t n = _node(p, DVZ_MATH_NODE_FUNCTION, at);
        if (n == DVZ_MATH_NIL)
            return n;
        _n(p, n)->len = len + 1;
        _n(p, n)->cls = _math_is_overunder_function(name, len) ? 1u : 0u;
        return n;
    }
    if (_name_is(name, len, "operatorname"))
    {
        p->pos = after;
        return _parse_simple_list(p, DVZ_MATH_NODE_OPERATORNAME, at, "operatorname");
    }

    // \mathXX{...}
    if (len > 4 && memcmp(name, "math", 4) == 0 &&
        _math_font_from_name(name + 4, len - 4, &font))
    {
        p->pos = after;
        if (_peek(p) != '{')
        {
            char msg[128];
            snprintf(msg, sizeof(msg), "expected \\%.*s{...}", (int)len, name);
            _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, "group", msg);
            return DVZ_MATH_NIL;
        }
        return _parse_group_body(p, (int32_t)font, 0, "group");
    }

    // Fractions.
    if (_name_is(name, len, "frac") || _name_is(name, len, "dfrac") ||
        _name_is(name, len, "binom"))
    {
        const char* ctx = name[0] == 'f' ? "frac" : name[0] == 'd' ? "dfrac" : "binom";
        if (!_enter_group(p, at))
            return DVZ_MATH_NIL;
        p->pos = after;
        uint16_t num = _require_group(p, 1, ctx);
        uint16_t den = _failed(p) ? DVZ_MATH_NIL : _require_group(p, 1, ctx);
        uint16_t n = _node(p, DVZ_MATH_NODE_GENFRAC, at);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _n(p, n)->a = num;
        _n(p, n)->b = den;
        _n(p, n)->style = name[0] == 'd' ? 0 : 1;
        if (name[0] == 'b')
        {
            _n(p, n)->ldelim = '(';
            _n(p, n)->rdelim = ')';
            _n(p, n)->value = 0.0; // no bar
        }
        else
            _n(p, n)->value = -1.0; // default thickness
        _n(p, n)->len = p->pos - at;
        _leave_group(p);
        return n;
    }
    if (_name_is(name, len, "genfrac"))
    {
        if (!_enter_group(p, at))
            return DVZ_MATH_NIL;
        p->pos = after;
        uint32_t delims[2] = {0, 0};
        for (int k = 0; k < 2; k++)
        {
            if (_peek(p) != '{')
            {
                _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, "genfrac",
                      "expected \\genfrac{ldelim}{rdelim}{rulesize}{style}{num}{den}");
                return DVZ_MATH_NIL;
            }
            p->pos++;
            if (_peek(p) != '}')
            {
                if (!_parse_delim(p, "genfrac", &delims[k], false))
                    return DVZ_MATH_NIL;
            }
            if (_peek(p) != '}')
            {
                _fail(p, DVZ_MATH_SYNTAX_EXPECTED_DELIMITER, p->pos, "genfrac",
                      "expected '}' after the delimiter");
                return DVZ_MATH_NIL;
            }
            p->pos++;
        }
        double rule = 0.0;
        // Matplotlib's float_literal: any signed decimal, in output pixels. Its size in em depends
        // on the drawn size, so the 64 em bound is checked at layout (text.mathtext.limit.space).
        if (!_parse_braced_float(p, "genfrac", &rule))
            return DVZ_MATH_NIL;
        if (rule == 0.0)
            rule = 0.0; // -0 draws no rule, like 0
        else
            p->list->px_rule = true;
        if (_peek(p) != '{')
        {
            _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, "genfrac", "expected {style}");
            return DVZ_MATH_NIL;
        }
        p->pos++;
        int32_t style = 1;
        char c = _peek(p);
        if (c >= '0' && c <= '3')
        {
            style = c - '0';
            p->pos++;
        }
        if (_peek(p) != '}')
        {
            _fail(p, DVZ_MATH_SYNTAX_BAD_NUMBER, p->pos, "genfrac", "style must be 0, 1, 2 or 3");
            return DVZ_MATH_NIL;
        }
        p->pos++;
        uint16_t num = _require_group(p, 1, "genfrac");
        uint16_t den = _failed(p) ? DVZ_MATH_NIL : _require_group(p, 1, "genfrac");
        uint16_t n = _node(p, DVZ_MATH_NODE_GENFRAC, at);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _n(p, n)->a = num;
        _n(p, n)->b = den;
        _n(p, n)->ldelim = delims[0];
        _n(p, n)->rdelim = delims[1];
        _n(p, n)->style = style;
        _n(p, n)->value = rule; // output pixels
        _n(p, n)->count = 1;    // explicit rule
        _n(p, n)->len = p->pos - at;
        _leave_group(p);
        return n;
    }
    if (_name_is(name, len, "overset") || _name_is(name, len, "underset"))
    {
        const char* ctx = name[0] == 'o' ? "overset" : "underset";
        if (!_enter_group(p, at))
            return DVZ_MATH_NIL;
        p->pos = after;
        uint16_t ann = _require_group(p, 0, ctx);
        uint16_t body = _failed(p) ? DVZ_MATH_NIL : _require_group(p, 0, ctx);
        uint16_t n = _node(
            p, name[0] == 'o' ? DVZ_MATH_NODE_OVERSET : DVZ_MATH_NODE_UNDERSET, at);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _n(p, n)->a = ann;
        _n(p, n)->b = body;
        _leave_group(p);
        return n;
    }
    if (_name_is(name, len, "sqrt"))
    {
        if (!_enter_group(p, at))
            return DVZ_MATH_NIL;
        p->pos = after;
        uint16_t root = DVZ_MATH_NIL;
        if (_peek(p) == '[')
        {
            uint32_t open = p->pos;
            p->pos++;
            root = _node(p, DVZ_MATH_NODE_GROUP, open);
            uint16_t last = DVZ_MATH_NIL;
            uint32_t count = 0;
            for (;;)
            {
                char c = _peek(p);
                if (_failed(p))
                    return DVZ_MATH_NIL;
                if (c == ']')
                {
                    p->pos++;
                    break;
                }
                if (c == '\0')
                {
                    _fail(p, DVZ_MATH_SYNTAX_UNCLOSED_GROUP, p->end, "sqrt", "expected ']'");
                    return DVZ_MATH_NIL;
                }
                uint16_t t = _parse_token(p);
                if (_failed(p))
                    return DVZ_MATH_NIL;
                _append(p, root, &last, t);
                count++;
            }
            if (count == 0)
            {
                _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, open, "sqrt", "empty root index");
                return DVZ_MATH_NIL;
            }
        }
        uint16_t body = _require_group(p, 1, "sqrt");
        uint16_t n = _node(p, DVZ_MATH_NODE_SQRT, at);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _n(p, n)->a = root;
        _n(p, n)->b = body;
        _leave_group(p);
        return n;
    }
    if (_name_is(name, len, "overline") || _name_is(name, len, "underline"))
    {
        const char* ctx = name[0] == 'o' ? "overline" : "underline";
        if (!_enter_group(p, at))
            return DVZ_MATH_NIL;
        p->pos = after;
        uint16_t body = _require_group(p, 1, ctx);
        uint16_t n = _node(
            p, name[0] == 'o' ? DVZ_MATH_NODE_OVERLINE : DVZ_MATH_NODE_UNDERLINE, at);
        if (_failed(p))
            return DVZ_MATH_NIL;
        _n(p, n)->a = body;
        _leave_group(p);
        return n;
    }
    if (_name_is(name, len, "text"))
    {
        p->pos = after;
        if (_peek(p) != '{')
        {
            _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, p->pos, "text", "expected \\text{...}");
            return DVZ_MATH_NIL;
        }
        // _BracedText: balanced braces, raw content.
        uint32_t open = p->pos;
        uint32_t i = open + 1;
        uint32_t level = 1;
        while (i < p->end)
        {
            if (p->s[i] == '{')
                level++;
            else if (p->s[i] == '}')
            {
                level--;
                if (level == 0)
                    break;
            }
            i++;
        }
        if (level != 0)
        {
            _fail(p, DVZ_MATH_SYNTAX_UNCLOSED_GROUP, p->end, "text", "expected '}'");
            return DVZ_MATH_NIL;
        }
        uint16_t n = _node(p, DVZ_MATH_NODE_TEXTCMD, open + 1);
        if (n == DVZ_MATH_NIL)
            return n;
        _n(p, n)->len = i - open - 1;
        p->pos = i + 1;
        return n;
    }
    if (_name_is(name, len, "boldsymbol"))
    {
        p->pos = after;
        return _parse_simple_list(p, DVZ_MATH_NODE_BOLDSYMBOL, at, "boldsymbol");
    }
    if (_name_is(name, len, "left"))
        return _parse_auto_delim(p);

    _refuse_command(p, at, name, len);
    return DVZ_MATH_NIL;
}



static uint16_t _parse_placeable(P* p, bool required, const char* context)
{
    char c = _peek(p);
    if (_failed(p))
        return DVZ_MATH_NIL;
    uint32_t at = p->pos;
    if (c == '\0' || c == '}' || c == '_' || c == '^' || c == '~')
    {
        if (required)
        {
            char msg[128];
            snprintf(msg, sizeof(msg), "expected a symbol or group after %s", context);
            _fail(p, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, at, context, msg);
        }
        return DVZ_MATH_NIL;
    }
    if (c == '{')
        return _parse_group_body(p, -1, 0, "group");
    if (c == '\\')
        return _parse_command_placeable(p, required, context);
    uint32_t cp = 0;
    uint32_t n = _utf8_decode(p->s, p->end, at, &cp);
    if (n == 0)
    {
        _fail(p, DVZ_MATH_SYNTAX_UTF8, at, "utf8", "invalid UTF-8");
        return DVZ_MATH_NIL;
    }
    if (!_is_symbol_char(cp))
    {
        if (cp == '\n')
            _fail(p, DVZ_MATH_UNSUPPORTED, at, "multiline", "multi-line formulas are not supported");
        else
            _fail(p, DVZ_MATH_SYNTAX_UNEXPECTED_CHARACTER, at, "character",
                  "character not allowed in math mode");
        return DVZ_MATH_NIL;
    }
    p->pos = at + n;
    return _symbol_node(p, at, n, cp);
}



/*************************************************************************************************/
/*  Scripts                                                                                      */
/*************************************************************************************************/

static uint32_t _count_primes(P* p)
{
    _skip_ws(p);
    uint32_t n = 0;
    while (p->pos < p->end && p->s[p->pos] == '\'')
    {
        p->pos++;
        n++;
    }
    return n;
}

static uint16_t _parse_subsuper(P* p)
{
    char c = _peek(p);
    uint32_t at = p->pos;
    uint16_t nucleus = DVZ_MATH_NIL;
    if (c == '\'')
    {
        // Alternative 1 takes a single "'" as a nucleus symbol when a script follows; otherwise
        // alternative 2 takes the run of apostrophes.
        uint32_t save = p->pos;
        uint32_t primes = _count_primes(p);
        char next = _peek(p);
        if (primes == 1 && (next == '_' || next == '^'))
            nucleus = _symbol_node(p, save, 1, '\'');
        else
        {
            uint16_t n = _node(p, DVZ_MATH_NODE_SUBSUPER, at);
            if (n == DVZ_MATH_NIL)
                return n;
            _n(p, n)->count = primes;
            _n(p, n)->len = p->pos - at;
            return n;
        }
    }
    else if (c != '_' && c != '^')
    {
        nucleus = _parse_placeable(p, false, "nucleus");
        if (_failed(p) || nucleus == DVZ_MATH_NIL)
            return DVZ_MATH_NIL;
    }
    uint16_t sub = DVZ_MATH_NIL;
    uint16_t sup = DVZ_MATH_NIL;
    bool scripts = false;
    for (;;)
    {
        char op = _peek(p);
        if (op != '_' && op != '^')
            break;
        uint32_t op_at = p->pos;
        p->pos++;
        if (!_enter_group(p, op_at))
            return DVZ_MATH_NIL;
        uint16_t arg = _parse_placeable(p, true, op == '_' ? "_" : "^");
        _leave_group(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        scripts = true;
        if (op == '_')
        {
            if (sub != DVZ_MATH_NIL)
            {
                _fail(p, DVZ_MATH_SYNTAX_DOUBLE_SUBSCRIPT, op_at, "subscript", "double subscript");
                return DVZ_MATH_NIL;
            }
            sub = arg;
        }
        else
        {
            if (sup != DVZ_MATH_NIL)
            {
                _fail(
                    p, DVZ_MATH_SYNTAX_DOUBLE_SUPERSCRIPT, op_at, "superscript",
                    "double superscript");
                return DVZ_MATH_NIL;
            }
            sup = arg;
        }
    }
    if (nucleus == DVZ_MATH_NIL && !scripts)
        return DVZ_MATH_NIL;
    uint32_t primes = _count_primes(p);
    if (!scripts && primes == 0)
        return nucleus;
    uint16_t n = _node(p, DVZ_MATH_NODE_SUBSUPER, at);
    if (n == DVZ_MATH_NIL)
        return n;
    _n(p, n)->a = nucleus;
    _n(p, n)->b = sub;
    _n(p, n)->c = sup;
    _n(p, n)->count = primes;
    _n(p, n)->len = p->pos - at;
    return n;
}



/*************************************************************************************************/
/*  Tokens                                                                                       */
/*************************************************************************************************/

/* simple := space | customspace | font | subsuper. Returns NIL with no error when absent. */
static uint16_t _parse_simple(P* p)
{
    char c = _peek(p);
    if (_failed(p) || c == '\0')
        return DVZ_MATH_NIL;
    uint32_t at = p->pos;
    if (c == '~')
    {
        p->pos++;
        uint16_t n = _node(p, DVZ_MATH_NODE_SPACE, at);
        if (n != DVZ_MATH_NIL)
        {
            float q = 0.0f;
            _math_space_lookup("~", 1, &q);
            _n(p, n)->value = q;
        }
        return n;
    }
    if (c == '\\')
    {
        const char* name = NULL;
        uint32_t len = 0;
        _read_cs(p, at, &name, &len);
        char tok[64] = {0};
        float q = 0.0f;
        if (len + 1 < sizeof(tok))
        {
            tok[0] = '\\';
            memcpy(tok + 1, name, len);
            if (_math_space_lookup(tok, len + 1, &q))
            {
                p->pos = at + 1 + len;
                uint16_t n = _node(p, DVZ_MATH_NODE_SPACE, at);
                if (n != DVZ_MATH_NIL)
                    _n(p, n)->value = q;
                return n;
            }
        }
        if (_name_is(name, len, "hspace"))
        {
            p->pos = at + 1 + len;
            double v = 0.0;
            if (!_parse_braced_float(p, "hspace", &v))
                return DVZ_MATH_NIL;
            if (fabs(v) > DVZ_MATH_MAX_HSPACE_QUADS)
            {
                _fail(p, DVZ_MATH_LIMIT_SPACE, at, "hspace", "\\hspace is limited to 64 quads");
                return DVZ_MATH_NIL;
            }
            uint16_t n = _node(p, DVZ_MATH_NODE_SPACE, at);
            if (n != DVZ_MATH_NIL)
                _n(p, n)->value = v;
            return n;
        }
        DvzMathFont font = DVZ_MATH_FONT_RM;
        if (_is_alpha(name[0]) && _math_font_from_name(name, len, &font))
        {
            p->pos = at + 1 + len;
            uint16_t n = _node(p, DVZ_MATH_NODE_FONT, at);
            if (n != DVZ_MATH_NIL)
                _n(p, n)->font = (int32_t)font;
            return n;
        }
    }
    return _parse_subsuper(p);
}

static uint16_t _parse_auto_delim(P* p)
{
    uint32_t at = p->pos;
    // p->pos at "\left"
    p->pos += 5;
    if (!_enter_group(p, at))
        return DVZ_MATH_NIL;
    uint32_t left = 0;
    if (!_parse_delim(p, "left", &left, false))
        return DVZ_MATH_NIL;
    uint16_t node = _node(p, DVZ_MATH_NODE_AUTODELIM, at);
    if (node == DVZ_MATH_NIL)
        return node;
    _n(p, node)->ldelim = left;
    uint16_t last = DVZ_MATH_NIL;
    for (;;)
    {
        char c = _peek(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        if (c == '\0')
        {
            _fail(p, DVZ_MATH_SYNTAX_MISSING_RIGHT, at, "left", "\\left without \\right");
            return DVZ_MATH_NIL;
        }
        if (c == '\\')
        {
            const char* name = NULL;
            uint32_t len = 0;
            uint32_t cs = p->pos;
            _read_cs(p, cs, &name, &len);
            if (_name_is(name, len, "right"))
            {
                p->pos = cs + 1 + len;
                uint32_t right = 0;
                if (!_parse_delim(p, "right", &right, false))
                    return DVZ_MATH_NIL;
                _n(p, node)->rdelim = right;
                break;
            }
            if (_name_is(name, len, "middle"))
            {
                p->pos = cs + 1 + len;
                uint32_t mid = 0;
                if (!_parse_delim(p, "middle", &mid, false))
                    return DVZ_MATH_NIL;
                uint16_t m = _node(p, DVZ_MATH_NODE_MIDDLE, cs);
                if (m == DVZ_MATH_NIL)
                    return m;
                _n(p, m)->ldelim = mid;
                _append(p, node, &last, m);
                continue;
            }
            if (_name_is(name, len, "left"))
            {
                uint16_t inner = _parse_auto_delim(p);
                if (_failed(p))
                    return DVZ_MATH_NIL;
                _append(p, node, &last, inner);
                continue;
            }
        }
        if (c == '}')
        {
            _fail(p, DVZ_MATH_SYNTAX_MISSING_RIGHT, at, "left", "\\left without \\right");
            return DVZ_MATH_NIL;
        }
        uint16_t t = _parse_simple(p);
        if (_failed(p))
            return DVZ_MATH_NIL;
        if (t == DVZ_MATH_NIL)
        {
            _fail(p, DVZ_MATH_SYNTAX_UNEXPECTED_CHARACTER, p->pos, "left",
                  "unexpected content inside \\left...\\right");
            return DVZ_MATH_NIL;
        }
        _append(p, node, &last, t);
    }
    _n(p, node)->len = p->pos - at;
    _leave_group(p);
    return node;
}

static uint16_t _parse_token(P* p)
{
    char c = _peek(p);
    if (_failed(p))
        return DVZ_MATH_NIL;
    uint32_t at = p->pos;
    if (c == '}')
    {
        _fail(p, DVZ_MATH_SYNTAX_UNEXPECTED_CLOSE, at, "group", "unexpected '}'");
        return DVZ_MATH_NIL;
    }
    if (c == '\\' && at + 5 <= p->end && memcmp(p->s + at, "\\left", 5) == 0 &&
        !(at + 5 < p->end && _is_alpha(p->s[at + 5])))
    {
        // auto_delim alone; scripts after \right are not part of Matplotlib's token (it would
        // reach subsuper through placeable first, which also includes auto_delim).
        return _parse_simple(p);
    }
    uint16_t t = _parse_simple(p);
    if (_failed(p))
        return DVZ_MATH_NIL;
    if (t == DVZ_MATH_NIL)
    {
        _fail(p, DVZ_MATH_SYNTAX_UNEXPECTED_CHARACTER, at, "token", "unexpected input");
        return DVZ_MATH_NIL;
    }
    return t;
}



/*************************************************************************************************/
/*  Entry points                                                                                 */
/*************************************************************************************************/

bool _math_string_has_math(const char* string, uint32_t length)
{
    if (string == NULL)
        return false;
    for (uint32_t i = 0; i < length; i++)
    {
        if (string[i] == '\\' && i + 1 < length && string[i + 1] == '$')
        {
            i++;
            continue;
        }
        if (string[i] == '$')
            return true;
    }
    return false;
}



bool _math_parse(const char* string, uint32_t length, DvzMathList* out, DvzMathError* err)
{
    DvzMathError local = {0};
    if (err == NULL)
        err = &local;
    memset(err, 0, sizeof(*err));
    if (out == NULL)
        return false;
    out->string = string;
    out->length = length;
    out->node_count = 0;
    out->root = DVZ_MATH_NIL;
    out->has_math = false;
    out->px_rule = false;
    if (string == NULL)
    {
        _math_error_set(err, DVZ_MATH_INTERNAL, 0, "string", "NULL string");
        return false;
    }
    if (length > DVZ_MATH_MAX_INPUT_BYTES)
    {
        _math_error_set(
            err, DVZ_MATH_LIMIT_LENGTH, DVZ_MATH_MAX_INPUT_BYTES, "length",
            "formula strings are limited to 1024 bytes");
        return false;
    }
    // Validate the whole string first: NUL and UTF-8.
    for (uint32_t i = 0; i < length;)
    {
        if (string[i] == '\0')
        {
            _math_error_set(err, DVZ_MATH_SYNTAX_NUL, i, "nul", "NUL byte inside the string");
            return false;
        }
        uint32_t cp = 0;
        uint32_t n = _utf8_decode(string, length, i, &cp);
        if (n == 0)
        {
            _math_error_set(err, DVZ_MATH_SYNTAX_UTF8, i, "utf8", "invalid UTF-8");
            return false;
        }
        i += n;
    }

    P p = {0};
    p.s = string;
    p.len = length;
    p.list = out;
    p.err = err;
    p.end = length;
    uint16_t root = _node(&p, DVZ_MATH_NODE_ROOT, 0);
    if (root == DVZ_MATH_NIL)
        return false;
    out->root = root;
    out->has_math = _math_string_has_math(string, length);
    uint16_t last = DVZ_MATH_NIL;
    uint32_t i = 0;
    while (i <= length && !_failed(&p))
    {
        // non_math: up to an unescaped '$'.
        uint32_t start = i;
        while (i < length)
        {
            if (string[i] == '\\' && i + 1 < length && string[i + 1] == '$')
            {
                i += 2;
                continue;
            }
            if (string[i] == '$')
                break;
            i++;
        }
        if (i > start)
        {
            if (out->has_math)
            {
                for (uint32_t k = start; k < i; k++)
                {
                    if (string[k] == '\n')
                    {
                        _math_error_set(
                            err, DVZ_MATH_UNSUPPORTED, k, "multiline",
                            "multi-line formulas are not supported");
                        return false;
                    }
                }
            }
            uint16_t t = _node(&p, DVZ_MATH_NODE_TEXT, start);
            if (t == DVZ_MATH_NIL)
                return false;
            out->nodes[t].len = i - start;
            _append(&p, root, &last, t);
        }
        if (i >= length)
            break;
        // math_string: '$' ... '$' with '\\' escaping the next character.
        uint32_t open = i;
        uint32_t j = i + 1;
        while (j < length && string[j] != '$')
        {
            if (string[j] == '\\' && j + 1 < length)
                j += 2;
            else
                j++;
        }
        if (j >= length)
        {
            _math_error_set(err, DVZ_MATH_SYNTAX_UNCLOSED_MATH, open, "dollar", "unclosed '$'");
            return false;
        }
        uint16_t m = _node(&p, DVZ_MATH_NODE_MATH, open + 1);
        if (m == DVZ_MATH_NIL)
            return false;
        out->nodes[m].len = j - open - 1;
        p.pos = open + 1;
        p.end = j;
        p.math_src = open + 1;
        p.depth = 0;
        uint16_t mlast = DVZ_MATH_NIL;
        uint32_t tokens = 0;
        while (!_failed(&p))
        {
            char c = _peek(&p);
            if (c == '\0')
                break;
            uint16_t t = _parse_token(&p);
            if (_failed(&p))
                break;
            _append(&p, m, &mlast, t);
            tokens++;
        }
        if (_failed(&p))
            return false;
        if (tokens == 0)
        {
            _math_error_set(err, DVZ_MATH_SYNTAX_MISSING_ARGUMENT, open, "empty_math",
                            "empty math segment");
            return false;
        }
        _append(&p, root, &last, m);
        p.end = length;
        i = j + 1;
    }
    return !_failed(&p);
}
