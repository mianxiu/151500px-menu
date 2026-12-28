import json
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock

from tornado.testing import AsyncHTTPTestCase

from backend.capabilities import UxpCapabilities
from backend.desktop import Desktop
from backend.main import Application
from backend.settings import DEFAULTS
from backend.tasks import TaskStore
from backend.uxp_bridge import UxpBridge


def heartbeat(host, executor='0.3.174', **signals):
    return {'photoshop_version': host, 'probe_version': executor, **signals}


class UxpCapabilityTests(unittest.TestCase):
    def test_install_eligibility_is_independent_of_preview_and_color_tools(self):
        cases = [('23.2.99', True), ('23.3.0', True), ('24.0.1', True), ('25.2', True)]
        for host, admitted in cases:
            with self.subTest(host=host):
                observed = UxpCapabilities.from_heartbeat(heartbeat(host))
                self.assertIs(observed.host_supported, admitted)
                self.assertFalse(observed.redraw_document)
                self.assertFalse(observed.legacy_preview)
                self.assertFalse(observed.extended_label_colors)

    def test_document_redraw_requires_reported_api(self):
        for host, flag, expected in (('23.2.9', True, True), ('23.3.0', True, True), ('24.0.1', True, True),
                                     ('24.1', True, True), ('25.0.0', False, False),
                                     ('25.2.0', None, False), ('26.1', 'true', False)):
            with self.subTest(host=host, flag=flag):
                observed = UxpCapabilities.from_heartbeat(heartbeat(host, document_redraw_available=flag))
                self.assertIs(observed.redraw_document, expected)

    def test_standalone_requires_compatible_executor_and_explicit_capability(self):
        cases = [('23.2.9', '0.3.274', True), ('23.3.0', '0.3.274', True),
                 ('23.5.5', '0.3.273', True), ('23.5.5', '0.3.274', True),
                 ('23.3.0', '0.3.174', True), ('24.0.0', '0.3.43', True), ('24.0.0', '0.3.44', True),
                 ('24.0.1', '0.3.31', False), ('24.0.1', '0.3.32', True), ('24.1.0', '0.3.174', True)]
        for host, executor, expected in cases:
            with self.subTest(host=host, executor=executor):
                state = heartbeat(host, executor, legacy_preview_available=True, document_redraw_available=False)
                self.assertIs(UxpCapabilities.from_heartbeat(state).legacy_preview, expected)
                state['document_redraw_available'] = None
                self.assertFalse(UxpCapabilities.from_heartbeat(state).legacy_preview)

    def test_current_preview_prefers_actual_api_then_confirmed_native_support(self):
        for host in ('23.3.1','23.5.5','24.0.0','24.0.1.112','24.0.2','24.1','25.5.1','30.0'):
            state=heartbeat(host,'0.3.276',document_redraw_available=False,legacy_preview_available=True,
                            native_gradient_view_available=True)
            def caps(**changes):
                return UxpCapabilities.from_heartbeat({**state, **changes})
            self.assertTrue(caps().native_gradient_view,host)
            for flag in (False,1,None):
                self.assertFalse(caps(native_gradient_view_available=flag).native_gradient_view)
            self.assertFalse(caps(document_redraw_available=True).native_gradient_view)
            self.assertTrue(caps(document_redraw_available=True).redraw_document)
            self.assertFalse(caps(document_redraw_available=None).legacy_preview)
            self.assertFalse(caps(legacy_preview_available=False).legacy_preview)
            self.assertFalse(caps(probe_version='0.4.0').native_gradient_view)
            self.assertTrue(caps(photoshop_version='23.2.9').native_gradient_view)

    def test_label_gate_uses_executor_and_advertisement(self):
        cases = [('25.1.0', '0.3.174', True, True), ('25.2.0', '0.3.78', True, False),
                 ('25.2.0', '0.3.79', True, True), ('26.0', '0.3.174', False, False),
                 ('26.0', '0.3.174', 1, False), ('garbage', '0.3.174', True, True)]
        for host, executor, flag, expected in cases:
            with self.subTest(host=host, executor=executor, flag=flag):
                observed = UxpCapabilities.from_heartbeat(heartbeat(host, executor, extended_label_colors=flag))
                self.assertIs(observed.extended_label_colors, expected)

    def test_imaging_api_and_layer_preview_protocol_are_independent(self):
        for version, expected in [('0.3.69', False), ('0.3.70', True)]:
            observed = UxpCapabilities.from_heartbeat(heartbeat('25.0.0', version, layer_preview_available=True))
            public = observed.public_status(ready=True)
            self.assertTrue(public['imaging_get_pixels'])
            self.assertIs(public['layer_pixel_preview'], expected)
        unsupported = UxpCapabilities.from_heartbeat(heartbeat('25.2', '0.4.0', layer_preview_available=True))
        self.assertFalse(unsupported.public_status(ready=True)['imaging_get_pixels'])


