/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene-call codec internals shared by the session and the generated code                      */
/*************************************************************************************************/

#ifndef DVZ_HEADER_SCENE_CALLS_INTERNAL
#define DVZ_HEADER_SCENE_CALLS_INTERNAL



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_SC_COUNT(a)    (sizeof(a) / sizeof((a)[0]))
#define DVZ_SC_NULL_OFFSET UINT64_MAX
#define DVZ_SC_ANY_SIZE    UINT64_MAX
#define DVZ_SC_ERROR_SIZE  256

/* Object type codes; the generated code checks them against spec/bindings/scene_calls.yml. */
typedef enum
{
    DVZ_SC_OBJ_NONE = 0,
    DVZ_SC_OBJ_SCENE = 1,
    DVZ_SC_OBJ_FIGURE = 2,
    DVZ_SC_OBJ_PANEL = 3,
    DVZ_SC_OBJ_AXIS = 4,
    DVZ_SC_OBJ_PANEL_TITLE = 5,
    DVZ_SC_OBJ_FONT = 6,
    DVZ_SC_OBJ_TEXT = 7,
    DVZ_SC_OBJ_VISUAL = 8,
    DVZ_SC_OBJ_COUNT,
} DvzScObjectType;

typedef enum
{
    DVZ_SC_CLASS_BIND_SCENE,
    DVZ_SC_CLASS_CREATE,
    DVZ_SC_CLASS_GET_OR_CREATE,
    DVZ_SC_CLASS_SETTER,
    DVZ_SC_CLASS_DATA,
    DVZ_SC_CLASS_DESTROY,
} DvzScCallClass;

/* Decode modes: validate against a virtual object table, apply to the scene, or re-encode. */
typedef enum
{
    DVZ_SC_MODE_VALIDATE,
    DVZ_SC_MODE_APPLY,
    DVZ_SC_MODE_REENCODE,
} DvzScMode;

typedef enum
{
    DVZ_SC_CREATE_NEW,
    DVZ_SC_CREATE_OR_EXISTING,
    DVZ_SC_CREATE_SCENE,
} DvzScCreateMode;



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzScLimits DvzScLimits;
typedef struct DvzScTable DvzScTable;
typedef struct DvzScWriter DvzScWriter;
typedef struct DvzScReader DvzScReader;

struct DvzScLimits
{
    uint32_t max_objects;
    uint64_t max_packet_bytes;
    uint64_t max_arena_bytes;
    uint64_t max_string_bytes;
    uint32_t max_records;
    uint64_t max_struct_array_items;
};

/* Object table: index id - 1. */
struct DvzScTable
{
    uint32_t count;
    uint32_t capacity;
    uint8_t* type;
    uint8_t* alive;
    uint32_t* subtype;
    void** ptr;
};

/* Packet writer: records (without header) and arena. */
struct DvzScWriter
{
    uint8_t* body;
    uint64_t body_size;
    uint64_t body_capacity;
    uint8_t* arena;
    uint64_t arena_size;
    uint64_t arena_capacity;
    uint32_t record_count;
    uint64_t record_start;
    bool failed;
};

/* Record reader. */
struct DvzScReader
{
    DvzScMode mode;
    const uint8_t* body;
    uint64_t body_size;
    uint64_t pos;
    const uint8_t* arena;
    uint64_t arena_size;
    DvzScTable* table;
    DvzScene* scene;
    const DvzScLimits* limits;
    DvzScWriter* writer;
    void* scratch;
    uint32_t record_index;
    uint32_t call_id;
    bool failed;
    bool apply_failed;
    char error[DVZ_SC_ERROR_SIZE];
};



/*************************************************************************************************/
/*  Reader                                                                                       */
/*************************************************************************************************/

