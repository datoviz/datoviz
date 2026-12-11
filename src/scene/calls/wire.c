/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene-call wire reader, writer and object table                                              */
/*************************************************************************************************/

/*
 * Every body value is an 8-byte little-endian slot. The reader checks each slot as it reads it:
 * integer ranges, enum values, 0/1 booleans, finite floats with a zero high half, arena spans
 * (8-byte aligned, inside the arena), strings (UTF-8, no NUL, NUL terminated), typed object ids
 * and the exact body size. It never trusts a size it has not checked against what remains.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "../../drp2/packet_framing.h"
#include "_alloc.h"
#include "_overflow.h"
#include "calls_internal.h"
#include "visuals/_visual_internal.h"



/*************************************************************************************************/
/*  Errors                                                                                       */
/*************************************************************************************************/

bool _sc_fail(DvzScReader* r, const char* message)
{
    if (!r->failed)
    {
        snprintf(
            r->error, sizeof(r->error), "record %u (call %u): %s", r->record_index, r->call_id,
            message);
        r->failed = true;
    }
    return false;
}



bool _sc_failf(DvzScReader* r, const char* fmt, ...)
{
    char message[DVZ_SC_ERROR_SIZE];
    va_list args;
    va_start(args, fmt);
    vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    return _sc_fail(r, message);
}



/*************************************************************************************************/
/*  Scalars                                                                                      */
/*************************************************************************************************/

bool _sc_rd_u64(DvzScReader* r, uint64_t* out, const char* label)
{
    if (r->failed)
        return false;
    if (r->pos > r->body_size || r->body_size - r->pos < 8)
        return _sc_failf(r, "%s: body too short", label);
    *out = dvz_packet_framing_get_u64(r->body + r->pos);
    r->pos += 8;
    return true;
}



bool _sc_rd_uint(DvzScReader* r, uint32_t bits, uint64_t* out, const char* label)
{
    if (!_sc_rd_u64(r, out, label))
        return false;
    if (bits < 64 && (*out >> bits) != 0)
        return _sc_failf(r, "%s: value out of range for %u-bit unsigned", label, bits);
    return true;
}



bool _sc_rd_flags(DvzScReader* r, uint32_t bits, uint64_t mask, uint64_t* out, const char* label)
{
    if (!_sc_rd_uint(r, bits, out, label))
        return false;
    if ((*out & ~mask) != 0)
        return _sc_failf(
            r, "%s: unknown flag bits 0x%llx (known 0x%llx)", label,
            (unsigned long long)(*out & ~mask), (unsigned long long)mask);
    return true;
}



bool _sc_rd_int(DvzScReader* r, uint32_t bits, int64_t* out, const char* label)
{
    uint64_t raw = 0;
    if (!_sc_rd_u64(r, &raw, label))
        return false;
    int64_t v = 0;
    memcpy(&v, &raw, sizeof(v));
    if (bits < 64)
    {
        const int64_t lo = -((int64_t)1 << (bits - 1));
        const int64_t hi = ((int64_t)1 << (bits - 1)) - 1;
        if (v < lo || v > hi)
            return _sc_failf(r, "%s: value out of range for %u-bit signed", label, bits);
    }
    *out = v;
    return true;
}



bool _sc_rd_bool(DvzScReader* r, bool* out, const char* label)
{
    uint64_t v = 0;
    if (!_sc_rd_u64(r, &v, label))
        return false;
    if (v > 1)
        return _sc_failf(r, "%s: boolean must be 0 or 1", label);
    *out = v == 1;
    return true;
}



bool _sc_rd_f32(DvzScReader* r, float* out, const char* label)
{
    uint64_t v = 0;
    if (!_sc_rd_u64(r, &v, label))
        return false;
    if ((v >> 32) != 0)
        return _sc_failf(r, "%s: float slot has a nonzero high half", label);
    const uint32_t bits = (uint32_t)v;
    float f = 0;
    memcpy(&f, &bits, sizeof(f));
    if (!isfinite(f))
        return _sc_failf(r, "%s: NaN or infinity refused", label);
    *out = f;
    return true;
}



