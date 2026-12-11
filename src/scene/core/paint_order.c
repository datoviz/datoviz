/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene panel paint order                                                                      */
/*************************************************************************************************/

/* A SOURCE panel routes its data attachments into the existing ordered paint pass, so opaque
 * and blended visuals composite in one (z_layer, insertion) source-over order without depth.
 * The policy is resolved per attachment: visuals are never mutated, and one visual attached to
 * PHASED and SOURCE panels follows each panel's policy there. */



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>

#include "_assertions.h"
#include "_log.h"
#include "_scene.h"
#include "core/scene_notify_internal.h"
#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return whether a panel's SOURCE paint order admits one attachment.
 *
 * Plain attachments, generated data defaults and annotation guides carry an authored z_layer and
 * join the ordered pass. Panel background and grid keep drawing below it; axis marks and text,
 * borders, colorbars, legends, scalebars, overlay cards and bounds keep drawing above it.
 *
 * @param panel the panel owning the attachment
 * @param attach the attachment
 * @return whether the attachment draws in the panel's ordered paint pass
 */
bool _scene_panel_attach_joins_source_order(const DvzPanel* panel, const DvzPanelAttach* attach)
{
    if (panel == NULL || attach == NULL || panel->paint_order != DVZ_PANEL_PAINT_ORDER_SOURCE)
        return false;
    if (!attach->has_generated_role)
        return true;
    switch (attach->generated_role)
    {
    case DVZ_GENERATED_VISUAL_DATA_DEFAULT:
    case DVZ_GENERATED_VISUAL_GUIDE_LINE:
    case DVZ_GENERATED_VISUAL_GUIDE_FILL:
    case DVZ_GENERATED_VISUAL_GUIDE_OUTLINE:
        return true;
    default:
        return false;
    }
}



/**
 * Resolve the SOURCE paint participation of every attachment of a panel.
 *
 * @param panel the panel
 */
void _scene_panel_refresh_paint_order(DvzPanel* panel)
{
    if (panel == NULL)
        return;
    for (uint32_t i = 0; i < panel->visual_count; i++)
        panel->visuals[i].source_paint =
            _scene_panel_attach_joins_source_order(panel, &panel->visuals[i]);
}



/**
 * Select how a panel orders the visuals it draws.
 *
 * @param panel the panel
 * @param order the panel paint order
 * @return DVZ_OK on success, DVZ_ERROR on an invalid order
 */
DvzResult dvz_panel_set_paint_order(DvzPanel* panel, DvzPanelPaintOrder order)
{
    if (panel == NULL)
        return DVZ_ERROR;
    if (order != DVZ_PANEL_PAINT_ORDER_PHASED && order != DVZ_PANEL_PAINT_ORDER_SOURCE)
    {
        log_error("dvz_panel_set_paint_order: unknown paint order %d", (int)order);
        return DVZ_ERROR;
    }
    if (panel->paint_order == order)
        return DVZ_OK;
    panel->paint_order = order;
    _scene_panel_refresh_paint_order(panel);
    _scene_notify_request_frame(panel->figure);
    return DVZ_OK;
}



/**
 * Return how a panel orders the visuals it draws.
 *
 * @param panel the panel
 * @return the panel paint order, PHASED when panel is NULL
 */
DvzPanelPaintOrder dvz_panel_paint_order(const DvzPanel* panel)
{
    return panel != NULL ? panel->paint_order : DVZ_PANEL_PAINT_ORDER_PHASED;
}
