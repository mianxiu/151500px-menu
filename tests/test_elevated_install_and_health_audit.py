"""Tests for self-elevated batched extension install and 6-section 100-point health audit."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from backend import canvas_install, elevated_install, filter_install, health_audit
from backend.version import APP_VERSION


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class ElevatedInstallTests(unittest.TestCase):
    def _make_fake_ps(self, root: Path):
        ps_dir = root / 'Adobe Photoshop 2023'
        plugins = ps_dir / 'Plug-ins'
        generator = plugins / 'Generator'
        plugins.mkdir(parents=True)
        generator.mkdir(parents=True)
        ps_exe = ps_dir / 'Photoshop.exe'
        ps_exe.write_bytes(b'MZ-fake-ps')
        return ps_exe, plugins, generator

    def test_execute_job_batches_filter_and_canvas_and_verifies_readback(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ps_exe, plugins, generator = self._make_fake_ps(root)
            canvas_target_dir = generator / canvas_install.PLUGIN_FOLDER

            # Build legitimate filter payload & canvas payloads
            filter_bin = filter_install.BUNDLE / 'bin' / filter_install.NATIVE[0]
            filter_payload = filter_bin.read_bytes()
            canvas_pkg = (canvas_install.BUNDLE / 'package.json').read_bytes()
            conn_payload = json.dumps({'folder': str((root / 'runtime' / 'text-canvas').resolve()), 'token': 'a' * 32}).encode('utf-8')

            stage = root / 'stage'
            stage.mkdir()
            staged_filter = stage / '00-filter.bin'
            staged_pkg = stage / '01-pkg.bin'
            staged_conn = stage / '02-conn.bin'
            staged_filter.write_bytes(filter_payload)
            staged_pkg.write_bytes(canvas_pkg)
            staged_conn.write_bytes(conn_payload)

            job_path = stage / 'job.json'
            result_path = stage / 'result.json'
            job_path.write_text(json.dumps({
                'version': APP_VERSION,
                'result_path': str(result_path),
                'items': [
                    {
                        'kind': 'filter',
                        'name': filter_install.NATIVE[0],
                        'target': str(plugins / filter_install.NATIVE[0]),
                        'before_sha256': None,
                        'payload_sha256': _sha256(filter_payload),
                        'staged': str(staged_filter),
                    },
                    {
                        'kind': 'canvas',
                        'name': 'package.json',
                        'target': str(canvas_target_dir / 'package.json'),
                        'before_sha256': None,
                        'payload_sha256': _sha256(canvas_pkg),
                        'staged': str(staged_pkg),
                    },
                    {
                        'kind': 'canvas',
                        'name': 'connection.json',
                        'target': str(canvas_target_dir / 'connection.json'),
                        'before_sha256': None,
                        'payload_sha256': _sha256(conn_payload),
                        'staged': str(staged_conn),
                    },
                ],
            }), encoding='utf-8')

            code = elevated_install.execute_job(
                job_path,
                running=lambda: False,
                allowed_filter_dirs=[plugins],
                allowed_canvas_dirs=[canvas_target_dir],
            )

            self.assertEqual(code, 0)
            res = json.loads(result_path.read_text('utf-8'))
            self.assertTrue(res['ok'])
            self.assertEqual(res['written'], 3)
            self.assertEqual((plugins / filter_install.NATIVE[0]).read_bytes(), filter_payload)
            self.assertEqual((canvas_target_dir / 'package.json').read_bytes(), canvas_pkg)
            self.assertEqual((canvas_target_dir / 'connection.json').read_bytes(), conn_payload)

    def test_execute_job_rejects_untrusted_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ps_exe, plugins, generator = self._make_fake_ps(root)
            evil_dir = root / 'evil'
            evil_dir.mkdir()
            filter_payload = (filter_install.BUNDLE / 'bin' / filter_install.NATIVE[0]).read_bytes()
            staged = root / 'f.bin'
            staged.write_bytes(filter_payload)
            result_path = root / 'result.json'
            job_path = root / 'job.json'
            job_path.write_text(json.dumps({
                'version': APP_VERSION,
                'result_path': str(result_path),
                'items': [{
                    'kind': 'filter',
                    'name': filter_install.NATIVE[0],
                    'target': str(evil_dir / filter_install.NATIVE[0]),
                    'before_sha256': None,
                    'payload_sha256': _sha256(filter_payload),
                    'staged': str(staged),
                }],
            }), encoding='utf-8')

            code = elevated_install.execute_job(
                job_path,
                running=lambda: False,
                allowed_filter_dirs=[plugins],
                allowed_canvas_dirs=[generator / canvas_install.PLUGIN_FOLDER],
            )

            self.assertNotEqual(code, 0)
            res = json.loads(result_path.read_text('utf-8'))
            self.assertFalse(res['ok'])
            self.assertIn('受信任', res['error'])
            self.assertFalse((evil_dir / filter_install.NATIVE[0]).exists())

    def test_execute_job_rejects_tampered_payload_hash(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ps_exe, plugins, generator = self._make_fake_ps(root)
            tampered = b'not-a-valid-filter-binary'
            staged = root / 'tampered.bin'
            staged.write_bytes(tampered)
            result_path = root / 'result.json'
            job_path = root / 'job.json'
            job_path.write_text(json.dumps({
                'version': APP_VERSION,
                'result_path': str(result_path),
                'items': [{
                    'kind': 'filter',
                    'name': filter_install.NATIVE[0],
                    'target': str(plugins / filter_install.NATIVE[0]),
                    'before_sha256': None,
                    'payload_sha256': _sha256(tampered),
                    'staged': str(staged),
                }],
            }), encoding='utf-8')

            code = elevated_install.execute_job(
                job_path,
                running=lambda: False,
                allowed_filter_dirs=[plugins],
                allowed_canvas_dirs=[generator / canvas_install.PLUGIN_FOLDER],
            )

            self.assertNotEqual(code, 0)
            res = json.loads(result_path.read_text('utf-8'))
            self.assertFalse(res['ok'])
            self.assertFalse((plugins / filter_install.NATIVE[0]).exists())

    def test_execute_job_rejects_when_photoshop_running(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            result_path = root / 'result.json'
            job_path = root / 'job.json'
            job_path.write_text(json.dumps({
                'version': APP_VERSION,
                'result_path': str(result_path),
                'items': [],
            }), encoding='utf-8')
            code = elevated_install.execute_job(job_path, running=lambda: True)
            self.assertNotEqual(code, 0)
            res = json.loads(result_path.read_text('utf-8'))
            self.assertIn('Photoshop', res['error'])

    def test_authorize_batched_install_runs_once_and_cleans_stage(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ps_exe, plugins, generator = self._make_fake_ps(root)
            canvas_dir = generator / canvas_install.PLUGIN_FOLDER
            filter_payload = (filter_install.BUNDLE / 'bin' / filter_install.NATIVE[0]).read_bytes()
            pkg_payload = (canvas_install.BUNDLE / 'package.json').read_bytes()

            launches = []

            def fake_launcher(job_p):
                launches.append(job_p)
                return elevated_install.execute_job(
                    job_p,
                    running=lambda: False,
                    allowed_filter_dirs=[plugins],
                    allowed_canvas_dirs=[canvas_dir],
                )

            elevated_install.authorize_batched_install(
                [
                    ('filter', [(plugins / filter_install.NATIVE[0], None, filter_payload)]),
                    ('canvas', [(canvas_dir / 'package.json', None, pkg_payload)]),
                ],
                running=lambda: False,
                runtime=root / 'runtime',
                launcher=fake_launcher,
            )
            self.assertEqual(len(launches), 1)
            self.assertEqual((plugins / filter_install.NATIVE[0]).read_bytes(), filter_payload)
            self.assertEqual((canvas_dir / 'package.json').read_bytes(), pkg_payload)
            # Staging job folder cleaned up
            self.assertEqual(list((root / 'runtime' / 'elevated-install').iterdir()), [])


class HealthAuditTests(unittest.TestCase):
    def _base_status(self, *, ps_connected=True):
        return {
            'version': APP_VERSION,
            'service': {'pid': 1234, 'version': APP_VERSION, 'integrity': 'medium'},
            'settings': {'enabled': True, 'ime_hook': True},
            'uxp': {
                'installation': 'installed',
                'installed': True,
                'enabled': True,
                'version': '0.3.217',
                'bundled_version': '0.3.217',
                'matches_builtin': True,
                'error': '',
                'registration': {'needs_repair': False},
            },
            'filter_install': {'installation': 'installed', 'phase': 'current'},
            'canvas_install': {'installation': 'installed', 'phase': 'current'},
            'menu': {'ready': True, 'native_hotkeys': True},
            'photoshop': {
                'connected': ps_connected,
                'uxp_ready': ps_connected,
                'photoshop_version': '24.0.1' if ps_connected else None,
                'uxp_version': '0.3.217' if ps_connected else None,
                'capabilities': {'host_supported': True},
            },
            'input_language': {'policy_failures': 0},
            'input_diagnostics': {
                'process_running': True,
                'configuration': {'acknowledged': True},
                'integrity': {'mismatch': False, 'elevated_photoshop': False},
                'hook_blocked': False,
                'slow_external_hook': {'active': False},
                'second_channel_attached': ps_connected,
                'health': {
                    'dedicated_hook_thread': True,
                    'hook_thread_gap_ms': 0,
                    'hook_gap_in_next_ms': 0,
                    'hook_gap_other_ms': 0,
                    'power_throttling_disabled': True,
                },
                'hook_events': [],
            },
        }

    def test_online_all_green_scores_100(self):
        report = health_audit.evaluate_health_audit(
            self._base_status(ps_connected=True),
            hotkey_selftest={'ran': True, 'ok': True, 'duration_ms': 240, 'detail': 'ok'},
            input_context_ok=True,
            menu_exe_ok=True,
        )
        self.assertEqual(report['score'], 100)
        self.assertEqual(report['max_score'], 100)
        self.assertEqual(report['grade'], 'green')
        self.assertTrue(report['all_green'])
        self.assertTrue(report['offline_all_green'])
        self.assertEqual(len(report['sections']), 6)
        self.assertTrue(all(s['status'] == 'green' for s in report['sections']))
        for sec in report['sections']:
            for chk in sec['checks']:
                self.assertEqual(chk['earned'], chk['points'])

    def test_menu_timing_pairs_only_the_same_open_regardless_of_delivery_order(self):
        status=self._base_status(ps_connected=True)
        frame=dict(type='menu.e2e',e2e_ms=16,epoch=7,hook_tick_ms=1000,time_ms=200000)
        data=dict(type='menu.data_ready',data_ready_ms=47,epoch=7,hook_tick_ms=1000,time_ms=200031)
        def detail(events):
            status['input_diagnostics']['hook_events']=events
            sections=health_audit.evaluate_health_audit(status)['sections']
            return next(s for s in sections if s['id']=='menu')['checks'][-1]['detail']
        for pair in ([frame,data],[data,frame]):
            self.assertEqual(detail(pair),'最近首帧提交 16 ms，图层数据就绪 47 ms')
        for invalid in ({'epoch':6},{'hook_tick_ms':997},{'time_ms':100000},{'data_ready_ms':False}):
            self.assertEqual(detail([frame,{**data,**invalid}]),'最近首帧提交 16 ms')
        self.assertEqual(detail([frame,data,dict(type='menu.e2e',e2e_ms=31)]),'最近首帧提交 31 ms')

    def test_offline_photoshop_is_honestly_pending_and_offline_all_green(self):
        report = health_audit.evaluate_health_audit(
            self._base_status(ps_connected=False),
            hotkey_selftest={'ran': True, 'ok': True, 'duration_ms': 180, 'detail': 'ok'},
            input_context_ok=True,
            menu_exe_ok=True,
        )
        self.assertEqual(report['applicable_score'], 82)
        self.assertEqual(report['applicable_max'], 82)
        self.assertEqual(report['score'], 82)
        self.assertFalse(report['all_green'])
        self.assertTrue(report['offline_all_green'])
        self.assertEqual(report['grade'], 'green')
        by_id = {s['id']: s for s in report['sections']}
        self.assertEqual(by_id['photoshop']['status'], 'pending')
        self.assertEqual(by_id['photoshop']['fix_action'], 'photoshop.start')
        self.assertEqual(by_id['ime']['status'], 'green')
        self.assertEqual(by_id['ime']['score'], 7)

    def test_broken_extensions_and_il_mismatch_produce_red_with_fix_actions(self):
        st = self._base_status(ps_connected=False)
        st['uxp']['installation'] = 'invalid'
        st['uxp']['error'] = 'manifest mismatch'
        st['filter_install']['installation'] = 'missing'
        st['input_diagnostics']['integrity'] = {'mismatch': True, 'message': 'Low IL'}
        st['input_diagnostics']['slow_external_hook'] = {'active': True, 'message': 'slow hook'}
        st['input_diagnostics']['events'] = [{'type': 'menu.stall', 'total_ms': 310}]
        report = health_audit.evaluate_health_audit(
            st,
            hotkey_selftest={'ran': True, 'ok': False, 'duration_ms': 100, 'detail': 'failed'},
            input_context_ok=True,
            menu_exe_ok=True,
        )
        self.assertEqual(report['grade'], 'red')
        self.assertFalse(report['all_green'])
        self.assertFalse(report['offline_all_green'])
        by_id = {s['id']: s for s in report['sections']}
        self.assertEqual(by_id['service']['fix_action'], 'service.restart.desktop')
        self.assertEqual(by_id['extensions']['fix_action'], 'extensions.install_all')
        self.assertEqual(by_id['extensions']['status'], 'red')
        self.assertEqual(by_id['hook']['status'], 'red')
        self.assertEqual(by_id['menu']['status'], 'yellow')


class ForceInstallAllTests(unittest.IsolatedAsyncioTestCase):
    async def test_force_install_closes_ps_installs_and_relaunches(self):
        import asyncio
        from types import SimpleNamespace as NS
        from backend.main import Application
        from backend.uxp_bridge import UxpBridge

        app = Application.__new__(Application)
        app.bridge = UxpBridge.__new__(UxpBridge)
        app.bridge.busy = False
        app.extension_install_state = {'active': False, 'phase': 'idle', 'message': ''}
        app.stability = NS(report={})
        app.require_update_idle = mock.Mock()
        app.operation_lock = asyncio.Lock()
        app.filter_lock = asyncio.Lock()
        app.canvas_lock = asyncio.Lock()
        app.filter_installing = False
        app.canvas_installing = False
        app.health_audit_report = {'stale': True}
        app.broadcast = mock.AsyncMock()
        app.dispatch = mock.AsyncMock(return_value={'ok': True})

        ps_running_calls = [True, True, False, False, False, False]
        def fake_running():
            return ps_running_calls.pop(0) if ps_running_calls else False

        app.uxp = NS(
            status=mock.Mock(return_value={'installed': True, 'matches_builtin': True, 'enabled': True, 'error': ''}),
            running=fake_running,
            install=mock.Mock(),
            repair_registration=mock.Mock(),
            set_enabled=mock.Mock(),
        )
        app.filter_install = NS(
            inspection={'installation': 'unsupported'},
            check=mock.Mock(),
            next_check=0,
        )
        app.canvas_install = NS(
            inspection={'installation': 'unsupported'},
            check=mock.Mock(),
            next_check=0,
        )
        app.photoshop_launcher = NS(active=False, start=mock.AsyncMock(return_value={'message': 'started'}))

        with mock.patch('backend.photoshop_launch.request_close_photoshop', return_value=True) as close_ps:
            res = await app.install_all_extensions(force=True, close_photoshop=True, relaunch=True)

        close_ps.assert_called_once()
        app.uxp.install.assert_called_once_with(None, None)
        app.uxp.set_enabled.assert_called_once_with(True)
        app.photoshop_launcher.start.assert_awaited_once_with(True, focus_existing=True)
        self.assertTrue(res['changed'])
        self.assertTrue(res['relaunched'])
        self.assertFalse(app.extension_install_state['active'])


if __name__ == '__main__':
    unittest.main()
