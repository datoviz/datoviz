"""Enumerate native modules inside the installed-wheel probe process."""
from __future__ import annotations

import ctypes
import hashlib
import os
import sys
from pathlib import Path


def python_runtime_modules() -> dict:
    """Snapshot VCRuntime files supplied by Python before importing wheel code."""
    if sys.platform != 'win32':
        return {}
    base = Path(sys.base_prefix).resolve()
    modules = []
    loaded = {Path(p).resolve() for p in loaded_modules()}
    for directory in (base, base / 'DLLs'):
        for name in ('vcruntime140.dll', 'vcruntime140_1.dll'):
            path = (directory / name).resolve()
            if path.is_file() and path.parent in (base, base / 'DLLs'):
                modules.append({'path': str(path), 'sha256': hashlib.sha256(path.read_bytes()).hexdigest(),
                                'preloaded': path in loaded})
    return {'base_prefix': str(base), 'modules': modules}


def loaded_modules() -> list[str]:
    """Return actual loader paths rather than inferred search results."""
    if sys.platform.startswith('linux'):
        paths = {line.split(None, 5)[-1].strip().removesuffix(' (deleted)')
                 for line in Path('/proc/self/maps').read_text().splitlines()
                 if '/' in line and 'x' in line.split()[1]}
        return sorted(p for p in paths if Path(p).is_file())
    if sys.platform == 'darwin':
        dyld = ctypes.CDLL(None)
        dyld._dyld_image_count.restype = ctypes.c_uint32
        dyld._dyld_get_image_name.argtypes = [ctypes.c_uint32]
        dyld._dyld_get_image_name.restype = ctypes.c_char_p
        return sorted({os.fsdecode(dyld._dyld_get_image_name(i)) for i in range(dyld._dyld_image_count())})
    if os.name == 'nt':
        from ctypes import wintypes
        psapi = ctypes.WinDLL('psapi', use_last_error=True)
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.GetCurrentProcess.restype = wintypes.HANDLE
        process = kernel.GetCurrentProcess()
        modules = (wintypes.HMODULE * 4096)()
        needed = wintypes.DWORD()
        psapi.EnumProcessModules.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.HMODULE), wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)]
        psapi.GetModuleFileNameExW.argtypes = [wintypes.HANDLE, wintypes.HMODULE, wintypes.LPWSTR, wintypes.DWORD]
        if not psapi.EnumProcessModules(process, modules, ctypes.sizeof(modules), ctypes.byref(needed)):
            raise ctypes.WinError(ctypes.get_last_error())
        if needed.value > ctypes.sizeof(modules):
            raise RuntimeError('loaded module inventory exceeds allocated capacity')
        paths = []
        for module in modules[:needed.value // ctypes.sizeof(wintypes.HMODULE)]:
            path = ctypes.create_unicode_buffer(32768)
            if not psapi.GetModuleFileNameExW(process, module, path, len(path)):
                raise ctypes.WinError(ctypes.get_last_error())
            paths.append(path.value)
        return sorted(set(paths))
    raise RuntimeError('unsupported loader inventory platform')