bool _sc_rd_f64(DvzScReader* r, double* out, const char* label)
{
    uint64_t v = 0;
    if (!_sc_rd_u64(r, &v, label))
        return false;
    double d = 0;
    memcpy(&d, &v, sizeof(d));
    if (!isfinite(d))
        return _sc_failf(r, "%s: NaN or infinity refused", label);
    *out = d;
    return true;
}



bool _sc_rd_enum(
    DvzScReader* r, const int64_t* values, uint64_t count, int64_t* out, const char* label)
{
    int64_t v = 0;
    if (!_sc_rd_int(r, 64, &v, label))
        return false;
    for (uint64_t i = 0; i < count; i++)
    {
        if (values[i] == v)
        {
            *out = v;
            return true;
        }
    }
    return _sc_failf(r, "%s: enum value %lld out of range", label, (long long)v);
}



/*************************************************************************************************/
/*  Arena spans and strings                                                                      */
/*************************************************************************************************/

static bool _span_check(DvzScReader* r, uint64_t offset, uint64_t size, const char* label)
{
    uint64_t end = 0;
    if ((offset & 7u) != 0)
        return _sc_failf(r, "%s: arena span is not 8-byte aligned", label);
    if (_dvz_add_u64_overflows(offset, size, &end) || end > r->arena_size)
        return _sc_failf(r, "%s: arena span past the end", label);
    return true;
}



static bool _utf8_valid(const uint8_t* s, uint64_t n)
{
    uint64_t i = 0;
    while (i < n)
    {
        const uint8_t c = s[i];
        uint32_t extra = 0;
        uint32_t cp = 0;
        if (c < 0x80)
        {
            i++;
            continue;
        }
        else if ((c & 0xE0) == 0xC0)
        {
            extra = 1;
            cp = c & 0x1F;
        }
        else if ((c & 0xF0) == 0xE0)
        {
            extra = 2;
            cp = c & 0x0F;
        }
        else if ((c & 0xF8) == 0xF0)
        {
            extra = 3;
            cp = c & 0x07;
        }
        else
            return false;
        if (n - i <= extra)
            return false;
        for (uint32_t k = 1; k <= extra; k++)
        {
            if ((s[i + k] & 0xC0) != 0x80)
                return false;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        // Overlong forms, surrogates and values past U+10FFFF are invalid.
        if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) ||
            (extra == 3 && cp < 0x10000) || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += extra + 1;
    }
    return true;
}



bool _sc_rd_string(
    DvzScReader* r, const char** out, bool nullable, bool must_be_null, const char* label)
{
    uint64_t offset = 0, size = 0;
    if (!_sc_rd_u64(r, &offset, label) || !_sc_rd_u64(r, &size, label))
        return false;
    if (offset == DVZ_SC_NULL_OFFSET)
    {
        if (size != 0)
            return _sc_failf(r, "%s: NULL string with a nonzero size", label);
        if (!nullable)
            return _sc_failf(r, "%s: string is required", label);
        *out = NULL;
        return true;
    }
    if (must_be_null)
        return _sc_failf(
            r, "%s: file paths are not available to the scene-call player (embedded fonts only)",
            label);
    if (size > r->limits->max_string_bytes)
        return _sc_failf(r, "%s: string longer than the limit", label);
    // The arena holds the bytes plus a NUL terminator.
    if (!_span_check(r, offset, size + 1, label))
        return false;
    const uint8_t* s = r->arena + offset;
    if (s[size] != 0 || memchr(s, 0, (size_t)size) != NULL)
        return _sc_failf(r, "%s: string must be NUL terminated without inner NUL", label);
    if (!_utf8_valid(s, size))
        return _sc_failf(r, "%s: string is not valid UTF-8", label);
    *out = (const char*)s;
    return true;
}



