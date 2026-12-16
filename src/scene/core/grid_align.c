/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */


/*************************************************************************************************/
/*  Scene grid alignment: measured row/column bands and equal plot cells                         */
/*************************************************************************************************/

/* An aligned grid gives every row and column boundary one band: the largest space the guides of
 * the panels touching it need. Weighted tracks then share what remains so their plot extents
 * follow their weights. The frame loop (axis preparation) measures guide text, calls
 * _scene_grid_align_solve(), lays axes out again on the final rectangles, and grows once more if
 * the new labels no longer fit (_scene_grid_align_check()).
 *
 * Navigation holds the bands. While a view is away from home they never shrink, and automatic
 * ticks are fitted to the space they give (DvzPanel.align_budget). They grow only when no honest
 * tick plan fits. Returning home or changing a layout input sizes them to the content again. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "_assertions.h"
#include "_scene.h"
#include "core/panel_layout_internal.h"
#include "core/scene_notify_internal.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

/* Bands narrower than their content grow at once; this only absorbs float noise. */
#define GRID_ALIGN_GROW_EPS_PX 0.01f

/* Shrinks below this size are ignored so labels cannot make edges jitter by a fraction of a
 * pixel. */
#define GRID_ALIGN_SHRINK_EPS_PX 0.5f

/* Weighted tracks keep at least this fraction of their space for plots in very small cells. */
#define GRID_ALIGN_MIN_PLOT_FRACTION 0.25f
#define GRID_ALIGN_MIN_PLOT_HEIGHT_PX 16.0f



/*************************************************************************************************/
/*  Macros                                                                                       */
/*************************************************************************************************/

/* Fold one scalar, array or padding-free struct lvalue into a layout key. */
#define GRID_ALIGN_KEY(key, value) _grid_align_key((key), &(value), sizeof(value))



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

/**
 * Return the user scale applied to reserves in panel geometry.
 *
 * @param grid the grid
 * @return positive finite user scale
 */
static float _grid_align_user_scale(const DvzGrid* grid)
{
    ANN(grid);
    return _scene_scale_or_one(grid->figure != NULL ? grid->figure->user_scale : 1.0f);
}



/**
 * Return one panel's padding, or zero when it is not valid.
 *
 * @param panel the panel
 * @return padding in unscaled logical pixels
 */
static DvzPanelReserve _grid_align_padding(const DvzPanel* panel)
{
    ANN(panel);
    DvzPanelReserve padding = panel->padding;
    if (!_panel_padding_valid(panel, &padding))
        padding = (DvzPanelReserve){0};
    return padding;
}



/**
 * Return whether one grid attachment is a live aligned panel.
 *
 * @param grid the grid
 * @param attachment the attachment
 * @return whether the attachment's panel belongs to this grid and figure
 */
static bool _grid_align_attached(const DvzGrid* grid, const DvzGridPanel* attachment)
{
    ANN(grid);
    ANN(attachment);
    const DvzPanel* panel = attachment->panel;
    return panel != NULL && panel->figure == grid->figure && panel->grid == grid;
}



/**
 * Compute the band each panel edge needs, in geometry pixels with padding included.
 *
 * Guide text is clipped to its panel, so end tick labels that pass a plot end widen that edge's
 * band on every edge. Touching panels touch whenever no shown label crosses the shared edge.
 *
 * @param grid the grid
 * @param attachment the panel attachment
 * @param out required left, right, top and bottom band in geometry pixels
 */
static void
_grid_align_required(const DvzGrid* grid, const DvzGridPanel* attachment, DvzPanelReserve* out)
{
    ANN(grid);
    ANN(attachment);
    ANN(out);
    const DvzPanel* panel = attachment->panel;
    DvzPanelReserve edge = panel->natural_valid ? panel->natural_band : panel->reserve;
    _scene_panel_reserve_max(&edge, &panel->min_reserve);
    if (panel->natural_valid)
        _scene_panel_reserve_max(&edge, &panel->natural_overhang);
    const DvzPanelReserve padding = _grid_align_padding(panel);
    const float scale = _grid_align_user_scale(grid);
    out->left_px = (padding.left_px + edge.left_px) * scale;
    out->right_px = (padding.right_px + edge.right_px) * scale;
    out->top_px = (padding.top_px + edge.top_px) * scale;
    out->bottom_px = (padding.bottom_px + edge.bottom_px) * scale;
}



/** Pool edge bands across the tracks touched by a panel. */
static void _grid_align_pool(
    const DvzGridPanel* attachment, DvzPanelReserve need, DvzGridBands* out)
{
    const DvzGridCell cell = attachment->cell;
    const uint32_t last_col = cell.col + cell.col_span - 1;
    const uint32_t last_row = cell.row + cell.row_span - 1;
    // A title strip has no plot edges to line up with its columns.
    if (!_scene_panel_title_only(attachment->panel))
    {
        out->col_lo[cell.col] = fmaxf(out->col_lo[cell.col], need.left_px);
        out->col_hi[last_col] = fmaxf(out->col_hi[last_col], need.right_px);
    }
    out->row_lo[cell.row] = fmaxf(out->row_lo[cell.row], need.top_px);
    out->row_hi[last_row] = fmaxf(out->row_hi[last_row], need.bottom_px);
}



/**
 * Compute the bands the current measurements require.
 *
 * @param grid the grid
 * @param out output required bands
 */
