/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*
 * Print the host layout of the records probed by the WASM module, as JSON.
 *
 * Build and run from the repository root (tools/check_wasm_view3d.py does this):
 *   cc -std=c11 -Iinclude tools/wasm_layout_probe_native.c -o probe
 */

#include <stdio.h>

#include "../src/wasm/scene_api_layout.h"



int main(void)
{
    printf("{\"abi\": \"host\", \"pointer_size\": %u, \"records\": [", (unsigned)sizeof(void*));
    for (uint32_t r = 0; r < DVZ_WASM_LAYOUT_RECORD_COUNT; r++)
    {
        const DvzWasmLayoutRecord* record = &DVZ_WASM_LAYOUT_RECORDS[r];
        printf(
            "%s{\"name\": \"%s\", \"size\": %u, \"align\": %u, \"fields\": [", r == 0 ? "" : ", ",
            record->name, record->size, record->align);
        for (uint32_t f = 0; f < record->field_count; f++)
        {
            printf(
                "%s{\"name\": \"%s\", \"offset\": %u, \"size\": %u}", f == 0 ? "" : ", ",
                record->fields[f].name, record->fields[f].offset, record->fields[f].size);
        }
        printf("]}");
    }
    printf("]}\n");
    return 0;
}
