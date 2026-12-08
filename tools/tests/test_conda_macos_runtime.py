"""Check environment-level Vulkan selection, explicit choices and restoration."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
SHELLS = [p for p in (shutil.which('bash'), shutil.which('zsh')) if p]
pytestmark = pytest.mark.skipif(sys.platform == 'win32' or not SHELLS, reason='POSIX macOS activation hooks')
REPORT = '''"$DVZ_TEST_PYTHON" -c 'import json,os;print(json.dumps({k:os.environ.get(k) for k in ["VK_DRIVER_FILES","VK_ICD_FILENAMES","VK_ADD_DRIVER_FILES"]}))' '''


def run(tmp_path, shell, body, overrides=None):
    prefixes = [tmp_path / 'first prefix', tmp_path / 'second prefix']
    for p in prefixes:
        d = p / 'share/vulkan/icd.d'
        d.mkdir(parents=True, exist_ok=True)
        (d / 'MoltenVK_icd.json').write_text('{}')
    env = {k:v for k,v in os.environ.items() if not k.startswith(('VK_', '_DVZ_CONDA_'))}
    env.update(CONDA_PREFIX=str(prefixes[0]), CONDA_SHLVL='1',
               DVZ_TEST_SECOND_PREFIX=str(prefixes[1]), DVZ_TEST_PYTHON=sys.executable,
               DVZ_TEST_ACTIVATE=str(ROOT / 'conda-recipe/activate_macos_runtime.sh'),
               DVZ_TEST_DEACTIVATE=str(ROOT / 'conda-recipe/deactivate_macos_runtime.sh'))
    env.update(overrides or {})
    result = subprocess.run([shell, '-c', 'set -eu\n' + body.replace('REPORT', REPORT)], env=env, text=True, capture_output=True)
    assert result.returncode == 0, result.stderr
    return [json.loads(line) for line in result.stdout.splitlines()], prefixes


@pytest.mark.parametrize('shell', SHELLS)
def test_default_selection_and_repeated_activation_restore_unset_value(tmp_path, shell):
    states, prefixes = run(tmp_path, shell, '. "$DVZ_TEST_ACTIVATE"\nREPORT\n. "$DVZ_TEST_ACTIVATE"\n. "$DVZ_TEST_DEACTIVATE"\nREPORT')
    assert states[0]['VK_DRIVER_FILES'] == str(prefixes[0] / 'share/vulkan/icd.d/MoltenVK_icd.json')
    assert states[1]['VK_DRIVER_FILES'] is None


@pytest.mark.parametrize('shell', SHELLS)
@pytest.mark.parametrize('variable', ['VK_DRIVER_FILES','VK_ICD_FILENAMES','VK_ADD_DRIVER_FILES'])
@pytest.mark.parametrize('value', ['', '/user chosen/driver.json'])
def test_explicit_user_choices_are_preserved(tmp_path, shell, variable, value):
    states, _ = run(tmp_path, shell, 'REPORT\n. "$DVZ_TEST_ACTIVATE"\nREPORT\n. "$DVZ_TEST_DEACTIVATE"\nREPORT', {variable:value})
    assert states[0] == states[1] == states[2]


@pytest.mark.parametrize('shell', SHELLS)
def test_nested_environment_restores_its_parent_then_original_environment(tmp_path, shell):
    states, prefixes = run(tmp_path, shell, '''
first_prefix=$CONDA_PREFIX
. "$DVZ_TEST_ACTIVATE"
CONDA_PREFIX=$DVZ_TEST_SECOND_PREFIX
CONDA_SHLVL=2
. "$DVZ_TEST_ACTIVATE"
REPORT
. "$DVZ_TEST_DEACTIVATE"
REPORT
CONDA_PREFIX=$first_prefix
CONDA_SHLVL=1
. "$DVZ_TEST_DEACTIVATE"
REPORT
''')
    assert states[0]['VK_DRIVER_FILES'] == str(prefixes[1] / 'share/vulkan/icd.d/MoltenVK_icd.json')
    assert states[1]['VK_DRIVER_FILES'] == str(prefixes[0] / 'share/vulkan/icd.d/MoltenVK_icd.json')
    assert states[2]['VK_DRIVER_FILES'] is None


@pytest.mark.parametrize('shell', SHELLS)
def test_user_change_while_active_survives_deactivation(tmp_path, shell):
    states, _ = run(tmp_path, shell, '. "$DVZ_TEST_ACTIVATE"\nexport VK_DRIVER_FILES="/new choice/driver.json"\n. "$DVZ_TEST_DEACTIVATE"\nREPORT')
    assert states[0]['VK_DRIVER_FILES'] == '/new choice/driver.json'
