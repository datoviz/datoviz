"""Enforce the final-wheel native dependency policy on every supported platform."""

from __future__ import annotations

import hashlib
import json
import posixpath
import re
import zipfile
from importlib.metadata import version
from pathlib import Path

from .native_formats import native_format, read_binary
from .validate import validate_wheel
from .runtime_licenses import audit_license_coverage
from .config import ROOT

POLICY_PATH = Path(__file__).with_name('binary_policy.json')
SCHEMA = 'datoviz.wheel-binary-audit.v1'
DEBUG_DLL = re.compile(r'(?:ucrtbased|vcruntime.*d|msvcp.*d|msvcr.*d|bz2d|freetyped|libpng16d|zlibd1|pthreadvc3d|pthreadvce3d|pthreadvse3d)\.dll$', re.I)


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def audit_identity() -> dict:
    """Bind evidence to the policy and the code that interpreted it."""
    files = [Path(__file__).with_name(name) for name in (
        'binary_audit.py', 'native_formats.py', 'validate.py', 'manifest.py', 'tags.py',
        'runtime_licenses.py', 'license_payload.py', 'windows_crt.py')]
    files.append(ROOT / 'licenses/RUNTIME_LICENSES.json')
    return {'policy_sha256': digest(POLICY_PATH.read_bytes()),
            'auditor_sha256': digest(b''.join(p.read_bytes() for p in files))}


def normalized(path: str) -> str:
    """Resolve a wheel-relative path without accepting escapes from the archive."""
    path = posixpath.normpath(path)
    if path == '..' or path.startswith(('../', '/')) or '\\' in path or ':' in path:
        raise ValueError(f'path escapes wheel: {path}')
    return path


def component(name: str, policy: dict) -> str:
    for key in policy['components']:
        if key in name.lower():
            return policy['components'][key]
    raise ValueError(f'no component explanation for {name}')


def system_dependency(name: str, kind: str, policy: dict) -> str | None:
    """Classify only explicitly supported external dependencies."""
    if kind == 'macho':
        if name == posixpath.normpath(name) and any(name.startswith(p) for p in policy['system'][kind]):
            return policy['system_dependency_reasons'][kind]
    elif name in policy['system'][kind]:
        return policy['system_dependency_reasons'][kind]
    if kind == 'pe':
        if re.fullmatch(r'(?:api-ms-win|ext-ms-win)-[a-z0-9-]+\.dll', name):
            return policy['system_dependency_reasons'][kind]
        if name in policy['system']['python_runtime']:
            return policy['system_dependency_reasons']['python_runtime']
    return None


def search_directory(value: str, owner: str, kind: str) -> str:
    """Allow only paths anchored to the wheel binary, not the process or build host."""
    token = '@loader_path' if kind == 'macho' else '$ORIGIN'
    value = value.replace('${ORIGIN}', '$ORIGIN')
    if value != token and not value.startswith(token + '/'):
        raise ValueError(f'non-relocatable search path: {value!r}')
    return normalized(posixpath.dirname(owner) + value[len(token):])


def resolve_dependency(owner: str, name: str, record: dict, binaries: dict, policy: dict) -> dict:
    """Resolve a direct import using the binary's actual loading paths."""
    kind = binaries[owner]['format']
    if DEBUG_DLL.fullmatch(posixpath.basename(name)):
        raise ValueError(f'Debug runtime dependency: {name}')
    candidates = []
    if kind == 'pe':
        candidates = [p for p in binaries if p.lower() == (posixpath.dirname(owner) + '/' + name).lower()]
        # delvewheel's DLL directory is explicitly registered by its bootstrap.
        candidates += [p for p in binaries if p.lower().startswith('datoviz.libs/') and posixpath.basename(p).lower() == name]
    elif kind == 'macho':
        if name.startswith('@loader_path/'):
            candidates = [normalized(posixpath.dirname(owner) + '/' + name.removeprefix('@loader_path/'))]
        elif name.startswith('@rpath/'):
            candidates = [normalized(search_directory(p, owner, kind) + '/' + name.removeprefix('@rpath/'))
                          for p in record['rpath']]
    elif '/' in name:
        if name.startswith(('$ORIGIN/', '${ORIGIN}/')):
            token = '${ORIGIN}' if name.startswith('${') else '$ORIGIN'
            candidates = [normalized(posixpath.dirname(owner) + name[len(token):])]
        else:
            raise ValueError(f'non-relocatable ELF dependency: {name}')
    else:
        candidates = [normalized(search_directory(p, owner, kind) + '/' + name)
                      for p in (record['runpath'] or record['rpath'])]
    matches = sorted({p for p in candidates if p in binaries})
    if matches:
        if len(matches) != 1:
            raise ValueError(f'ambiguous bundled dependency {name}: {matches}')
        target = binaries[matches[0]]
        if not any(s['architecture'] == record['architecture'] for s in target['slices']):
            raise ValueError(f'dependency architecture mismatch: {name}')
        return {'name': name, 'resolution': matches[0], 'class': 'bundled'}
    reason = system_dependency(name, kind, policy)
    if reason:
        category = 'python-runtime' if kind == 'pe' and name in policy['system']['python_runtime'] else 'system'
        return {'name': name, 'resolution': 'external', 'class': category, 'reason': reason}
    raise ValueError(f'unresolved dependency: {name}; searched {candidates}')


