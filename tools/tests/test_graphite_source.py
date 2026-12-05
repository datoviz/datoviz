"""Corresponding-source packets must reject unrelated or altered provider bytes."""

import hashlib
import json
import zipfile

import pytest

from tools.release_wheels import prepare_graphite_source as source


def test_changed_provider_source_is_rejected_before_output(tmp_path):
    rpm = tmp_path / 'source.rpm'
    rpm.write_bytes(b'wrong provider source')
    output = tmp_path / 'output'
    with pytest.raises(ValueError, match='provider checksum'):
        source.prepare(rpm, output)
    assert not output.exists()


def test_packet_retains_exact_source_notices_and_reproducible_receipt(tmp_path, monkeypatch):
    rpm = tmp_path / 'source.rpm'
    rpm.write_bytes(b'verified provider source fixture')
    sha = hashlib.sha256(rpm.read_bytes()).hexdigest()
    monkeypatch.setattr(source, 'SOURCE_SHA256', sha)
    first = source.prepare(rpm, tmp_path / 'first')
    second = source.prepare(rpm, tmp_path / 'second')
    assert first.read_bytes() == second.read_bytes()
    with zipfile.ZipFile(first) as archive:
        assert archive.read(source.SOURCE_NAME) == rpm.read_bytes()
        assert archive.read('graphite2-rpm-LICENSE') == (source.ROOT / 'licenses/runtime/graphite2-rpm-LICENSE').read_bytes()
        assert source.SOURCE_URL.encode() in archive.read('GRAPHITE2-SOURCE.txt')
        receipt = json.loads(archive.read('source.json'))
        assert receipt['source']['sha256'] == sha
        assert receipt['provider_build_ids'] == source.BUILD_IDS
    receipt = json.loads((first.parent / 'graphite-source-packet.json').read_text())
    assert receipt['packet']['sha256'] == hashlib.sha256(first.read_bytes()).hexdigest()