bool _sc_rd_span(
    DvzScReader* r, uint64_t expected, const void** out, uint64_t* out_size, const char* label)
{
    uint64_t offset = 0, size = 0;
    if (!_sc_rd_u64(r, &offset, label) || !_sc_rd_u64(r, &size, label))
        return false;
    if (expected != DVZ_SC_ANY_SIZE && size != expected)
        return _sc_failf(
            r, "%s: byte size %llu does not match the expected %llu", label,
            (unsigned long long)size, (unsigned long long)expected);
    if (offset == DVZ_SC_NULL_OFFSET)
    {
        if (size != 0)
            return _sc_failf(r, "%s: NULL span with a nonzero size", label);
        *out = NULL;
        *out_size = 0;
        return true;
    }
    if (size == 0)
        return _sc_failf(r, "%s: empty spans use the NULL encoding", label);
    if (!_span_check(r, offset, size, label))
        return false;
    *out = r->arena + offset;
    *out_size = size;
    return true;
}



/*************************************************************************************************/
/*  Objects                                                                                      */
/*************************************************************************************************/

bool _sc_rd_object(
    DvzScReader* r, DvzScObjectType type, bool nullable, uint64_t* out_id, void** out_ptr,
    const char* label)
{
    uint64_t id = 0;
    if (!_sc_rd_u64(r, &id, label))
        return false;
    *out_id = id;
    *out_ptr = NULL;
    if (id == 0)
    {
        if (!nullable)
            return _sc_failf(r, "%s: object id 0 where an object is required", label);
        return true;
    }
    if (r->mode == DVZ_SC_MODE_REENCODE)
    {
        *out_ptr = (void*)(uintptr_t)id;
        return true;
    }
    const DvzScTable* t = r->table;
    if (id > t->count)
        return _sc_failf(r, "%s: unknown object id %llu", label, (unsigned long long)id);
    if (!t->alive[id - 1])
        return _sc_failf(r, "%s: object id %llu was destroyed", label, (unsigned long long)id);
    if (t->type[id - 1] != (uint8_t)type)
        return _sc_failf(
            r, "%s: object id %llu has type %u, expected %u", label, (unsigned long long)id,
            t->type[id - 1], (uint32_t)type);
    *out_ptr = r->mode == DVZ_SC_MODE_APPLY ? t->ptr[id - 1] : NULL;
    return true;
}



bool _sc_rd_created(
    DvzScReader* r, DvzScObjectType type, uint32_t subtype, DvzScCreateMode mode, uint64_t* out_id)
{
    uint64_t id = 0;
    if (!_sc_rd_u64(r, &id, "created object id"))
        return false;
    *out_id = id;
    if (r->mode == DVZ_SC_MODE_REENCODE)
        return true;
    DvzScTable* t = r->table;
    const bool fresh = id == (uint64_t)t->count + 1;
    if (!fresh)
    {
        const bool existing = mode == DVZ_SC_CREATE_OR_EXISTING && id >= 1 && id <= t->count &&
                              t->alive[id - 1] && t->type[id - 1] == (uint8_t)type;
        if (!existing)
            return _sc_failf(
                r, "created object id %llu must be the next id %u", (unsigned long long)id,
                t->count + 1);
        return true;
    }
    if (id > r->limits->max_objects)
        return _sc_fail(r, "object limit exceeded");
    if (mode == DVZ_SC_CREATE_SCENE)
    {
        for (uint32_t i = 0; i < t->count; i++)
            if (t->type[i] == DVZ_SC_OBJ_SCENE)
                return _sc_fail(r, "the session scene is already bound");
    }
    // Validation registers the object now; apply registers it with its pointer after the call.
    if (r->mode == DVZ_SC_MODE_VALIDATE && !_sc_table_push(t, type, subtype, NULL))
        return _sc_fail(r, "out of memory for the object table");
    return true;
}



bool _sc_rd_presence(DvzScReader* r, bool nullable, bool* out, const char* label)
{
    bool present = false;
    if (!_sc_rd_bool(r, &present, label))
        return false;
    if (!present && !nullable)
        return _sc_failf(r, "%s: argument is required", label);
    *out = present;
    return true;
}



bool _sc_rd_struct_begin(DvzScReader* r, uint32_t known, uint32_t* out, const char* name)
{
    uint64_t count = 0;
    if (!_sc_rd_u64(r, &count, name))
        return false;
    if (count > known)
        return _sc_failf(
            r, "%s has %llu fields, this engine knows %u: newer Datoviz required", name,
            (unsigned long long)count, known);
    *out = (uint32_t)count;
    return true;
}



