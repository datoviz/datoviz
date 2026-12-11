/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene-call sessions                                                                          */
/*************************************************************************************************/

/*
 * Apply rules (stage 1):
 * 1. The whole packet is checked before any call: header, limits, every record prefix, every
 *    call id and body, object ids and types against a virtual object table, enum ranges, strings,
 *    arena spans. A failure rejects the packet with no scene mutation.
 * 2. A build packet starts with SessionInfo (schema digest, size, scale, capability groups). A
 *    session accepts one build packet; an in-place rebuild is stage 2.
 * 3. View packets reference existing objects only, carry the current epoch and a higher sequence,
 *    and contain view calls only. Update packets are stage 2 and refused.
 * 4. A call failing during apply marks the session diverged; it then refuses every packet.
 */

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "../../drp2/packet_framing.h"
#include "_alloc.h"
#include "_overflow.h"
#include "calls.h"
#include "calls_internal.h"
#include "datoviz/common/version.h"
#include "scene_calls_generated.h"



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_SC_MAGIC            "DVSCALL"
#define DVZ_SC_VERSION_MAJOR    1
#define DVZ_SC_VERSION_MINOR    0
#define DVZ_SC_GROUPS_SUPPORTED UINT64_C(0x3)



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzScPanelView DvzScPanelView;

struct DvzScPanelView
{
    bool reported;
    double domain[4];
};

struct DvzSceneCallSession
{
    DvzScene* scene;
    DvzScLimits limits;
    DvzScTable table;
    uint64_t epoch;
    uint64_t sequence;
    bool built;
    bool diverged;
    uint64_t required_groups;
    uint32_t logical_width;
    uint32_t logical_height;
    float device_scale;
    uint32_t selected_figure; // object id of the input figure, 0 before the first selection
    DvzScPanelView* views;    // one per object id, used for panels
    uint32_t view_capacity;
    void* view_packet;
    void* view_arena;
    char error[DVZ_SC_ERROR_SIZE];
};



/*************************************************************************************************/
/*  Helpers                                                                                      */
/*************************************************************************************************/

static DvzResult _reject(DvzSceneCallSession* s, DvzDiagnosticReport* report, const char* message)
{
    snprintf(s->error, sizeof(s->error), "scene calls: %s", message);
    if (report != NULL)
        dvz_diagnostic_report_add(report, s->error);
    return DVZ_ERROR;
}



static void _limits_from_desc(DvzScLimits* l, const DvzSceneCallSessionDesc* d)
{
    l->max_objects = d->max_objects;
    l->max_packet_bytes = d->max_packet_bytes;
    l->max_arena_bytes = d->max_blob_bytes;
    l->max_string_bytes = 65536;
    l->max_records = 1048576;
    l->max_struct_array_items = 65536;
}



