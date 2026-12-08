#!/usr/bin/env python3
"""Local desktop operator controlled by a release coordinator over SSH."""

import argparse
import hashlib
import json
import os
import signal
import subprocess
import sys
import tarfile
import time
from pathlib import Path

ROOT = Path(__file__).absolute().parent
sys.path.insert(0, str(ROOT))


def state(value):
    """Atomically record the remote operator phase."""
    manifest_path = ROOT / 'batch/batch.json'
    if manifest_path.exists():
        manifest = json.loads(manifest_path.read_text())
        value.update(
            source_commit=manifest['source']['commit'],
            wheel_sha256=manifest['wheel']['sha256'],
            runner_sha256=manifest['runner_sha256'],
            machine_id=manifest['evidence']['machine_id'],
        )
        if manifest.get('gpu_selection'):
            value['gpu_selection'] = manifest['gpu_selection']
    p = ROOT / 'operator-state.json'
    q = p.with_suffix('.tmp')
    q.write_text(json.dumps(value, indent=2) + '\n')
    q.replace(p)


def install_task():
    """Install an owned, manual-only, unelevated Windows desktop task; never start it."""
    task = 'DatovizInteractive-' + hashlib.sha256(str(ROOT).encode()).hexdigest()[:12]
    script = r"""
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$name = TASK_NAME
if (Get-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue) {
    throw 'Task already exists'
}
$python = Join-Path $root 'batch\venv\Scripts\python.exe'
$actionArguments = '-I "' + (Join-Path $root 'operator_worker.py') + '" execute'
$actionOptions = @{Execute=$python; Argument=$actionArguments; WorkingDirectory=$root}
$action = New-ScheduledTaskAction @actionOptions
$principalOptions = @{
    UserId = [System.Security.Principal.WindowsIdentity]::GetCurrent().Name
    LogonType = 'Interactive'
    RunLevel = 'Limited'
}
$principal = New-ScheduledTaskPrincipal @principalOptions
$settingsOptions = @{
    ExecutionTimeLimit = New-TimeSpan -Hours 4
    MultipleInstances = 'IgnoreNew'
}
$settings = New-ScheduledTaskSettingsSet @settingsOptions
$taskOptions = @{TaskName=$name; Action=$action; Principal=$principal; Settings=$settings}
Register-ScheduledTask @taskOptions | Out-Null
""".replace('TASK_NAME', "'" + task + "'")
    path = ROOT / 'install-task.ps1'
    path.write_text(script, encoding='utf8')
    subprocess.run(['powershell', '-NoProfile', '-File', str(path)], check=True)  # noqa: S603, S607 - controlled operator argv
    (ROOT / 'owned-task.json').write_text(json.dumps({'name': task, 'owner': str(ROOT)}) + '\n')


def execute():
    """Run a requested desktop batch and retain its process result."""
    request = json.loads((ROOT / 'run-request.json').read_text())
    cmd = [
        str(ROOT / 'batch/venv' / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python')),
        '-I',
        str(ROOT / 'batch/interactive.py'),
        'run',
        '--batch',
        str(ROOT / 'batch'),
    ]
    from interactive import SCENES

    for scene in request.get('scene', []):
        if scene not in SCENES:
            raise ValueError('unknown scene')
        cmd += ['--scene', scene]
    if request.get('preflight'):
        cmd.append('--preflight')
    started = time.time()
    state({'status': 'running', 'started': started, 'pid': os.getpid()})
    with (ROOT / 'operator-run.log').open('w', encoding='utf8') as log:
        result = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)  # noqa: S603, S607 - controlled operator argv
    state(
        {
            'status': 'completed' if result.returncode == 0 else 'failed',
            'started': started,
            'finished': time.time(),
            'returncode': result.returncode,
        }
    )
    return result.returncode


def start():
    """Start only the owned desktop operator for an explicit request."""
    current = json.loads((ROOT / 'operator-state.json').read_text())
    if current['status'] in {'running', 'starting'}:
        raise ValueError('operator is already running')
    state({'status': 'starting', 'requested': time.time()})
    if os.name == 'nt':
        task = json.loads((ROOT / 'owned-task.json').read_text())
        if task['owner'] != str(ROOT):
            raise ValueError('task owner mismatch')
        subprocess.run(['schtasks', '/Run', '/TN', task['name']], check=True)  # noqa: S603, S607 - controlled operator argv
    else:
        with (ROOT / 'operator-launch.log').open('w') as log:
            subprocess.Popen(  # noqa: S603 - configured operator argv
                [sys.executable, '-I', str(__file__), 'execute'],  # noqa: S603, S607 - controlled operator argv
                stdin=subprocess.DEVNULL,
                stdout=log,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )


