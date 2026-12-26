import asyncio
import json
from pathlib import Path
import tempfile
import threading
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from backend import filter_install as filters


class FilterInstallTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        self.host = root / 'Photoshop/Plug-ins'
        self.host.mkdir(parents=True)
        self.receiver = root / 'UXP/Plugins/External' / (filters.PLUGIN_ID + '_PS')
        self.manager = filters.FilterInstall(root, self.receiver)
        self.index = self.manager.registration.path
        self.index.parent.mkdir(parents=True)
        self.index.write_text('{"plugins":[{"pluginId":"another"}]}', 'utf-8')

    def run_check(self, running=False):
        self.manager.step([self.host], lambda: running)
        return self.manager.state['phase']

    def test_x64_architecture_and_receiver_without_host_gate(self):
        exe = self.host.parent / 'Photoshop.exe'
        exe.write_bytes(b'MZ' + bytes(58) + b'\x40\0\0\0PE\0\0\x64\x86')
        with patch('backend.photoshop_version.exe_version',side_effect=AssertionError('unexpected version check')):
            self.assertEqual(filters.supported_folders([exe]), [self.host.resolve()])
        exe.write_bytes(exe.read_bytes()[:-2] + b'\x4c\x01')
        self.assertEqual(filters.supported_folders([exe]), [])
        manifest = json.loads((filters.BUNDLE / 'uxp/manifest.json').read_bytes())
        self.assertEqual(manifest['host']['minVersion'], '1.0.0')

    def test_closed_host_installs_all_and_open_host_only_checks(self):
        self.assertEqual(self.run_check(True), 'waiting')
        self.assertEqual(list(self.host.iterdir()), [])
        self.assertFalse(self.receiver.exists())
        self.assertEqual(self.run_check(), 'current')
        files = [self.host / n for n in filters.NATIVE] + [self.receiver / n for n in filters.RECEIVER]
        for path in files:
            self.assertEqual(filters.digest(path.name, path.read_bytes()), filters.REVISIONS[path.name][-1])
        before = [p.stat().st_mtime_ns for p in files + [self.index]]
        self.assertEqual(self.run_check(True), 'current')
        self.assertEqual(before, [p.stat().st_mtime_ns for p in files + [self.index]])
        self.assertEqual(json.loads(self.index.read_bytes())['plugins'][0], {'pluginId':'another'})

    def test_known_old_file_updates_and_foreign_file_is_preserved(self):
        name = filters.NATIVE[0]
        path = self.host / name
        path.write_bytes(b'old')
        self.assertEqual(self.run_check(), 'error')
        self.assertEqual(path.read_bytes(), b'old')
        self.assertFalse(self.receiver.exists())
        with patch.dict(filters.REVISIONS, {name:(filters.digest(name, b'old'), *filters.REVISIONS[name])}):
            self.assertEqual(self.run_check(), 'current')

    def test_two_installations_are_reported_separately_even_with_auto_install_off(self):
        self.assertEqual(self.run_check(), 'current')
        second=self.host.parent.parent/'Photoshop 2025'/'Plug-ins'
        second.mkdir(parents=True)
        self.manager.set_enabled(False)
        self.manager.step([self.host,second], lambda:False, inspect_only=True)
        result=self.manager.inspection
        self.assertEqual(result['installation'],'partial')
        self.assertEqual([(host['name'],host['installation']) for host in result['hosts']],
                         [('Photoshop','installed'),('Photoshop 2025','missing')])
        self.assertEqual(list(second.iterdir()),[])

    def test_upgrade_enables_legacy_disabled_filter_once_and_respects_later_choices(self):
        manager = self.manager
        manager.settings.write_text('{"enabled":false,"other":1}', 'utf-8')
        manager.consent_pending.write_text('{"pending":true}', 'utf-8')
        self.assertTrue(manager.enable_after_update())
        self.assertFalse(manager.consent_pending.exists())
        self.assertEqual(manager.read_settings(),
                         {'enabled': True, 'other': 1, 'backend_version': filters.APP_VERSION})
        manager.consent_pending.touch()
        restarted = filters.FilterInstall(manager.settings.parent, self.receiver)
        self.assertTrue(restarted.enable_after_update())
        self.assertTrue(manager.consent_pending.exists())
        restarted.set_enabled(False)
        self.assertFalse(manager.enable_after_update())
        with patch.object(filters, 'APP_VERSION', '0.4.9'):
            self.assertFalse(manager.enable_after_update())
        with patch.object(filters, 'APP_VERSION', '0.5.0'):
            self.assertTrue(manager.enable_after_update())
            self.assertFalse(manager.consent_pending.exists())
            self.assertEqual(self.run_check(True), 'waiting')
            self.assertEqual(self.run_check(), 'current')

    def test_index_collision_rolls_back_and_retry_finishes(self):
        with patch.object(self.manager.registration, 'commit', side_effect=RuntimeError('index changed')):
            self.assertEqual(self.run_check(), 'error')
        self.assertEqual(list(self.host.iterdir()), [])
        self.assertEqual(list(self.receiver.iterdir()), [])
        self.assertEqual(self.run_check(), 'current')

    def test_windows_authorized_copy_uses_selected_native_files(self):
        plan = filters.native_plan([self.host])
        filters.authorize_machine_install(plan, lambda:False)
        self.assertEqual(filters.native_plan([self.host]), [])

    def test_disabled_registration_preserved(self):
        self.run_check()
        record = json.loads(self.index.read_bytes())
        record['plugins'][1]['status'] = 'disabled'
        self.index.write_text(json.dumps(record), 'utf-8')
        (self.host / filters.NATIVE[0]).unlink()
        self.assertEqual(self.run_check(), 'error')
        self.assertFalse((self.host / filters.NATIVE[0]).exists())

    def test_discovery_cannot_install_if_photoshop_exits_during_scan(self):
        with patch.object(filters, 'installed_paths', return_value=[]), \
                patch.object(filters, 'supported_folders', return_value=[self.host]), \
                patch.object(filters, 'photoshop_running', return_value=False):
            self.manager.check(inspect_only=True)
        self.assertEqual(self.manager.state['phase'], 'waiting')
        self.assertFalse(self.receiver.exists())
        self.assertEqual(list(self.host.iterdir()), [])

    def test_denied_temp_creation_returns_after_one_open(self):
        with patch.object(filters.os, 'open', side_effect=PermissionError('access denied')) as create:
            with self.assertRaises(PermissionError):
                filters.create_plugin_temp(self.host / filters.NATIVE[0])
        self.assertEqual(create.call_count, 1)
        self.assertEqual(list(self.host.iterdir()), [])

    def test_cancelled_auto_consent_survives_restart_and_explicit_retry_installs(self):
        create = filters.create_plugin_temp
        def deny_native(path):
            if path.parent == self.host:
                raise PermissionError(13, 'denied', str(path))
            return create(path)
        with patch.object(filters, 'create_plugin_temp', side_effect=deny_native):
            with patch.object(filters, 'authorize_machine_install', side_effect=RuntimeError('cancelled')) as prompt:
                self.assertEqual(self.run_check(), 'permission')
                self.manager = filters.FilterInstall(self.manager.settings.parent, self.receiver)
                self.assertEqual(self.run_check(), 'permission')
                prompt.assert_called_once()
                self.assertFalse(self.receiver.exists())
            self.manager.step([self.host], lambda:False, authorize=True)
        self.assertEqual(self.manager.state['phase'], 'current')
        self.assertFalse(self.manager.consent_pending.exists())
        self.assertFalse(filters.native_plan([self.host]))

    def test_receiver_denial_does_not_prompt_for_machine_access(self):
        create = filters.create_plugin_temp
        def deny_receiver(path):
            if path.parent == self.receiver:
                raise PermissionError(13, 'denied', str(path))
            return create(path)
        with patch.object(filters, 'create_plugin_temp', side_effect=deny_receiver), \
                patch.object(filters, 'authorize_machine_install') as prompt:
            self.assertEqual(self.run_check(), 'permission')
            prompt.assert_not_called()
        self.assertEqual(list(self.host.iterdir()), [])


