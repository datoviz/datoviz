/* Copyright (c) 2021 Cyrille Rossant and contributors. MIT license. */

/*************************************************************************************************/
/*  Includes                                                                                    */
/*************************************************************************************************/

#include <float.h>
#include <math.h>

#include "_alloc.h"
#include "_compat.h"
#include "_visual_internal.h"
#include "_visual_pipeline_internal.h"
#include "core/panel_layout_internal.h"
#include "datoviz/drp2/enums.h"
#include "datoviz/fileio/fileio.h"
#include "marker/stock_internal.h"


/*************************************************************************************************/
/*  Functions                                                                                   */
/*************************************************************************************************/

typedef struct DvzStockMatrixInterval
{
    double value[4][4];
    double error[4][4];
} DvzStockMatrixInterval;



/** Decode a retained float and bound possible shader denormal flushing.
 * @param value retained binary32 value
 * @param midpoint exact binary64 value
 * @param error input uncertainty from flush-to-zero
 * @return whether the input is finite
 */
static bool _stock_float_interval(float value, double* midpoint, double* error)
{
    uint32_t bits = 0;
    dvz_memcpy(&bits, sizeof(bits), &value, sizeof(value));
    uint32_t exponent = (bits >> 23) & 255u;
    if (exponent == 255u)
        return false;
    if (exponent == 0)
    {
        double exact = ldexp((double)(bits & 0x7fffffu), -149);
        *midpoint = (bits >> 31) ? -exact : exact;
        *error = exact;
    }
    else
    {
        *midpoint = (double)value;
        *error = 0;
    }
    return true;
}



/** Bound a four-term binary32 dot product, including fused/unfused evaluation and flushing.
 * @param a first input midpoints
 * @param ae first input uncertainties
 * @param b second input midpoints
 * @param be second input uncertainties
 * @param value output midpoint
 * @param error output absolute uncertainty
 * @return whether every allowed evaluation remains finite
 */
static bool _stock_dot_interval(
    const double* a, const double* ae, const double* b, const double* be, double* value,
    double* error)
{
    const double unit = 0x1p-24;
    const double gamma = 7 * unit / (1 - 7 * unit);
    double sum = 0, inherited = 0, magnitude = 0;
    for (uint32_t k = 0; k < 4; k++)
    {
        sum += a[k] * b[k];
        inherited += fabs(a[k]) * be[k] + fabs(b[k]) * ae[k] + ae[k] * be[k];
        magnitude += (fabs(a[k]) + ae[k]) * (fabs(b[k]) + be[k]);
    }
    // Four products and three additions need at most seven roundings. FMA needs fewer.
    // Eight FLT_MIN terms conservatively include intermediate denormal flushes.
    double bound =
        inherited + gamma * magnitude + 8 * (double)FLT_MIN + 32 * DBL_EPSILON * magnitude;
    bound = nextafter(bound, INFINITY);
    if (!isfinite(sum) || !isfinite(bound) || magnitude > FLT_MAX || fabs(sum) + bound > FLT_MAX)
        return false;
    *value = sum;
    *error = bound;
    return true;
}



/** Resolve an affine matrix from the exact uniform bytes consumed by both stock shaders.
 * @param source float32 uniform matrix
 * @param out midpoint and uncertainty matrices
 * @return whether the mapping is finite affine 2D with an exact homogeneous row
 */
static bool _stock_matrix_interval(const mat4 source, DvzStockMatrixInterval* out)
{
    *out = (DvzStockMatrixInterval){0};
    for (uint32_t col = 0; col < 4; col++)
        for (uint32_t row = 0; row < 4; row++)
            if (!_stock_float_interval(
                    source[col][row], &out->value[col][row], &out->error[col][row]))
                return false;
    for (uint32_t col = 0; col < 4; col++)
        if (source[col][3] != (col == 3 ? 1.0f : 0.0f))
            return false;
    return true;
}



