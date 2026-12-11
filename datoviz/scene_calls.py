"""Scene-call recording and encoding (browser scene-call transport, stage 1).

A `Recorder` is a module-like facade over the Datoviz ctypes facade. Allow-listed scene calls
(`spec/bindings/scene_calls.yml`) run natively and are recorded; struct constructors and local
queries pass through; host calls (app, view, canvas, window) and every other `dvz_*` function
refuse. `Recorder.build_packet()` encodes the log as a `DVSCALL` build packet that a native or
WASM scene-call session applies.

The recorder is explicit: pass it where code expects the `datoviz` module (for example
`gsp_datoviz`'s session facade). It never patches `datoviz` or any other module globally.

`NativeSession` and `reencode` bind the internal C session API for tests and parity checks.
They are not part of the public Datoviz Python API in stage 1.
"""

from __future__ import annotations

import ctypes
import math
import struct
import types

from . import _scene_calls as _meta

__all__ = [
    'Recorder',
    'SceneCallError',
    'SceneCallUnsupported',
    'NativeSession',
    'encode_packet',
    'encode_view_packet',
    'decode_view_packet',
    'reencode',
    'PACKET_BUILD',
    'PACKET_UPDATE',
    'PACKET_VIEW',
]

MAGIC = b'DVSCALL\0'
HEADER_SIZE = 56
RECORD_SIZE = 32
VERSION = (1, 0)
NULL_OFFSET = 0xFFFFFFFFFFFFFFFF
PACKET_BUILD = 1
PACKET_UPDATE = 2
PACKET_VIEW = 3

_U64 = struct.Struct('<Q')


class SceneCallError(ValueError):
    """A call or value that cannot be encoded as a scene call."""


class SceneCallUnsupported(SceneCallError):
    """A function outside the scene-call allow-list was called on a recorder."""


def schema_digest():
    """Return the schema digest (hex) that build packets carry and players require."""
    return _meta.SCHEMA_DIGEST.hex()


# -------------------------------------------------------------------------------------------------
# Writer
# -------------------------------------------------------------------------------------------------


def _align8(n):
    return (n + 7) & ~7


class _Writer:
    """Body and arena writer matching src/scene/calls/wire.c byte for byte."""

    def __init__(self):
        self.body = bytearray()
        self.arena = bytearray()
        self.record_count = 0
        self.offset_slots = []  # body positions of non-NULL arena offsets
        self._start = None

    def u64(self, x):
        self.body += _U64.pack(int(x) & 0xFFFFFFFFFFFFFFFF)

    def f32(self, x, label):
        x = float(x)
        if not math.isfinite(x):
            raise SceneCallError(f'{label}: NaN and infinite values are not encodable')
        self.u64(struct.unpack('<I', struct.pack('<f', x))[0])

    def f64(self, x, label):
        x = float(x)
        if not math.isfinite(x):
            raise SceneCallError(f'{label}: NaN and infinite values are not encodable')
        self.u64(struct.unpack('<Q', struct.pack('<d', x))[0])

    def _append(self, data, extra):
        offset = len(self.arena)
        self.arena += data
        self.arena += b'\0' * (_align8(len(data) + extra) - len(data))
        return offset

    def string(self, s, label, limit):
        if s is None:
            self.u64(NULL_OFFSET)
            self.u64(0)
            return
        if isinstance(s, str):
            s = s.encode('utf-8')
        s = bytes(s)
        if b'\0' in s:
            raise SceneCallError(f'{label}: strings cannot contain NUL')
        try:
            s.decode('utf-8', errors='strict')
        except UnicodeDecodeError as exc:
            raise SceneCallError(f'{label}: string is not valid UTF-8') from exc
        if len(s) > limit:
            raise SceneCallError(f'{label}: string longer than {limit} bytes')
        self.offset_slots.append(len(self.body))
        self.u64(self._append(s, 1))
        self.u64(len(s))

    def span(self, data):
        if not data:
            self.u64(NULL_OFFSET)
            self.u64(0)
            return
        self.offset_slots.append(len(self.body))
        self.u64(self._append(bytes(data), 0))
        self.u64(len(data))

    def begin(self, call_id):
        self._start = len(self.body)
        self.body += struct.pack('<I', call_id) + b'\0' * (RECORD_SIZE - 4)

    def end(self):
        size = len(self.body) - self._start - RECORD_SIZE
        if size > 0xFFFFFFFF:
            raise SceneCallError('record body too large')
        struct.pack_into(
            '<IIIIQQ', self.body, self._start, struct.unpack_from('<I', self.body, self._start)[0],
            0, size, 0, NULL_OFFSET, 0)
        self.record_count += 1
        self._start = None

    def finish(self, kind, epoch, sequence):
        header = MAGIC + struct.pack(
            '<HHHHIIQQQQ', HEADER_SIZE, VERSION[0], VERSION[1], kind, 0, self.record_count,
            len(self.body), len(self.arena), epoch, sequence)
        assert len(header) == HEADER_SIZE
        return header + bytes(self.body), bytes(self.arena)


