"""Guard base-package scope and the separation of source and recipe identities."""

import hashlib
import json
import sys
from pathlib import Path
from types import SimpleNamespace

import pytest
import yaml


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import validate_base_conda as check


def test_windows_build_path_is_bounded_before_compiler_activation(monkeypatch):
    monkeypatch.setattr(check, "os", SimpleNamespace(name="nt", pathsep=";"))
    monkeypatch.setattr(check.sys, "executable", "C:/builder/python.exe")
    monkeypatch.setattr(check.shutil, "which", lambda tool, path: f"C:/tools/{tool}.exe")
    original = {"Path": "unused;" * 2000, "SYSTEMROOT": "C:/Windows",
                "__VSCMD_PREINIT_PATH": "unused;" * 2000, "LIB": "compiler libraries"}
    env = check.build_environment(original)
    assert len(env["Path"]) < 1000
    assert "C:/builder/Library/bin" in env["Path"] and "C:/tools" in env["Path"]
    assert "C:/Windows/System32" in env["Path"]
    assert "__VSCMD_PREINIT_PATH" not in env and env["LIB"] == original["LIB"]
    assert original["Path"] == "unused;" * 2000


def source_fixture(tmp_path):
    archive = tmp_path / "source.tar.gz"
    archive.write_bytes(b"identified source input")
    record = {"commit": "a" * 40, "version": "0.4.0rc3", "archive": archive.name,
              "sha512": hashlib.sha512(archive.read_bytes()).hexdigest()}
    manifest = tmp_path / "source.json"
    manifest.write_text(json.dumps(record))
    source = tmp_path / "source"
    (source / "build").mkdir(parents=True)
    (source / "build/release-source.json").write_text(json.dumps(record))
    work = tmp_path / "work"
    work.mkdir()
    return manifest, source, work


def test_effective_recipe_keeps_base_outputs_and_records_override(tmp_path):
    manifest, source, work = source_fixture(tmp_path)
    result = check.prepare_recipe(manifest, source, work)
    text = (work / "recipe/meta.yaml").read_text()
    assert "  - name: datoviz-qtbridge" not in text
    assert "  - name: libdatoviz" in text and "  - name: datoviz\n" in text
    assert "about:" in text and "recipe-maintainers:" in text
    assert result["source"]["commit"] == "a" * 40
    assert result["validator_commit"] != result["source"]["commit"]
    bat = work / "recipe/bld_libdatoviz.bat"
    assert "-DDVZ_SHADERC_RUNTIME_LIBRARY=shaderc.dll" in bat.read_text()
    assert result["recipe_sha256"][bat.name] == hashlib.sha256(bat.read_bytes()).hexdigest()


def test_rejects_mismatched_receipt_and_modified_archive(tmp_path):
    manifest, source, work = source_fixture(tmp_path)
    (source / "build/release-source.json").write_text("{}")
    with pytest.raises(ValueError, match="receipt"):
        check.prepare_recipe(manifest, source, work)
    (source / "build/release-source.json").write_text(manifest.read_text())
    (tmp_path / "source.tar.gz").write_bytes(b"changed")
    with pytest.raises(ValueError, match="checksum"):
        check.prepare_recipe(manifest, source, work)
    assert not (work / "recipe").exists()


def test_clean_environment_removes_development_overrides(tmp_path, monkeypatch):
    for key in ("VULKAN_SDK", "VK_DRIVER_FILES", "PYTHONPATH", "DYLD_LIBRARY_PATH", "DATOVIZ_LIBRARY"):
        monkeypatch.setenv(key, "development override")
    env = check.clean_environment(tmp_path)
    assert not any(key in env for key in ("VULKAN_SDK", "VK_DRIVER_FILES", "PYTHONPATH", "DYLD_LIBRARY_PATH", "DATOVIZ_LIBRARY"))
    assert env["PYTHONNOUSERSITE"] == "1"
    assert env["PATH"].startswith(str(tmp_path))
    monkeypatch.setattr(check.sys, "platform", "darwin")
    with pytest.raises(RuntimeError, match="MoltenVK"):
        check.clean_environment(tmp_path)
    icd = tmp_path / "share/vulkan/icd.d/MoltenVK_icd.json"
    icd.parent.mkdir(parents=True)
    icd.write_text("{}")
    assert check.clean_environment(tmp_path)["VK_DRIVER_FILES"] == str(icd)


def test_prefix_without_conda_metadata_is_not_a_pass(tmp_path):
    with pytest.raises(RuntimeError, match="Qt-free"):
        check.validate_prefix(tmp_path, tmp_path / "validation", "0.4.0rc3")


