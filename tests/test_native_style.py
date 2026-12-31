import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

if sys.platform == 'win32':
    from backend.native_style import NativeStyleLock, events


@unittest.skipUnless(sys.platform == 'win32', 'Win32 operation gate')
class NativeStyleTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.lock = NativeStyleLock(self.root)
        self.receipt = dict(executed=True, verified=True, command='copyStyle',
                            last_paste_command='pasteStyle', target={'session': 's'})

    async def test_exclusion_and_unknown_survive_restart(self):
        lock = self.lock
        async with lock:
            self.assertEqual(events.WaitForSingleObject(lock.gate, 0), events.WAIT_TIMEOUT)
        self.assertEqual(events.WaitForSingleObject(lock.gate, 0), events.WAIT_OBJECT_0)
        with self.assertRaises(RuntimeError):
            await lock.acquire()
        events.SetEvent(lock.active)
        self.assertTrue(lock.locked())
        events.ReleaseSemaphore(lock.gate, 1)
        with self.assertRaises(RuntimeError):
            await lock.acquire()
        events.ResetEvent(lock.active)
        self.assertFalse(lock.locked())
        journal = self.root / 'native-style-pending.json'
        journal.write_text('original')
        with self.assertLogs(level='ERROR'):
            restarted = NativeStyleLock(self.root)
        with self.assertRaises(RuntimeError):
            await restarted.acquire()
        self.assertTrue(restarted.locked())
        self.assertEqual(journal.read_text(), 'original')

    @patch('backend.native_style.win32process.GetWindowThreadProcessId', return_value=(1, 7))
    async def test_pure_copy_only_and_revocation(self, _):
        lock = self.lock
        for invalid in (dict(cancelled=True), dict(verified=False), dict(target={'session':'old'}),
                        dict(command='shape.copyFill'), dict(last_paste_command='shape.pasteFillStyle'),
                        dict(text_format=True, last_paste_command='text.format')):
            async with lock:
                lock.copied(12, self.receipt, 's')
            lock.refresh(lambda: ((), 's'), lambda: True)
            self.assertEqual(lock.config['pid'], 7)
            previous = lock.binding[0]
            async with lock:
                lock.copied(12, {**self.receipt, **invalid}, 's')
            self.assertIsNone(lock.config)
            self.assertEqual(events.WaitForSingleObject(previous, 0), events.WAIT_TIMEOUT)
        lock.copied(12, self.receipt, 's')
        lock.refresh(lambda: ((), 's'), lambda: False)
        self.assertIsNone(lock.config)
        lock.refresh(lambda: ((), 'new'), lambda: True)
        self.assertIsNone(lock.binding)

    @patch('backend.native_style.win32process.GetWindowThreadProcessId', return_value=(1, 7))
    async def test_selection_independent_and_session_pinned(self, _):
        lock = self.lock
        lock.refresh(lambda: ((), 's'), lambda: True, 12)
        self.assertIsNone(lock.config)
        self.assertEqual(lock.selection_config['owner'], 12)
        grant = lock.selection
        lock.copied(12, self.receipt, 's')
        lock.refresh(lambda: ((), 's'), lambda: True, 12)
        self.assertNotEqual(grant[1]['grant'], lock.config['grant'])
        lock.revoke()
        self.assertIs(lock.selection, grant)
        lock.next_check = 0
        lock.refresh(lambda: ((), 'new'), lambda: True, 12)
        self.assertEqual(events.WaitForSingleObject(grant[0], 0), events.WAIT_TIMEOUT)
        self.assertEqual(lock.selection_config['session'], 'new')
        lock.refresh(lambda: ((), 'new'), lambda: True, None)
        self.assertIsNone(lock.selection)
        lock.refresh(lambda: ((), 'new'), lambda: True, 14)
        grant = lock.selection
        lock.close()
        lock.refresh(lambda: ((), 'new'), lambda: True, 14)
        self.assertIsNone(lock.selection_config)
        self.assertEqual(events.WaitForSingleObject(grant[0], 0), events.WAIT_TIMEOUT)
