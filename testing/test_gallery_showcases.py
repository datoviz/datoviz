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
    assert not list(daq._updates(0, 0))
    assert daq.ROWS[0] == daq.CHANNEL_COUNT - 1
    assert daq.ROWS[-1] == 0
    # Cover normal progress, wrap, and a delayed frame that missed a whole sweep.
    for previous, head in [(128, 192), (size - 16, size + 48), (0, size + 48)]:
        chunks = list(daq._updates(previous, head))
        assert 1 <= len(chunks) <= 2
        assert sum(len(data) for _, data in chunks) == min(size, head - previous + 1) * stride
        for offset, data in chunks:
            assert offset % stride == 0 and offset + len(data) <= size * stride
            lines = data.reshape(-1, daq.CHANNEL_COUNT, 2, 3)
            assert np.all(np.abs(lines[:, :, 1, 0] - lines[:, :, 0, 0]) < 2 / daq.SAMPLE_RATE)
            assert np.all(lines[:, :, :, 1] > -0.5)
            assert np.all(lines[:, :, :, 1] < daq.CHANNEL_COUNT - 0.5)
        last = chunks[-1][1][-stride:].reshape(-1, 2, 3)
        np.testing.assert_array_equal(last[:, 0], last[:, 1])

    # The neighbor of the previous seam reconnects to its original endpoint.
    end = daq._intervals(126, 127, 128)[1::2]
    first = next(daq._updates(128, 192))[1][:stride:2]
    np.testing.assert_array_equal(first, end)


def test_acquisition_advances_between_sweeps(gallery):
    _, daq = gallery
    samples = np.arange(256)
    first = daq._samples(samples)
    second = daq._samples(samples + daq.SAMPLE_COUNT)
    assert np.all(np.max(np.abs(first - second), axis=0) > 0.01)
    np.testing.assert_array_equal(second[64:], daq._samples(samples[64:] + daq.SAMPLE_COUNT))
