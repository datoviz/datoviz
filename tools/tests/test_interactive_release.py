"""Interactive release batches must preserve artifact identity and explicit human approval."""

import argparse
import ctypes
import json
import shutil
import struct
import venv
import zipfile
from pathlib import Path

import pytest

from tools.release_wheels import conformance, operators
from tools.release_wheels import interactive as batch

ROOT = Path(__file__).resolve().parents[2]


def gpu_selection():
    """Return a non-identifying adapter selection for contract checks."""
    return {
        'icd_manifest': 'driver.json',
        'icd_sha256': 'a' * 64,
        'vendor_id': 0x10DE,
        'device_id': 0x1234,
        'name': 'Test adapter',
    }


def test_app_adapter_query_reads_real_vulkan_abi_prefix():
    """Read loader callbacks with the Vulkan calling convention and stable ABI prefix."""
    call = getattr(ctypes, 'WINFUNCTYPE', ctypes.CFUNCTYPE)

    @call(
        ctypes.c_int32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_void_p),
    )
    def enumerate_devices(instance, count, devices):
        assert instance == 12
        count[0] = 1
        if devices:
            devices[0] = 34
        return 0

    @call(None, ctypes.c_void_p, ctypes.c_void_p)
    def properties(device, output):
        assert device == 34
        value = struct.pack('=5I', 1, 2, 0x10DE, 0x1234, 2) + b'Test adapter\0'
        ctypes.memmove(output, value, len(value))

    @call(ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p)
    def get_proc(instance, name):
        func = {
            b'vkEnumeratePhysicalDevices': enumerate_devices,
            b'vkGetPhysicalDeviceProperties': properties,
        }[name]
        return ctypes.cast(func, ctypes.c_void_p).value

    actual = batch.adapter_info(12, argparse.Namespace(vkGetInstanceProcAddr=get_proc))
    batch.check_adapter(gpu_selection(), actual)
    assert actual['driver_version'] == 2
    with pytest.raises(ValueError, match='no Vulkan instance'):
        batch.adapter_info(None)


@pytest.mark.parametrize('count,result', [(0, 0), (2, 0), (1, -3)])
def test_app_adapter_query_rejects_missing_ambiguous_or_failed_enumeration(count, result):
    """Fail closed when the app cannot prove one physical adapter."""
    call = getattr(ctypes, 'WINFUNCTYPE', ctypes.CFUNCTYPE)

    @call(
        ctypes.c_int32,
        ctypes.c_void_p,
        ctypes.POINTER(ctypes.c_uint32),
        ctypes.POINTER(ctypes.c_void_p),
    )
    def enumerate_devices(instance, output, devices):
        output[0] = count
        return result

    @call(ctypes.c_void_p, ctypes.c_void_p, ctypes.c_char_p)
    def get_proc(instance, name):
        return ctypes.cast(enumerate_devices, ctypes.c_void_p).value

    with pytest.raises(ValueError, match='exactly one'):
        batch.adapter_info(12, argparse.Namespace(vkGetInstanceProcAddr=get_proc))


def test_gpu_receipts_reject_missing_wrong_and_multiple_adapters():
    """Require observed identity rather than accepting a requested selector."""
    selection = gpu_selection()
    actual = {k: selection[k] for k in ['name', 'vendor_id', 'device_id']}
    actual['physical_device_count'] = 1
    log = json.dumps({'selected_app_gpu': actual})
    assert batch.gpu_receipts(log, selection) == [actual]
    for changed in [{}, dict(actual, device_id=0), dict(actual, physical_device_count=2)]:
        with pytest.raises(ValueError):
            batch.gpu_receipts(json.dumps({'selected_app_gpu': changed}), selection)
    with pytest.raises(ValueError, match='did not record'):
        batch.gpu_receipts('worker completed without adapter evidence', selection)