static void _grid_align_target(const DvzGrid* grid, DvzGridBands* out)
{
    ANN(grid);
    ANN(out);
    *out = (DvzGridBands){0};
    out->valid = true;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        const DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        DvzPanelReserve need = {0};
        _grid_align_required(grid, attachment, &need);
        _grid_align_pool(attachment, need, out);
    }
}



/**
 * Move one applied band toward its target with grow-now, shrink-when-idle hysteresis.
 *
 * @param current applied band, updated in place
 * @param target band the content needs
 * @param allow_shrink whether the views are idle
 * @param grow_only whether this is the bounded refine pass
 * @param pending set when a shrink waits for idle views
 */
static void _grid_align_band_step(
    float* current, float target, bool allow_shrink, bool grow_only, bool* pending)
{
    ANN(current);
    ANN(pending);
    if (target > *current + GRID_ALIGN_GROW_EPS_PX)
    {
        *current = target;
        return;
    }
    if (target >= *current - GRID_ALIGN_SHRINK_EPS_PX || grow_only)
        return;
    if (allow_shrink)
        *current = target;
    else
        *pending = true;
}



/**
 * Resolve one aligned grid axis into track starts, sizes and band scales.
 *
 * Fixed tracks keep their outer size. Weighted tracks share the space left after margins,
 * gutters, fixed tracks and bands, so their plot extents are proportional to their weights. When
 * bands leave too little plot space, they are scaled down.
 *
 * @param tracks track descriptors
 * @param count number of tracks
 * @param extent total extent in logical pixels
 * @param leading leading margin
 * @param trailing trailing margin
 * @param gutter inter-track gutter
 * @param band_lo leading band per track
 * @param band_hi trailing band per track
 * @param row_floor_px minimum useful height of the lightest weighted row (zero for columns)
 * @param starts output track starts
 * @param sizes output track sizes
 * @param band_scale output band scale per track (1 when bands fit)
 * @return whether the axis was resolved
 */
static bool _grid_align_axis(
    const DvzGridTrack* tracks, uint32_t count, float extent, float leading, float trailing,
    float gutter, const float* band_lo, const float* band_hi, float row_floor_px, float* starts,
    float* sizes, float* band_scale)
{
    ANN(tracks);
    ANN(band_lo);
    ANN(band_hi);
    ANN(starts);
    ANN(sizes);
    ANN(band_scale);
    if (count == 0 || !isfinite(extent) || extent <= 0.0f || !isfinite(gutter) || gutter < 0.0f)
        return false;

    float fixed_px = 0.0f;
    float weight = 0.0f;
    float weighted_bands = 0.0f;
    float lightest = 0.0f;
    for (uint32_t i = 0; i < count; i++)
    {
        if (!isfinite(tracks[i].value) || tracks[i].value < 0.0f)
            return false;
        if (tracks[i].mode == DVZ_GRID_SIZE_FIXED_PX)
            fixed_px += tracks[i].value;
        else
        {
            if (tracks[i].value > 0.0f && (lightest == 0.0f || tracks[i].value < lightest))
                lightest = tracks[i].value;
            weight += tracks[i].value;
            weighted_bands += band_lo[i] + band_hi[i];
        }
    }

    const float gutter_total = count > 1 ? gutter * (float)(count - 1) : 0.0f;
    const float content = extent - leading - trailing - gutter_total;
    const float remaining = content - fixed_px;
    if (!isfinite(content) || !isfinite(remaining) || content <= 0.0f || remaining < 0.0f)
        return false;
    if (weight <= 0.0f && remaining > 0.0f)
        return false;

    // Small cells: scale the weighted bands so plots keep a minimum share of the space.
    float weighted_scale = 1.0f;
    float min_plot = GRID_ALIGN_MIN_PLOT_FRACTION * remaining;
    // Keep dense rows readable when full-size labels fit beside a short plot. Preserve the
    // proportional floor on very small grids and the ratios of unequal weighted tracks.
    if (row_floor_px > 0.0f && lightest > 0.0f)
        min_plot = fminf(min_plot, row_floor_px * (weight / lightest));
    if (weighted_bands > 0.0f && remaining - weighted_bands < min_plot)
        weighted_scale = fmaxf(0.0f, (remaining - min_plot) / weighted_bands);
    const float plot_total = remaining - weighted_scale * weighted_bands;

    float cursor = leading;
    for (uint32_t i = 0; i < count; i++)
    {
        starts[i] = cursor;
        const float bands = band_lo[i] + band_hi[i];
        if (tracks[i].mode == DVZ_GRID_SIZE_FIXED_PX)
        {
            sizes[i] = tracks[i].value;
            band_scale[i] = 1.0f;
            const float max_bands = (1.0f - GRID_ALIGN_MIN_PLOT_FRACTION) * sizes[i];
            if (bands > max_bands)
                band_scale[i] = bands > 0.0f ? max_bands / bands : 1.0f;
        }
        else
        {
            band_scale[i] = weighted_scale;
            sizes[i] = weighted_scale * bands +
                       (weight > 0.0f ? plot_total * tracks[i].value / weight : 0.0f);
        }
        if (!isfinite(sizes[i]) || sizes[i] < 0.0f)
            return false;
        cursor += sizes[i] + (i + 1 < count ? gutter : 0.0f);
    }
    return true;
}



