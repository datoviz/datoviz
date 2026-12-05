"""Python selection demos must act once on a logical click, matching C scenarios."""

import importlib
from types import SimpleNamespace

import pytest

CASES = [
    ('picking', '_add_marker_grid'),
    ('selection_pixel', '_add_pixel_grid'),
    ('selection_sphere', '_add_sphere_cluster'),
    ('selection_mesh_instances', '_selection_cube_mesh'),
]


@pytest.fixture(params=CASES, ids=[name for name, _ in CASES])
def demo(request, monkeypatch):
    """Capture the real demo callbacks while replacing native drawing with a selection model."""
    name, constructor = request.param
    module = importlib.import_module('examples.python.gallery.features.' + name)
    ex, dvz = module.ex, module.dvz
    selected, queued, pending, callbacks = set(), [], [], {}
    monkeypatch.setattr(ex, 'scene_panel', lambda: ('scene', 'figure', 'panel'))
    monkeypatch.setattr(ex, 'manual_camera', lambda *args: None)
    monkeypatch.setattr(ex, 'add_visual', lambda *args: None)
    monkeypatch.setattr(module, constructor, lambda *args: None)
    monkeypatch.setattr(ex, 'create_item_selection', lambda *args: selected)
    monkeypatch.setattr(ex, 'create_item_hover', lambda *args: object())
    monkeypatch.setattr(ex, 'figure_to_panel_px', lambda panel, x, y: (x, y) if x >= 0 else None)
    monkeypatch.setattr(ex, 'query_item_hit', lambda query, *args: query.hit)
    monkeypatch.setattr(dvz, 'dvz_selection_clear', lambda selection: selection.clear())
    monkeypatch.setattr(dvz, 'dvz_hover_clear', lambda hover: None)

    def apply(selection, query):
        if query.resolved_id in selection:
            selection.remove(query.resolved_id)
        else:
            selection.add(query.resolved_id)
        return 0

    def queue(panel, x, y, request_id, *args, **kwargs):
        queued.append(request_id)
        pending.append(
            SimpleNamespace(
                request_id=request_id,
                resolved_id=3,
                hit=x < 500 and request_id == module.QUERY_CLICK_ID,
            )
        )

    def poll(scene):
        results = list(pending)
        pending.clear()
        return results

    def capture(scene, figure, title, **kwargs):
        callbacks.update(kwargs)

    monkeypatch.setattr(dvz, 'dvz_selection_apply_query', apply)
    monkeypatch.setattr(ex, 'queue_panel_query', queue)
    monkeypatch.setattr(ex, 'poll_queries', poll)
    monkeypatch.setattr(ex, 'run_with_input_callbacks', capture)
    module.main()

    def send(kind, *, x=10, button=None):
        callbacks['on_pointer'](
            SimpleNamespace(
                type=getattr(dvz, 'DVZ_POINTER_EVENT_' + kind),
                pos=(x, 20),
                button=dvz.DVZ_POINTER_BUTTON_LEFT if button is None else button,
            )
        )
        # Resolve between phases, reproducing the transient select/deselect seen by the user.
        callbacks['on_frame'](None, 0, 0)

    return SimpleNamespace(module=module, dvz=dvz, selected=selected, queued=queued, send=send)


@pytest.mark.parametrize('phases', [('PRESS', 'RELEASE', 'CLICK'), ('PRESS', 'CLICK', 'RELEASE')])
def test_quick_click_toggles_exactly_once(demo, phases):
    """Press plus the synthesized click must retain one selected item."""
    for phase in phases:
        demo.send(phase)
    assert demo.selected == {3}
    assert demo.queued.count(demo.module.QUERY_CLICK_ID) == 1
    for phase in phases:
        demo.send(phase)
    assert not demo.selected
    assert demo.queued.count(demo.module.QUERY_CLICK_ID) == 2


def test_press_drag_and_long_hold_do_not_toggle_selection(demo):
    """Dragging or a hold without a logical click must preserve retained selection."""
    demo.selected.add(3)
    for phase in ['PRESS', 'DRAG_START', 'MOVE', 'DRAG', 'RELEASE', 'DRAG_STOP']:
        demo.send(phase)
    assert demo.selected == {3}
    assert demo.module.QUERY_CLICK_ID not in demo.queued
    demo.send('PRESS')
    demo.send('RELEASE')
    assert demo.selected == {3}


def test_background_clear_requires_a_left_logical_click(demo):
    """Outside presses and right clicks cannot clear retained selection."""
    demo.selected.add(3)
    demo.send('PRESS', x=-1)
    demo.send('CLICK', x=-1, button=demo.dvz.DVZ_POINTER_BUTTON_RIGHT)
    assert demo.selected == {3}
    demo.send('CLICK', x=-1)
    assert not demo.selected
    demo.selected.add(3)
    demo.send('CLICK', x=900)
    assert not demo.selected
