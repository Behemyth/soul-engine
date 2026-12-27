"""Tests for the native mesh bindings."""

import json
import re
import struct
from concurrent.futures import ThreadPoolExecutor
from importlib.resources import files
from pathlib import Path

import pytest
from soul_engine import EditorSession, MeshData, MeshLoadError, MeshLoadOptions, load_mesh

TRIANGLE = Path(__file__).parents[3] / 'tests' / 'fixtures' / 'triangle.gltf'
VERTEX_COUNT = 3
SCALE = 2.0
EXPECTED_LOADS = 2
LOG_CAPACITY = 4


def test_preview_shaders_are_installed():
    """Keep the mesh preview shaders available outside the build tree."""
    shaders = files('soul_engine').joinpath('shaders')
    for name in ('pbr_mesh.mesh.spv', 'pbr_mesh.fragment.spv'):
        assert shaders.joinpath(name).read_bytes()[:4] == b'\x03\x02\x23\x07'


def test_native_mesh_data():
    """Construct and resize native mesh data."""
    mesh = MeshData()
    assert mesh.vertex_count == 0
    assert not mesh.is_valid()
    mesh.resize(VERTEX_COUNT)
    assert mesh.vertex_count == VERTEX_COUNT
    assert not mesh.is_valid()


def test_load_native_triangle():
    """Compare the bound result with the native triangle fixture."""
    result = load_mesh(TRIANGLE)
    assert result.name == 'triangle'
    assert result.vertex_count == VERTEX_COUNT
    assert result.index_count == VERTEX_COUNT
    assert result.valid
    assert tuple(result.bounds_min) == (0.0, 0.0, 0.0)
    assert tuple(result.bounds_max) == (1.0, 1.0, 0.0)


def test_load_glb(tmp_path: Path):
    """Load a GLB container containing the same embedded mesh."""
    data = TRIANGLE.read_bytes()
    data += b' ' * (-len(data) % 4)
    glb = tmp_path / 'triangle.glb'
    glb.write_bytes(
        struct.pack('<III', 0x46546C67, 2, 20 + len(data))
        + struct.pack('<II', len(data), 0x4E4F534A)
        + data
    )
    assert load_mesh(glb).vertex_count == VERTEX_COUNT


def test_selected_options_change_load_and_reject_invalid_values():
    """Use selected native options to change the loaded bounds."""
    options = MeshLoadOptions()
    options.scale = SCALE
    options.generate_normals = False
    result = load_mesh(TRIANGLE, options)
    assert tuple(result.bounds_max) == (2.0, 2.0, 0.0)
    assert MeshLoadOptions(options).scale == SCALE
    for invalid in (0.0, -1.0, float('nan'), float('inf')):
        with pytest.raises(ValueError, match='Scale must be finite and greater than zero'):
            options.scale = invalid
        assert options.scale == SCALE


def test_load_errors(tmp_path: Path):
    """Report missing, invalid, and out-of-bounds inputs."""
    with pytest.raises(MeshLoadError, match='File not found'):
        load_mesh(tmp_path / 'missing.gltf')
    malformed = tmp_path / 'malformed.gltf'
    malformed.write_text('not glTF', encoding='utf-8')
    with pytest.raises(MeshLoadError, match='Invalid JSON'):
        load_mesh(malformed)

    document = json.loads(TRIANGLE.read_text(encoding='utf-8'))
    document['accessors'][0]['count'] = 999999999
    malformed.write_text(json.dumps(document), encoding='utf-8')
    with pytest.raises(MeshLoadError, match='out of bounds'):
        load_mesh(malformed)


def test_session_telemetry_and_shutdown(tmp_path: Path):
    """Keep native logging and enabled instrumentation in the same session."""
    session = EditorSession(log_capacity=32)
    options = MeshLoadOptions()
    try:
        with pytest.raises(RuntimeError, match='already active'):
            EditorSession()
        assert session.load_mesh(TRIANGLE, options).vertex_count == VERTEX_COUNT
        with pytest.raises(MeshLoadError, match='File not found'):
            session.load_mesh(tmp_path / 'missing.gltf', options)
        snapshot = session.snapshot()
        assert any('Soul editor session started' in line for line in snapshot.logs)
        if snapshot.instrumentation_enabled:
            assert {(metric.outcome, metric.value) for metric in snapshot.metrics} == {
                ('success', 1.0), ('failure', 1.0),
            }
            log_lines = [line for line in snapshot.logs if 'signal=log name=soul.editor.asset.load' in line]
            scopes = [line for line in snapshot.logs if 'signal=scope name=soul.editor.asset.load' in line]
            assert len(log_lines) == len(scopes) == EXPECTED_LOADS
            parent_tokens = {re.search(r'parent=(\d+)', line).group(1) for line in log_lines}
            scope_tokens = {re.search(r'token=(\d+)', line).group(1) for line in scopes}
            assert parent_tokens == scope_tokens
            assert '0' not in parent_tokens
        else:
            assert not snapshot.metrics
            assert not any('signal=' in line for line in snapshot.logs)
    finally:
        session.close()
    session.close()
    with pytest.raises(RuntimeError, match='closed'):
        session.load_mesh(TRIANGLE, options)
    replacement = EditorSession()
    replacement.close()


def test_session_bounded_logs_and_concurrent_snapshots():
    """Bound capture while native asset work and snapshot reads overlap."""
    session = EditorSession(log_capacity=LOG_CAPACITY)
    try:
        with ThreadPoolExecutor(max_workers=2) as pool:
            work = pool.submit(lambda: [session.load_mesh(TRIANGLE, MeshLoadOptions()) for _ in range(10)])
            for _ in range(10):
                assert len(session.snapshot().logs) <= LOG_CAPACITY
            assert all(mesh.valid for mesh in work.result())
        snapshot = session.snapshot()
        if snapshot.instrumentation_enabled:
            assert snapshot.dropped_logs > 0
            assert [(metric.outcome, metric.value) for metric in snapshot.metrics] == [('success', 10.0)]
    finally:
        session.close()


def test_session_selects_only_latest_live_request():
    """Keep the selected native asset after stale work and release it on clear."""
    session = EditorSession()
    options = MeshLoadOptions()
    try:
        first = session.begin_mesh_load()
        second = session.begin_mesh_load()
        scaled = MeshLoadOptions(options)
        scaled.scale = SCALE
        session.load_selected_mesh(TRIANGLE, scaled, second)
        session.load_selected_mesh(TRIANGLE, options, first)
        selected = session.selected_mesh()
        assert selected is not None
        assert tuple(selected.bounds_max) == (2.0, 2.0, 0.0)
        pending = session.begin_mesh_load()
        session.clear_mesh()
        session.load_selected_mesh(TRIANGLE, options, pending)
        assert session.selected_mesh() is None
    finally:
        session.close()