/* Read and check SessionInfo: digest, groups, size. */
static bool _session_info(DvzScReader* r, DvzSceneCallSession* s, bool store)
{
    uint8_t digest[32];
    for (uint32_t i = 0; i < 4; i++)
    {
        uint64_t v = 0;
        if (!_sc_rd_u64(r, &v, "SessionInfo.digest"))
            return false;
        dvz_packet_framing_put_u64(digest + 8 * i, v);
    }
    if (memcmp(digest, _dvz_sc_schema_digest, 32) != 0)
        return _sc_fail(r, "SessionInfo: schema digest differs from this engine's allow-list");
    uint64_t width = 0, height = 0, groups = 0;
    float scale = 0, dpi = 0;
    if (!_sc_rd_uint(r, 32, &width, "SessionInfo.width") ||
        !_sc_rd_uint(r, 32, &height, "SessionInfo.height") ||
        !_sc_rd_f32(r, &scale, "SessionInfo.device_scale") ||
        !_sc_rd_f32(r, &dpi, "SessionInfo.reference_dpi") ||
        !_sc_rd_u64(r, &groups, "SessionInfo.groups"))
        return false;
    uint64_t version = 0;
    if (!_sc_rd_u64(r, &version, "SessionInfo.datoviz_version"))
        return false;
    if (!_sc_rd_end(r, "SessionInfo"))
        return false;
    if (width == 0 || height == 0)
        return _sc_fail(r, "SessionInfo: logical size must be positive");
    if (scale <= 0 || dpi < 0)
        return _sc_fail(r, "SessionInfo: device scale must be positive");
    // Packed major << 32 | minor << 16 | patch. The exact schema digest decides compatibility;
    // the version names the producer and refuses packets from a newer Datoviz major.minor.
    const uint64_t engine = dvz_scene_call_engine_version();
    if (version == 0 || (version >> 48) != 0)
        return _sc_fail(r, "SessionInfo: Datoviz version missing or malformed");
    if ((version >> 16) > (engine >> 16))
        return _sc_failf(
            r, "SessionInfo: packet written by Datoviz %u.%u.%u, newer than this engine %u.%u.%u",
            (unsigned)(version >> 32), (unsigned)((version >> 16) & 0xFFFF),
            (unsigned)(version & 0xFFFF), (unsigned)(engine >> 32),
            (unsigned)((engine >> 16) & 0xFFFF), (unsigned)(engine & 0xFFFF));
    if ((groups & ~DVZ_SC_GROUPS_SUPPORTED) != 0)
        return _sc_failf(
            r, "SessionInfo: capability groups 0x%llx are not supported by this engine",
            (unsigned long long)(groups & ~DVZ_SC_GROUPS_SUPPORTED));
    if (store)
    {
        s->required_groups = groups;
        s->logical_width = (uint32_t)width;
        s->logical_height = (uint32_t)height;
        s->device_scale = scale;
    }
    else
        s->required_groups = groups; // validation uses the packet's groups for the call checks
    return true;
}



/* Iterate the records of a checked packet in one mode. */
static bool _run(
    DvzSceneCallSession* s, DvzScReader* r, const uint8_t* bytes, uint64_t packet_size,
    uint32_t record_count, uint16_t kind)
{
    uint64_t rec = DVZ_PACKET_FRAMING_HEADER_SIZE;
    for (uint32_t i = 0; i < record_count; i++)
    {
        DvzPacketFramingRecord record = {0};
        uint64_t padded = 0;
        r->record_index = i;
        r->call_id = 0;
        if (!dvz_packet_framing_read_record(bytes, rec, packet_size, &record, &padded))
            return _sc_fail(r, "record prefix or body past the end of the packet");
        r->call_id = record.type;
        if (record.flags != 0)
            return _sc_fail(r, "record flags must be 0 (digest references are stage 2)");
        if (record.reserved != 0 || record.payload_offset != DVZ_PACKET_FRAMING_NO_PAYLOAD ||
            record.payload_size != 0)
            return _sc_fail(r, "record payload fields must be empty");
        if ((record.body_size & 7u) != 0)
            return _sc_fail(r, "record body size must be a multiple of 8");
        r->body = bytes + rec + DVZ_PACKET_FRAMING_RECORD_SIZE;
        r->body_size = record.body_size;
        r->pos = 0;
        bool ok = false;
        if (record.type == DVZ_SC_SESSION_INFO_ID)
        {
            if (i != 0 || kind != DVZ_SCENE_CALL_PACKET_BUILD)
                return _sc_fail(r, "SessionInfo must be the first record of a build packet");
            ok = _session_info(r, s, r->mode == DVZ_SC_MODE_APPLY);
        }
        else
        {
            if (i == 0 && kind == DVZ_SCENE_CALL_PACKET_BUILD)
                return _sc_fail(r, "a build packet must start with SessionInfo");
            const DvzScCallInfo* info = _sc_call_info(record.type);
            if (info == NULL)
                return _sc_fail(r, "unknown scene call id");
            if (kind == DVZ_SCENE_CALL_PACKET_VIEW && !info->view)
                return _sc_fail(r, "view packets may only carry view calls");
            if (r->mode != DVZ_SC_MODE_REENCODE &&
                (s->required_groups & (UINT64_C(1) << info->group_bit)) == 0)
                return _sc_failf(r, "%s: its capability group is not declared", info->name);
            ok = _sc_dispatch(r, record.type);
        }
        dvz_free(r->scratch);
        r->scratch = NULL;
        if (!ok)
            return false;
        rec += DVZ_PACKET_FRAMING_RECORD_SIZE + padded;
    }
    if (rec != packet_size)
        return _sc_fail(r, "packet size does not match its records");
    return true;
}