class FilterSchedulingTest(unittest.IsolatedAsyncioTestCase):
    async def test_invalid_migration_does_not_interrupt_photoshop_start(self):
        from backend.main import Application, UxpBridge
        manager = Mock()
        manager.enable_after_update.side_effect = ValueError('invalid settings')
        app = SimpleNamespace(bridge=Mock(spec=UxpBridge), filter_install=manager,
                              filter_lock=asyncio.Lock(), closing=False)
        await Application.sync_filter(app, force=True)
        self.assertEqual(manager.state['phase'], 'error')
        manager.check.assert_not_called()

    async def test_open_photoshop_scan_leaves_caps_operation_lock_available(self):
        from backend.main import Application, UxpBridge
        started, finish = threading.Event(), threading.Event()
        def scan(*, inspect_only, authorize):
            self.assertTrue(inspect_only)
            started.set()
            self.assertTrue(finish.wait(5))
        manager = Mock(next_check=0, state={'phase':'waiting'}, check=scan)
        app = SimpleNamespace(bridge=Mock(spec=UxpBridge), filter_install=manager,
                              operation_lock=asyncio.Lock(), filter_lock=asyncio.Lock(),
                              uxp=SimpleNamespace(running=lambda: True), closing=False)
        task = asyncio.create_task(Application.sync_filter(app))
        try:
            self.assertTrue(await asyncio.to_thread(started.wait, 3))
            async with asyncio.timeout(1):
                async with app.operation_lock:
                    self.assertFalse(task.done())
        finally:
            finish.set()
            await task

    async def test_closed_host_install_wait_never_owns_caps_lock(self):
        from backend.main import Application, UxpBridge
        started, finish = threading.Event(), threading.Event()
        def check(authorize=False, *, inspect_only=False):
            if not inspect_only:
                started.set()
                self.assertTrue(finish.wait(5))
        manager = Mock(next_check=0, state={'phase':'waiting'}, check=check)
        app = SimpleNamespace(bridge=Mock(spec=UxpBridge), filter_install=manager,
                              operation_lock=asyncio.Lock(), filter_lock=asyncio.Lock(),
                              uxp=SimpleNamespace(running=lambda: False), closing=False,
                              stability=SimpleNamespace(active=False), require_update_idle=Mock())
        task = asyncio.create_task(Application.sync_filter(app))
        try:
            self.assertTrue(await asyncio.to_thread(started.wait, 3))
            self.assertTrue(app.filter_installing)
            async with asyncio.timeout(1):
                async with app.operation_lock:
                    self.assertFalse(task.done())
        finally:
            finish.set()
            await task
        self.assertFalse(app.filter_installing)
