import copy
import unittest

from backend import gradient_map
from backend.capabilities import UxpCapabilities


TARGET = {'session': 'test-session', 'document_id': 2, 'layer_ids': [8], 'active_layer_id': 8}
REVISION = 'map-' + 'a' * 32
BASE = {
    'kind': 'gradient', 'enabled': True, 'method': 'classic',
    'stops': [
        {'location': 0, 'midpoint': 50, 'source': 'userStop', 'rgb': [22, 44, 96]},
        {'location': 4096, 'midpoint': 50, 'source': 'userStop', 'rgb': [244, 216, 138]},
    ],
    'opacity_stops': [{'location': x, 'midpoint': 50, 'opacity': 100} for x in (0, 4096)],
    'options': {'reverse': False, 'dither': False, 'smoothness': 4096},
}


class GradientMapContractTest(unittest.TestCase):
    def setUp(self):
        self.changed = copy.deepcopy(BASE)
        self.changed['stops'][0]['rgb'][0] = 220
        self.payload = {'revision': REVISION, 'history_id': 83, 'baseline': BASE, 'gradient': self.changed}
        self.expected = gradient_map.request_data(self.payload, TARGET, TARGET['session'])

    def test_rejects_unknown_metadata_multi_selection_and_noncolor_edits(self):
        self.assertEqual(self.expected['gradient'], self.changed)
        for change in (
            {**self.payload, 'revision': 'map-shared'},
            {**self.payload, 'baseline': self.changed},
            {**self.payload, 'gradient': {**self.changed, 'options': {**BASE['options'], 'angle': 30}}},
            {**self.payload, 'gradient': {**self.changed, 'options': {**BASE['options'], 'dither': True}}},
            {**self.payload, 'gradient': {**self.changed, 'stops': [{**self.changed['stops'][0], 'midpoint': 40},
                                                                  self.changed['stops'][1]]}},
        ):
            with self.subTest(change=change), self.assertRaises(ValueError):
                gradient_map.request_data(change, TARGET, TARGET['session'])
        with self.assertRaises(ValueError):
            gradient_map.request_data(self.payload, {**TARGET, 'layer_ids': [8, 9]}, TARGET['session'])

    def test_commit_checks_target_normalized_color_and_single_history(self):
        result = {
            'verified': True, 'target': TARGET, 'revision': REVISION, 'gradient': copy.deepcopy(self.changed),
            'before_history': 83, 'after_history': 91, 'previous_history': 83, 'before_count': 4, 'after_count': 5,
        }
        result['gradient']['stops'][0]['rgb'][0] = 56539 / 257
        reply = {'phase': 'completed', 'result': result, 'execution_exit': gradient_map.MODAL_EXIT}
        self.assertTrue(gradient_map.terminal(reply, self.expected))
        for replacement in (
            {'target': {**TARGET, 'document_id': 3}}, {'revision': 'map-'+'b'*32},
            {'before_history': 84}, {'after_history': 83}, {'previous_history': 82}, {'after_count': 6},
            {'gradient': BASE},
        ):
            with self.subTest(replacement=replacement):
                self.assertFalse(gradient_map.terminal({**reply, 'result': {**result, **replacement}}, self.expected))
        self.assertFalse(gradient_map.terminal({**reply, 'execution_exit': {}}, self.expected))
        self.assertFalse(gradient_map.terminal({**reply, 'result_unknown': True}, self.expected))

    def test_rollback_requires_returned_original_and_modal_exit(self):
        exact = {
            'verified': True, 'rollback_verified': True, 'target': TARGET, 'revision': REVISION, 'gradient': BASE,
            'before_history': 83, 'after_history': 83, 'before_count': 4, 'after_count': 4,
        }
        failure = {'phase': 'failed', 'result_unknown': False, 'execution_exit': gradient_map.MODAL_EXIT}
        self.assertTrue(gradient_map.terminal({**failure, 'result': exact}, self.expected))
        self.assertTrue(gradient_map.terminal({**failure, 'not_executed': True}, self.expected))
        self.assertFalse(gradient_map.terminal({**failure, 'not_executed': True, 'execution_exit': {}}, self.expected))
        self.assertFalse(gradient_map.terminal({**failure, 'result': {**exact, 'after_count': 5}}, self.expected))
        self.assertFalse(gradient_map.terminal({**failure, 'result': {**exact, 'gradient': self.changed}}, self.expected))

    def test_only_the_verified_executor_and_explicit_signal_grant_the_capability(self):
        matched = {'photoshop_version': '24.0.1', 'probe_version': '0.3.199', 'gradient_map_commit_available': True}
        self.assertTrue(UxpCapabilities.from_heartbeat(matched).gradient_map_commit)
        self.assertTrue(UxpCapabilities.from_heartbeat({**matched,'photoshop_version':'24.1.0'}).gradient_map_commit)
        for field, value in (
            ('probe_version', '0.3.198'),
            ('gradient_map_commit_available', False), ('gradient_map_commit_available', 1),
        ):
            with self.subTest(field=field):
                self.assertFalse(UxpCapabilities.from_heartbeat({**matched, field: value}).gradient_map_commit)