/* Check the header and return it. */
static const char* _check_header(
    const DvzScLimits* limits, const void* packet, uint64_t packet_size, const void* arena,
    uint64_t arena_size, DvzPacketFramingHeader* h)
{
    if (packet_size > limits->max_packet_bytes)
        return "packet larger than the limit";
    if (!dvz_packet_framing_read_header((const uint8_t*)packet, packet_size, DVZ_SC_MAGIC, h))
        return "not a scene-call packet (magic)";
    if (h->header_size != DVZ_PACKET_FRAMING_HEADER_SIZE)
        return "unsupported header size";
    if (h->version_major != DVZ_SC_VERSION_MAJOR)
        return "unsupported scene-call packet version";
    if (h->flags != 0)
        return "packet flags must be 0";
    if (h->kind != DVZ_SCENE_CALL_PACKET_BUILD && h->kind != DVZ_SCENE_CALL_PACKET_UPDATE &&
        h->kind != DVZ_SCENE_CALL_PACKET_VIEW)
        return "unknown packet kind";
    uint64_t expected = 0;
    if (_dvz_add_u64_overflows(DVZ_PACKET_FRAMING_HEADER_SIZE, h->record_bytes, &expected) ||
        expected != packet_size)
        return "record bytes do not match the packet size";
    if (h->arena_size != arena_size || (arena_size > 0 && arena == NULL))
        return "arena size does not match the header";
    if (arena_size > limits->max_arena_bytes)
        return "arena larger than the limit";
    if (h->record_count > limits->max_records ||
        (uint64_t)h->record_count > h->record_bytes / DVZ_PACKET_FRAMING_RECORD_SIZE)
        return "record count larger than the limit or the packet";
    return NULL;
}



static void _remember_views(DvzSceneCallSession* s)
{
    if (s->table.count > s->view_capacity)
    {
        DvzScPanelView* v = (DvzScPanelView*)dvz_realloc(
            s->views, (DvzSize)s->table.count * sizeof(DvzScPanelView));
        if (v == NULL)
            return;
        memset(v + s->view_capacity, 0, (s->table.count - s->view_capacity) * sizeof(*v));
        s->views = v;
        s->view_capacity = s->table.count;
    }
    for (uint32_t i = 0; i < s->table.count; i++)
    {
        if (s->table.type[i] != DVZ_SC_OBJ_PANEL || !s->table.alive[i])
            continue;
        DvzPanel* panel = (DvzPanel*)s->table.ptr[i];
        double d[4] = {0};
        if (dvz_panel_visible_domain(panel, DVZ_DIM_X, &d[0], &d[1]) &&
            dvz_panel_visible_domain(panel, DVZ_DIM_Y, &d[2], &d[3]))
        {
            memcpy(s->views[i].domain, d, sizeof(d));
            s->views[i].reported = true;
        }
    }
}



/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

DvzSceneCallSessionDesc dvz_scene_call_session_desc(void)
{
    return (DvzSceneCallSessionDesc){
        .struct_size = sizeof(DvzSceneCallSessionDesc),
        .flags = 0,
        .max_objects = 65536,
        .max_packet_bytes = UINT64_C(64) << 20,
        .max_blob_bytes = UINT64_C(1) << 30,
    };
}



DvzSceneCallSession* dvz_scene_call_session(DvzScene* scene, const DvzSceneCallSessionDesc* desc)
{
    if (scene == NULL)
        return NULL;
    DvzSceneCallSessionDesc d = dvz_scene_call_session_desc();
    if (desc != NULL)
    {
        if (desc->struct_size != sizeof(DvzSceneCallSessionDesc) || desc->max_objects == 0)
            return NULL;
        d = *desc;
    }
    DvzSceneCallSession* s = (DvzSceneCallSession*)dvz_calloc(1, sizeof(DvzSceneCallSession));
    if (s == NULL)
        return NULL;
    s->scene = scene;
    _limits_from_desc(&s->limits, &d);
    return s;
}