/** Propagate error through the literal left-associated shader matrix product.
 * @param a first affine matrix interval
 * @param b second affine matrix interval
 * @param out product interval
 * @return whether the product can be bounded without overflow
 */
static bool _stock_matrix_product(
    const DvzStockMatrixInterval* a, const DvzStockMatrixInterval* b, DvzStockMatrixInterval* out)
{
    *out = (DvzStockMatrixInterval){0};
    for (uint32_t col = 0; col < 4; col++)
        for (uint32_t row = 0; row < 3; row++)
        {
            double av[4], ae[4];
            for (uint32_t k = 0; k < 4; k++)
            {
                av[k] = a->value[k][row];
                ae[k] = a->error[k][row];
            }
            if (!_stock_dot_interval(
                    av, ae, b->value[col], b->error[col], &out->value[col][row],
                    &out->error[col][row]))
                return false;
        }
    // Products of exact affine homogeneous rows remain exact under FMA and reassociation.
    out->value[3][3] = 1;
    return true;
}



/** Project an actual retained vertex through the folded shader transform interval.
 * @param matrix interval for (P*V)*M
 * @param source retained float32 position
 * @param clip midpoint clip position
 * @param error absolute component errors
 * @return whether the clip result is bounded
 */
static bool _stock_clip_interval(
    const DvzStockMatrixInterval* matrix, const float* source, double* clip, double* error)
{
    double point[4] = {0, 0, 0, 1}, pe[4] = {0};
    for (uint32_t k = 0; k < 3; k++)
        if (!_stock_float_interval(source[k], &point[k], &pe[k]))
            return false;
    for (uint32_t row = 0; row < 3; row++)
    {
        double a[4], ae[4];
        for (uint32_t k = 0; k < 4; k++)
        {
            a[k] = matrix->value[k][row];
            ae[k] = matrix->error[k][row];
        }
        if (!_stock_dot_interval(a, ae, point, pe, &clip[row], &error[row]))
            return false;
    }
    clip[3] = 1;
    error[3] = 0;
    return true;
}



/** Apply the controller matrices to a binary64 DATA-to-VIEW reference without float folding.
 * @param apply controller MVP
 * @param point binary64 source reference, replaced by its clip position
 * @return whether the reference remains finite and affine
 */
static bool _stock_reference_clip(const DvzMVP* apply, double* point)
{
    const float(*matrices[3])[4] = {apply->model, apply->view, apply->proj};
    for (uint32_t stage = 0; stage < 3; stage++)
    {
        double next[4] = {0};
        for (uint32_t row = 0; row < 4; row++)
            for (uint32_t col = 0; col < 4; col++)
                next[row] += (double)matrices[stage][col][row] * point[col];
        for (uint32_t k = 0; k < 4; k++)
        {
            if (!isfinite(next[k]))
                return false;
            point[k] = next[k];
        }
    }
    return point[3] == 1;
}



/** Resolve immutable batch style eligibility.
 * @param v stock visual
 * @return error or NULL
 */
const char* _stock_marker_error(const DvzVisual* v)
{
    const DvzVisualFamilyState* f = _visual_family_state(v);
    const DvzStockMarkerOwned* o = f->stock_marker;
    // Item queries need the explicit circular region; no other capability has a stock meaning.
    const uint32_t queries = f->marker_pick.enabled ? DVZ_QUERY_CAPABILITY_ITEM : 0;
    if (!o || v->attr_count != (o->symbol ? 7u : 6u) || v->depth_test_enabled ||
        v->alpha_mode != DVZ_ALPHA_BLENDED || v->blend_mode != DVZ_BLEND_SOURCE_OVER ||
        v->has_local_transform || v->scene_occluder || v->scene_occluded ||
        v->material.depth_cue_enabled || f->item_state_bank || f->buffer || f->field || f->scale ||
        f->symbol_set || v->has_item_range || (v->query_capabilities & ~queries) != 0 ||
        v->link_keys || v->face_link_keys)
        return "stock markers require an immutable ordered Cartesian paint batch";
    return NULL;
}



