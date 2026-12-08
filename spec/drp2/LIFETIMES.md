# DRP2 Lifetimes And State

This document defines the authoritative lifetime, scope, and recorder-state rules for the active
DRP2 `2.0` command surface.

If command prose in [COMMANDS.md](./COMMANDS.md) and this document appear to disagree, treat
`COMMANDS.md` as the field-level source of truth and this document as the source of state and
lifetime invariants.


## Scope

This document applies only to the active DRP2 `2.0` commands:

1. session and diagnostics,
2. buffer and texture lifecycle,
3. sampler lifecycle,
4. shader-module lifecycle,
5. bind-group lifecycle,
6. pipeline lifecycle,
7. command encoder lifecycle,
8. render and compute pass lifecycle,
9. render and compute recording commands,
10. copy commands,
11. queue submission.

Deferred commands listed in `schema/DEFERRED.md` are not covered by these invariants and must not be
assumed to inherit them unchanged.


## Object Identity

General id rules:

1. ids are chosen by the client,
2. ids are typed by the command that creates or defines their scope,
3. a live id must refer to exactly one object kind,
4. referencing an unknown id is invalid,
5. referencing a destroyed id is invalid,
6. reusing an id after destruction is invalid in DRP2 `2.0`,
7. reusing an id for a different object kind is invalid even if the earlier object is no longer live.

Validation consequences:

1. unknown ids should fail with `DRP2_ERR_INVALID_ID`,
2. duplicate or reused ids should fail with `DRP2_ERR_DUPLICATE_ID`,
3. correct id existence with wrong object kind should fail with `DRP2_ERR_WRONG_OBJECT_TYPE`.


## Persistent Versus Scoped Objects

Persistent objects remain live until explicit destruction:

1. buffer
2. texture
3. sampler
4. shader module
5. bind-group layout
6. bind group
7. pipeline
8. command buffer

Scoped objects exist only between their begin and end commands:

1. command encoder
2. render pass
3. compute pass

Diagnostic messages are not persistent objects:

1. `HelloRenderer` and `RendererHelloReply` negotiate session compatibility,
2. `Error` reports a failure but does not create a reusable object.


## Native Borrowed Recordings

The native host API in `include/datoviz/drp2/runtime.h` tracks Vulkan recordings separately from the DRP2 command-buffer and `QueueSubmit` objects above. A DRP2 `QueueSubmit` records commands into an attached borrowed command buffer; the host still owns its actual Vulkan submission. This contract does not change the DRP2 wire format or browser rollback rules.

Use `dvz_drp2_runtime_attach_frame_target_ex()` to attach a render target, or `dvz_drp2_runtime_begin_frame_recording()` for transfers and offscreen work without a target. Both take a zero-initialized token for a new recording and return its opaque identity. Pass that token back to continue the same open recording before another execution. There may be one open recording and up to `DVZ_DRP2_MAX_PENDING_FRAMES` outstanding generations. A live runtime-owned texture cannot be overwritten by a borrowed target. Borrowed images, views and command buffers must remain valid while retained and until every recording using them has completed or been permanently abandoned; target replacement alone does not release outstanding GPU references.

After successful submission on the runtime device's main queue, call `dvz_drp2_runtime_frame_submitted()`. After a fence or timeline proves completion, call `dvz_drp2_runtime_frame_completed()`. Submit recordings in their recording order. Reusing the same command-buffer handle requires declaring its previous recording completed first; a handle alone never proves completion. Stale, duplicate and foreign tokens have no effect. Hosts serialize runtime operations and notifications.

Call `dvz_drp2_runtime_frame_discarded()` only after permanently abandoning an unsubmitted recording. Discard requires a runtime reset before further work because recorded uploads and layout transitions never took effect. Earlier submitted recordings may still be declared completed while reset is required. Reset and destruction abandon open recordings and wait for submitted device work before releasing owned resources; the host must never submit an abandoned command buffer afterwards. Reset invalidates earlier tokens.

While any recording is open or submitted but not declared completed, the runtime rejects a nonempty standalone command stream before applying any command. The rejection does not poison the runtime. Attach the next recording before executing updates, or wait until every recording is completed. Buffer downloads also require this quiescent boundary. Replaced and destroyed backend resources remain alive until a completion/discard frontier covers every recording that may use them, so discarding newer work cannot release storage still used by older work.

The compatibility `dvz_drp2_runtime_attach_frame_target()` entry has no output token. It can continue the same open command buffer, but cannot declare it submitted or completed; that recording remains open until reset or destruction. Hosts that render multiple recordings between resets must migrate to the token API. App, view and visual-data setter interfaces retain their usual workflow.


