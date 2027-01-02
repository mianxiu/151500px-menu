import asyncio
import json
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace as NS
from unittest.mock import patch

from backend.com_call import ComCall
from backend.spring_tools import SpringTools


class SpringToolsTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.runtime = Path(folder.name)
        self.ps = NS(Path=str(self.runtime / 'PS'), DoJavaScript=self.script)
        self.flag = True
        self.calls = []
        self.on_read = self.on_write = None
        self.heartbeat = dict(session='session1', photoshop_version='25.5.1', plugin_time_ms=101)
        transport = NS(pending=NS(value=None, error=None), menu_binding=lambda: (None, self.heartbeat))
        self.app = NS(runtime=self.runtime, operation_lock=asyncio.Lock(),
                      stop_event=asyncio.Event(), status_wake=asyncio.Event(),
                      desktop=NS(visible=False), preferences=NS(data={}), uxp=NS(enabled=True),
                      closing=False, updating=False, restart_preparing=False, _dialog_tasks=set(),
                      bridge=NS(busy=False, _queue=[], transport=transport, has_active_operation=lambda: False),
                      photoshop_launcher=NS(active=False), stability=NS(active=False))
        self.status = dict(photoshop=dict(uxp_ready=True, label_session='session1', photoshop_version='25.5.1'),
                           uxp=dict(enabled=True))
        self.controller = SpringTools(self.app)
        host = patch('backend.spring_tools.single_photoshop_identity', return_value=(7, 100))
        self.host = host.start()
        self.addCleanup(host.stop)
        bind = patch.object(ComCall, 'isolated', side_effect=lambda channel, pid: ComCall(channel, lambda: self.ps))
        self.bind = bind.start()
        self.addCleanup(bind.stop)

    def script(self, source):
        self.assertNotIn('activeDocument', source)
        self.assertNotIn('TimingSensitivity', source)
        self.assertIn('value.putBoolean(key,desired)', source)
        self.assertIn('read()!==desired', source)
        self.assertIn('("25",', source)
        desired = json.loads(source.rsplit(',', 1)[1][:-1])
        self.calls.append(desired)
        if desired is None:
            before = self.flag
            if self.on_read:
                self.on_read()
            return 'on' if before else 'off'
        record = json.loads(self.journal().read_text('utf8'))
        self.assertEqual(record['phase'], 'restoring' if desired else 'applying')
        self.assertIs(record['original'], True)
        if self.flag == desired:
            return 'on' if desired else 'off'
        self.flag = desired
        if self.on_write:
            self.on_write()
        return 'set-on' if desired else 'set-off'

    def journal(self):
        return next((self.runtime / 'spring-tools').glob('*.json'))

    async def tick(self):
        self.controller.observe(self.status)
        if self.controller.task:
            await self.controller.task
        return self.controller.state

    async def test_start_late_busy_then_exit(self):
        self.status['photoshop']['uxp_ready'] = False
        await self.tick()
        self.status['photoshop']['uxp_ready'] = True
        self.app.bridge.transport.pending.value = {'id': 1}
        await self.tick()
        self.app.bridge.transport.pending.value = None
        self.assertFalse(self.calls)
        self.assertEqual(await self.tick(), 'active')
        self.assertFalse(self.flag)
        for _ in range(100):
            await self.tick()
        self.assertEqual(self.calls, [None, False])
        record = self.journal()
        await self.controller.close()
        self.assertTrue(self.flag)
        self.assertFalse(record.exists())
        self.assertEqual(self.calls, [None, False, None, True])

    async def test_original_off_no_writes(self):
        self.flag = False
        self.assertEqual(await self.tick(), 'already_off')
        await self.controller.close()
        self.assertEqual(self.calls, [None])
        self.assertFalse(self.flag)

    async def test_pause_and_uxp_disable(self):
        await self.tick()
        for target in (self.app.preferences.data, self.status['uxp']):
            target['enabled'] = False
            self.assertEqual(await self.tick(), 'restored')
            self.assertTrue(self.flag)
            target['enabled'] = True
            self.assertEqual(await self.tick(), 'active')
            self.assertFalse(self.flag)
        await self.controller.close()
        self.assertTrue(self.flag)

    async def test_restart_recovers_confirmed_ownership(self):
        await self.tick()
        record = self.journal().read_bytes()
        self.controller = SpringTools(self.app)
        self.assertEqual(await self.tick(), 'active')
        self.assertEqual(self.journal().read_bytes(), record)
        self.assertEqual(self.calls.count(False), 1)
        await self.controller.close()
        self.assertTrue(self.flag)

    async def test_no_claim_if_changed_before_write(self):
        self.on_read = lambda: setattr(self, 'flag', False)
        self.assertEqual(await self.tick(), 'already_off')
        await self.controller.close()
        self.assertFalse(self.flag)
        self.assertNotIn(True, self.calls)

    async def test_manual_restore_not_overwritten(self):
        await self.tick()
        self.flag = True
        await self.tick()
        await self.controller.close()
        self.assertEqual(self.calls, [None, False, None])
        self.assertTrue(self.flag)

    async def test_changed_session_between_read_and_write(self):
        self.on_read = lambda: self.heartbeat.update(session='other')
        self.assertEqual(await self.tick(), 'deferred')
        self.assertEqual(self.calls, [None])

    async def test_changed_process_never_restored_to_another_host(self):
        await self.tick()
        self.host.return_value = (7, 200)
        await self.controller.close()
        self.assertFalse(self.flag)
        self.assertTrue(self.journal().exists())
        self.assertEqual(self.calls, [None, False])

    async def test_no_replay_when_write_or_restore_result_missing(self):
        for restore in (False, True):
            with self.subTest(restore=restore):
                self.ps.Path += 'x'
                self.controller = SpringTools(self.app)
                self.flag = True
                self.on_write = None
                if restore:
                    await self.tick()
                self.on_write = lambda: (_ for _ in ()).throw(RuntimeError('missing'))
                with self.assertLogs(level='ERROR'):
                    if restore:
                        await self.controller.close()
                    else:
                        await self.tick()
                self.assertEqual(self.controller.state, 'unknown')
                count = len(self.calls)
                self.controller = SpringTools(self.app)
                self.assertEqual(await self.tick(), 'unknown')
                await self.controller.close()
                self.assertEqual(len(self.calls), count)
                for journal in (self.runtime / 'spring-tools').glob('*.json'):
                    self.assertIn(json.loads(journal.read_text('utf8'))['phase'], ('applying', 'restoring'))

    async def test_close_waits_for_start(self):
        self.controller.observe(self.status)
        await self.controller.close()
        self.assertTrue(self.flag)
        self.assertEqual(self.calls, [None, False, None, True])

    async def test_busy_exit_keeps_original_for_a_later_session(self):
        await self.tick()
        self.app.bridge.busy = True
        await self.controller.close()
        self.assertEqual(self.calls, [None, False])
        self.app.bridge.busy = False
        self.controller = SpringTools(self.app)
        self.host.return_value = (77, 200)
        self.status['photoshop']['label_session'] = 'session2'
        self.heartbeat.update(session='session2', plugin_time_ms=210)
        self.assertEqual(await self.tick(), 'active')
        await self.controller.close()
        self.assertTrue(self.flag)

    async def test_different_installation_never_inherits_original(self):
        await self.tick()
        active = self.journal()
        self.ps.Path += '-other'
        self.controller = SpringTools(self.app)
        self.assertEqual(await self.tick(), 'already_off')
        await self.controller.close()
        self.assertFalse(self.flag)
        self.assertTrue(active.exists())

    async def test_corrupt_record_blocks_mutations(self):
        await self.tick()
        record = self.journal()
        record.write_bytes(b'{')
        await self.controller.close()
        self.assertEqual(self.controller.state, 'unknown')
        self.assertEqual(record.read_bytes(), b'{')
        self.assertEqual(self.calls, [None, False])

    async def test_unsupported_setting_never_writes(self):
        self.ps.DoJavaScript = lambda script: 'unsupported'
        self.assertEqual(await self.tick(), 'unsupported')
        await self.tick()
        await self.controller.close()
        self.assertEqual(self.bind.call_count, 1)
        self.assertFalse((self.runtime / 'spring-tools').exists())

    async def test_stale_heartbeat_or_ambiguous_host_never_binds(self):
        self.heartbeat.update(plugin_time_ms=99)
        self.assertEqual(await self.tick(), 'deferred')
        self.controller = SpringTools(self.app)
        self.host.return_value = None
        self.assertEqual(await self.tick(), 'deferred')
        self.bind.assert_not_called()

    async def test_record_failure_before_dispatch_leaves_tools_unchanged(self):
        with patch('backend.spring_tools.atomic_json', side_effect=OSError('storage unavailable')):
            self.assertEqual(await self.tick(), 'deferred')
        self.assertTrue(self.flag)
        self.assertEqual(self.calls, [None])