DvzResult dvz_scene_call_session_apply(
    DvzSceneCallSession* s, const void* packet, uint64_t packet_size, const void* arena,
    uint64_t arena_size, DvzDiagnosticReport* report)
{
    if (s == NULL || packet == NULL)
        return DVZ_ERROR;
    s->error[0] = 0;
    if (s->diverged)
        return _reject(s, report, "session diverged after an apply error; create a new session");
    DvzPacketFramingHeader h = {0};
    const char* err = _check_header(&s->limits, packet, packet_size, arena, arena_size, &h);
    if (err != NULL)
        return _reject(s, report, err);
    if (h.kind == DVZ_SCENE_CALL_PACKET_UPDATE)
        return _reject(s, report, "update packets are stage 2 and not accepted");
    if (h.kind == DVZ_SCENE_CALL_PACKET_BUILD)
    {
        if (s->built)
            return _reject(s, report, "session already built; a rebuild needs a new session");
        if (h.slot40 <= s->epoch)
            return _reject(s, report, "stale epoch");
    }
    else
    {
        if (!s->built)
            return _reject(s, report, "view packet before the build packet");
        if (h.slot40 != s->epoch)
            return _reject(s, report, "view packet from another epoch");
        if (h.slot48 <= s->sequence)
            return _reject(s, report, "stale view packet sequence");
    }

    // Pass 1: validate everything against a virtual copy of the object table.
    DvzScTable virtual_table = {0};
    if (!_sc_table_copy(&virtual_table, &s->table))
        return _reject(s, report, "out of memory");
    const uint64_t groups = s->required_groups;
    DvzScReader r = {0};
    r.mode = DVZ_SC_MODE_VALIDATE;
    r.arena = (const uint8_t*)arena;
    r.arena_size = arena_size;
    r.table = &virtual_table;
    r.scene = s->scene;
    r.limits = &s->limits;
    const bool valid =
        _run(s, &r, (const uint8_t*)packet, packet_size, h.record_count, (uint16_t)h.kind);
    _sc_table_free(&virtual_table);
    s->required_groups = groups;
    if (!valid)
        return _reject(s, report, r.error);

    // Pass 2: apply.
    DvzScReader a = {0};
    a.mode = DVZ_SC_MODE_APPLY;
    a.arena = (const uint8_t*)arena;
    a.arena_size = arena_size;
    a.table = &s->table;
    a.scene = s->scene;
    a.limits = &s->limits;
    const bool applied =
        _run(s, &a, (const uint8_t*)packet, packet_size, h.record_count, (uint16_t)h.kind);
    if (h.kind == DVZ_SCENE_CALL_PACKET_BUILD)
    {
        s->built = true;
        s->epoch = h.slot40;
    }
    s->sequence = h.slot48;
    if (!applied)
    {
        s->diverged = true;
        return _reject(s, report, a.error);
    }
    _remember_views(s);
    return DVZ_OK;
}



DvzFigure* dvz_scene_call_session_figure(const DvzSceneCallSession* s, uint32_t object_id)
{
    if (s == NULL || object_id == 0 || object_id > s->table.count)
        return NULL;
    const uint32_t i = object_id - 1;
    if (s->table.type[i] != DVZ_SC_OBJ_FIGURE || !s->table.alive[i])
        return NULL;
    return (DvzFigure*)s->table.ptr[i];
}



uint32_t dvz_scene_call_session_object_count(const DvzSceneCallSession* s)
{
    return s != NULL ? s->table.count : 0;
}



void* dvz_scene_call_session_object(
    const DvzSceneCallSession* s, uint32_t object_id, uint32_t* out_type)
{
    if (s == NULL || object_id == 0 || object_id > s->table.count ||
        !s->table.alive[object_id - 1])
        return NULL;
    if (out_type != NULL)
        *out_type = s->table.type[object_id - 1];
    return s->table.ptr[object_id - 1];
}



