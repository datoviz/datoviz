/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene-call session tests: valid build, rejection before mutation, divergence, fuzzing       */
/*************************************************************************************************/

/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../../drp2/packet_framing.h"
#include "_alloc.h"
#include "_assertions.h"
#include "_scene.h"
#include "calls/calls.h"
#include "calls/calls_internal.h"
#include "calls/scene_calls_generated.h"
#include "datoviz/controller/panzoom.h"
#include "datoviz/scene.h"
#include "test_scene.h"
#include "testing.h"



/*************************************************************************************************/
/*  Packet builder                                                                               */
/*************************************************************************************************/

/* Call ids from spec/bindings/scene_calls.yml. */
#define SC_SCENE          1u
#define SC_FIGURE         2u
#define SC_PANEL          3u
#define SC_PANEL_AXIS     4u
#define SC_SET_DOMAIN     10u
#define SC_ADD_VISUAL     15u
#define SC_AXIS_LABEL     24u
#define SC_SET_DATA       40u
#define SC_POINT          50u
#define SC_VISUAL_DESTROY 90u

/* Body offsets (relative to the packet start) of slots the negative tests mutate. */
typedef struct
{
    uint64_t digest;
    uint64_t width;
    uint64_t groups;
    uint64_t version;
    uint64_t figure_record;
    uint64_t figure_id;
    uint64_t figure_scene;
    uint64_t figure_flags;
    uint64_t panel_struct_count;
    uint64_t panel_width;
    uint64_t domain_dim;
    uint64_t domain_min;
    uint64_t label_offset;
    uint64_t label_size;
    uint64_t data_offset;
    uint64_t data_size;
    uint64_t data_count;
    uint64_t add_visual_visual;
    uint64_t add_visual_presence;
} ScSlots;

typedef struct
{
    uint8_t* packet;
    uint64_t packet_size;
    uint8_t* arena;
    uint64_t arena_size;
    ScSlots slots;
} ScPacket;

static const char* SC_LABEL = "x \xe2\x80\x94 label"; // "x — label", valid UTF-8



static uint64_t _here(const DvzScWriter* w)
{
    return DVZ_PACKET_FRAMING_HEADER_SIZE + w->body_size;
}



static void _f32(DvzScWriter* w, float x) { _sc_wr_f32(w, x); }



/* Build: SessionInfo, scene, figure, panel, domain, axis + label, point + data, attach. */
static bool _build(ScPacket* out, bool with_destroy)
{
    DvzScWriter w;
    _sc_wr_init(&w);
    ScSlots* s = &out->slots;

    _sc_wr_record_begin(&w, DVZ_SC_SESSION_INFO_ID);
    s->digest = _here(&w);
    for (uint32_t i = 0; i < 4; i++)
        _sc_wr_u64(&w, dvz_packet_framing_get_u64(_dvz_sc_schema_digest + 8 * i));
    s->width = _here(&w);
    _sc_wr_u64(&w, 640);
    _sc_wr_u64(&w, 480);
    _f32(&w, 1.0f);
    _f32(&w, 96.0f);
    s->groups = _here(&w);
    _sc_wr_u64(&w, 3);
    s->version = _here(&w);
    _sc_wr_u64(&w, dvz_scene_call_engine_version());
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_SCENE);
    _sc_wr_u64(&w, 1);
    _sc_wr_record_end(&w);

    s->figure_record = _here(&w);
    _sc_wr_record_begin(&w, SC_FIGURE);
    s->figure_id = _here(&w);
    _sc_wr_u64(&w, 2);
    s->figure_scene = _here(&w);
    _sc_wr_u64(&w, 1);
    _sc_wr_u64(&w, 640);
    _sc_wr_u64(&w, 480);
    s->figure_flags = _here(&w);
    _sc_wr_u64(&w, 0);
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_PANEL);
    _sc_wr_u64(&w, 3);
    _sc_wr_u64(&w, 2);
    _sc_wr_u64(&w, 1); // presence
    s->panel_struct_count = _here(&w);
    _sc_wr_u64(&w, 4);
    _f32(&w, 0.0f);
    _f32(&w, 0.0f);
    s->panel_width = _here(&w);
    _f32(&w, 1.0f);
    _f32(&w, 1.0f);
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_SET_DOMAIN);
    _sc_wr_u64(&w, 3);
    s->domain_dim = _here(&w);
    _sc_wr_i64(&w, DVZ_DIM_X);
    s->domain_min = _here(&w);
    _sc_wr_f64(&w, -1.0);
    _sc_wr_f64(&w, 1.0);
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_PANEL_AXIS);
    _sc_wr_u64(&w, 4);
    _sc_wr_u64(&w, 3);
    _sc_wr_i64(&w, DVZ_DIM_X);
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_AXIS_LABEL);
    _sc_wr_u64(&w, 4);
    s->label_offset = _here(&w);
    s->label_size = s->label_offset + 8;
    _sc_wr_string(&w, SC_LABEL);
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_POINT);
    _sc_wr_u64(&w, 5);
    _sc_wr_u64(&w, 1);
    _sc_wr_u64(&w, 0);
    _sc_wr_record_end(&w);

    const float positions[9] = {-0.5f, 0.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.5f, 0.0f, 0.0f};
    _sc_wr_record_begin(&w, SC_SET_DATA);
    _sc_wr_u64(&w, 5);
    _sc_wr_string(&w, "position");
    s->data_count = _here(&w);
    _sc_wr_u64(&w, 3);
    s->data_offset = _here(&w);
    s->data_size = s->data_offset + 8;
    _sc_wr_span(&w, positions, sizeof(positions));
    _sc_wr_record_end(&w);

    _sc_wr_record_begin(&w, SC_ADD_VISUAL);
    _sc_wr_u64(&w, 3);
    s->add_visual_visual = _here(&w);
    _sc_wr_u64(&w, 5);
    s->add_visual_presence = _here(&w);
    _sc_wr_u64(&w, 0);
    _sc_wr_record_end(&w);

    if (with_destroy)
    {
        _sc_wr_record_begin(&w, SC_VISUAL_DESTROY);
        _sc_wr_u64(&w, 5);
        _sc_wr_record_end(&w);
    }

    void* packet = NULL;
    void* arena = NULL;
    bool ok = _sc_wr_finish(
        &w, DVZ_SCENE_CALL_PACKET_BUILD, 1, 0, &packet, &out->packet_size, &arena,
        &out->arena_size);
    _sc_wr_free(&w);
    out->packet = (uint8_t*)packet;
    out->arena = (uint8_t*)arena;
    return ok;
}



