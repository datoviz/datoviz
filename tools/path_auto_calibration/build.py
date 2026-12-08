"""Link the private fixture against the exact configured native test objects."""

from __future__ import annotations

import argparse
import hashlib
import json
import shlex
import subprocess
from pathlib import Path


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--build', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--profiles', type=Path)
    a = p.parse_args()
    build = a.build.resolve()
    out = a.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    root = Path(__file__).resolve().parents[2]
    fixture = Path(__file__).with_name('bench.c')
    text = fixture.read_text()
    if a.profiles:
        profile = a.profiles.resolve()
        text = text.replace(
            '#include "src/vk/_memory.h"',
            '#include "src/vk/_memory.h"\n#include "' + str(profile) + '"',
        )
        needle = '    scene->test.auto_observe = record_auto;'
        assert text.count(needle) == 1, 'fixture observer insertion point changed'
        text = text.replace(
            needle,
            needle
            + '\n    scene->test.auto_profiles_override=true;\n    scene->test.auto_profiles=PATH_AUTO_MEASURED_PROPOSAL;\n    scene->test.auto_profile_count=(uint32_t)(sizeof(PATH_AUTO_MEASURED_PROPOSAL)/sizeof(PATH_AUTO_MEASURED_PROPOSAL[0]));',
        )
    source = out / 'bench.c'
    source.write_text(text)
    entry = next(
        e
        for e in json.loads((build / 'compile_commands.json').read_text())
        if e['file'].endswith('/src/scene/tests/query.c')
    )
    args = shlex.split(entry['command'])
    args[args.index('-o') + 1] = str(out / 'bench.o')
    args[-1] = str(source)
    args[1:1] = ['-I' + str(root), '-Werror=implicit-function-declaration']
    args = [x for x in args if x != '-fstack-usage']
    with (out / 'compile.log').open('w') as stream:
        subprocess.run(
            args, cwd=entry['directory'], stdout=stream, stderr=subprocess.STDOUT, check=True
        )
    lines = subprocess.check_output(
        ['ninja', '-C', str(build), '-t', 'commands', 'testing/dvztest_scene'], text=True
    ).splitlines()
    link = shlex.split(next(s for s in reversed(lines) if '-o testing/dvztest_scene' in s))
    while link and link[0] in (':', '&&'):
        link.pop(0)
    while link and link[-1] in (':', '&&'):
        link.pop()
    assert '&&' not in link, 'compound link command'
    tests = [s for s in link if s.endswith('.o') and 'testing/CMakeFiles/' in s]
    assert tests
    link = [s for s in link if s not in tests]
    i = link.index('-o')
    link[i + 1] = str(out / 'bench')
    link.insert(i, str(out / 'bench.o'))
    with (out / 'link.log').open('w') as stream:
        subprocess.run(link, cwd=build, stdout=stream, stderr=subprocess.STDOUT, check=True)

    def sha(p):
        return hashlib.sha256(p.read_bytes()).hexdigest()

    (out / 'identity.json').write_text(
        json.dumps(
            {
                'fixture_sha256': sha(source),
                'canonical_fixture_sha256': sha(fixture),
                'executable_sha256': sha(out / 'bench'),
                'private_profile_override': bool(a.profiles),
                'profiles_sha256': sha(a.profiles) if a.profiles else None,
                'compile_args': args,
                'link_args': link,
            },
            indent=2,
        )
        + '\n'
    )
    print(out / 'bench')


if __name__ == '__main__':
    main()
