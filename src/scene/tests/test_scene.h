/*
 * Copyright (c) 2021 Cyrille Rossant and contributors. All rights reserved.
 * Licensed under the MIT license. See LICENSE file in the project root for details.
 * SPDX-License-Identifier: MIT
 */

/*************************************************************************************************/
/*  Testing scene                                                                                */
/*************************************************************************************************/

#pragma once



/*************************************************************************************************/
/*  Includes                                                                                     */
/*************************************************************************************************/

#include "datoviz_testing.h"
#include "helpers.h"
#include "testing.h"



/*************************************************************************************************/
/*  Tests                                                                                        */
/*************************************************************************************************/

int test_scene_polygon_paint(TstSuite* suite);

int test_scene_paint_order(TstSuite* suite);
int test_scene_grid_align(TstSuite* suite);
int test_scene_guide_text_placement(TstSuite* suite);
int test_scene_log_paint(TstSuite* suite);

int test_scene_panzoom_arcball(TstSuite* suite);
int test_scene_navigation_pan(TstSuite* suite);

int test_scene_frame_demand(TstSuite* suite);

int test_scene_panel_diagnostics(TstSuite* suite);
int test_scene_scene_calls(TstSuite* suite);

int test_figure_frame_demand_panzoom(TstContext* suite, const TstCase* item);

int test_figure_frame_demand_controller_families(TstContext* suite, const TstCase* item);

int test_figure_frame_demand_ignores_unbound_controller(TstContext* suite, const TstCase* item);

int test_scene_axis(TstSuite* suite);
int test_scene_axis_scale(TstSuite* suite);
int test_scene_axis_minor(TstSuite* suite);
int test_scene_axis_style(TstSuite* suite);
int test_scene_source_msaa(TstSuite* suite);
int test_scene_grid_paint(TstSuite* suite);
int test_scene_coord_foundation(TstSuite* suite);
int test_scene_axes_twin(TstSuite* suite);
int test_scene_panel_background(TstSuite* suite);
int test_scene_coord_transform(TstSuite* suite);
int test_scene_coord_image(TstSuite* suite);
int test_scene_polar_axes(TstSuite* suite);

int test_axis_domain_and_ticks(TstContext* suite, const TstCase* item);

int test_panel_data_model_positions(TstContext* suite, const TstCase* item);

int test_panel_transform_point(TstContext* suite, const TstCase* item);

int test_panel_visible_domain(TstContext* suite, const TstCase* item);

int test_axis_panzoom_visible_domain(TstContext* suite, const TstCase* item);

int test_axis_dynamic_segment_draw_count(TstContext* suite, const TstCase* item);

int test_axis_descriptor_abi_rejects_invalid_structs(TstContext* suite, const TstCase* item);

int test_scene_fly(TstSuite* suite);

int test_scene_turntable(TstSuite* suite);

int test_scene_axes3d(TstSuite* suite);

int test_scene_axes3d_rule(TstSuite* suite);

int test_scene_axes3d_guide(TstSuite* suite);

int test_axes3d_guide_guards_keep_panel(TstContext* suite, const TstCase* item);

int test_axes3d_guide_roles_route_to_phases(TstContext* suite, const TstCase* item);

int test_axes3d_guide_selection_matches_view_state(TstContext* suite, const TstCase* item);

int test_axes3d_guide_behind_camera(TstContext* suite, const TstCase* item);

int test_axes3d_guide_drag_rebuilds(TstContext* suite, const TstCase* item);

int test_axes3d_guide_resize_and_scale(TstContext* suite, const TstCase* item);

int test_axes3d_guide_ticks_policy_style(TstContext* suite, const TstCase* item);

int test_axes3d_guide_label_markup(TstContext* suite, const TstCase* item);
int test_axes3d_guide_label_markup_offset(TstContext* suite, const TstCase* item);
int test_axes3d_guide_panel_destroy(TstContext* suite, const TstCase* item);

int test_axes3d_guide_user_scale_text(TstContext* suite, const TstCase* item);

int test_axes3d_guide_offset_range_grids(TstContext* suite, const TstCase* item);

int test_axes3d_guide_offcentre_target(TstContext* suite, const TstCase* item);

int test_axes3d_guide_panel_guards(TstContext* suite, const TstCase* item);


int test_axes3d_rule_reference_conformance(TstContext* suite, const TstCase* item);

int test_axes3d_rule_label_fold_continuity(TstContext* suite, const TstCase* item);

int test_axes3d_rule_helpers_match_reference(TstContext* suite, const TstCase* item);

int test_axes3d_rule_failure_status(TstContext* suite, const TstCase* item);

int test_axes3d_rule_offcentre_perspective(TstContext* suite, const TstCase* item);

int test_axes3d_data_box_desc_and_layout(TstContext* suite, const TstCase* item);

int test_axes3d_data_box_set_get_clear(TstContext* suite, const TstCase* item);

int test_axes3d_data_box_refusals_keep_panel(TstContext* suite, const TstCase* item);

int test_axes3d_data_box_matches_w3_transform(TstContext* suite, const TstCase* item);

int test_axes3d_data_box_drives_attachment_mvp(TstContext* suite, const TstCase* item);

int test_axes3d_view3d_state_includes_arcball(TstContext* suite, const TstCase* item);
int test_axes3d_camera_aspect_follows_plot_rect(TstContext* suite, const TstCase* item);
int test_axes3d_ortho_bounds_ignore_title_aspect(TstContext* suite, const TstCase* item);

int test_fly_create_default(TstContext* suite, const TstCase* item);

int test_fly_lookat_initialization(TstContext* suite, const TstCase* item);

int test_fly_pitch_clamp_and_reset(TstContext* suite, const TstCase* item);

int test_fly_free_and_plane_movement(TstContext* suite, const TstCase* item);

int test_fly_plane_movement_uses_world_up(TstContext* suite, const TstCase* item);

int test_fly_set_mode(TstContext* suite, const TstCase* item);

int test_fly_keyboard_arrows_update(TstContext* suite, const TstCase* item);

int test_fly_wasd_and_arrows_equivalent(TstContext* suite, const TstCase* item);

int test_fly_shift_changes_speed(TstContext* suite, const TstCase* item);

int test_fly_left_drag_updates_view(TstContext* suite, const TstCase* item);

int test_fly_wheel_uses_calm_default_speed(TstContext* suite, const TstCase* item);

int test_fly_router_keyboard_updates_key_state(TstContext* suite, const TstCase* item);

int test_fly_ctrl_and_space_use_same_vertical_speed(TstContext* suite, const TstCase* item);

int test_fly_right_drag_moves_vertical_plane(TstContext* suite, const TstCase* item);

int test_fly_pivot_preserves_eye_and_orbits(TstContext* suite, const TstCase* item);

int test_fly_pivot_marker_visual_tracks_visibility(TstContext* suite, const TstCase* item);

int test_panel_fly_getter(TstContext* suite, const TstCase* item);

int test_fly_scene_controller_binding(TstContext* suite, const TstCase* item);

int test_fly_controller_rejects_partial_dims(TstContext* suite, const TstCase* item);

int test_fly_controller_survives_panel_destroy(TstContext* suite, const TstCase* item);

int test_shared_fly_updates_once_for_two_panels(TstContext* suite, const TstCase* item);

int test_figure_fly_update_advances_panel_camera(TstContext* suite, const TstCase* item);

int test_figure_fly_update_clamps_dt(TstContext* suite, const TstCase* item);

int test_fly_state_is_panel_scoped(TstContext* suite, const TstCase* item);

int test_turntable_create_default(TstContext* suite, const TstCase* item);

int test_turntable_orbit_preserves_distance(TstContext* suite, const TstCase* item);

int test_turntable_z_up_orbit_uses_xy_plane(TstContext* suite, const TstCase* item);

int test_turntable_pivot_preserves_eye(TstContext* suite, const TstCase* item);

int test_turntable_pan_moves_pivot_and_eye(TstContext* suite, const TstCase* item);

int test_panel_turntable_getter(TstContext* suite, const TstCase* item);

int test_turntable_pitch_and_distance_clamps(TstContext* suite, const TstCase* item);

int test_turntable_double_click_resets(TstContext* suite, const TstCase* item);

int test_turntable_scene_binding_uses_panel_input(TstContext* suite, const TstCase* item);

int test_turntable_scene_orbit_updates_bound_panels(TstContext* suite, const TstCase* item);

int test_turntable_scene_pan_dolly_pivot_reset(TstContext* suite, const TstCase* item);

int test_turntable_scene_input_orbit_publishes_once(TstContext* suite, const TstCase* item);

int test_turntable_scene_destroy_rebind_safe(TstContext* suite, const TstCase* item);

int test_turntable_explicit_camera_contract(TstContext* suite, const TstCase* item);

int test_scene_animation(TstSuite* suite);

int test_scene_animation_offline_timer_every_frame(TstContext* suite, const TstCase* item);

int test_scene_animation_timer_period_and_stop(TstContext* suite, const TstCase* item);

int test_scene_animation_timer_descriptor_abi(TstContext* suite, const TstCase* item);

int test_scene_animation_timer_catch_up(TstContext* suite, const TstCase* item);

int test_scene_animation_interval_skips_to_due_tick(TstContext* suite, const TstCase* item);

int test_scene_animation_realtime_delta_clamp(TstContext* suite, const TstCase* item);

int test_scene_animation_external_clock_step(TstContext* suite, const TstCase* item);

int test_scene_animation_phase_descriptor_abi(TstContext* suite, const TstCase* item);

int test_scene_animation_phase_linear(TstContext* suite, const TstCase* item);

int test_scene_animation_phase_wrap_and_setters(TstContext* suite, const TstCase* item);

int test_scene_animation_phase_stop_restart(TstContext* suite, const TstCase* item);

int test_scene_animation_destroy_reuses_slot(TstContext* suite, const TstCase* item);

int test_scene_animation_active_query(TstContext* suite, const TstCase* item);

int test_scene_animation_tracks(TstContext* suite, const TstCase* item);

int test_scene_animation_visual_transform(TstContext* suite, const TstCase* item);

int test_scene_animation_track_speed_continuity(TstContext* suite, const TstCase* item);

int test_scene_animation_camera_motion(TstContext* suite, const TstCase* item);

int test_scene_animation_interaction_stop(TstContext* suite, const TstCase* item);

