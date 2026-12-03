#!/usr/bin/env python3
"""Audit final wheels and write hash-bound JSON and a standalone dark HTML report."""
from __future__ import annotations

import argparse
import html
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.datoviz_build_backend.binary_audit import audit_identity, audit_wheel


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--wheel', type=Path, action='append', default=[])
    parser.add_argument('--wheel-dir', type=Path)
    parser.add_argument('--output-dir', type=Path, required=True)
    parser.add_argument('--require-matrix', action='store_true')
    args = parser.parse_args()
    wheels = sorted(set(args.wheel + (list(args.wheel_dir.rglob('datoviz-*.whl')) if args.wheel_dir else [])))
    if not wheels:
        parser.error('no wheels selected')
    report = {'schema': 'datoviz.wheel-binary-audit-report.v1', **audit_identity(),
              'wheels': [audit_wheel(w.resolve()) for w in wheels]}
    report['status'] = 'pass' if all(w['status'] == 'pass' for w in report['wheels']) else 'fail'
    report['errors'] = []
    if args.require_matrix:
        from tools.datoviz_build_backend.binary_audit import POLICY_PATH
        expected = set(json.loads(POLICY_PATH.read_text())['architectures'])
        actual = [w.get('platform_tag') for w in report['wheels']]
        if set(actual) != expected or len(actual) != len(expected):
            report['errors'].append('expected exactly one wheel for each of the six release platforms')
            report['status'] = 'fail'
    args.output_dir.mkdir(parents=True, exist_ok=True)
    (args.output_dir / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    esc = lambda value: html.escape(str(value))
    sections = []
    for wheel in report['wheels']:
        rows = []
        for path, binary in wheel['binaries'].items():
            dependencies = '<br>'.join(esc(d['name']) + ' → ' + esc(d['resolution'])
                for s in binary['slices'] for d in s.get('dependencies', []))
            details = '<details><summary>Architecture and loading metadata</summary><pre>' + esc(json.dumps(binary['slices'], indent=2)) + '</pre></details>'
            authorities = wheel.get('license_coverage', {}).get('binaries', {}).get(path, [])
            if authorities:
                details += '<details><summary>License and notice payloads</summary><pre>'
                details += esc(json.dumps(authorities, indent=2)) + '</pre></details>'
            rows.append(f'<tr><td><code>{esc(path)}</code><br>{esc(binary.get("reason", ""))}{details}</td>'
                        f'<td><code>{esc(binary["sha256"])}</code></td><td>{dependencies}</td></tr>')
        errors = ''.join(f'<li>{esc(e)}</li>' for e in wheel['errors'])
        notices = wheel.get('license_coverage', {})
        notice_scope = '<p>' + esc(notices.get('scope', 'Notice coverage unavailable')) + '</p>'
        if notices.get('static_components'):
            notice_scope += '<details><summary>Static compiler notice coverage</summary><pre>'
            notice_scope += esc(json.dumps(notices['static_components'], indent=2)) + '</pre></details>'
        sections.append(f'<section><h2>{esc(wheel["wheel"]["name"])}</h2><p>{esc(wheel["status"].upper())} · '
            f'<code>{esc(wheel["wheel"]["sha256"])}</code></p><ul>{errors}</ul>'
            f'<div class="table"><table><tr><th>Binary and purpose</th><th>SHA256</th><th>Dependencies</th></tr>{"".join(rows)}</table></div>'
            f'{notice_scope}<p>{esc(wheel["validation_policy"])}</p><p>{esc(wheel["build_configuration_limit"])}</p></section>')
    page = '<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width">'
    page += '<title>Datoviz wheel binary audit</title><style>html{color-scheme:dark}*{box-sizing:border-box;min-width:0}body{font:16px system-ui;background:#10151d;color:#e8edf5;max-width:1400px;margin:auto;padding:20px;overflow-wrap:anywhere}a{color:#7edbd6}section{margin:24px 0;padding:16px;background:#18222e}table{border-collapse:collapse;width:100%}td,th{padding:10px;border:1px solid #42516a;text-align:left;vertical-align:top}.table{overflow-x:auto}code{overflow-wrap:anywhere}pre{white-space:pre-wrap;overflow-wrap:anywhere}</style></head><body>'
    page += f'<h1>Wheel binary audit: {esc(report["status"].upper())}</h1><p><a href="report.json">Complete inventory, architecture slices, loading paths and policy evidence</a></p>'
    page += ''.join(sections) + '</body></html>'
    (args.output_dir / 'index.html').write_text(page)
    print(f'{report["status"]}: {len(wheels)} wheels; {args.output_dir / "report.json"}')
    for wheel in report['wheels']:
        for error in wheel['errors']:
            print(f'{wheel["wheel"]["name"]}: {error}', file=sys.stderr)
    for error in report['errors']:
        print(error, file=sys.stderr)
    return 0 if report['status'] == 'pass' else 1


if __name__ == '__main__':
    raise SystemExit(main())