/** Width in grid geometry pixels for a centred title on a single weighted plot cell. */
static float _grid_align_title_width(const DvzGrid* grid, const DvzGridPanel* attachment)
{
    const DvzPanel* panel = attachment->panel;
    const DvzGridCell cell = attachment->cell;
    if (cell.col_span != 1 || cell.row_span != 1 ||
        grid->col_sizes[cell.col].mode == DVZ_GRID_SIZE_FIXED_PX || panel->plot_aspect > 0.0f ||
        panel->titles[DVZ_PANEL_TITLE_SLOT_CENTER] == NULL || _scene_panel_title_only(panel))
        return 0.0f;
    return _scene_panel_center_title_width(panel) * _grid_align_user_scale(grid);
}



/**
 * Grow temporary column bands only if a centred title would cross a panel edge.
 *
 * A plot of width p with title width t needs max(0, (t-p)/2) on each side, shared with
 * the ordinary guide bands. Its outer width is monotone in p: each side can release
 * at most half of any plot growth. Bisect the common width per unit of weight using
 * arithmetic only, without laying out any guides or changing the retained bands.
 *
 * @param grid aligned grid
 * @param sizes ordinary column widths including the guide bands
 * @param bands temporary copy of the hysteresis-resolved guide bands
 * @return whether the effective bands changed and the columns need placing again
 */
static bool _grid_align_title_bands(const DvzGrid* grid, const float* sizes, DvzGridBands* bands)
{
    float titles[DVZ_SCENE_MAX_GRID_COLS] = {0};
    for (uint32_t i = 0; i < grid->panel_count; i++)
    {
        const DvzGridPanel* a = &grid->panels[i];
        if (_grid_align_attached(grid, a))
            titles[a->cell.col] = fmaxf(titles[a->cell.col], _grid_align_title_width(grid, a));
    }
    bool clipped = false;
    double available = 0.0, weight = 0.0, plots = 0.0;
    for (uint32_t c = 0; c < grid->cols; c++)
    {
        if (grid->col_sizes[c].mode == DVZ_GRID_SIZE_FIXED_PX)
            continue;
        if (grid->col_band_scale[c] < 1.0f)
            return false;
        const double plot = (double)sizes[c] - bands->col_lo[c] - bands->col_hi[c];
        available += sizes[c];
        weight += grid->col_sizes[c].value;
        plots += plot;
        if (titles[c] > plot + 2.0 * fminf(bands->col_lo[c], bands->col_hi[c]))
            clipped = true;
    }
    if (!clipped || weight <= 0.0)
        return false;

    double lo = GRID_ALIGN_MIN_PLOT_FRACTION * available / weight;
    double hi = plots / weight;
    double share = 1.0;
    // At the feasibility threshold, release extra clearance gradually as the shortfall
    // grows. Jumping straight to the ordinary bands can quadruple plot width in one pixel.
    for (uint32_t step = 0; step <= 32; step++)
    {
        const double unit = step == 0 ? lo : 0.5 * (lo + hi);
        double used = 0.0;
        for (uint32_t c = 0; c < grid->cols; c++)
        {
            if (grid->col_sizes[c].mode == DVZ_GRID_SIZE_FIXED_PX)
                continue;
            const double plot = unit * grid->col_sizes[c].value;
            const double side = 0.5 * (titles[c] - plot);
            used += plot + fmax(side, bands->col_lo[c]) + fmax(side, bands->col_hi[c]);
        }
        if (used <= available)
            lo = unit;
        else if (step == 0)
        {
            const double floor_px = lo * weight;
            const double spare = plots - floor_px;
            const double shortfall = used - available;
            if (floor_px <= shortfall || spare <= 0.0)
                return false;
            share = (spare / (spare + shortfall)) * (1.0 - shortfall / floor_px);
            break;
        }
        else
            hi = unit;
    }
    for (uint32_t c = 0; c < grid->cols; c++)
    {
        if (titles[c] <= 0.0f)
            continue;
        const float side = (float)(0.5 * (titles[c] - lo * grid->col_sizes[c].value));
        bands->col_lo[c] += (float)share * fmaxf(0.0f, side - bands->col_lo[c]);
        bands->col_hi[c] += (float)share * fmaxf(0.0f, side - bands->col_hi[c]);
    }
    return true;
}



/**
 * Fold bytes into a layout key (FNV-1a).
 *
 * @param key the key, updated in place
 * @param data the bytes
 * @param size number of bytes
 */
static void _grid_align_key(uint64_t* key, const void* data, size_t size)
{
    ANN(key);
    ANN(data);
    const uint8_t* bytes = (const uint8_t*)data;
    for (size_t i = 0; i < size; i++)
        *key = (*key ^ bytes[i]) * UINT64_C(1099511628211);
}



/**
 * Fold the contents of one axis's tick-label formatters into a layout key.
 *
 * Formatters are shared objects edited in place, so their pointers do not identify them.
 *
 * @param key the key, updated in place
 * @param axis the axis
 */