# -------------------------------------------------------------------------------------------------
# Value encoding
# -------------------------------------------------------------------------------------------------


def _scalar(w, desc, value, label):
    kind = desc[0]
    if kind == 'bool':
        w.u64(1 if bool(value) else 0)
    elif kind == 'f32':
        w.f32(value, label)
    elif kind == 'f64':
        w.f64(value, label)
    elif kind == 'enum':
        v = int(value)
        if v not in desc[1]:
            raise SceneCallError(f'{label}: value {v} is not a known enum value')
        w.u64(v)
    elif kind == 'flags':
        v = int(value)
        if v < 0 or v >= (1 << desc[1]):
            raise SceneCallError(f'{label}: {v} out of range for u{desc[1]}')
        if v & ~desc[2]:
            raise SceneCallError(
                f'{label}: unknown flag bits {v & ~desc[2]:#x} (known {desc[2]:#x})')
        w.u64(v)
    elif kind == 'u':
        v = int(value)
        if v < 0 or v >= (1 << desc[1]):
            raise SceneCallError(f'{label}: {v} out of range for u{desc[1]}')
        w.u64(v)
    elif kind == 'i':
        v = int(value)
        if v < -(1 << (desc[1] - 1)) or v >= (1 << (desc[1] - 1)):
            raise SceneCallError(f'{label}: {v} out of range for i{desc[1]}')
        w.u64(v)
    else:
        raise SceneCallError(f'{label}: unknown scalar kind {kind}')


def _address(value):
    """Return the address of a ctypes pointer-like value, 0 for NULL."""
    if value is None:
        return 0
    if isinstance(value, int):
        return value
    if isinstance(value, ctypes.c_void_p):
        return value.value or 0
    if type(value).__name__ == 'CArgObject':
        # byref() results: memmove(p, p, 0) copies nothing and returns p converted through the
        # documented c_void_p argument conversion, including any byref offset.
        return ctypes.memmove(value, value, 0) or 0
    if isinstance(value, ctypes.Array):
        return ctypes.addressof(value)
    return ctypes.cast(value, ctypes.c_void_p).value or 0


def _struct_at(ctype, value, label):
    """Return a `ctype` view of a struct argument (instance, pointer or byref()), None for NULL.

    The recorder encodes after the native call succeeded, and that call's ctypes argtypes
    (POINTER(ctype)) already refused any other struct type. A byref() result is read at its
    address with the documented `ctype.from_address`, without ctypes internals.
    """
    if value is None:
        return None
    if isinstance(value, ctypes.Structure):
        if not isinstance(value, ctype):
            raise SceneCallError(f'{label}: expected {ctype.__name__}, got {type(value).__name__}')
        return value
    if isinstance(value, ctypes._Pointer):
        if not value:
            return None
        if not isinstance(value.contents, ctype):
            raise SceneCallError(f'{label}: expected a pointer to {ctype.__name__}')
        return value.contents
    if type(value).__name__ == 'CArgObject':
        addr = _address(value)
        return ctype.from_address(addr) if addr else None
    raise SceneCallError(f'{label}: cannot read a struct from {type(value).__name__}')


