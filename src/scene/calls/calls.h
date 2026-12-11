/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Scene-call sessions (stage 1, internal header)                                               */
/*************************************************************************************************/

/*
 * A scene-call packet carries allow-listed Datoviz scene API calls (spec/bindings/scene_calls.yml)
 * in the DRP2 packet envelope with its own magic `DVSCALL\0`. A session applies packets to one
 * scene: it validates the whole packet before any call, keeps a typed object table, and applies
 * the calls in order. DRP2 never accepts these packets; the scene the session builds emits DRP2.
 *
 * This header is internal in stage 1: it is not installed and not in the public ctypes bindings.
 * Python reaches it through a test-only binding in datoviz/scene_calls.py.
 */

#ifndef DVZ_HEADER_SCENE_CALLS
#define DVZ_HEADER_SCENE_CALLS



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/scene.h"
#include "datoviz/scene/frame_plan.h"



/*************************************************************************************************/
/*  Types                                                                                        */
/*************************************************************************************************/

typedef struct DvzSceneCallSession DvzSceneCallSession;
typedef struct DvzSceneCallSessionDesc DvzSceneCallSessionDesc;

typedef enum
{
    DVZ_SCENE_CALL_PACKET_BUILD = 1,  // create objects and set their initial state
    DVZ_SCENE_CALL_PACKET_UPDATE = 2, // change existing objects only (stage 2: refused)
    DVZ_SCENE_CALL_PACKET_VIEW = 3,   // view state only; may flow in both directions
} DvzSceneCallPacketKind;

struct DvzSceneCallSessionDesc
{
    uint32_t struct_size;
    uint32_t flags;
    uint32_t max_objects;      // default 65536
    uint64_t max_packet_bytes; // default 64 MiB
    uint64_t max_blob_bytes;   // default 1 GiB; bounds the arena in stage 1
};



EXTERN_C_ON

/*************************************************************************************************/
/*  Functions                                                                                    */
/*************************************************************************************************/

/**
 * Return the default session descriptor.
 *
 * @return default descriptor
 */
DVZ_EXPORT DvzSceneCallSessionDesc dvz_scene_call_session_desc(void);



/**
 * Create a session that applies scene-call packets to one scene.
 *
 * The scene stays owned by the caller and must outlive the session.
 *
 * @param scene the scene
 * @param desc session descriptor, or NULL for defaults
 * @return the session, or NULL on invalid arguments
 */
DVZ_EXPORT DvzSceneCallSession*
dvz_scene_call_session(DvzScene* scene, const DvzSceneCallSessionDesc* desc);



/**
 * Validate and apply one scene-call packet.
 *
 * The whole packet is validated before any call. A structural failure rejects the packet with no
 * scene mutation. A call failing during apply marks the session diverged.
 *
 * @param session the session
 * @param packet packet bytes
 * @param packet_size packet size
 * @param arena arena bytes (nullable when the arena is empty)
 * @param arena_size arena size
 * @param report diagnostic report receiving the rejection cause (nullable)
 * @return DVZ_OK on success, DVZ_ERROR otherwise
 */
DVZ_EXPORT DvzResult dvz_scene_call_session_apply(
    DvzSceneCallSession* session, const void* packet, uint64_t packet_size, const void* arena,
    uint64_t arena_size, DvzDiagnosticReport* report);



/**
 * Return a figure created by the session.
 *
 * @param session the session
 * @param object_id figure object id
 * @return the figure, or NULL when the id is not a live figure
 */
DVZ_EXPORT DvzFigure*
dvz_scene_call_session_figure(const DvzSceneCallSession* session, uint32_t object_id);



/**
 * Return the number of object ids the session allocated (live or destroyed).
 *
 * @param session the session
 * @return the highest object id
 */
DVZ_EXPORT uint32_t dvz_scene_call_session_object_count(const DvzSceneCallSession* session);



/**
 * Return a live object of the session, for players that attach host behaviour (input).
 *
 * @param session the session
 * @param object_id object id
 * @param out_type output object type code (scene_calls.yml objects), nullable
 * @return the object, or NULL when the id is not live
 */
DVZ_EXPORT void* dvz_scene_call_session_object(
    const DvzSceneCallSession* session, uint32_t object_id, uint32_t* out_type);



/**
 * Return the logical figure size declared by the build packet SessionInfo.
 *
 * @param session the session
 * @param out_size output logical width and height
 * @return whether a build packet was applied
 */
DVZ_EXPORT bool
dvz_scene_call_session_logical_size(const DvzSceneCallSession* session, uint32_t* out_size);



/**
 * Return the session epoch (the epoch of the applied build packet).
 *
 * @param session the session
 * @return the epoch
 */
DVZ_EXPORT uint64_t dvz_scene_call_session_epoch(const DvzSceneCallSession* session);



/**
 * Return the last applied or produced packet sequence.
 *
 * @param session the session
 * @return the sequence
 */
DVZ_EXPORT uint64_t dvz_scene_call_session_sequence(const DvzSceneCallSession* session);