bool _sc_rd_end(DvzScReader* r, const char* name)
{
    if (r->failed)
        return false;
    if (r->pos != r->body_size)
        return _sc_failf(r, "%s: body size does not match its arguments", name);
    return true;
}



bool _sc_mul_size(DvzScReader* r, uint64_t count, uint64_t size, uint64_t* out, const char* label)
{
    if (_dvz_mul_u64_overflows(count, size, out) || *out > r->limits->max_arena_bytes)
        return _sc_failf(r, "%s: element count times size overflows the limits", label);
    return true;
}



bool _sc_check_array_count(DvzScReader* r, uint64_t count, const char* label)
{
    if (count > r->limits->max_struct_array_items)
        return _sc_failf(r, "%s: too many items", label);
    // Every element needs at least its field-count slot.
    if (count > (r->body_size - r->pos) / 8)
        return _sc_failf(r, "%s: item count larger than the body", label);
    return true;
}



void* _sc_scratch(DvzScReader* r, uint64_t size)
{
    if (r->scratch != NULL || size > SIZE_MAX)
        return NULL;
    r->scratch = dvz_calloc(1, (size_t)size);
    return r->scratch;
}



bool _sc_visual_data_size(
    DvzScReader* r, uint64_t visual_id, const char* attr_name, uint64_t item_count, uint64_t* out,
    const char* label)
{
    if (r->mode == DVZ_SC_MODE_REENCODE)
    {
        *out = DVZ_SC_ANY_SIZE;
        return true;
    }
    const DvzScTable* t = r->table;
    if (visual_id == 0 || visual_id > t->count)
        return _sc_failf(r, "%s: unknown visual", label);
    uint32_t item_size = 0;
    if (!_attr_supported((DvzVisualType)t->subtype[visual_id - 1], attr_name, &item_size) ||
        item_size == 0)
        return _sc_failf(
            r, "%s: attribute '%s' is not supported by this visual", label, attr_name);
    if (item_count == 0)
        return _sc_failf(r, "%s: item count must be positive", label);
    return _sc_mul_size(r, item_count, item_size, out, label);
}



/*************************************************************************************************/
/*  Apply-time helpers                                                                           */
/*************************************************************************************************/

bool _sc_check_call(DvzScReader* r, bool ok, const char* name)
{
    if (ok)
        return true;
    r->apply_failed = true;
    return _sc_failf(r, "%s failed during apply", name);
}



bool _sc_bind_scene(DvzScReader* r, uint64_t id)
{
    if (id != (uint64_t)r->table->count + 1 ||
        !_sc_table_push(r->table, DVZ_SC_OBJ_SCENE, 0, r->scene))
    {
        r->apply_failed = true;
        return _sc_fail(r, "could not bind the session scene");
    }
    return true;
}



bool _sc_bind_created(
    DvzScReader* r, uint64_t id, DvzScObjectType type, uint32_t subtype, void* ptr,
    const char* name)
{
    if (ptr == NULL)
        return _sc_check_call(r, false, name);
    DvzScTable* t = r->table;
    if (id == (uint64_t)t->count + 1)
    {
        if (!_sc_table_push(t, type, subtype, ptr))
            return _sc_check_call(r, false, name);
        return true;
    }
    // get_or_create: the native call must return the object already bound to that id.
    if (id >= 1 && id <= t->count && t->ptr[id - 1] == ptr)
        return true;
    r->apply_failed = true;
    return _sc_failf(r, "%s returned a different object than recorded", name);
}



bool _sc_mark_destroyed(DvzScReader* r, uint64_t id)
{
    if (id == 0 || id > r->table->count)
        return _sc_fail(r, "destroyed object is unknown");
    r->table->alive[id - 1] = 0;
    r->table->ptr[id - 1] = NULL;
    return true;
}



/*************************************************************************************************/
/*  Table                                                                                        */
/*************************************************************************************************/

