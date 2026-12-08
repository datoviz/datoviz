#!/usr/bin/env python3
"""Supervise local/SSH interactive release operators from one coordinator machine."""

from __future__ import annotations

import argparse
import json
import shlex
import shutil
import subprocess
import sys
from pathlib import Path, PurePosixPath

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.release_wheels import conformance, interactive  # noqa: E402 - configured operator argv
from tools.release_wheels.stage_source import stage_source  # noqa: E402 - configured operator argv


def command_line(argv, platform):
    """Quote one SSH command for the receiving operating system."""
    return subprocess.list2cmdline(argv) if platform == 'windows' else shlex.join(argv)


def invoke(machine, argv, *, capture=False):
    """Execute configured argv locally or through the configured SSH target."""
    if machine.get('ssh_target'):
        command = [
            'ssh',
            '-o',
            'BatchMode=yes',
            '-o',
            'ConnectTimeout=10',
            machine['ssh_target'],
            command_line(argv, machine['platform']),
        ]
    else:
        command = argv
    return subprocess.run(command, check=True, text=True, capture_output=capture)  # noqa: S603, S607 - controlled operator argv


def copy_to(machine, source, relative):
    """Copy one controlled input into an operator directory."""
    destination = str(PurePosixPath(machine['workdir']) / relative)
    if machine.get('ssh_target'):
        subprocess.run(  # noqa: S603 - configured operator argv
            ['scp', '-q', str(source), machine['ssh_target'] + ':' + destination],  # noqa: S607 - standard operator transport tool
            check=True,  # noqa: S607 - configured operator argv
        )  # noqa: S603, S607 - controlled operator argv
    else:
        shutil.copyfile(source, destination)


def worker(machine, command, *, capture=False):
    """Run one pinned demo with imports isolated to the installed wheel."""
    return invoke(
        machine,
        [
            machine['python'],
            '-I',
            str(PurePosixPath(machine['workdir']) / 'operator_worker.py'),
            command,
        ],
        capture=capture,
    )


def configuration(path):
    """Load private machine routing and reject unsafe operator paths."""
    config = interactive.read(path)
    output = Path(config['output_dir']).resolve()
    if (ROOT / '.git').exists() and path.resolve().is_relative_to(ROOT):
        ignored = subprocess.run(['git', 'check-ignore', '-q', str(path.resolve())], cwd=ROOT)  # noqa: S603, S607 - controlled operator argv
        if ignored.returncode != 0:
            raise ValueError('machine access configuration must be in an ignored file')
    for name, machine in config['machines'].items():
        if not name or any(c not in 'abcdefghijklmnopqrstuvwxyz0123456789-_' for c in name):
            raise ValueError(
                'machine labels must use lowercase letters, digits, hyphens or underscores'
            )
        if machine['platform'] not in {'linux', 'macos', 'windows'}:
            raise ValueError('unsupported operator platform')
        if machine.get('ssh_target'):
            target = machine['ssh_target']
            if target.startswith('-') or any(c.isspace() for c in target):
                raise ValueError('invalid SSH target')
            work = PurePosixPath(machine['workdir'])
            if (
                not work.parts
                or work.is_absolute()
                or any(p in {'.', '..'} for p in work.parts)
                or any(c in str(work) for c in '\\:')
            ):
                raise ValueError('remote workdir must be a relative directory below the SSH home')
    return config, output


def prepare(config, output, name):
    """Stage matching inputs and install a wheel without opening native windows."""
    machine = config['machines'][name]
    source_manifest = Path(config['source_manifest']).resolve()
    source = interactive.read(source_manifest)
    shared = output / 'source'
    if shared.exists():
        if interactive.read(shared / 'build/release-source.json') != source:
            raise ValueError(
                'coordinator output belongs to another source; use a new release directory'
            )
    else:
        stage_source(source_manifest, shared, source['commit'])
    # Fail before touching a laptop if the operator inputs do not identify its tested wheel.
    evidence = interactive.read(Path(machine['evidence_dir']) / 'evidence.json')
    if (
        evidence['status'] != 'pass'
        or evidence['mode'] != 'physical'
        or evidence['campaign']['artifact_commit'] != source['commit']
        or interactive.digest(machine['wheel'])
        != evidence['artifact_checksums']['wheel']['sha256']
    ):
        raise ValueError(f'operator inputs do not match passing physical evidence: {name}')
    code = (
        'from pathlib import Path; import sys; p=Path(sys.argv[1]); '
        'p.mkdir(parents=True,exist_ok=False); '
        "(p/'inputs'/'evidence').mkdir(parents=True)"
    )
    invoke(machine, [machine['python'], '-c', code, machine['workdir']])
    for filename in ['interactive.py', 'operator_worker.py', 'stage_source.py']:
        copy_to(machine, ROOT / 'tools/release_wheels' / filename, filename)
    for filename in ['evidence.json', 'manual-observations.json']:
        copy_to(machine, Path(machine['evidence_dir']) / filename, 'inputs/evidence/' + filename)
    if machine.get('gpu_selection'):
        interactive.validate_gpu_selection(machine['gpu_selection'])
        selection = output / (name + '-gpu-selection.json')
        interactive.write(selection, machine['gpu_selection'])
        copy_to(machine, selection, 'inputs/gpu-selection.json')
    copy_to(machine, source_manifest, 'inputs/source.json')
    copy_to(machine, source_manifest.parent / source['archive'], 'inputs/' + source['archive'])
    copy_to(machine, Path(machine['wheel']), 'inputs/' + Path(machine['wheel']).name)
    worker(machine, 'prepare')
    collect(config, output, name)


