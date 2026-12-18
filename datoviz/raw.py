"""Explicit public module for the raw Datoviz ctypes API."""

from typing import Any

try:
    from ._ctypes import *  # noqa: F403
except ModuleNotFoundError as exc:
    package = __package__ or 'datoviz'
    if exc.name != f'{package}._ctypes':
        raise
    raise RuntimeError(
        'Datoviz raw ctypes bindings have not been generated. Run `just ctypes` from the '
        'repository root, or install a package that includes datoviz/_ctypes.py.'
    ) from exc


def __getattr__(name: str) -> Any:
    """Explain why a declared function is absent from the loaded library."""
    if name.startswith('dvz_'):
        from . import _ctypes

        unsupported = getattr(_ctypes, '_UNSUPPORTED_FUNCTIONS', {})
        if name in unsupported:
            raise AttributeError(f'{name} is unavailable: {unsupported[name]}')
        if name in getattr(_ctypes, '_MISSING_FUNCTIONS', ()):
            raise AttributeError(
                f'{name} is unavailable: the loaded Datoviz library does not export it'
            )
    raise AttributeError(f'module {__name__!r} has no attribute {name!r}')
