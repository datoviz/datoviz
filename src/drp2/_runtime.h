/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  DRP2 runtime internals                                                                       */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include <stdbool.h>
#include <stdint.h>

#include "datoviz/drp2/runtime.h"

#if DVZ_DRP2_HAS_VKLITE
#include <volk.h>
#include "datoviz/stream/frame_stream.h"
#include "datoviz/vklite/buffers.h"
#include "datoviz/vklite/commands.h"
#include "datoviz/vklite/compute.h"
#include "datoviz/vklite/descriptors.h"
#include "datoviz/vklite/graphics.h"
#include "datoviz/vklite/images.h"
#include "datoviz/vklite/rendering.h"
#include "datoviz/vklite/sampler.h"
#include "datoviz/vklite/shader.h"
#include "datoviz/vklite/slots.h"
#endif



/*************************************************************************************************/
/*  Constants                                                                                    */
/*************************************************************************************************/

#define DVZ_DRP2_RUNTIME_INITIAL_OBJECT_CAPACITY 64
#define DVZ_DRP2_RGBA8_BYTES_PER_TEXEL 4



/*************************************************************************************************/
/*  Enums                                                                                        */
/*************************************************************************************************/

typedef enum
{
    DRP2_OBJECT_NONE,
    DRP2_OBJECT_BUFFER,
    DRP2_OBJECT_TEXTURE,
    DRP2_OBJECT_SHADER_VERTEX,
    DRP2_OBJECT_SHADER_FRAGMENT,
    DRP2_OBJECT_SHADER_COMPUTE,
    DRP2_OBJECT_RENDER_PIPELINE,
    DRP2_OBJECT_COMPUTE_PIPELINE,
    DRP2_OBJECT_SAMPLER,
    DRP2_OBJECT_BIND_GROUP_LAYOUT,
    DRP2_OBJECT_BIND_GROUP,
    DRP2_OBJECT_ENCODER,
    DRP2_OBJECT_RENDER_PASS,
    DRP2_OBJECT_COMPUTE_PASS,
    DRP2_OBJECT_COMMAND_BUFFER,
} Drp2ObjectKind;



/** Provenance of a buffer's latest CreateBuffer definition. External registrations stay NONE. */
typedef enum
{
    DRP2_BUFFER_DEFINITION_NONE,
    DRP2_BUFFER_DEFINITION_CURRENT_EXECUTION,
    DRP2_BUFFER_DEFINITION_COMMITTED_EXECUTION,
} Drp2BufferDefinition;


typedef enum
{
    DRP2_TEXTURE_ACCESS_NONE,
    DRP2_TEXTURE_ACCESS_TRANSFER_READ,
    DRP2_TEXTURE_ACCESS_TRANSFER_WRITE,
    DRP2_TEXTURE_ACCESS_SAMPLED_READ,
    DRP2_TEXTURE_ACCESS_COLOR_ATTACHMENT,
    DRP2_TEXTURE_ACCESS_COLOR_ATTACHMENT_READ,
    DRP2_TEXTURE_ACCESS_COLOR_ATTACHMENT_WRITE,
    DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT,
    DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT_READ,
    DRP2_TEXTURE_ACCESS_DEPTH_ATTACHMENT_WRITE,
    DRP2_TEXTURE_ACCESS_STORAGE_TEXTURE_READ,
    DRP2_TEXTURE_ACCESS_STORAGE_TEXTURE_READ_WRITE,
} Drp2TextureAccess;



/* Host-declared state of one borrowed recording generation. */
typedef enum
{
    DRP2_FRAME_FREE,
    DRP2_FRAME_OPEN,
    DRP2_FRAME_SUBMITTED,
    DRP2_FRAME_COMPLETED,
    DRP2_FRAME_DISCARDED,
} Drp2FrameState;



/* Internal allocation boundaries for regressions. Semantic sites cover cloning, not table growth. */
typedef enum
{
    DRP2_TEST_ALLOC_NONE,
    DRP2_TEST_ALLOC_SEMANTIC_OBJECTS,
    DRP2_TEST_ALLOC_SEMANTIC_REFERENCES,
    DRP2_TEST_ALLOC_SEMANTIC_READBACKS,
    DRP2_TEST_ALLOC_BUFFER_WRAPPER,
    DRP2_TEST_ALLOC_DESCRIPTOR_REPLACEMENTS,
    DRP2_TEST_ALLOC_DESCRIPTOR_WRAPPER,
    DRP2_TEST_ALLOC_DEFERRED_RESERVE,
    DRP2_TEST_ALLOC_OWNED_COMMANDS,
} Drp2TestAllocationSite;