/** Resolve a private snapshot's DATA bounds without considering transparent rows absent.
 * @param v stock visual
 * @param out bounds
 * @param force_3d output dimensionality override
 * @return whether bounds exist
 */
bool _stock_marker_bounds(const DvzVisual* v, DvzBounds* out, bool* force_3d)
{
    const DvzStockMarkerOwned* o = _visual_family_state(v)->stock_marker;
    if (!o)
        return false;
    *out = (DvzBounds){.valid = true, .dims = 2};
    *force_3d = false;
    for (uint32_t k = 0; k < 2; k++)
    {
        out->min[k] = out->max[k] = o->desc.positions.data[k];
        for (uint32_t i = 1; i < o->desc.item_count; i++)
        {
            double p = o->desc.positions.data[2 * i + k];
            out->min[k] = fmin(out->min[k], p);
            out->max[k] = fmax(out->max[k], p);
        }
    }
    return true;
}



/** Resolve marker-family rendering facts.
 * @param v stock visual
 * @param out lowering facts
 * @return whether a retained source exists
 */
bool _stock_marker_lowering(const DvzVisual* v, DvzVisualLowering* out)
{
    const DvzStockMarkerOwned* o = _visual_family_state(v)->stock_marker;
    *out = (DvzVisualLowering){0};
    out->renderable_kind = DVZ_RENDERABLE_POINT_LIKE;
    out->desc_kind = DVZ_SCENE_VISUAL_DESC_STOCK_MARKER;
    out->draw_position_attr = "position";
    // Only symbol batches declare a typed kind, which the frame-plan metadata carries.
    out->has_point_like_kind = o && o->symbol;
    out->point_like_kind = DVZ_SCENE_POINT_LIKE_MARKER;
    return o != NULL;
}



/** Tell the symbol variant from a V1 profile by its seventh buffer, the item angles.
 * @param v descriptor resolved by _stock_marker_desc()
 * @return whether the descriptor draws a vector symbol
 */
static bool _stock_desc_is_symbol(const DvzSceneVisualDesc* v) { return v->vbuf_count == 7; }



/** Resolve exact stock resource bindings.
 * @param e emitter
 * @param m typed metadata
 * @param out descriptor
 * @param error optional diagnostic
 * @return whether all resources exist
 */
bool _stock_marker_desc(
    DvzFramePlanEmitter* e, const DvzFramePlanVisualMeta* m, DvzSceneVisualDesc* out,
    const char** error)
{
    if (!_scene_visual_desc_set_primary_position(
            e, m, m->position_id, "stock marker position missing", out, error))
        return false;
    const char* keys[] = {
        m->color_id, m->size_id,       m->line_width_id,
        m->shape_id, m->edge_rgba8_id, m->angle_id};
    // Keys are formatted even for absent attributes, so angle_id cannot identify a symbol.
    const uint32_t count = m->point_like_kind == DVZ_SCENE_POINT_LIKE_MARKER ? 6 : 5;
    for (uint32_t i = 0; i < count; i++)
    {
        uint64_t id = _scene_visual_desc_resource(e, keys[i]);
        if (!id)
        {
            if (error)
                *error = "stock marker resource missing";
            return false;
        }
        out->vbuf_ids[out->vbuf_count++] = id;
    }
    out->kind = DVZ_SCENE_VISUAL_DESC_STOCK_MARKER;
    out->topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    return true;
}



/** Use only the common transform and viewport set.
 * @param v descriptor
 * @param mode attachment controller mode
 * @param out binding facts
 * @return true
 */
bool _stock_marker_bind(
    const DvzSceneVisualDesc* v, DvzControllerMode mode, DvzSceneVisualBindDesc* out)
{
    (void)v;
    *out = (DvzSceneVisualBindDesc){.uses_common_set0 = true, .controller_mode = mode};
    return true;
}



/** Describe the instanced items and the shared vertex-rate outline of a symbol batch.
 * @param out pipeline facts to complete
 */
