"""Private access to the deterministic C showcase model and its display rings."""

from __future__ import annotations

import ctypes as ct
import os
from pathlib import Path
import sys

import numpy as np


def library_path():
    if path := os.environ.get("DVZ_DAQ_REPLAY_LIBRARY"):
        return Path(path)
    name = {"win32": "streaming_daq_replay.dll", "darwin": "libstreaming_daq_replay.dylib"}
    directory = Path(__file__).resolve().parents[3] / "build/examples/c/showcases"
    return directory / name.get(sys.platform, "libstreaming_daq_replay.so")


class Acquisition:
    """Own a C replay model. Its NumPy views are valid only inside the with block."""

    def __init__(self, channels, samples, rate):
        path = library_path()
        if not path.is_file():
            raise FileNotFoundError(
                f"Missing {path}. Run cmake --build build --target streaming_daq_replay "
                "or set DVZ_DAQ_REPLAY_LIBRARY for a custom build."
            )
        self.lib = lib = ct.CDLL(str(path.resolve()))
        values = ct.POINTER(ct.c_float)
        events = ct.POINTER(ct.c_uint8)
        lib.daq_replay_open.argtypes = [ct.c_uint32] * 3 + [ct.POINTER(values), ct.POINTER(events)]
        lib.daq_replay_open.restype = ct.c_void_p
        lib.daq_replay_advance.argtypes = [ct.c_void_p, ct.c_uint32]
        lib.daq_replay_advance.restype = ct.c_uint64
        lib.daq_replay_close.argtypes = [ct.c_void_p]
        lib.daq_replay_close.restype = None
        self.channels, self.samples, self.rate = channels, samples, rate
        self._model = None

    def __enter__(self):
        values = ct.POINTER(ct.c_float)()
        events = ct.POINTER(ct.c_uint8)()
        self._model = self.lib.daq_replay_open(
            self.channels, self.samples, self.rate, ct.byref(values), ct.byref(events)
        )
        if not self._model:
            raise RuntimeError("Cannot initialize the C DAQ model. Check its default configuration.")
        try:
            self.values = np.ctypeslib.as_array(values, shape=(self.samples, self.channels))
            self.events = np.ctypeslib.as_array(events, shape=(self.samples,))
            self.values.flags.writeable = self.events.flags.writeable = False
            self.advance(0)
            return self
        except BaseException:
            self.close()
            raise

    def advance(self, count):
        if not 0 <= count <= 0xFFFFFFFF:
            raise ValueError("Invalid acquisition sample count")
        self.head = self.lib.daq_replay_advance(self._model, count)
        if not self.head:
            raise RuntimeError("C DAQ replay failed")

    def close(self):
        self.values = self.events = None
        if self._model:
            self.lib.daq_replay_close(self._model)
            self._model = None

    def __exit__(self, *_):
        self.close()