static void _grid_align_key_formatters(uint64_t* key, const DvzAxis* axis)
{
    ANN(key);
    ANN(axis);
    const DvzUnits* units = axis->units;
    const DvzDateTimeFormat* format = axis->datetime_range_set ? axis->datetime_format : NULL;
    const bool flags[] = {units != NULL, format != NULL, axis->calendar_enabled};
    GRID_ALIGN_KEY(key, flags);
    if (units != NULL)
    {
        GRID_ALIGN_KEY(key, units->data_to_canonical);
        GRID_ALIGN_KEY(key, units->display_mode);
        _grid_align_key(key, units->fixed_label, strlen(units->fixed_label) + 1);
        const DvzUnitLadder* ladder = units->ladder;
        for (uint32_t i = 0; ladder != NULL && i < ladder->entry_count; i++)
        {
            GRID_ALIGN_KEY(key, ladder->entries[i].factor);
            const char* label = ladder->entries[i].label;
            _grid_align_key(key, label, strlen(label) + 1);
        }
    }
    if (format != NULL)
    {
        GRID_ALIGN_KEY(key, axis->datetime_data0);
        GRID_ALIGN_KEY(key, axis->datetime_data1);
        GRID_ALIGN_KEY(key, axis->datetime_t0);
        GRID_ALIGN_KEY(key, axis->datetime_t1);
        for (uint32_t i = 0; i <= DVZ_TIME_INTERVAL_YEAR; i++)
            _grid_align_key(key, format->rules[i], strlen(format->rules[i]) + 1);
    }
    if (axis->calendar_enabled)
    {
        // The rest of the resolver input (limits, pixel extent, revision) follows the view.
        GRID_ALIGN_KEY(key, axis->calendar_spec);
        GRID_ALIGN_KEY(key, axis->calendar_input.dpi);
        GRID_ALIGN_KEY(key, axis->calendar_input.coordinate_origin);
    }
}



/**
 * Fold the settings that size one axis's guides into a layout key.
 *
 * Domains and computed ticks are left out because navigation changes them. So are colors.
 *
 * @param key the key, updated in place
 * @param axis the axis
 */
static void _grid_align_key_axis(uint64_t* key, const DvzAxis* axis)
{
    ANN(key);
    ANN(axis);
    const DvzAxisStyle* style = &axis->style;
    const DvzAxisTickPolicy* policy = &axis->tick_policy;
    const bool flags[] = {
        axis->explicit_ticks_enabled, axis->explicit_tick_labels_set, style->show_spine,
        style->show_major_ticks,      style->show_minor_ticks,        style->show_tick_labels};
    const uint32_t modes[] = {
        (uint32_t)axis->role,
        (uint32_t)axis->side,
        axis->mirror_parts,
        axis->label_markup,
        (uint32_t)axis->label_position,
        (uint32_t)style->text_renderer,
        (uint32_t)style->tick_label_anchor,
        (uint32_t)style->major_tick_direction,
        (uint32_t)style->minor_tick_direction,
        policy->target_count,
        policy->log_numticks,
        policy->major_locator,
        policy->label_format,
        (uint32_t)policy->label_decimals,
        policy->label_ascii_minus};
    const float sizes[] = {
        style->spine_width,      style->major_tick_length, style->minor_tick_length,
        style->reserve_px,       style->tick_gap_px,       style->label_gap_px,
        style->tick_size_px,     style->label_size_px,     style->tick_label_angle,
        style->plot_margin_left, style->plot_margin_right, style->plot_margin_bottom,
        style->plot_margin_top,  policy->min_pixel_spacing};
    const double formats[] = {policy->label_xmax, policy->major_base, policy->major_offset};
    GRID_ALIGN_KEY(key, flags);
    GRID_ALIGN_KEY(key, modes);
    GRID_ALIGN_KEY(key, sizes);
    GRID_ALIGN_KEY(key, formats);
    GRID_ALIGN_KEY(key, policy->label_symbol);
    _grid_align_key_formatters(key, axis);
    _grid_align_key(key, axis->label, strlen(axis->label) + 1);
    if (!axis->explicit_ticks_enabled)
        return;
    GRID_ALIGN_KEY(key, axis->explicit_tick_count);
    for (uint32_t i = 0; i < axis->explicit_tick_count; i++)
    {
        GRID_ALIGN_KEY(key, axis->explicit_ticks[i]);
        const char* label = axis->explicit_tick_labels[i];
        _grid_align_key(key, label, strlen(label) + 1);
    }
}



/**
 * Return a key of every input that sizes an aligned grid, except the views.
 *
 * Comparing contents rather than dirty flags lets a host apply unchanged axis settings again on
 * each navigation step. dvz_panel_set_min_reserve() handles minimum reserves.
 *
 * @param grid the aligned grid
 * @return layout key
 */
static uint64_t _grid_align_layout_key(const DvzGrid* grid)
{
    ANN(grid);
    uint64_t key = UINT64_C(14695981039346656037);
    uint32_t size[2] = {0};
    _scene_figure_content_size(grid->figure, &size[0], &size[1]);
    const float scales[] = {_grid_align_user_scale(grid), _scene_screen_scale(grid->figure)};
    GRID_ALIGN_KEY(&key, size);
    GRID_ALIGN_KEY(&key, scales);
    GRID_ALIGN_KEY(&key, grid->margins);
    GRID_ALIGN_KEY(&key, grid->gutter_x_px);
    GRID_ALIGN_KEY(&key, grid->gutter_y_px);
    GRID_ALIGN_KEY(&key, grid->row_sizes);
    GRID_ALIGN_KEY(&key, grid->col_sizes);
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        const DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        DvzPanel* panel = attachment->panel;
        GRID_ALIGN_KEY(&key, panel->id);
        GRID_ALIGN_KEY(&key, attachment->cell);
        GRID_ALIGN_KEY(&key, panel->padding);
        GRID_ALIGN_KEY(&key, panel->base_reserve);
        GRID_ALIGN_KEY(&key, panel->title_reserve);
        GRID_ALIGN_KEY(&key, panel->colorbar_reserve);
        GRID_ALIGN_KEY(&key, panel->legend_reserve);
        GRID_ALIGN_KEY(&key, panel->plot_aspect);
        GRID_ALIGN_KEY(&key, panel->plot_anchor);
        GRID_ALIGN_KEY(&key, panel->view2d_enabled);
        GRID_ALIGN_KEY(&key, panel->view2d.aspect);
        GRID_ALIGN_KEY(&key, panel->view2d.padding);
        for (uint32_t dim = 0; dim < 2; dim++)
        {
            const DvzAxisScaleDesc* scale = &panel->axis_scales[dim];
            GRID_ALIGN_KEY(&key, scale->kind);
            if (scale->kind == DVZ_AXIS_SCALE_LINEAR)
                continue;
            GRID_ALIGN_KEY(&key, scale->base);
            GRID_ALIGN_KEY(&key, scale->linthresh);
            GRID_ALIGN_KEY(&key, scale->linscale);
        }
        DvzAxis* axes[4] = {0};
        const uint32_t count = _scene_panel_axis_list(panel, axes);
        // Hidden axes take no band. An unused slot joins the list during the first layout.
        for (uint32_t i = 0; i < count; i++)
            if (axes[i]->enabled)
                _grid_align_key_axis(&key, axes[i]);
    }
    return key;
}