static void _stock_symbol_vertex_input(DvzSceneVisualPipelineDesc* out)
{
    // The first seven attributes follow the binding order, so that every stride slot is exact.
    static const struct
    {
        uint32_t location;
        DvzFormat format;
        uint32_t stride;
    } inputs[7] = {
        {0, DVZ_FORMAT_R32G32B32_SFLOAT, 12},
        {1, DVZ_FORMAT_R8G8B8A8_UNORM, 4},
        {2, DVZ_FORMAT_R32_SFLOAT, 4},
        {3, DVZ_FORMAT_R32_SFLOAT, 4},
        {6, DVZ_FORMAT_R32G32_UINT, DVZ_STOCK_SYMBOL_STRIDE},
        {4, DVZ_FORMAT_R8G8B8A8_UNORM, 4},
        {5, DVZ_FORMAT_R32_SFLOAT, 4},
    };
    const uint32_t outline = 4;
    out->vertex_buffer_count = out->binding_count = 7;
    out->attr_count = 7 + DVZ_STOCK_SYMBOL_VERTICES / 2;
    for (uint32_t i = 0; i < 7; i++)
    {
        _scene_visual_pipeline_attr(
            out, i, i, inputs[i].location, inputs[i].format, inputs[i].stride);
        out->step_modes[i] = i == outline ? DVZ_DRP2_VERTEX_STEP_MODE_VERTEX
                                          : DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE;
    }
    for (uint32_t i = 0; i < DVZ_STOCK_SYMBOL_VERTICES / 2; i++)
    {
        _scene_visual_pipeline_attr(
            out, 7 + i, outline, 7 + i, DVZ_FORMAT_R32G32B32A32_SFLOAT, DVZ_STOCK_SYMBOL_STRIDE);
        out->offsets[7 + i] = 8 + 16 * i;
    }
}



/** Describe the vertex input and fixed ordered raster state.
 * @param v descriptor
 * @param picking unsupported query flag
 * @param depth containing pass depth presence
 * @param oit unsupported OIT flag
 * @param alpha blend mode
 * @param mode controller mode
 * @param format backend shader format
 * @param out pipeline facts
 * @return whether the exact paint pipeline is supported
 */
bool _stock_marker_pipeline(
    const DvzSceneVisualDesc* v, bool picking, bool depth, bool oit, DvzAlphaMode alpha,
    DvzControllerMode mode, DvzSceneShaderFormat format, DvzSceneVisualPipelineDesc* out)
{
    (void)mode;
    (void)format;
    if (picking || oit || alpha != DVZ_ALPHA_BLENDED)
        return false;
    *out = (DvzSceneVisualPipelineDesc){0};
    out->topology = DVZ_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    out->has_depth_state = depth;
    out->depth_compare_op = DVZ_COMPARE_OP_ALWAYS;
    out->needs_common_layout = true;
    if (_stock_desc_is_symbol(v))
    {
        _stock_symbol_vertex_input(out);
        return true;
    }
    out->vertex_buffer_count = out->binding_count = out->attr_count = 6;
    const uint32_t formats[] = {DVZ_FORMAT_R32G32B32_SFLOAT, DVZ_FORMAT_R8G8B8A8_UNORM,
                                DVZ_FORMAT_R32_SFLOAT,       DVZ_FORMAT_R32_SFLOAT,
                                DVZ_FORMAT_R32_UINT,         DVZ_FORMAT_R8G8B8A8_UNORM};
    for (uint32_t i = 0; i < 6; i++)
    {
        _scene_visual_pipeline_attr(out, i, i, i, formats[i], i ? 4 : 12);
        out->step_modes[i] = DVZ_DRP2_VERTEX_STEP_MODE_INSTANCE;
    }
    return true;
}



/** Replace the V1 profile sources with the symbol sources.
 * @param tag shader format suffix
 * @param out shader facts, which keep the fragment output contract of the stock built-in
 */