bool _sc_table_push(DvzScTable* t, DvzScObjectType type, uint32_t subtype, void* ptr)
{
    if (t->count == t->capacity)
    {
        const uint32_t cap = t->capacity == 0 ? 64 : t->capacity * 2;
        uint8_t* ty = (uint8_t*)dvz_realloc(t->type, cap);
        if (ty == NULL)
            return false;
        t->type = ty;
        uint8_t* al = (uint8_t*)dvz_realloc(t->alive, cap);
        if (al == NULL)
            return false;
        t->alive = al;
        uint32_t* st = (uint32_t*)dvz_realloc(t->subtype, (DvzSize)cap * sizeof(uint32_t));
        if (st == NULL)
            return false;
        t->subtype = st;
        void** pt = (void**)dvz_realloc(t->ptr, (DvzSize)cap * sizeof(void*));
        if (pt == NULL)
            return false;
        t->ptr = pt;
        t->capacity = cap;
    }
    t->type[t->count] = (uint8_t)type;
    t->alive[t->count] = 1;
    t->subtype[t->count] = subtype;
    t->ptr[t->count] = ptr;
    t->count++;
    return true;
}



void _sc_table_free(DvzScTable* t)
{
    dvz_free(t->type);
    dvz_free(t->alive);
    dvz_free(t->subtype);
    dvz_free(t->ptr);
    memset(t, 0, sizeof(*t));
}



bool _sc_table_copy(DvzScTable* dst, const DvzScTable* src)
{
    memset(dst, 0, sizeof(*dst));
    for (uint32_t i = 0; i < src->count; i++)
    {
        if (!_sc_table_push(dst, (DvzScObjectType)src->type[i], src->subtype[i], NULL))
        {
            _sc_table_free(dst);
            return false;
        }
        dst->alive[i] = src->alive[i];
    }
    return true;
}



/*************************************************************************************************/
/*  Writer                                                                                       */
/*************************************************************************************************/

void _sc_wr_init(DvzScWriter* w) { memset(w, 0, sizeof(*w)); }



void _sc_wr_free(DvzScWriter* w)
{
    dvz_free(w->body);
    dvz_free(w->arena);
    memset(w, 0, sizeof(*w));
}



static uint8_t* _grow(DvzScWriter* w, uint8_t** buf, uint64_t* size, uint64_t* cap, uint64_t n)
{
    if (w->failed)
        return NULL;
    uint64_t need = 0;
    if (_dvz_add_u64_overflows(*size, n, &need) || need > SIZE_MAX)
    {
        w->failed = true;
        return NULL;
    }
    if (need > *cap)
    {
        uint64_t c = *cap == 0 ? 256 : *cap;
        while (c < need)
            c *= 2;
        uint8_t* b = (uint8_t*)dvz_realloc(*buf, (DvzSize)c);
        if (b == NULL)
        {
            w->failed = true;
            return NULL;
        }
        *buf = b;
        *cap = c;
    }
    uint8_t* out = *buf + *size;
    memset(out, 0, (size_t)n);
    *size = need;
    return out;
}



void _sc_wr_u64(DvzScWriter* w, uint64_t x)
{
    uint8_t* dst = _grow(w, &w->body, &w->body_size, &w->body_capacity, 8);
    if (dst != NULL)
        dvz_packet_framing_put_u64(dst, x);
}



void _sc_wr_i64(DvzScWriter* w, int64_t x)
{
    uint64_t v = 0;
    memcpy(&v, &x, sizeof(v));
    _sc_wr_u64(w, v);
}



void _sc_wr_f32(DvzScWriter* w, float x)
{
    uint32_t bits = 0;
    memcpy(&bits, &x, sizeof(bits));
    _sc_wr_u64(w, bits);
}



void _sc_wr_f64(DvzScWriter* w, double x)
{
    uint64_t bits = 0;
    memcpy(&bits, &x, sizeof(bits));
    _sc_wr_u64(w, bits);
}



