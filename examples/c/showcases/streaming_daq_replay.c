/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

// Private bridge for the Python showcase. Keep threads, atomics and the queue opaque.
#include "streaming_daq_model.h"

#include "_alloc.h"
#include "datoviz/common/macros.h"


/** Borrow both rings until close. Reject a Python layout that no longer matches C. */
DVZ_EXPORT DaqModel* daq_replay_open(
    uint32_t channels, uint32_t samples, uint32_t rate, float** values, uint8_t** events)
{
    DaqConfig config = daq_config_default();
    if (channels != config.channel_count || samples != config.display_sample_count ||
        rate != config.sample_rate_hz || values == NULL || events == NULL)
        return NULL;

    DaqModel* model = (DaqModel*)dvz_calloc(1, sizeof(DaqModel));
    if (model == NULL)
        return NULL;
    if (!daq_model_init(model, &config) || !daq_model_prefill(model))
    {
        daq_model_destroy(model);
        dvz_free(model);
        return NULL;
    }
    *values = model->display_values;
    *events = model->display_events;
    return model;
}


/** Return the absolute sample clock, including the initial history. Zero signals failure. */
DVZ_EXPORT uint64_t daq_replay_advance(DaqModel* model, uint32_t count)
{
    DaqDirtyRanges dirty = {0};
    if (model == NULL || (count > 0 && !daq_model_advance(model, count, &dirty)))
        return 0;
    return model->next_expected_sample;
}


DVZ_EXPORT void daq_replay_close(DaqModel* model)
{
    daq_model_destroy(model);
    dvz_free(model);
}