bool _sc_fail(DvzScReader* r, const char* message);
bool _sc_failf(DvzScReader* r, const char* fmt, ...);
bool _sc_rd_u64(DvzScReader* r, uint64_t* out, const char* label);
bool _sc_rd_uint(DvzScReader* r, uint32_t bits, uint64_t* out, const char* label);
bool _sc_rd_flags(DvzScReader* r, uint32_t bits, uint64_t mask, uint64_t* out, const char* label);
bool _sc_rd_int(DvzScReader* r, uint32_t bits, int64_t* out, const char* label);
bool _sc_rd_bool(DvzScReader* r, bool* out, const char* label);
bool _sc_rd_f32(DvzScReader* r, float* out, const char* label);
bool _sc_rd_f64(DvzScReader* r, double* out, const char* label);
bool _sc_rd_enum(
    DvzScReader* r, const int64_t* values, uint64_t count, int64_t* out, const char* label);
bool _sc_rd_string(
    DvzScReader* r, const char** out, bool nullable, bool must_be_null, const char* label);
bool _sc_rd_span(
    DvzScReader* r, uint64_t expected, const void** out, uint64_t* out_size, const char* label);
bool _sc_rd_object(
    DvzScReader* r, DvzScObjectType type, bool nullable, uint64_t* out_id, void** out_ptr,
    const char* label);
bool _sc_rd_created(
    DvzScReader* r, DvzScObjectType type, uint32_t subtype, DvzScCreateMode mode,
    uint64_t* out_id);
bool _sc_rd_presence(DvzScReader* r, bool nullable, bool* out, const char* label);
bool _sc_rd_struct_begin(DvzScReader* r, uint32_t known, uint32_t* out, const char* name);
bool _sc_rd_end(DvzScReader* r, const char* name);
bool _sc_mul_size(DvzScReader* r, uint64_t count, uint64_t size, uint64_t* out, const char* label);
bool _sc_check_array_count(DvzScReader* r, uint64_t count, const char* label);
void* _sc_scratch(DvzScReader* r, uint64_t size);
bool _sc_visual_data_size(
    DvzScReader* r, uint64_t visual_id, const char* attr_name, uint64_t item_count, uint64_t* out,
    const char* label);

/* Apply-time helpers. */
bool _sc_check_call(DvzScReader* r, bool ok, const char* name);
bool _sc_bind_scene(DvzScReader* r, uint64_t id);
bool _sc_bind_created(
    DvzScReader* r, uint64_t id, DvzScObjectType type, uint32_t subtype, void* ptr,
    const char* name);
bool _sc_mark_destroyed(DvzScReader* r, uint64_t id);



/*************************************************************************************************/
/*  Writer                                                                                       */
/*************************************************************************************************/

void _sc_wr_init(DvzScWriter* w);
void _sc_wr_free(DvzScWriter* w);
void _sc_wr_record_begin(DvzScWriter* w, uint32_t call_id);
void _sc_wr_record_end(DvzScWriter* w);
void _sc_wr_u64(DvzScWriter* w, uint64_t x);
void _sc_wr_i64(DvzScWriter* w, int64_t x);
void _sc_wr_f32(DvzScWriter* w, float x);
void _sc_wr_f64(DvzScWriter* w, double x);
void _sc_wr_string(DvzScWriter* w, const char* s);
void _sc_wr_span(DvzScWriter* w, const void* data, uint64_t size);
void _sc_wr_object(DvzScWriter* w, const void* fake_ptr);
bool _sc_wr_finish(
    DvzScWriter* w, uint16_t kind, uint64_t epoch, uint64_t sequence, void** out_packet,
    uint64_t* out_packet_size, void** out_arena, uint64_t* out_arena_size);

/* Session state used by the input helpers (input.c). */
struct DvzSceneCallSession;
bool _sc_session_input_ready(const struct DvzSceneCallSession* s);
void _sc_session_set_selected_figure(struct DvzSceneCallSession* s, uint32_t object_id);

/* Table. */
bool _sc_table_push(DvzScTable* t, DvzScObjectType type, uint32_t subtype, void* ptr);
void _sc_table_free(DvzScTable* t);
bool _sc_table_copy(DvzScTable* dst, const DvzScTable* src);



#endif