/* Build: SessionInfo, scene, then `count` full-size figures with `panels[i]` full-size panels
   each. Object ids: scene 1, then each figure followed by its panels. */
static bool _build_figures(ScPacket* out, uint32_t count, const uint32_t* panels)
{
    DvzScWriter w;
    _sc_wr_init(&w);
    _sc_wr_record_begin(&w, DVZ_SC_SESSION_INFO_ID);
    for (uint32_t i = 0; i < 4; i++)
        _sc_wr_u64(&w, dvz_packet_framing_get_u64(_dvz_sc_schema_digest + 8 * i));
    _sc_wr_u64(&w, 640);
    _sc_wr_u64(&w, 480);
    _f32(&w, 1.0f);
    _f32(&w, 96.0f);
    _sc_wr_u64(&w, 1);
    _sc_wr_u64(&w, dvz_scene_call_engine_version());
    _sc_wr_record_end(&w);
    _sc_wr_record_begin(&w, SC_SCENE);
    _sc_wr_u64(&w, 1);
    _sc_wr_record_end(&w);
    uint64_t id = 2;
    for (uint32_t f = 0; f < count; f++)
    {
        const uint64_t figure_id = id++;
        _sc_wr_record_begin(&w, SC_FIGURE);
        _sc_wr_u64(&w, figure_id);
        _sc_wr_u64(&w, 1);
        _sc_wr_u64(&w, 640);
        _sc_wr_u64(&w, 480);
        _sc_wr_u64(&w, 0);
        _sc_wr_record_end(&w);
        for (uint32_t k = 0; k < panels[f]; k++)
        {
            _sc_wr_record_begin(&w, SC_PANEL);
            _sc_wr_u64(&w, id++);
            _sc_wr_u64(&w, figure_id);
            _sc_wr_u64(&w, 1);
            _sc_wr_u64(&w, 4);
            _f32(&w, 0.0f);
            _f32(&w, 0.0f);
            _f32(&w, 1.0f);
            _f32(&w, 1.0f);
            _sc_wr_record_end(&w);
        }
    }
    void* packet = NULL;
    void* arena = NULL;
    bool ok = _sc_wr_finish(
        &w, DVZ_SCENE_CALL_PACKET_BUILD, 1, 0, &packet, &out->packet_size, &arena,
        &out->arena_size);
    _sc_wr_free(&w);
    out->packet = (uint8_t*)packet;
    out->arena = (uint8_t*)arena;
    return ok;
}


static void _free_packet(ScPacket* p)
{
    dvz_free(p->packet);
    dvz_free(p->arena);
    memset(p, 0, sizeof(*p));
}



/* Apply a packet to a fresh scene; return the apply result and whether the scene and the session
   stayed untouched (no object, no epoch or sequence, not diverged). */
static DvzResult _apply_fresh(
    const uint8_t* packet, uint64_t size, const uint8_t* arena, uint64_t arena_size,
    bool* untouched)
{
    DvzScene* scene = dvz_scene();
    DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
    DvzResult res = dvz_scene_call_session_apply(session, packet, size, arena, arena_size, NULL);
    if (untouched != NULL)
        *untouched = scene->figure_count == 0 && scene->visual_count == 0 &&
                     dvz_scene_call_session_object_count(session) == 0 &&
                     dvz_scene_call_session_epoch(session) == 0 &&
                     dvz_scene_call_session_sequence(session) == 0 &&
                     !dvz_scene_call_session_diverged(session);
    dvz_scene_call_session_destroy(session);
    dvz_scene_destroy(scene);
    return res;
}



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

