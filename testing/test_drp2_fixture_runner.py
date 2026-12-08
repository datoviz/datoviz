#!/usr/bin/env python3
"""Tests for the DRP2 fixture runner."""

from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.drp2_fixture_runner import DRP2FixtureRunner, DRP2SemanticValidator, SemanticFailure


def test_drp2_fixture_runner_full_corpus_passes() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover([], None, [])
    results = runner.run_fixtures(fixtures)

    assert fixtures
    assert all(result.passed for result in results)


def test_drp2_fixture_runner_can_filter_schema_negatives() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover(['spec/drp2/fixtures/negative_schema'], None, ['schema'])
    results = runner.run_fixtures(fixtures)

    assert len(results) == 5
    assert all(result.passed for result in results)
    assert all(result.actual_phase == 'schema_validation' for result in results)


def test_drp2_fixture_runner_can_filter_capability_negatives() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover(['spec/drp2/fixtures/negative'], None, ['capability'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {
        'invalid_capability_shader_module_format',
        'invalid_feature_required_shader_module_fp64',
    }.issubset(fixture_names)
    assert all(result.passed for result in results)
    assert all(result.actual_phase == 'capability_validation' for result in results)
    assert {result.actual_code for result in results} == {
        'DRP2_ERR_UNSUPPORTED_CAPABILITY',
        'DRP2_ERR_FEATURE_REQUIRED',
    }


def test_drp2_fixture_runner_can_filter_handshake_fixtures() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover([], None, ['handshake'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {'session_handshake_basic', 'invalid_handshake_unsupported_major_version'}.issubset(
        fixture_names
    )
    assert all(result.passed for result in results)


def test_drp2_fixture_runner_can_filter_error_fixtures() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover([], None, ['error'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {'error_after_failed_handshake', 'error_does_not_poison_ready_session'}.issubset(
        fixture_names
    )
    assert all(result.passed for result in results)


def test_drp2_fixture_runner_can_filter_render_state_negatives() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover(['spec/drp2/fixtures/negative'], None, ['render_state'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {'invalid_set_viewport_in_compute_pass', 'invalid_set_scissor_in_compute_pass'}.issubset(
        fixture_names
    )
    assert all(result.passed for result in results)
    assert all(result.actual_phase == 'semantic_validation' for result in results)
    assert all(result.actual_code == 'DRP2_ERR_PASS_MISMATCH' for result in results)


def test_drp2_fixture_runner_can_filter_pipeline_prerequisite_negatives() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover(['spec/drp2/fixtures/negative'], None, ['pipeline'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {'invalid_draw_without_pipeline', 'invalid_dispatch_without_pipeline'}.issubset(
        fixture_names
    )
    assert all(result.passed for result in results)
    assert all(result.actual_phase == 'semantic_validation' for result in results)
    assert {result.actual_code for result in results} == {
        'DRP2_ERR_INVALID_STATE',
        'DRP2_ERR_INVALID_ARGUMENT',
    }


def test_drp2_fixture_runner_rejects_resubmitted_command_buffer() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_queue_submit_reused_command_buffer.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_queue_submit_reused_command_buffer'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 5


def test_drp2_fixture_runner_rejects_duplicate_command_buffer_ids_in_one_submit() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_queue_submit_duplicate_ids_same_submit.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_queue_submit_duplicate_ids_same_submit'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_ARGUMENT'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_unsupported_major_version() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_handshake_unsupported_major_version.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_handshake_unsupported_major_version'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_UNSUPPORTED_VERSION'
    assert result.actual_command_index == 0


def test_drp2_fixture_runner_rejects_command_before_handshake_reply() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_handshake_command_before_reply.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_handshake_command_before_reply'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 1


def test_drp2_fixture_runner_rejects_wrong_shader_stage_in_render_pipeline() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_create_render_pipeline_wrong_shader_stage.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_create_render_pipeline_wrong_shader_stage'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_ARGUMENT'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_shader_module_fp64_without_capability() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_feature_required_shader_module_fp64.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_feature_required_shader_module_fp64'
    assert result.passed is True
    assert result.actual_phase == 'capability_validation'
    assert result.actual_code == 'DRP2_ERR_FEATURE_REQUIRED'
    assert result.actual_command_index == 2


def test_drp2_fixture_runner_rejects_command_after_failed_handshake() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_handshake_failed_then_command.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_handshake_failed_then_command'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 2


def test_drp2_fixture_runner_rejects_duplicate_hello() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_handshake_duplicate_hello.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_handshake_duplicate_hello'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 1


def test_drp2_fixture_runner_rejects_duplicate_reply() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_handshake_duplicate_reply.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_handshake_duplicate_reply'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 2


def test_drp2_fixture_runner_rejects_error_before_hello() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_error_before_hello.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_error_before_hello'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 0


def test_drp2_fixture_runner_rejects_write_texture_bad_mip_level() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_write_texture_bad_mip_level.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_write_texture_bad_mip_level'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_OUT_OF_RANGE'
    assert result.actual_command_index == 3


def test_drp2_fixture_runner_rejects_write_texture_bad_bytes_per_row() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_write_texture_bad_bytes_per_row.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_write_texture_bad_bytes_per_row'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_LAYOUT'
    assert result.actual_command_index == 3


def test_drp2_fixture_runner_rejects_write_texture_short_payload() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_write_texture_short_payload.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_write_texture_short_payload'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_LAYOUT'
    assert result.actual_command_index == 3


def test_drp2_fixture_runner_rejects_copy_buffer_to_texture_bad_rows_per_image() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_copy_buffer_to_texture_bad_rows_per_image.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_copy_buffer_to_texture_bad_rows_per_image'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_LAYOUT'
    assert result.actual_command_index == 5


def test_drp2_fixture_runner_rejects_draw_after_end_render_pass() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_draw_after_end_render_pass.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_draw_after_end_render_pass'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 10


def test_drp2_fixture_runner_rejects_dispatch_after_end_compute_pass() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_dispatch_after_end_compute_pass.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_dispatch_after_end_compute_pass'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 8


def test_drp2_fixture_runner_rejects_copy_after_finish_encoder() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_copy_after_finish_encoder.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_copy_after_finish_encoder'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 6


def test_drp2_fixture_runner_rejects_copy_texture_to_buffer_bad_mip_level() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_copy_texture_to_buffer_bad_mip_level.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_copy_texture_to_buffer_bad_mip_level'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_OUT_OF_RANGE'
    assert result.actual_command_index == 5


def test_drp2_fixture_runner_rejects_copy_texture_to_buffer_bad_bytes_per_row() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_copy_texture_to_buffer_bad_bytes_per_row.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_copy_texture_to_buffer_bad_bytes_per_row'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_LAYOUT'
    assert result.actual_command_index == 5


def test_drp2_fixture_runner_rejects_copy_texture_to_buffer_bad_rows_per_image() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_copy_texture_to_buffer_bad_rows_per_image.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_copy_texture_to_buffer_bad_rows_per_image'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_LAYOUT'
    assert result.actual_command_index == 5


def test_drp2_fixture_runner_can_filter_vertex_binding_negatives() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover(['spec/drp2/fixtures/negative'], None, ['vertex_binding'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {'invalid_draw_missing_vertex_buffer'}.issubset(fixture_names)
    assert all(result.passed for result in results)
    assert all(result.actual_phase == 'semantic_validation' for result in results)
    assert all(result.actual_code == 'DRP2_ERR_INVALID_STATE' for result in results)


def test_drp2_fixture_runner_rejects_missing_index_buffer_binding() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_drawindexed_missing_index_buffer.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_drawindexed_missing_index_buffer'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 11


def test_drp2_fixture_runner_can_filter_bind_group_negatives() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixtures = runner.discover(['spec/drp2/fixtures/negative'], None, ['bind_group'])
    results = runner.run_fixtures(fixtures)
    fixture_names = {result.fixture_name for result in results}

    assert {
        'invalid_bind_group_entries_mismatch_layout',
        'invalid_set_bind_group_dynamic_offsets_missing',
        'invalid_bind_group_wrong_resource_usage',
    }.issubset(fixture_names)
    assert all(result.passed for result in results)
    assert {result.actual_phase for result in results} == {
        'schema_validation',
        'semantic_validation',
    }


def test_drp2_fixture_runner_rejects_wrong_bind_group_resource_kind() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_bind_group_wrong_resource_kind.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_bind_group_wrong_resource_kind'
    assert result.passed is True
    assert result.actual_phase == 'schema_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_ARGUMENT'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_wrong_bind_group_resource_usage() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_bind_group_wrong_resource_usage.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_bind_group_wrong_resource_usage'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_set_scissor_in_compute_pass() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_set_scissor_in_compute_pass.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_scissor_in_compute_pass'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_PASS_MISMATCH'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_set_blend_constant_in_compute_pass() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_set_blend_constant_in_compute_pass.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_blend_constant_in_compute_pass'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_PASS_MISMATCH'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_set_stencil_reference_in_compute_pass() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_set_stencil_reference_in_compute_pass.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_stencil_reference_in_compute_pass'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_PASS_MISMATCH'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_bind_group_entries_mismatch_layout() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_bind_group_entries_mismatch_layout.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_bind_group_entries_mismatch_layout'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_ARGUMENT'
    assert result.actual_command_index == 4


def test_drp2_fixture_runner_rejects_wrong_bind_group_layout_slot() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_set_bind_group_wrong_layout_slot.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_bind_group_wrong_layout_slot'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 14


def test_drp2_fixture_runner_rejects_missing_dynamic_offsets() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_set_bind_group_dynamic_offsets_missing.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_bind_group_dynamic_offsets_missing'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 14


def test_drp2_fixture_runner_rejects_misordered_dynamic_offsets() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/negative/invalid_set_bind_group_dynamic_offsets_misordered.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_bind_group_dynamic_offsets_misordered'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_OUT_OF_RANGE'
    assert result.actual_command_index == 15


def test_drp2_fixture_runner_rejects_destroying_bind_group_layout_still_referenced_by_recorded_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_bind_group_layout_still_referenced_by_recorded_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_bind_group_layout_still_referenced_by_recorded_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 18


def test_drp2_fixture_runner_rejects_destroying_bind_group_layout_still_referenced_by_submitted_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_bind_group_layout_still_referenced_by_submitted_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_bind_group_layout_still_referenced_by_submitted_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 19


def test_drp2_fixture_runner_rejects_set_bind_group_after_pipeline_rebind_without_required_dynamic_offsets() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_set_bind_group_after_pipeline_rebind_missing_dynamic_offsets.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_set_bind_group_after_pipeline_rebind_missing_dynamic_offsets'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 19


def test_drp2_fixture_runner_rejects_draw_after_pipeline_rebind_missing_new_vertex_slot() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_draw_after_pipeline_rebind_missing_new_vertex_slot.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_draw_after_pipeline_rebind_missing_new_vertex_slot'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_INVALID_STATE'
    assert result.actual_command_index == 15


def test_drp2_fixture_runner_cli_json_output_shape() -> None:
    root = Path(__file__).resolve().parents[1]
    fixture = 'spec/drp2/fixtures/positive/write_buffer_basic.json'
    proc = subprocess.run(
        [sys.executable, 'tools/drp2_fixture_runner.py', '--json', fixture],
        cwd=root,
        check=True,
        capture_output=True,
        text=True,
    )
    payload = json.loads(proc.stdout)

    assert isinstance(payload, list)
    assert len(payload) == 1
    result = payload[0]
    assert result['fixture_name'] == 'write_buffer_basic'
    assert result['fixture_path'] == fixture
    assert result['actual_outcome'] == 'success'
    assert result['actual_phase'] is None
    assert result['actual_code'] is None
    assert result['passed'] is True


def test_drp2_fixture_runner_cli_json_output_for_capability_negative() -> None:
    root = Path(__file__).resolve().parents[1]
    fixture = 'spec/drp2/fixtures/negative/invalid_capability_texture_format.json'
    proc = subprocess.run(
        [sys.executable, 'tools/drp2_fixture_runner.py', '--json', fixture],
        cwd=root,
        check=True,
        capture_output=True,
        text=True,
    )
    payload = json.loads(proc.stdout)

    assert isinstance(payload, list)
    assert len(payload) == 1
    result = payload[0]
    assert result['fixture_name'] == 'invalid_capability_texture_format'
    assert result['fixture_path'] == fixture
    assert result['actual_outcome'] == 'error'
    assert result['actual_phase'] == 'capability_validation'
    assert result['actual_code'] == 'DRP2_ERR_UNSUPPORTED_CAPABILITY'
    assert result['actual_command_index'] == 2
    assert result['passed'] is True


def test_drp2_fixture_runner_allows_destroying_buffer_after_submit() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/positive/destroy_buffer_after_submit.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'destroy_buffer_after_submit'
    assert result.passed is True
    assert result.actual_phase is None
    assert result.actual_code is None


def test_drp2_fixture_runner_validates_buffer_lifetime_refinements() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    expected = {
        'destroy_buffer_with_unrelated_open_encoder': None,
        'invalid_destroy_buffer_until_all_captures_submit': 'DRP2_ERR_USAGE',
        'destroy_buffer_after_all_captures_submit': None,
        'invalid_create_buffer_replacement_pending_capture': 'DRP2_ERR_USAGE',
        'replace_buffer_after_submit': None,
        'invalid_destroy_buffer_pending_readback': 'DRP2_ERR_USAGE',
        'destroy_buffer_after_readback_reply': None,
        'invalid_set_bind_group_revalidates_destroyed_buffer': 'DRP2_ERR_DESTROYED_OBJECT',
    }

    for name, code in expected.items():
        fixtures = runner.discover([], name, [])
        assert len(fixtures) == 1
        result = runner.run_fixture(fixtures[0])
        assert result.passed is True
        assert result.actual_code == code


def test_drp2_fixture_runner_retains_readback_until_reply_fully_validates() -> None:
    validator = DRP2SemanticValidator()
    commands = [
        {'cmd': 'HelloRenderer', 'version': {'major': 2, 'minor': 0}, 'client_name': 'test'},
        {
            'cmd': 'RendererHelloReply',
            'version': {'major': 2, 'minor': 0},
            'status': 'ok',
            'renderer_name': 'test',
        },
        {'cmd': 'CreateBuffer', 'id': 1, 'size': 16, 'usage': ['MAP_READ']},
        {'cmd': 'BeginCommandEncoder', 'id': 2},
        {'cmd': 'FinishCommandEncoder', 'encoder_id': 2, 'command_buffer_id': 3},
        {
            'cmd': 'QueueSubmit',
            'command_buffer_ids': [3],
            'submission_id': 4,
            'readbacks': [{'buffer_id': 1, 'offset': 0, 'size': 4}],
        },
    ]
    validator.validate(commands)

    try:
        validator._validate_command(
            6,
            {
                'cmd': 'QueueSubmitReply',
                'submission_id': 4,
                'readbacks': [{'buffer_id': 1, 'offset': 4, 'size': 4, 'data': 'AAAAAA=='}],
            },
        )
    except SemanticFailure as exc:
        assert 'does not match' in exc.message
    else:
        raise AssertionError('invalid QueueSubmitReply unexpectedly consumed the pending readback')
    try:
        validator._validate_command(
            7,
            {
                'cmd': 'QueueSubmitReply',
                'submission_id': 4,
                'readbacks': [{'buffer_id': 1, 'offset': 0, 'size': 4, 'data': '!!!!'}],
            },
        )
    except SemanticFailure as exc:
        assert 'not valid base64' in exc.message
    else:
        raise AssertionError('malformed QueueSubmitReply base64 unexpectedly consumed the readback')
    try:
        validator._validate_command(8, {'cmd': 'DestroyBuffer', 'buffer_id': 1})
    except SemanticFailure as exc:
        assert 'pending work or readback' in exc.message
    else:
        raise AssertionError('DestroyBuffer unexpectedly accepted a pending readback buffer')


def test_drp2_fixture_runner_validates_readback_reply_contract() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    expected = {
        'invalid_queue_submit_duplicate_pending_submission_id': 'DRP2_ERR_INVALID_STATE',
        'invalid_queue_submit_reply_invalid_base64': 'DRP2_ERR_INVALID_ARGUMENT',
        'invalid_queue_submit_reply_data_size': 'DRP2_ERR_INVALID_ARGUMENT',
        'invalid_queue_submit_reply_out_of_order': 'DRP2_ERR_INVALID_STATE',
    }

    for name, code in expected.items():
        fixtures = runner.discover([], name, [])
        assert len(fixtures) == 1
        result = runner.run_fixture(fixtures[0])
        assert result.passed is True
        assert result.actual_code == code


def test_drp2_fixture_runner_rejects_destroying_texture_still_referenced_by_submitted_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_texture_still_referenced_by_submitted_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_texture_still_referenced_by_submitted_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 8


def test_drp2_fixture_runner_rejects_destroying_texture_view_still_referenced_by_submitted_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_texture_view_still_referenced_by_submitted_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_texture_view_still_referenced_by_submitted_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 16


def test_drp2_fixture_runner_rejects_destroying_bind_group_still_referenced_by_submitted_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_bind_group_still_referenced_by_submitted_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_bind_group_still_referenced_by_submitted_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 20


def test_drp2_fixture_runner_accepts_sampler_create_and_bind() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path('spec/drp2/fixtures/positive/sampler_create_and_bind_basic.json')
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'sampler_create_and_bind_basic'
    assert result.passed is True
    assert result.actual_phase is None
    assert result.actual_code is None


def test_drp2_fixture_runner_rejects_destroying_sampler_still_referenced_by_recorded_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_sampler_still_referenced_by_recorded_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_sampler_still_referenced_by_recorded_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 17


def test_drp2_fixture_runner_rejects_destroying_sampler_still_referenced_by_submitted_work() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = Path(
        'spec/drp2/fixtures/negative/invalid_destroy_sampler_still_referenced_by_submitted_work.json'
    )
    result = runner.run_fixture(runner.root_dir / fixture)

    assert result.fixture_name == 'invalid_destroy_sampler_still_referenced_by_submitted_work'
    assert result.passed is True
    assert result.actual_phase == 'semantic_validation'
    assert result.actual_code == 'DRP2_ERR_USAGE'
    assert result.actual_command_index == 18


def test_drp2_fixture_runner_accepts_submitted_buffer_group_retirement() -> None:
    runner = DRP2FixtureRunner(Path(__file__).resolve().parents[1])
    fixture = runner.root_dir / 'spec/drp2/fixtures/positive/destroy_submitted_buffer_bind_group.json'
    result = runner.run_fixture(fixture)
    assert result.passed is True
    assert result.actual_outcome == 'success'


def test_drp2_buffer_group_retirement_waits_for_every_recording() -> None:
    root = Path(__file__).resolve().parents[1]
    data = json.loads((root / 'spec/drp2/fixtures/positive/destroy_submitted_buffer_bind_group.json').read_text())
    commands = data['commands']
    begin = next(i for i, c in enumerate(commands) if c['cmd'] == 'BeginCommandEncoder')
    submit = next(i for i, c in enumerate(commands) if c['cmd'] == 'QueueSubmit')
    recording = json.loads(json.dumps(commands[begin:submit]))
    for c in recording:
        for field in ('id', 'encoder_id', 'pass_id', 'command_buffer_id'):
            if field in c:
                c[field] = {2: 30, 3: 31, 4: 32}.get(c[field], c[field])
    validator = DRP2SemanticValidator()
    validator.validate(commands[:submit] + recording)
    retirement = commands[-1:]
    for queue_submit in [commands[submit], {'cmd': 'QueueSubmit', 'command_buffer_ids': [32], 'submission_id': 33}]:
        try:
            validator.validate(retirement)
        except SemanticFailure as failure:
            assert failure.code == 'DRP2_ERR_USAGE'
        else:
            raise AssertionError('unsubmitted capture did not retain the group')
        validator.validate([queue_submit])
    validator.validate(retirement)
    try:
        validator.validate(retirement)
    except SemanticFailure as failure:
        assert failure.code == 'DRP2_ERR_DESTROYED_OBJECT'
    else:
        raise AssertionError('double destruction was accepted')
