import os
from pathlib import Path
from tempfile import TemporaryDirectory
from threading import Event, Thread
from unittest import TestCase, skipUnless
from unittest.mock import Mock, patch

from backend import plugin_data_watcher as directory_watch


class PluginDataWatcherTests(TestCase):
    def test_group_receipt_scheduling_is_scoped_and_restores_on_exception(self):
        api=Mock()
        proc=Mock(BELOW_NORMAL_PRIORITY_CLASS=16384,THREAD_PRIORITY_NORMAL=0,THREAD_PRIORITY_ABOVE_NORMAL=1)
        with patch.object(directory_watch,'win32api',api), patch.object(directory_watch,'win32process',proc,create=True):
            for process,thread in ((32,0),(16384,1),(16384,-1)):
                proc.GetPriorityClass.return_value=process
                proc.GetThreadPriority.return_value=thread
                with directory_watch.group_receipt_thread() as changed:
                    self.assertFalse(changed)
            proc.SetThreadPriority.assert_not_called()
            proc.GetThreadPriority.return_value=0
            with self.assertRaisesRegex(RuntimeError,'receipt'):
                with directory_watch.group_receipt_thread() as changed:
                    self.assertTrue(changed)
                    raise RuntimeError('receipt')
            self.assertEqual([c.args for c in proc.SetThreadPriority.call_args_list],
                             [(api.GetCurrentThread(),1),(api.GetCurrentThread(),0)])
            proc.SetThreadPriority.side_effect=OSError('unavailable')
            with directory_watch.group_receipt_thread() as changed:
                self.assertFalse(changed)

    def test_idle_watcher_filters_receipts_but_preserves_explicit_wake_and_fallback(self):
        with TemporaryDirectory() as temp, patch.object(directory_watch,'PluginDataWatcher') as watcher:
            folder=Path(temp)
            source=folder/'layer-context.json'
            source.write_text('initial')
            signal=directory_watch.PluginDataSignal()
            signal.follow(folder,source.name)
            watcher.return_value.wait.side_effect=[True,True,False,True]
            self.assertTrue(signal.wait(.2))
            self.assertFalse(signal.wait(.2))
            source.write_text('changed selection')
            self.assertTrue(signal.wait(.2))
            signal.set()
            self.assertTrue(signal.wait(.2))
            self.assertEqual(watcher.return_value.wait.call_count,4)
            signal.follow(None)
            watcher.return_value.close.assert_called_once()

    def test_fallback_waits_and_consumes_explicit_wake(self):
        with patch.object(directory_watch, 'win32api', None), directory_watch.PluginDataWatcher('unused') as watcher:
            self.assertFalse(watcher.wait(0))
            watcher.wake()
            self.assertTrue(watcher.wait())
            self.assertFalse(watcher.wait(0.001))
            for timeout in (-1, float('inf'), float('nan')):
                with self.subTest(timeout=timeout), self.assertRaises(ValueError):
                    watcher.wait(timeout)
        watcher.wake()
        self.assertFalse(watcher.wait())

    def test_failures_redeliver_a_rescan_then_poll(self):
        notification = Mock()
        notification.wait.side_effect = OSError('watch became unavailable')
        with patch.object(directory_watch, '_open_notification', return_value=notification):
            with directory_watch.PluginDataWatcher('unused') as watcher:
                self.assertTrue(watcher.wait())
                self.assertFalse(watcher.wait(0))
                watcher.wake()
                self.assertTrue(watcher.wait())
        notification.wait.assert_called_once_with(25)
        notification.close.assert_called_once_with()

    def test_close_interrupts_an_active_wait_and_defers_handle_release(self):
        entered, woken, finish = Event(), Event(), Event()

        def wait(_):
            entered.set()
            self.assertTrue(woken.wait(2))
            self.assertTrue(finish.wait(2))
            return True

        notification = Mock(wait=wait, wake=woken.set)
        with patch.object(directory_watch, '_open_notification', return_value=notification):
            watcher = directory_watch.PluginDataWatcher('unused')
        results = []
        reader = Thread(target=lambda: results.append(watcher.wait(8)), daemon=True)
        reader.start()
        try:
            self.assertTrue(entered.wait(1))
            with self.assertRaisesRegex(RuntimeError, 'already has a reader'):
                watcher.wait(0)
            watcher.close()
            self.assertTrue(woken.is_set())
            self.assertFalse(watcher.wait())
            notification.close.assert_not_called()
        finally:
            finish.set()
            watcher.close()
            reader.join(2)
        self.assertEqual(results, [False])
        notification.close.assert_called_once_with()