static int test_scene_calls_build(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    ScPacket p = {0};
    AT(_build(&p, false));

    DvzScene* scene = dvz_scene();
    DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
    AT(session != NULL);
    AT(dvz_scene_call_session_apply(
           session, p.packet, p.packet_size, p.arena, p.arena_size, NULL) == DVZ_OK);
    AT(dvz_scene_call_session_epoch(session) == 1);
    AT(dvz_scene_call_session_figure(session, 2) != NULL);
    AT(dvz_scene_call_session_figure(session, 3) == NULL); // a panel, not a figure
    AT(scene->figure_count == 1);
    uint32_t type = 0;
    AT(dvz_scene_call_session_object(session, 5, &type) != NULL && type == DVZ_SC_OBJ_VISUAL);
    uint32_t size[2] = {0};
    AT(dvz_scene_call_session_logical_size(session, size) && size[0] == 640 && size[1] == 480);

    // One build per session in stage 1.
    AT(dvz_scene_call_session_apply(
           session, p.packet, p.packet_size, p.arena, p.arena_size, NULL) != DVZ_OK);
    AT(!dvz_scene_call_session_diverged(session));

    // The canonical re-encoding is byte-identical.
    void* out_packet = NULL;
    void* out_arena = NULL;
    uint64_t out_size = 0, out_arena_size = 0;
    char error[256] = {0};
    AT(dvz_scene_call_reencode(
        p.packet, p.packet_size, p.arena, p.arena_size, &out_packet, &out_size, &out_arena,
        &out_arena_size, error, sizeof(error)));
    AT(out_size == p.packet_size && memcmp(out_packet, p.packet, out_size) == 0);
    AT(out_arena_size == p.arena_size && memcmp(out_arena, p.arena, out_arena_size) == 0);
    dvz_scene_call_buffer_free(out_packet);
    dvz_scene_call_buffer_free(out_arena);

    dvz_scene_call_session_destroy(session);
    dvz_scene_destroy(scene);
    _free_packet(&p);
    return 0;
}



typedef enum
{
    MUT_U8,
    MUT_U16,
    MUT_U32,
    MUT_U64,
    MUT_F64,
    MUT_TRUNCATE,
    MUT_ARENA_U8,
} ScMutKind;

typedef struct
{
    const char* name;
    ScMutKind kind;
    uint64_t offset; // packet offset, or arena offset for MUT_ARENA_U8
    uint64_t value;
    double fvalue;
} ScMut;



static int _expect_rejected(const ScPacket* p, const ScMut* m)
{
    // Truncated packets are copied into an allocation of exactly the truncated size, so a read
    // past the declared size hits the allocation boundary under ASan.
    const uint64_t size = m->kind == MUT_TRUNCATE ? m->value : p->packet_size;
    uint8_t* packet = (uint8_t*)dvz_malloc(size > 0 ? size : 1);
    uint8_t* arena = (uint8_t*)dvz_malloc(p->arena_size > 0 ? p->arena_size : 1);
    memcpy(packet, p->packet, size < p->packet_size ? size : p->packet_size);
    memcpy(arena, p->arena, p->arena_size);
    switch (m->kind)
    {
    case MUT_U8:
        packet[m->offset] = (uint8_t)m->value;
        break;
    case MUT_U16:
        dvz_packet_framing_put_u16(packet + m->offset, (uint16_t)m->value);
        break;
    case MUT_U32:
        dvz_packet_framing_put_u32(packet + m->offset, (uint32_t)m->value);
        break;
    case MUT_U64:
        dvz_packet_framing_put_u64(packet + m->offset, m->value);
        break;
    case MUT_F64:
    {
        uint64_t bits = 0;
        memcpy(&bits, &m->fvalue, sizeof(bits));
        dvz_packet_framing_put_u64(packet + m->offset, bits);
        break;
    }
    case MUT_TRUNCATE:
        break;
    case MUT_ARENA_U8:
        arena[m->offset] = (uint8_t)m->value;
        break;
    default:
        break;
    }
    bool untouched = false;
    DvzResult res = _apply_fresh(packet, size, arena, p->arena_size, &untouched);
    dvz_free(packet);
    dvz_free(arena);
    if (res == DVZ_OK || !untouched)
    {
        log_error(
            "scene-call negative case '%s' was %s", m->name,
            res == DVZ_OK ? "accepted" : "rejected after mutating the scene");
        return 1;
    }
    return 0;
}



