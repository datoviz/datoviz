"""Exercise the ordinary Python sdist independently of native release inputs."""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tarfile
import zipfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]


def test_extracted_sdist_builds_ordinary_wheel(tmp_path):
    source = tmp_path / "source"
    source.mkdir()
    for name in ("pyproject.toml", "MANIFEST.in", "README.md", "LICENSE"):
        shutil.copy2(ROOT / name, source / name)
    ignore = shutil.ignore_patterns("__pycache__", "*.pyc", "*.so", "*.dylib", "*.dll")
    shutil.copytree(ROOT / "datoviz", source / "datoviz", ignore=ignore)
    shutil.copytree(
        ROOT / "tools/datoviz_build_backend",
        source / "tools/datoviz_build_backend",
        ignore=ignore,
    )
    # A stale local runtime must not leak into an ordinary source distribution.
    (source / "datoviz/stale.so").write_bytes(b"not a native release")
    env = os.environ.copy()
    env.pop("PYTHONHOME", None)
    env["PYTHONPATH"] = str(source / "tools")
    subprocess.run(
        [sys.executable, "-c", "from datoviz_build_backend.backend import build_sdist; build_sdist('dist')"],
        cwd=source, env=env, check=True, capture_output=True, text=True,
    )
    archive = next((source / "dist").glob("*.tar.gz"))
    extracted = tmp_path / "extracted"
    with tarfile.open(archive) as tar:
        names = tar.getnames()
        prefix = names[0].split("/")[0]
        assert f"{prefix}/tools/datoviz_build_backend/backend.py" in names
        assert not any(name.endswith((".so", ".dylib", ".dll")) for name in names)
        assert f"{prefix}/CMakeLists.txt" not in names
        tar.extractall(extracted, filter="data")
    project = extracted / prefix
    # Invoke the declared PEP 517 backend from the extracted archive only.
    env["PYTHONPATH"] = str(project / "tools")
    subprocess.run(
        [sys.executable, "-c",
         "from datoviz_build_backend.backend import get_requires_for_build_wheel, build_wheel; "
         "get_requires_for_build_wheel(); build_wheel('wheels')"],
        cwd=project, env=env, check=True, capture_output=True, text=True,
    )
    wheel = next((project / "wheels").glob("*-py3-none-any.whl"))
    with zipfile.ZipFile(wheel) as zipped:
        assert "datoviz/__init__.py" in zipped.namelist()
        assert not any(name.endswith((".so", ".dylib", ".dll")) for name in zipped.namelist())
    assert not (project / "build/CMakeCache.txt").exists()