static void _stock_symbol_shader(const char* tag, DvzSceneVisualShaderDesc* out)
{
    dvz_snprintf(out->vertex_key, sizeof(out->vertex_key), "_vs_marker_stock_symbol%s", tag);
    dvz_snprintf(out->fragment_key, sizeof(out->fragment_key), "_fs_marker_stock_symbol%s", tag);
    dvz_snprintf(out->pipeline_key, sizeof(out->pipeline_key), "_pipe_marker_stock_symbol%s", tag);
    out->vertex_spirv_key = "marker_stock_symbol_vert";
    out->fragment_spirv_key = "marker_stock_symbol_frag";
    // A missing source stays NULL; the runtime reports it before emitting the draw.
    out->vertex_glsl = out->fragment_glsl = NULL;
    out->vertex_wgsl = out->fragment_wgsl = NULL;
#if DVZ_HAS_GLSL_SHADERS
    DvzSize glsl_size = 0;
    out->vertex_glsl = dvz_resource_glsl(out->vertex_spirv_key, &glsl_size);
    out->fragment_glsl = dvz_resource_glsl(out->fragment_spirv_key, &glsl_size);
#endif
#if DVZ_HAS_WGSL_SHADERS
    DvzSize wgsl_size = 0;
    out->vertex_wgsl = dvz_resource_wgsl(out->vertex_spirv_key, &wgsl_size);
    out->fragment_wgsl = dvz_resource_wgsl(out->fragment_spirv_key, &wgsl_size);
#endif
    _scene_shader_desc_set_identity(out, "scene.stock_marker", "symbol_v1");
}



/** Select dedicated stock shaders on both backends.
 * @param v descriptor
 * @param picking unsupported query flag
 * @param oit unsupported OIT flag
 * @param tag shader format suffix
 * @param out shader facts
 * @return whether dedicated shader selection succeeded
 */
bool _stock_marker_shader(
    const DvzSceneVisualDesc* v, bool picking, bool oit, const char* tag,
    DvzSceneVisualShaderDesc* out)
{
    if (picking || oit)
        return false;
    dvz_snprintf(out->vertex_key, sizeof(out->vertex_key), "_vs_marker_stock%s", tag);
    dvz_snprintf(out->fragment_key, sizeof(out->fragment_key), "_fs_marker_stock%s", tag);
    dvz_snprintf(out->pipeline_key, sizeof(out->pipeline_key), "_pipe_marker_stock%s", tag);
    _scene_shader_desc_set_builtin(out, DVZ_SCENE_BUILTIN_SHADER_STOCK_MARKER);
    _scene_shader_desc_set_identity(out, "scene.stock_marker", "v1");
    out->vertex_spirv_key = "marker_stock_vert";
    out->fragment_spirv_key = "marker_stock_frag";
    if (_stock_desc_is_symbol(v))
        _stock_symbol_shader(tag, out);
    return true;
}



/** Draw one ordered quad instance per retained row.
 * @param v descriptor
 * @param format shader format
 * @param out draw counts
 * @return whether a bounded batch is present
 */
bool _stock_marker_draw(
    const DvzSceneVisualDesc* v, DvzSceneShaderFormat format, DvzSceneVisualDrawDesc* out)
{
    (void)format;
    const uint32_t limit =
        _stock_desc_is_symbol(v) ? DVZ_STOCK_SYMBOL_MAX_ITEMS : DVZ_STOCK_MARKER_MAX_ITEMS;
    if (!v->vertex_count || v->vertex_count > limit)
        return false;
    *out = (DvzSceneVisualDrawDesc){.vertex_count = 6, .instance_count = v->vertex_count};
    return true;
}



/** Validate every attachment, independent of visibility.
 * @param panel containing panel
 * @param a candidate attachment
 * @return whether the linear Cartesian source-offset contract holds
 */
