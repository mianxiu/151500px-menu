from concurrent.futures import ThreadPoolExecutor
import os
import subprocess
from threading import Event
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch
from backend.control_window import ControlWindow, TITLE


@unittest.skipUnless(os.name=='nt','Windows management window')
class ControlWindowTests(unittest.TestCase):
    def test_updates_navigates_only_the_owned_window(self):
        control=ControlWindow('http://localhost')
        control.process=SimpleNamespace(pid=100,poll=Mock(return_value=None))
        control.hwnd=432
        with patch.dict(os.environ,{'PX_MENU_NATIVE_MANAGER_TRIAL':'1'}), patch.object(control,'_owns',return_value=True), \
             patch('win32gui.GetClassName',return_value='151500pxMenuManagerImGui') as cls, \
             patch('win32gui.PostMessage') as post, patch('win32gui.ShowWindow'),patch('win32gui.SetForegroundWindow'):
            control.open()
            post.assert_not_called()
            control.open_updates()
            post.assert_called_once_with(432,0x8081,0,0)
            cls.return_value='WrongClass'
            with self.assertRaises(RuntimeError):control.open_updates()
            self.assertEqual(post.call_count,1)

    def test_same_title_from_other_process_cannot_be_found_or_closed(self):
        control=ControlWindow('http://localhost')
        control.process=SimpleNamespace(pid=100,poll=Mock(return_value=None),wait=Mock())
        def enum(callback,extra):
            callback(21,extra);callback(20,extra)
        with patch('win32gui.EnumWindows',side_effect=enum),patch('win32gui.GetWindowText',return_value=TITLE), \
             patch('win32gui.IsWindow',return_value=True),patch('win32process.GetWindowThreadProcessId',side_effect=lambda hwnd:(0,100 if hwnd==20 else 200)), \
             patch('win32gui.PostMessage') as close:
            self.assertEqual(control._find_window(),20)
            control.hwnd=21;control.close()
            close.assert_not_called()
            control.hwnd=20;control.close()
            close.assert_called_once()

    def test_failed_start_reports_manual_url_without_starting_browser(self):
        manager=Mock()
        control=ControlWindow('http://127.0.0.1:15151',manager=manager)
        with patch.dict(os.environ,{'PX_MENU_NATIVE_MANAGER_TRIAL':'1'}), \
             patch('pathlib.Path.is_file', return_value=True), \
             patch('backend.control_window.subprocess.Popen', return_value=Mock(poll=Mock(return_value=3))) as launch, \
             patch('backend.control_window.threading.Thread') as thread, \
             patch('backend.control_window.webbrowser.open') as browser:
            with self.assertRaisesRegex(RuntimeError, '后台窗口未就绪.*127.0.0.1:15151'):
                control.open('backend-loop')
            arguments=launch.call_args.args[0]
            self.assertTrue(arguments[0].endswith('MenuHost.exe'))
            self.assertEqual(arguments[1:4],['--manager-window','--parent',str(os.getpid())])
            self.assertNotIn(control.url,arguments)
            self.assertEqual(thread.call_args.kwargs['target'],manager.serve)
            self.assertEqual(thread.call_args.kwargs['args'][:2],(control.process,'backend-loop'))
            browser.assert_not_called()

    def test_missing_native_host_reports_manual_url(self):
        control=ControlWindow('http://127.0.0.1:15151',manager=Mock())
        with patch.dict(os.environ,{'PX_MENU_NATIVE_MANAGER_TRIAL':'1'}), \
             patch('pathlib.Path.is_file',return_value=False), \
             patch('backend.control_window.subprocess.Popen') as launch:
            with self.assertRaisesRegex(RuntimeError,'后台窗口组件缺失.*127.0.0.1:15151'):
                control.open('backend-loop')
        launch.assert_not_called()

    def test_default_uses_existing_management_process_without_a_pipe_or_loop(self):
        control=ControlWindow('http://127.0.0.1:15151',manager=Mock())
        with patch.dict(os.environ,{'PX_MENU_NATIVE_MANAGER_TRIAL':'0'}), \
             patch('pathlib.Path.is_file',return_value=True), \
             patch('backend.control_window.subprocess.Popen',return_value=Mock(pid=100,poll=Mock(return_value=None))) as launch, \
             patch('backend.control_window.threading.Thread') as thread, \
             patch.object(control,'_find_window',return_value=20), \
             patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetWindowText',return_value=TITLE), \
             patch('win32process.GetWindowThreadProcessId',return_value=(0,100)), \
             patch('win32gui.ShowWindow') as restore, patch('win32gui.SetForegroundWindow') as focus:
            control.open()
        command=launch.call_args.args[0]
        self.assertTrue(command[0].endswith('ControlHost.exe'))
        self.assertEqual(command[1:],[control.url,str(os.getpid())])
        self.assertEqual(launch.call_args.kwargs['stdin'],subprocess.DEVNULL)
        self.assertEqual(launch.call_args.kwargs['stdout'],subprocess.DEVNULL)
        thread.assert_not_called()
        restore.assert_called_once_with(20,9)
        focus.assert_called_once_with(20)

    def test_open_reuses_and_restores_verified_window(self):
        control=ControlWindow('http://127.0.0.1:15151')
        control.hwnd=20
        control.process=SimpleNamespace(pid=100,poll=Mock(return_value=None))
        with patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetWindowText',return_value=TITLE), \
             patch('win32process.GetWindowThreadProcessId',return_value=(0,100)), \
             patch('win32gui.ShowWindow') as restore,patch('win32gui.SetForegroundWindow') as focus, \
             patch('backend.control_window.subprocess.Popen') as launch:
            control.open()
        launch.assert_not_called()
        restore.assert_called_once_with(20,9)
        focus.assert_called_once_with(20)

    def test_concurrent_opens_share_one_native_process_and_one_pipe(self):
        spawned, release, queued, served = Event(), Event(), Event(), Event()
        child=Mock(pid=100,poll=Mock(return_value=None))
        manager=SimpleNamespace(serve=Mock(side_effect=lambda *args:served.set()))
        control=ControlWindow('http://localhost',manager=manager)

        def launch_process(*args,**kwargs):
            spawned.set()
            self.assertTrue(release.wait(2))
            return child

        def open_again():
            queued.set()
            return control.open('loop')

        with patch.dict(os.environ,{'PX_MENU_NATIVE_MANAGER_TRIAL':'1'}), \
             patch('pathlib.Path.is_file',return_value=True), \
             patch('backend.control_window.subprocess.Popen',side_effect=launch_process) as launch, \
             patch.object(control,'_find_window',return_value=20), \
             patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetWindowText',return_value=TITLE), \
             patch('win32process.GetWindowThreadProcessId',return_value=(0,100)), \
             patch('win32gui.ShowWindow') as show,patch('win32gui.SetForegroundWindow') as focus, \
             ThreadPoolExecutor(max_workers=2) as workers:
            first=workers.submit(control.open,'loop')
            try:
                self.assertTrue(spawned.wait(2))
                second=workers.submit(open_again)
                self.assertTrue(queued.wait(2))
                with self.assertRaises(TimeoutError):
                    second.result(timeout=.05)
                launch.assert_called_once()
            finally:
                release.set()
            self.assertEqual(first.result(timeout=2),second.result(timeout=2))
            self.assertTrue(served.wait(2))
            launch.assert_called_once()
            manager.serve.assert_called_once_with(child,'loop',control.stopping)
            self.assertEqual([call.args for call in show.call_args_list],[(20,9),(20,9)])
            self.assertEqual([call.args for call in focus.call_args_list],[(20,),(20,)])

    def test_reopen_waits_for_owned_close_then_binds_only_replacement_window(self):
        waiting, release, queued = Event(), Event(), Event()
        old=Mock(pid=100,poll=Mock(return_value=None))
        new=Mock(pid=200,poll=Mock(return_value=None))
        control=ControlWindow('http://localhost')
        control.process,control.hwnd=old,20
        original_stop=control.stopping

        def wait_for_exit(*,timeout):
            self.assertEqual(timeout,3)
            waiting.set()
            self.assertTrue(release.wait(2))
            old.poll.return_value=0
            return 0

        def reopen():
            queued.set()
            return control.open()

        old.wait.side_effect=wait_for_exit
        with patch.dict(os.environ,{'PX_MENU_NATIVE_MANAGER_TRIAL':'0'}), \
             patch('pathlib.Path.is_file',return_value=True), \
             patch('backend.control_window.subprocess.Popen',return_value=new) as launch, \
             patch.object(control,'_find_window',return_value=21), \
             patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetWindowText',return_value=TITLE), \
             patch('win32process.GetWindowThreadProcessId',side_effect=lambda hwnd:(0,100 if hwnd==20 else 200)), \
             patch('win32gui.PostMessage') as close,patch('win32gui.ShowWindow') as show, \
             patch('win32gui.SetForegroundWindow') as focus,ThreadPoolExecutor(max_workers=2) as workers:
            closed=workers.submit(control.close)
            try:
                self.assertTrue(waiting.wait(2))
                opened=workers.submit(reopen)
                self.assertTrue(queued.wait(2))
                with self.assertRaises(TimeoutError):
                    opened.result(timeout=.05)
                launch.assert_not_called()
                show.assert_not_called()
            finally:
                release.set()
            closed.result(timeout=2)
            opened.result(timeout=2)
            launch.assert_called_once()
            close.assert_called_once_with(20,0x0010,0,0)
            show.assert_called_once_with(21,9)
            focus.assert_called_once_with(21)
            self.assertTrue(original_stop.is_set())
            self.assertFalse(control.stopping.is_set())
            self.assertIs(control.process,new)
            self.assertEqual(control.hwnd,21)

    def test_unconfirmed_exit_never_reopens_or_reposts_close(self):
        child=Mock(pid=100,poll=Mock(return_value=None))
        child.wait.side_effect=subprocess.TimeoutExpired('management',3)
        control=ControlWindow('http://localhost')
        control.process,control.hwnd=child,20
        with patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetWindowText',return_value=TITLE), \
             patch('win32process.GetWindowThreadProcessId',return_value=(0,100)), \
             patch('win32gui.PostMessage') as close,patch('win32gui.ShowWindow') as show, \
             patch('backend.control_window.subprocess.Popen') as launch:
            control.close()
            with self.assertRaisesRegex(RuntimeError,'正在关闭'):
                control.open()
            control.close()
            self.assertTrue(control.stopping.is_set())
            self.assertIs(control.process,child)
            self.assertEqual(control.hwnd,20)
            close.assert_called_once_with(20,0x0010,0,0)
            launch.assert_not_called()
            show.assert_not_called()

    def test_application_shutdown_refuses_already_queued_open(self):
        app=SimpleNamespace(closing=True,updating=False)
        control=ControlWindow('http://localhost',manager=SimpleNamespace(application=app))
        with patch('backend.control_window.subprocess.Popen') as launch:
            with self.assertRaisesRegex(RuntimeError,'后台正在关闭'):
                control.open()
        launch.assert_not_called()

    def test_shutdown_entered_while_enumerating_cannot_restore_editor(self):
        app=SimpleNamespace(closing=False,updating=False)
        control=ControlWindow('http://localhost',manager=SimpleNamespace(application=app))
        control.process=Mock(pid=100,poll=Mock(return_value=None))

        def find_then_shutdown():
            app.closing=True
            return 20

        with patch.object(control,'_find_window',side_effect=find_then_shutdown), \
             patch('win32gui.ShowWindow') as show,patch('win32gui.SetForegroundWindow') as focus:
            with self.assertRaisesRegex(RuntimeError,'后台正在关闭'):
                control.open()
            show.assert_not_called()
            focus.assert_not_called()

    def test_ownership_checked_again_after_window_enumeration(self):
        control=ControlWindow('http://localhost')
        control.process=Mock(pid=100,poll=Mock(return_value=None))
        for title,owner in ((TITLE,200),('Another native window',100)):
            with self.subTest(title=title,owner=owner), \
                 patch.object(control,'_find_window',return_value=20), \
                 patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetWindowText',return_value=title), \
                 patch('win32process.GetWindowThreadProcessId',return_value=(0,owner)), \
                 patch('win32gui.ShowWindow') as show,patch('win32gui.SetForegroundWindow') as focus:
                with self.assertRaisesRegex(RuntimeError,'后台窗口未就绪'):
                    control.open()
                self.assertIsNone(control.hwnd)
                show.assert_not_called()
                focus.assert_not_called()