/**
 * Return whether one panel's view is away from home, recording a new external home view.
 *
 * A panzoom is home at rest with no pan and unit zoom. An externally navigated panel is home at
 * the domains of the first frame after navigation was enabled.
 *
 * @param panel the panel
 * @return whether the panel is navigated
 */
static bool _grid_align_navigated(DvzPanel* panel)
{
    ANN(panel);
    // An unused axis slot takes the default domain of _axis_init() during the first layout.
    double view[4] = {-1.0, +1.0, -1.0, +1.0};
    for (uint32_t dim = 0; dim < 2; dim++)
    {
        if (panel->axes[dim].panel == NULL)
            continue;
        view[2 * dim + 0] = panel->axes[dim].domain.min;
        view[2 * dim + 1] = panel->axes[dim].domain.max;
    }
    bool away = false;
    for (uint32_t i = 0; panel->navigation_reserve && i < 4; i++)
    {
        if (!panel->navigation_home_valid)
            panel->navigation_home[i] = view[i];
        away = away || view[i] != panel->navigation_home[i];
    }
    panel->navigation_home_valid = panel->navigation_reserve;
    return away || _scene_panel_panzoom_active(panel);
}



/**
 * Give each panel the space of the held bands, or no budget when the bands follow the content.
 *
 * The budget ignores small-cell compression, like the growth check.
 *
 * @param grid the aligned grid
 */
