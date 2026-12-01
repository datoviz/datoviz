"""Command-line helpers for installed Datoviz packages."""

from __future__ import annotations

import sys
from pathlib import Path

_PKG = Path(__file__).resolve().parent



def _installation_paths() -> tuple[Path, Path, Path, Path]:
    """Find the native install without importing bindings or loading a GPU runtime."""
    wheel_cmake = _PKG / "lib" / "cmake" / "datoviz"
    if not (wheel_cmake / "datovizConfig.cmake").is_file():
        prefix = Path(sys.prefix)
        if sys.platform == "win32":
            prefix /= "Library"
        cmake = prefix / "lib" / "cmake" / "datoviz"
        if (cmake / "datovizConfig.cmake").is_file() and (prefix / "include" / "datoviz.h").is_file():
            return prefix, prefix / "include", prefix / "lib", cmake
    return _PKG, _PKG / "include", _PKG, wheel_cmake


def _usage() -> str:
    return "Usage: datoviz-config [--cflags] [--libs] [--cmake-dir] [--prefix]"


def main() -> int:
    """Emit compiler and linker flags for the installed Datoviz package."""
    args = set(sys.argv[1:])
    if not args or "--help" in args:
        print(_usage())
        return 0

    unknown = args - {"--cflags", "--libs", "--cmake-dir", "--prefix"}
    if unknown:
        print(f"datoviz-config: unknown option: {sorted(unknown)[0]}", file=sys.stderr)
        print(_usage(), file=sys.stderr)
        return 2

    prefix, include_dir, library_dir, cmake_dir = _installation_paths()
    if "--prefix" in args:
        print(prefix)
    if "--cflags" in args:
        print(f"-I{include_dir}")
    if "--libs" in args:
        rpath = ""
        if sys.platform.startswith("linux"):
            rpath = f" -Wl,-rpath,{library_dir}"
        elif sys.platform == "darwin":
            rpath = f" -Wl,-rpath,{library_dir}"
        print(f"-L{library_dir} -ldatoviz{rpath}")
    if "--cmake-dir" in args:
        print(cmake_dir)

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