static bool _stock_marker_attachment_shape(const DvzPanel* panel, const DvzPanelAttach* a)
{
    return !_stock_marker_error(a->visual) && panel->view2d_enabled &&
           panel->active_view_kind == DVZ_PANEL_VIEW_KIND_2D && !panel->camera &&
           !panel->arcball && !panel->fly && !panel->turntable &&
           panel->axis_scales[0].kind == DVZ_AXIS_SCALE_LINEAR &&
           panel->axis_scales[1].kind == DVZ_AXIS_SCALE_LINEAR &&
           panel->coord_transform.kind == DVZ_COORD_TRANSFORM_NONE &&
           a->coord_space == DVZ_VISUAL_COORD_DATA && a->domain_x == 0 && a->domain_y == 0 &&
           a->fraction_axis == DVZ_PLOT_FRACTION_AXIS_NONE &&
           a->interpolation == DVZ_COORD_INTERPOLATION_CHORD &&
           a->clip_rect == DVZ_VISUAL_CLIP_PLOT &&
           (a->viewport_rect == DVZ_VISUAL_VIEWPORT_PLOT ||
            a->viewport_rect == DVZ_VISUAL_VIEWPORT_AUTO) &&
           a->controller_mode == DVZ_CONTROLLER_APPLY;
}



/** Check that the retained lengths of a symbol batch survive physical scaling.
 * @param o symbol batch
 * @param screen_scale logical to physical factor
 * @return whether the largest item and the stroke stay within the shader range
 */
static bool _stock_symbol_lengths(const DvzStockMarkerOwned* o, float screen_scale)
{
    const float width = (float)o->desc.style.stroke_width_px * screen_scale;
    const double size = o->max_size_px * (double)screen_scale;
    if (o->desc.style.stroke_width_px > 0 && width * .5f < FLT_MIN)
        return false;
    return isfinite(width) && 2 * size + 2 * (double)width + 2 <= sqrt((double)FLT_MAX) / 16;
}



/** Compare the actual rebased float32 path with binary64 source projection before drawing.
 * @param figure owning figure
 * @param panel containing panel
 * @param a attachment
 * @param facts actual raster target
 * @return whether centers meet the physical 1/64 pixel bound and lengths survive conversion
 */
