/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene scale                                                                                  */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "datoviz/common/macros.h"
#include "datoviz/common/types.h"
#include "datoviz/scene/types.h"



EXTERN_C_ON

/*************************************************************************************************/
/*  Scales and colormaps                                                                         */
/*************************************************************************************************/

/**
 * Return a scene-owned builtin unit ladder.
 *
 * @param scene the scene
 * @param builtin builtin ladder kind
 * @return the ladder, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzUnitLadder* dvz_unit_ladder_builtin(
    DvzScene* scene, DvzUnitLadderBuiltin builtin);


/**
 * Create a scene-owned custom unit ladder.
 *
 * @param scene the scene
 * @param canonical_unit canonical unit label
 * @return the ladder, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzUnitLadder* dvz_unit_ladder_create(
    DvzScene* scene, const char* canonical_unit);


/**
 * Add one display entry to a custom unit ladder.
 *
 * Duplicate factors or labels are rejected.
 *
 * @param ladder the ladder
 * @param factor display-unit factor in canonical units
 * @param label display unit label
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_unit_ladder_add(DvzUnitLadder* ladder, double factor, const char* label);


/**
 * Clear all entries from a custom unit ladder.
 *
 * Builtin ladders reject this call.
 *
 * @param ladder the ladder
 * @return DVZ_OK when the ladder was cleared, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_unit_ladder_clear(DvzUnitLadder* ladder);


/**
 * Create a scene-owned units object.
 *
 * @param scene the scene
 * @return the units object, or NULL on allocation error
 */
DVZ_EXPORT DvzUnits* dvz_units_create(DvzScene* scene);


/**
 * Create a scene-owned units object using a builtin ladder.
 *
 * @param scene the scene
 * @param builtin builtin ladder kind
 * @param data_to_canonical factor from data coordinates to canonical units
 * @return the units object, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzUnits* dvz_units_builtin(
    DvzScene* scene, DvzUnitLadderBuiltin builtin, double data_to_canonical);


/**
 * Set the factor from data coordinates to canonical units.
 *
 * @param units the units object
 * @param factor finite positive conversion factor
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_units_set_data_to_canonical(DvzUnits* units, double factor);


/**
 * Attach a ladder to a units object.
 *
 * @param units the units object
 * @param ladder the display ladder
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_units_set_ladder(DvzUnits* units, DvzUnitLadder* ladder);


/**
 * Set the unit display mode.
 *
 * @param units the units object
 * @param mode display mode
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_units_set_display_mode(DvzUnits* units, DvzUnitDisplayMode mode);


/**
 * Force a display label for fixed display mode.
 *
 * @param units the units object
 * @param label ladder entry label
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_units_set_fixed_label(DvzUnits* units, const char* label);


/**
 * Return a scene-owned builtin datetime format.
 *
 * @param scene the scene
 * @param builtin builtin datetime format kind
 * @return the format, or NULL on validation/allocation error
 */
DVZ_EXPORT DvzDateTimeFormat* dvz_datetime_format_builtin(
    DvzScene* scene, DvzDateTimeBuiltin builtin);


/**
 * Create a scene-owned datetime format.
 *
 * @param scene the scene
 * @return the datetime format, or NULL on allocation error
 */
DVZ_EXPORT DvzDateTimeFormat* dvz_datetime_format_create(DvzScene* scene);


/**
 * Set the timezone used by a datetime format.
 *
 * The first v0.4 slice supports only UTC.
 *
 * @param format the datetime format
 * @param timezone timezone name
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_datetime_format_timezone(
    DvzDateTimeFormat* format, const char* timezone);


/**
 * Set the formatting rule for a calendar interval.
 *
 * @param format the datetime format
 * @param interval interval kind
 * @param strftime_format C strftime-compatible format
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_datetime_format_rule(
    DvzDateTimeFormat* format, DvzTimeInterval interval, const char* strftime_format);


/**
 * Return the default format descriptor.
 *
 * @return default format descriptor
 */
DVZ_EXPORT DvzFormatDesc dvz_format_desc(void);


/**
 * Return the default scale descriptor.
 *
 * @return default scale descriptor
 */
DVZ_EXPORT DvzScaleDesc dvz_scale_desc(void);


/**
 * Create a scene-owned scale object.
 *
 * @param scene the scene
 * @param desc the scale descriptor, or NULL for defaults
 * @return the scale
 */
DVZ_EXPORT DvzScale* dvz_scale(DvzScene* scene, const DvzScaleDesc* desc);