uint32_t dvz_scene_call_session_selected_figure(const DvzSceneCallSession* s)
{
    return s != NULL ? s->selected_figure : 0;
}



bool _sc_session_input_ready(const DvzSceneCallSession* s)
{
    return s != NULL && s->built && !s->diverged;
}



void _sc_session_set_selected_figure(DvzSceneCallSession* s, uint32_t object_id)
{
    if (s != NULL)
        s->selected_figure = object_id;
}



bool dvz_scene_call_session_logical_size(const DvzSceneCallSession* s, uint32_t* out_size)
{
    if (s == NULL || out_size == NULL || !s->built)
        return false;
    out_size[0] = s->logical_width;
    out_size[1] = s->logical_height;
    return true;
}



uint64_t dvz_scene_call_session_epoch(const DvzSceneCallSession* s)
{
    return s != NULL ? s->epoch : 0;
}



uint64_t dvz_scene_call_session_sequence(const DvzSceneCallSession* s)
{
    return s != NULL ? s->sequence : 0;
}



bool dvz_scene_call_session_poll_view(
    DvzSceneCallSession* s, const void** packet, uint64_t* packet_size, const void** arena,
    uint64_t* arena_size)
{
    if (s == NULL || packet == NULL || packet_size == NULL || arena == NULL ||
        arena_size == NULL || !s->built || s->diverged)
        return false;
    DvzScWriter w;
    _sc_wr_init(&w);
    for (uint32_t i = 0; i < s->table.count && i < s->view_capacity; i++)
    {
        if (s->table.type[i] != DVZ_SC_OBJ_PANEL || !s->table.alive[i])
            continue;
        DvzPanel* panel = (DvzPanel*)s->table.ptr[i];
        double d[4] = {0};
        if (!dvz_panel_visible_domain(panel, DVZ_DIM_X, &d[0], &d[1]) ||
            !dvz_panel_visible_domain(panel, DVZ_DIM_Y, &d[2], &d[3]))
            continue;
        if (s->views[i].reported && memcmp(d, s->views[i].domain, sizeof(d)) == 0)
            continue;
        if (!isfinite(d[0]) || !isfinite(d[1]) || !isfinite(d[2]) || !isfinite(d[3]))
            continue;
        _sc_encode_panel_set_domain(&w, i + 1, DVZ_DIM_X, d[0], d[1]);
        _sc_encode_panel_set_domain(&w, i + 1, DVZ_DIM_Y, d[2], d[3]);
        memcpy(s->views[i].domain, d, sizeof(d));
        s->views[i].reported = true;
    }
    bool out = false;
    if (w.record_count > 0)
    {
        dvz_free(s->view_packet);
        dvz_free(s->view_arena);
        s->view_packet = NULL;
        s->view_arena = NULL;
        uint64_t psize = 0, asize = 0;
        if (_sc_wr_finish(
                &w, DVZ_SCENE_CALL_PACKET_VIEW, s->epoch, s->sequence + 1, &s->view_packet, &psize,
                &s->view_arena, &asize))
        {
            s->sequence++;
            *packet = s->view_packet;
            *packet_size = psize;
            *arena = s->view_arena;
            *arena_size = asize;
            out = true;
        }
    }
    _sc_wr_free(&w);
    return out;
}



const char* dvz_scene_call_session_error(const DvzSceneCallSession* s)
{
    return s != NULL ? s->error : "";
}



bool dvz_scene_call_session_diverged(const DvzSceneCallSession* s)
{
    return s != NULL && s->diverged;
}



uint64_t dvz_scene_call_groups(void) { return DVZ_SC_GROUPS_SUPPORTED; }



uint64_t dvz_scene_call_engine_version(void)
{
    return ((uint64_t)DVZ_VERSION_MAJOR << 32) | ((uint64_t)DVZ_VERSION_MINOR << 16) |
           (uint64_t)DVZ_VERSION_PATCH;
}



const uint8_t* dvz_scene_call_schema_digest(void) { return _dvz_sc_schema_digest; }



