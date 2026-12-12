/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

#include <math.h>

#include "_assertions.h"
#include "_compat.h"
#include "_scene.h"
#include "annotation/prepare_internal.h"
#include "annotation/text_internal.h"
#include "core/generated_visual_policy.h"
#include "datoviz/scene.h"

/**
 * Check one endpoint label's rotated ink envelope against its resolved panel.
 *
 * @param panel owning panel
 * @param visual text visual
 * @param string label text
 * @param markup label markup
 * @param count text item count
 * @param positions item positions in panel-local pixels
 * @param anchors item anchors in text-layout coordinates
 * @param sizes item font sizes
 * @param angles item rotations
 * @param family diagnostic guide family
 * @param report optional diagnostic report
 * @return whether the label fits without shrinking or changing its requested anchor
 */
static bool _guide_label_fits(
    DvzPanel* panel, DvzVisual* visual, const char* string, uint32_t markup, uint32_t count,
    float positions[][3], float anchors[][2], const float* sizes, const float* angles,
    const char* family, DvzDiagnosticReport* report)
{
    if (visual == NULL || !visual->visible || count == 0)
    {
        char message[DVZ_SCENE_DIAGNOSTIC_SIZE] = {0};
        dvz_snprintf(
            message, sizeof(message),
            "guide.label_position.outside_panel: %s endpoint label could not be realized; "
            "the panel may be too small",
            family);
        (void)dvz_diagnostic_report_add(report, message);
        return false;
    }
    uint32_t item = count - 1;
    float spec_size = 0;
    for (uint32_t i = 0; i < count; i++)
        spec_size = fmaxf(spec_size, sizes[i]);
    DvzTextLineBox box = {0};
    if (!_text_visual_measure_line_box_markup(
            panel->figure, visual, string, markup, sizes[item], spec_size, &box))
    {
        // Bitmap renderers have a cell box but no font baseline metrics.
        if (!_text_visual_measure_markup(
                panel->figure, visual, string, markup, sizes[item], spec_size, &box.layout_width,
                &box.layout_height))
        {
            (void)dvz_diagnostic_report_add(report, "guide.label_position.unmeasurable");
            return false;
        }
        box.baseline = box.ascent = box.layout_height;
    }
    float scale = _scene_scale_or_one(panel->figure->user_scale);
    float lx[2] = {
        -anchors[item][0] * box.layout_width * scale,
        (1 - anchors[item][0]) * box.layout_width * scale};
    float ly[2] = {
        (box.baseline - box.ascent - anchors[item][1] * box.layout_height) * scale,
        (box.baseline + box.descent - anchors[item][1] * box.layout_height) * scale};
    float c = cosf(angles[item]), s = sinf(angles[item]);
    float bounds[4] = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (uint32_t x = 0; x < 2; x++)
        for (uint32_t y = 0; y < 2; y++)
        {
            float px = positions[item][0] + c * lx[x] + s * ly[y];
            float py = positions[item][1] - s * lx[x] + c * ly[y];
            bounds[0] = fminf(bounds[0], px);
            bounds[1] = fminf(bounds[1], py);
            bounds[2] = fmaxf(bounds[2], px);
            bounds[3] = fmaxf(bounds[3], py);
        }
    float x = 0, y = 0, width = 0, height = 0;
    _scene_panel_pixel_rect(panel, &x, &y, &width, &height);
    // Keep the existing logical-pixel allowance used by guide ink acceptance checks.
    const float allowance = 0.6f;
    bool fits = isfinite(bounds[0]) && isfinite(bounds[1]) && isfinite(bounds[2]) &&
                isfinite(bounds[3]) && bounds[0] >= -allowance && bounds[1] >= -allowance &&
                bounds[2] <= width + allowance && bounds[3] <= height + allowance;
    if (!fits)
    {
        char message[DVZ_SCENE_DIAGNOSTIC_SIZE] = {0};
        dvz_snprintf(
            message, sizeof(message),
            "guide.label_position.outside_panel: %s label on panel %llu cannot fit its "
            "requested endpoint without clipping; enlarge the panel or shorten the label",
            family, (unsigned long long)panel->id);
        (void)dvz_diagnostic_report_add(report, message);
    }
    return fits;
}



/**
 * Refuse endpoint guides whose resolved label ink cannot fit their panel.
 *
 * @param figure figure with prepared guide text
 * @param report optional diagnostic report
 * @return whether every endpoint label fits; historical centre behavior is unchanged
 */
bool _scene_validate_guide_label_bounds(DvzFigure* figure, DvzDiagnosticReport* report)
{
    ANN(figure);
    bool valid = true;
    for (uint32_t i = 0; i < figure->panel_count; i++)
    {
        DvzPanel* panel = &figure->panels[i];
        DvzAxis* axes[4] = {0};
        uint32_t count = _scene_panel_axis_list(panel, axes);
        for (uint32_t j = 0; j < count; j++)
        {
            DvzAxis* axis = axes[j];
            if (!axis->enabled || axis->label[0] == '\0' ||
                axis->label_position == DVZ_GUIDE_LABEL_POSITION_CENTRE)
                continue;
            valid = _guide_label_fits(
                        panel, axis->text_visual, axis->label, axis->label_markup,
                        axis->text_count, axis->text_positions, axis->text_anchors,
                        axis->text_sizes, axis->text_angles, "axis", report) &&
                    valid;
        }
        for (uint32_t j = 0; j < panel->colorbar_count; j++)
        {
            DvzColorbar* colorbar = panel->colorbars[j];
            if (colorbar == NULL || colorbar->panel != panel || colorbar->title[0] == '\0' ||
                colorbar->title_position == DVZ_GUIDE_LABEL_POSITION_CENTRE)
                continue;
            valid = _guide_label_fits(
                        panel, colorbar->text_visual, colorbar->title, colorbar->title_markup,
                        colorbar->text_count, colorbar->text_positions, colorbar->text_anchors,
                        colorbar->text_sizes, colorbar->text_angles, "colorbar", report) &&
                    valid;
        }
    }
    return valid;
}