int test_scene_frame_plan(TstSuite* suite);

int test_scene_frame_plan_emit(TstSuite* suite);

int test_scene_dpi(TstSuite* suite);

int test_scene_fields(TstSuite* suite);

int test_scene_sample_profile(TstSuite* suite);

int test_scene_interaction(TstSuite* suite);

int test_scene_graph(TstSuite* suite);

int test_scene_query(TstSuite* suite);

int test_scene_text_atlas(TstSuite* suite);

int test_scene_text_formula(TstSuite* suite);

int test_scene_app(TstSuite* suite);

int test_panzoom_create_reset(TstContext* suite, const TstCase* item);

int test_panzoom_pan_shift(TstContext* suite, const TstCase* item);

int test_panzoom_setters_update_drag_baseline(TstContext* suite, const TstCase* item);

int test_panzoom_zoom_wheel(TstContext* suite, const TstCase* item);

int test_panzoom_zoom_limits(TstContext* suite, const TstCase* item);

int test_panzoom_keep_aspect_right_drag_diagonal_boundary(TstContext* suite, const TstCase* item);

int test_panzoom_viewport_filters_pointer_events(TstContext* suite, const TstCase* item);

int test_panzoom_double_click_resets(TstContext* suite, const TstCase* item);

int test_panzoom_mvp_identity(TstContext* suite, const TstCase* item);

int test_panel_panzoom_getter(TstContext* suite, const TstCase* item);

int test_shared_panzoom_xy_visible_domains(TstContext* suite, const TstCase* item);

int test_figure_window_to_layout_coordinates(TstContext* suite, const TstCase* item);

int test_panzoom_panel_input_uses_hidpi_figure_coordinates(TstContext* suite, const TstCase* item);

int test_panzoom_panel_input_uses_plot_viewport_with_reserve(
    TstContext* suite, const TstCase* item);

int test_panzoom_panel_input_uses_event_window_size_without_resize(
    TstContext* suite, const TstCase* item);

int test_split_panzoom_x_y_bindings(TstContext* suite, const TstCase* item);

int test_controller_link_panzoom_target_pointer_drives_linked_x_only(
    TstContext* suite, const TstCase* item);

int test_arcball_create_reset(TstContext* suite, const TstCase* item);

int test_arcball_rotate_produces_nonidentity_model(TstContext* suite, const TstCase* item);

int test_arcball_end_commits_rotation(TstContext* suite, const TstCase* item);

int test_arcball_rotate_axis_is_incremental(TstContext* suite, const TstCase* item);

int test_arcball_camera_view_preserves_drag_anchor(TstContext* suite, const TstCase* item);

int test_arcball_zoom_wheel(TstContext* suite, const TstCase* item);

