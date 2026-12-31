import io
import os
import struct
import subprocess
import sys
import time
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from backend.com_call import ComCall
from backend.com_worker import (IsolatedApplication, NativeDiagnostics, _receive,
                                _send, _serve, close_idle, retire_stale_idle)
from backend.legacy_preview import UnconfirmedNativeReturn
from backend.uxp_bridge import menu_gradient_view


def launch_fixture(mode):
    # A separate process and real pipes. No Photoshop or desktop input.
    code = """
import os, sys, time
from backend.com_worker import _serve
class FakeHost:
    Path = 'fixture'
    def DoJavaScript(self, script):
        if script == 'lost': os._exit(7)
        if script == 'slow': time.sleep(.45)
        if script == 'error': raise ValueError('private document title')
        return str(os.getpid()) + script
def bind(pid):
    if sys.argv[1] == 'hang': time.sleep(30)
    return FakeHost()
_serve(sys.stdin.buffer, sys.stdout.buffer, bind, lambda pid:(pid,91))
"""
    return subprocess.Popen([getattr(sys, '_base_executable', sys.executable), '-B', '-c', code, mode],
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))


class WorkerTests(unittest.TestCase):
    def setUp(self):
        self.launch = self.enterContext(patch('backend.com_worker._launch', side_effect=lambda:launch_fixture('ok')))
        self.enterContext(patch('backend.uxp_management.photoshop_process_ids', return_value=(17,)))
        self.enterContext(patch('backend.process_integrity.photoshop_identity', return_value=(17,91)))
        self.addCleanup(close_idle)

    def test_blocked_call_has_separate_pid_does_not_replay_and_late_result_survives(self):
        call=ComCall.isolated('native',17)
        child=call.worker.child
        self.assertNotEqual(child.pid,os.getpid())
        job=call.submit(lambda host:host.DoJavaScript('slow'))
        with self.assertRaises(TimeoutError):job.result(.025)
        close_idle()
        self.assertIsNone(child.poll())
        self.assertEqual(call.worker.status()['phase'],'script')
        with self.assertRaises(RuntimeError):ComCall.isolated('native',17)
        self.assertEqual(job.result(3),str(child.pid)+'slow')
        other=ComCall.isolated('native',17)
        self.assertEqual(other.submit(lambda host:host.DoJavaScript('again')).result(3),str(child.pid)+'again')
        self.assertEqual(self.launch.call_count,1)

    def test_stalled_lookup_retires_only_unbound_worker(self):
        process=launch_fixture('hang')
        self.launch.side_effect=lambda:process
        with self.assertRaises(TimeoutError):ComCall.isolated('native',17,timeout=.2)
        process.wait(3)
        self.launch.side_effect=lambda:launch_fixture('ok')
        limit=time.monotonic()+3
        while True:
            try:
                fresh=ComCall.isolated('native',17)
                break
            except RuntimeError:
                if time.monotonic()>=limit:raise
                time.sleep(.01)
        self.assertEqual(fresh.submit(lambda host:host.Path).result(3),'fixture')
        self.assertNotEqual(fresh.worker.child.pid,process.pid)

    def test_lost_response_and_exception_never_rebind_or_leak_source(self):
        for event,reason in [('lost','lost'),('error','rejected')]:
            call=ComCall.isolated('native',17)
            diag=NativeDiagnostics('a',call.worker)
            with self.assertRaises(RuntimeError) as caught:
                call.submit(lambda host:host.DoJavaScript(event)).result(3)
            diag.failed(caught.exception)
            self.assertNotIn('private',str(caught.exception))
            self.assertIsNone(diag.snapshot({'request_id':'other'}))
            self.assertEqual(diag.snapshot({'request_id':'a'})['reason'],reason)
            self.assertIsNotNone(call.worker.child.poll())
        self.assertEqual(self.launch.call_count,2)

    def test_many_transactions_use_fresh_bindings_without_crossed_replies(self):
        seen=set()
        for index in range(256):
            channel='view' if index%3==0 else 'native'
            call=ComCall.isolated(channel,17)
            pid=call.worker.child.pid
            seen.add(pid)
            payload='帧 '+str(index)+('x'*131072 if index%23==0 else '')
            reply=call.submit(lambda host:host.DoJavaScript(payload)).result(3)
            self.assertEqual(reply,str(pid)+payload)
            self.assertEqual(call.worker.status()['phase'],'released')
        self.assertEqual(len(seen),2)
        self.assertEqual(self.launch.call_count,2)

    def test_pid_reuse_and_unexpected_host_never_run_script(self):
        with self.assertRaises(RuntimeError):ComCall.isolated('native',18)
        self.launch.assert_not_called()
        app=Mock(Path='Photoshop')
        source,sink=io.BytesIO(),io.BytesIO()
        _send(source,dict(op='bind',id='1',host=[17,91]))
        _send(source,dict(op='script',id='2',script='private'))
        source.seek(0)
        _serve(source,sink,lambda pid:app,Mock(side_effect=[(17,91),(17,91),(17,92)]))
        app.DoJavaScript.assert_not_called()
        sink.seek(0)
        self.assertEqual(_receive(sink)['value'],'Photoshop')
        self.assertEqual(_receive(sink)['error'],'RuntimeError')

    def test_frames_are_bounded_and_wrong_reply_never_accepted(self):
        for data in (b'',struct.pack('<I',99999999),struct.pack('<I',50)+b'{}'):
            with self.assertRaises((EOFError,ValueError)):_receive(io.BytesIO(data))
        app=IsolatedApplication('view',17,1)
        app.child=SimpleNamespace(stdin=io.BytesIO(),stdout=io.BytesIO(),pid=123)
        app.healthy=True
        _send(app.child.stdout,dict(op='script',id='previous',value='ok'))
        app.child.stdout.seek(0)
        with self.assertRaises(RuntimeError):app.DoJavaScript('read')
        sent=app.child.stdin.tell()
        with self.assertRaises(RuntimeError):app.DoJavaScript('read')
        self.assertEqual(app.child.stdin.tell(),sent)
        diag=NativeDiagnostics('x',app)
        diag.failed(UnconfirmedNativeReturn())
        self.assertEqual(diag.phase,'mismatch')
        diag.phase='disk'
        diag.failed(PermissionError())
        self.assertEqual(diag.phase,'disk')

    def test_view_prewarm_is_unbound_and_separate_from_native(self):
        from backend.com_worker import prewarm
        with patch('backend.process_integrity.photoshop_identity') as identity:
            prewarm('view')
            prewarm('view')
            identity.assert_not_called()
        self.assertEqual(self.launch.call_count,1)
        prewarm()
        self.assertEqual(self.launch.call_count,2)
        call=ComCall.isolated('view',17)
        pid=call.worker.child.pid
        self.assertEqual(call.submit(lambda host:host.DoJavaScript('ok')).result(3),str(pid)+'ok')
        self.assertEqual(self.launch.call_count,2)
        self.assertEqual(retire_stale_idle(0.0),2)

    def test_retire_stale_idle_reaps_only_expired_workers(self):
        call=ComCall.isolated('native',17)
        child=call.worker.child
        self.assertEqual(call.submit(lambda host:host.DoJavaScript('ok')).result(3),str(child.pid)+'ok')
        self.assertEqual(retire_stale_idle(60.0),0)
        self.assertIsNone(child.poll())
        self.assertEqual(retire_stale_idle(0.0),1)
        child.wait(3)
        self.assertIsNotNone(child.poll())