static int test_scene_calls_negatives(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    ScPacket p = {0};
    AT(_build(&p, false));
    const ScSlots* s = &p.slots;
    const uint64_t rec1 =
        DVZ_PACKET_FRAMING_HEADER_SIZE + DVZ_PACKET_FRAMING_RECORD_SIZE + 8 * DVZ_SC_SESSION_SLOTS;
    const uint64_t engine = dvz_scene_call_engine_version();
    const uint64_t label_offset = dvz_packet_framing_get_u64(p.packet + s->label_offset);
    const uint64_t data_offset = dvz_packet_framing_get_u64(p.packet + s->data_offset);
    const double nan_value = NAN;

    const ScMut cases[] = {
        {"magic", MUT_U8, 0, 'X', 0.0},
        {"magic terminator", MUT_U8, 7, 1, 0.0},
        {"header size", MUT_U16, 8, 64, 0.0},
        {"major version", MUT_U16, 10, 2, 0.0},
        {"update kind (stage 2)", MUT_U16, 14, DVZ_SCENE_CALL_PACKET_UPDATE, 0.0},
        {"unknown kind", MUT_U16, 14, 9, 0.0},
        {"view packet before build", MUT_U16, 14, DVZ_SCENE_CALL_PACKET_VIEW, 0.0},
        {"packet flags", MUT_U32, 16, 1, 0.0},
        {"record count past the packet", MUT_U32, 20, 1000000, 0.0},
        {"record bytes", MUT_U64, 24, 8, 0.0},
        {"arena size", MUT_U64, 32, 7, 0.0},
        {"epoch zero", MUT_U64, 40, 0, 0.0},
        {"truncated packet", MUT_TRUNCATE, 0, 100, 0.0},
        {"record flags", MUT_U32, rec1 + 4, 1, 0.0},
        {"record reserved", MUT_U32, rec1 + 12, 1, 0.0},
        {"record payload offset", MUT_U64, rec1 + 16, 0, 0.0},
        {"record body not 8-aligned", MUT_U32, rec1 + 8, 12, 0.0},
        {"unknown call id", MUT_U32, rec1, 0x7777, 0.0},
        {"SessionInfo not first", MUT_U32, DVZ_PACKET_FRAMING_HEADER_SIZE, SC_SCENE, 0.0},
        {"schema digest", MUT_U8, s->digest, 0xAA, 0.0},
        {"unsupported group", MUT_U64, s->groups, 0x7, 0.0},
        {"undeclared group", MUT_U64, s->groups, 0x1, 0.0},
        {"logical width zero", MUT_U64, s->width, 0, 0.0},
        {"Datoviz version missing", MUT_U64, s->version, 0, 0.0},
        {"Datoviz version malformed", MUT_U64, s->version, UINT64_C(1) << 48, 0.0},
        {"Datoviz version newer minor", MUT_U64, s->version, engine + (UINT64_C(1) << 16), 0.0},
        {"Datoviz version newer major", MUT_U64, s->version, engine + (UINT64_C(1) << 32), 0.0},
        {"reserved flag bit (dvz_figure flags)", MUT_U64, s->figure_flags, 1, 0.0},
        {"high flag bit (dvz_figure flags)", MUT_U64, s->figure_flags, 0x80000000u, 0.0},
        {"truncated to the header", MUT_TRUNCATE, 0, DVZ_PACKET_FRAMING_HEADER_SIZE, 0.0},
        {"truncated inside SessionInfo", MUT_TRUNCATE, 0, rec1 - 8, 0.0},
        {"truncated by one byte", MUT_TRUNCATE, 0, p.packet_size - 1, 0.0},
        {"create id not sequential", MUT_U64, s->figure_id, 7, 0.0},
        {"unknown object id", MUT_U64, s->figure_scene, 99, 0.0},
        {"wrong object type", MUT_U64, s->add_visual_visual, 4, 0.0},
        {"object id 0 where required", MUT_U64, s->figure_scene, 0, 0.0},
        {"newer struct field count", MUT_U64, s->panel_struct_count, 5, 0.0},
        {"f32 high bits", MUT_U64, s->panel_width, UINT64_C(0x100000000) | 0x3F800000u, 0.0},
        {"f32 NaN", MUT_U64, s->panel_width, 0x7FC00000u, 0.0},
        {"f32 infinity", MUT_U64, s->panel_width, 0x7F800000u, 0.0},
        {"f64 NaN", MUT_F64, s->domain_min, 0, nan_value},
        {"f64 infinity", MUT_F64, s->domain_min, 0, INFINITY},
        {"enum out of range", MUT_U64, s->domain_dim, 17, 0.0},
        {"enum negative", MUT_U64, s->domain_dim, UINT64_MAX, 0.0},
        {"u32 out of range", MUT_U64, s->data_count, UINT64_C(1) << 33, 0.0},
        {"presence not boolean", MUT_U64, s->add_visual_presence, 2, 0.0},
        {"string offset past arena", MUT_U64, s->label_offset, p.arena_size, 0.0},
        {"string offset not aligned", MUT_U64, s->label_offset, label_offset + 1, 0.0},
        {"string offset overflow", MUT_U64, s->label_offset, UINT64_MAX - 8, 0.0},
        {"string length past NUL", MUT_U64, s->label_size, strlen(SC_LABEL) + 1, 0.0},
        {"string too long", MUT_U64, s->label_size, UINT64_C(1) << 40, 0.0},
        {"string NULL where required", MUT_U64, s->label_offset, DVZ_SC_NULL_OFFSET, 0.0},
        {"string inner NUL", MUT_ARENA_U8, label_offset + 1, 0, 0.0},
        {"string overlong UTF-8", MUT_ARENA_U8, label_offset + 2, 0xC0, 0.0},
        {"string invalid continuation", MUT_ARENA_U8, label_offset + 3, 0x41, 0.0},
        {"data size mismatch", MUT_U64, s->data_size, 24, 0.0},
        {"data count mismatch", MUT_U64, s->data_count, 4, 0.0},
        {"data span past arena", MUT_U64, s->data_offset, data_offset + p.arena_size, 0.0},
        {"data span overflow", MUT_U64, s->data_offset, UINT64_MAX - 15, 0.0},
    };
    int failed = 0;
    for (uint32_t i = 0; i < DVZ_SC_COUNT(cases); i++)
        failed += _expect_rejected(&p, &cases[i]);
    AT(failed == 0);

    // Stage 1 accepts only the exact schema digest: a packet from the previous reviewed schema
    // (before flag masks and the SessionInfo version) is refused, never reinterpreted.
    {
        static const uint8_t old_digest[32] = {0x9c, 0x89, 0xb3, 0x08, 0x1e, 0x34, 0x9e, 0x3c,
                                               0xa6, 0x25, 0xf2, 0xca, 0x27, 0xcc, 0xb6, 0xf0,
                                               0x1b, 0xcb, 0x9e, 0x9b, 0x5c, 0x44, 0x35, 0xf6,
                                               0x07, 0xa6, 0x03, 0x17, 0xf2, 0x4b, 0xe3, 0xdc};
        uint8_t saved[32];
        memcpy(saved, p.packet + s->digest, 32);
        memcpy(p.packet + s->digest, old_digest, 32);
        bool untouched = false;
        AT(_apply_fresh(p.packet, p.packet_size, p.arena, p.arena_size, &untouched) != DVZ_OK);
        AT(untouched);
        memcpy(p.packet + s->digest, saved, 32);
    }

    // The current engine version and an older patch or minor are accepted.
    if ((engine & 0xFFFF) > 0 || ((engine >> 16) & 0xFFFF) > 0)
    {
        const uint64_t older = (engine & 0xFFFF) > 0 ? engine - 1 : engine - (UINT64_C(1) << 16);
        dvz_packet_framing_put_u64(p.packet + s->version, older);
        AT(_apply_fresh(p.packet, p.packet_size, p.arena, p.arena_size, NULL) == DVZ_OK);
        dvz_packet_framing_put_u64(p.packet + s->version, engine);
    }

    // Surrogate check needs the next bytes too: make the label "\xED\xA0\x80" (U+D800).
    {
        ScMut m = {"surrogate U+D800", MUT_ARENA_U8, label_offset + 3, 0xA0, 0.0};
        uint8_t saved = p.arena[label_offset + 2];
        p.arena[label_offset + 2] = 0xED;
        AT(_expect_rejected(&p, &m) == 0);
        p.arena[label_offset + 2] = saved;
    }

    // The unmodified packet still applies (the cases above were rejected for their own cause).
    bool untouched = true;
    AT(_apply_fresh(p.packet, p.packet_size, p.arena, p.arena_size, &untouched) == DVZ_OK);
    AT(!untouched);
    _free_packet(&p);
    return 0;
}