/**
 * Return the scene-local identity of a scale.
 *
 * @param scale the scale
 * @return the scene-local identity, or DVZ_ID_NONE when scale is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_scale_id(const DvzScale* scale);


/**
 * Destroy a scale object.
 *
 * @param scale the scale
 */
DVZ_EXPORT void dvz_scale_destroy(DvzScale* scale);


/**
 * Set the semantic domain on a scale.
 *
 * Invalid ranges are ignored and leave the previous domain unchanged.
 *
 * @param scale the scale
 * @param min the domain minimum
 * @param max the domain maximum
 * @return DVZ_OK when the domain was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_set_domain(DvzScale* scale, double min, double max);


/**
 * Copy the semantic domain from a scale.
 *
 * Returns false when the scale is invalid or no explicit domain has been set.
 *
 * @param scale the scale
 * @param out_min domain minimum
 * @param out_max domain maximum
 * @return true when an explicit domain was copied
 */
DVZ_EXPORT bool dvz_scale_domain(const DvzScale* scale, double* out_min, double* out_max);


/**
 * Set the current visible range on a scale.
 *
 * Invalid ranges are ignored and leave the previous range unchanged.
 *
 * @param scale the scale
 * @param min the view-range minimum
 * @param max the view-range maximum
 * @return DVZ_OK when the view range was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_set_view_range(DvzScale* scale, double min, double max);


/**
 * Copy the current visible range from a scale.
 *
 * Returns false when the scale is invalid or no explicit view range has been set.
 *
 * @param scale the scale
 * @param out_min view-range minimum
 * @param out_max view-range maximum
 * @return true when an explicit view range was copied
 */
DVZ_EXPORT bool dvz_scale_view_range(const DvzScale* scale, double* out_min, double* out_max);


/**
 * Bind a colormap to a scale.
 *
 * Passing NULL clears the binding. Invalid scale handles are ignored.
 *
 * @param scale the scale
 * @param colormap the colormap
 * @return DVZ_OK when the colormap binding was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_set_colormap(DvzScale* scale, DvzColormap* colormap);


/**
 * Override shared formatting policy on a scale.
 *
 * Passing NULL clears the override. Invalid descriptors are ignored.
 *
 * @param scale the scale
 * @param format the format descriptor, or NULL to clear the override
 * @return DVZ_OK when the format was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_set_format(DvzScale* scale, const DvzFormatDesc* format);


/**
 * Replace retained categorical entries on a scale.
 *
 * Entries are valid only on categorical scales. Passing NULL or count=0 clears explicit entries
 * and restores palette-index fallback for categorical mapping.
 *
 * @param scale the scale
 * @param categories category entry array, or NULL to clear
 * @param count the number of category entries
 * @return DVZ_OK when the category table was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_set_categories(
    DvzScale* scale, const DvzScaleCategory* categories, uint32_t count);


/**
 * Return the number of retained categorical entries on a scale.
 *
 * @param scale the scale
 * @return category count, or 0 when the scale is invalid or has no explicit categories
 */
DVZ_EXPORT uint32_t dvz_scale_category_count(const DvzScale* scale);


/**
 * Copy one retained categorical entry from a scale.
 *
 * The copied label pointer, when non-NULL, points to scale-owned storage and remains valid until
 * the scale categories are changed or the scale is destroyed.
 *
 * @param scale the scale
 * @param index category index
 * @param out copied category descriptor
 * @return true when a category was copied
 */
DVZ_EXPORT bool
dvz_scale_category(const DvzScale* scale, uint32_t index, DvzScaleCategory* out);


/**
 * Update or append retained categorical entries on a scale.
 *
 * Entries are valid only on categorical scales. Existing entries with matching category ids are
 * replaced in place. New entries are appended. Duplicate ids in the input batch are rejected.
 *
 * @param scale the scale
 * @param categories category entry array
 * @param count the number of category entries
 * @return DVZ_OK when the category table was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_update_categories(
    DvzScale* scale, const DvzScaleCategory* categories, uint32_t count);


/**
 * Remove retained categorical entries from a scale.
 *
 * Entries are valid only on categorical scales. Missing ids are ignored.
 *
 * @param scale the scale
 * @param ids category ids to remove
 * @param count the number of ids
 * @return DVZ_OK when the category table was updated, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_scale_remove_categories(
    DvzScale* scale, const DvzCategoryId* ids, uint32_t count);


/**
 * Create a scene-owned colormap object.
 *
 * @param scene the scene
 * @param desc the colormap descriptor, or NULL for defaults
 * @return the colormap
 */
DVZ_EXPORT DvzColormap* dvz_colormap(DvzScene* scene, const DvzColormapDesc* desc);