/*************************************************************************************************/
/*  Structs                                                                                      */
/*************************************************************************************************/

typedef struct Drp2Object Drp2Object;
typedef struct Drp2RuntimeState Drp2RuntimeState;
typedef struct Drp2WorkReference Drp2WorkReference;
typedef struct Drp2PendingReadback Drp2PendingReadback;
#if DVZ_DRP2_HAS_VKLITE
typedef struct Drp2VkliteObject Drp2VkliteObject;
typedef struct Drp2VkliteState Drp2VkliteState;
#endif


typedef struct DvzDrp2RuntimeTiming
{
    uint64_t semantic_validation_ns;
    uint64_t backend_ns;
    uint64_t semantic_commit_ns;
} DvzDrp2RuntimeTiming;


/* One recording generation; stored at index (generation - 1) % DVZ_DRP2_MAX_PENDING_FRAMES. */
typedef struct Drp2FrameRecord
{
    uint64_t generation;
    Drp2FrameState state;
    /* Borrowed command-buffer handle value, compared only to identify reattachment. */
    uintptr_t command_buffer;
} Drp2FrameRecord;

struct DvzDrp2Runtime
{
    DvzDevice* device;
    DvzVma* allocator;
    bool semantic_only;
    bool timing_enabled;
    bool backend_failed;
    Drp2TestAllocationSite test_alloc_site;
    /* One-based matching ordinal across calls; zero disables injection. Reset disarms it. */
    uint32_t test_alloc_fail_at;
    DvzDrp2RuntimeTiming last_timing;
    Drp2RuntimeState* semantic_state;
#if DVZ_DRP2_HAS_VKLITE
    Drp2VkliteState* vklite_state;
#endif
    /* Process-unique instance identity; never reused, including after reset. */
    uint64_t frame_runtime_id;
    /* Newest issued generation. Generations are never reused within one runtime object. */
    uint64_t frame_latest;
    /* Every generation <= frame_frontier is completed or discarded and has no record. */
    uint64_t frame_frontier;
    /* The next execute records into the open generation's command buffer. */
    bool frame_armed;
    Drp2FrameRecord frames[DVZ_DRP2_MAX_PENDING_FRAMES];
};


void _dvz_drp2_runtime_timing_enable(DvzDrp2Runtime* runtime, bool enabled);

bool _dvz_drp2_runtime_timing_get(const DvzDrp2Runtime* runtime, DvzDrp2RuntimeTiming* timing);