def audit_graph(binaries: dict, tag: str, policy: dict) -> list[str]:
    """Validate every node, including libraries not reached by a smoke test."""
    errors = []
    expected_kind, architecture = policy['architectures'][tag]
    required = {'elf': 'datoviz/libdatoviz.so', 'macho': 'datoviz/libdatoviz.dylib', 'pe': 'datoviz/datoviz.dll'}
    if required[expected_kind] not in binaries:
        errors.append(f'missing core library: {required[expected_kind]}')
    for name in policy['lazy_dependencies'][expected_kind].values():
        if name.startswith('datoviz/') and name not in binaries:
            errors.append(f'missing lazy-loaded runtime: {name}')
    for path, binary in binaries.items():
        try:
            basename = posixpath.basename(path)
            if binary['format'] != expected_kind:
                raise ValueError('binary format does not match wheel tag')
            if not any(s['architecture'] == architecture for s in binary['slices']):
                raise ValueError('binary architecture does not match wheel tag')
            if not re.fullmatch(policy['bundled_patterns'][expected_kind], basename.lower()):
                raise ValueError(f'unexpected bundled library: {basename}')
            binary['reason'] = component(basename, policy)
            for record in binary['slices']:
                for value in record['rpath'] + record['runpath']:
                    search_directory(value, path, expected_kind)
                if expected_kind == 'macho':
                    deployment_target = tuple(map(int, tag.split('_')[1:3])) + (0,)
                    if record['minimum'] is None or tuple(record['minimum']) > deployment_target:
                        errors.append(f'{path}: macOS deployment target exceeds wheel tag: {record["minimum"]}')
                    identity = record.get('install_name') or ''
                    if identity.startswith('/'):
                        errors.append(f'{path}: absolute dylib install name (self-identifier, not a dependency lookup): {identity}')
                if expected_kind == 'elf':
                    for versions in record.get('versions', {}).values():
                        for symbol in versions:
                            if symbol.startswith('GLIBC_'):
                                parts = symbol.removeprefix('GLIBC_').split('.')
                                if not all(p.isdigit() for p in parts) or tuple(map(int, parts)) > (2, 34):
                                    raise ValueError(f'GLIBC requirement exceeds manylinux_2_34: {symbol}')
                record['dependencies'] = [resolve_dependency(path, n, record, binaries, policy)
                                          for n in record['needed'] + record.get('delayed', [])]
        except ValueError as exc:
            errors.append(f'{path}: {exc}')
    return errors


def audit_wheel(wheel: Path) -> dict:
    """Inventory and inspect final repaired wheel bytes without executing them."""
    policy = json.loads(POLICY_PATH.read_text())
    result = {'schema': SCHEMA, **audit_identity(), 'wheel': {'name': wheel.name,
              'sha256': digest(wheel.read_bytes()), 'bytes': wheel.stat().st_size},
              'status': 'fail', 'errors': [], 'binaries': {}, 'files': [],
              'lazy_dependencies': {}, 'validation_policy': policy['validation'],
              'build_configuration_limit': policy['third_party_build_configuration']}
    try:
        result['readers'] = {name: version(name) for name in ('pyelftools', 'pefile', 'macholib')}
        tag = wheel.name[:-4].split('-', 4)[-1]
        if tag not in policy['architectures']:
            raise ValueError(f'unsupported release platform tag: {tag}')
        result['platform_tag'] = tag
        result['lazy_dependencies'] = policy['lazy_dependencies'][policy['architectures'][tag][0]]
        validate_wheel(wheel)
        with zipfile.ZipFile(wheel) as archive:
            names = archive.namelist()
            if len(names) != len(set(names)):
                raise ValueError('duplicate ZIP entries')
            for info in archive.infolist():
                path = info.filename
                if info.is_dir():
                    continue
                if normalized(path) != path:
                    raise ValueError(f'non-canonical ZIP entry: {path}')
                if (info.external_attr >> 16) & 0o170000 == 0o120000:
                    raise ValueError(f'symlink ZIP entry: {path}')
                data = archive.read(path)
                kind = native_format(data)
                result['files'].append({'path': path, 'bytes': len(data), 'sha256': digest(data),
                                        'kind': kind or ('linker-archive' if data.startswith(b'!<arch>\n') else 'resource')})
                lower = path.lower()
                if (kind or lower.endswith('.json')) and any(word in lower for word in ('vklayer', 'khronos_validation', 'validationlayer')):
                    result['errors'].append(f'validation-layer runtime must not be bundled: {path}')
                if DEBUG_DLL.fullmatch(posixpath.basename(path)):
                    result['errors'].append(f'forbidden Debug library: {path}')
                if kind:
                    try:
                        result['binaries'][path] = {'sha256': digest(data), 'bytes': len(data),
                                                   'format': kind, 'slices': read_binary(data, kind)}
                    except Exception as exc:
                        result['errors'].append(f'{path}: unable to parse binary: {exc}')
                elif re.search(r'\.(?:dll|dylib|so(?:\.[0-9.]+)?)$', path, re.I):
                    result['errors'].append(f'{path}: runtime filename has unrecognized binary format')
            try:
                result['license_coverage'] = audit_license_coverage(
                    archive, result['binaries'], tag, policy)
            except Exception as exc:
                result['errors'].append(f'runtime license coverage: {exc}')
            if tag.startswith('win_'):
                from .windows_crt import verify_crt_payload
                try:
                    result['windows_crt'] = verify_crt_payload({
                        name: archive.read(name) for name in names
                        if name.lower().endswith('.dll') or name == 'datoviz/_wheel_payload.json'})
                except Exception as exc:
                    result['errors'].append(f'Microsoft runtime byte preservation: {exc}')
        result['errors'].extend(audit_graph(result['binaries'], tag, policy))
    except Exception as exc:
        result['errors'].append(f'{type(exc).__name__}: {exc}')
    result['status'] = 'fail' if result['errors'] else 'pass'
    return result