def test_gpu_environment_rejects_driver_drift_before_loading(monkeypatch, tmp_path):
    """Detect driver-manifest changes before creating a Vulkan instance."""
    driver = tmp_path / 'driver.json'
    driver.write_text('{}')
    selection = dict(gpu_selection(), icd_manifest=str(driver), icd_sha256=batch.digest(driver))
    monkeypatch.setattr(batch.sys, 'platform', 'win32')
    monkeypatch.setenv('VK_DRIVER_FILES', '')
    monkeypatch.setenv('VK_ICD_FILENAMES', '')
    batch.selected_gpu_environment(selection)
    assert batch.os.environ['VK_DRIVER_FILES'] == str(driver)
    assert batch.os.environ['VK_ICD_FILENAMES'] == str(driver)
    driver.write_text('changed')
    with pytest.raises(ValueError, match='manifest changed'):
        batch.selected_gpu_environment(selection)


@pytest.mark.parametrize('fault', [None, 'feedback', 'session', 'receipt', 'claimed-adapter'])
def test_gpu_approval_requires_matching_feedback_and_every_scene_receipt(prepared, fault):
    """Bind human feedback to a matching observed adapter for all seven scenes."""
    root, evidence_dir = prepared
    assert run(root) == 0
    observations(root)
    selection = gpu_selection()
    manifest = batch.read(root / 'batch.json')
    manifest['gpu_selection'] = selection
    batch.write(root / 'batch.json', manifest)
    feedback = batch.read(root / 'observations.json')
    feedback['batch_identity']['gpu_selection'] = selection
    if fault == 'feedback':
        feedback['batch_identity']['gpu_selection'] = dict(selection, device_id=0)
    batch.write(root / 'observations.json', feedback)
    session = batch.read(root / 'session.json')
    session['gpu_selection'] = dict(selection, device_id=0) if fault == 'session' else selection
    actual = {k: selection[k] for k in ['name', 'vendor_id', 'device_id']}
    actual['physical_device_count'] = 1
    for row in session['attempts']:
        log = root / row['log']
        log.write_text(json.dumps({'selected_app_gpu': actual}) + '\n')
        row['actual_app_gpus'] = [actual]
        row['log_sha256'] = batch.digest(log)
    last = session['attempts'][-1]
    if fault == 'receipt':
        (root / last['log']).write_text('completed without a GPU receipt\n')
        last['log_sha256'] = batch.digest(root / last['log'])
    if fault == 'claimed-adapter':
        last['actual_app_gpus'] = [dict(actual, device_id=0)]
    batch.write(root / 'session.json', session)
    if fault is None:
        assert approve(root, evidence_dir) == 0
    else:
        with pytest.raises(ValueError):
            approve(root, evidence_dir)
        assert batch.read(evidence_dir / 'evidence.json')['manual']['state'] == 'pending'