static int test_scene_calls_divergence(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    ScPacket p = {0};
    AT(_build(&p, false));
    // A negative panel width is a valid wire value that dvz_panel() refuses during apply.
    float bad = -1.0f;
    uint32_t bits = 0;
    memcpy(&bits, &bad, sizeof(bits));
    dvz_packet_framing_put_u64(p.packet + p.slots.panel_width, bits);

    DvzScene* scene = dvz_scene();
    DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
    DvzDiagnosticReport report = {0};
    dvz_diagnostic_report_init(&report);
    AT(dvz_scene_call_session_apply(
           session, p.packet, p.packet_size, p.arena, p.arena_size, &report) != DVZ_OK);
    AT(dvz_scene_call_session_diverged(session));
    AT(dvz_diagnostic_report_count(&report) > 0);
    AT(strstr(dvz_scene_call_session_error(session), "dvz_panel") != NULL);
    // A diverged session refuses everything.
    const void* vp = NULL;
    const void* va = NULL;
    uint64_t vs = 0, vas = 0;
    AT(!dvz_scene_call_session_poll_view(session, &vp, &vs, &va, &vas));
    dvz_scene_call_session_destroy(session);
    dvz_scene_destroy(scene);
    _free_packet(&p);
    return 0;
}



static int test_scene_calls_view(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    ScPacket p = {0};
    AT(_build(&p, true));
    DvzScene* scene = dvz_scene();
    DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
    AT(dvz_scene_call_session_apply(
           session, p.packet, p.packet_size, p.arena, p.arena_size, NULL) == DVZ_OK);

    // A view packet with one set_domain record (current epoch, higher sequence).
    DvzScWriter w;
    _sc_wr_init(&w);
    AT(_sc_encode_panel_set_domain(&w, 3, DVZ_DIM_X, -0.25, 0.75));
    void *vp = NULL, *va = NULL;
    uint64_t vs = 0, vas = 0;
    AT(_sc_wr_finish(&w, DVZ_SCENE_CALL_PACKET_VIEW, 1, 5, &vp, &vs, &va, &vas));
    _sc_wr_free(&w);
    AT(dvz_scene_call_session_apply(session, vp, vs, va, vas, NULL) == DVZ_OK);
    AT(dvz_scene_call_session_sequence(session) == 5);
    DvzPanelView2DState state = {.struct_size = sizeof(DvzPanelView2DState)};
    DvzPanel* panel = (DvzPanel*)dvz_scene_call_session_object(session, 3, NULL);
    AT(panel != NULL && dvz_panel_view2d_state(panel, &state));
    AT(state.domain_x[0] == -0.25 && state.domain_x[1] == 0.75);
    // Replayed sequence and another epoch are refused.
    AT(dvz_scene_call_session_apply(session, vp, vs, va, vas, NULL) != DVZ_OK);
    dvz_packet_framing_put_u64((uint8_t*)vp + 48, 6);
    dvz_packet_framing_put_u64((uint8_t*)vp + 40, 2);
    AT(dvz_scene_call_session_apply(session, vp, vs, va, vas, NULL) != DVZ_OK);
    dvz_packet_framing_put_u64((uint8_t*)vp + 40, 1);
    // A view packet only carries view calls: a build record inside is refused.
    dvz_packet_framing_put_u32((uint8_t*)vp + DVZ_PACKET_FRAMING_HEADER_SIZE, SC_ADD_VISUAL);
    AT(dvz_scene_call_session_apply(session, vp, vs, va, vas, NULL) != DVZ_OK);
    AT(!dvz_scene_call_session_diverged(session));
    dvz_free(vp);
    dvz_free(va);

    // The destroyed visual id is no longer usable, and nothing changed: no view to report.
    const void *pp = NULL, *pa = NULL;
    uint64_t ps = 0, pas = 0;
    AT(!dvz_scene_call_session_poll_view(session, &pp, &ps, &pa, &pas));
    AT(dvz_scene_call_session_object(session, 5, NULL) == NULL);

    dvz_scene_call_session_destroy(session);
    dvz_scene_destroy(scene);
    _free_packet(&p);
    return 0;
}