/**
 * Produce a view packet when a panel's visible domain changed since the last report.
 *
 * The packet holds `dvz_panel_set_domain` records with the visible domains. The returned buffers
 * are owned by the session and stay valid until the next poll or the session destruction.
 *
 * @param session the session
 * @param packet output packet pointer
 * @param packet_size output packet size
 * @param arena output arena pointer
 * @param arena_size output arena size
 * @return whether a view packet was produced
 */
DVZ_EXPORT bool dvz_scene_call_session_poll_view(
    DvzSceneCallSession* session, const void** packet, uint64_t* packet_size, const void** arena,
    uint64_t* arena_size);



/**
 * Return the last rejection or apply error message.
 *
 * @param session the session
 * @return a NUL-terminated message, empty when none
 */
DVZ_EXPORT const char* dvz_scene_call_session_error(const DvzSceneCallSession* session);



/**
 * Return whether a call failed during apply; a new session is needed in stage 1.
 *
 * @param session the session
 * @return whether the session diverged
 */
DVZ_EXPORT bool dvz_scene_call_session_diverged(const DvzSceneCallSession* session);



/**
 * Return the capability groups this engine applies (bit mask, see scene_calls.yml groups).
 *
 * @return the group mask
 */
DVZ_EXPORT uint64_t dvz_scene_call_groups(void);



/**
 * Make one session figure the input figure of a player.
 *
 * The first selection of a figure binds one panzoom controller (XY) to each of its panels. Every
 * selection connects the figure's panels to `router` and disconnects every other session panel,
 * so gestures and picks never reach a figure that is not displayed. Controllers of a previously
 * selected figure stay bound, so its view survives a switch back.
 *
 * On failure nothing changes: controllers created by this call are destroyed and the previous
 * selection keeps its input route.
 *
 * @param session the session (built, not diverged)
 * @param object_id figure object id
 * @param router input router of the player
 * @return true on success
 */
DVZ_EXPORT bool dvz_scene_call_session_select_figure(
    DvzSceneCallSession* session, uint32_t object_id, DvzInputRouter* router);



/**
 * Return the object id of the selected input figure.
 *
 * @param session the session
 * @return the figure object id, or 0 before the first selection
 */
DVZ_EXPORT uint32_t dvz_scene_call_session_selected_figure(const DvzSceneCallSession* session);



/**
 * Return the selected figure's panel under a figure-pixel position.
 *
 * Only panels of the selected figure are searched, in creation order.
 *
 * @param session the session
 * @param x figure-pixel x
 * @param y figure-pixel y
 * @param out_panel_px the position in that panel's pixels (nullable)
 * @return the panel, or NULL when no selected-figure panel contains the position
 */
DVZ_EXPORT DvzPanel* dvz_scene_call_session_panel_at(
    const DvzSceneCallSession* session, float x, float y, double* out_panel_px);



/**
 * Return this engine's Datoviz version as written in SessionInfo.
 *
 * @return packed `major << 32 | minor << 16 | patch`
 */
DVZ_EXPORT uint64_t dvz_scene_call_engine_version(void);



/**
 * Return the 32-byte schema digest of the compiled allow-list and codec.
 *
 * @return pointer to 32 bytes
 */
DVZ_EXPORT const uint8_t* dvz_scene_call_schema_digest(void);



/**
 * Register an existing scene object under an id, for a recorder applying view packets to the
 * scene it recorded.
 *
 * @param session the session
 * @param object_id id, which must be the next id
 * @param type object type code (scene_calls.yml objects)
 * @param subtype visual type for visuals, 0 otherwise
 * @param ptr the object
 * @return DVZ_OK on success
 */
DVZ_EXPORT DvzResult dvz_scene_call_session_adopt(
    DvzSceneCallSession* session, uint32_t object_id, uint32_t type, uint32_t subtype, void* ptr);



/**
 * Mark an adopting session as built at an epoch so it accepts view packets.
 *
 * @param session the session
 * @param epoch the recorded build epoch
 * @return DVZ_OK on success
 */
DVZ_EXPORT DvzResult
dvz_scene_call_session_mark_built(DvzSceneCallSession* session, uint64_t epoch);



/**
 * Destroy a session. The scene and the objects the session created stay alive.
 *
 * @param session the session
 */
DVZ_EXPORT void dvz_scene_call_session_destroy(DvzSceneCallSession* session);



/**
 * Decode a packet structurally and re-encode it canonically (codec tests, no object table).
 *
 * @param packet packet bytes
 * @param packet_size packet size
 * @param arena arena bytes
 * @param arena_size arena size
 * @param out_packet output packet, free with dvz_scene_call_buffer_free()
 * @param out_packet_size output packet size
 * @param out_arena output arena, free with dvz_scene_call_buffer_free()
 * @param out_arena_size output arena size
 * @param error output error message buffer (nullable)
 * @param error_size error buffer size
 * @return whether the packet decoded
 */
DVZ_EXPORT bool dvz_scene_call_reencode(
    const void* packet, uint64_t packet_size, const void* arena, uint64_t arena_size,
    void** out_packet, uint64_t* out_packet_size, void** out_arena, uint64_t* out_arena_size,
    char* error, uint32_t error_size);



/**
 * Free a buffer returned by the scene-call codec.
 *
 * @param ptr the buffer
 */
DVZ_EXPORT void dvz_scene_call_buffer_free(void* ptr);



EXTERN_C_OFF

#endif
