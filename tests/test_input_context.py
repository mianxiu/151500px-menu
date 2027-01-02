import hashlib
import os
from pathlib import Path
import sys
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import Mock,patch
from backend.input_context import NativeImeContext, PolicyReadTimeout, _context_library


class NativeContextTransportTests(unittest.TestCase):
    def test_hook_image_reuses_paths_and_preserves_busy_primary(self):
        with tempfile.TemporaryDirectory() as folder:
            cache=Path(folder)
            primary=_context_library(cache,b'one')
            self.assertEqual(_context_library(cache,b'two'),primary)
            replace=os.replace
            def busy(src,dst):
                if dst==primary:
                    error=PermissionError()
                    error.winerror=32
                    raise error
                replace(src,dst)
            with patch('backend.input_context.os.replace',side_effect=busy):
                other=_context_library(cache,b'three')
            self.assertEqual(_context_library(cache,b'three'),other)
            self.assertEqual(primary.read_bytes(),b'two')
            self.assertEqual(other.read_bytes(),b'three')
            self.assertFalse(list(cache.rglob('*.tmp')))

    def test_live_images_are_preserved_and_handoff_slots_are_bounded(self):
        with tempfile.TemporaryDirectory() as folder:
            cache=Path(folder)
            replace=os.replace
            def busy(src,dst):
                if dst.exists():
                    error=PermissionError()
                    error.winerror=5
                    raise error
                replace(src,dst)
            with patch('backend.input_context.os.replace',side_effect=busy):
                paths=[_context_library(cache,value) for value in (b'a',b'b',b'c')]
                self.assertEqual(_context_library(cache,b'c'),paths[2])
                paths.extend(_context_library(cache,value) for value in (b'd',b'e',b'f',b'g',b'h'))
                self.assertEqual([p.parent.name for p in paths[3:]],['quaternary','live-1','live-2','live-3','live-4'])
                self.assertEqual(_context_library(cache,b'h'),paths[7])
                with self.assertRaises(PermissionError):_context_library(cache,b'i')
            self.assertEqual([path.read_bytes() for path in paths],[b'a',b'b',b'c',b'd',b'e',b'f',b'g',b'h'])
            self.assertFalse(list(cache.rglob('*.tmp')))
            self.assertEqual(_context_library(cache,b'i'),paths[0])

    def test_locked_slots_back_off_before_retrying(self):
        value=NativeImeContext(Mock())
        sample={'root':1,'identity':[1,2,'created',3],'state':'unknown'}
        with patch('backend.input_context.time.monotonic',return_value=10) as clock, \
                patch('backend.input_context.resource_root'),patch('backend.input_context.runtime_dir'), \
                patch('backend.input_context._context_library',side_effect=PermissionError()) as stage:
            with self.assertRaises(PermissionError):value.control(sample)
            clock.return_value=14
            with self.assertRaisesRegex(RuntimeError,'稍后自动重试'):value.control(sample)
            self.assertEqual(stage.call_count,1)
            clock.return_value=15
            with self.assertRaises(PermissionError):value.control(sample)
            self.assertEqual(stage.call_count,2)
            self.assertFalse(value.hooks)

    def test_migration_requires_verified_local_archive(self):
        with tempfile.TemporaryDirectory() as folder:
            cache=Path(folder)
            marker=cache/'primary.slot'
            marker.write_text('../other','ascii')
            with self.assertRaises(RuntimeError):_context_library(cache,b'new')
            digest=hashlib.sha256(b'old').hexdigest()
            marker.write_text(digest,'ascii')
            (cache/digest).mkdir()
            archive=cache/digest/'original.dll'
            archive.write_bytes(b'wrong')
            with self.assertRaises(RuntimeError):_context_library(cache,b'new')
            archive.write_bytes(b'old')
            self.assertEqual(_context_library(cache,b'new'),cache/digest/'InputContext.dll')
            replace=os.replace
            def locked(src,dst):
                if dst.parent.name!='primary':
                    error=PermissionError()
                    error.winerror=5
                    raise error
                replace(src,dst)
            with patch('backend.input_context.os.replace',side_effect=locked):
                self.assertEqual(_context_library(cache,b'next'),cache/'primary'/'InputContext.dll')
            def pinned(src,dst):
                if dst.parent.name not in ('handoff','reserve') or dst.exists():
                    error=PermissionError()
                    error.winerror=32
                    raise error
                replace(src,dst)
            with patch('backend.input_context.os.replace',side_effect=pinned):
                handoff=_context_library(cache,b'v2')
                self.assertEqual(handoff,cache/'handoff'/'InputContext.dll')
                self.assertEqual(handoff,_context_library(cache,b'v2'))
                self.assertEqual(_context_library(cache,b'v3'),cache/'reserve'/'InputContext.dll')
                with self.assertRaises(PermissionError):_context_library(cache,b'another')
            self.assertEqual(handoff.read_bytes(),b'v2')
            self.assertEqual((cache/'primary'/'InputContext.dll').read_bytes(),b'next')
            self.assertEqual(archive.read_bytes(),b'old')

    def test_first_hook_error_survives_ctypes_last_error_swap(self):
        value=NativeImeContext(Mock())
        with self.assertRaises(RuntimeError):
            value.control({'root':1,'identity':[1,2,'created',0],'state':'unknown'})
        value.user.SetWindowsHookExW.assert_not_called()
        value.library=SimpleNamespace(_handle=7,InputContextHook=1)
        value.user.SetWindowsHookExW.return_value=0
        with patch('backend.input_context.ctypes.cast',return_value=8),patch('backend.input_context.ctypes.get_last_error',return_value=126):
            with self.assertRaises(OSError) as error:
                value.control({'root':1,'identity':[1,2,'created',3],'state':'unknown'})
        self.assertEqual(error.exception.winerror,126)
        self.assertFalse(value.hooks)

    def test_both_thread_hooks_are_owned_and_partial_install_is_unwound(self):
        import os
        for queued,keyboard in ((0,0),(222,0),(222,444)):
            value=NativeImeContext(Mock())
            value.library=SimpleNamespace(_handle=7,InputContextHook=1,InputContextQueueHook=2,InputContextTabHook=4)
            def published(hwnd,name):
                if name.endswith('Owner.v1'):return os.getpid()
                if name.endswith('Window.v1'):
                    return 123
                return 0
            value.user=SimpleNamespace(SetWindowsHookExW=Mock(side_effect=[111,queued,keyboard]),UnhookWindowsHookEx=Mock(),
                GetPropW=Mock(side_effect=published))
            value.attach=9;sample={'root':1,'identity':[1,2,'created',3],'state':'unknown'}
            with patch('backend.input_context.ctypes.cast',return_value=8),patch('backend.input_context.ctypes.get_last_error',return_value=5),patch('win32gui.SendMessageTimeout'),patch('win32gui.IsWindow',return_value=True),patch('win32gui.GetClassName',return_value='PhotoshopMenu.InputContext.v1'),patch('win32process.GetWindowThreadProcessId',return_value=[3,2]):
                if queued:
                    self.assertEqual(value.control(sample),123)
                    self.assertEqual([(c.args[0],c.args[3]) for c in value.user.SetWindowsHookExW.call_args_list],[(4,3),(3,3),(2,3)])
                    value.extra_hooks[tuple(sample['identity'])]={8:333}
                    value.close();self.assertEqual([c.args[0] for c in value.user.UnhookWindowsHookEx.call_args_list],[111,222]+([444] if keyboard else [])+[333])
                    self.assertEqual(value.extra_hooks,{})
                else:
                    with self.assertRaises(OSError):value.control(sample)
                    value.user.UnhookWindowsHookEx.assert_called_once_with(111)
                self.assertEqual(value.hooks,{})

    def test_only_confirmed_dead_hook_owners_are_retired(self):
        value=self.context()
        old=(1,2,'old',3);live=(4,5,'live',6);current=(7,8,'current',9)
        value.hooks={old:(11,12),live:(21,22),current:(31,32)}
        value.controls={old:10,live:20,current:30};value.frame_bindings={10:9,20:9}
        value.user.UnhookWindowsHookEx=Mock(side_effect=[True,False,True])
        with patch('backend.input_language.process_exited',side_effect=lambda identity:identity==old),patch('backend.input_context.ctypes.get_last_error',return_value=5):
            value.retire_exited_hooks(current)
            self.assertEqual(value.hooks[old],(12,));self.assertEqual(value.controls[old],10)
            value.retire_exited_hooks(current)
        self.assertEqual(set(value.hooks),{live,current});self.assertNotIn(old,value.controls)
        self.assertEqual(value.frame_bindings,{20:9})

    def test_native_profile_command_has_bounded_cold_start_budget(self):
        value=NativeImeContext.__new__(NativeImeContext)
        value.user=SimpleNamespace(GetPropW=Mock(return_value=123));value.message=99
        send=Mock(return_value=(1,35))
        with patch.dict(sys.modules,{'win32gui':SimpleNamespace(SendMessageTimeout=send)}):
            self.assertEqual(value.command(7,2,8),35)
        send.assert_called_once_with(7,99,(123<<8)|2,8,2,1000)

    def context(self):
        value=NativeImeContext.__new__(NativeImeContext)
        value.user=SimpleNamespace(GetPropW=Mock(return_value=123));value.command=Mock(return_value=3)
        value.frame_rejected={};value.extra_hooks={};value.hooks={}
        return value

    def test_tab_binding_without_ime_policy_does_not_issue_ime_commands(self):
        value=self.context();value.control=Mock(return_value=7)
        identity=(1,2,'created',3)
        value.hooks[identity]=(11,12,13)
        value.frame_host=lambda:77;value.sync_frame_binding=Mock(return_value='confirmed')
        result=value.bind_shortcuts({'root':1,'identity':identity,'focus':2})
        self.assertTrue(result['tab_keyboard_hook'])
        self.assertEqual(result['frame_binding'],'confirmed')
        value.command.assert_not_called()

    def test_nonce_mismatch_cannot_change_another_native_lease(self):
        value=self.context()
        with self.assertRaisesRegex(RuntimeError,'会话已变化'):value.send({'ime':1,'context_nonce':456,'wanted':0,'focus':2})
        value.command.assert_not_called()

    def test_synchronous_native_readback_confirms_only_matching_result(self):
        value=self.context();request={'ime':1,'context_nonce':123,'wanted':0,'focus':2,'input_restore':False}
        self.assertEqual(value.send(request)['ime_open'],0)
        value.command.return_value=9;self.assertEqual(value.send(request),{'rejected':True})
        value.command.return_value=0;self.assertIsNone(value.send(request))
        value.command.return_value=21;request.update(wanted=1,input_restore=True)
        self.assertEqual(value.send(request)['state'],'input')

    def test_read_exposes_event_subscription_and_revision_without_mutation(self):
        value=self.context();value.control=Mock(return_value=7);value.command.return_value=99
        sample={'root':1,'identity':[1,2,'created',3],'focus':2,'state':'unknown'}
        value.extra_hooks[tuple(sample['identity'])]={8:333}
        result=value.read(sample)
        self.assertEqual(result['second_channel_threads'],2)
        self.assertEqual(result['ime_open'],0);self.assertTrue(result['native_events'])
        self.assertTrue(result['tsf_disabled']);self.assertEqual(result['context_revision'],123)
        value.command.assert_called_once_with(7,1,2)

    def test_live_policy_read_has_separate_budget_and_preserves_composition(self):
        value=self.context();value.control=Mock(return_value=7)
        sample={'root':1,'identity':[1,2,'created',3],'focus':2,'state':'unknown'}
        value.command.return_value=1|0x100|(1<<35)
        self.assertTrue(value.read(sample,monitor=True)['canvas_composition'])
        value.command.assert_called_once_with(7,1,2,timeout=100)
        value.command.reset_mock()
        error=OSError('timeout');error.winerror=1460
        value.command.side_effect=error
        with self.assertRaises(PolicyReadTimeout) as failed:value.read(sample,monitor=True)
        self.assertEqual(failed.exception.winerror,1460)
        self.assertIs(failed.exception.__cause__,error)
        value.command.assert_called_once_with(7,1,2,timeout=100)
        with self.assertRaises(OSError) as cold:value.read(sample)
        self.assertIs(cold.exception,error)
        value.command.assert_called_with(7,1,2)
        value.control.side_effect=error
        with self.assertRaises(OSError) as attach:value.read(sample,monitor=True)
        self.assertIs(attach.exception,error)
        self.assertEqual(value.command.call_count,2)

    def test_frame_endpoint_binding_is_confirmed_once_and_rebound_after_restart(self):
        value=self.context();value.control=Mock(return_value=7);value.frame_host=lambda:77;value.frame_bindings={}
        import os
        value.user.GetPropW=Mock(side_effect=lambda window,name:os.getpid() if name.endswith('Owner.v1') else
            1 if name.endswith('Root.v1') else 77 if name.endswith(('FrameKey.Host.v1','Tab.EditHost.v2')) else 123)
        value.read({'root':1,'identity':[1,2,'created',3],'focus':2,'state':'unknown'});value.read({'root':1,'identity':[1,2,'created',3],'focus':2,'state':'unknown'})
        self.assertEqual([c.args for c in value.command.call_args_list],[(7,9,77),(7,1,2),(7,1,2)])
        value.frame_host=lambda:88
        rejected=value.read({'root':1,'identity':[1,2,'created',3],'focus':2,'state':'unknown'})
        self.assertEqual((rejected['frame_binding'],rejected['ime']),('rejected',7))
        self.assertEqual(value.frame_bindings[7],77)

    def test_drift_is_repaired_but_rejected_endpoint_backs_off(self):
        import os
        value=self.context();value.frame_host=lambda:77;value.frame_bindings={7:77}
        props={'PhotoshopMenu.FrameKey.Host.v1':77,'PhotoshopMenu.FrameKey.Owner.v1':os.getpid()}
        value.user.GetPropW.side_effect=lambda window,name:props.get(name)
        with patch('backend.input_context.time.monotonic',side_effect=[10,10.1,11.1]):
            self.assertEqual(value.sync_frame_binding(7),'rejected')
            self.assertEqual(value.sync_frame_binding(7),'rejected')
            value.command.assert_called_once_with(7,9,77)
            value.command.side_effect=lambda *args:props.update({'PhotoshopMenu.Tab.EditHost.v2':77})
            self.assertEqual(value.sync_frame_binding(7),'confirmed')
            self.assertEqual(value.command.call_count,2)

    def test_frame_binding_timeout_is_not_republished(self):
        value=self.context();value.control=Mock(return_value=7);value.frame_host=lambda:77;value.frame_bindings={}
        value.command.side_effect=[OSError('timeout'),3,3];value.user.GetPropW.return_value=0
        self.assertEqual(value.read({'root':1,'identity':[1,2,'created',3],'focus':2})['frame_binding'],'pending')
        self.assertEqual(value.frame_bindings[7],('pending',77))
        value.frame_host=lambda:88
        self.assertEqual(value.read({'root':1,'identity':[1,2,'created',3],'focus':2})['ime'],7)
        self.assertEqual([c.args for c in value.command.call_args_list],[(7,9,77),(7,1,2),(7,1,2)])

    def test_reading_or_changed_layout_cannot_renew_unowned_context(self):
        value=self.context();owned={'identity':[1,2,'time',3],'layout':4,'ime':5,'focus':6,'context_nonce':7}
        for sample in ({**owned,'state':'outside'},{**owned,'state':'unknown'},{**owned,'state':'non-input','layout':8},{**owned,'state':'non-input','context_nonce':8}):value.renew(owned,sample)
        value.command.assert_not_called();value.renew(owned,{**owned,'state':'non-input'})
        value.command.assert_called_once_with(5,4,6)