bool _stock_marker_stage(
    const DvzFigure* figure, const DvzPanel* panel, const DvzPanelAttach* a,
    const DvzVisualAttachDrawFacts* facts)
{
    if (!_stock_marker_attachment_shape(panel, a))
        return false;
    DvzMVP mvp = {0}, apply = {0};
    DvzPanelView2DResolved resolved = {0};
    if (!_scene_panel_attachment_mvp(panel, a->visual, a, NULL, &mvp) ||
        !_scene_panel_view2d_resolve(panel, &resolved))
        return false;
    const DvzStockMarkerOwned* o = _visual_family_state(a->visual)->stock_marker;
    if (facts->max_buffer_size && (uint64_t)o->desc.item_count * 12 > facts->max_buffer_size)
        return false;
    int pi = _attr_index(a->visual, "position"), di = _attr_index(a->visual, "size"),
        wi = _attr_index(a->visual, "line_width");
    if (pi < 0 || di < 0 || wi < 0)
        return false;
    const DvzVisualAttr* pa = &a->visual->attrs[pi];
    const DvzVisualAttr* da = &a->visual->attrs[di];
    const DvzVisualAttr* wa = &a->visual->attrs[wi];
    if (!pa->data || !da->data || !wa->data || pa->buffer || da->buffer || wa->buffer ||
        pa->item_size != 12 || da->item_size != 4 || wa->item_size != 4 ||
        pa->item_count != o->desc.item_count || da->item_count != o->desc.item_count ||
        wa->item_count != o->desc.item_count)
        return false;
    const float* positions = pa->data;
    const float* diameters = da->data;
    const float* widths = wa->data;
    const double* endpoints[] = {resolved.scaled_x, resolved.scaled_y};
    float screen_scale = _scene_screen_scale(figure);
    if (!isfinite(screen_scale) || screen_scale <= 0)
        return false;
    // Symbols navigate like ordinary markers: rebased, but without a center error bound.
    if (o->symbol)
        return _stock_symbol_lengths(o, screen_scale);
    DvzStockMatrixInterval projection = {0}, view = {0}, model = {0}, pv = {0}, pvm = {0};
    if (!_stock_matrix_interval(mvp.proj, &projection) ||
        !_stock_matrix_interval(mvp.view, &view) || !_stock_matrix_interval(mvp.model, &model) ||
        !_stock_matrix_product(&projection, &view, &pv) ||
        !_stock_matrix_product(&pv, &model, &pvm))
        return false;
    _scene_panel_apply_mvp(panel, &apply);
    for (uint32_t i = 0; i < o->desc.item_count; i++)
    {
        double reference[4] = {0, 0, 0, 1};
        for (uint32_t k = 0; k < 2; k++)
        {
            double scale =
                ((double)resolved.view_extent[2 * k + 1] - resolved.view_extent[2 * k]) /
                (endpoints[k][1] - endpoints[k][0]);
            reference[k] = resolved.view_extent[2 * k] +
                           (o->desc.positions.data[2 * i + k] - endpoints[k][0]) * scale;
        }
        if (!_stock_reference_clip(&apply, reference))
            return false;
        double clip[4] = {0}, error[4] = {0};
        if (!_stock_clip_interval(&pvm, positions + 3 * i, clip, error))
            return false;
        for (uint32_t k = 0; k < 2; k++)
        {
            // Every admitted uniform is affine, so shader clip.w is exactly one.
            double lo = nextafter(clip[k] - error[k], -INFINITY);
            double hi = nextafter(clip[k] + error[k], INFINITY);
            double delta = fmax(fabs(lo - reference[k]), fabs(hi - reference[k]));
            double pixels = k ? facts->target_height : facts->target_width;
            if (!isfinite(delta) || delta * pixels * .5 > 1.0 / 64)
                return false;
        }
        // Mirror upload_support.c: lower retained float32 payloads with one float32 multiply.
        float physical_d = diameters[i] * screen_scale;
        float physical_w = widths[i] * screen_scale;
        bool edge = o->desc.edge_rgba8.data != NULL;
        if (!isfinite(physical_d) || !isfinite(physical_w) || physical_d <= 0 || physical_w < 0 ||
            edge != (physical_w > 0) ||
            (double)physical_d * .5 + 2 * (double)physical_w + 2 > sqrt((double)FLT_MAX) / 16 ||
            physical_d * .5f < FLT_MIN || (edge && physical_w * .5f < FLT_MIN))
            return false;
        float radius = physical_d * .5f, half_width = physical_w * .5f;
        if (edge && o->desc.style.profile != DVZ_STOCK_MARKER_PROFILE_V1_OPEN_PLUS &&
            radius + half_width == fabsf(radius - half_width))
            return false;
    }
    return true;
}



/** Validate source and center precision even for a hidden attachment.
 * @param panel containing panel
 * @param a candidate attachment
 * @return whether the current retained state can be rendered faithfully
 */
bool _stock_marker_attach(const DvzPanel* panel, const DvzPanelAttach* a)
{
    if (!_stock_marker_attachment_shape(panel, a))
        return false;
    const DvzFigure* f = panel->figure;
    double sx = f->device_scale_x > 0 ? f->device_scale_x : 1;
    double sy = f->device_scale_y > 0 ? f->device_scale_y : 1;
    double rs = f->render_scale > 0 ? f->render_scale : 1;
    double width = f->width * sx * rs, height = f->height * sy * rs;
    if (!isfinite(width) || !isfinite(height) || width < 1 || height < 1 || width > UINT32_MAX ||
        height > UINT32_MAX)
        return false;
    DvzVisualAttachDrawFacts facts = {
        .target_width = (uint32_t)ceil(width), .target_height = (uint32_t)ceil(height)};
    return _stock_marker_stage(f, panel, a, &facts);
}