@pytest.fixture
def prepared(tmp_path):
    """Create a wheel and pinned source fixture with forbidden source imports."""
    root = tmp_path / 'batch with spaces'
    root.mkdir()
    venv.EnvBuilder(with_pip=False).create(root / 'venv')
    site = next((root / 'venv').glob('**/site-packages'))
    files = {
        'datoviz/__init__.py': b"MARKER = 'installed-wheel'\n",
        'datoviz/_ctypes.py': b'# ctypes\n',
        'datoviz/_array_facade.py': b'# facade\n',
    }
    (root / 'wheel').mkdir()
    wheel = root / 'wheel/datoviz-0.4.0rc3-py3-none-any.whl'
    with zipfile.ZipFile(wheel, 'w') as archive:
        for name, data in files.items():
            archive.writestr(name, data)
            target = site / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
    source = root / 'source'
    for name in ['_ctypes.py', '_array_facade.py']:
        target = source / 'datoviz' / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(files['datoviz/' + name])
    (source / 'datoviz/__init__.py').write_text("raise RuntimeError('source import forbidden')\n")
    gallery = source / 'examples/python/gallery'
    (gallery / 'features').mkdir(parents=True)
    (gallery / 'common.py').write_text('def _view(*args): return None\n')
    for module, _, _ in batch.SCENES.values():
        (gallery / 'features' / (module + '.py')).write_text(
            "import datoviz\nassert datoviz.MARKER == 'installed-wheel'\nprint(datoviz.__file__)\n"
        )
    tool = source / 'tools/release_wheels/conformance.py'
    tool.parent.mkdir(parents=True)
    shutil.copyfile(ROOT / 'tools/release_wheels/conformance.py', tool)
    evidence_dir = tmp_path / 'physical'
    evidence_dir.mkdir()
    manual = {
        'state': 'pending',
        'approved_by': '',
        'approved_at_utc': '',
        'scenarios': [
            {'id': i, 'status': 'pending', 'observation': ''} for i in conformance.MANUAL_SCENARIOS
        ],
    }
    evidence = {
        'version': '0.4.0rc3',
        'campaign': {'artifact_commit': 'a' * 40},
        'machine_id': 'physical-test',
        'mode': 'physical',
        'status': 'pass',
        'failures': [],
        'manual': manual,
        'artifact_checksums': {'wheel': {'name': wheel.name, 'sha256': batch.digest(wheel)}},
    }
    batch.write(evidence_dir / 'evidence.json', evidence)
    batch.write(evidence_dir / 'manual-observations.json', manual)
    shutil.copyfile(ROOT / 'tools/release_wheels/interactive.py', root / 'interactive.py')
    manifest = {
        'source': {'commit': 'a' * 40, 'version': '0.4.0rc3'},
        'wheel': evidence['artifact_checksums']['wheel'],
        'evidence': batch.binding(evidence),
        'evidence_dir': str(evidence_dir),
        'runner_sha256': batch.digest(root / 'interactive.py'),
        'demo_sha256': {
            str(p.relative_to(source)): batch.digest(p) for p in gallery.rglob('*.py')
        },
    }
    batch.write(root / 'batch.json', manifest)
    manual['batch_identity'] = {
        'source_commit': 'a' * 40,
        'wheel_sha256': batch.digest(wheel),
        'machine_id': 'physical-test',
    }
    batch.write(root / 'observations.json', manual)
    return root, evidence_dir


def run(root, *, preflight=False):
    """Run the isolated fixture batch."""
    return batch.run_batch(argparse.Namespace(batch=root, scene=None, preflight=preflight))


def approve(root, evidence_dir):
    """Record the fixture owner decision."""
    return batch.record(
        argparse.Namespace(
            batch=root, evidence_dir=evidence_dir, observations=None, approved_by='test observer'
        )
    )


def observations(root):
    """Supply explicit observations for the fixture only."""
    value = batch.read(root / 'observations.json')
    for item in value['scenarios']:
        item.update(status='pass', observation='Observed in the fixture desktop session')
    batch.write(root / 'observations.json', value)


def test_isolated_preflight_uses_installed_wheel_and_never_approves(prepared):
    """Isolated preflight uses installed wheel and never approves."""
    root, evidence_dir = prepared
    before = (evidence_dir / 'evidence.json').read_bytes()
    assert run(root, preflight=True) == 0
    assert not (root / 'session.json').exists()
    assert len(batch.read(root / 'preflight.json')['attempts']) == 7
    assert (evidence_dir / 'evidence.json').read_bytes() == before
    observations(root)
    with pytest.raises(FileNotFoundError):
        approve(root, evidence_dir)


def test_explicit_feedback_reaches_existing_conformance_gate(prepared):
    """Explicit feedback reaches existing conformance gate."""
    root, evidence_dir = prepared
    assert run(root) == 0
    assert batch.read(evidence_dir / 'evidence.json')['manual']['state'] == 'pending'
    observations(root)
    assert approve(root, evidence_dir) == 0
    evidence = batch.read(evidence_dir / 'evidence.json')
    assert evidence['manual']['state'] == 'approved'
    assert evidence['manual']['approved_by'] == 'test observer'