/**
 * Return the scene-local identity of a colormap.
 *
 * @param colormap the colormap
 * @return the scene-local identity, or DVZ_ID_NONE when colormap is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_colormap_id(const DvzColormap* colormap);


/**
 * Return the default colormap descriptor.
 *
 * @return default colormap descriptor
 */
DVZ_EXPORT DvzColormapDesc dvz_colormap_desc(void);


/**
 * Create a scene-owned built-in colormap object.
 *
 * @param scene the scene
 * @param builtin the built-in colormap selector
 * @return the colormap
 */
DVZ_EXPORT DvzColormap* dvz_colormap_builtin(
    DvzScene* scene, DvzBuiltinColormap builtin);


/**
 * Create a scene-owned custom LUT colormap.
 *
 * The color array is copied. Samples use linear interpolation between neighboring entries after
 * mapping the normalized scalar coordinate to [0, count - 1].
 *
 * @param scene the scene
 * @param label optional colormap label
 * @param colors RGBA8 lookup table
 * @param count number of colors in the lookup table
 * @return the colormap, or NULL on error
 */
DVZ_EXPORT DvzColormap* dvz_colormap_custom(
    DvzScene* scene, const char* label, const DvzColor* colors, uint32_t count);


/**
 * Sample a scene-owned colormap at a normalized coordinate.
 *
 * @param colormap the colormap, or NULL for grayscale fallback
 * @param t normalized scalar coordinate
 * @param out the output RGBA color
 * @return true when a color was written
 */
DVZ_EXPORT bool dvz_colormap_sample(const DvzColormap* colormap, double t, DvzColor* out);


/**
 * Sample a built-in colormap at a normalized coordinate.
 *
 * @param builtin the built-in colormap selector
 * @param t normalized scalar coordinate
 * @param out the output RGBA color
 * @return true when a color was written
 */
DVZ_EXPORT bool dvz_colormap_builtin_sample(
    DvzBuiltinColormap builtin, double t, DvzColor* out);


/**
 * Destroy a colormap object.
 *
 * @param colormap the colormap
 */
DVZ_EXPORT void dvz_colormap_destroy(DvzColormap* colormap);


/**
 * Set custom color stops on a colormap.
 *
 * `stops` must contain `count` entries and must not be NULL unless `count` is zero. The stop array
 * is copied before return. Passing zero entries clears custom stops and restores the built-in or
 * default mapping policy.
 *
 * @param colormap the colormap
 * @param stops the color stops
 * @param count the number of stops
 * @return DVZ_OK when the stops were accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colormap_set_stops(
    DvzColormap* colormap, const DvzColormapStop* stops, uint32_t count);


/**
 * Set the diverging center on a colormap.
 *
 * Invalid colormap handles are ignored.
 *
 * @param colormap the colormap
 * @param center the semantic center value
 * @return DVZ_OK when the center was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colormap_set_center(DvzColormap* colormap, double center);



/*************************************************************************************************/
/*  Colorbars                                                                                    */
/*************************************************************************************************/

/**
 * Return the default colorbar descriptor.
 *
 * @return default colorbar descriptor
 */
DVZ_EXPORT DvzColorbarDesc dvz_colorbar_desc(void);


/**
 * Return the default explicit colorbar tick descriptor.
 *
 * @return default explicit colorbar tick descriptor
 */
DVZ_EXPORT DvzColorbarTicks dvz_colorbar_ticks(void);


/**
 * Initialize a colorbar plan descriptor for an exact, flat lookup table.
 *
 * @return default descriptor with no rows
 */
DVZ_EXPORT DvzColorbarPlan dvz_colorbar_plan(void);


/**
 * Replace the ramp and ticks with an owned plan, or restore automatic ticks and ramp with NULL.
 *
 * Positions are fractions of the body before inversion. Set the plan again after a scale change.
 * Legacy explicit tick setters are unavailable while a plan is attached.
 *
 * @param colorbar the colorbar
 * @param plan validated and copied before return, or NULL to reset
 * @return DVZ_OK on success or DVZ_ERROR with the previous plan unchanged
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_plan(DvzColorbar* colorbar, const DvzColorbarPlan* plan);


/**
 * Read the last realized colorbar body in panel-local pixels, excluding extension ends.
 *
 * @param colorbar the retained colorbar
 * @param out_rect output rectangle with origin at the top left
 * @return true for current realized geometry, false before drawing or after invalidation
 */
DVZ_EXPORT bool dvz_colorbar_body_rect_px(const DvzColorbar* colorbar, DvzRect* out_rect);


/**
 * Create a panel-attached colorbar bound to a scale.
 *
 * @param panel the panel
 * @param scale the scale
 * @param desc the colorbar descriptor, or NULL for defaults
 * @return the colorbar
 */