struct Drp2Object
{
    uint64_t id;
    Drp2ObjectKind kind;
    Drp2BufferDefinition buffer_definition;
    uint64_t size;
    uint32_t usage;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t sample_count;
    uint32_t vertex_buffer_slots;
    uint64_t vertex_shader_module_id;
    uint64_t fragment_shader_module_id;
    uint64_t compute_shader_module_id;
    uint32_t bind_group_layout_count;
    uint64_t bind_group_layout_ids[DVZ_DRP2_MAX_BIND_GROUPS];
    uint32_t layout_entry_count;
    DvzDrp2BindGroupLayoutEntry layout_entries[DVZ_DRP2_MAX_BINDINGS];
    uint64_t bind_group_layout_id;
    uint32_t bind_group_entry_count;
    DvzDrp2BindGroupEntry bind_group_entries[DVZ_DRP2_MAX_BINDINGS];
    bool destroyed;
    bool borrowed_frame_target;
    bool referenced_by_work;
    bool open;
    bool submitted;
    bool external_timeline_pending;
    uint32_t pending_readback_count;
    uint64_t external_timeline_wait_value;
    uint64_t external_timeline_signal_value;
    uint64_t external_timeline_last_signal_value;
    uint64_t encoder_id;
    uint64_t pipeline_id;
    uint32_t bound_vertex_mask;
    bool index_buffer_bound;
    uint32_t bound_bind_group_mask;
    uint64_t render_pipeline_id;
    uint32_t render_bound_vertex_mask;
    bool render_index_buffer_bound;
    uint32_t render_bound_bind_group_mask;
    bool has_depth_attachment;
    uint32_t color_attachment_count;
    uint32_t color_attachment_formats[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t depth_attachment_format;
    uint32_t vertex_binding_count;
    uint32_t vertex_binding_strides[16];
    uint32_t vertex_binding_step_modes[16];
    uint32_t vertex_attr_count;
    uint32_t vertex_attr_bindings[16];
    uint64_t bound_vertex_buffer_ids[16];
    uint64_t bound_vertex_buffer_offsets[16];
    uint64_t index_buffer_id;
    uint64_t index_buffer_offset;
    uint32_t index_format_size;
    uint32_t raster_sample_count;
    bool alpha_to_coverage_enabled;
    bool depth_write_enabled;
    uint32_t depth_compare_op;
    float viewport_x;
    float viewport_y;
    float viewport_width;
    float viewport_height;
    float scissor_x;
    float scissor_y;
    float scissor_width;
    float scissor_height;
};


struct Drp2WorkReference
{
    uint64_t owner_id;
    uint64_t resource_id;
    Drp2ObjectKind kind;
};


struct Drp2PendingReadback
{
    uint64_t submission_id;
    uint64_t buffer_id;
    uint64_t offset;
    uint64_t size;
};


struct Drp2RuntimeState
{
    bool hello_seen;
    bool reply_seen;
    bool failed;
    uint32_t capacity;
    uint32_t count;
    Drp2Object* objects;
    uint32_t reference_capacity;
    uint32_t reference_count;
    Drp2WorkReference* references;
    uint32_t pending_readback_capacity;
    uint32_t pending_readback_count;
    Drp2PendingReadback* pending_readbacks;
};

#if DVZ_DRP2_HAS_VKLITE
typedef enum
{
    DRP2_SAMPLE_PIXEL,
    DRP2_SAMPLE_SURFACE,
    DRP2_SAMPLE_PATH,
} Drp2SamplePolicy;

struct Drp2VkliteObject
{
    uint64_t id;
    Drp2ObjectKind kind;
    DvzBuffer* buffer;
    DvzImages* images;
    DvzImageViews* views;
    DvzShader* shader;
    Drp2SamplePolicy sample_policy;
    DvzGraphics* graphics;
    DvzCompute* compute;
    DvzSlots* slots;
    DvzDescriptors* descriptors;
    DvzSampler* sampler;
    DvzCommands* commands;
    DvzRendering* rendering;
    DvzImages* depth_images;
    DvzImageViews* depth_views;
    VkImage depth_image;
    VkImageView depth_image_view;
    VkCommandBuffer command_buffer;
    /* Frame targets: newest recording generation attached to this target; 0 after retirement. */
    uint64_t frame_generation;
    VkImageView image_view;
    VkImageLayout image_layout;
    Drp2TextureAccess texture_access;
    VkImageLayout depth_image_layout;
    Drp2TextureAccess depth_texture_access;
    uint64_t texture_id;
    uint64_t sampler_id;
    uint64_t bind_group_layout_id;
    uint32_t layout_entry_count;
    DvzDrp2BindGroupLayoutEntry layout_entries[DVZ_DRP2_MAX_BINDINGS];
    uint32_t bind_group_entry_count;
    DvzDrp2BindGroupEntry bind_group_entries[DVZ_DRP2_MAX_BINDINGS];
    uint32_t color_target_count;
    uint64_t color_target_ids[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t deferred_resolve_count;
    uint64_t deferred_resolve_src_ids[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint64_t deferred_resolve_dst_ids[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t deferred_resolve_x[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t deferred_resolve_y[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t deferred_resolve_width[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t deferred_resolve_height[DVZ_DRP2_MAX_COLOR_ATTACHMENTS];
    uint32_t usage;
    uint32_t format;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t sample_count;
    float viewport_x;
    float viewport_y;
    float viewport_width;
    float viewport_height;
    float scissor_x;
    float scissor_y;
    float scissor_width;
    float scissor_height;
    uint64_t current_pipeline_id;
    VkPipelineLayout combined_pipeline_layout; /* owned combined layout for two-set pipelines */
    VkDevice         combined_layout_device;   /* VkDevice needed to destroy combined_pipeline_layout */
    bool borrowed_slots;
    bool borrowed_buffer;
    bool borrowed_commands;
    bool rendering_active;
    bool borrowed_frame_target;
    bool borrowed_frame_depth;
    DvzSemaphore* external_timeline_semaphore;
    bool external_timeline_pending;
    bool destroyed;
};


typedef struct Drp2DeferredDestroy Drp2DeferredDestroy;

/* Deferred generation for objects used by a submission whose completion is unproven. Frame
   frontiers never reach it; only a checked device wait, reset or destroy retires the object. */
#define DRP2_UNPROVEN_GENERATION UINT64_MAX

struct Drp2DeferredDestroy
{
    /* Destroy once every recording generation <= this value is completed or discarded. */
    uint64_t generation;
    Drp2VkliteObject object;
};


struct Drp2VkliteState
{
    DvzDrp2Runtime* runtime;
    uint32_t capacity;
    uint32_t count;
    Drp2VkliteObject* objects;
    uint32_t deferred_capacity;
    uint32_t deferred_count;
    Drp2DeferredDestroy* deferred;
    /* Borrowed recording armed for the current execute only, with its generation. */
    VkCommandBuffer active_borrowed_command_buffer;
    uint64_t active_generation;
};

#endif



/*************************************************************************************************/
/*  Function prototypes                                                                          */
/*************************************************************************************************/

DvzDrp2ValidationResult _drp2_ok(void);
bool _drp2_test_allocation_fail(DvzDrp2Runtime* runtime, Drp2TestAllocationSite site);
DvzDrp2ValidationResult _drp2_fail(DvzDrp2ValidationCode code, uint32_t command_index);
bool _drp2_range_overflows(uint64_t offset, uint64_t size, uint64_t total);
uint64_t _drp2_texture_layout_size(
    uint32_t depth, uint32_t bytes_per_row, uint32_t rows_per_image);
bool _drp2_texture_format_bytes_per_texel(uint32_t format, uint32_t* out_bytes);
bool _drp2_runtime_state_ensure_capacity(Drp2RuntimeState* state);
Drp2Object* _drp2_find_any_object(Drp2RuntimeState* state, uint64_t id);
Drp2Object* _drp2_add_object(Drp2RuntimeState* state, uint64_t id, Drp2ObjectKind kind);
bool _drp2_pending_readback_release(
    Drp2RuntimeState* state, uint64_t buffer_id, uint64_t offset, uint64_t size);
void _drp2_runtime_state_cleanup(Drp2RuntimeState* state);
bool _drp2_runtime_state_ensure(DvzDrp2Runtime* runtime);
bool _drp2_runtime_state_commit(DvzDrp2Runtime* runtime, Drp2RuntimeState* next_state);
DvzDrp2ValidationResult _drp2_runtime_validate_stream(
    DvzDrp2Runtime* runtime, const DvzDrp2CommandStream* stream,
    Drp2RuntimeState* next_state);
// Any recording generation is open, or submitted but not declared completed.
bool _drp2_frames_pending(const DvzDrp2Runtime* runtime);
// The open recording, or NULL. At most one recording is open at a time.
const Drp2FrameRecord* _drp2_frame_open_record(const DvzDrp2Runtime* runtime);

#if DVZ_DRP2_HAS_VKLITE
bool _drp2_frame_target_valid(uint64_t texture_id, const DvzStreamFrame* frame);
// Open or continue a borrowed recording without a frame target and arm the next execute.
bool _dvz_drp2_runtime_begin_borrowed_recording(
    DvzDrp2Runtime* runtime, VkCommandBuffer command_buffer, DvzDrp2FrameToken* token);
bool _vklite_ensure_capacity(Drp2VkliteState* state);
Drp2VkliteObject* _vklite_find(Drp2VkliteState* state, uint64_t id);
Drp2VkliteObject* _vklite_add(
    Drp2VkliteState* state, uint64_t id, Drp2ObjectKind kind);
void _vklite_destroy_object(Drp2VkliteObject* object);
void _vklite_destroy_object_slot(Drp2VkliteState* state, Drp2VkliteObject* object);
DvzDrp2ValidationResult _vklite_fail_destroy_object(
    Drp2VkliteObject* object, DvzDrp2ValidationCode code, uint32_t command_index);
bool _vklite_attach_frame_target(
    DvzDrp2Runtime* runtime, uint64_t texture_id, const DvzStreamFrame* frame,
    uint64_t generation);
bool _vklite_retire_frame_target_depth(
    Drp2VkliteState* state, Drp2VkliteObject* object);
Drp2VkliteObject* _vklite_defer_render_pass_depth(
    Drp2VkliteState* state, Drp2VkliteObject* pass);
DvzDrp2ValidationResult _vklite_execute(
    DvzDrp2Runtime* runtime, const DvzDrp2CommandStream* stream);
VkImageView _vklite_object_image_view(const Drp2VkliteObject* object);
void _vklite_state_cleanup(Drp2VkliteState* state);
bool _vklite_defer_destroy_object(
    Drp2VkliteState* state, Drp2VkliteObject* object, uint64_t generation);
bool _vklite_deferred_reserve(Drp2VkliteState* state, uint32_t additional_count);
// Newest recording generation that may still use live objects, or 0 when none is pending.
uint64_t _vklite_retirement_generation(const Drp2VkliteState* state);
// Free deferred objects and frame-target depth of every generation <= frontier.
void _vklite_retire_generations(Drp2VkliteState* state, uint64_t frontier);
// Wait for the device; true when completion is proven or device loss permits teardown.
bool _vklite_device_wait_proof(DvzDevice* device);
// Keep an owned object whose submitted work has no completion proof until a checked device wait.
bool _vklite_retain_unproven(Drp2VkliteState* state, Drp2VkliteObject* object);
bool _vklite_flush_deferred(Drp2VkliteState* state);
// Flush deferred objects or wait for the device; false when completion is unproven.
bool _vklite_quiescent_proof(Drp2VkliteState* state);
DvzCommands* _vklite_owned_commands_create(DvzDevice* device);
int _vklite_owned_commands_begin(DvzCommands* cmds);
int _vklite_owned_commands_end(DvzCommands* cmds);
void _vklite_owned_commands_destroy(DvzCommands* cmds);
DvzCommands* _vklite_borrowed_frame_commands_create(
    DvzDevice* device, VkCommandBuffer command_buffer);
void _vklite_borrowed_frame_commands_free(DvzCommands* cmds);
DvzDrp2ValidationResult _vklite_owned_commands_end_submit(
    DvzCommands* cmds, uint32_t command_index);
// Borrowed transfers execute outside render passes; semaphore handoffs require standalone execution.
DvzCommands* _vklite_commands_begin(Drp2VkliteState* state, bool* borrowed);
DvzDrp2ValidationResult _vklite_commands_end_submit(
    DvzCommands* cmds, bool borrowed, uint32_t command_index);
void _vklite_commands_destroy(DvzCommands* cmds, bool borrowed);
VkImageLayout _vklite_texture_access_layout(Drp2TextureAccess access);
void _vklite_texture_access_scope(
    Drp2TextureAccess access, VkPipelineStageFlags2* stage, VkAccessFlags2* access_mask);
void _vklite_transition_image_access(
    DvzCommands* cmds, Drp2VkliteObject* object, Drp2TextureAccess access);
bool _vklite_compile_glsl(
    const char* stage, const char* code, uint32_t** spv, uint64_t* spv_size);
DvzDrp2ValidationResult _vklite_create_shader_module(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_create_sampler(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_create_bind_group_layout(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_build_bind_group_descriptors(
    Drp2VkliteState* state, const Drp2VkliteObject* bind_group, uint32_t command_index,
    DvzDescriptors** out);
DvzDrp2ValidationResult _vklite_refresh_dependent_bind_groups(
    Drp2VkliteState* state, uint64_t resource_id, uint32_t command_index);
VkSampleCountFlagBits _vklite_sample_count(uint32_t sample_count);
DvzDrp2ValidationResult _vklite_create_bind_group(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_create_render_pipeline(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_create_compute_pipeline(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_write_buffer(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_write_texture(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_copy_buffer_to_buffer(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_copy_buffer_to_texture(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_copy_texture_to_buffer(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_copy_texture_to_texture(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_resource_barrier(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_begin_render_pass(
    Drp2VkliteState* state, const DvzDrp2CommandStream* stream,
    const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_begin_compute_pass(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_set_pipeline(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_set_vertex_buffer(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_set_index_buffer(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_set_viewport(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_set_scissor(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_set_bind_group(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_draw(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_draw_indexed(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_dispatch_workgroups(
    Drp2VkliteState* state, const DvzDrp2Command* command, uint32_t command_index);
DvzDrp2ValidationResult _vklite_end_render_pass(
    Drp2VkliteState* state, uint64_t pass_id, uint32_t command_index);
DvzDrp2ValidationResult _vklite_end_compute_pass(
    Drp2VkliteState* state, uint64_t pass_id, uint32_t command_index);
#endif
