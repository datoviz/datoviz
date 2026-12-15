"""Regression checks for live gallery examples and their callback boundary."""

from __future__ import annotations

import ctypes
from unittest.mock import Mock

import numpy as np
import pytest


@pytest.fixture
def gallery():
    pytest.importorskip("datoviz", exc_type=ImportError)
    from examples.python.gallery import common
    from examples.python.gallery.showcases import streaming_daq

    return common, streaming_daq


def test_frame_error_survives_ctypes_and_stops_before_capture(gallery, monkeypatch):
    common, _ = gallery
    native = Mock()
    native.dvz_view_set_frame_callback.return_value = 0
    monkeypatch.setattr(common, "dvz", native)
    monkeypatch.setattr(common, "capture_smoke", Mock())
    calls = []

    def fail(_view, index, _elapsed):
        calls.append(index)
        raise RuntimeError("frame failure")

    def run(_app, _frames):
        # Exercise the actual exception-swallowing ctypes boundary.
        callback = native.dvz_view_set_frame_callback.call_args.args[1]
        invoke = ctypes.CFUNCTYPE(None, ctypes.c_void_p, ctypes.c_void_p)(callback)
        invoke(None, None)
        invoke(None, None)

    native.dvz_app_run.side_effect = run
    with pytest.raises(RuntimeError, match="frame failure"):
        common.run_with_frame_callback(object(), object(), "test", fail)
    assert calls == [0]
    native.dvz_app_stop.assert_called_once_with(native.dvz_app.return_value)
    native.dvz_app_destroy.assert_called_once()
    native.dvz_scene_destroy.assert_called_once()
    common.capture_smoke.assert_not_called()


def test_acquisition_preserves_history_and_never_joins_sweeps(gallery):
    _, daq = gallery
    size = daq.SAMPLE_COUNT
    stride = 2 * daq.CHANNEL_COUNT
    values = np.full((size, daq.CHANNEL_COUNT), 0.125, dtype=np.float32)
    assert not list(daq._updates(values, 0, 0))
    assert daq.ROWS[0] == daq.CHANNEL_COUNT - 1
    assert daq.ROWS[-1] == 0
    for previous, head in [(128, 192), (size - 16, size + 48), (0, size + 48)]:
        chunks = list(daq._updates(values, previous, head))
        assert 1 <= len(chunks) <= 2
        assert sum(len(data) for _, data in chunks) == min(size, head - previous + 1) * stride
        for offset, data in chunks:
            assert offset % stride == 0 and offset + len(data) <= size * stride
            lines = data.reshape(-1, daq.CHANNEL_COUNT, 2, 3)
            assert np.all(np.abs(lines[:, :, 1, 0] - lines[:, :, 0, 0]) < 2 / daq.SAMPLE_RATE)
        last = chunks[-1][1][-stride:].reshape(-1, 2, 3)
        np.testing.assert_array_equal(last[:, 0], last[:, 1])
        np.testing.assert_array_equal(last[:, 0, 1], daq.ROWS)


def test_daq_matches_c_prefill_and_full_redraw_through_wrap(gallery):
    _, daq = gallery
    from examples.python.gallery.daq_replay import library_path

    if not library_path().exists():
        pytest.skip("Build streaming_daq_replay for C/Python parity checks")
    with daq.Acquisition(daq.CHANNEL_COUNT, daq.SAMPLE_COUNT, daq.SAMPLE_RATE) as model:
        # Reference data from the C showcase at the end of daq_model_prefill().
        assert model.head == 17500
        np.testing.assert_allclose(
            model.values[[0, 7499, 7500, 9999], [0, 31, 32, 63]],
            [-0.00182126, -0.01738122, 0.07486034, 0.01712027],
            atol=2e-6,
        )
        events = np.flatnonzero(model.events)
        np.testing.assert_array_equal(events, [1329, 3679, 6180, 8681])
        np.testing.assert_array_equal(model.events[events], [2, 1, 1, 3])
        vertices = daq._intervals(model.values, 0, daq.SAMPLE_COUNT, model.head)
        for target in (17564, 19999, 20000, 20001, 20129, 30129, 53585):
            previous = model.head
            model.advance(target - previous)
            assert model.head == target
            for offset, data in daq._updates(model.values, previous, target):
                vertices[offset:offset + len(data)] = data
            expected = daq._intervals(model.values, 0, daq.SAMPLE_COUNT, target)
            np.testing.assert_array_equal(vertices, expected)