class UxpCapabilityApiTests(AsyncHTTPTestCase):
    def get_app(self):
        runtime = self.enterContext(tempfile.TemporaryDirectory())
        bridge = Mock(spec=UxpBridge)
        bridge.transport = Mock(spec_set=['wake_plugin', 'label_palette'])
        bridge.tasks = TaskStore()
        bridge.status = AsyncMock()
        self.app = Application(self.get_http_port(), bridge=bridge, runtime=runtime)
        self.app.uxp.status = Mock(return_value={'enabled': True})
        return self.app

    def test_api_preserves_advertisement_and_reports_current_verified_gates(self):
        from backend.layer_labels import LABEL_COLORS
        status = {'uxp_ready': True, 'uxp_version': '0.3.109', 'photoshop_version': '25.5.1',
                  'document_redraw_available': True, 'extended_label_colors': True, 'layer_preview_available': True}
        palette = [dict(item, source='host-ui-colors') for item in LABEL_COLORS]
        self.app.label_palette.refresh = Mock(return_value=palette)
        self.app.bridge.status.return_value = status
        response = self.fetch('/api/status')
        self.assertEqual(response.code, 200)
        value = json.loads(response.body)['photoshop']
        self.assertTrue(value['extended_label_colors'])
        self.assertTrue(value['capabilities']['extended_label_colors'])
        self.assertTrue(value['capabilities']['redraw_document'])
        self.assertTrue(value['capabilities']['layer_pixel_preview'])
        self.assertFalse(value['capabilities']['gradient_view'])
        self.assertNotIn('capabilities', status)
        palette[-1]['source'] = 'fallback'
        missing = json.loads(self.fetch('/api/status').body)['photoshop']
        self.assertFalse(missing['extended_label_colors'])
        self.assertFalse(missing['capabilities']['extended_label_colors'])

    def test_api_suppresses_actionable_capabilities_when_uxp_execution_is_disabled(self):
        self.app.bridge.status.return_value = {
            'uxp_ready': True, 'uxp_version': '0.3.174', 'photoshop_version': '25.2.0',
            'document_redraw_available': True, 'extended_label_colors': True, 'layer_preview_available': True,
        }
        self.app.uxp.status.return_value = {'enabled': False}
        response = self.fetch('/api/status')
        self.assertEqual(response.code, 200)
        value = json.loads(response.body)['photoshop']
        self.assertFalse(value['uxp_ready'])
        self.assertTrue(value['capabilities']['host_supported'])
        self.assertFalse(any(flag for key, flag in value['capabilities'].items() if key != 'host_supported'))


class UxpCapabilityDesktopTests(unittest.TestCase):
    def test_native_status_receives_matrix_with_compatible_fields_and_deduplicates(self):
        desktop = Desktop('http://localhost', lambda event: None, DEFAULTS)
        sink = Mock()
        desktop.process = SimpleNamespace(poll=lambda: None, stdin=sink)
        snapshot = {'type': 'status', 'data': {'photoshop': {
            'uxp_ready': True, 'extended_label_colors': True, 'uxp_version': '0.3.174',
            'capabilities': {'extended_label_colors': False}, 'private_observation': 'omitted',
            'tool_patterns': ['Leaves', '水纹'],
        }}}
        desktop._send_menu_event(snapshot)
        desktop._send_menu_event(snapshot)
        sink.write.assert_called_once()
        sent = json.loads(sink.write.call_args.args[0])['data']['photoshop']
        self.assertEqual(sent, {'uxp_ready': True, 'extended_label_colors': True, 'uxp_version': '0.3.174',
                                'capabilities': {'extended_label_colors': False}, 'tool_patterns': ['Leaves', '水纹']})