class _Encoder:
    def __init__(self, ids, limits=_meta.LIMITS):
        self.ids = ids  # address -> (id, type)
        self.limits = limits

    def object_id(self, value, obj_type, nullable, label):
        addr = _address(value)
        if addr == 0:
            if nullable:
                return 0
            raise SceneCallError(f'{label}: object is required')
        entry = self.ids.get(addr)
        if entry is None:
            raise SceneCallError(f'{label}: object was not created through this recorder')
        if entry[1] != obj_type:
            raise SceneCallError(f'{label}: object is a {entry[1]}, expected a {obj_type}')
        return entry[0]

    def struct_fields(self, w, name, obj, label):
        fields = [f for f in _meta.STRUCTS[name] if f[1] != 'struct_size']
        w.u64(len(fields))
        for f in fields:
            fname, kind = f[0], f[1]
            flabel = f'{label}.{fname}'
            v = getattr(obj, fname)
            if kind == 'fixed':
                for i in range(f[2]):
                    _scalar(w, f[3], v[i], flabel)
            elif kind == 'struct':
                self.struct_fields(w, f[2], v, flabel)
            elif kind == 'string':
                if f[2] and v is not None:
                    raise SceneCallError(
                        f'{flabel}: file paths are not available to the scene-call player '
                        '(embedded fonts only)')
                w.string(v, flabel, self.limits['max_string_bytes'])
            elif kind == 'object':
                w.u64(self.object_id(v, f[2], True, flabel))
            else:
                _scalar(w, f[2], v, flabel)


# -------------------------------------------------------------------------------------------------
# Recorder
# -------------------------------------------------------------------------------------------------


class _Record:
    __slots__ = ('name', 'call_id', 'created', 'body', 'arena', 'offset_slots')

    def __init__(self, name, call_id, created, body, arena, offset_slots):
        self.name = name
        self.call_id = call_id
        self.created = created
        self.body = body
        self.arena = arena
        self.offset_slots = offset_slots


def _visual_item_size(raw, visual, attr_name):
    info = raw.DvzVisualAttrInfo()
    name = attr_name if isinstance(attr_name, bytes) else str(attr_name).encode()
    for i in range(int(raw.dvz_visual_attr_count(visual))):
        if raw.dvz_visual_attr_info(visual, i, ctypes.byref(info)) == 0 and info.name == name:
            return int(info.item_size)
    raise SceneCallError(f'dvz_visual_set_data: unknown attribute {name!r}')


class _RecordingRaw:
    """Stand-in for `datoviz.raw` inside rebuilt facade functions and for direct raw calls."""

    def __init__(self, recorder, raw):
        self._recorder = recorder
        self._raw = raw
        self._cache = {}

    def __getattr__(self, name):
        cache = self.__dict__['_cache']
        if name in cache:
            return cache[name]
        value = getattr(self._raw, name)
        if name.startswith('dvz_') and callable(value):
            value = self._recorder._wrap_raw(name, value)
        cache[name] = value
        return value