int test_arcball_pan_right_drag(TstContext* suite, const TstCase* item);
int test_arcball_pan_depth_plane_tracks_surface(TstContext* suite, const TstCase* item);
int test_arcball_pan_tracks_pixels_at_camera_depth(TstContext* suite, const TstCase* item);
int test_arcball_screen_pan_tracks_pixels_at_all_depths(TstContext* suite, const TstCase* item);
int test_arcball_screen_pan_rejects_viewport_orbit(TstContext* suite, const TstCase* item);
int test_arcball_screen_pan_link_units(TstContext* suite, const TstCase* item);
int test_arcball_screen_pan_zoom_follows_viewport_center(TstContext* suite, const TstCase* item);
int test_arcball_default_zoom_preserves_view_plane(TstContext* suite, const TstCase* item);
int test_arcball_screen_pan_zoom_link_offsets(TstContext* suite, const TstCase* item);
int test_arcball_screen_pan_zoom_off_axis_projection(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_orbit_transition(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_orbit_depth_and_history(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_orbit_preserves_legacy_mapping(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_orbit_validation(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_pan_link_keeps_target_policy(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_pan_link_preserves_active_pivot(TstContext* suite, const TstCase* item);
int test_arcball_adaptive_orbit_small_pan_continuity(TstContext* suite, const TstCase* item);
int test_arcball_projection_zoom_has_no_camera_history(TstContext* suite, const TstCase* item);
int test_arcball_projection_zoom_adaptive_pivot(TstContext* suite, const TstCase* item);
int test_arcball_projection_zoom_validation_and_links(TstContext* suite, const TstCase* item);
int test_arcball_projection_zoom_during_pan_is_continuous(TstContext* suite, const TstCase* item);

int test_arcball_interaction_state(TstContext* suite, const TstCase* item);

int test_arcball_double_click_resets(TstContext* suite, const TstCase* item);
int test_arcball_pan_neutral_mapping_keeps_original_pivot(TstContext* suite, const TstCase* item);
int test_arcball_rotation_after_large_pan(TstContext* suite, const TstCase* item);
int test_arcball_rotation_gesture_stays_viewport_centered(TstContext* suite, const TstCase* item);
int test_arcball_orbit_preserves_inspection_target(TstContext* suite, const TstCase* item);
int test_arcball_orbit_freezes_camera_basis(TstContext* suite, const TstCase* item);
int test_controller_link_arcball_live_orbit_pose(TstContext* suite, const TstCase* item);
int test_controller_link_arcball_pan_keeps_active_rotation(TstContext* suite, const TstCase* item);

int test_arcball_scene_binding_uses_panel_input(TstContext* suite, const TstCase* item);

int test_arcball_panel_input_uses_hidpi_figure_coordinates(TstContext* suite, const TstCase* item);

int test_arcball_linked_panel_wheel_targets_each_panel(TstContext* suite, const TstCase* item);

int test_controller_link_arcball_rotation_only_keeps_target_centered(
    TstContext* suite, const TstCase* item);

int test_controller_link_arcball_bidirectional_does_not_accumulate_drag(
    TstContext* suite, const TstCase* item);

int test_controller_link_panzoom_extent_x_only(TstContext* suite, const TstCase* item);

int test_controller_link_panzoom_extent_x_equal_aspect_panels(
    TstContext* suite, const TstCase* item);

int test_controller_link_panzoom_extent_x_bidirectional_does_not_accumulate_drag(
    TstContext* suite, const TstCase* item);

int test_controller_link_panzoom_two_way_target_drives_source(
    TstContext* suite, const TstCase* item);

int test_controller_link_validation(TstContext* suite, const TstCase* item);

int test_controller_link_destroy_stops_arcball_propagation(TstContext* suite, const TstCase* item);

int test_controller_destroy_detaches_panels_links_and_reuses_slot(
    TstContext* suite, const TstCase* item);

int test_controller_destroy_preserves_other_panel_bindings(TstContext* suite, const TstCase* item);

int test_scene_capabilities_diagnostics(TstContext* suite, const TstCase* item);

int test_frame_plan_static_render(TstContext* suite, const TstCase* item);

int test_frame_plan_render_pass_roles(TstContext* suite, const TstCase* item);

int test_frame_plan_clear(TstContext* suite, const TstCase* item);

int test_frame_plan_growth_json(TstContext* suite, const TstCase* item);

int test_frame_plan_render_visual_growth(TstContext* suite, const TstCase* item);

int test_frame_plan_render_visual_capacity_limit(TstContext* suite, const TstCase* item);

int test_frame_plan_json_escapes_labels(TstContext* suite, const TstCase* item);

int test_scene_resource_keys(TstContext* suite, const TstCase* item);

int test_frame_plan_render_visual_metadata(TstContext* suite, const TstCase* item);
int test_frame_plan_render_visual_metadata_wgsl_uses_typed_labels(
    TstContext* suite, const TstCase* item);
int test_frame_plan_render_splat_metadata_wgsl_uses_typed_labels(
    TstContext* suite, const TstCase* item);
int test_frame_plan_render_primitive_metadata_wgsl_uses_typed_labels(
    TstContext* suite, const TstCase* item);
int test_frame_plan_render_image_metadata_wgsl_uses_typed_labels(
    TstContext* suite, const TstCase* item);
int test_frame_plan_render_textured_mesh_metadata_wgsl_uses_typed_labels(
    TstContext* suite, const TstCase* item);
int test_frame_plan_render_metadata_complete(TstContext* suite, const TstCase* item);
int test_frame_plan_render_visual_metadata_diagnostic(TstContext* suite, const TstCase* item);
int test_frame_plan_draw_resource_validation_rejects_short_position(
    TstContext* suite, const TstCase* item);

int test_frame_plan_dynamic_update(TstContext* suite, const TstCase* item);

int test_frame_plan_texture_upload_json_includes_region(TstContext* suite, const TstCase* item);

int test_frame_plan_texture_upload_json_includes_color_role(
    TstContext* suite, const TstCase* item);

int test_frame_plan_readbacks(TstContext* suite, const TstCase* item);

int test_frame_plan_query_readback_copy_metadata(TstContext* suite, const TstCase* item);

int test_frame_plan_buffer_to_texture_copy(TstContext* suite, const TstCase* item);

int test_frame_plan_abi_rejects_invalid_structs(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_static_multipass(TstContext* suite, const TstCase* item);

int test_frame_plan_products_schema(TstContext* suite, const TstCase* item);

int test_frame_plan_products_color_successor(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_cross_panel(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_implicit_samples(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_undefined_background(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_format_inference(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_incoherent_surface_record(
    TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_incompatible_concrete_format(
    TstContext* suite, const TstCase* item);
int test_frame_plan_products_associated_encoding(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_omitted_reader(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_intervening_writer(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_alias_overlap(TstContext* suite, const TstCase* item);

int test_frame_plan_products_explicit_shader_resolve(TstContext* suite, const TstCase* item);

int test_frame_plan_products_attachment_resolve(TstContext* suite, const TstCase* item);

int test_frame_plan_products_consumer_growth(TstContext* suite, const TstCase* item);

int test_frame_plan_products_reject_orphan_use(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_ascii(TstContext* suite, const TstCase* item);

int test_frame_plan_trace_env(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_dependencies_dump(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_depth_peeling_shape(TstContext* suite, const TstCase* item);


int test_frame_plan_graph_validation_read_before_write(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_validation_topological_order(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_validation_ambiguous_producer(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_validation_missing_usage(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_validation_attachment_kind(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_validation_attachment_extent(TstContext* suite, const TstCase* item);

int test_frame_plan_graph_validation_pass_kind(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_static_render(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_static_render_glsl(TstContext* suite, const TstCase* item);
int test_frame_plan_emit_drp2_defaults_missing_mvp_to_identity(
    TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_split_packets(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_rejects_unsupported_shader_format(
    TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_rejects_small_caps(TstContext* suite, const TstCase* item);

int test_scene_arcball_only_mvp_composition(TstContext* suite, const TstCase* item);
int test_scene_camera_arcball_mvp_composition(TstContext* suite, const TstCase* item);

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
int test_frame_plan_emit_drp2_static_render_glsl_executes(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_readback_glsl_executes(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_two_frames_glsl_executes(
    TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_dynamic_two_frames_glsl_executes(
    TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_texture_two_frames_glsl_executes(
    TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_compute_two_frames_glsl_executes(
    TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_depth_peeling_graph_executes(TstContext* suite, const TstCase* item);

int test_scene_drp2_offscreen_canvas_frame(TstContext* suite, const TstCase* item);

int test_scene_point_emit_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_sphere_emit_glsl_executes(TstContext* suite, const TstCase* item);
int test_scene_sphere_mode(TstContext* suite, const TstCase* item);

int test_scene_sphere_analytic_shader_contract(TstContext* suite, const TstCase* item);

int test_scene_segment_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_segment_caps(TstContext* suite, const TstCase* item);

int test_scene_vector_style_and_bounds(TstContext* suite, const TstCase* item);

int test_scene_vector_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_segment_pulled_quads(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_draw_desc(TstContext* suite, const TstCase* item);

int test_scene_vector_pulled_anchor_scale(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_window_math(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_window_seams(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_full_window_seam(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_growth_buckets(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_failed_emit_retry(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_vector_param_retry(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_packet_validation(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_alloc_failure(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_vector_representation_switch(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_device_limit_growth(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_storage_rows_refused(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_vector_switch_late_failure(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_vector_invalid_settles(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_vector_material_uploads(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_vector_switch_windows(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_txn_vector_alloc_failure(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_txn_segment_cold_alloc_failure(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_txn_material_failure(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_txn_cold_material(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_txn_fresh_predicate(TstContext* suite, const TstCase* item);

int test_scene_stroke_pull_txn_image_quads(TstContext* suite, const TstCase* item);

int test_scene_vector_curved_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_stroke_query_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_segment_query_pulled_rows(TstContext* suite, const TstCase* item);

int test_scene_path_stroke_style(TstContext* suite, const TstCase* item);

int test_scene_point_like_lowering_policy(TstContext* suite, const TstCase* item);

int test_scene_splat_api_and_attrs(TstContext* suite, const TstCase* item);

int test_scene_splat_emit_instanced_quads(TstContext* suite, const TstCase* item);

int test_scene_point_emit_glsl_native_points(TstContext* suite, const TstCase* item);

int test_scene_point_style_emits_glsl_and_wgsl(TstContext* suite, const TstCase* item);

int test_scene_point_filled_no_stroke_uses_fill_shader(TstContext* suite, const TstCase* item);

int test_scene_marker_api_and_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_point_emit_wgsl_instanced_quads(TstContext* suite, const TstCase* item);

int test_scene_pixel_emit_glsl_native_square_points(TstContext* suite, const TstCase* item);

int test_scene_pixel_emit_wgsl_instanced_quads(TstContext* suite, const TstCase* item);

int test_scene_primitive_triangle_list_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_primitive_lit_glsl_uses_spirv(TstContext* suite, const TstCase* item);

int test_scene_primitive_line_strip_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_primitive_triangle_list_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_mesh_indexed_default_color_emits_draw_indexed(
    TstContext* suite, const TstCase* item);

int test_scene_mesh_geometry_replacement_uses_logical_index_count(
    TstContext* suite, const TstCase* item);

int test_scene_mesh_unbound_texcoords_growth_executes(TstContext* suite, const TstCase* item);

int test_scene_mesh_geometry_unchanged_indices_skip_upload(
    TstContext* suite, const TstCase* item);

int test_scene_mesh_geometry_replacement_switches_indexing(
    TstContext* suite, const TstCase* item);

int test_scene_buffer_destroy_requests_frame_and_emits_retirement(
    TstContext* suite, const TstCase* item);

int test_scene_destroy_multiple_visual_buffers(TstContext* suite, const TstCase* item);

int test_scene_mesh_instance_count_shrink_uses_logical_extent(
    TstContext* suite, const TstCase* item);

int test_scene_mesh_geometry_replacement_failure_rolls_back(
    TstContext* suite, const TstCase* item);

int test_scene_mesh_instance_transform_emits_instanced_draw(
    TstContext* suite, const TstCase* item);

int test_scene_mesh_emits_depth_attachment(TstContext* suite, const TstCase* item);

int test_scene_textured_mesh_emits_texture_pipeline(TstContext* suite, const TstCase* item);
int test_scene_sampled_plane_alpha_contract(TstContext* suite, const TstCase* item);
int test_scene_sampled_plane_wgsl(TstContext* suite, const TstCase* item);
int test_app_offscreen_sampled_plane_mask_depth(TstContext* suite, const TstCase* item);
int test_app_offscreen_sampled_plane_wboit(TstContext* suite, const TstCase* item);
int test_app_offscreen_sampled_plane_material(TstContext* suite, const TstCase* item);

int test_scene_mesh_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_textured_mesh_sampling_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_indexed_primitive_emits_draw_indexed(TstContext* suite, const TstCase* item);

int test_scene_shared_index_buffer_emits_one_upload(TstContext* suite, const TstCase* item);

int test_scene_indexed_primitive_material_updates_runtime(TstContext* suite, const TstCase* item);

int test_scene_path_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_path_line_width_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_path_repeated_endpoint_closes_subpath(TstContext* suite, const TstCase* item);

int test_scene_path_closed_star_cache_adjacency(TstContext* suite, const TstCase* item);

int test_scene_image_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_image_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_image_sampling_nearest_emits_sampler_filters(
    TstContext* suite, const TstCase* item);

int test_scene_image_linear_color_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_glyph_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_labels_emit_signed_glsl(TstContext* suite, const TstCase* item);

int test_scene_labels_emit_unsigned_glsl(TstContext* suite, const TstCase* item);

int test_scene_labels_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_image_emit_uses_common_and_texture_sets(TstContext* suite, const TstCase* item);

int test_scene_visual_common_binding_layout_order(TstContext* suite, const TstCase* item);

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
int test_app_offscreen(TstContext* suite, const TstCase* item);

int test_app_view_capabilities(TstContext* suite, const TstCase* item);

int test_app_view_desc_offscreen_scale(TstContext* suite, const TstCase* item);

int test_app_view_desc_offscreen_exact_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_small_view_clamps_layout(TstContext* suite, const TstCase* item);

int test_app_offscreen_scheduler_sees_scene_dirty_without_request(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_frame_callback_enables_continuous_scheduler(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_interaction_demand_is_view_scoped(TstContext* suite, const TstCase* item);

int test_app_offscreen_query_requests_notify_hosted_callback(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_shared_scene_request_frame_subscribers(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_reopen_same_scene_first_frame(TstContext* suite, const TstCase* item);

int test_app_offscreen_timer_advances_in_app_run(TstContext* suite, const TstCase* item);

int test_app_offscreen_timer_advances_in_render_once(TstContext* suite, const TstCase* item);

int test_app_offscreen_render_enabled_gate(TstContext* suite, const TstCase* item);

int test_app_offscreen_draw_failure_retries(TstContext* suite, const TstCase* item);

int test_view_panel_panzoom_helper(TstContext* suite, const TstCase* item);

int test_view_connects_prebound_panel_controller(TstContext* suite, const TstCase* item);

#if defined(DVZ_HAS_GLFW) && DVZ_HAS_GLFW
int test_app_external_surface_release_waits(TstContext* suite, const TstCase* item);
#endif

int test_app_offscreen_lit_primitive_depth_orders_overlap(TstContext* suite, const TstCase* item);

int test_app_offscreen_lit_primitive_depth_cue_darkens_far(TstContext* suite, const TstCase* item);
int test_app_offscreen_standard_roughness_changes_highlight(
    TstContext* suite, const TstCase* item);
int test_app_offscreen_standard_metallic_suppresses_diffuse(
    TstContext* suite, const TstCase* item);
int test_app_offscreen_standard_emissive_survives_unlit_scene(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_mesh_renders_nonblank(TstContext* suite, const TstCase* item);

int test_app_offscreen_rotated_mesh_depth_orders_faces(TstContext* suite, const TstCase* item);

int test_app_offscreen_camera_arcball_mesh_renders_cube(TstContext* suite, const TstCase* item);

#endif
#endif

int test_frame_plan_emit_drp2_readback(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_dynamic_uploads(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_texture_sampling(TstContext* suite, const TstCase* item);

int test_frame_plan_emit_drp2_compute_assisted(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_two_frames(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_dynamic_two_frames(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_dynamic_grow_buffer(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_texture_extent_changes(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_object_map_grows(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_rejects_empty_persistent_keys(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_wgsl_query_shader_resolves(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_wgsl_missing_source_preflight(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_texture_two_frames(TstContext* suite, const TstCase* item);

int test_frame_plan_emitter_runtime_compute_two_frames(TstContext* suite, const TstCase* item);



int test_scene_json(TstContext* suite, const TstCase* item);

int test_scene_visual_attach_default_coord_space(TstContext* suite, const TstCase* item);

int test_scene_visual_attach_explicit_rects_emit_metadata(TstContext* suite, const TstCase* item);

int test_scene_json_includes_field_dirty_metadata(TstContext* suite, const TstCase* item);

int test_scene_json_includes_buffer_binding_metadata(TstContext* suite, const TstCase* item);

int test_scene_panel_full_helper(TstContext* suite, const TstCase* item);

int test_scene_lifetime_local_ids(TstContext* suite, const TstCase* item);

int test_scene_grid_resolve_weights_fixed_and_spans(TstContext* suite, const TstCase* item);

int test_scene_grid_resolve_rejects_invalid_inputs(TstContext* suite, const TstCase* item);

int test_scene_grid_panel_recomputes_before_emit(TstContext* suite, const TstCase* item);

int test_scene_grid_panel_tracks_figure_resize(TstContext* suite, const TstCase* item);

int test_scene_grid_destroy_detaches_panels_and_reuses_slot(
    TstContext* suite, const TstCase* item);

int test_scene_grid_destroy_detached_panel_still_emits(TstContext* suite, const TstCase* item);

int test_scene_panel_destroy_removes_grid_attachment(TstContext* suite, const TstCase* item);

int test_scene_panel_slot_reuse(TstContext* suite, const TstCase* item);

int test_scene_panel_slot_capacity(TstContext* suite, const TstCase* item);

int test_scene_panel_slot_init_failure(TstContext* suite, const TstCase* item);

int test_scene_panel_slot_query_lifetime(TstContext* suite, const TstCase* item);

int test_scene_panel_slot_interaction_lifetime(TstContext* suite, const TstCase* item);

int test_scene_reference_grid_api_and_geometry(TstContext* suite, const TstCase* item);

int test_scene_controller_mode_view_proj_strips_panel_model(
    TstContext* suite, const TstCase* item);

int test_orientation_gizmo_create_place_resize_and_visibility(
    TstContext* suite, const TstCase* item);

int test_scene_figure_destroy_cascades_and_reuses_slot(TstContext* suite, const TstCase* item);

int test_scene_rejects_cross_scene_visual(TstContext* suite, const TstCase* item);

int test_scene_z_layer_orders_emit(TstContext* suite, const TstCase* item);

int test_scene_controller_mode_fixed_emits_separate_mvp(TstContext* suite, const TstCase* item);

int test_scene_split_pass_visuals_emit_separate_common_mvp(TstContext* suite, const TstCase* item);

int test_scene_visual_local_transform_bounds_and_clear(TstContext* suite, const TstCase* item);

int test_scene_visual_local_transform_emits_per_visual_mvp(TstContext* suite, const TstCase* item);

int test_scene_visual_data_coord_space_tracks_panel_view2d_resize(
    TstContext* suite, const TstCase* item);

int test_scene_equal_aspect_view_and_panel_coord_spaces(TstContext* suite, const TstCase* item);

int test_scene_mesh_local_transform_without_instances(TstContext* suite, const TstCase* item);

int test_scene_visual_local_transform_family_audit(TstContext* suite, const TstCase* item);

int test_scene_panel_one_pass_per_panel(TstContext* suite, const TstCase* item);

int test_scene_multi_panel_reuses_fixed_pipeline_and_bind_group_state(
    TstContext* suite, const TstCase* item);

int test_scene_multi_panel_glsl_emits_viewport_scissor_commands(
    TstContext* suite, const TstCase* item);

int test_scene_overlapping_depth_panels_glsl_clear_depth(TstContext* suite, const TstCase* item);

int test_scene_panel_light_ownership_and_lifecycle(TstContext* suite, const TstCase* item);
int test_scene_panel_default_light_allocation_failure_unwinds(
    TstContext* suite, const TstCase* item);
int test_scene_panel_light_upload_is_shared(TstContext* suite, const TstCase* item);

int test_app_offscreen_panel_three_visuals_all_drawn(TstContext* suite, const TstCase* item);

int test_app_offscreen_point_depth_orders_overlap(TstContext* suite, const TstCase* item);

int test_app_offscreen_wboit_mesh_order_independent_layers(TstContext* suite, const TstCase* item);
int test_app_offscreen_wboit_nonzero_panel_origin(TstContext* suite, const TstCase* item);
int test_app_offscreen_opaque_sphere_alpha_preserves_coverage(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_source_over_mesh_depth_and_blend(TstContext* suite, const TstCase* item);

int test_app_offscreen_additive_mesh_blend(TstContext* suite, const TstCase* item);

int test_app_offscreen_depth_peel_effective_alpha(TstContext* suite, const TstCase* item);

int test_app_offscreen_mesh_ao_effective_alpha(TstContext* suite, const TstCase* item);

int test_app_offscreen_depth_peel_mesh_two_layers(TstContext* suite, const TstCase* item);

int test_app_offscreen_depth_peel_mesh_three_layers(TstContext* suite, const TstCase* item);

int test_app_offscreen_scene_occlusion_hidden_alpha(TstContext* suite, const TstCase* item);

int test_app_offscreen_source_over_scene_occlusion_matrix(TstContext* suite, const TstCase* item);

int test_app_offscreen_point_depth_cue_darkens_far(TstContext* suite, const TstCase* item);

int test_app_offscreen_point_default_edge_has_fractional_pixels(
    TstContext* suite, const TstCase* item);

int test_app_transparent_view_policy(TstContext* suite, const TstCase* item);

int test_app_transparent_empty_margins_resize(TstContext* suite, const TstCase* item);

int test_app_transparent_disc_rim_is_straight(TstContext* suite, const TstCase* item);

int test_app_transparent_background_behind_disc(TstContext* suite, const TstCase* item);

int test_app_transparent_translucent_layers_both_orders(TstContext* suite, const TstCase* item);

int test_app_transparent_matches_opaque_over_clear(TstContext* suite, const TstCase* item);

int test_app_transparent_opaque_alpha_policy(TstContext* suite, const TstCase* item);

int test_app_transparent_mask_msaa_coverage(TstContext* suite, const TstCase* item);

int test_app_transparent_msaa_point_rim(TstContext* suite, const TstCase* item);

int test_app_transparent_background_order(TstContext* suite, const TstCase* item);

int test_app_transparent_tiny_alpha(TstContext* suite, const TstCase* item);

int test_app_transparent_path_alpha_policy(TstContext* suite, const TstCase* item);

int test_app_transparent_volume_composite_straight(TstContext* suite, const TstCase* item);
int test_app_volume_blended_over_background(TstContext* suite, const TstCase* item);
int test_app_volume_blended_layer_order(TstContext* suite, const TstCase* item);
int test_app_volume_blended_against_mesh_depth(TstContext* suite, const TstCase* item);
int test_app_volume_additive_over_background(TstContext* suite, const TstCase* item);
int test_app_volume_additive_layers(TstContext* suite, const TstCase* item);

int test_app_transparent_query_bypass(TstContext* suite, const TstCase* item);

int test_app_offscreen_records_dvzr_frames(TstContext* suite, const TstCase* item);

int test_app_offscreen_colorbar_has_visible_ramp_and_labels(
    TstContext* suite, const TstCase* item);

int test_scene_background_color_creates_fixed_quad(TstContext* suite, const TstCase* item);

int test_scene_background_descriptor_gradient_and_image(TstContext* suite, const TstCase* item);

int test_scene_panel_border_creates_fixed_overlay(TstContext* suite, const TstCase* item);

int test_scene_panel_plot_clip_rect_metadata(TstContext* suite, const TstCase* item);
int test_scene_panel_frame_snapshot_core(TstContext* suite, const TstCase* item);
int test_scene_panel_frame_snapshot_guide_layouts(TstContext* suite, const TstCase* item);
int test_scene_panel_view3d_state_readback(TstContext* suite, const TstCase* item);

int test_scene_adjacent_panels_plot_scissor_no_bleed(TstContext* suite, const TstCase* item);

int test_scene_scale_colormap_colorbar_core(TstContext* suite, const TstCase* item);

int test_scene_scale_guide_descriptor_abi_rejects_invalid_structs(
    TstContext* suite, const TstCase* item);

int test_scene_field_descriptor_abi_rejects_invalid_structs(
    TstContext* suite, const TstCase* item);

int test_scene_categorical_scale_entries(TstContext* suite, const TstCase* item);

int test_scene_placement_helpers(TstContext* suite, const TstCase* item);

int test_scene_legend_lifecycle_and_reserve(TstContext* suite, const TstCase* item);

int test_scene_legend_prepare_visuals(TstContext* suite, const TstCase* item);

int test_scene_legend_emit_stream_contains_derived_visuals(TstContext* suite, const TstCase* item);

int test_scene_colorbar_auto_reserve_and_visuals(TstContext* suite, const TstCase* item);

int test_scene_colorbar_prepare_is_idempotent(TstContext* suite, const TstCase* item);

int test_scene_colorbar_auto_reserve_tracks_resize(TstContext* suite, const TstCase* item);

int test_scene_colorbar_attached_respects_panel_padding(TstContext* suite, const TstCase* item);

int test_scene_colorbar_detached_placement(TstContext* suite, const TstCase* item);

int test_scene_colorbar_updates_retained_visuals(TstContext* suite, const TstCase* item);

int test_scene_colorbar_emit_stream_contains_derived_visuals(
    TstContext* suite, const TstCase* item);

int test_scene_colorbar_invalid_domain_reports_diagnostic(TstContext* suite, const TstCase* item);

int test_scene_colorbar_rejects_unsupported_requests(TstContext* suite, const TstCase* item);

int test_scene_colorbar_rejects_cross_scene_scale(TstContext* suite, const TstCase* item);

int test_scene_image_visual_binds_colormap_scale(TstContext* suite, const TstCase* item);

int test_scene_sampled_field_color_role_defaults(TstContext* suite, const TstCase* item);

int test_scene_external_sampled_field_contract(TstContext* suite, const TstCase* item);

int test_scene_external_sampled_field_frame_plan(TstContext* suite, const TstCase* item);

int test_scene_sampled_field_color_role_rejects_invalid_semantics(
    TstContext* suite, const TstCase* item);

int test_scene_sampled_fields_set_explicit_color_roles(TstContext* suite, const TstCase* item);

int test_scene_labels_visual_binds_categorical_scale(TstContext* suite, const TstCase* item);

int test_scene_labels_state_setters(TstContext* suite, const TstCase* item);

int test_scene_visual_scale_rejects_cross_scene_scale(TstContext* suite, const TstCase* item);

int test_scene_visual_buffer_rejects_cross_scene_buffer(TstContext* suite, const TstCase* item);

int test_scene_image_scalar_texture_uses_bound_scale(TstContext* suite, const TstCase* item);

int test_scene_image_r16_float_field_uses_bound_scale(TstContext* suite, const TstCase* item);

int test_scene_image_r16_snorm_field_uses_bound_scale(TstContext* suite, const TstCase* item);

int test_scene_visual_field_rejects_cross_scene_field(TstContext* suite, const TstCase* item);

int test_scene_sampled_field_update_region(TstContext* suite, const TstCase* item);

int test_scene_sampled_field_rejects_unsupported_format(TstContext* suite, const TstCase* item);

int test_scene_image_visual_rejects_3d_field(TstContext* suite, const TstCase* item);

int test_scene_volume_visual_binds_3d_field(TstContext* suite, const TstCase* item);

int test_scene_volume_field_emit_realizes_3d_texture(TstContext* suite, const TstCase* item);

int test_scene_volume_retained_controls(TstContext* suite, const TstCase* item);

int test_scene_volume_rgba_field_no_transfer(TstContext* suite, const TstCase* item);

int test_scene_volume_label_slice_uses_categorical_scale(TstContext* suite, const TstCase* item);

int test_scene_volume_label_composite_uses_first_hit_shader(
    TstContext* suite, const TstCase* item);

int test_scene_volume_signed_label_composite_uses_first_hit_shader(
    TstContext* suite, const TstCase* item);

int test_scene_volume_label_sparse_lookup_buffer(TstContext* suite, const TstCase* item);

int test_scene_volume_signed_label_sparse_lookup_buffer(TstContext* suite, const TstCase* item);

int test_scene_volume_label_mip_reports_unsupported(TstContext* suite, const TstCase* item);

int test_scene_volume_visual_metadata_lowering(TstContext* suite, const TstCase* item);

int test_scene_volume_scalar_transfer_function_uploads_rgba(
    TstContext* suite, const TstCase* item);

int test_scene_sampled_field_3d_emits_runtime_texture_upload(
    TstContext* suite, const TstCase* item);

int test_scene_sampled_field_update_region_rejects_out_of_bounds(
    TstContext* suite, const TstCase* item);

int test_scene_sampled_field_destroy_clears_visual_binding(TstContext* suite, const TstCase* item);

int test_scene_shared_field_update_marks_two_visuals_dirty(TstContext* suite, const TstCase* item);

int test_scene_image_field_partial_update_emits_texture_subregion(
    TstContext* suite, const TstCase* item);

int test_scene_image_field_resize_emits_texture_reallocation(
    TstContext* suite, const TstCase* item);

int test_scene_shared_field_mixed_full_and_partial_uploads(TstContext* suite, const TstCase* item);

int test_scene_rejects_unsupported_point_attribute(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode(TstContext* suite, const TstCase* item);

int test_scene_visual_technique_eligibility_inventory(TstContext* suite, const TstCase* item);

int test_scene_visual_technique_eligibility_preflight(TstContext* suite, const TstCase* item);

int test_scene_visual_technique_provider_wgsl_preflight(TstContext* suite, const TstCase* item);

int test_scene_visual_depth_test(TstContext* suite, const TstCase* item);

int test_scene_visual_scene_occlusion_flags(TstContext* suite, const TstCase* item);

int test_scene_visual_scene_occlusion_frame_plan(TstContext* suite, const TstCase* item);

int test_scene_visual_scene_occlusion_emits_drp2(TstContext* suite, const TstCase* item);

int test_scene_volume_slice_uses_volume_occlusion(TstContext* suite, const TstCase* item);

int test_scene_volume_slice_uses_generic_scene_occlusion(TstContext* suite, const TstCase* item);

int test_scene_visual_internal_material_state(TstContext* suite, const TstCase* item);

int test_scene_visual_material_setter(TstContext* suite, const TstCase* item);

int test_scene_pixel_depth_cue_toggle_switches_pipeline(TstContext* suite, const TstCase* item);

int test_scene_visual_pass_capabilities(TstContext* suite, const TstCase* item);

int test_scene_visual_family_registry_coverage(TstContext* suite, const TstCase* item);

int test_scene_draw_contract_resolver_matrix(TstContext* suite, const TstCase* item);

int test_scene_role_policy_mapping_complete(TstContext* suite, const TstCase* item);

int test_scene_render_contract_validation_errors(TstContext* suite, const TstCase* item);

int test_scene_frame_plan_missing_graph_pass_fails_contract(
    TstContext* suite, const TstCase* item);

int test_scene_panel_composition_binding_is_one_to_one(TstContext* suite, const TstCase* item);
int test_scene_panel_composition_hidpi_geometry(TstContext* suite, const TstCase* item);
int test_scene_panel_local_intermediate_realization(TstContext* suite, const TstCase* item);
int test_scene_panel_local_resize_refresh(TstContext* suite, const TstCase* item);

int test_scene_render_contract_rejects_untyped_visual_metadata(
    TstContext* suite, const TstCase* item);

int test_scene_panel_graph_failure_reports_specific_diagnostic(
    TstContext* suite, const TstCase* item);

int test_scene_gbuffer_runtime_lowering(TstContext* suite, const TstCase* item);
int test_scene_surface_products_single_sample_contract(TstContext* suite, const TstCase* item);
int test_scene_surface_products_msaa_resolve_contract(TstContext* suite, const TstCase* item);

int test_scene_frame_plan_node_reallocation_safe(TstContext* suite, const TstCase* item);

int test_scene_frame_plan_visual_reallocation_safe(TstContext* suite, const TstCase* item);

int test_scene_msaa_runtime_lowering(TstContext* suite, const TstCase* item);
int test_scene_owned_raster_domain_msaa(TstContext* suite, const TstCase* item);
int test_scene_owned_raster_domain_scene_occlusion(TstContext* suite, const TstCase* item);
int test_scene_owned_raster_physical_target(TstContext* suite, const TstCase* item);
int test_scene_owned_raster_forced_pixel(TstContext* suite, const TstCase* item);
int test_scene_owned_raster_gtao_origins(TstContext* suite, const TstCase* item);
int test_scene_gtao_capture_viewports(TstContext* suite, const TstCase* item);
int test_scene_gtao_capture_mixed_viewports(TstContext* suite, const TstCase* item);
int test_scene_gtao_capture_camera_contract(TstContext* suite, const TstCase* item);
int test_scene_owned_raster_sampled_bind_groups(TstContext* suite, const TstCase* item);

int test_scene_msaa_mixed_plain_panel_resolve_region(TstContext* suite, const TstCase* item);

int test_scene_msaa_blended_overlay_runtime_lowering(TstContext* suite, const TstCase* item);

int test_scene_msaa_gtao_blended_overlay_runtime_lowering(TstContext* suite, const TstCase* item);

int test_scene_msaa_runtime_capability_lowering(TstContext* suite, const TstCase* item);

int test_scene_msaa_runtime_capability_disable_topology(TstContext* suite, const TstCase* item);

int test_scene_edl_runtime_lowering(TstContext* suite, const TstCase* item);

int test_scene_edl_blended_overlay_runtime_lowering(TstContext* suite, const TstCase* item);

int test_scene_edl_depth_producer_capabilities(TstContext* suite, const TstCase* item);

int test_scene_edl_ignores_ineligible_passes(TstContext* suite, const TstCase* item);

int test_scene_gtao_graph_foundation(TstContext* suite, const TstCase* item);

int test_scene_legend_workspace_allocation_retry(TstContext* suite, const TstCase* item);
int test_scene_legend_strings_allocation_retry(TstContext* suite, const TstCase* item);
int test_scene_planning_bounded_stack(TstContext* suite, const TstCase* item);
int test_scene_planning_workspace_failure(TstContext* suite, const TstCase* item);
int test_scene_panel_composition_snapshot(TstContext* suite, const TstCase* item);

int test_scene_graph_runtime_targets_grow(TstContext* suite, const TstCase* item);

int test_scene_gtao_runtime_lowering(TstContext* suite, const TstCase* item);

int test_scene_gtao_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_sphere_gtao_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_gtao_ignores_ineligible_visuals(TstContext* suite, const TstCase* item);

/* WebGPU GTAO semantic parity (gtao_wgsl.c, tools/webgpu_gtao_check.mjs). */
#define DVZ_GTAO_PARITY_SIZE 128

typedef enum
{
    DVZ_GTAO_PARITY_LIGHTS_AMBIENT,
    DVZ_GTAO_PARITY_LIGHTS_DIRECTIONAL,
    DVZ_GTAO_PARITY_LIGHTS_MIXED,
} DvzGtaoParityLights;

typedef enum
{
    DVZ_GTAO_PARITY_AO_OFF,
    DVZ_GTAO_PARITY_AO_ON,
    DVZ_GTAO_PARITY_AO_DEBUG,
    DVZ_GTAO_PARITY_AO_DISABLED,
} DvzGtaoParityAo;

typedef struct
{
    const char* name;
    DvzGtaoParityLights lights;
    DvzGtaoParityAo left_ao;
    int right_ao; /* -1 for a single panel, otherwise the right panel's DvzGtaoParityAo */
} DvzGtaoParityCase;

uint32_t _test_gtao_parity_case_count(void);
const DvzGtaoParityCase* _test_gtao_parity_case(uint32_t index);
DvzFigure* _test_gtao_parity_figure(DvzScene* scene, const DvzGtaoParityCase* item);
char* _test_gtao_parity_wgsl_json(DvzFigure* figure, const char* name);
int test_scene_gtao_wgsl_emission(TstContext* suite, const TstCase* item);
int test_scene_gtao_wgsl_consumer_variant(TstContext* suite, const TstCase* item);
int test_scene_gtao_wgsl_parity(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_standard_blend(TstContext* suite, const TstCase* item);

int test_scene_visual_additive_blend(TstContext* suite, const TstCase* item);

int test_scene_blended_mesh_orders_after_volume_slice(TstContext* suite, const TstCase* item);

int test_scene_blended_mesh_occlusion_contracts(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_splits_frame_plan_passes(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_wboit_transparent_only_depth(
    TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_depth_peel_frame_plan(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_depth_peel_blended_overlay(
    TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_depth_peel_loads_prior_panel(
    TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_mixed_oit_rejected(TstContext* suite, const TstCase* item);
int test_scene_visual_alpha_mode_noncontiguous_wboit_preserves_order(
    TstContext* suite, const TstCase* item);
int test_scene_visual_alpha_mode_noncontiguous_depth_peel_preserves_order(
    TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_emits_depth_peel_drp2(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_requires_wboit_capabilities(
    TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_emits_wboit_drp2(TstContext* suite, const TstCase* item);

int test_scene_splat_alpha_mode_emits_wboit_drp2(TstContext* suite, const TstCase* item);

int test_scene_drp2_contract_checker_rejects_pipeline_drift(
    TstContext* suite, const TstCase* item);

int test_scene_drp2_contract_checker_rejects_raster_drift(TstContext* suite, const TstCase* item);

int test_scene_alpha_mode_toggle_refreshes_drp2_contracts(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_wboit_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_visual_alpha_mode_depth_peel_glsl_executes(TstContext* suite, const TstCase* item);

int test_scene_visual_attr_source_and_mutability_metadata(TstContext* suite, const TstCase* item);

int test_scene_visual_public_introspection(TstContext* suite, const TstCase* item);

int test_scene_public_validation(TstContext* suite, const TstCase* item);

int test_scene_visual_data_view(TstContext* suite, const TstCase* item);

int test_scene_visual_item_range_api(TstContext* suite, const TstCase* item);

int test_scene_visual_scalar_color_attr_format(TstContext* suite, const TstCase* item);

int test_scene_scalar_color_emits_rgba_upload(TstContext* suite, const TstCase* item);

int test_scene_visual_bounds_point_and_range_update(TstContext* suite, const TstCase* item);

int test_scene_visual_bounds_family_reducers(TstContext* suite, const TstCase* item);

int test_scene_visual_bounds_mesh_instance_transform(TstContext* suite, const TstCase* item);

int test_scene_panel_visual_bounds_and_union(TstContext* suite, const TstCase* item);

int test_scene_panel_visual_bounds_sphere_local_transform_screen(
    TstContext* suite, const TstCase* item);

int test_scene_panel_bounds_overlay_visual(TstContext* suite, const TstCase* item);

int test_scene_panel_bounds_overlay_visual_panzoom_padding(TstContext* suite, const TstCase* item);

int test_scene_panel_bounds_overlay_sphere_item_state_bounds(
    TstContext* suite, const TstCase* item);

int test_scene_panel_bounds_overlay_sphere_multi_radius_bounds(
    TstContext* suite, const TstCase* item);

int test_scene_panel_bounds_overlay_emit_runtime(TstContext* suite, const TstCase* item);

int test_scene_point_typed_data_upload(TstContext* suite, const TstCase* item);

int test_scene_mesh_typed_data_upload(TstContext* suite, const TstCase* item);

int test_scene_visual_index_data_upload(TstContext* suite, const TstCase* item);

int test_scene_point_storage_position_buffer_emits_usage(TstContext* suite, const TstCase* item);

int test_scene_descriptor_abi_rejects_invalid_structs(TstContext* suite, const TstCase* item);

int test_scene_visual_shader_transform_future_compat(TstContext* suite, const TstCase* item);

int test_scene_compute_point_position_buffer_emits_drp2(TstContext* suite, const TstCase* item);

int test_scene_mesh_geometry_upload(TstContext* suite, const TstCase* item);

int test_scene_polygon_composite(TstContext* suite, const TstCase* item);

int test_scene_polygon_set_composite(TstContext* suite, const TstCase* item);

int test_scene_graph_composite(TstContext* suite, const TstCase* item);

int test_scene_additional_typed_data_uploads(TstContext* suite, const TstCase* item);

int test_scene_typed_upload_rejects_wrong_family(TstContext* suite, const TstCase* item);

int test_scene_point_external_position_buffer_emits_no_upload(
    TstContext* suite, const TstCase* item);

int test_scene_point_external_position_buffer_executes(TstContext* suite, const TstCase* item);

int test_scene_point_rejects_texcoords_attribute(TstContext* suite, const TstCase* item);

int test_scene_primitive_rejects_size_attribute(TstContext* suite, const TstCase* item);

int test_scene_path_rejects_size_attribute(TstContext* suite, const TstCase* item);

int test_scene_image_rejects_size_attribute(TstContext* suite, const TstCase* item);

int test_scene_emit_warns_visual_with_no_position(TstContext* suite, const TstCase* item);

int test_scene_rejects_mismatched_point_attribute_counts(TstContext* suite, const TstCase* item);

int test_scene_point_visual_resizes_existing_attributes(TstContext* suite, const TstCase* item);

int test_scene_rejects_range_update_without_full_allocation(
    TstContext* suite, const TstCase* item);

int test_scene_stream_allows_mutation_after_emit(TstContext* suite, const TstCase* item);

int test_scene_query_registry_covers_active_visual_families(
    TstContext* suite, const TstCase* item);

int test_scene_image_query_reuses_retained_request_executor(
    TstContext* suite, const TstCase* item);

int test_scene_query_rejects_untyped_render_plan(TstContext* suite, const TstCase* item);

int test_scene_query_queue_processes_native_results(TstContext* suite, const TstCase* item);

int test_scene_query_queue_coalesces_pending_requests(TstContext* suite, const TstCase* item);
int test_scene_query_scope_lifecycle_beyond_capacity(TstContext* suite, const TstCase* item);

int test_scene_query_queue_preserves_panel_local_y_orientation(
    TstContext* suite, const TstCase* item);

int test_scene_query_deferred_guide_targets_are_unsupported(
    TstContext* suite, const TstCase* item);

int test_scene_query_volume_sample_is_explicitly_unsupported(
    TstContext* suite, const TstCase* item);

int test_scene_query_skips_fixed_visuals(TstContext* suite, const TstCase* item);

int test_scene_query_rejects_missing_query_profile(TstContext* suite, const TstCase* item);

int test_scene_query_does_not_auto_select_2xr32_profile(TstContext* suite, const TstCase* item);

int test_scene_query_rejects_family_unsupported_profile(TstContext* suite, const TstCase* item);

int test_scene_image_query_resolves_sample(TstContext* suite, const TstCase* item);

int test_scene_image_query_preserves_subpixel_texels(TstContext* suite, const TstCase* item);

int test_scene_image_query_plan_preserves_linear_color_role(
    TstContext* suite, const TstCase* item);

int test_scene_image_query_linear_color_sample_not_decoded(TstContext* suite, const TstCase* item);

int test_scene_image_query_generated_rect_samples_position(TstContext* suite, const TstCase* item);

int test_scene_image_query_panzoom_samples_transformed_position(
    TstContext* suite, const TstCase* item);

int test_scene_image_sample_query_readback_failure(TstContext* suite, const TstCase* item);

int test_scene_point_query_misses_empty_pixel(TstContext* suite, const TstCase* item);

int test_scene_point_query_item_range_global_identity(TstContext* suite, const TstCase* item);

int test_scene_pixel_query_accepts_square_corner(TstContext* suite, const TstCase* item);

int test_scene_pixel_query_preserves_vertical_item_orientation(
    TstContext* suite, const TstCase* item);

int test_scene_marker_query_accepts_bbox_corner(TstContext* suite, const TstCase* item);

int test_scene_marker_query_preserves_vertical_item_orientation(
    TstContext* suite, const TstCase* item);

int test_scene_sphere_query_resolves_item(TstContext* suite, const TstCase* item);
int test_scene_sphere_query_camera_clip_surface(TstContext* suite, const TstCase* item);

int test_scene_sphere_query_resolves_camera_arcball_item(TstContext* suite, const TstCase* item);

int test_scene_sphere_query_preserves_camera_arcball_y_orientation(
    TstContext* suite, const TstCase* item);

int test_scene_segment_query_resolves_item(TstContext* suite, const TstCase* item);

int test_scene_segment_query_pulled_high_ids(TstContext* suite, const TstCase* item);

int test_scene_path_query_resolves_item(TstContext* suite, const TstCase* item);

int test_scene_path_query_round_degenerate_coverage(TstContext* suite, const TstCase* item);

int test_scene_path_query_nonfinite_breaks(TstContext* suite, const TstCase* item);

int test_scene_path_thin_query_segment_ids(TstContext* suite, const TstCase* item);

int test_scene_path_query_dense_spike_tip(TstContext* suite, const TstCase* item);

int test_scene_path_neighbour_widths_link_joints(TstContext* suite, const TstCase* item);

int test_scene_path_query_join_ownership(TstContext* suite, const TstCase* item);

int test_scene_path_duplicate_lowering_preserves_source(TstContext* suite, const TstCase* item);

int test_scene_path_nonfinite_rows_break_finite_runs(TstContext* suite, const TstCase* item);

int test_scene_vector_query_resolves_straight_item(TstContext* suite, const TstCase* item);

int test_scene_vector_query_resolves_curved_item(TstContext* suite, const TstCase* item);

int test_scene_primitive_query_resolves_item(TstContext* suite, const TstCase* item);

int test_scene_mesh_query_resolves_item(TstContext* suite, const TstCase* item);

int test_scene_mesh_query_resolves_instance_item(TstContext* suite, const TstCase* item);

int test_scene_image_query_resolves_item(TstContext* suite, const TstCase* item);

int test_scene_volume_query_resolves_item(TstContext* suite, const TstCase* item);

int test_scene_volume_query_resolves_sample(TstContext* suite, const TstCase* item);

int test_scene_volume_query_resolves_label_sample(TstContext* suite, const TstCase* item);

int test_scene_volume_query_resolves_high_uint_label_sample(
    TstContext* suite, const TstCase* item);

int test_scene_volume_query_resolves_signed_label_sample(TstContext* suite, const TstCase* item);

int test_scene_volume_query_resolves_sample_uvw_profile(TstContext* suite, const TstCase* item);

int test_scene_volume_sample_query_rejects_deferred_policies(
    TstContext* suite, const TstCase* item);

int test_scene_volume_sample_query_rejects_unsupported_format(
    TstContext* suite, const TstCase* item);

int test_scene_volume_sample_query_readback_failure(TstContext* suite, const TstCase* item);

int test_scene_labels_query_resolves_category(TstContext* suite, const TstCase* item);

int test_scene_labels_query_high_unsigned_id(TstContext* suite, const TstCase* item);

int test_scene_labels_query_rejects_missing_field(TstContext* suite, const TstCase* item);

int test_scene_labels_query_rejects_unsupported_format(TstContext* suite, const TstCase* item);

int test_scene_labels_query_readback_failure(TstContext* suite, const TstCase* item);

int test_scene_query_processes_item_and_pixel_results(TstContext* suite, const TstCase* item);

int test_scene_stream_snapshot_freezes_upload_payloads(TstContext* suite, const TstCase* item);

int test_scene_stream_survives_scene_destroy_after_emit(TstContext* suite, const TstCase* item);

int test_scene_artifact_allows_mutation_after_emit(TstContext* suite, const TstCase* item);

int test_scene_point_emit(TstContext* suite, const TstCase* item);

int test_scene_external_unorm_target_encodes_srgb(TstContext* suite, const TstCase* item);

int test_scene_external_unorm_target_legacy_srgb_blend(TstContext* suite, const TstCase* item);

int test_scene_transparent_emit_output_contract(TstContext* suite, const TstCase* item);

int test_scene_transparent_emit_rejects_unknown_flags(TstContext* suite, const TstCase* item);

int test_scene_transparent_emit_requires_float_targets(TstContext* suite, const TstCase* item);

int test_scene_transparent_emit_wgsl_alpha_variant(TstContext* suite, const TstCase* item);

int test_scene_transparent_alpha_variant_shader_keys(TstContext* suite, const TstCase* item);

int test_scene_transparent_emit_rejects_alpha_to_coverage(TstContext* suite, const TstCase* item);

int test_scene_transparent_emit_bgra_target(TstContext* suite, const TstCase* item);
int test_scene_transparent_volume_associated_source(TstContext* suite, const TstCase* item);
int test_scene_transparent_emit_alpha_quantization(TstContext* suite, const TstCase* item);
int test_scene_transparent_shader_contract(TstContext* suite, const TstCase* item);
int test_scene_transparent_emit_legacy_encoding(TstContext* suite, const TstCase* item);
int test_scene_opaque_emit_final_pass_encoding(TstContext* suite, const TstCase* item);
int test_scene_transparent_emit_resize_rebinds_final_pass(TstContext* suite, const TstCase* item);
int test_scene_transparent_emit_rejects_additive_color(TstContext* suite, const TstCase* item);
int test_scene_volume_opaque_output_blend_routes(TstContext* suite, const TstCase* item);

int test_scene_path_emit(TstContext* suite, const TstCase* item);

int test_scene_path_line_mode_api(TstContext* suite, const TstCase* item);

int test_scene_path_thin_finite_scan(TstContext* suite, const TstCase* item);

int test_scene_path_thin_emit(TstContext* suite, const TstCase* item);

int test_scene_path_line_status_two_panels(TstContext* suite, const TstCase* item);

int test_scene_path_line_status_failure_and_reset(TstContext* suite, const TstCase* item);

int test_scene_path_thin_upload_retry_first(TstContext* suite, const TstCase* item);

int test_scene_path_thin_upload_retry_changed_gaps(TstContext* suite, const TstCase* item);

int test_scene_path_thin_upload_emitter_reset(TstContext* suite, const TstCase* item);

int test_scene_path_thin_pending_work(TstContext* suite, const TstCase* item);

int test_scene_path_line_status_columns(TstContext* suite, const TstCase* item);

int test_scene_path_thin_upload_append_failure(TstContext* suite, const TstCase* item);

int test_scene_path_stroke_subpath_retry(TstContext* suite, const TstCase* item);

int test_scene_path_stroke_endpoint_gap_retry(TstContext* suite, const TstCase* item);

int test_scene_path_stroke_payload_failures(TstContext* suite, const TstCase* item);

int test_scene_path_stroke_staged_then_failed(TstContext* suite, const TstCase* item);

int test_scene_path_stroke_vector_retry(TstContext* suite, const TstCase* item);

int test_scene_vector_active_representation_pending(TstContext* suite, const TstCase* item);

int test_scene_path_line_status_fractional_columns(TstContext* suite, const TstCase* item);

int test_scene_path_series_index(TstContext* suite, const TstCase* item);

int test_scene_path_series_update(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_eligibility(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_projection(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_projection_ftz(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_reference(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_span(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_limits(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_abi(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_caps(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_setter(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_emit(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_fallback(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_range_update(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_payload_failures(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_query_caps(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_plot(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_resolution(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_context(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_scope(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_scope_state(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_failure(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_query_failed_scales(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_query_current(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_query_owned(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_query_reach(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_query_picking(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_query_plan_lifetime(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_stroke_deferred(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_dense_rows(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_domain_limits(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_reclaim(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_lifecycle_gpu(TstContext* suite, const TstCase* item);
int test_scene_path_envelope_multiple_figures(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_index_retry(TstContext* suite, const TstCase* item);

int test_scene_path_envelope_emit_caps(TstContext* suite, const TstCase* item);

int test_scene_path_auto_decide(TstContext* suite, const TstCase* item);

int test_scene_path_auto_scope(TstContext* suite, const TstCase* item);

int test_scene_path_auto_hysteresis(TstContext* suite, const TstCase* item);

int test_scene_path_auto_attachments(TstContext* suite, const TstCase* item);

int test_scene_path_auto_failure(TstContext* suite, const TstCase* item);

int test_scene_path_auto_cold(TstContext* suite, const TstCase* item);
int test_scene_path_auto_cold_sharing(TstContext* suite, const TstCase* item);

int test_scene_path_auto_invalidation(TstContext* suite, const TstCase* item);

int test_scene_path_auto_ineligible(TstContext* suite, const TstCase* item);

int test_scene_path_auto_warning(TstContext* suite, const TstCase* item);

int test_scene_image_emit(TstContext* suite, const TstCase* item);

int test_scene_image_multi_item_emit(TstContext* suite, const TstCase* item);

int test_scene_image_pixel_anchor_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_empty_figure_emit_clear_only(TstContext* suite, const TstCase* item);

int test_scene_point_emit_has_vertex_layout(TstContext* suite, const TstCase* item);

int test_scene_point_item_range_emit_glsl(TstContext* suite, const TstCase* item);

int test_scene_point_item_range_emit_wgsl(TstContext* suite, const TstCase* item);

int test_scene_point_item_range_empty_clear_no_reupload(TstContext* suite, const TstCase* item);

int test_scene_second_emit_no_uploads_when_not_dirty(TstContext* suite, const TstCase* item);

int test_scene_runtime_emitter_reset_reemits_payloads(TstContext* suite, const TstCase* item);

int test_scene_runtime_emitter_reset_reemits_custom_panel_lights(
    TstContext* suite, const TstCase* item);

int test_scene_pending_render_work_tracks_volume_state(TstContext* suite, const TstCase* item);

int test_scene_pending_render_work_tracks_labels_state(TstContext* suite, const TstCase* item);

int test_scene_pending_render_work_clears_unlit_background(TstContext* suite, const TstCase* item);

int test_scene_hidden_visual_first_visible_later_uploads(TstContext* suite, const TstCase* item);

int test_scene_hidden_indexed_mesh_first_visible_later_uploads(
    TstContext* suite, const TstCase* item);

int test_scene_hidden_wboit_mesh_scene_occlusion_two_frames_glsl_executes(
    TstContext* suite, const TstCase* item);

int test_scene_partial_update_uploads_only_range(TstContext* suite, const TstCase* item);

int test_scene_repeated_partial_updates_across_frames(TstContext* suite, const TstCase* item);

int test_scene_partial_update_merges_ranges_before_emit(TstContext* suite, const TstCase* item);

int test_scene_multiple_panels_multiple_point_visuals_emit(TstContext* suite, const TstCase* item);

int test_scene_render_pass_scope_excludes_resource_commands(
    TstContext* suite, const TstCase* item);

int test_scene_interaction_core(TstContext* suite, const TstCase* item);

int test_scene_interaction_descriptor_abi_rejects_invalid_structs(
    TstContext* suite, const TstCase* item);

int test_scene_text_annotation_descriptor_abi_rejects_invalid_structs(
    TstContext* suite, const TstCase* item);

int test_scene_guide_descriptor_abi_rejects_invalid_structs(
    TstContext* suite, const TstCase* item);

int test_scene_bars_descriptor_and_data_validation(TstContext* suite, const TstCase* item);

int test_scene_band_descriptor_and_data_validation(TstContext* suite, const TstCase* item);

int test_scene_overlay_descriptor_abi_rejects_invalid_structs(
    TstContext* suite, const TstCase* item);

int test_scene_item_interaction_defaults_and_lifetime(TstContext* suite, const TstCase* item);

int test_scene_item_interaction_input_queries(TstContext* suite, const TstCase* item);

int test_scene_item_interaction_drag_suppresses_hover(TstContext* suite, const TstCase* item);

int test_scene_item_interaction_applies_results(TstContext* suite, const TstCase* item);
int test_scene_hover_unchanged_result_preserves_revision(TstContext* suite, const TstCase* item);

int test_scene_selection_apply_query_and_link_keys(TstContext* suite, const TstCase* item);

int test_scene_selection_link_key_is_semantic_identity(TstContext* suite, const TstCase* item);

int test_scene_selection_apply_query_updates_item_state(TstContext* suite, const TstCase* item);

int test_scene_pixel_hover_selection_item_state(TstContext* suite, const TstCase* item);

int test_scene_sphere_hover_selection_item_state(TstContext* suite, const TstCase* item);

int test_scene_mesh_instance_hover_selection_item_state(TstContext* suite, const TstCase* item);

int test_scene_selection_no_card_preserves_item_state(TstContext* suite, const TstCase* item);

int test_scene_selection_card_realizes_query_metadata(TstContext* suite, const TstCase* item);

int test_scene_overlay_card_public_api(TstContext* suite, const TstCase* item);

int test_scene_overlay_card_desc_defaults(TstContext* suite, const TstCase* item);

int test_scene_overlay_card_rich_text_public_api(TstContext* suite, const TstCase* item);

int test_scene_text_annotation_bookkeeping(TstContext* suite, const TstCase* item);

int test_scene_guide_line_and_span_prepare_visuals(TstContext* suite, const TstCase* item);

int test_scene_bars_prepare_visuals(TstContext* suite, const TstCase* item);

int test_scene_band_prepare_visuals(TstContext* suite, const TstCase* item);

int test_scene_font_defaults(TstContext* suite, const TstCase* item);

int test_scene_text_sdf_default_font(TstContext* suite, const TstCase* item);

int test_scene_text_custom_font_propagation(TstContext* suite, const TstCase* item);

int test_scene_text_semantic_object_realization(TstContext* suite, const TstCase* item);

int test_scene_text_preserves_long_strings(TstContext* suite, const TstCase* item);

int test_scene_text_batched_collection_items(TstContext* suite, const TstCase* item);

int test_scene_text_batched_layout_spacing(TstContext* suite, const TstCase* item);

int test_scene_text_plot_anchor(TstContext* suite, const TstCase* item);

int test_scene_text_data_no_plot_clip(TstContext* suite, const TstCase* item);

int test_scene_text_bitmap_visual_realization(TstContext* suite, const TstCase* item);

int test_scene_text_sdf_visual_realization(TstContext* suite, const TstCase* item);

int test_scene_text_auto_renderer_selection(TstContext* suite, const TstCase* item);

int test_scene_text_msdf_atlas_spec_scales_range(TstContext* suite, const TstCase* item);

int test_scene_text_font_atlas_expands_for_utf8(TstContext* suite, const TstCase* item);

int test_scene_annotation_text_tracks_atlas_generation(TstContext* suite, const TstCase* item);

int test_scene_text_font_atlas_missing_glyph_fallback(TstContext* suite, const TstCase* item);

int test_scene_text_msdf_shader_uses_rgb_distance(TstContext* suite, const TstCase* item);

int test_scene_text_source_msdf_uses_embedded_atlas(
    TstContext* suite, const TstCase* item);

int test_scene_text_font_source_identity(TstContext* suite, const TstCase* item);

int test_scene_text_atlas_product_defaults(TstContext* suite, const TstCase* item);

int test_scene_text_atlas_product_builds_source_ascii(TstContext* suite, const TstCase* item);

int test_scene_text_atlas_product_is_deterministic(TstContext* suite, const TstCase* item);

int test_scene_text_atlas_product_budget_failure_is_empty(TstContext* suite, const TstCase* item);

int test_scene_text_atlas_capacity_failure_rolls_back(
    TstContext* suite, const TstCase* item);

int test_scene_text_scientific_fallback_all_backends(TstContext* suite, const TstCase* item);

int test_scene_text_public_font_atlas_api(TstContext* suite, const TstCase* item);

int test_scene_text_atlas_utf8_runtime_readback(TstContext* suite, const TstCase* item);

int test_scene_text_many_labels_render_plan(TstContext* suite, const TstCase* item);

int test_scene_text_panzoom_glyph_anchor_coordinates(TstContext* suite, const TstCase* item);

int test_scene_data_annotation_uses_data_controller_policy(TstContext* suite, const TstCase* item);

int test_scene_data_annotation_panzoom_matches_data_visual(TstContext* suite, const TstCase* item);

int test_scene_data_annotation_glyph_draw_uses_plot_viewport(
    TstContext* suite, const TstCase* item);

int test_scene_text_attach_mode_change_syncs_glyphs(TstContext* suite, const TstCase* item);

int test_scene_text_block_parse_markup(TstContext* suite, const TstCase* item);

int test_scene_text_block_measure(TstContext* suite, const TstCase* item);

int test_scene_text_block_rasterize(TstContext* suite, const TstCase* item);

int test_scene_text_block_image_lowering(TstContext* suite, const TstCase* item);

#if defined(DVZ_HAS_APP) && DVZ_HAS_APP
int test_app_offscreen_has_nonblank_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_clips_behind_camera(TstContext* suite, const TstCase* item);

int test_app_offscreen_segment_rows_keep_style(TstContext* suite, const TstCase* item);
int test_app_offscreen_segment_window_seams_keep_style(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_preserves_lateral_stroke_overlap(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_path_preserves_rotated_cap_overlap(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_path_preserves_miter_join_overlap(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_path_join_has_no_center_gap(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_join_modes_are_ordered(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_round_degenerate_envelope(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_nonfinite_rows_break_stroke(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_round_alpha_subdivision(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_dense_spike_reaches_extrema(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_joins_apply_alpha_once(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_miter_limit_falls_back_to_bevel(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_path_tapered_join_keeps_coverage(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_near_reversal_miter_limit(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_join_alpha_at_pixel_centers(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_join_near_plane_neighbour(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_far_joint_miter_reaches_view(TstContext* suite, const TstCase* item);
int test_app_offscreen_path_raster_viewport_offset(TstContext* suite, const TstCase* item);
int test_app_offscreen_path_far_joint_bodies_share_ownership(
    TstContext* suite, const TstCase* item);
int test_app_offscreen_path_far_joint_depth_ownership(TstContext* suite, const TstCase* item);
int test_app_offscreen_path_depth_fringe_msaa(TstContext* suite, const TstCase* item);

int test_app_offscreen_path_closed_star_seam_has_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_pixel_square_has_nonblank_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_points_edl_renders(TstContext* suite, const TstCase* item);

int test_app_offscreen_points_edl_changes_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_points_edl_strength_changes_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_points_edl_projection_stable(TstContext* suite, const TstCase* item);

int test_app_offscreen_mesh_ao_affects_ambient_lighting(TstContext* suite, const TstCase* item);

int test_app_offscreen_sphere_gtao_darkens_contact(TstContext* suite, const TstCase* item);

int test_app_offscreen_gtao_projection_zoom_stability(TstContext* suite, const TstCase* item);

int test_app_offscreen_gtao_panel_locality(TstContext* suite, const TstCase* item);

int test_app_offscreen_gtao_resize_stability(TstContext* suite, const TstCase* item);

int test_app_offscreen_image_has_nonblank_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_text_has_nonblank_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_sdf_text_has_nonblank_pixels(TstContext* suite, const TstCase* item);

int test_app_offscreen_text_block_raster_has_nonblank_pixels(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_overlay_rich_card_has_visible_pixels(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_image_field_partial_update_changes_region(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_shared_field_mixed_runtime_updates(TstContext* suite, const TstCase* item);

int test_app_offscreen_image_retained_render_second_frame(TstContext* suite, const TstCase* item);

int test_app_offscreen_retained_render_second_frame(TstContext* suite, const TstCase* item);

int test_app_offscreen_resize_reuses_runtime_with_mesh_and_image(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_query_request_steady_state(TstContext* suite, const TstCase* item);
int test_app_offscreen_query_observes_submitted_geometry_before_callback(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_gsp_first_slice_smoke(TstContext* suite, const TstCase* item);

int test_app_offscreen_gsp_image_nearest_point_no_stroke_smoke(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_image_hanning_matches_agg_model(TstContext* suite, const TstCase* item);

int test_app_offscreen_two_panel_points_light_both_halves(TstContext* suite, const TstCase* item);

int test_app_offscreen_marker_query_selection_preserves_vertical_orientation(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_pixel_query_selection_preserves_vertical_orientation(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_clear_color(TstContext* suite, const TstCase* item);

int test_app_offscreen_midgray_srgb_readback(TstContext* suite, const TstCase* item);

int test_app_offscreen_legacy_srgb_blend_readback(TstContext* suite, const TstCase* item);

int test_app_offscreen_legacy_external_srgb_target(TstContext* suite, const TstCase* item);

int test_app_offscreen_linear_color_field_not_decoded(TstContext* suite, const TstCase* item);

int test_app_offscreen_alpha_over_nonblack_linear(TstContext* suite, const TstCase* item);

int test_app_offscreen_colormap_srgb_lut_linear_blend(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_slice_renders_field(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_rgba_srgb_linear_blend(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_mip_renders_bright_slice(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_composite_renders_field(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_label_composite_renders_category(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_label_composite_renders_sparse_category(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_occlusion_slice_renders(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_occlusion_region_delta(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_occlusion_perspective_camera(TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_slice_scene_occlusion_dimming(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_slice_mesh_scene_occlusion_toggle(
    TstContext* suite, const TstCase* item);

int test_app_offscreen_volume_depth_occluded_by_primitive(TstContext* suite, const TstCase* item);

int test_app_capture_rejects_wrong_dimensions(TstContext* suite, const TstCase* item);

int test_app_capture_rejects_undersized_buffer(TstContext* suite, const TstCase* item);
#endif

#if defined(DVZ_DRP2_HAS_VKLITE) && DVZ_DRP2_HAS_VKLITE
int test_scene_point_large_count_executes(TstContext* suite, const TstCase* item);
#endif

int test_scene(TstSuite* suite);
int test_scene_axis_calendar(TstSuite* suite);
int test_scene_axis_maxn(TstSuite* suite);
int test_scene_axis_multiple(TstSuite* suite);
int test_scene_infinite_line(TstSuite* suite);

int test_scene_wboit_wgsl_composition(TstContext* suite, const TstCase* item);
int test_scene_dense_geometry_empty_restore(TstContext* suite, const TstCase* item);
int test_scene_point_wboit_shader_contract(TstContext* suite, const TstCase* item);
int test_scene_point_wboit_glsl_executes(TstContext* suite, const TstCase* item);
int test_scene_point_wboit_wgsl_packets(TstContext* suite, const TstCase* item);

int test_scene_indexed_item_state_buffer_copies_and_updates_atomically(TstContext* suite, const TstCase* item);

int test_scene_indexed_item_state_buffer_rejects_invalid_cardinality(TstContext* suite, const TstCase* item);

int test_scene_indexed_item_state_mesh_binding_copies_and_unbinds(TstContext* suite, const TstCase* item);

int test_scene_indexed_item_state_sparse_updates_reach_each_figure(TstContext* suite, const TstCase* item);

int test_scene_indexed_item_state_retries_after_volume_preparation_failure(
    TstContext* suite, const TstCase* item);

int test_scene_indexed_item_state_shader_profile_matrix(TstContext* suite, const TstCase* item);

int test_scene_mesh_fragment_clip_contract(TstContext* suite, const TstCase* item);
int test_scene_mesh_fragment_clip_shader_matrix(TstContext* suite, const TstCase* item);

int test_scene_mesh_fragment_clip_queries(TstContext* suite, const TstCase* item);

int test_scene_mesh_fragment_clip_consumers_retry(TstContext* suite, const TstCase* item);

int test_scene_panel_title_lifecycle(TstContext* suite, const TstCase* item);
int test_scene_panel_title_emission(TstContext* suite, const TstCase* item);
int test_scene_panel_title_alignment(TstContext* suite, const TstCase* item);
int test_scene_panel_title_multiline(TstContext* suite, const TstCase* item);

int test_scene_builtin_shader_precompiled_variants(TstContext* suite, const TstCase* item);
int test_scene_builtin_shader_missing_spirv_warns(TstContext* suite, const TstCase* item);

int test_app_offscreen_paused_view_does_not_exhaust_frames(TstContext* suite, const TstCase* item);

int test_turntable_scene_nested_pose_publication(TstContext* suite, const TstCase* item);