def collect(config, output, name):
    """Retain operator evidence without copying its source, wheel or virtual environment."""
    machine = config['machines'][name]
    result = worker(machine, 'collect', capture=True)
    receipt = json.loads(result.stdout)
    directory = output / name
    directory.mkdir(parents=True, exist_ok=True)
    number = len(list(directory.glob('collection-*.tar.gz'))) + 1
    archive = directory / f'collection-{number:03}.tar.gz'
    remote = str(PurePosixPath(machine['workdir']) / 'operator-evidence.tar.gz')
    if machine.get('ssh_target'):
        subprocess.run(  # noqa: S603 - configured operator argv
            ['scp', '-q', machine['ssh_target'] + ':' + remote, str(archive)],  # noqa: S607 - standard operator transport tool
            check=True,  # noqa: S607 - configured operator argv
        )  # noqa: S603, S607 - controlled operator argv
    else:
        shutil.copyfile(remote, archive)
    if interactive.digest(archive) != receipt['sha256']:
        raise ValueError('operator evidence transport checksum mismatch')
    snapshot = directory / f'collection-{number:03}'
    snapshot.mkdir()
    conformance._safe_extract(archive, snapshot)
    batch = snapshot / 'batch'
    # Verify the received operator against the expected central artifact and validator.
    manifest = interactive.read(batch / 'batch.json')
    evidence = interactive.read(Path(machine['evidence_dir']) / 'evidence.json')
    if manifest['evidence'] != interactive.binding(evidence) or manifest[
        'runner_sha256'
    ] != interactive.digest(ROOT / 'tools/release_wheels/interactive.py'):
        raise ValueError('operator candidate or validator does not match the coordinator')
    if manifest.get('gpu_selection') != machine.get('gpu_selection'):
        raise ValueError('operator GPU selection does not match the coordinator')
    (batch / 'source').symlink_to(output / 'source', target_is_directory=True)
    (batch / 'wheel').mkdir()
    (batch / 'wheel' / manifest['wheel']['name']).symlink_to(Path(machine['wheel']).resolve())
    interactive.load_batch(batch, Path(machine['evidence_dir']).resolve())
    feedback = directory / 'feedback.json'
    if not feedback.exists():
        shutil.copyfile(batch / 'observations.json', feedback)
    interactive.write(
        directory / 'latest.json', {'batch': str(batch), 'archive_sha256': receipt['sha256']}
    )
    print(f'{name}: evidence and feedback stored on coordinator at {directory}')


def main(argv=None):
    """Dispatch the requested local release operation."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        'command', choices=['prepare', 'start', 'status', 'collect', 'record', 'cleanup', 'stop']
    )
    parser.add_argument('--config', type=Path, default=Path('build/release/operators.local.json'))
    parser.add_argument(
        '--machine', help='configured machine label; prepare/status default to all'
    )
    parser.add_argument('--scene', choices=interactive.SCENES, action='append')
    parser.add_argument('--approved-by')
    parser.add_argument('--preflight', action='store_true', help='automated desktop capture only')
    args = parser.parse_args(argv)
    config, output = configuration(args.config)
    if not args.machine and args.command not in {'prepare', 'status'}:
        parser.error('select one --machine for this operation')
    names = [args.machine] if args.machine else list(config['machines'])
    for name in names:
        machine = config['machines'][name]
        if args.command == 'prepare':
            prepare(config, output, name)
        elif args.command == 'start':
            latest = interactive.read(output / name / 'latest.json')
            manifest = interactive.load_batch(
                Path(latest['batch']), Path(machine['evidence_dir']).resolve()
            )
            if manifest['source'] != interactive.read(config['source_manifest']):
                raise ValueError('prepared operator belongs to another selected source')
            current = json.loads(worker(machine, 'status', capture=True).stdout)
            expected = {
                'source_commit': manifest['source']['commit'],
                'wheel_sha256': manifest['wheel']['sha256'],
                'runner_sha256': manifest['runner_sha256'],
                'machine_id': manifest['evidence']['machine_id'],
            }
            if manifest.get('gpu_selection'):
                expected['gpu_selection'] = manifest['gpu_selection']
            if any(current.get(key) != value for key, value in expected.items()):
                raise ValueError('remote operator identity differs from the coordinator')
            print(f'Starting {name}: {expected}', flush=True)
            request = output / name / 'run-request.json'
            interactive.write(request, {'scene': args.scene or [], 'preflight': args.preflight})
            copy_to(machine, request, 'run-request.json')
            worker(machine, 'start')
        elif args.command == 'status':
            print(name + ': ' + worker(machine, 'status', capture=True).stdout)
        elif args.command == 'collect':
            collect(config, output, name)
        elif args.command == 'record':
            if not args.approved_by:
                parser.error('record requires --approved-by and actual owner feedback')
            latest = interactive.read(output / name / 'latest.json')
            return interactive.record(
                argparse.Namespace(
                    batch=Path(latest['batch']),
                    observations=output / name / 'feedback.json',
                    evidence_dir=Path(machine['evidence_dir']),
                    approved_by=args.approved_by,
                )
            )
        elif args.command == 'stop':
            worker(machine, 'stop')
        elif args.command == 'cleanup':
            worker(machine, 'cleanup')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