class Recorder:
    """Record allow-listed Datoviz scene calls while running them natively.

    Use the recorder where code expects the `datoviz` module. Every attribute resolves through
    the Datoviz facade; allow-listed calls are recorded, the rest refuse when called.
    """

    def __init__(self, facade=None, *, logical_size=None, device_scale=1.0, reference_dpi=96.0):
        if facade is None:
            from . import _array_facade as facade
        from . import raw
        self._facade = facade
        self._raw = raw
        self._recording_raw = _RecordingRaw(self, raw)
        self._globals = None
        self._attrs = {}
        self._ids = {}  # address -> (id, type)
        self._objects = []  # (id, type, subtype, address)
        self._records = []
        self._groups = 0
        self._closed = False
        self._error = None
        self.logical_size = logical_size
        self.device_scale = float(device_scale)
        self.reference_dpi = float(reference_dpi)

    # Context manager: no global state; closing only stops further recording.
    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self._closed = True
        return False

    @property
    def records(self):
        return list(self._records)

    @property
    def objects(self):
        return list(self._objects)

    def object_id(self, value):
        """Return the scene-call object id of a recorded native object, or None."""
        entry = self._ids.get(_address(value))
        return entry[0] if entry else None

    # Facade resolution ---------------------------------------------------------------------------

    def __getattr__(self, name):
        if name.startswith('_'):
            raise AttributeError(name)
        attrs = self.__dict__['_attrs']
        if name in attrs:
            return attrs[name]
        value = getattr(self._facade, name)
        if name.startswith('dvz_') and callable(value):
            if isinstance(value, types.FunctionType) and value.__globals__.get('_raw') is self._raw:
                # Generated array-aware wrapper: rebuild it so `_raw` resolves to the recorder.
                value = self._rebuild(value)
            else:
                value = self._wrap_raw(name, value)
        attrs[name] = value
        return value

    def __dir__(self):
        return sorted(set(dir(self._facade)) | set(self.__dict__))

    def _rebuild(self, func):
        if self._globals is None:
            self._globals = dict(func.__globals__)
            self._globals['_raw'] = self._recording_raw
        out = types.FunctionType(
            func.__code__, self._globals, func.__name__, func.__defaults__, func.__closure__)
        out.__doc__ = func.__doc__
        out.__kwdefaults__ = func.__kwdefaults__
        for attr in ('argtypes', 'restype'):
            if hasattr(func, attr):
                setattr(out, attr, getattr(func, attr))
        return out

    def _wrap_raw(self, name, func):
        if name in _meta.CALLS:
            return self._recording(name, func)
        if name in _meta.PURE or name in _meta.LOCAL_QUERY or name in _meta.LIFECYCLE:
            return func
        if name.startswith(_meta.HOST_PREFIXES):
            reason = 'host functions (app, view, canvas, window) are not scene calls'
        else:
            reason = 'not in the stage 1 scene-call allow-list (spec/bindings/scene_calls.yml)'
        return _refusing(name, reason, func)

    def _recording(self, name, func):
        recorder = self

        def call(*args):
            if recorder._closed:
                raise SceneCallError('the recorder is closed')
            if recorder._error is not None:
                raise SceneCallError(f'recording stopped after an error: {recorder._error}')
            result = func(*args)
            try:
                recorder._record(name, args, result)
            except Exception as exc:
                recorder._error = str(exc)
                raise
            return result

        call.__name__ = name
        call.__doc__ = getattr(func, '__doc__', None)
        call.argtypes = getattr(func, 'argtypes', None)
        call.restype = getattr(func, 'restype', None)
        return call

    # Recording -----------------------------------------------------------------------------------

    def _register(self, address, obj_type, subtype):
        object_id = len(self._objects) + 1
        if object_id > _meta.LIMITS['max_objects']:
            raise SceneCallError('object limit exceeded')
        self._objects.append((object_id, obj_type, subtype, address))
        self._ids[address] = (object_id, obj_type)
        return object_id

    def _record(self, name, args, result):
        info = _meta.CALLS[name]
        cls = info['class']
        # Failed calls are not recorded: the caller sees the native failure.
        returns = info['returns']
        if returns == 'object' and _address(result) == 0:
            return
        if returns == 'result' and int(result) != 0:
            return
        if returns == 'bool' and not result:
            return
        params = info['params']
        if len(args) != len(params):
            raise SceneCallError(f'{name}: expected {len(params)} arguments, got {len(args)}')
        enc = _Encoder(self._ids)
        w = _Writer()
        w.begin(info['id'])
        created = None
        if cls in ('create', 'get_or_create', 'bind_scene'):
            obj_type = info['result']
            addr = _address(result)
            entry = self._ids.get(addr)
            if entry is not None and cls == 'get_or_create' and entry[1] == obj_type:
                created = entry[0]
            elif entry is not None:
                raise SceneCallError(f'{name}: native object address reused while still recorded')
            else:
                created = self._register(addr, obj_type, info['subtype'])
            w.u64(created)
        by_name = {p[0]: a for p, a in zip(params, args)}
        for index in info['wire']:
            p = params[index]
            self._param(enc, w, name, p, by_name)
        w.end()
        if cls == 'destroy':
            for p, a in zip(params, args):
                if p[1] == 'object':
                    addr = _address(a)
                    self._ids.pop(addr, None)
                    break
        self._groups |= 1 << _meta.GROUPS[info['group']]
        if name == 'dvz_figure' and self.logical_size is None:
            self.logical_size = (int(by_name['width']), int(by_name['height']))
        self._records.append(
            _Record(name, info['id'], created, bytes(w.body), bytes(w.arena), list(w.offset_slots)))

    def _param(self, enc, w, name, p, args):
        pname, kind = p[0], p[1]
        label = f'{name}.{pname}'
        value = args[pname]
        if kind == 'object':
            w.u64(enc.object_id(value, p[2], False, label))
        elif kind == 'string':
            if value is None:
                raise SceneCallError(f'{label}: string is required')
            w.string(value, label, _meta.LIMITS['max_string_bytes'])
        elif kind == 'visual_data':
            count = int(args[p[4]])
            addr = _address(value)
            if count == 0 or addr == 0:
                if count != 0:
                    raise SceneCallError(f'{label}: NULL data with a nonzero item count')
                w.span(b'')
                return
            size = count * _visual_item_size(self._raw, args[p[2]], args[p[3]])
            w.span(ctypes.string_at(addr, size))
        elif kind == 'array':
            count = int(args[p[2]])
            addr = _address(value)
            if count == 0 or addr == 0:
                if count != 0:
                    raise SceneCallError(f'{label}: NULL array with a nonzero count')
                w.span(b'')
                return
            w.span(ctypes.string_at(addr, count * p[3]))
        elif kind == 'struct_array':
            count = int(args[p[3]])
            if count > _meta.LIMITS['max_struct_array_items']:
                raise SceneCallError(f'{label}: too many items')
            if count == 0:
                return
            ctype = getattr(self._raw, p[2])
            items = ctypes.cast(ctypes.c_void_p(_address(value)), ctypes.POINTER(ctype))
            for i in range(count):
                enc.struct_fields(w, p[2], items[i], f'{label}[{i}]')
        elif kind == 'struct_ptr':
            obj = _struct_at(getattr(self._raw, p[2]), value, label)
            if obj is None and not p[3]:
                raise SceneCallError(f'{label}: argument is required')
            w.u64(0 if obj is None else 1)
            if obj is not None:
                enc.struct_fields(w, p[2], obj, label)
        elif kind == 'struct_value':
            obj = _struct_at(getattr(self._raw, p[2]), value, label)
            if obj is None:
                raise SceneCallError(f'{label}: argument is required')
            enc.struct_fields(w, p[2], obj, label)
        else:
            _scalar(w, p[2], value, label)

    # Packets -------------------------------------------------------------------------------------

    def session_info(self):
        if self.logical_size is None:
            raise SceneCallError('no figure recorded and no logical_size given')
        digest = _meta.SCHEMA_DIGEST
        w = _Writer()
        w.begin(_meta.SESSION_INFO_ID)
        for i in range(4):
            w.u64(_U64.unpack_from(digest, 8 * i)[0])
        w.u64(int(self.logical_size[0]))
        w.u64(int(self.logical_size[1]))
        w.f32(self.device_scale, 'SessionInfo.device_scale')
        w.f32(self.reference_dpi, 'SessionInfo.reference_dpi')
        w.u64(self._groups)
        w.u64(engine_version())
        w.end()
        return bytes(w.body)

    def build_packet(self, epoch=1, sequence=0):
        """Return `(packet, arena)` for a build packet holding every recorded call."""
        if self._error is not None:
            raise SceneCallError(f'recording failed: {self._error}')
        return encode_packet(
            PACKET_BUILD,
            [(self.session_info(), b'', [])] + [
                (r.body, r.arena, r.offset_slots) for r in self._records],
            epoch, sequence)

    def native_session(self, scene, epoch=1):
        """Return a native session that adopts the recorded objects, for view packets."""
        session = NativeSession(scene)
        for object_id, obj_type, subtype, address in self._objects:
            session.adopt(object_id, _meta.OBJECTS[obj_type], subtype, address)
        session.mark_built(epoch)
        return session