static uint64_t _rng(uint64_t* state)
{
    uint64_t x = *state;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    *state = x;
    return x;
}



/* Left-button drag at the figure center through the router (press, drag start, drag, stop). */
static void _sc_drag(DvzInputRouter* router)
{
    DvzInputEvent event = {.type = DVZ_INPUT_EVENT_POINTER};
    DvzPointerEvent* pointer = &event.content.pointer;
    pointer->button = DVZ_POINTER_BUTTON_LEFT;
    pointer->window_size[0] = 640;
    pointer->window_size[1] = 480;
    pointer->content_scale = 1.0f;
    const DvzPointerEventType types[5] = {
        DVZ_POINTER_EVENT_PRESS, DVZ_POINTER_EVENT_DRAG_START, DVZ_POINTER_EVENT_DRAG,
        DVZ_POINTER_EVENT_DRAG_STOP, DVZ_POINTER_EVENT_RELEASE};
    for (uint32_t i = 0; i < 5; i++)
    {
        pointer->type = types[i];
        pointer->content.d.press_pos[0] = 320;
        pointer->content.d.press_pos[1] = 240;
        pointer->content.d.is_press_valid = true;
        pointer->content.d.last_pos[0] = 320;
        pointer->content.d.last_pos[1] = 240;
        pointer->content.d.shift[0] = i >= 2 ? 80.0f : 0.0f;
        pointer->content.d.shift[1] = i >= 2 ? 40.0f : 0.0f;
        pointer->pos[0] = 320 + pointer->content.d.shift[0];
        pointer->pos[1] = 240 + pointer->content.d.shift[1];
        dvz_input_emit_event(router, &event);
    }
}



/* Panzoom extent of the controller bound to a panel; false when none is bound. */
static bool _sc_extent(DvzPanel* panel, float* out)
{
    DvzController* controller = dvz_panel_controller(panel, DVZ_DIM_X);
    DvzPanzoom* pz = controller != NULL ? dvz_controller_panzoom(controller) : NULL;
    return pz != NULL && dvz_panzoom_extent(pz, out);
}



static uint32_t _sc_active_controllers(const DvzScene* scene)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < scene->controller_count; i++)
        n += scene->controllers[i].active ? 1u : 0u;
    return n;
}



/* Two overlapping figures: only the selected one receives drags and picks. */
static int test_scene_calls_selected_figure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    const uint32_t panels[2] = {1, 1}; // figure A = 2, panel 3; figure B = 4, panel 5
    ScPacket p = {0};
    AT(_build_figures(&p, 2, panels));
    DvzScene* scene = dvz_scene();
    DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
    AT(dvz_scene_call_session_apply(
           session, p.packet, p.packet_size, p.arena, p.arena_size, NULL) == DVZ_OK);
    DvzInputRouter* router = dvz_input_router();
    DvzPointerGestureHandler* gestures = dvz_pointer_gesture_handler(router);
    ANN(gestures);
    DvzInputResizeEvent resize = {
        .framebuffer_width = 640,
        .framebuffer_height = 480,
        .window_width = 640,
        .window_height = 480,
        .content_scale_x = 1.0f,
        .content_scale_y = 1.0f};
    dvz_input_emit_resize(router, &resize);
    DvzPanel* panel_a = (DvzPanel*)dvz_scene_call_session_object(session, 3, NULL);
    DvzPanel* panel_b = (DvzPanel*)dvz_scene_call_session_object(session, 5, NULL);
    ANN(panel_a);
    ANN(panel_b);

    // Nothing is selected yet: no pick target, and a panel or unknown id is not a figure.
    AT(dvz_scene_call_session_panel_at(session, 320, 240, NULL) == NULL);
    AT(!dvz_scene_call_session_select_figure(session, 3, router));
    AT(!dvz_scene_call_session_select_figure(session, 99, router));
    AT(dvz_scene_call_session_selected_figure(session) == 0);

    // Select B (the later figure, which the old all-panel loop never reached for picks).
    AT(dvz_scene_call_session_select_figure(session, 4, router));
    AT(dvz_scene_call_session_selected_figure(session) == 4);
    AT(dvz_panel_controller(panel_b, DVZ_DIM_X) != NULL);
    AT(dvz_panel_controller(panel_a, DVZ_DIM_X) == NULL);
    AT(panel_b->input_router == router && panel_a->input_router == NULL);
    double pos[2] = {0};
    AT(dvz_scene_call_session_panel_at(session, 320, 240, pos) == panel_b);

    float a0[4], a1[4], b0[4], b1[4], b2[4];
    AT(_sc_extent(panel_b, b0));
    _sc_drag(router);
    AT(_sc_extent(panel_b, b1));
    AT(b1[0] != b0[0]);                                   // B pans
    AT(dvz_panel_controller(panel_a, DVZ_DIM_X) == NULL); // A has nothing that could move

    // Switch to A: B keeps its controller and view, but stops receiving input.
    AT(dvz_scene_call_session_select_figure(session, 2, router));
    AT(panel_a->input_router == router && panel_b->input_router == NULL);
    AT(dvz_panel_controller(panel_b, DVZ_DIM_X) != NULL);
    AT(dvz_scene_call_session_panel_at(session, 320, 240, NULL) == panel_a);
    AT(_sc_extent(panel_a, a0));
    _sc_drag(router);
    AT(_sc_extent(panel_a, a1));
    AT(_sc_extent(panel_b, b2));
    AT(a1[0] != a0[0]);                  // A pans
    AT(memcmp(b1, b2, sizeof(b1)) == 0); // B does not move
    // Back to B: no second controller, its view is where the first drag left it.
    DvzController* controller_b = dvz_panel_controller(panel_b, DVZ_DIM_X);
    AT(dvz_scene_call_session_select_figure(session, 4, router));
    AT(dvz_panel_controller(panel_b, DVZ_DIM_X) == controller_b);
    // Both figures now have controllers: a drag moves B only.
    float a2[4], a3[4], b3[4];
    AT(_sc_extent(panel_a, a2));
    _sc_drag(router);
    AT(_sc_extent(panel_a, a3));
    AT(_sc_extent(panel_b, b3));
    AT(memcmp(a2, a3, sizeof(a2)) == 0);
    AT(b3[0] != b2[0]);
    // Outside every panel there is no pick target.
    AT(dvz_scene_call_session_panel_at(session, 700, 240, NULL) == NULL);

    dvz_pointer_gesture_handler_destroy(gestures);
    dvz_scene_call_session_destroy(session);
    dvz_scene_destroy(scene);
    dvz_input_router_destroy(router);
    _free_packet(&p);
    return 0;
}