DVZ_EXPORT DvzColorbar* dvz_colorbar(
    DvzPanel* panel, DvzScale* scale, const DvzColorbarDesc* desc);


/**
 * Return the scene-local identity of a colorbar.
 *
 * @param colorbar the colorbar
 * @return the scene-local identity, or DVZ_ID_NONE when colorbar is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_colorbar_id(const DvzColorbar* colorbar);


/**
 * Destroy a colorbar.
 *
 * @param colorbar the colorbar
 */
DVZ_EXPORT void dvz_colorbar_destroy(DvzColorbar* colorbar);


/**
 * Override formatting policy on a colorbar.
 *
 * @param colorbar the colorbar
 * @param format the format descriptor, or NULL to clear the override
 * @return DVZ_OK when the format was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_format(
    DvzColorbar* colorbar, const DvzFormatDesc* format);


/**
 * Set the colorbar orientation.
 *
 * @param colorbar the colorbar
 * @param orientation the orientation
 * @return DVZ_OK when the orientation was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_orientation(
    DvzColorbar* colorbar, DvzColorbarOrientation orientation);


/**
 * Set the colorbar panel-edge anchor.
 *
 * Panel-left and panel-right anchors use vertical orientation. Panel-top and panel-bottom anchors
 * use horizontal orientation.
 *
 * @param colorbar the colorbar
 * @param anchor the panel-edge anchor
 * @return DVZ_OK when the anchor was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_anchor(DvzColorbar* colorbar, DvzSceneAnchor anchor);


/**
 * Update colorbar layout and placement parameters.
 *
 * The descriptor updates orientation, placement mode, anchor, reserve size, geometry gaps, explicit
 * detached placement, colorbar flags, and title when a non-NULL title is supplied. Attached
 * colorbar anchors must match the requested orientation.
 *
 * @param colorbar the colorbar
 * @param desc layout descriptor
 * @return DVZ_OK when the layout was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_layout(DvzColorbar* colorbar, const DvzColorbarDesc* desc);


/**
 * Set explicit tick positions and optional labels for one colorbar.
 *
 * Tick values are scalar-domain values. Labels are copied when supplied; when labels is NULL,
 * colorbar formatting is used.
 *
 * @param colorbar the colorbar
 * @param ticks explicit tick descriptor
 * @return DVZ_OK when the explicit ticks were stored, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_ticks(
    DvzColorbar* colorbar, const DvzColorbarTicks* ticks);


/**
 * Clear explicit tick positions and labels for one colorbar.
 *
 * @param colorbar the colorbar
 * @return DVZ_OK when the colorbar was updated, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_clear_ticks(DvzColorbar* colorbar);


/**
 * Set the colorbar title.
 *
 * @param colorbar the colorbar
 * @param title the title, or NULL to clear
 * @return DVZ_OK when the title was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_title(DvzColorbar* colorbar, const char* title);


/**
 * Set the markup of the colorbar title.
 *
 * With `DVZ_TEXT_MARKUP_MATHTEXT`, `$...$` segments of the title are drawn as formulas and the
 * title lane uses the measured formula box. Tick labels always stay plain text.
 *
 * @param colorbar the colorbar
 * @param markup the title markup
 * @return DVZ_OK when the markup was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_colorbar_set_title_markup(DvzColorbar* colorbar, DvzTextMarkup markup);


/**
 * Place a colorbar title at the physical start, centre or end of its ramp.
 *
 * Start is left for horizontal ramps and bottom for vertical ramps.
 *
 * @param colorbar the colorbar
 * @param position the title position; centre is the default
 * @return DVZ_OK on success, DVZ_ERROR for a null handle or invalid position
 */
DVZ_EXPORT DvzResult
dvz_colorbar_set_title_position(DvzColorbar* colorbar, DvzGuideLabelPosition position);


/**
 * Read a colorbar title position without changing the guide.
 *
 * @param colorbar the colorbar
 * @param out_position output position
 * @return DVZ_OK on success, DVZ_ERROR for a null argument
 */
DVZ_EXPORT DvzResult
dvz_colorbar_get_title_position(const DvzColorbar* colorbar, DvzGuideLabelPosition* out_position);


/**
 * Set the reading direction while retaining the physical title position.
 *
 * Forward reads left-to-right or bottom-to-top. Reverse reads top-to-bottom on vertical bars.
 * Changing a reversed bar to horizontal requires restoring forward direction first.
 *
 * @param colorbar the attached or detached colorbar
 * @param direction the title direction
 * @return DVZ_OK on success, DVZ_ERROR for invalid arguments or orientation
 */