class MenuRouteTests(unittest.TestCase):
    def test_gradient_inspection_only_for_verified_host_and_safe_view(self):
        heartbeat=dict(photoshop_version='24.0.1',probe_version='0.3.265',session='s',
                       document_redraw_available=False,legacy_preview_available=True)
        target=dict(document_id=1,session='s',layer_ids=[2],active_layer_id=2)
        view=dict(matrix=[1,0,0,1,20,30],viewport=[20,30,400,400],document=[240,240])
        transport=Mock()
        transport.call.return_value=dict(session='s',gradient_view=view)
        def route(hb=heartbeat,kind='gradient'):
            preview=SimpleNamespace(owner_hwnd=2,gradient_overlay=False)
            return menu_gradient_view(transport,hb,preview,target,{'fill':{'kind':kind}})
        with patch.dict(sys.modules,win32process=SimpleNamespace(GetWindowThreadProcessId=lambda hwnd:(1,17))), \
                patch('backend.uxp_bridge.loaded_gradient_view',return_value=True) as loaded, \
                patch('backend.uxp_bridge.photoshop_identity',return_value=(17,91)) as host, \
                patch('backend.uxp_management.photoshop_process_ids',return_value=(17,)):
            self.assertFalse(route(kind='solid'))
            self.assertFalse(route(dict(heartbeat,probe_version='0.3.264')))
            self.assertFalse(route(dict(heartbeat,photoshop_version='24.0.0',legacy_preview_available=False)))
            loaded.return_value=False
            self.assertFalse(route())
            transport.call.assert_not_called()
            loaded.return_value=True
            self.assertTrue(route())
            transport.call.assert_called_once_with('inspect',gradient_view_target=target,expected_session='s',timeout=1.5)
            def solid(hb=heartbeat, **extras):
                paint=dict(fill={'kind':'solid','rgb':[1,2,3]},stroke={'kind':'none'},mask={'density':50})
                return menu_gradient_view(transport,hb,SimpleNamespace(owner_hwnd=2,gradient_overlay=False),
                                          target,{**paint,**extras})
            capable=dict(heartbeat,probe_version='0.3.266')
            self.assertFalse(solid())
            self.assertFalse(solid(capable,mask_batch=True))
            self.assertFalse(solid(capable,stroke={'kind':'solid','native':{'model':'gray'}}))
            self.assertTrue(solid(capable))
            ps22=dict(heartbeat,photoshop_version='23.3.1',probe_version='0.3.275')
            self.assertTrue(route(ps22))
            self.assertTrue(solid(ps22))
            self.assertFalse(solid(dict(ps22,probe_version='0.3.274')))
            view['document']=[4096,4096]
            self.assertFalse(route())
            transport.call.return_value['session']='stale'
            with self.assertRaises(RuntimeError):route()
            transport.call.return_value['session']='s'
            host.side_effect=[(17,91),(17,92)]
            with self.assertRaises(RuntimeError):route()
            transport.call.side_effect=TimeoutError()
            host.side_effect=None
            with self.assertRaises(TimeoutError):route()
            self.assertTrue(all(c.args==('inspect',) for c in transport.call.call_args_list))
