"""Release builders must consume the identified archive and reject altered inputs."""

import importlib.util
import io
import json
import tarfile
from pathlib import Path

import pytest
import yaml


ROOT = Path(__file__).resolve().parents[2]
SPEC = importlib.util.spec_from_file_location(
    "stage_source", ROOT / "tools/release_wheels/stage_source.py"
)
stage = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(stage)
COMMIT = "a" * 40


def make_bundle(tmp_path, *, extra=None, version="0.4.0rc3"):
    archive = tmp_path / "datoviz-0.4.0rc3-source.tar.gz"
    files = {
        "pyproject.toml": f'[project]\nversion = "{version}"\n'.encode(),
        "CMakeLists.txt": b"cmake_minimum_required(VERSION 3.20)\n",
        "datoviz/_ctypes.py": b"# generated\n",
        "datoviz/_array_facade.py": b"# generated facade\n",
        "external/glfw/CMakeLists.txt": b"# glfw\n",
        "external/msdf-atlas-gen/msdfgen/CMakeLists.txt": b"# nested dependency\n",
        "tools/run.sh": b"#!/bin/sh\nexit 0\n",
    }
    with tarfile.open(archive, "w:gz") as tar:
        for name, data in files.items():
            info = tarfile.TarInfo("datoviz-0.4.0rc3/" + name)
            info.size = len(data)
            info.mode = 0o755 if name.endswith(".sh") else 0o644
            tar.addfile(info, io.BytesIO(data))
        if extra is not None:
            tar.addfile(extra, io.BytesIO(b""))
    manifest = tmp_path / "source.json"
    manifest.write_text(json.dumps(stage.source_record(archive, COMMIT, "0.4.0rc3")))
    return archive, manifest


def test_stages_source_without_git_and_preserves_inputs(tmp_path):
    _, manifest = make_bundle(tmp_path)
    dest = tmp_path / "source"
    record = stage.stage_source(manifest, dest, COMMIT)
    assert (dest / "datoviz/_ctypes.py").read_bytes() == b"# generated\n"
    assert (dest / "external/msdf-atlas-gen/msdfgen/CMakeLists.txt").is_file()
    assert (dest / "tools/run.sh").stat().st_mode & 0o111
    assert not (dest / ".git").exists()
    assert json.loads((dest / "build/release-source.json").read_text()) == record


@pytest.mark.parametrize("field,value", [("commit", "b" * 40), ("sha512", "0" * 128), ("bytes", 0)])
def test_rejects_identity_mismatch_before_extraction(tmp_path, field, value):
    _, manifest = make_bundle(tmp_path)
    data = json.loads(manifest.read_text())
    data[field] = value
    manifest.write_text(json.dumps(data))
    with pytest.raises(ValueError, match="mismatch"):
        stage.stage_source(manifest, tmp_path / "source", COMMIT)
    assert not (tmp_path / "source").exists()


def test_rejects_changed_archive_or_manifest_archive_paths(tmp_path):
    archive, manifest = make_bundle(tmp_path)
    archive.write_bytes(archive.read_bytes() + b"changed")
    with pytest.raises(ValueError, match="mismatch"):
        stage.stage_source(manifest, tmp_path / "source", COMMIT)
    data = json.loads(manifest.read_text())
    for name in ("../source.tar.gz", "C:source.tar.gz", "..\\source.tar.gz"):
        data["archive"] = name
        manifest.write_text(json.dumps(data))
        with pytest.raises(ValueError, match="basename"):
            stage.stage_source(manifest, tmp_path / "source", COMMIT)


@pytest.mark.parametrize("name", ["../escape", "/absolute", "datoviz-0.4.0rc3/../escape", "datoviz-0.4.0rc3/C:/escape", "datoviz-0.4.0rc3/.git/config", "datoviz-0.4.0rc3/pyproject.toml"])
def test_rejects_unsafe_or_duplicate_members(tmp_path, name):
    _, manifest = make_bundle(tmp_path, extra=tarfile.TarInfo(name))
    with pytest.raises(ValueError):
        stage.stage_source(manifest, tmp_path / "source", COMMIT)
    assert not (tmp_path / "source").exists()


def test_rejects_links(tmp_path):
    link = tarfile.TarInfo("datoviz-0.4.0rc3/link")
    link.type = tarfile.SYMTYPE
    link.linkname = "../../outside"
    _, manifest = make_bundle(tmp_path, extra=link)
    with pytest.raises(ValueError):
        stage.stage_source(manifest, tmp_path / "source", COMMIT)


def test_rejects_wrong_version_and_existing_destination(tmp_path):
    _, manifest = make_bundle(tmp_path, version="0.4.0rc2")
    with pytest.raises(ValueError, match="version"):
        stage.stage_source(manifest, tmp_path / "source", COMMIT)
    dest = tmp_path / "source"
    dest.mkdir()
    (dest / "keep").write_text("existing")
    with pytest.raises(ValueError, match="already exist"):
        stage.stage_source(manifest, dest, COMMIT)
    assert (dest / "keep").read_text() == "existing"


def test_all_wheel_builders_use_shared_source():
    jobs = yaml.safe_load((ROOT / ".github/workflows/wheels.yml").read_text())["jobs"]
    assert "source-bundle" in jobs
    for platform in ("linux", "macos", "windows"):
        job = jobs[platform]
        assert "source-bundle" in job["needs"]
        assert job["defaults"]["run"]["working-directory"] == "release-source"
        runs = [step for step in job["steps"] if "run" in step]
        assert "stage_source.py" in runs[0]["run"]
        assert runs[0]["working-directory"] == "."
        assert not any("git submodule" in step["run"] for step in runs)
        uploads = [step["with"] for step in job["steps"] if step.get("uses", "").startswith("actions/upload-artifact@")]
        assert any(upload["path"] == "release-source/wheelhouse/*.whl" for upload in uploads)
        assert any(upload["path"] == "release-source/build/release-source.json" for upload in uploads)