@pytest.mark.parametrize('which', ['wheel', 'demo', 'runner', 'evidence'])
def test_changed_candidate_or_validator_is_rejected(prepared, which):
    """Changed candidate or validator is rejected."""
    root, evidence_dir = prepared
    if which == 'wheel':
        next((root / 'wheel').glob('*.whl')).write_bytes(b'changed')
    elif which == 'demo':
        (root / 'source/examples/python/gallery/common.py').write_text('changed')
    elif which == 'runner':
        (root / 'interactive.py').write_text('changed')
    else:
        value = batch.read(evidence_dir / 'evidence.json')
        value['campaign']['artifact_commit'] = 'b' * 40
        batch.write(evidence_dir / 'evidence.json', value)
    with pytest.raises(ValueError):
        batch.load_batch(root)


def test_installed_payload_tampering_is_rejected_before_demo(prepared):
    """Installed payload tampering is rejected before demo."""
    root, _ = prepared
    site = next((root / 'venv').glob('**/site-packages'))
    (site / 'datoviz/_ctypes.py').write_text('tampered')
    assert batch.run_batch(argparse.Namespace(batch=root, scene=['picking'], preflight=True)) == 1
    assert 'installed wheel payload changed' in next((root / 'logs').glob('*.log')).read_text()


def test_feedback_for_another_machine_is_rejected(prepared):
    """Feedback for another machine is rejected."""
    root, evidence_dir = prepared
    value = batch.read(root / 'observations.json')
    value['batch_identity']['machine_id'] = 'other-machine'
    batch.write(root / 'observations.json', value)
    with pytest.raises(ValueError, match='different candidate or machine'):
        approve(root, evidence_dir)


def test_modified_execution_log_cannot_support_approval(prepared):
    """Modified execution log cannot support approval."""
    root, evidence_dir = prepared
    assert run(root) == 0
    observations(root)
    session = batch.read(root / 'session.json')
    (root / session['attempts'][0]['log']).write_text('changed log')
    with pytest.raises(ValueError, match='log changed'):
        approve(root, evidence_dir)


def test_latest_failed_replay_is_not_accepted(prepared):
    """Latest failed replay is not accepted."""
    root, evidence_dir = prepared
    assert run(root) == 0
    observations(root)
    session = batch.read(root / 'session.json')
    session['attempts'].append({'scene': 'picking', 'status': 'failed'})
    batch.write(root / 'session.json', session)
    with pytest.raises(ValueError, match='no successful interactive execution'):
        approve(root, evidence_dir)


def test_prepare_rejects_source_mismatch_before_touching_destination(prepared, tmp_path):
    """Prepare rejects source mismatch before touching destination."""
    root, evidence_dir = prepared
    manifest = tmp_path / 'source.json'
    batch.write(manifest, {'commit': 'wrong', 'version': '0.4.0rc3'})
    output = tmp_path / 'new-batch'
    with pytest.raises(ValueError, match='source archive'):
        batch.prepare(
            argparse.Namespace(
                evidence_dir=evidence_dir,
                source_manifest=manifest,
                wheel=next((root / 'wheel').glob('*.whl')),
                output_dir=output,
            )
        )
    assert not output.exists()


def test_remote_command_quoting_is_platform_specific():
    """Remote command quoting is platform specific."""
    argv = ['C:\\Python Files\\python.exe', '-c', "print('hello world')"]
    assert operators.command_line(argv, 'windows') == __import__('subprocess').list2cmdline(argv)
    assert operators.command_line(argv, 'macos') == __import__('shlex').join(argv)