/* Controller exhaustion while selecting a figure leaves no partial controller or route. */
static int test_scene_calls_select_failure(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    // 64 + 63 panzoom controllers fill the scene's 128 slots but one; the third figure needs 2.
    const uint32_t panels[3] = {64, 63, 2};
    ScPacket p = {0};
    AT(_build_figures(&p, 3, panels));
    const uint32_t fig_a = 2, fig_b = 2 + 65, fig_c = 2 + 65 + 64;
    DvzScene* scene = dvz_scene();
    DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
    AT(dvz_scene_call_session_apply(
           session, p.packet, p.packet_size, p.arena, p.arena_size, NULL) == DVZ_OK);
    DvzInputRouter* router = dvz_input_router();
    AT(dvz_scene_call_session_select_figure(session, fig_a, router));
    AT(dvz_scene_call_session_select_figure(session, fig_b, router));
    AT(_sc_active_controllers(scene) == 127);

    DvzPanel* c1 = (DvzPanel*)dvz_scene_call_session_object(session, fig_c + 1, NULL);
    DvzPanel* c2 = (DvzPanel*)dvz_scene_call_session_object(session, fig_c + 2, NULL);
    DvzPanel* b1 = (DvzPanel*)dvz_scene_call_session_object(session, fig_b + 1, NULL);
    ANN(c1);
    ANN(c2);
    ANN(b1);
    tst_expect_error_begin(suite);
    AT(!dvz_scene_call_session_select_figure(session, fig_c, router));
    (void)tst_expect_error_end(suite);
    // The controller made for C's first panel was destroyed and detached; B keeps its route.
    AT(_sc_active_controllers(scene) == 127);
    AT(dvz_panel_controller(c1, DVZ_DIM_X) == NULL);
    AT(dvz_panel_controller(c2, DVZ_DIM_X) == NULL);
    AT(c1->input_router == NULL && c2->input_router == NULL);
    AT(dvz_scene_call_session_selected_figure(session) == fig_b);
    AT(b1->input_router == router);
    AT(dvz_scene_call_session_panel_at(session, 320, 240, NULL) == b1);
    // Selecting B or A again still works (their controllers exist).
    AT(dvz_scene_call_session_select_figure(session, fig_b, router));
    AT(dvz_scene_call_session_select_figure(session, fig_a, router));
    AT(_sc_active_controllers(scene) == 127);

    dvz_scene_call_session_destroy(session);
    dvz_scene_destroy(scene);
    dvz_input_router_destroy(router);
    _free_packet(&p);
    return 0;
}


/* Mutated packets must be rejected or applied without memory errors (run under ASan). Each packet
   and arena is copied into an allocation of exactly its passed size, so truncation ends at an
   allocation boundary. A packet rejected during validation must leave the scene and the session
   unchanged. The count comes from DVZ_SCENE_CALLS_FUZZ_ITERATIONS (default 4000). */