static void _grid_align_budgets(DvzGrid* grid)
{
    ANN(grid);
    const float scale = _grid_align_user_scale(grid);
    const DvzGridBands* bands = &grid->bands;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        const DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        DvzPanel* panel = attachment->panel;
        panel->align_budget_valid = grid->held && !grid->release;
        if (!panel->align_budget_valid)
            continue;
        const DvzGridCell cell = attachment->cell;
        const DvzPanelReserve padding = _grid_align_padding(panel);
        panel->align_budget = (DvzPanelReserve){
            .left_px = bands->col_lo[cell.col] / scale - padding.left_px,
            .right_px = bands->col_hi[cell.col + cell.col_span - 1] / scale - padding.right_px,
            .top_px = bands->row_lo[cell.row] / scale - padding.top_px,
            .bottom_px = bands->row_hi[cell.row + cell.row_span - 1] / scale - padding.bottom_px,
        };
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Decide whether navigation holds the bands of an aligned grid in this frame.
 *
 * Call after the panel reserve contributions are refreshed and before axes are laid out.
 *
 * @param grid the grid
 */
void _scene_grid_align_begin(DvzGrid* grid)
{
    if (!_scene_grid_is_aligned(grid))
        return;
    bool navigated = false;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
        if (_grid_align_attached(grid, &grid->panels[pi]))
            navigated = _grid_align_navigated(grid->panels[pi].panel) || navigated;
    const uint64_t key = _grid_align_layout_key(grid);
    grid->held = navigated && grid->bands.valid;
    // Without a hold the bands already follow the content.
    grid->release = grid->held && (grid->release || key != grid->layout_key);
    grid->layout_key = key;
    _grid_align_budgets(grid);
}



/**
 * Let held bands shrink to the content of the next idle frame.
 *
 * @param panel a panel whose layout was edited
 */
void _scene_grid_align_release(DvzPanel* panel)
{
    if (_scene_panel_is_aligned(panel))
        panel->grid->release = true;
}



/**
 * Release held bands after a domain edit that gives a panzoomed panel a new base view.
 *
 * Other domain edits are navigation: an external host moves its panels, or follows a linked one.
 *
 * @param panel the edited panel
 */
void _scene_grid_align_domain_edited(DvzPanel* panel)
{
    if (panel != NULL && !panel->navigation_reserve && _scene_panel_panzoom_active(panel))
        _scene_grid_align_release(panel);
}



/**
 * Check a title or minimum that exceeds the provisional panel. The grid allocates weighted
 * plot space after pooling bands. Only explicit demands participate here. Measured guides
 * remain compressible during layout, including on subsequent resizes.
 */
bool _scene_grid_reserve_fits(
    const DvzPanel* panel, float title_px, const DvzPanelReserve* minimum)
{
    if (!_scene_panel_is_aligned(panel) || !isfinite(title_px) || title_px < 0 ||
        !isfinite(minimum->left_px) || !isfinite(minimum->right_px) ||
        !isfinite(minimum->top_px) || !isfinite(minimum->bottom_px) ||
        minimum->left_px < 0 || minimum->right_px < 0 ||
        minimum->top_px < 0 || minimum->bottom_px < 0)
        return false;

    const DvzGrid* grid = panel->grid;
    const float scale = _grid_align_user_scale(grid);
    DvzGridBands demand = {0};
    DvzPanelReserve own = {0};
    const DvzGridPanel* match = NULL;
    for (uint32_t i = 0; i < grid->panel_count; i++)
    {
        const DvzGridPanel* attachment = &grid->panels[i];
        if (!_grid_align_attached(grid, attachment))
            continue;
        const DvzPanel* other = attachment->panel;
        if (other == panel)
            match = attachment;
        DvzPanelReserve need = other->base_reserve;
        need.top_px += other == panel ? title_px : other->title_reserve.top_px;
        _scene_panel_reserve_max(&need, other == panel ? minimum : &other->min_reserve);
        const DvzPanelReserve padding = _grid_align_padding(other);
        need.left_px = (padding.left_px + need.left_px) * scale;
        need.right_px = (padding.right_px + need.right_px) * scale;
        need.top_px = (padding.top_px + need.top_px) * scale;
        need.bottom_px = (padding.bottom_px + need.bottom_px) * scale;
        if (other == panel)
            own = need;
        _grid_align_pool(attachment, need, &demand);
    }
    if (match == NULL)
        return false;

    uint32_t width = 0, height = 0;
    _scene_figure_content_size(grid->figure, &width, &height);
    float x[DVZ_SCENE_MAX_GRID_COLS], w[DVZ_SCENE_MAX_GRID_COLS], sx[DVZ_SCENE_MAX_GRID_COLS];
    float y[DVZ_SCENE_MAX_GRID_ROWS], h[DVZ_SCENE_MAX_GRID_ROWS], sy[DVZ_SCENE_MAX_GRID_ROWS];
    if (!_grid_align_axis(
            grid->col_sizes, grid->cols, (float)width, grid->margins.left_px,
            grid->margins.right_px, grid->gutter_x_px, demand.col_lo, demand.col_hi, 0.0f,
            x, w, sx) ||
        !_grid_align_axis(
            grid->row_sizes, grid->rows, (float)height, grid->margins.top_px,
            grid->margins.bottom_px, grid->gutter_y_px, demand.row_lo, demand.row_hi,
            GRID_ALIGN_MIN_PLOT_HEIGHT_PX * scale, y, h, sy))
        return false;

    const DvzGridCell cell = match->cell;
    const uint32_t c = cell.col, r = cell.row;
    const uint32_t last_c = c + cell.col_span - 1, last_r = r + cell.row_span - 1;
    // A spanning panel cannot borrow unused space from the middle of its span for a
    // compressed edge. A title strip owns its side bands independently of the columns.
    const bool strip = _scene_panel_title_only(panel);
    const float left = strip ? own.left_px : sx[c] * demand.col_lo[c];
    const float right = strip ? own.right_px : sx[last_c] * demand.col_hi[last_c];
    const float top = sy[r] * demand.row_lo[r];
    const float bottom = sy[last_r] * demand.row_hi[last_r];
    return left >= own.left_px && right >= own.right_px && top >= own.top_px &&
           bottom >= own.bottom_px && x[last_c] + w[last_c] - x[c] > left + right &&
           y[last_r] + h[last_r] - y[r] > top + bottom;
}



/**
 * Set how a grid resolves its cells and the reserves of its panels.
 *
 * @param grid the grid
 * @param align grid layout mode
 * @return whether the mode was accepted
 */
DvzResult dvz_grid_set_align(DvzGrid* grid, DvzGridAlign align)
{
    if (grid == NULL || grid->figure == NULL ||
        (align != DVZ_GRID_ALIGN_NONE && align != DVZ_GRID_ALIGN_RESERVES))
        return DVZ_ERROR;
    if (grid->align == align)
        return DVZ_OK;
    grid->align = align;
    grid->bands = (DvzGridBands){0};
    grid->held = false;
    grid->release = false;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzGridPanel* attachment = &grid->panels[pi];
        attachment->view_valid = false;
        if (!_grid_align_attached(grid, attachment))
            continue;
        if (align == DVZ_GRID_ALIGN_NONE)
            _scene_panel_set_align_reserve(attachment->panel, NULL);
        // Axis text placement depends on the mode: lay every axis out again.
        _panel_mark_layout_changed(attachment->panel);
    }
    grid->dirty = true;
    _scene_notify_query_input_changed(grid->figure);
    _scene_notify_request_frame(grid->figure);
    return DVZ_OK;
}



/**
 * Return how a grid resolves its cells and panel reserves.
 *
 * @param grid the grid
 * @return grid layout mode
 */
DvzGridAlign dvz_grid_get_align(const DvzGrid* grid)
{
    return grid != NULL && grid->figure != NULL ? grid->align : DVZ_GRID_ALIGN_NONE;
}



/**
 * Return whether a grid resolves aligned bands.
 *
 * @param grid the grid
 * @return whether the grid is live and aligned
 */
bool _scene_grid_is_aligned(const DvzGrid* grid)
{
    return grid != NULL && grid->figure != NULL && grid->align == DVZ_GRID_ALIGN_RESERVES;
}



/**
 * Return whether a panel belongs to an aligned grid.
 *
 * @param panel the panel
 * @return whether the panel's grid is aligned
 */