def _refusing(name, reason, func):
    def refuse(*args, **kwargs):
        raise SceneCallUnsupported(f'{name}: {reason}')

    refuse.__name__ = name
    refuse.__doc__ = f'Refused by the scene-call recorder: {reason}.'
    refuse.argtypes = getattr(func, 'argtypes', None)
    refuse.restype = getattr(func, 'restype', None)
    return refuse


def encode_view_packet(domains, epoch, sequence):
    """Encode a view packet of `dvz_panel_set_domain` records.

    `domains` is a list of `(panel_id, dim, min, max)`; the packet applies to a session built at
    `epoch` and needs a sequence higher than the last one the session saw.
    """
    info = _meta.CALLS['dvz_panel_set_domain']
    records = []
    for panel_id, dim, vmin, vmax in domains:
        w = _Writer()
        w.begin(info['id'])
        w.u64(panel_id)
        _scalar(w, info['params'][1][2], dim, 'dvz_panel_set_domain.dim')
        w.f64(vmin, 'dvz_panel_set_domain.min')
        w.f64(vmax, 'dvz_panel_set_domain.max')
        w.end()
        records.append((bytes(w.body), b'', []))
    return encode_packet(PACKET_VIEW, records, epoch, sequence)


def decode_view_packet(packet):
    """Return `[(panel_id, dim, min, max)]` from a view packet (framing and fixed slots only)."""
    if packet[:8] != MAGIC or struct.unpack_from('<H', packet, 14)[0] != PACKET_VIEW:
        raise SceneCallError('not a view packet')
    count = struct.unpack_from('<I', packet, 20)[0]
    pos = HEADER_SIZE
    out = []
    set_domain = _meta.CALLS['dvz_panel_set_domain']['id']
    for _ in range(count):
        call_id, _, body = struct.unpack_from('<III', packet, pos)
        if call_id != set_domain or body != 32:
            raise SceneCallError('unexpected record in a view packet')
        panel_id, dim, vmin, vmax = struct.unpack_from('<QQdd', packet, pos + RECORD_SIZE)
        out.append((panel_id, dim, vmin, vmax))
        pos += RECORD_SIZE + body
    return out