def test_remote_option_and_traversal_are_rejected(tmp_path):
    """Remote option and traversal are rejected."""
    path = tmp_path / 'operators.json'
    machine = {'platform': 'macos', 'ssh_target': '-oProxyCommand=bad', 'workdir': 'batch'}
    batch.write(path, {'output_dir': str(tmp_path / 'out'), 'machines': {'mac': machine}})
    with pytest.raises(ValueError, match='SSH target'):
        operators.configuration(path)
    machine.update(ssh_target='remote-target', workdir='../escape')
    batch.write(path, {'output_dir': str(tmp_path / 'out'), 'machines': {'mac': machine}})
    with pytest.raises(ValueError, match='remote workdir'):
        operators.configuration(path)


def test_preflight_receipt_cannot_be_renamed_into_human_execution(prepared):
    """A copied offscreen receipt must not count as an interactive session."""
    root, evidence_dir = prepared
    assert run(root, preflight=True) == 0
    shutil.copyfile(root / 'preflight.json', root / 'session.json')
    observations(root)
    with pytest.raises(ValueError, match='offscreen preflight'):
        approve(root, evidence_dir)


def test_central_collection_preserves_coordinator_feedback(prepared, tmp_path, monkeypatch):
    """Repeated SSH collections must never overwrite owner feedback on the coordinator."""
    import hashlib
    import json
    import tarfile
    from types import SimpleNamespace

    root, evidence_dir = prepared
    output = tmp_path / 'coordinator'
    output.mkdir()
    shutil.copytree(root / 'source', output / 'source')
    remote = tmp_path / 'operator'
    remote.mkdir()
    archive = remote / 'operator-evidence.tar.gz'
    with tarfile.open(archive, 'w:gz') as tar:
        for name in ['batch.json', 'interactive.py', 'observations.json']:
            tar.add(root / name, arcname='batch/' + name)
    receipt = {'sha256': hashlib.sha256(archive.read_bytes()).hexdigest()}
    monkeypatch.setattr(
        operators, 'worker', lambda *a, **k: SimpleNamespace(stdout=json.dumps(receipt))
    )
    config = {
        'machines': {
            'linux': {
                'workdir': str(remote),
                'platform': 'linux',
                'wheel': str(next((root / 'wheel').glob('*.whl'))),
                'evidence_dir': str(evidence_dir),
            }
        }
    }
    operators.collect(config, output, 'linux')
    feedback = output / 'linux/feedback.json'
    value = batch.read(feedback)
    value['scenarios'][0]['observation'] = 'Actual owner feedback stays on the coordinator'
    batch.write(feedback, value)
    operators.collect(config, output, 'linux')
    assert batch.read(feedback) == value
    assert len(list((output / 'linux').glob('collection-*.tar.gz'))) == 2


def test_stop_rejects_reused_unix_pid(tmp_path, monkeypatch):
    """An unrelated process must never be killed by a stale operator receipt."""
    from types import SimpleNamespace

    from tools.release_wheels import operator_worker

    monkeypatch.setattr(operator_worker, 'ROOT', tmp_path)
    batch.write(tmp_path / 'operator-state.json', {'status': 'running', 'pid': 12345})
    monkeypatch.setattr(
        operator_worker.subprocess,
        'run',
        lambda *a, **k: SimpleNamespace(returncode=0, stdout='unrelated-process'),
    )
    killed = []
    monkeypatch.setattr(operator_worker.os, 'killpg', lambda *args: killed.append(args))
    with pytest.raises(ValueError, match='owned operator'):
        operator_worker.stop()
    assert not killed


def test_stop_rejects_unowned_windows_task(tmp_path, monkeypatch):
    """Only a task whose receipt identifies this operator directory may be ended."""
    from types import SimpleNamespace

    from tools.release_wheels import operator_worker

    monkeypatch.setattr(operator_worker, 'ROOT', tmp_path)
    monkeypatch.setattr(operator_worker, 'os', SimpleNamespace(name='nt'))
    batch.write(tmp_path / 'operator-state.json', {'status': 'running'})
    batch.write(tmp_path / 'owned-task.json', {'owner': 'another-operator', 'name': 'unrelated'})
    with pytest.raises(ValueError, match='task owner mismatch'):
        operator_worker.stop()
