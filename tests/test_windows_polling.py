"""Windows polling must not keep a new ctypes type or stale observation per read."""
import ctypes
import os
import unittest
from unittest.mock import Mock, patch

from backend.desktop import process_parent
from backend.panel_context import PanelContext
from backend.process_integrity import parent_process_info
from backend.win32_types import GuiThreadInfo, ProcessEntry32W, process_api


@unittest.skipUnless(os.name == 'nt', 'Windows polling')
class WindowsPollingTests(unittest.TestCase):
    def test_focus_reuses_binding_but_not_buffers_or_results(self):
        detector = PanelContext(None)
        user = Mock()
        buffers = []

        def observe(thread, pointer):
            info = pointer._obj
            self.assertIs(type(info), GuiThreadInfo)
            self.assertEqual(info.cbSize, ctypes.sizeof(GuiThreadInfo))
            self.assertIsNone(info.focus)
            buffers.append(info)
            info.focus = thread * 10
            return thread != 3

        user.GetGUIThreadInfo.side_effect = observe
        with patch('ctypes.WinDLL', return_value=user) as load, patch(
            'win32process.GetWindowThreadProcessId', side_effect=lambda root: (root, 1)
        ):
            for _ in range(32):
                self.assertEqual([detector.focus_window(i) for i in (1, 2, 3)], [10, 20, 0])
        load.assert_called_once_with('user32', use_last_error=True)
        self.assertEqual(len({id(buffer) for buffer in buffers}), 96)
        self.assertIs(user.GetGUIThreadInfo.argtypes[1], ctypes.POINTER(GuiThreadInfo))

    def test_parent_lookups_take_and_close_fresh_snapshots(self):
        process_api.cache_clear()
        self.addCleanup(process_api.cache_clear)
        api = Mock()
        api.CreateToolhelp32Snapshot.side_effect = (21, 22, 23)

        def first(handle, pointer):
            entry = pointer._obj
            self.assertIs(type(entry), ProcessEntry32W)
            self.assertEqual(entry.size, ctypes.sizeof(ProcessEntry32W))
            self.assertEqual(entry.pid, 0)
            entry.pid, entry.parent = 11, handle
            return True

        api.Process32FirstW.side_effect = first
        api.Process32NextW.side_effect = [False, OSError('lost snapshot')]
        with patch('ctypes.WinDLL', return_value=api) as load:
            self.assertEqual(process_parent(11), 21)
            self.assertEqual(parent_process_info(11)['pid'], 22)
            with self.assertRaises(OSError):
                parent_process_info(11)
        load.assert_called_once_with('kernel32', use_last_error=True)
        self.assertEqual([c.args[0] for c in api.CloseHandle.call_args_list], [21, 22, 23])

    def test_warmed_polls_do_not_accumulate_pointer_types(self):
        detector = PanelContext(None)
        cache = getattr(ctypes, '_pointer_type_cache', None)
        if cache is None:
            self.skipTest('No CPython pointer cache')
        with patch('win32process.GetWindowThreadProcessId', lambda root: (0xfffffffe, 1)):
            for i in range(257):
                detector.focus_window(0)
                if i % 32 == 0:
                    process_parent(os.getpid())
                    parent_process_info()
                if i == 0:
                    baseline = set(cache)
            added = [t for t in cache if t not in baseline and getattr(t, '__module__', '').startswith('backend.')]
        self.assertEqual(added, [])