static uint64_t _arena_append(DvzScWriter* w, const void* data, uint64_t size, uint64_t extra)
{
    const uint64_t offset = w->arena_size;
    uint64_t total = 0;
    if (_dvz_add_u64_overflows(size, extra, &total))
    {
        w->failed = true;
        return 0;
    }
    uint8_t* dst =
        _grow(w, &w->arena, &w->arena_size, &w->arena_capacity, dvz_packet_framing_align8(total));
    if (dst != NULL && size > 0)
        memcpy(dst, data, (size_t)size);
    return offset;
}



void _sc_wr_string(DvzScWriter* w, const char* s)
{
    if (s == NULL)
    {
        _sc_wr_u64(w, DVZ_SC_NULL_OFFSET);
        _sc_wr_u64(w, 0);
        return;
    }
    const uint64_t n = strlen(s);
    _sc_wr_u64(w, _arena_append(w, s, n, 1));
    _sc_wr_u64(w, n);
}



void _sc_wr_span(DvzScWriter* w, const void* data, uint64_t size)
{
    if (data == NULL || size == 0)
    {
        _sc_wr_u64(w, DVZ_SC_NULL_OFFSET);
        _sc_wr_u64(w, 0);
        return;
    }
    _sc_wr_u64(w, _arena_append(w, data, size, 0));
    _sc_wr_u64(w, size);
}



void _sc_wr_object(DvzScWriter* w, const void* fake_ptr)
{
    _sc_wr_u64(w, (uint64_t)(uintptr_t)fake_ptr);
}



void _sc_wr_record_begin(DvzScWriter* w, uint32_t call_id)
{
    w->record_start = w->body_size;
    uint8_t* dst =
        _grow(w, &w->body, &w->body_size, &w->body_capacity, DVZ_PACKET_FRAMING_RECORD_SIZE);
    if (dst != NULL)
        dvz_packet_framing_put_u32(dst, call_id);
}



void _sc_wr_record_end(DvzScWriter* w)
{
    if (w->failed)
        return;
    const uint64_t body = w->body_size - w->record_start - DVZ_PACKET_FRAMING_RECORD_SIZE;
    if (body > UINT32_MAX)
    {
        w->failed = true;
        return;
    }
    const DvzPacketFramingRecord record = {
        .type = dvz_packet_framing_get_u32(w->body + w->record_start),
        .body_size = (uint32_t)body,
        .payload_offset = DVZ_PACKET_FRAMING_NO_PAYLOAD,
        .payload_size = 0,
    };
    dvz_packet_framing_write_record(w->body + w->record_start, &record);
    w->record_count++;
}



bool _sc_wr_finish(
    DvzScWriter* w, uint16_t kind, uint64_t epoch, uint64_t sequence, void** out_packet,
    uint64_t* out_packet_size, void** out_arena, uint64_t* out_arena_size)
{
    if (w->failed)
        return false;
    uint64_t total = 0;
    if (_dvz_add_u64_overflows(DVZ_PACKET_FRAMING_HEADER_SIZE, w->body_size, &total) ||
        total > SIZE_MAX)
        return false;
    uint8_t* packet = (uint8_t*)dvz_calloc(1, (size_t)total);
    if (packet == NULL)
        return false;
    const DvzPacketFramingHeader header = {
        .version_major = 1,
        .version_minor = 0,
        .kind = kind,
        .flags = 0,
        .record_count = w->record_count,
        .record_bytes = w->body_size,
        .arena_size = w->arena_size,
        .slot40 = epoch,
        .slot48 = sequence,
    };
    dvz_packet_framing_write_header(packet, "DVSCALL", &header);
    if (w->body_size > 0)
        memcpy(packet + DVZ_PACKET_FRAMING_HEADER_SIZE, w->body, (size_t)w->body_size);
    *out_packet = packet;
    *out_packet_size = total;
    *out_arena = NULL;
    *out_arena_size = w->arena_size;
    if (w->arena_size > 0)
    {
        *out_arena = dvz_calloc(1, (size_t)w->arena_size);
        if (*out_arena == NULL)
        {
            dvz_free(packet);
            return false;
        }
        memcpy(*out_arena, w->arena, (size_t)w->arena_size);
    }
    return true;
}