@skipUnless(os.name == 'nt', 'Requires Windows directory notifications')
class WindowsDirectoryNotificationTests(TestCase):
    def test_unicode_directory_create_replace_and_rearm(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            directory = root / '菜单信箱'
            directory.mkdir()
            published = directory / 'probe-response.json'
            stage = root / 'stage.json'
            with directory_watch.PluginDataWatcher(directory) as watcher:
                self.assertIsNotNone(watcher._notification)
                self.assertFalse(watcher.wait(0))
                for value in ('first', 'replacement', 'newest'):
                    stage.write_text(value, 'utf-8')
                    stage.replace(published)
                    self.assertTrue(watcher.wait(1))
                    self.assertEqual(published.read_text('utf-8'), value)
                    # A create/replace can produce multiple native records.
                    for _ in range(10):
                        if not watcher.wait(0.010):
                            break
                    else:
                        self.fail('Directory notification did not quiesce')

    def test_native_wake_and_close_interrupt_wait(self):
        with TemporaryDirectory() as folder, directory_watch.PluginDataWatcher(folder) as watcher:
            native = watcher._notification
            self.assertIsNotNone(native)
            for signal, expected in ((watcher.wake, True), (watcher.close, False)):
                entered, results = Event(), []
                native_wait = native.wait

                def ready_then_wait(milliseconds):
                    entered.set()
                    return native_wait(milliseconds)

                with patch.object(native, 'wait', side_effect=ready_then_wait):
                    thread = Thread(target=lambda: results.append(watcher.wait(8)), daemon=True)
                    thread.start()
                    self.assertTrue(entered.wait(1))
                    signal()
                    thread.join(2)
                    self.assertEqual(results, [expected])
            self.assertIsNone(watcher._notification)

    def test_second_publish_during_rearm_is_reported(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            directory = root / 'PluginData'
            directory.mkdir()
            published = directory / 'probe-response.json'
            first, newest = root / 'first.json', root / 'newest.json'
            first.write_text('first', 'utf-8')
            newest.write_text('newest', 'utf-8')
            with directory_watch.PluginDataWatcher(directory) as watcher:
                self.assertIsNotNone(watcher._notification)
                first.replace(published)
                rearm = directory_watch.win32api.FindNextChangeNotification

                def publish_then_rearm(handle):
                    newest.replace(published)
                    return rearm(handle)

                with patch.object(directory_watch.win32api, 'FindNextChangeNotification', side_effect=publish_then_rearm):
                    self.assertTrue(watcher.wait(1))
                self.assertEqual(published.read_text('utf-8'), 'newest')
                self.assertTrue(watcher.wait(1))

    def test_missing_directory_falls_back(self):
        with TemporaryDirectory() as folder, directory_watch.PluginDataWatcher(Path(folder) / 'missing') as watcher:
            self.assertIsNone(watcher._notification)
            self.assertFalse(watcher.wait(0))
            watcher.wake()
            self.assertTrue(watcher.wait())

    def test_failed_rearm_releases_native_handles_and_rescans(self):
        with TemporaryDirectory() as folder, directory_watch.PluginDataWatcher(folder) as watcher:
            self.assertIsNotNone(watcher._notification)
            with patch.object(directory_watch.win32api, 'FindNextChangeNotification', side_effect=OSError('rearm failed')):
                (Path(folder) / 'result-test.json').write_text('result', 'utf-8')
                self.assertTrue(watcher.wait(1))
            self.assertIsNone(watcher._notification)
            self.assertFalse(watcher.wait(0))