def stop():
    """Stop only the owned desktop task or verified Unix process group."""
    current = json.loads((ROOT / 'operator-state.json').read_text())
    if current['status'] not in {'running', 'starting'}:
        return
    if os.name == 'nt':
        task = json.loads((ROOT / 'owned-task.json').read_text())
        if task['owner'] != str(ROOT):
            raise ValueError('task owner mismatch')
        subprocess.run(['schtasks', '/End', '/TN', task['name']], check=True)  # noqa: S607, S603 - configured operator argv
    else:
        pid = current.get('pid')
        if not pid:
            raise ValueError('operator has not started yet')
        process = subprocess.run(  # noqa: S603 - configured operator argv
            ['ps', '-p', str(pid), '-o', 'command='],  # noqa: S607 - standard process inspection
            text=True,
            capture_output=True,
            check=False,  # noqa: S607 - configured operator argv
        )
        if process.returncode == 0:
            if str(ROOT / 'operator_worker.py') not in process.stdout or os.getpgid(pid) != pid:
                raise ValueError('process no longer identifies the owned operator')
            os.killpg(pid, signal.SIGTERM)
    state({**current, 'status': 'stopped', 'finished': time.time()})


def collect():
    """Retain operator evidence without copying its source, wheel or virtual environment."""
    current = json.loads((ROOT / 'operator-state.json').read_text())
    if current['status'] in {'running', 'starting'}:
        raise ValueError('wait for the batch to finish before collecting')
    archive = ROOT / 'operator-evidence.tar.gz'
    files = [ROOT / 'operator-state.json'] + [
        p
        for p in (ROOT / 'batch').rglob('*')
        if p.is_file()
        and ('venv' not in p.relative_to(ROOT / 'batch').parts)
        and ('source' not in p.relative_to(ROOT / 'batch').parts)
        and ('wheel' not in p.relative_to(ROOT / 'batch').parts)
    ]
    with tarfile.open(archive, 'w:gz') as tar:
        for path in files:
            tar.add(path, arcname=str(path.relative_to(ROOT)), recursive=False)
    print(
        json.dumps(
            {
                'sha256': hashlib.sha256(archive.read_bytes()).hexdigest(),
                'bytes': archive.stat().st_size,
            }
        )
    )


def main():
    """Dispatch the requested local release operation."""
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument(
        'command', choices=['prepare', 'start', 'execute', 'status', 'collect', 'cleanup', 'stop']
    )
    a = p.parse_args()
    if a.command == 'prepare':
        (wheel,) = list((ROOT / 'inputs').glob('*.whl'))
        selection = ROOT / 'inputs/gpu-selection.json'
        subprocess.run(  # noqa: S603 - configured operator argv
            [
                sys.executable,
                str(ROOT / 'interactive.py'),
                'prepare',  # noqa: S603, S607 - controlled operator argv
                '--wheel',
                str(wheel),
                '--source-manifest',
                str(ROOT / 'inputs/source.json'),
                '--evidence-dir',
                str(ROOT / 'inputs/evidence'),
                '--output-dir',
                str(ROOT / 'batch'),
            ]
            + (['--gpu-selection', str(selection)] if selection.exists() else []),
            check=True,
        )
        if not selection.exists():
            subprocess.run(  # noqa: S603 - configured operator argv
                [
                    str(
                        ROOT
                        / 'batch/venv'
                        / ('Scripts/python.exe' if os.name == 'nt' else 'bin/python')
                    ),  # noqa: S603, S607 - controlled operator argv
                    '-I',
                    str(ROOT / 'batch/interactive.py'),
                    'run',
                    '--batch',
                    str(ROOT / 'batch'),
                    '--preflight',
                ],
                check=True,
            )
        if os.name == 'nt':
            install_task()
        state({'status': 'ready', 'prepared': time.time(), 'human_observations': 'pending'})
    elif a.command == 'start':
        start()
    elif a.command == 'execute':
        return execute()
    elif a.command == 'status':
        print((ROOT / 'operator-state.json').read_text())
    elif a.command == 'collect':
        collect()
    elif a.command == 'stop':
        stop()
    elif a.command == 'cleanup':
        current = json.loads((ROOT / 'operator-state.json').read_text())
        if current['status'] in {'running', 'starting'}:
            raise ValueError('cannot remove an active operator task')
        if os.name == 'nt':
            task = json.loads((ROOT / 'owned-task.json').read_text())
            if task['owner'] != str(ROOT):
                raise ValueError('task owner mismatch')
            subprocess.run(['schtasks', '/Delete', '/TN', task['name'], '/F'], check=True)  # noqa: S603, S607 - controlled operator argv
            if (
                subprocess.run(  # noqa: S603 - configured operator argv
                    ['schtasks', '/Query', '/TN', task['name']],  # noqa: S607 - standard operator transport tool
                    capture_output=True,  # noqa: S607 - configured operator argv
                ).returncode
                == 0
            ):  # noqa: S603, S607 - controlled operator argv
                raise ValueError('owned task still exists')
            state({**current, 'task_removed': True})
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
