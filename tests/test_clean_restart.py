import asyncio
import json
import tempfile
import time
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import AsyncMock, Mock

from backend.clean_restart import (
    TRANSIENT_UXP_READ_FILES,
    cleanup_transient_state,
    wait_for_pid_exit,
)


class CleanRestartTests(unittest.TestCase):
    def _make_layout(self, base: Path):
        runtime = base / 'runtime'
        runtime.mkdir()
        (runtime / 'settings.json').write_text('{"enabled":true}', encoding='utf-8')
        (runtime / 'paint-history.json').write_text('[]', encoding='utf-8')
        (runtime / 'uxp-config.json').write_text('{"token":"abc"}', encoding='utf-8')
        (runtime / 'service.log').write_text('log', encoding='utf-8')
        (runtime / 'orphan.tmp').write_text('tmp', encoding='utf-8')
        staging = runtime / 'uxp-management' / 'staging' / 'job1'
        staging.mkdir(parents=True)
        (staging / 'manifest.json').write_text('{}', encoding='utf-8')
        backups = runtime / 'uxp-management' / 'backups' / 'b1'
        backups.mkdir(parents=True)
        (backups / 'snapshot.json').write_text('{}', encoding='utf-8')

        storage = base / 'storage'
        plugin_data = storage / '24' / 'External' / 'com.15100px.menu.offline-probe' / 'PluginData'
        plugin_data.mkdir(parents=True)
        for name in TRANSIENT_UXP_READ_FILES:
            (plugin_data / name).write_text('{}', encoding='utf-8')
        (plugin_data / 'probe-last.json').write_text('{"session":"live"}', encoding='utf-8')
        (plugin_data / 'result-0123456789abcdef0123456789abcdef.json').write_text('{}', encoding='utf-8')
        (plugin_data / 'probe-response.json').write_text('{}', encoding='utf-8')
        (plugin_data / 'stale.tmp').write_text('x', encoding='utf-8')
        return runtime, storage, plugin_data

    def test_cleanup_removes_transient_and_preserves_user_and_durable_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            runtime, storage, plugin_data = self._make_layout(Path(tmp))
            now_ms = int(time.time() * 1000)
            (plugin_data / 'probe-request.json').write_text(
                json.dumps({'operation': 'set_label', 'expires_at_ms': now_ms - 5000}),
                encoding='utf-8',
            )
            summary = cleanup_transient_state(runtime, storage, has_pending_write=False, now_ms=now_ms)
            self.assertGreaterEqual(summary['removed_files'], len(TRANSIENT_UXP_READ_FILES) + 3)
            self.assertEqual(summary['removed_dirs'], 1)
            self.assertFalse(summary['preserved_pending'])
            # Transient files cleaned
            for name in TRANSIENT_UXP_READ_FILES:
                self.assertFalse((plugin_data / name).exists())
            self.assertFalse((plugin_data / 'probe-request.json').exists())
            self.assertFalse((plugin_data / 'probe-response.json').exists())
            self.assertFalse((plugin_data / 'stale.tmp').exists())
            self.assertFalse((runtime / 'orphan.tmp').exists())
            self.assertFalse((runtime / 'uxp-management' / 'staging' / 'job1').exists())
            # User settings, logs, backups, heartbeat, durable receipts preserved
            self.assertTrue((runtime / 'settings.json').exists())
            self.assertTrue((runtime / 'paint-history.json').exists())
            self.assertTrue((runtime / 'uxp-config.json').exists())
            self.assertTrue((runtime / 'service.log').exists())
            self.assertTrue((runtime / 'uxp-management' / 'backups' / 'b1' / 'snapshot.json').exists())
            self.assertTrue((plugin_data / 'probe-last.json').exists())
            self.assertTrue((plugin_data / 'result-0123456789abcdef0123456789abcdef.json').exists())

    def test_cleanup_protects_pending_or_unexpired_modifying_request(self):
        with tempfile.TemporaryDirectory() as tmp:
            runtime, storage, plugin_data = self._make_layout(Path(tmp))
            now_ms = int(time.time() * 1000)
            req = plugin_data / 'probe-request.json'
            req.write_text(
                json.dumps({'operation': 'set_label', 'expires_at_ms': now_ms + 15000}),
                encoding='utf-8',
            )
            # Even with has_pending_write=False, an unexpired modifying request is preserved
            cleanup_transient_state(runtime, storage, has_pending_write=False, now_ms=now_ms)
            self.assertTrue(req.exists())
            self.assertTrue((plugin_data / 'probe-response.json').exists())

            # With has_pending_write=True, even an expired request is preserved
            req.write_text(
                json.dumps({'operation': 'set_label', 'expires_at_ms': now_ms - 5000}),
                encoding='utf-8',
            )
            summary = cleanup_transient_state(runtime, storage, has_pending_write=True, now_ms=now_ms)
            self.assertTrue(summary['preserved_pending'])
            self.assertTrue(req.exists())
            self.assertTrue((plugin_data / 'probe-response.json').exists())

    def test_wait_for_pid_exit_handles_zero_and_exited_pid(self):
        self.assertTrue(wait_for_pid_exit(0, timeout=0.1))
        self.assertTrue(wait_for_pid_exit(-1, timeout=0.1))


class CleanRestartDispatchTests(unittest.IsolatedAsyncioTestCase):
    async def test_service_restart_clean_archives_orphaned_pending_and_hides_idle_menu(self):
        from backend.main import Application
        from backend.uxp_bridge import UxpBridge

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bridge = UxpBridge(task_history=root / 'tasks.json', config=root / 'uxp-config.json')
            bridge.transport.pending.value = {'id': 'a' * 32, 'session': 'old-session', 'operation': 'set_label'}
            bridge.transport.pending.matches_disk = Mock(return_value=True)
            bridge.has_active_operation = Mock(return_value=False)
            bridge.can_resume_reconciliation = Mock(return_value=False)
            bridge.reconcile_result = AsyncMock(return_value={'active': True, 'session_current': False, 'state': 'unknown'})

            async def _dismiss():
                bridge.transport.pending.value = None
                bridge.busy = False

            bridge.dismiss_pending = AsyncMock(side_effect=_dismiss)
            bridge.busy = True
            app = Application(15151, runtime=root, bridge=bridge)
            app.desktop = SimpleNamespace(visible=True, hide=Mock())

            def _hide(restore=False):
                app.desktop.visible = False

            app.desktop.hide.side_effect = _hide

            res = await app.dispatch('service.restart.clean', {})
            self.assertIn('彻底清理并重启后台', res['message'])
            app.desktop.hide.assert_called_once_with(restore=False)
            bridge.dismiss_pending.assert_awaited_once()
            self.assertTrue(app.restart_requested and app.restart_via_desktop and app.restart_clean)
            from backend.manager_protocol import ACTIONS
            self.assertIn('service.restart.clean', ACTIONS)
            await bridge.close()


if __name__ == '__main__':
    unittest.main()
