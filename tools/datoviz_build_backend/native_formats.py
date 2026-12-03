"""Read native metadata without loading code from the inspected binary."""

from __future__ import annotations

import io
import tempfile
from pathlib import Path


MACHO_MAGICS = {b'\xfe\xed\xfa\xce', b'\xce\xfa\xed\xfe', b'\xfe\xed\xfa\xcf',
                b'\xcf\xfa\xed\xfe', b'\xca\xfe\xba\xbe', b'\xbe\xba\xfe\xca',
                b'\xca\xfe\xba\xbf', b'\xbf\xba\xfe\xca'}


def native_format(data: bytes) -> str | None:
    """Recognize loadable formats by magic rather than filename."""
    if data.startswith(b'\x7fELF'):
        return 'elf'
    if data.startswith(b'MZ'):
        return 'pe'
    if data[:4] in MACHO_MAGICS:
        return 'macho'
    return None


def read_binary(data: bytes, kind: str) -> list[dict]:
    """Return one record per architecture slice; missing readers are fatal."""
    if kind == 'elf':
        from elftools.elf.elffile import ELFFile
        elf = ELFFile(io.BytesIO(data))
        if elf.elfclass != 64 or not elf.little_endian:
            raise ValueError('expected a little-endian 64-bit ELF object')
        dynamic = elf.get_section_by_name('.dynamic')
        if dynamic is None or elf['e_type'] != 'ET_DYN':
            raise ValueError('expected a dynamically linked shared ELF object')
        record = dict(architecture=elf['e_machine'], needed=[], rpath=[], runpath=[], soname=None,
                      debug_symbols=elf.has_dwarf_info(strict=True), versions={})
        for tag in dynamic.iter_tags():
            if tag.entry.d_tag == 'DT_NEEDED':
                record['needed'].append(tag.needed)
            elif tag.entry.d_tag in ('DT_RPATH', 'DT_RUNPATH'):
                key = 'rpath' if tag.entry.d_tag == 'DT_RPATH' else 'runpath'
                record[key].extend(getattr(tag, key).split(':'))
            elif tag.entry.d_tag == 'DT_SONAME':
                record['soname'] = tag.soname
        versions = elf.get_section_by_name('.gnu.version_r')
        if versions:
            for version, auxiliaries in versions.iter_versions():
                record['versions'][version.name] = sorted(aux.name for aux in auxiliaries)
        return [record]
    if kind == 'pe':
        import pefile
        pe = pefile.PE(data=data, fast_load=True)
        try:
            if not pe.FILE_HEADER.Characteristics & 0x2000:
                raise ValueError('expected a PE DLL')
            pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY[k] for k in (
                'IMAGE_DIRECTORY_ENTRY_IMPORT', 'IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT')])
            return [dict(architecture=pe.FILE_HEADER.Machine,
                         needed=sorted({x.dll.decode('ascii').lower() for x in getattr(pe, 'DIRECTORY_ENTRY_IMPORT', [])}),
                         delayed=sorted({x.dll.decode('ascii').lower() for x in getattr(pe, 'DIRECTORY_ENTRY_DELAY_IMPORT', [])}),
                         rpath=[], runpath=[], debug_directory=bool(pe.OPTIONAL_HEADER.DATA_DIRECTORY[6].VirtualAddress))]
        finally:
            pe.close()
    if kind == 'macho':
        from macholib.MachO import MachO
        from macholib import mach_o
        with tempfile.TemporaryDirectory(prefix='datoviz-macho-') as tmp:
            path = Path(tmp) / 'binary'
            path.write_bytes(data)
            binary = MachO(str(path))
        records = []
        for header in binary.headers:
            if header.header.filetype != mach_o.MH_DYLIB:
                raise ValueError('expected a Mach-O dylib')
            record = dict(architecture=header.header.cputype, needed=[], rpath=[], runpath=[],
                          install_name=None, minimum=None, debug_symbols=None)
            for load, command, payload in header.commands:
                def string(offset):
                    start = int(offset) - 8 - command._size_
                    return payload[start:].split(b'\0', 1)[0].decode('utf8')
                if load.cmd in (mach_o.LC_LOAD_DYLIB, mach_o.LC_LOAD_WEAK_DYLIB,
                                mach_o.LC_REEXPORT_DYLIB, mach_o.LC_LOAD_UPWARD_DYLIB):
                    record['needed'].append(string(command.name))
                elif load.cmd == mach_o.LC_ID_DYLIB:
                    record['install_name'] = string(command.name)
                elif load.cmd == mach_o.LC_RPATH:
                    record['rpath'].append(string(command.path))
                elif load.cmd == mach_o.LC_BUILD_VERSION:
                    if command.platform != 1:
                        raise ValueError('Mach-O slice is not macOS')
                    value = command.minos
                    record['minimum'] = [value >> 16, (value >> 8) & 255, value & 255]
                elif load.cmd == mach_o.LC_VERSION_MIN_MACOSX:
                    value = command.version
                    record['minimum'] = [value >> 16, (value >> 8) & 255, value & 255]
            records.append(record)
        return records
    raise ValueError(f'unsupported binary format: {kind}')
