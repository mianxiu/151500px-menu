import asyncio
import json
from pathlib import Path
import tempfile
import threading
import unittest
from types import SimpleNamespace as NS
from unittest.mock import AsyncMock, Mock, patch

from backend.desktop import Desktop
from backend.extension_recovery import ExtensionRecovery, advice, input_fault


class HookReceiptTests(unittest.TestCase):
    def setUp(self):
        d = self.desktop = Desktop.__new__(Desktop)
        d.native_lock = threading.Lock()
        d.native = NS(poll=lambda: None, stdin=Mock())
        d.ready = threading.Event()
        d.ready.set()
        d.hook_repair = None
        d.input_focus = Mock()
        d.input_language = Mock()
        d.window_wake = threading.Event()

    def test_requires_live_host_and_exact_receipt(self):
        d = self.desktop

        def respond(line):
            req = json.loads(line)
            self.assertIs(req['renew_hooks'], True)
            reply = dict(request_id=req['request_id'], attempted=True, ok=True)
            d._hook_receipt(dict(reply, request_id=req['request_id']+1))
            d._hook_receipt(dict(reply, ok=1))
            old, d.native = d.native, object()
            d._hook_receipt(reply)
            d.native = old
            self.assertFalse(d.hook_repair['done'].is_set())
            d._hook_receipt(reply)
            d._hook_receipt(dict(reply, ok=False))

        d.native.stdin.write.side_effect = respond
        self.assertEqual(d.request_hook_renew(), 'renewed')
        d.input_language.wake.set.assert_called_once()
        d.input_focus.refresh.assert_called_once()
        self.assertTrue(d.window_wake.is_set())

    def test_busy_failed_missing_and_late_ack(self):
        d = self.desktop
        for attempted, expected in [(False, 'held'), (True, 'failed')]:
            d.native.stdin.write.side_effect = lambda line: d._hook_receipt(
                dict(request_id=json.loads(line)['request_id'], attempted=attempted, ok=False))
            self.assertEqual(d.request_hook_renew(), expected)
        d.native.stdin.write.side_effect = None
        with patch.object(threading.Event, 'wait', return_value=False):
            self.assertEqual(d.request_hook_renew(), 'unknown')
        self.assertEqual(d.request_hook_renew(), 'unknown')
        self.assertEqual(d.native.stdin.write.call_count, 3)
        d._hook_receipt(dict(request_id=d.hook_repair['id'], attempted=True, ok=True))
        self.assertTrue(d.hook_repair['done'].is_set())
        self.assertFalse(d.window_wake.is_set())
        d.ready.clear()
        self.assertEqual(d.request_hook_renew(), 'offline')


class RecoveryTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = Path(directory.name)
        self.recovery = ExtensionRecovery(self.path)
        self.clock = 0
        self.status = dict(input_diagnostics={'generation': 11, 'state': 'stale'},
                           settings={'enabled': True, 'ime_hook': True}, menu={'ready': True},
                           photoshop={'connected': True, 'uxp_ready': True})
        self.d = NS(hold_active=False, preview_input_guard=None, layer_tab_stage=None,
                    restore_pending=False, input_language=None, photoshop_foreground=False,
                    hook_generation=11, hwnd=1, photoshop_absent=False, window_wake=Mock(),
                    request_hook_renew=Mock(return_value='renewed'),
                    _foreground_summary=Mock(return_value={'process': 'explorer.exe'}))
        self.app = NS(desktop=self.d, preferences=NS(data=self.status['settings']),
                      closing=False, updating=False, restart_preparing=False,
                      check_restart=Mock(), status_wake=asyncio.Event(), clients=set(),
                      control=NS(process=None), restart_backend=AsyncMock())
        for key, value in [('time', NS(monotonic=lambda: self.clock, time=lambda: 1000+self.clock)),
                           ('input_report', Mock(side_effect=lambda d: self.status['input_diagnostics']))]:
            mock = patch('backend.extension_recovery.'+key, value)
            mock.start()
            self.addCleanup(mock.stop)

    async def observe(self, *times):
        for t in times:
            self.clock = t
            await self.recovery.observe(self.app, self.status)

    async def test_preferences_persist_and_fail_closed(self):
        r = self.recovery
        self.assertEqual(r.mode, 'restart')
        for args in [{}, {'mode': 'quit'}, {'mode': 'manual', 'last_restart': 0}]:
            with self.assertRaises(ValueError):
                r.configure(args)
        r.configure({'mode': 'manual'})
        self.assertEqual(ExtensionRecovery(self.path).mode, 'manual')
        await self.observe(0, 10, 90)
        self.d.request_hook_renew.assert_not_called()
        r.path.write_text('broken', 'utf8')
        with self.assertLogs(level='WARNING'):
            self.assertEqual(ExtensionRecovery(self.path).mode, 'manual')
        self.assertEqual(r.path.read_text('utf8'), 'broken')

    async def test_transient_and_reconnect_only_mode(self):
        self.recovery.configure({'mode': 'reconnect'})
        await self.observe(0, 7)
        self.status['input_diagnostics']['state'] = 'reporting'
        await self.observe(9)
        self.status['input_diagnostics']['state'] = 'stale'
        await self.observe(10, 17)
        self.d.request_hook_renew.assert_not_called()
        await self.observe(18, 50, 120)
        self.d.request_hook_renew.assert_called_once()
        self.assertEqual(self.recovery.snapshot(self.status)['result'], 'renewed')
        self.app.restart_backend.assert_not_called()

    async def test_wait_for_interaction_and_unknown_result(self):
        self.recovery.configure({'mode': 'restart'})
        await self.observe(0)
        self.app.check_restart.side_effect = RuntimeError('busy')
        await self.observe(9)
        self.app.check_restart.side_effect = None
        self.d.hold_active = True
        await self.observe(10)
        self.d.hold_active = False
        self.status['photoshop']['uxp_recovery'] = {'active': True}
        self.assertEqual(advice(self.status), 'pending')
        await self.observe(60)
        self.status['photoshop']['uxp_recovery'] = {}
        self.d.input_language = NS(policy=NS(pending={'id': 1}, owned=None), report={})
        await self.observe(70)
        self.d.request_hook_renew.assert_not_called()
        self.d.input_language = None
        self.d.request_hook_renew.return_value = 'unknown'
        await self.observe(80, 85)
        self.assertEqual(self.recovery.result, 'unknown')
        self.d.request_hook_renew.assert_called_once()
        self.app.restart_backend.assert_not_called()

    async def test_idle_escalation_and_persistent_loop_guard(self):
        self.recovery.configure({'mode': 'restart'})
        await self.observe(0, 8, 44)
        self.app.clients.add('web')
        await self.observe(45)
        self.app.clients.clear()
        self.app.control.process = NS(poll=lambda: None)
        await self.observe(46)
        self.app.control.process = None
        self.d.photoshop_foreground = True
        await self.observe(47)
        self.d.photoshop_foreground = False
        self.d._foreground_summary.return_value = {'process': 'Photoshop.exe'}
        await self.observe(48)
        self.app.restart_backend.assert_not_called()
        self.d._foreground_summary.return_value = {'process': 'explorer.exe'}
        with self.assertLogs(level='WARNING'):
            await self.observe(49)
        self.recovery = ExtensionRecovery(self.path)
        await self.observe(50, 59, 110, 710)
        self.app.restart_backend.assert_awaited_once_with()
        self.status['input_diagnostics']['state'] = 'reporting'
        await self.observe(720, 779)
        self.assertEqual(self.recovery.last_restart, 1049)
        await self.observe(780)
        self.assertEqual(ExtensionRecovery(self.path).last_restart, 0)

    async def test_revalidate_before_action(self):
        await self.observe(0)
        self.d.hook_generation += 1
        await self.observe(10)
        self.d.hook_generation -= 1
        await self.observe(11)
        with patch('backend.extension_recovery.input_report', return_value={'state': 'reporting'}):
            await self.observe(21)
        self.d.request_hook_renew.assert_not_called()

    async def test_no_restart_for_permissions_pause_or_uxp(self):
        self.recovery.configure({'mode': 'restart'})
        self.status['input_diagnostics']['integrity'] = {'mismatch': True}
        self.assertEqual(advice(self.status), 'permissions')
        await self.observe(0, 8, 60)
        self.status['input_diagnostics'] = dict(generation=11, state='reporting')
        self.status['photoshop']['uxp_ready'] = False
        self.assertEqual(advice(self.status), 'plugin')
        await self.observe(61, 70, 140)
        self.status['settings']['enabled'] = False
        self.status['menu']['ready'] = False
        self.assertFalse(input_fault(self.status))
        self.assertEqual(advice(self.status), 'paused')
        await self.observe(150, 160, 230)
        self.d.request_hook_renew.assert_not_called()
        self.app.restart_backend.assert_not_called()

    async def test_menu_failure_keeps_input_intact(self):
        self.recovery.configure({'mode': 'reconnect'})
        self.status['input_diagnostics']['state'] = 'reporting'
        self.status['menu']['ready'] = False
        self.d.hwnd = None
        await self.observe(0, 10, 50)
        self.d.window_wake.set.assert_called_once()
        self.d.request_hook_renew.assert_not_called()
        self.app.restart_backend.assert_not_called()

    async def test_native_manager_dispatch_and_real_restart_gate(self):
        from backend.main import Application
        from backend.manager_protocol import ManagerProtocol

        app = self.app = Application.__new__(Application)
        app.extension_recovery = self.recovery
        app.desktop = self.d
        self.d.visible = False
        app.control = NS(process=None)
        app.clients = set()
        app.preferences = NS(data=self.status['settings'])
        app.stop_event = asyncio.Event()
        app.status_wake = asyncio.Event()
        app.operation_lock = asyncio.Lock()
        app.closing = app.updating = app.restart_preparing = app.restart_requested = False
        app.photoshop_launcher = app.stability = NS(active=False, report={})
        app.application_updates = NS(worker=None)
        pending = NS(value=None, error=None)
        app.bridge = NS(busy=False, transport=NS(pending=pending))
        manager = ManagerProtocol(app)
        await manager.request('recovery.configure', {'mode': 'restart'})
        self.assertTrue(app.status_wake.is_set())
        async with app.operation_lock:
            with self.assertRaises(RuntimeError):
                await manager.request('recovery.reconnect', {})
        self.d.request_hook_renew.assert_not_called()
        await self.observe(0, 9)
        self.d.request_hook_renew.assert_called_once()
        pending.value = {'id': 'original'}
        await self.observe(50)
        self.assertFalse(app.restart_requested)
        self.assertEqual(pending.value, {'id': 'original'})
        pending.value = None
        with self.assertLogs(level='WARNING'):
            await self.observe(51)
        self.assertTrue(app.closing and app.restart_requested and app.restart_via_desktop)
        self.assertTrue(ExtensionRecovery(self.path).last_restart)
        await asyncio.wait_for(app.stop_event.wait(), 1)

    async def test_binding_rejection_only_when_in_scope(self):
        self.status['input_diagnostics']['state'] = 'reporting'
        self.status['input_language'] = {'state': 'outside', 'frame_binding': 'rejected'}
        self.assertFalse(input_fault(self.status))
        self.status['input_language']['state'] = 'active'
        self.assertEqual(input_fault(self.status), 'binding')
        self.status['settings']['ime_hook'] = False
        self.assertFalse(input_fault(self.status))
        self.status['input_language']['frame_binding'] = 'pending'
        self.assertEqual(advice(self.status), 'unconfirmed')

    async def test_force_recover_unlocks_orphaned_pending_and_escalates_on_offline(self):
        from backend.main import Application
        from backend.manager_protocol import ManagerProtocol
        from backend.uxp_bridge import UxpBridge

        app = Application.__new__(Application)
        app.extension_recovery = self.recovery
        app.desktop = self.d
        app.desktop.hwnd = 1
        app.desktop.visible = False
        app.preferences = NS(data={'enabled': True})
        app.operation_lock = asyncio.Lock()
        app.closing = app.updating = app.restart_preparing = False
        app.health_audit_report = {'dummy': True}
        app.broadcast = AsyncMock()
        app.dispatch = AsyncMock(return_value={'ok': True})
        app.check_restart = Mock()
        app.status_wake = asyncio.Event()
        app.restart_backend = AsyncMock(return_value={'message': '正在通过桌面重新启动后台'})
        app._sync_running_photoshop_com = Mock(return_value='Adobe Photoshop 2023')

        bridge = UxpBridge.__new__(UxpBridge)
        bridge.busy = False
        bridge.transport = NS(pending=NS(value={'task_id': 't1'}, error=''))
        bridge.has_active_operation = Mock(return_value=False)
        bridge.reconcile_result = AsyncMock(return_value={'active': True, 'session_current': False, 'state': 'unknown'})
        bridge.dismiss_pending = AsyncMock(return_value={'active': False})
        app.bridge = bridge

        with patch('backend.main.input_report', return_value={'integrity': {'mismatch': False}}):
            res = await app.force_recover()
        bridge.dismiss_pending.assert_awaited_once()
        app._sync_running_photoshop_com.assert_called_once_with(force=True)
        self.d.request_hook_renew.assert_called_once()
        self.assertIn('已归档并解锁旧任务锁定', res['message'])
        self.assertIn('已对齐 COM 默认版本', res['message'])
        self.assertIn('已重连快捷键与输入法', res['message'])
        app.restart_backend.assert_not_awaited()

        # When hook host is offline, force_recover escalates to backend restart.
        bridge.transport.pending = NS(value=None, error='')
        self.d.request_hook_renew.return_value = 'offline'
        with patch('backend.main.input_report', return_value={'integrity': {'mismatch': False}}):
            res2 = await app.force_recover()
        self.assertTrue(res2.get('restarting'))
        app.restart_backend.assert_awaited_once()

        # Verify ManagerProtocol accepts recovery.force
        mgr = ManagerProtocol(app)
        app.dispatch = AsyncMock(return_value={'message': 'ok'})
        self.assertEqual(await mgr.request('recovery.force', {}), {'message': 'ok'})

    async def test_auto_maintain_unlocks_orphaned_pending_and_aligns_com(self):
        from backend.main import Application
        from backend.uxp_bridge import UxpBridge

        app = Application.__new__(Application)
        app.closing = app.updating = app.restart_preparing = False
        app.extension_install_state = {'active': False}
        app.preferences = NS(data={'enabled': True})
        app.operation_lock = asyncio.Lock()
        app.photoshop_launcher = NS(active=False)
        app.status_wake = asyncio.Event()
        app._auto_maintain_at = 0.0
        app._sync_running_photoshop_com = Mock(return_value='Adobe Photoshop 2023')

        bridge = UxpBridge.__new__(UxpBridge)
        bridge.busy = False
        bridge.has_active_operation = Mock(return_value=False)
        bridge.reconcile_result = AsyncMock(return_value={'active': True, 'session_current': False})
        bridge.dismiss_pending = AsyncMock(return_value={'active': False})
        app.bridge = bridge

        await app.auto_maintain({'photoshop': {'uxp_recovery': {'active': True}}})
        bridge.reconcile_result.assert_awaited_once()
        bridge.dismiss_pending.assert_awaited_once()
        app._sync_running_photoshop_com.assert_called_once_with()