bool _scene_panel_is_aligned(const DvzPanel* panel)
{
    return panel != NULL && panel->grid != NULL && panel->grid->figure == panel->figure &&
           _scene_grid_is_aligned(panel->grid);
}



/**
 * Place an aligned grid's panels from its bands and apply each panel's edge bands.
 *
 * @param grid the grid
 * @param content_width figure content width in logical pixels
 * @param content_height figure content height in logical pixels
 * @return whether every panel was placed
 */
bool _scene_grid_apply_aligned(DvzGrid* grid, uint32_t content_width, uint32_t content_height)
{
    ANN(grid);
    if (!_scene_grid_is_aligned(grid) || !grid->bands.valid || content_width == 0 ||
        content_height == 0)
        return false;

    float col_starts[DVZ_SCENE_MAX_GRID_COLS] = {0};
    float col_sizes[DVZ_SCENE_MAX_GRID_COLS] = {0};
    float row_starts[DVZ_SCENE_MAX_GRID_ROWS] = {0};
    float row_sizes[DVZ_SCENE_MAX_GRID_ROWS] = {0};
    DvzGridBands effective = grid->bands;
    const DvzGridBands* bands = &effective;
    for (uint32_t pass = 0; pass < 2; pass++)
    {
        if (!_grid_align_axis(
                grid->col_sizes, grid->cols, (float)content_width, grid->margins.left_px,
                grid->margins.right_px, grid->gutter_x_px, bands->col_lo, bands->col_hi,
                0.0f, col_starts, col_sizes, grid->col_band_scale))
            return false;
        if (pass == 0 && !_grid_align_title_bands(grid, col_sizes, &effective))
            break;
    }
    if (!_grid_align_axis(
            grid->row_sizes, grid->rows, (float)content_height, grid->margins.top_px,
            grid->margins.bottom_px, grid->gutter_y_px, bands->row_lo, bands->row_hi,
            GRID_ALIGN_MIN_PLOT_HEIGHT_PX * _grid_align_user_scale(grid), row_starts, row_sizes,
            grid->row_band_scale))
    {
        return false;
    }

    const float scale = _grid_align_user_scale(grid);
    bool ok = true;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        DvzPanel* panel = attachment->panel;
        const DvzGridCell cell = attachment->cell;
        const uint32_t c0 = cell.col;
        const uint32_t c1 = cell.col + cell.col_span - 1;
        const uint32_t r0 = cell.row;
        const uint32_t r1 = cell.row + cell.row_span - 1;
        const float x0 = col_starts[c0];
        const float x1 = col_starts[c1] + col_sizes[c1];
        const float y0 = row_starts[r0];
        const float y1 = row_starts[r1] + row_sizes[r1];
        DvzPanelDesc desc = {
            .x = x0 / (float)content_width,
            .y = y0 / (float)content_height,
            .width = (x1 - x0) / (float)content_width,
            .height = (y1 - y0) / (float)content_height,
        };
        if (!(desc.width > 0.0f) || !(desc.height > 0.0f) ||
            !_scene_panel_set_desc_internal(panel, desc))
        {
            ok = false;
            continue;
        }

        // Geometry bands include padding and user scale; the reserve excludes both.
        const DvzPanelReserve padding = _grid_align_padding(panel);
        DvzPanelReserve applied = {
            .left_px = fmaxf(
                0.0f, grid->col_band_scale[c0] * bands->col_lo[c0] / scale - padding.left_px),
            .right_px = fmaxf(
                0.0f, grid->col_band_scale[c1] * bands->col_hi[c1] / scale - padding.right_px),
            .top_px =
                fmaxf(0.0f, grid->row_band_scale[r0] * bands->row_lo[r0] / scale - padding.top_px),
            .bottom_px = fmaxf(
                0.0f, grid->row_band_scale[r1] * bands->row_hi[r1] / scale - padding.bottom_px),
        };
        // A title strip keeps its own side bands, so its title centres on the cells it spans
        // instead of on the plots of the columns below.
        const bool title_only = _scene_panel_title_only(panel);
        if (title_only)
        {
            DvzPanelReserve need = {0};
            _grid_align_required(grid, attachment, &need);
            applied.left_px = fmaxf(0.0f, need.left_px / scale - padding.left_px);
            applied.right_px = fmaxf(0.0f, need.right_px / scale - padding.right_px);
        }
        bool compressed = (!title_only && (grid->col_band_scale[c0] < 1.0f ||
                                           grid->col_band_scale[c1] < 1.0f)) ||
                          grid->row_band_scale[r0] < 1.0f || grid->row_band_scale[r1] < 1.0f;
        _scene_panel_set_align_reserve(panel, &applied);
        panel->layout_flags = (panel->layout_flags & ~(uint32_t)DVZ_PANEL_LAYOUT_BAND_COMPRESSED) |
                              DVZ_PANEL_LAYOUT_ALIGNED |
                              (compressed ? DVZ_PANEL_LAYOUT_BAND_COMPRESSED : 0u);
    }
    return ok;
}



/**
 * Solve an aligned grid's bands from the latest measurements and place its panels.
 *
 * The first solve sets every band to its content exactly. Later solves grow at once; a band
 * shrinks only when allowed (idle views) and by more than half a pixel. Otherwise the shrink is
 * flagged as pending and one more frame is requested. Bands held by navigation do not shrink and
 * request no frame.
 *
 * @param grid the grid
 * @param allow_shrink whether the grid's views did not move since the previous frame
 * @param grow_only whether only growth is allowed (bounded refine pass)
 */