DvzResult dvz_scene_call_session_adopt(
    DvzSceneCallSession* s, uint32_t object_id, uint32_t type, uint32_t subtype, void* ptr)
{
    if (s == NULL || ptr == NULL || s->built || type == DVZ_SC_OBJ_NONE ||
        type >= DVZ_SC_OBJ_COUNT || object_id != s->table.count + 1 ||
        object_id > s->limits.max_objects)
        return DVZ_ERROR;
    if (type == DVZ_SC_OBJ_SCENE && ptr != s->scene)
        return DVZ_ERROR;
    return _sc_table_push(&s->table, (DvzScObjectType)type, subtype, ptr) ? DVZ_OK : DVZ_ERROR;
}



DvzResult dvz_scene_call_session_mark_built(DvzSceneCallSession* s, uint64_t epoch)
{
    if (s == NULL || s->built || epoch == 0)
        return DVZ_ERROR;
    s->built = true;
    s->epoch = epoch;
    // An adopting recorder only recorded allow-listed calls of this engine.
    s->required_groups = DVZ_SC_GROUPS_SUPPORTED;
    _remember_views(s);
    return DVZ_OK;
}



void dvz_scene_call_session_destroy(DvzSceneCallSession* s)
{
    if (s == NULL)
        return;
    _sc_table_free(&s->table);
    dvz_free(s->views);
    dvz_free(s->view_packet);
    dvz_free(s->view_arena);
    dvz_free(s);
}



bool dvz_scene_call_reencode(
    const void* packet, uint64_t packet_size, const void* arena, uint64_t arena_size,
    void** out_packet, uint64_t* out_packet_size, void** out_arena, uint64_t* out_arena_size,
    char* error, uint32_t error_size)
{
    DvzSceneCallSession s = {0};
    DvzSceneCallSessionDesc d = dvz_scene_call_session_desc();
    _limits_from_desc(&s.limits, &d);
    DvzPacketFramingHeader h = {0};
    const char* err = _check_header(&s.limits, packet, packet_size, arena, arena_size, &h);
    DvzScWriter w;
    _sc_wr_init(&w);
    DvzScReader r = {0};
    r.mode = DVZ_SC_MODE_REENCODE;
    r.arena = (const uint8_t*)arena;
    r.arena_size = arena_size;
    r.limits = &s.limits;
    r.writer = &w;
    bool ok = err == NULL;
    if (ok)
    {
        // SessionInfo is copied as is: the reader checks it and the writer re-emits its slots.
        uint64_t rec = DVZ_PACKET_FRAMING_HEADER_SIZE;
        DvzPacketFramingRecord record = {0};
        uint64_t padded = 0;
        if (h.kind == DVZ_SCENE_CALL_PACKET_BUILD && h.record_count > 0 &&
            dvz_packet_framing_read_record(
                (const uint8_t*)packet, rec, packet_size, &record, &padded) &&
            record.type == DVZ_SC_SESSION_INFO_ID && record.body_size == 8 * DVZ_SC_SESSION_SLOTS)
        {
            _sc_wr_record_begin(&w, DVZ_SC_SESSION_INFO_ID);
            const uint8_t* body = (const uint8_t*)packet + rec + DVZ_PACKET_FRAMING_RECORD_SIZE;
            for (uint32_t i = 0; i < DVZ_SC_SESSION_SLOTS; i++)
                _sc_wr_u64(&w, dvz_packet_framing_get_u64(body + 8 * i));
            _sc_wr_record_end(&w);
        }
        // The SessionInfo record is decoded (checked) by _run, which does not write it.
        ok = _run(&s, &r, (const uint8_t*)packet, packet_size, h.record_count, (uint16_t)h.kind);
        if (!ok)
            err = r.error;
    }
    if (ok)
        ok = _sc_wr_finish(
            &w, (uint16_t)h.kind, h.slot40, h.slot48, out_packet, out_packet_size, out_arena,
            out_arena_size);
    if (!ok && error != NULL && error_size > 0)
        snprintf(error, error_size, "%s", err != NULL ? err : "encoding failed");
    _sc_wr_free(&w);
    return ok;
}



void dvz_scene_call_buffer_free(void* ptr) { dvz_free(ptr); }