def encode_packet(kind, records, epoch, sequence):
    """Assemble a packet from `(body, arena, offset_slots)` records.

    Each record was written against its own arena from offset 0; `offset_slots` lists the body
    positions of its non-NULL arena offsets, which are shifted to the packet arena here.
    """
    w = _Writer()
    for body, arena, slots in records:
        base = len(w.arena)
        body = bytearray(body)
        for pos in slots:
            _U64.pack_into(body, pos, _U64.unpack_from(body, pos)[0] + base)
        w.arena += arena
        w.body += body
        w.record_count += 1
    return w.finish(kind, epoch, sequence)


# -------------------------------------------------------------------------------------------------
# Native session (test-only binding of the internal C API in src/scene/calls/calls.h)
# -------------------------------------------------------------------------------------------------


def _lib():
    from ._ctypes import dvz as lib

    if getattr(lib, '_scene_calls_bound', False):
        return lib
    vp, u64, u32 = ctypes.c_void_p, ctypes.c_uint64, ctypes.c_uint32
    sigs = {
        'dvz_scene_call_session': ([vp, vp], vp),
        'dvz_scene_call_session_apply': ([vp, vp, u64, vp, u64, vp], ctypes.c_int32),
        'dvz_scene_call_session_figure': ([vp, u32], vp),
        'dvz_scene_call_session_epoch': ([vp], u64),
        'dvz_scene_call_session_sequence': ([vp], u64),
        'dvz_scene_call_session_poll_view': (
            [vp, ctypes.POINTER(vp), ctypes.POINTER(u64), ctypes.POINTER(vp),
             ctypes.POINTER(u64)], ctypes.c_bool),
        'dvz_scene_call_session_error': ([vp], ctypes.c_char_p),
        'dvz_scene_call_session_diverged': ([vp], ctypes.c_bool),
        'dvz_scene_call_session_adopt': ([vp, u32, u32, u32, vp], ctypes.c_int32),
        'dvz_scene_call_session_mark_built': ([vp, u64], ctypes.c_int32),
        'dvz_scene_call_session_destroy': ([vp], None),
        'dvz_scene_call_session_object_count': ([vp], u32),
        'dvz_scene_call_session_object': ([vp, u32, ctypes.POINTER(u32)], vp),
        'dvz_scene_call_groups': ([], u64),
        'dvz_scene_call_engine_version': ([], u64),
        'dvz_scene_call_schema_digest': ([], ctypes.POINTER(ctypes.c_uint8)),
        'dvz_scene_call_reencode': (
            [vp, u64, vp, u64, ctypes.POINTER(vp), ctypes.POINTER(u64), ctypes.POINTER(vp),
             ctypes.POINTER(u64), ctypes.c_char_p, u32], ctypes.c_bool),
        'dvz_scene_call_buffer_free': ([vp], None),
    }
    for name, (argtypes, restype) in sigs.items():
        f = getattr(lib, name)
        f.argtypes = argtypes
        f.restype = restype
    lib._scene_calls_bound = True
    return lib


