import unittest
import tempfile
import os
from pathlib import Path
import runpy
from unittest.mock import Mock, patch

import win32con as c
import win32gui as g

from backend.desktop import Tray
from backend.version import APP_VERSION
from backend.window_icons import TRAY_ICON_PATH, TRAY_UPDATE_ICON_PATH


class TrayTests(unittest.TestCase):
    def run_tray(self, failures, messages, cached_version='', runtime=None, banner=None):
        tray = Tray(Mock(), runtime)
        tray.set_update_version(cached_version)
        icons = Mock()
        icons.u.GetDpiForWindow.return_value = 96
        icons.u.SetTimer.return_value = 1
        icons.load.return_value = 123
        state = {}
        def register(wc):
            state['procedure'] = wc.lpfnWndProc
        def pump():
            for message, wparam in messages:
                if message == 'update':
                    tray.set_update_version(wparam)
                    continue
                if message == 'notification':
                    state['procedure'](42, c.WM_USER+1, wparam, Tray.BALLOON_CLICK)
                    continue
                if message == 'right-click':
                    state['procedure'](42, c.WM_USER+1, 1, c.WM_RBUTTONUP)
                    continue
                state['procedure'](42, message, wparam, 0)
        with patch('backend.desktop.show_update_banner', banner or Mock(return_value=False)), \
             patch('backend.desktop.WindowIcons', return_value=icons), \
             patch.object(g, 'RegisterWindowMessage', return_value=0xc123), \
             patch.object(g, 'RegisterClass', side_effect=register), \
             patch.object(g, 'CreateWindow', return_value=42), \
             patch.object(g, 'FindWindow', return_value=43), \
             patch.object(g, 'PostMessage', side_effect=lambda *args: state['procedure'](*args)), \
             patch.object(g, 'PumpMessages', side_effect=pump), \
             patch.object(g, 'UnregisterClass'), \
             patch.object(g, 'Shell_NotifyIcon') as notify, \
             patch('backend.desktop.logging.exception'):
            def registration(operation, data):
                if operation == g.NIM_MODIFY and data[2]==g.NIF_INFO and failures and failures[0]=='notification':
                    failures.pop(0)
                    raise RuntimeError('notify failed')
                if operation == g.NIM_ADD and failures:
                    fail = failures.pop(0)
                    if fail:
                        raise RuntimeError('Explorer not ready')
            notify.side_effect = registration
            tray._run()
        return tray, icons, notify

    def test_native_banner_once_per_version_across_explorer_and_app_restarts(self):
        def banners(shell):
            return [data for operation,data in (item.args for item in shell.call_args_list)
                    if operation==g.NIM_MODIFY and data[2]==g.NIF_INFO]
        with tempfile.TemporaryDirectory() as runtime:
            events=[('update','9.0.1'),(0xc123,0),('update','9.0.1'),('update',''),
                    ('update','9.0.2'),('notification',2),('notification',1)]
            tray, icons, shell=self.run_tray([],events,runtime=runtime)
            self.assertEqual(len(banners(shell)),2)
            self.assertIn('v9.0.1',banners(shell)[0][8])
            self.assertIn('v9.0.2',banners(shell)[1][8])
            self.assertEqual([item.args[1] for item in icons.load.call_args_list if len(item.args)>1][-1],TRAY_UPDATE_ICON_PATH)
            tray.notify.assert_called_once_with('control.updates')
            tray, icons, shell=self.run_tray([],[('update','9.0.1')],'9.0.2',runtime)
            self.assertEqual(banners(shell),[])
            self.assertEqual([item.args[1] for item in icons.load.call_args_list if len(item.args)>1][-1],TRAY_UPDATE_ICON_PATH)
            self.assertEqual(len(banners(self.run_tray([],[], '9.0.3',runtime)[2])),1)

    def test_large_app_icon_is_independent_of_the_tray_dot(self):
        with tempfile.TemporaryDirectory() as runtime:
            banner = Mock(return_value=True)
            tray, icons, shell = self.run_tray([], [('update', '9.0.1'), (0xc123, 0)], runtime=runtime, banner=banner)
            banner.assert_called_once_with(42, '151500px-menu v9.0.1 已发布', '点击查看更新内容和安装选项', 123)
            icons.load.assert_any_call(32)
            icons.load.assert_any_call(16, TRAY_UPDATE_ICON_PATH)
            self.assertFalse(any(item.args[1][2]==g.NIF_INFO for item in shell.call_args_list if item.args[0]==g.NIM_MODIFY))
            self.assertFalse(tray.error)

    def test_icon_failure_falls_back_to_system_notification(self):
        with tempfile.TemporaryDirectory() as runtime:
            banner = Mock(side_effect=OSError('icon unavailable'))
            tray, _, shell = self.run_tray([], [('update','9.0.2'), (0xc123, 0)], runtime=runtime, banner=banner)
            banners = [item.args[1] for item in shell.call_args_list
                       if item.args[0]==g.NIM_MODIFY and item.args[1][2]==g.NIF_INFO]
            self.assertEqual(len(banners), 1)
            self.assertTrue(banners[0][9] & g.NIIF_INFO)
            self.assertFalse(tray.error)

    def test_failed_notice_leaves_dot_and_retries_at_next_check(self):
        with tempfile.TemporaryDirectory() as runtime:
            tray, icons, shell=self.run_tray([False,'notification'],[('update','9.1.1')],'9.1.1',runtime)
            self.assertFalse(tray.error)
            self.assertEqual([item.args[1] for item in icons.load.call_args_list if len(item.args)>1][-1],TRAY_UPDATE_ICON_PATH)
            self.assertEqual(sum(item.args[0]==g.NIM_MODIFY and item.args[1][2]==g.NIF_INFO for item in shell.call_args_list),2)
            self.assertTrue((Path(runtime)/'update-notifications/9.1.1.json').is_file())
            t,_,n=self.run_tray([], [('update',APP_VERSION),('update','../invalid')],runtime=runtime)
            self.assertFalse(any(item.args[0]==g.NIM_MODIFY and item.args[1][2]==g.NIF_INFO for item in n.call_args_list))

    def test_restart_is_separate_from_quit_and_pause(self):
        with patch.object(g, 'CreatePopupMenu', return_value=101), \
             patch.object(g, 'AppendMenu') as append, patch.object(g, 'DestroyMenu') as destroy, \
             patch.object(g, 'SetForegroundWindow'), patch.object(g, 'TrackPopupMenu', return_value=4):
            tray, _, _ = self.run_tray([], [('right-click', 0)])
        self.assertFalse(tray.error)
        items = [(call.args[2],call.args[3]) for call in append.call_args_list]
        self.assertEqual(items[-2:], [(4,'重启后台'),(2,'完全退出后台')])
        tray.notify.assert_called_once_with('service.restart')
        destroy.assert_called_once_with(101)

    def test_cached_update_live_changes_and_explorer_recovery_keep_version_in_hover(self):
        messages = [('update', '9.0.1'), (0xc123, 0), ('update', '9.0.1'), ('update', '')]
        tray, icons, notify = self.run_tray([], messages, cached_version='9.0.0')
        label = f'151500px-menu v{APP_VERSION}'
        tips = [call.args[1][-1] for call in notify.call_args_list[:-1]]
        self.assertEqual(tips, [label+'\n可更新至 v9.0.0', label+'\n可更新至 v9.0.1',
                                label+'\n可更新至 v9.0.1', label])
        self.assertEqual([call.args for call in icons.load.call_args_list[1:]],
                         [(16, TRAY_UPDATE_ICON_PATH)] * 3 + [(16, TRAY_ICON_PATH)])
        self.assertFalse(tray.error)

    def test_explorer_restart_readds_icon_without_reopening_control(self):
        tray, icons, notify = self.run_tray([], [(0xc123, 0), (0xc123, 0)])
        self.assertEqual([v.args[0] for v in notify.call_args_list], [g.NIM_ADD, g.NIM_MODIFY, g.NIM_MODIFY, g.NIM_DELETE])
        self.assertFalse(tray.error)
        tray.notify.assert_not_called()
        icons.u.SetTimer.assert_not_called()
        icons.close.assert_called_once()

    def test_startup_failure_keeps_pump_and_retry_clears_error(self):
        tray, icons, notify = self.run_tray([True, False], [(c.WM_TIMER, 1)])
        self.assertEqual([v.args[0] for v in notify.call_args_list], [g.NIM_ADD]*2+[g.NIM_DELETE])
        icons.u.SetTimer.assert_called_once_with(42, 1, 1000, None)
        self.assertFalse(tray.error)
        self.assertTrue(tray.ready.is_set())

    def test_retries_are_bounded_and_taskbar_event_can_recover(self):
        messages = [(c.WM_TIMER, 1)]*5+[(0xc123, 0)]
        tray, icons, notify = self.run_tray([True]*6+[False], messages)
        self.assertEqual(icons.u.SetTimer.call_count, 5)
        self.assertEqual([v.args[0] for v in notify.call_args_list], [g.NIM_ADD]*7+[g.NIM_DELETE])
        self.assertFalse(tray.error)

    def test_exhausted_registration_is_reported(self):
        tray, icons, notify = self.run_tray([True]*6, [(c.WM_TIMER, 1)]*5)
        self.assertIn('Explorer not ready', tray.error)
        self.assertEqual(icons.u.SetTimer.call_count, 5)
        self.assertTrue(all(v.args[0] == g.NIM_ADD for v in notify.call_args_list))

    def test_real_shell_registration_recovers_without_restarting_explorer(self):
        check = runpy.run_path(str(Path(__file__).resolve().parents[1]/'tools/check-tray.py'))['check_tray']
        tray = Tray(Mock())
        tray.start()
        try:
            self.assertFalse(tray.error)
            self.assertTrue(check(os.getpid(), recover=True)['registered'])
            g.SendMessage(tray.hwnd, g.RegisterWindowMessage('TaskbarCreated'), 0, 0)
            self.assertFalse(tray.error)
            tray.notify.assert_not_called()
        finally:
            tray.close()
        self.assertFalse(tray.thread.is_alive())