static int test_scene_calls_fuzz(TstContext* suite, const TstCase* item)
{
    ANN(suite);
    ANN(item);
    ScPacket p = {0};
    AT(_build(&p, true));
    const char* env = getenv("DVZ_SCENE_CALLS_FUZZ_ITERATIONS");
    const uint64_t iterations = env != NULL ? strtoull(env, NULL, 10) : 4000;
    static const uint64_t interesting[] = {
        0,
        1,
        2,
        3,
        4,
        5,
        7,
        8,
        0x7F,
        0x80,
        0xFF,
        0xFFFF,
        0x7FFFFFFF,
        0x80000000,
        0xFFFFFFFF,
        UINT64_C(0x100000000),
        UINT64_MAX,
        UINT64_MAX - 7,
        0x7FC00000,
        0x7F800000,
        UINT64_C(0x7FF8000000000000),
        DVZ_SC_NULL_OFFSET};
    uint64_t state = UINT64_C(0x9E3779B97F4A7C15);
    uint8_t* packet = (uint8_t*)dvz_malloc(p.packet_size);
    uint8_t* arena = (uint8_t*)dvz_malloc(p.arena_size);
    DvzScene* scene = dvz_scene();
    uint64_t accepted = 0, rejected = 0, diverged = 0;
    // Mutated calls that reach the scene API may log errors; they are expected here.
    tst_expect_error_begin(suite);
    for (uint64_t it = 0; it < iterations; it++)
    {
        memcpy(packet, p.packet, p.packet_size);
        memcpy(arena, p.arena, p.arena_size);
        uint64_t size = p.packet_size;
        uint64_t arena_size = p.arena_size;
        const uint32_t edits = 1 + (uint32_t)(_rng(&state) % 4);
        for (uint32_t e = 0; e < edits; e++)
        {
            const uint64_t r = _rng(&state);
            switch (r % 7)
            {
            case 0: // bit flip in the packet
            {
                const uint64_t at = (r >> 8) % p.packet_size;
                packet[at] ^= (uint8_t)(1u << ((r >> 3) & 7));
                break;
            }
            case 1: // interesting 64-bit slot value (8-aligned)
            {
                const uint64_t at = ((r >> 8) % (p.packet_size / 8)) * 8;
                const uint64_t v = interesting[(r >> 3) % DVZ_SC_COUNT(interesting)];
                dvz_packet_framing_put_u64(packet + at, v);
                break;
            }
            case 2: // interesting 32-bit value anywhere (record prefixes)
            {
                const uint64_t at = ((r >> 8) % (p.packet_size / 4)) * 4;
                const uint64_t v = interesting[(r >> 3) % DVZ_SC_COUNT(interesting)];
                dvz_packet_framing_put_u32(packet + at, (uint32_t)v);
                break;
            }
            case 3: // arena byte
                arena[(r >> 8) % p.arena_size] = (uint8_t)(r >> 40);
                break;
            case 4: // truncation
                size = (r >> 8) % (size + 1);
                break;
            case 5: // arena truncation
                arena_size = (r >> 8) % (arena_size + 1);
                break;
            default: // random byte
                packet[(r >> 8) % p.packet_size] = (uint8_t)(r >> 40);
                break;
            }
        }
        uint8_t* exact_packet = (uint8_t*)malloc(size > 0 ? size : 1);
        uint8_t* exact_arena = (uint8_t*)malloc(arena_size > 0 ? arena_size : 1);
        AT(exact_packet != NULL && exact_arena != NULL);
        memcpy(exact_packet, packet, size);
        memcpy(exact_arena, arena, arena_size);
        const uint32_t figures_before = scene->figure_count;
        const uint32_t visuals_before = scene->visual_count;
        DvzSceneCallSession* session = dvz_scene_call_session(scene, NULL);
        if (dvz_scene_call_session_apply(
                session, exact_packet, size, exact_arena, arena_size, NULL) == DVZ_OK)
            accepted++;
        else if (dvz_scene_call_session_diverged(session))
            diverged++; // validation passed, a scene call refused the value during apply
        else
        {
            rejected++;
            AT(scene->figure_count == figures_before);
            AT(scene->visual_count == visuals_before);
            AT(dvz_scene_call_session_object_count(session) == 0);
            AT(dvz_scene_call_session_epoch(session) == 0);
            AT(dvz_scene_call_session_sequence(session) == 0);
        }
        dvz_scene_call_session_destroy(session);
        void* rp = NULL;
        void* ra = NULL;
        uint64_t rs = 0, ras = 0;
        if (dvz_scene_call_reencode(
                exact_packet, size, exact_arena, arena_size, &rp, &rs, &ra, &ras, NULL, 0))
        {
            dvz_scene_call_buffer_free(rp);
            dvz_scene_call_buffer_free(ra);
        }
        free(exact_packet);
        free(exact_arena);
        // Accepted packets add objects; start from a fresh scene regularly.
        if ((it & 63) == 63)
        {
            dvz_scene_destroy(scene);
            scene = dvz_scene();
        }
    }
    (void)tst_expect_error_end(suite);
    log_info(
        "scene-call fuzz: %llu mutated packets, %llu accepted, %llu rejected unchanged, "
        "%llu diverged during apply",
        (unsigned long long)iterations, (unsigned long long)accepted, (unsigned long long)rejected,
        (unsigned long long)diverged);
    AT(rejected > 0);
    dvz_scene_destroy(scene);
    dvz_free(packet);
    dvz_free(arena);
    _free_packet(&p);
    return 0;
}



int test_scene_scene_calls(TstSuite* suite)
{
    ANN(suite);
    const char* tags = "scene,scene_calls";

    TST_MODULE(suite, "scene");
    TST_GROUP("scene_calls");

    TST_CASE(test_scene_calls_build);
    TST_CASE(test_scene_calls_negatives);
    TST_CASE(test_scene_calls_divergence);
    TST_CASE(test_scene_calls_view);
    TST_CASE(test_scene_calls_selected_figure);
    TST_CASE(test_scene_calls_select_failure);
    TST_CASE(test_scene_calls_fuzz);
    return 0;
}