def _buf(data):
    data = bytes(data)
    return (ctypes.c_uint8 * max(1, len(data))).from_buffer_copy(data or b'\0'), len(data)


def native_schema_digest():
    lib = _lib()
    return bytes(lib.dvz_scene_call_schema_digest()[:32])


def native_groups():
    return int(_lib().dvz_scene_call_groups())


def engine_version():
    """Return the native Datoviz version as SessionInfo packs it (major << 32 | minor << 16 |
    patch)."""
    return int(_lib().dvz_scene_call_engine_version())


def reencode(packet, arena):
    """Decode a packet structurally in C and return its canonical re-encoding."""
    lib = _lib()
    p, psize = _buf(packet)
    a, asize = _buf(arena)
    out_p, out_ps, out_a, out_as = ctypes.c_void_p(), ctypes.c_uint64(), ctypes.c_void_p(), \
        ctypes.c_uint64()
    err = ctypes.create_string_buffer(256)
    ok = lib.dvz_scene_call_reencode(
        p, psize, a if asize else None, asize, ctypes.byref(out_p), ctypes.byref(out_ps),
        ctypes.byref(out_a), ctypes.byref(out_as), err, 256)
    if not ok:
        raise SceneCallError(err.value.decode())
    try:
        packet_out = ctypes.string_at(out_p.value, out_ps.value)
        arena_out = ctypes.string_at(out_a.value, out_as.value) if out_as.value else b''
    finally:
        lib.dvz_scene_call_buffer_free(out_p)
        lib.dvz_scene_call_buffer_free(out_a)
    return packet_out, arena_out


class NativeSession:
    """Test-only wrapper of a native scene-call session."""

    def __init__(self, scene):
        self._lib = _lib()
        self.scene = scene
        self._ptr = self._lib.dvz_scene_call_session(_address(scene), None)
        if not self._ptr:
            raise SceneCallError('session creation failed')

    def apply(self, packet, arena=b''):
        p, psize = _buf(packet)
        a, asize = _buf(arena)
        rc = self._lib.dvz_scene_call_session_apply(
            self._ptr, p, psize, a if asize else None, asize, None)
        if rc != 0:
            raise SceneCallError(self.error)

    def figure(self, object_id):
        return self._lib.dvz_scene_call_session_figure(self._ptr, object_id)

    def adopt(self, object_id, obj_type, subtype, address):
        if self._lib.dvz_scene_call_session_adopt(
                self._ptr, object_id, obj_type, subtype, address) != 0:
            raise SceneCallError(f'adopt failed for object {object_id}')

    def mark_built(self, epoch):
        if self._lib.dvz_scene_call_session_mark_built(self._ptr, epoch) != 0:
            raise SceneCallError('mark_built failed')

    def poll_view(self):
        p, ps, a, as_ = ctypes.c_void_p(), ctypes.c_uint64(), ctypes.c_void_p(), ctypes.c_uint64()
        if not self._lib.dvz_scene_call_session_poll_view(
                self._ptr, ctypes.byref(p), ctypes.byref(ps), ctypes.byref(a), ctypes.byref(as_)):
            return None
        return (ctypes.string_at(p.value, ps.value),
                ctypes.string_at(a.value, as_.value) if as_.value else b'')

    @property
    def epoch(self):
        return int(self._lib.dvz_scene_call_session_epoch(self._ptr))

    @property
    def sequence(self):
        return int(self._lib.dvz_scene_call_session_sequence(self._ptr))

    @property
    def error(self):
        return (self._lib.dvz_scene_call_session_error(self._ptr) or b'').decode()

    @property
    def diverged(self):
        return bool(self._lib.dvz_scene_call_session_diverged(self._ptr))

    def destroy(self):
        if self._ptr:
            self._lib.dvz_scene_call_session_destroy(self._ptr)
            self._ptr = None

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.destroy()
        return False
