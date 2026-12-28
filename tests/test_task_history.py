import asyncio
import json
import os
from pathlib import Path
import tempfile
from threading import Event
import unittest
from unittest.mock import Mock, patch
from backend.tasks import TaskStore
from backend.tasks import TaskCancelled
from backend.photoshop_bridge import PhotoshopBridge


class HistoryTests(unittest.IsolatedAsyncioTestCase):
    def test_history_window_must_retain_at_least_one_row(self):
        for limit in (True,0,-1,2.5):
            with self.assertRaises(ValueError):
                TaskStore(limit=limit)

    async def test_burst_writes_only_the_latest_snapshot_and_close_flushes(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(path=path)
            store.write_delay = store.max_write_delay = 10
            store.on_change = Mock()
            with patch('backend.tasks.os.fsync', wraps=os.fsync) as sync:
                try:
                    task = store.create('color', '标色')
                    store.update(task, 'running')
                    for count in range(20):store.update(task, 'running', progress=count)
                    store.update(task, 'succeeded')
                    self.assertEqual(store.on_change.call_args.args[0]['state'],'succeeded')
                    self.assertFalse(path.exists())
                    sync.assert_not_called()
                finally:
                    await store.close()
                sync.assert_called_once()
            item = json.loads(path.read_text('utf-8'))['items'][0]
            self.assertEqual((item['id'],item['state'],item['progress']),(task,'succeeded',19))

    async def test_background_save_does_not_require_flush_or_an_event_loop(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(path=path)
            store.write_delay, store.max_write_delay = 10, .01
            saved = Event()
            write = store._write
            def record_write(data):
                write(data)
                saved.set()
            store._write = record_write
            try:
                task = await asyncio.to_thread(store.create, 'color', '标色')
                self.assertTrue(await asyncio.to_thread(saved.wait, 2))
                self.assertEqual(json.loads(path.read_text('utf-8'))['items'][0]['id'],task)
            finally:
                await store.close()

    async def test_concurrent_flushes_keep_each_revision_durable(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(path=path)
            store.write_delay = store.max_write_delay = 10
            events = [(Event(),Event()),(Event(),Event())]
            write = store._write
            states = []
            def wait_before_write(data):
                started, release = events[len(states)]
                states.append(data['items'][0])
                started.set()
                if not release.wait(3):raise TimeoutError('Test did not release the writer')
                write(data)
            store._write = wait_before_write
            original = {'document_id':1,'layer_ids':[2]}
            task = store.create('color', '标色', target=original)
            first, second = asyncio.create_task(store.flush()), None
            try:
                self.assertTrue(await asyncio.to_thread(events[0][0].wait, 2))
                original['layer_ids'].append(3)
                store.get(task)['target']['layer_ids'].append(4)
                store.update(task,'running',target={'document_id':2,'layer_ids':[5]})
                second = asyncio.create_task(store.flush())
                events[0][1].set()
                self.assertTrue(await asyncio.to_thread(events[1][0].wait, 2))
                await asyncio.wait_for(first, 2)
                self.assertFalse(second.done())
                item = json.loads(path.read_text('utf-8'))['items'][0]
                self.assertEqual((item['state'],item['target']['layer_ids']),('capturing',[2]))
                events[1][1].set()
                await second
                item = json.loads(path.read_text('utf-8'))['items'][0]
                self.assertEqual((item['state'],item['target']['layer_ids']),('running',[5]))
                self.assertEqual([row['state'] for row in states],['capturing','running'])
            finally:
                for _, release in events:release.set()
                await asyncio.gather(*(request for request in (first,second) if request),return_exceptions=True)
                await store.close()

    async def test_non_persisted_transition_does_not_leak_into_pending_snapshot(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(path=path)
            store.write_delay = store.max_write_delay = 10
            try:
                task = store.create('color', '标色')
                store.update(task,'running',persist=False)
                await store.flush()
                self.assertEqual(store.get(task)['state'],'running')
                self.assertEqual(json.loads(path.read_text('utf-8'))['items'][0]['state'],'capturing')
                store.update(task,'succeeded')
            finally:
                await store.close()
            self.assertEqual(json.loads(path.read_text('utf-8'))['items'][0]['state'],'succeeded')

    async def test_cancelled_wait_does_not_cancel_writer_or_close_barrier(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(path=path)
            started, release = Event(), Event()
            write = store._write
            def wait_before_write(data):
                started.set()
                if not release.wait(3):raise TimeoutError('Test did not release the writer')
                write(data)
            store._write = wait_before_write
            store.create('color', '标色')
            waiting = asyncio.create_task(store.flush())
            try:
                self.assertTrue(await asyncio.to_thread(started.wait, 2))
                waiting.cancel()
                with self.assertRaises(asyncio.CancelledError):await waiting
                self.assertFalse(path.exists())
            finally:
                release.set()
                await store.close()
                await asyncio.gather(waiting,return_exceptions=True)
            self.assertTrue(path.exists())

    async def test_failed_background_publication_preserves_old_history(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(path=path)
            task = store.create('color', '标色')
            await store.flush()
            before = path.read_bytes()
            with patch('backend.tasks.publish_json', side_effect=PermissionError('read handle locked')):
                store.update(task,'running')
                with self.assertRaisesRegex(RuntimeError,'保存失败'):await store.flush()
            self.assertIn('read handle locked',store.snapshot()['persistence_error'])
            self.assertEqual(path.read_bytes(),before)
            self.assertFalse(path.with_suffix('.json.tmp').exists())
            with self.assertRaisesRegex(RuntimeError,'保存失败'):await store.close()

    async def test_menu_guard_runs_after_durable_write_wait(self):
        with tempfile.TemporaryDirectory() as folder:
            bridge=PhotoshopBridge(task_history=Path(folder)/'tasks.json')
            bridge._capture_target=lambda:{'document_id':1,'active_layer_id':2,'layer_ids':[2]}
            bridge._execute=Mock()
            flush=bridge.tasks.flush
            changed=False
            async def save():
                nonlocal changed
                await flush()
                if bridge.tasks.snapshot()['items'][0]['state']=='running':changed=True
            bridge.tasks.flush=save
            async def guard(target):
                if changed:raise TaskCancelled('菜单已重新打开')
            try:
                with self.assertRaises(TaskCancelled):await bridge.execute('color',before_dispatch=guard)
                bridge._execute.assert_not_called()
                self.assertEqual(bridge.tasks.snapshot()['items'][0]['state'],'cancelled')
            finally:
                bridge.tasks.flush=flush
                await bridge.close()

    async def test_restart_keeps_results_and_marks_unfinished_unknown_without_replay(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'tasks.json'
            store = TaskStore(path=path)
            done = store.create('label.red', '红色')
            store.update(done, 'running', target={'document_id':7,'layer_ids':[8]})
            store.update(done, 'succeeded', message='done')
            running = store.create('color', '标色')
            store.update(running, 'running')
            capturing = store.create('color', '读取')
            await store.close()
            restored = TaskStore(path=path)
            self.assertEqual(restored.get(done)['state'], 'succeeded')
            self.assertEqual(restored.get(done)['target']['document_id'], 7)
            for task_id in (running,capturing):
                item = restored.get(task_id)
                self.assertEqual(item['state'], 'result-unknown')
                self.assertTrue(item['restored'])
                elapsed = item['elapsed_ms']
                self.assertEqual(restored.get(task_id)['elapsed_ms'], elapsed)
                with self.assertRaises(ValueError):restored.update(task_id,'running')
            await restored.close()
            again = TaskStore(path=path)
            self.assertEqual(again.get(running)['previous_state'],'running')
            await again.close()

    async def test_corrupt_history_preserved_and_modifying_command_refused(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / 'tasks.json'
            path.write_text('broken', encoding='utf-8')
            bridge = PhotoshopBridge(task_history=path)
            bridge._capture_target = Mock()
            bridge._execute = Mock()
            try:
                with self.assertRaisesRegex(RuntimeError,'读取失败'):await bridge.execute('color')
                bridge._execute.assert_not_called()
                bridge._capture_target.assert_not_called()
                self.assertFalse(bridge.busy)
                self.assertEqual(path.read_text(),'broken')
            finally:
                with self.assertRaises(RuntimeError):await bridge.close()

    async def test_write_failure_prevents_dispatch(self):
        with tempfile.TemporaryDirectory() as folder:
            bridge = PhotoshopBridge(task_history=Path(folder)/'tasks.json')
            bridge.tasks._write = Mock(side_effect=OSError('disk full'))
            target = {'document_id':1, 'active_layer_id':2, 'layer_ids':[2]}
            bridge._capture_target = Mock(return_value=target)
            bridge._execute = Mock()
            try:
                with self.assertRaisesRegex(RuntimeError,'保存失败'):await bridge.execute('color')
                bridge._execute.assert_not_called()
                bridge._capture_target.assert_called_once_with()
                first = bridge.tasks._write.call_args_list[0].args[0]['items'][0]
                self.assertEqual((first['state'], first['target']), ('running', target))
            finally:
                with self.assertRaises(RuntimeError):await bridge.close()

    async def test_pending_identity_survives_churn_restart_and_late_proof(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(limit=2,path=path)
            store.channel='uxp-local-files'
            first=store.create('shape.paint','形状',target={'document_id':17})
            store.update(first,'running')
            second=store.create('gradient.effect','渐变')
            store.update(second,'running')
            store.update(second,'result-unknown',request_id='request-2')
            for _ in range(8):
                task=store.create('color','标色')
                store.update(task,'running')
                store.update(task,'succeeded')
            self.assertEqual(store.get(first)['state'],'running')
            self.assertEqual(store.get(second)['state'],'result-unknown')
            self.assertEqual(len(store.snapshot()['items']),4)
            await store.close()
            restored=TaskStore(limit=2,path=path)
            self.assertEqual(restored.get(first)['state'],'result-unknown')
            self.assertEqual(restored.get(first)['target']['document_id'],17)
            self.assertEqual(restored.get(second)['request_id'],'request-2')
            restored.confirm_uxp_result(second,'failed',error='confirmed failure')
            await restored.close()
            again=TaskStore(limit=2,path=path)
            self.assertEqual(again.get(second)['state'],'failed')
            self.assertEqual(again.get(first)['state'],'result-unknown')
            self.assertEqual(len(again.snapshot()['items']),3)
            await again.close()

    async def test_bounded_history_survives_restart(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder)/'tasks.json'
            store = TaskStore(limit=4,path=path)
            ids=[]
            for _ in range(8):
                task_id=store.create('color','标色');ids.append(task_id)
                store.update(task_id,'running');store.update(task_id,'succeeded')
            await store.close()
            self.assertEqual(len(json.loads(path.read_text(encoding='utf-8'))['items']),4)
            restored=TaskStore(limit=4,path=path)
            self.assertEqual([i['id'] for i in restored.snapshot()['items']],ids[-4:][::-1])
            await restored.close()