## Session State

Session states:

1. `unnegotiated`
2. `ready`
3. `failed`

Rules:

1. a fresh connection starts in `unnegotiated`,
2. `HelloRenderer` is valid only in `unnegotiated`,
3. a successful `RendererHelloReply` transitions the session to `ready`,
4. a failed handshake transitions the session to `failed`,
5. `HelloRenderer` and `RendererHelloReply` are single-use for a stream and may not be repeated after
   negotiation has started,
6. `Error` is valid after `HelloRenderer` regardless of whether the session is still pending, ready,
   or already failed,
7. active resource and recording commands are valid only in `ready`,
8. once the session is `failed`, the stream is not required to recover within the same connection.

Active fixture-runner note:

1. the executable fixture runner requires `HelloRenderer` as the first command of every stream,
2. `RendererHelloReply` must complete before any active resource or recording command is valid,
3. a failed handshake leaves the session in `failed` for the remainder of that stream,
4. `Error` is treated as diagnostic output and does not by itself change the session state.


## Buffer Lifetime

Rules:

1. `CreateBuffer` makes `id` live as a buffer immediately after semantic validation succeeds,
2. `WriteBuffer` requires a live buffer id,
3. `DestroyBuffer` ends the buffer lifetime immediately after semantic validation succeeds,
4. no later command may reference the destroyed buffer,
5. a buffer may be referenced by copy commands only while live,
6. a buffer may be referenced by `QueueSubmit` only indirectly through previously finished command buffers,
7. a buffer captured by an open encoder or finished but unsubmitted command buffer cannot be destroyed or replaced,
8. ordinary submitted captures do not retain a buffer logically, so destruction or replacement may proceed after every capture submits,
9. a pending readback retains its buffer until its matching `QueueSubmitReply` fully validates and consumes the request.
10. a buffer defined by `CreateBuffer` in an earlier successful execution may be replaced before its first submitted use under the [`CreateBuffer` replacement rules](COMMANDS.md#createbuffer); this replaces its backing allocation without ending or reusing its logical lifetime.


## Texture Lifetime

Rules:

1. `CreateTexture` makes `id` live as a texture immediately after semantic validation succeeds,
2. `WriteTexture` requires a live texture id,
3. `DestroyTexture` ends the texture lifetime immediately after semantic validation succeeds,
4. no later command may reference the destroyed texture,
5. a texture may be referenced by copy commands only while live,
6. texture subresources do not have independent protocol lifetimes in the active `2.0` surface,
7. render-pass attachments in active `2.0` reference textures directly rather than separate texture-view objects.


## Sampler Lifetime

Rules:

1. `CreateSampler` makes `id` live as a sampler immediately after semantic validation succeeds,
2. `DestroySampler` ends the sampler lifetime immediately after semantic validation succeeds,
3. no later command may reference the destroyed sampler,
4. a sampler may be referenced by bind groups as a `sampler` binding resource,
5. a bind group that references a sampler must be destroyed before that sampler may be destroyed.


## Bind-Group Lifetime

Rules:

1. `CreateBindGroupLayout` makes `id` live as a bind-group layout immediately after semantic
   validation succeeds,
2. `DestroyBindGroupLayout` ends the bind-group-layout lifetime immediately after semantic validation
   succeeds,
3. no later command may reference the destroyed bind-group layout,
4. `CreateBindGroup` makes `id` live as a bind group immediately after semantic validation succeeds,
5. `DestroyBindGroup` ends the bind-group lifetime immediately after semantic validation succeeds,
6. no later command may reference the destroyed bind group,
7. a bind group may reference existing buffers, textures, and samplers, but it does not create
   independent subresource lifetimes for them,
8. a bind-group layout may be referenced by bind groups and pipelines,
9. a bind group may be referenced by `QueueSubmit` only indirectly through previously finished
   command buffers.

Validation consequences:

1. a bind-group entry whose `binding_type` is incompatible with `resource_kind` should fail during
   schema validation before semantic code selection is considered,
2. a bind-group entry whose referenced resource lacks the usage bits implied by `binding_type` should
   fail with `DRP2_ERR_USAGE`,
3. a bind group whose entries do not exactly match its declared bind-group layout should fail with
   `DRP2_ERR_INVALID_ARGUMENT` because the create-time command shape is malformed against the chosen
   layout,
4. a dynamic buffer binding created without an explicit `offset` and `size` should fail with
   `DRP2_ERR_INVALID_ARGUMENT`.


## Shader-Module Lifetime

Rules:

1. `CreateShaderModule` makes `id` live as a shader module immediately after semantic validation
   succeeds,
2. `DestroyShaderModule` ends the shader-module lifetime immediately after semantic validation
   succeeds,
3. no later command may reference the destroyed shader module,
4. a shader module may be referenced by live pipelines,
5. a shader module may be referenced by `QueueSubmit` only indirectly through previously finished
   command buffers that capture pipelines using it.


## Pipeline Lifetime

Rules:

1. `CreateRenderPipeline` makes `id` live as a render pipeline immediately after semantic validation
   succeeds,
2. `CreateComputePipeline` makes `id` live as a compute pipeline immediately after semantic
   validation succeeds,
3. `DestroyRenderPipeline` ends the lifetime of the referenced render pipeline immediately after
   semantic validation succeeds,
4. `DestroyComputePipeline` ends the lifetime of the referenced compute pipeline immediately after
   semantic validation succeeds,
5. no later command may reference a destroyed pipeline,
6. a pipeline may be referenced by `QueueSubmit` only indirectly through previously finished command
   buffers,
7. a live pipeline keeps its referenced shader modules live for as long as the pipeline itself is
   live,
8. creating a pipeline with shader modules whose stages do not match the pipeline slot is invalid.


## Command Buffer Lifetime

Rules:

1. `FinishCommandEncoder` creates a new command buffer object identified by `command_buffer_id`,
2. a command buffer becomes live only if its parent encoder finishes successfully,
3. `QueueSubmit` requires every referenced command buffer to be live and finished,
4. command buffers are immutable once created,
5. a command buffer may be submitted at most once in active DRP2 `2.0`,
6. a single `QueueSubmit` may not list the same command buffer id more than once,
7. DRP2 `2.0` has no explicit `DestroyCommandBuffer`,
8. runtimes may reclaim backend-native command-buffer resources after submission or stream teardown,
   but that is not a protocol-visible state change.


## Command Encoder State Machine

Encoder states:

1. `open`
2. `finished`

Rules:

1. `BeginCommandEncoder` creates an encoder in `open`,
2. copy commands are valid only while the target encoder is `open`,
3. `BeginRenderPass` and `BeginComputePass` are valid only while the target encoder is `open`,
4. `FinishCommandEncoder` is valid only while the target encoder is `open`,
5. `FinishCommandEncoder` transitions the encoder to `finished`,
6. no later command may target a `finished` encoder,
7. an encoder with an open child pass cannot be finished,
8. an encoder cannot contain more than one open child pass at a time.


## Pass State Machine

Render-pass states:

1. `open`
2. `ended`

Compute-pass states:

1. `open`
2. `ended`

Rules:

1. `BeginRenderPass` creates a render pass in `open`,
2. `BeginComputePass` creates a compute pass in `open`,
3. `EndRenderPass` transitions the referenced render pass to `ended`,
4. `EndComputePass` transitions the referenced compute pass to `ended`,
5. no later command may target an ended pass,
6. a pass must belong to exactly one encoder,
7. a second pass may not begin in an encoder while the first is still open,
8. a pass must be the currently open pass of its encoder when it is ended.


## Command Validity By Scope

Commands valid without encoder or pass scope:

1. `HelloRenderer`
2. `RendererHelloReply`
3. `Error`
4. `CreateBuffer`
5. `DestroyBuffer`
6. `WriteBuffer`
7. `CreateTexture`
8. `DestroyTexture`
9. `WriteTexture`
10. `CreateSampler`
11. `DestroySampler`
12. `CreateBindGroup`
13. `DestroyBindGroup`
14. `CreateBindGroupLayout`
15. `DestroyBindGroupLayout`
16. `CreateShaderModule`
17. `DestroyShaderModule`
18. `CreateRenderPipeline`
19. `DestroyRenderPipeline`
20. `CreateComputePipeline`
21. `DestroyComputePipeline`
22. `BeginCommandEncoder`
23. `QueueSubmit`

Commands valid in an open encoder but outside any pass:

1. `BeginRenderPass`
2. `BeginComputePass`
3. `FinishCommandEncoder`
4. `CopyBufferToBuffer`
5. `CopyBufferToTexture`
6. `CopyTextureToBuffer`
7. `CopyTextureToTexture`

Commands valid only in an open render pass:

1. `SetPipeline` with a render pipeline
2. `SetVertexBuffer`
3. `SetIndexBuffer`
4. `SetBindGroup`
5. `SetViewport`
6. `SetScissor`
7. `SetBlendConstant`
8. `SetStencilReference`
9. `Draw`
10. `DrawIndexed`
11. `EndRenderPass`

Commands valid only in an open compute pass:

1. `SetPipeline` with a compute pipeline
2. `SetBindGroup`
3. `DispatchWorkgroups`
4. `EndComputePass`

Additional rules:

1. draw commands are invalid outside an open render pass,
2. dispatch commands are invalid outside an open compute pass,
3. copy commands are invalid inside any pass,
4. `SetViewport`, `SetScissor`, `SetBlendConstant`, and `SetStencilReference` are invalid in compute
   passes,
5. `EndRenderPass` is invalid for a compute pass id,
6. `EndComputePass` is invalid for a render pass id.


## Pipeline And Pass Compatibility

Rules:

1. `SetPipeline` requires a live pipeline id,
2. the bound pipeline kind must match the target pass kind,
3. a draw command requires a render pipeline to have been bound earlier in the same open render pass,
4. a dispatch command requires a compute pipeline to have been bound earlier in the same open
   compute pass,
5. `SetVertexBuffer` requires a live buffer id whose usage includes `VERTEX`,
6. `SetIndexBuffer` requires a live buffer id whose usage includes `INDEX`,
7. `Draw` and `DrawIndexed` require every vertex-buffer slot required by the bound render pipeline
   to have been bound earlier in the same open render pass,
8. `DrawIndexed` additionally requires index-buffer state to have been bound earlier in the same
   open render pass,
9. rebinding a pipeline replaces the previously bound pipeline for subsequent commands in the same
   pass,
10. `SetBindGroup` requires a live bind-group id,
11. `CreateBindGroup` requires a live bind-group layout id,
12. `SetBindGroup` is interpreted against the currently bound pipeline layout,
13. if the bound pipeline declares a bind-group layout for the requested slot, the bound bind group
   must have been created from that exact layout,
14. if a bind-group layout marks buffer bindings as dynamic, `SetBindGroup` must provide exactly one
   dynamic offset for each such binding in layout entry order,
15. each dynamic offset is applied to the corresponding bind-group entry's base offset before buffer
   range validation,
16. after a pipeline rebind, later draw/dispatch commands validate against the newly bound pipeline's
   requirements rather than any earlier pipeline,
17. validation may reject `SetBindGroup` immediately if no pipeline is currently bound and the runtime cannot validate the slot against a known layout,
18. each `SetBindGroup` revalidates every saved buffer dependency, including non-dynamic entries, for liveness and declared base-range fit.

Active runner note:

1. the active fixture runner models pipeline objects, pass-local pipeline binding, pass-local
   vertex-buffer binding, pass-local index-buffer binding, and bind-group object binding as
   first-class semantic state.


## Submission And Destruction Safety

The active `2.0` contract distinguishes between recording-time references and already-submitted work.

Rules:

1. an object referenced by an open encoder or open pass cannot be destroyed,
2. a command buffer referenced by a `QueueSubmit` is consumed as immutable recorded work,
3. a command buffer that has already been submitted cannot be submitted again in active DRP2 `2.0`,
4. destroying a resource that is referenced by a finished but not yet submitted command buffer is invalid,
5. submitted captures of buffers and nonempty buffer-backed bind groups are released logically by ordinary `QueueSubmit`, but every capture of the object must submit before destruction is valid; buffer replacement retains its existing rules,
6. a buffer with a pending readback remains retained until its matching `QueueSubmitReply` fully validates and consumes the request,
7. bind groups are buffer-backed only when every entry references a uniform or storage buffer; empty groups, texture/sampler groups, layouts, pipelines and shaders retain the conservative submitted-work rule,
8. destroying an already-destroyed object is invalid,
9. destroying an object of the wrong kind is invalid.

Destroying an eligible group ends its logical lifetime immediately: later binds and double destruction are invalid. It does not prove GPU completion or release its captured dependencies. The backend must retain the real group and dependencies through the existing native recording-token completion/discard frontier or WebGPU queue-completion proof. A native host recording can still be open after a DRP2 `QueueSubmit`; the runtime must preserve its ownership until the host submits or permanently abandons that recording.

An explicitly nonblocking browser execution must remain nonblocking. If safe deferred ownership cannot be reserved or completion proof is unavailable, retirement fails before logical destruction. Failed setup/update validation must preserve the previous committed group and its dependencies. Completion callbacks may release only the execution generation they belong to, including across runtime reset. These rules add no public completion API, global wait or destruction exception for other object classes.

This eligible-group exception changes accepted command sequences without changing packet layout. Producers using it require the matching runtime; older active-2.0 runtimes may reject the sequence. It does not imply semantic compatibility with those runtimes.

Validation consequences:

1. state violations should usually fail with `DRP2_ERR_INVALID_STATE`,
2. active-use destruction should usually fail with `DRP2_ERR_USAGE` or `DRP2_ERR_INVALID_STATE`,
3. pass-kind mismatches should fail with `DRP2_ERR_PASS_MISMATCH`.


## Readback Lifetime

Rules:

1. every buffer referenced in a `QueueSubmit.readbacks` entry must be live at the time `QueueSubmit`
   is processed,
2. every such buffer must have `MAP_READ` in its declared usage,
3. the readback range `offset + size` must fit within the buffer's declared size,
4. `submission_id` must be present on `QueueSubmit` whenever `readbacks` is non-empty,
5. the runtime must send exactly one `QueueSubmitReply` for each `QueueSubmit` whose `readbacks`
   list is non-empty,
6. replies must arrive in the same order as the corresponding submissions,
7. `QueueSubmitReply` must reference a `submission_id` that matches a prior `QueueSubmit` with a
   non-empty readbacks list; referencing an unknown or already-replied submission id is invalid,
8. the `readbacks` list in `QueueSubmitReply` must mirror the request exactly: same buffer ids,
   offsets, and sizes, in the same order,
9. each `data` field in the reply must contain exactly `size` bytes encoded as base64,
10. a new `QueueSubmit` must not reuse the `submission_id` of a pending readback request,
11. a pending readback retains every requested buffer until the matching reply fully validates; a rejected reply does not consume the request or release those buffers.

Validation consequences:

1. a buffer in readbacks lacking `MAP_READ` usage should fail with `DRP2_ERR_USAGE`,
2. a readback range that exceeds the buffer should fail with `DRP2_ERR_OUT_OF_RANGE`,
3. a `QueueSubmitReply` with no matching pending submission should fail with
   `DRP2_ERR_INVALID_STATE`,
4. a `QueueSubmitReply` whose readbacks list does not match the request should fail with
   `DRP2_ERR_INVALID_ARGUMENT`,
5. duplicate pending submission ids and out-of-order replies should fail with `DRP2_ERR_INVALID_STATE`,
6. malformed base64 and decoded readback data whose byte length differs from `size` should fail with `DRP2_ERR_INVALID_ARGUMENT`.


## Range And Layout Invariants

These rules supplement the per-command field semantics in `COMMANDS.md`.

1. `WriteBuffer` requires `offset + size` to fit inside the target buffer,
2. `CopyBufferToBuffer` requires both source and destination ranges to fit inside their buffers,
3. `CopyBufferToTexture` requires the destination box to fit inside the selected texture subresource,
4. `CopyTextureToBuffer` requires the source box to fit inside the selected texture subresource,
5. `WriteTexture` requires the written box to fit inside the selected texture subresource,
6. `bytes_per_row` and `rows_per_image` describe payload layout and do not change object lifetime or
   resource shape,
7. texture transfer commands require `mip_level` or `*_mip_level` to select an allocated mip
   subresource,
8. texture transfer commands require layout metadata to describe at least one full texel row and, for
   multi-image transfers, enough rows per image slice,
9. these layout and mip-selection rules apply symmetrically to `WriteTexture`,
   `CopyBufferToTexture`, and `CopyTextureToBuffer`,
10. schema-valid commands may still fail semantic validation if ids, ranges, usage, pass state, or
   layout metadata are wrong.


## Invalid Sequence Examples

The following sequences are invalid in active DRP2 `2.0`.

### Draw Outside A Render Pass

1. `BeginCommandEncoder`
2. `Draw`

Reason:

`Draw` requires an open render pass.


### Finish Encoder With Open Pass

1. `BeginCommandEncoder`
2. `BeginRenderPass`
3. `FinishCommandEncoder`

Reason:

an encoder cannot finish while a child pass is still open.


### Copy Inside A Pass

1. `BeginCommandEncoder`
2. `BeginComputePass`
3. `CopyBufferToBuffer`

Reason:

copy commands are valid only at encoder scope, not inside a render or compute pass.


### Destroy Resource Still Referenced By Recorded Work

1. `CreateBuffer`
2. `BeginCommandEncoder`
3. `CopyBufferToBuffer`
4. `FinishCommandEncoder`
5. `DestroyBuffer`

Reason:

the finished command buffer still refers to the buffer, so destruction is invalid before that work is
considered no longer in use by the protocol.


## Validation Consequences

Lifetime and state violations should fail during semantic validation whenever possible.

They should not be deferred to backend execution unless the violation depends on backend-only facts
that are not visible at the DRP2 contract layer.