DVZ_EXPORT DvzResult
dvz_colorbar_set_title_direction(DvzColorbar* colorbar, DvzColorbarTitleDirection direction);


/**
 * Read the direction of a colorbar title.
 *
 * @param colorbar the attached or detached colorbar
 * @param out_direction output direction
 * @return DVZ_OK on success, DVZ_ERROR for null arguments
 */
DVZ_EXPORT DvzResult dvz_colorbar_get_title_direction(
    const DvzColorbar* colorbar, DvzColorbarTitleDirection* out_direction);



/*************************************************************************************************/
/*  Legends                                                                                      */
/*************************************************************************************************/

/**
 * Return the default legend descriptor.
 *
 * @return default legend descriptor
 */
DVZ_EXPORT DvzLegendDesc dvz_legend_desc(void);


/**
 * Create a panel-attached legend bound to a categorical scale.
 *
 * @param panel the panel
 * @param scale the categorical scale
 * @param desc the legend descriptor, or NULL for defaults
 * @return the legend
 */
DVZ_EXPORT DvzLegend* dvz_legend(
    DvzPanel* panel, DvzScale* scale, const DvzLegendDesc* desc);


/**
 * Return the scene-local identity of a legend.
 *
 * @param legend the legend
 * @return the scene-local identity, or DVZ_ID_NONE when legend is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_legend_id(const DvzLegend* legend);


/**
 * Destroy a legend.
 *
 * @param legend the legend
 */
DVZ_EXPORT void dvz_legend_destroy(DvzLegend* legend);


/**
 * Update legend layout and placement parameters.
 *
 * @param legend the legend
 * @param desc layout descriptor
 * @return DVZ_OK when the layout was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_legend_set_layout(DvzLegend* legend, const DvzLegendDesc* desc);


/**
 * Set the legend title.
 *
 * @param legend the legend
 * @param title the title, or NULL to clear
 * @return DVZ_OK when the title was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_legend_set_title(DvzLegend* legend, const char* title);


/**
 * Set the markup of the legend title.
 *
 * @param legend the legend
 * @param markup the title markup
 * @return DVZ_OK when the markup was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_legend_set_title_markup(DvzLegend* legend, DvzTextMarkup markup);


/**
 * Set the markup of one legend entry label.
 *
 * Entries are the categories of the legend's categorical scale. Up to one markup per category
 * is stored; entries without one stay plain.
 *
 * @param legend the legend
 * @param id the category id
 * @param markup the entry markup
 * @return DVZ_OK when the markup was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult
dvz_legend_set_entry_markup(DvzLegend* legend, DvzCategoryId id, DvzTextMarkup markup);


/**
 * Highlight one categorical legend entry.
 *
 * This is presentation state only: the bound scale category color and label are unchanged.
 *
 * @param legend the legend
 * @param id category id to highlight
 * @return DVZ_OK when the highlight state was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_legend_set_highlight(DvzLegend* legend, DvzCategoryId id);


/**
 * Clear all highlighted categorical legend entries.
 *
 * @param legend the legend
 * @return DVZ_OK when the highlight state was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult dvz_legend_clear_highlight(DvzLegend* legend);


/**
 * Highlight multiple categorical legend entries.
 *
 * This is presentation state only: the bound scale category colors and labels are unchanged.
 *
 * @param legend the legend
 * @param ids category ids to highlight
 * @param count number of highlighted category ids
 * @return DVZ_OK when the highlight state was accepted, DVZ_ERROR on error
 */
DVZ_EXPORT DvzResult
dvz_legend_set_highlights(DvzLegend* legend, const DvzCategoryId* ids, uint32_t count);



/*************************************************************************************************/
/*  Visual scale bindings                                                                        */
/*************************************************************************************************/

/**
 * Bind a scene-owned scale to a named visual slot.
 *
 * Visual scale slots are semantic attribute names. Point and pixel visuals accept the `"color"`
 * slot with a continuous scale when their `"color"` attribute format is
 * `DVZ_VISUAL_ATTR_FORMAT_SCALAR_F32`. Image and volume visuals use `"color"` for continuous
 * sampled fields. Labels visuals and label-volume render modes use `"labels"` with a categorical
 * scale.
 *
 * @param visual the visual
 * @param slot_name the semantic slot name
 * @param scale the scale, or NULL to clear the binding
 * @return 0 on success, -1 on error
 */
DVZ_EXPORT DvzResult
dvz_visual_set_scale(DvzVisual* visual, const char* slot_name, const DvzScale* scale);


EXTERN_C_OFF