void _scene_grid_align_solve(DvzGrid* grid, bool allow_shrink, bool grow_only)
{
    if (!_scene_grid_is_aligned(grid))
        return;
    DvzGridBands target = {0};
    _grid_align_target(grid, &target);

    bool pending = false;
    const bool hold = grid->held && !grid->release;
    const bool shrink = allow_shrink && !hold;
    if (!grid->bands.valid)
        grid->bands = target;
    else
    {
        DvzGridBands* bands = &grid->bands;
        for (uint32_t c = 0; c < grid->cols; c++)
        {
            _grid_align_band_step(
                &bands->col_lo[c], target.col_lo[c], shrink, grow_only, &pending);
            _grid_align_band_step(
                &bands->col_hi[c], target.col_hi[c], shrink, grow_only, &pending);
        }
        for (uint32_t r = 0; r < grid->rows; r++)
        {
            _grid_align_band_step(
                &bands->row_lo[r], target.row_lo[r], shrink, grow_only, &pending);
            _grid_align_band_step(
                &bands->row_hi[r], target.row_hi[r], shrink, grow_only, &pending);
        }
    }
    pending = pending && !hold;
    // The release ends once the bands match the content. Later labels are fitted to them again.
    if (!grow_only && !pending)
        grid->release = false;
    _grid_align_budgets(grid);

    uint32_t content_width = 0;
    uint32_t content_height = 0;
    _scene_figure_content_size(grid->figure, &content_width, &content_height);
    (void)_scene_grid_apply_aligned(grid, content_width, content_height);

    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        DvzPanel* panel = attachment->panel;
        if (pending && !grow_only)
            panel->layout_flags |= DVZ_PANEL_LAYOUT_SHRINK_PENDING;
        else if (!grow_only)
            panel->layout_flags &= ~(uint32_t)DVZ_PANEL_LAYOUT_SHRINK_PENDING;
    }
    if (pending && !grow_only)
        _scene_notify_request_frame(grid->figure);
}



/**
 * Check whether any band of an aligned grid is narrower than its content after re-layout.
 *
 * Panels whose content does not fit are flagged with DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW.
 *
 * @param grid the grid
 * @return whether at least one band must grow
 */
bool _scene_grid_align_check(DvzGrid* grid)
{
    if (!_scene_grid_is_aligned(grid) || !grid->bands.valid)
        return false;
    const DvzGridBands* bands = &grid->bands;
    bool grow = false;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        const DvzGridCell cell = attachment->cell;
        DvzPanelReserve need = {0};
        _grid_align_required(grid, attachment, &need);
        const uint32_t c1 = cell.col + cell.col_span - 1;
        const uint32_t r1 = cell.row + cell.row_span - 1;
        const bool sides = !_scene_panel_title_only(attachment->panel);
        bool overflow = (sides && need.left_px > bands->col_lo[cell.col] + GRID_ALIGN_GROW_EPS_PX) ||
                        (sides && need.right_px > bands->col_hi[c1] + GRID_ALIGN_GROW_EPS_PX) ||
                        need.top_px > bands->row_lo[cell.row] + GRID_ALIGN_GROW_EPS_PX ||
                        need.bottom_px > bands->row_hi[r1] + GRID_ALIGN_GROW_EPS_PX;
        DvzPanel* panel = attachment->panel;
        // An infeasible title is diagnostic only. Another guide pass cannot make it fit.
        grow = grow || overflow;
        const float title = _grid_align_title_width(grid, attachment);
        if (title > 0.0f)
        {
            float x, y, w, h, px, py, pw, ph;
            _scene_panel_pixel_rect(panel, &x, &y, &w, &h);
            _scene_panel_plot_pixel_rect(panel, &px, &py, &pw, &ph);
            const float center = px + 0.5f * pw;
            overflow = overflow ||
                       0.5f * title > fminf(center - x, x + w - center) + GRID_ALIGN_GROW_EPS_PX;
        }
        if (overflow)
            panel->layout_flags |= DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW;
        else
            panel->layout_flags &= ~(uint32_t)DVZ_PANEL_LAYOUT_CONTENT_OVERFLOW;
    }
    return grow;
}



/**
 * Return whether any view of an aligned grid moved since the previous solve, and record views.
 *
 * A view moves when the visible data range of one of its axes changes (pan, zoom, domain edit).
 * The first observation of a panel does not count as movement.
 *
 * @param grid the grid
 * @return whether a view moved
 */
bool _scene_grid_align_moving(DvzGrid* grid)
{
    if (!_scene_grid_is_aligned(grid))
        return false;
    bool moving = false;
    for (uint32_t pi = 0; pi < grid->panel_count; pi++)
    {
        DvzGridPanel* attachment = &grid->panels[pi];
        if (!_grid_align_attached(grid, attachment))
            continue;
        const DvzPanel* panel = attachment->panel;
        double view[4] = {0};
        for (uint32_t dim = 0; dim < 2; dim++)
        {
            const DvzAxis* axis = &panel->axes[dim];
            if (axis->panel == panel && axis->measure_visible_valid)
            {
                view[2 * dim + 0] = axis->measure_visible[0];
                view[2 * dim + 1] = axis->measure_visible[1];
            }
        }
        if (attachment->view_valid)
        {
            for (uint32_t i = 0; i < 4; i++)
                moving = moving || view[i] != attachment->view[i];
        }
        for (uint32_t i = 0; i < 4; i++)
            attachment->view[i] = view[i];
        attachment->view_valid = true;
    }
    return moving;
}
