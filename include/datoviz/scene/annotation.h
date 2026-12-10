/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene annotation                                                                             */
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
/*  Annotations                                                                                  */
/*************************************************************************************************/

/**
 * Return the default annotation descriptor.
 *
 * @return default annotation descriptor
 */
DVZ_EXPORT DvzAnnotationDesc dvz_annotation_desc(void);


/**
 * Return the default label annotation descriptor.
 *
 * @return default label descriptor
 */
DVZ_EXPORT DvzLabelDesc dvz_label_desc(void);


/**
 * Return the default scale-bar annotation descriptor.
 *
 * @return default scale-bar descriptor
 */
DVZ_EXPORT DvzScaleBarDesc dvz_scale_bar_desc(void);


/**
 * Return a visible title descriptor with automatic reserve and a six-pixel gap.
 *
 * @return default title descriptor
 */
DVZ_EXPORT DvzPanelTitleDesc dvz_panel_title_desc(void);


/**
 * Create the panel's single retained, top-centered title.
 *
 * Text is copied and must fit the annotation text limit. Line feeds start new lines, each aligned
 * like the title and advanced by 1.2 times the font size; carriage returns are refused. Zero
 * reserve selects a font-size- and line-count-aware default, so extra lines grow the top band.
 * The title is fixed to the panel and never depth-tested.
 *
 * @param panel owning panel
 * @param desc title descriptor, or NULL for defaults
 * @return scene-owned title, or NULL on invalid input or an existing title
 */
DVZ_EXPORT DvzPanelTitle* dvz_panel_title(DvzPanel* panel, const DvzPanelTitleDesc* desc);


/**
 * Return a title's stable guide identity.
 *
 * @param title title handle
 * @return guide identity, or DVZ_ID_NONE for an invalid or destroyed title
 */
DVZ_EXPORT DvzId dvz_panel_title_id(const DvzPanelTitle* title);


/**
 * Copy a replacement title string without changing its identity.
 *
 * @param title title handle
 * @param text new text, or NULL for an empty title
 * @return DVZ_OK on success, DVZ_ERROR for invalid input
 */
DVZ_EXPORT DvzResult dvz_panel_title_set_text(DvzPanelTitle* title, const char* text);


/**
 * Replace title text style and refresh its automatic reserve.
 *
 * @param title title handle
 * @param style same-scene text style, or NULL for the title defaults
 * @return DVZ_OK on success, DVZ_ERROR for invalid input
 */
DVZ_EXPORT DvzResult dvz_panel_title_set_style(DvzPanelTitle* title, const DvzTextStyle* style);


/**
 * Replace the title's reserve lower bound and panel-edge gap.
 *
 * @param title title handle
 * @param reserve_px nonnegative logical-pixel reserve; zero selects automatic sizing
 * @param gap_px nonnegative logical-pixel top and bottom gap
 * @return DVZ_OK on success, DVZ_ERROR for invalid input
 */
DVZ_EXPORT DvzResult
dvz_panel_title_set_layout(DvzPanelTitle* title, float reserve_px, float gap_px);


/**
 * Show or hide a title while retaining its layout reserve.
 *
 * @param title title handle
 * @param visible whether the title is rendered and queryable
 * @return DVZ_OK on success, DVZ_ERROR for an invalid title
 */
DVZ_EXPORT DvzResult dvz_panel_title_set_visible(DvzPanelTitle* title, bool visible);


/**
 * Remove a title, its generated text and its reserve contribution.
 *
 * @param title title handle, or NULL
 */
DVZ_EXPORT void dvz_panel_title_destroy(DvzPanelTitle* title);


/**
 * Create a retained annotation object attached to a panel.
 *
 * @param panel the panel
 * @param desc the annotation descriptor
 * @return the annotation
 */
DVZ_EXPORT DvzAnnotation* dvz_annotation(DvzPanel* panel, const DvzAnnotationDesc* desc);


/**
 * Return the scene-local identity of an annotation.
 *
 * @param annotation the annotation
 * @return the scene-local identity, or DVZ_ID_NONE when annotation is NULL or destroyed
 */
DVZ_EXPORT DvzId dvz_annotation_id(const DvzAnnotation* annotation);


/**
 * Create a retained label annotation attached to a panel.
 *
 * @param panel the panel
 * @param desc the label descriptor
 * @return the annotation
 */
DVZ_EXPORT DvzAnnotation* dvz_annotation_label(DvzPanel* panel, const DvzLabelDesc* desc);


/**
 * Set the style of a retained annotation.
 *
 * @param annotation the annotation
 * @param style text style, or NULL for defaults
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_annotation_set_style(
    DvzAnnotation* annotation, const DvzTextStyle* style);


/**
 * Set the placement policy of a retained annotation.
 *
 * @param annotation the annotation
 * @param placement text placement, or NULL for defaults
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_annotation_set_placement(
    DvzAnnotation* annotation, const DvzTextPlacement* placement);


/**
 * Create a retained scale bar attached to a panel.
 *
 * `DvzScaleBar` is a typed alias for the retained annotation object returned here. Pass NULL for
 * the default descriptor. Destroy it with `dvz_annotation_destroy((DvzAnnotation*)scalebar)`.
 *
 * @param panel the panel
 * @param desc the scale-bar descriptor, or NULL for defaults
 * @return the scale bar
 */
DVZ_EXPORT DvzScaleBar* dvz_scale_bar(DvzPanel* panel, const DvzScaleBarDesc* desc);


/**
 * Set the data dimension measured by a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param dim dimension
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_dimension(DvzScaleBar* scalebar, DvzDim dim);


/**
 * Set the panel anchor of a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param anchor panel anchor
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_anchor(DvzScaleBar* scalebar, DvzSceneAnchor anchor);


/**
 * Attach numeric units to a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param units units object
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_units(DvzScaleBar* scalebar, DvzUnits* units);


/**
 * Attach duration units to a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param duration_units duration units object
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_duration_units(DvzScaleBar* scalebar, DvzUnits* duration_units);


/**
 * Set the label style of a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param style label style, or NULL for defaults
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_label_style(DvzScaleBar* scalebar, const DvzTextStyle* style);


/**
 * Set the label placement policy of a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param placement label placement, or NULL for defaults
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_placement(
    DvzScaleBar* scalebar, const DvzTextPlacement* placement);


/**
 * Override formatting policy on a retained scale bar.
 *
 * @param scalebar the scale bar
 * @param format the format descriptor, or NULL to clear the override
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_scale_bar_set_format(DvzScaleBar* scalebar, const DvzFormatDesc* format);


/**
 * Destroy a retained annotation object.
 *
 * Also destroys typed annotation aliases such as `DvzScaleBar` after casting to `DvzAnnotation*`.
 *
 * @param annotation the annotation
 */
DVZ_EXPORT void dvz_annotation_destroy(DvzAnnotation* annotation);


/**
 * Override formatting policy on an annotation.
 *
 * @param annotation the annotation
 * @param format the format descriptor, or NULL to clear the override
 * @return 0 on success, -1 on validation error
 */
DVZ_EXPORT DvzResult dvz_annotation_set_format(
    DvzAnnotation* annotation, const DvzFormatDesc* format);


EXTERN_C_OFF
