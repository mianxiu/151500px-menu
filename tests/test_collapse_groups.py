import copy
import json
import tempfile
import time
import unittest
from pathlib import Path
from unittest.mock import Mock

from backend.layer_context import flags, require_menu_target, validate
from backend.settings import DEFAULTS, Settings, follow_prefix, validate as validate_settings
from backend.manager_protocol import SHORTCUTS
from backend.tasks import TaskCancelled
from backend.uxp_bridge import UxpBridge


class CollapseGroupTests(unittest.TestCase):
    def test_shortcut_upgrade_preserves_existing_chords_and_prefix(self):
        self.assertIn('collapseGroups', SHORTCUTS)
        self.assertEqual(DEFAULTS['shortcuts']['collapseGroups'], 'capslock+g')
        for prefix, occupied in [('capslock', False), ('capslock', True), ('space', False)]:
            legacy = copy.deepcopy(DEFAULTS)
            keys = legacy['shortcuts']
            del keys['collapseGroups']
            legacy['shortcut_prefix'] = prefix
            legacy['shortcuts'] = follow_prefix(keys, keys, 'capslock', prefix)
            if occupied:
                legacy['shortcuts']['color'] = prefix+'+g'
            expected = '' if occupied else prefix+'+g'
            self.assertEqual(validate_settings(legacy)['shortcuts']['collapseGroups'], expected)
            with tempfile.TemporaryDirectory() as folder:
                path = Path(folder)/'settings.json'
                path.write_text(json.dumps(legacy), encoding='utf8')
                settings = Settings(path)
                loaded = settings.get()
                self.assertEqual(loaded['shortcuts']['collapseGroups'], expected)
                self.assertEqual(loaded['shortcuts']['color'], legacy['shortcuts']['color'])
                loaded['shortcuts']['collapseGroups'] = ''
                settings.save(loaded)
                self.assertEqual(Settings(path).get()['shortcuts']['collapseGroups'], '')

    def setUp(self):
        self.selection = dict(schema=1, session='s', document_id=3, kind='mixed',
                              layer_ids=[1, 2, 5], mask=0, quick_mask=0, locked=True,
                              same_parent=False, plugin_time_ms=time.time()*1000)
        self.snapshot = validate(dict(self.selection, collapse_group_ids=[11, 21]), 's')

    def test_capability_independent_of_creation_and_sorting(self):
        self.assertEqual(flags(self.snapshot) >> 32, 128)
        require_menu_target(self.snapshot, 'collapseGroups', self.selection)
        for groups in ([], [0], [True], [1, 1], [3, 2], [1, 2, 3, 4], '11'):
            value = validate(dict(self.selection, collapse_group_ids=groups), 's')
            self.assertEqual(flags(value) >> 32, 0)
            with self.assertRaises(TaskCancelled):
                require_menu_target(value, 'collapseGroups', self.selection)

    def test_freeze_group_ids_and_capture_actual_active_layer(self):
        bridge = object.__new__(UxpBridge)
        bridge.focus_guard = None
        bridge.transport = Mock()
        bridge.transport.call.return_value = {'target': dict(session='s', document_id=3,
            layer_ids=[1, 2, 5], active_layer_id=2)}
        bound = bridge._bind_collapse_target(self.snapshot)
        self.assertEqual(bound['active_layer_id'], 2)
        self.assertEqual(bridge._captured_target['collapse_group_ids'], [11, 21])
        with self.assertRaises(TaskCancelled):
            bridge._bind_collapse_target(dict(self.snapshot, layer_ids=[1, 2]))
        bridge.transport.reset_mock()
        single = bridge._bind_collapse_target(dict(self.snapshot, layer_ids=[2], collapse_group_ids=[11]))
        self.assertEqual(single['active_layer_id'], 2)
        self.assertEqual(bridge._captured_target['collapse_group_ids'], [11])
        bridge.transport.call.assert_not_called()