def test_hosted_validation_is_manual_and_uses_same_source_for_all_jobs():
    # BaseLoader preserves the GitHub Actions 'on' key rather than treating it as YAML 1.1 true.
    workflow = yaml.load((ROOT / ".github/workflows/package-validation.yml").read_text(), Loader=yaml.BaseLoader)
    assert set(workflow["on"]) == {"workflow_dispatch"}
    checks = workflow["on"]["workflow_dispatch"]["inputs"]["checks"]
    assert checks["default"] == "all"
    assert checks["options"] == ["all", "windows-vcpkg"]
    assert workflow["jobs"]["base-conda"]["if"] == "inputs.checks != 'windows-vcpkg'"
    assert workflow["permissions"] == {"contents": "read", "actions": "read"}
    for job in workflow["jobs"].values():
        steps = job["steps"]
        downloads = [step for step in steps if step.get("uses", "").startswith("actions/download-artifact@")]
        assert len(downloads) == 1
        assert downloads[0]["with"]["name"] == "release-source"
        assert downloads[0]["with"]["run-id"] == "${{ inputs.wheel_run_id }}"
        assert any("stage_source.py" in step.get("run", "") for step in steps)
        assert all("anaconda upload" not in step.get("run", "") for step in steps)
    vcpkg = workflow["jobs"]["windows-vcpkg"]
    assert vcpkg["env"]["VCPKG_BINARY_SOURCES"] == "clear"
    assert vcpkg["env"]["VCPKG_FORCE_SYSTEM_BINARIES"] == "1"
    assert "DATOVIZ_VCPKG_SOURCE_PATH" in vcpkg["env"]["VCPKG_KEEP_ENV_VARS"]
    assert "PKG_CONFIG" in vcpkg["env"]["VCPKG_KEEP_ENV_VARS"].split(";")
    pkgconf = next(step for step in vcpkg["steps"] if step.get("id") == "pkgconf")
    assert pkgconf["uses"] == "msys2/setup-msys2@v2"
    assert pkgconf["with"] == {"msystem": "UCRT64", "update": "true", "install": "mingw-w64-ucrt-x86_64-pkgconf"}
    build_step = next(step for step in vcpkg["steps"] if step.get("name") == "Build the overlay and installed consumer")
    assert build_step["env"]["PKG_CONFIG"] == "${{ steps.pkgconf.outputs.msys2-location }}/ucrt64/bin/pkg-config.exe"
    # MSVC setup overwrites VCPKG_ROOT with Visual Studio's bundled directory.
    assert vcpkg["env"]["DVZ_VALIDATION_VCPKG_ROOT"] == "C:/dvz-vcpkg"
    build = next(step["run"] for step in vcpkg["steps"] if step.get("name") == "Build the overlay and installed consumer")
    assert "-m pip install cmake==3.31.10" in build
    assert "$env:VIRTUAL_ENV/Scripts;$env:PATH" in build
    assert "Unexpected vcpkg CMake version" in build
    upload = next(step for step in vcpkg["steps"] if step.get("uses", "").startswith("actions/upload-artifact@"))
    # upload-artifact cannot combine a D: checkout root with files on C:.
    from pathlib import PureWindowsPath
    assert "validation/vcpkg-logs/**/*.log" in upload["with"]["path"]
    assert all(not PureWindowsPath(path.strip()).is_absolute() for path in upload["with"]["path"].splitlines())
    stage = next(step for step in vcpkg["steps"] if step.get("name") == "Stage dependency logs inside the checkout")
    assert stage["if"] == "always()"
    assert "Copy-Item -LiteralPath" in stage["run"]
    assert "Get-Content $_.FullName -Tail 160" in build
    assert "-S tools/release_wheels/shaderc_consumer" in build
    assert "./validation/shaderc-consumer/datoviz_shaderc_consumer.exe" in build
    assert build.index("$env:VCPKG_ROOT = $env:DVZ_VALIDATION_VCPKG_ROOT") < build.index("git clone")
    # The registry baseline bootstraps a vcpkg release that rejects --classic.
    install = next(line for line in build.splitlines() if 'vcpkg.exe" install' in line)
    assert "--classic" not in install
    # An empty child of the repository still inherits its manifest through parent discovery.
    classic = next(line for line in build.splitlines() if "$classic =" in line)
    assert "Join-Path $env:RUNNER_TEMP" in classic
    assert "validation/vcpkg-classic" not in classic
    assert build.index("Push-Location $classic.FullName") < build.index(install)
    assert build.index(install) < build.index("Pop-Location")
    assert '"--overlay-ports=$overlay"' in install and '"--x-install-root=$installed"' in install


def test_windows_vcpkg_scene_has_a_required_shader_compiler():
    port = ROOT / "vcpkg-overlay/ports/datoviz"
    manifest = json.loads((port / "vcpkg.json").read_text())
    assert {"name": "shaderc", "platform": "windows"} in manifest["dependencies"]
    cmake = (port / "portfile.cmake").read_text()
    assert "if(VCPKG_TARGET_IS_WINDOWS)" in cmake
    assert "list(APPEND DATOVIZ_SHADERC_OPTIONS -DDVZ_ENABLE_SHADERC=ON)" in cmake
    assert "${DATOVIZ_SHADERC_OPTIONS}" in cmake
