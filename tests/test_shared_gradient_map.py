import asyncio
import ctypes
from ctypes import wintypes
import json
import os
import subprocess
from threading import Event, Lock, RLock, Thread
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

from backend.desktop import Desktop
from backend.shared_gradient_map import SharedMapHost, SharedMapIpc, SharedMapNotSent, SharedMapTransportError, trial_enabled


SESSION = '0123456789abcdef0123456789abcdef'
DRAFT = {
    'revision': 'synthetic-backend-test',
    'fill': {'kind': 'gradient', 'stops': [{'location': 0, 'rgb': [22, 44, 96]},
                                           {'location': 4096, 'rgb': [244, 216, 138]}]},
    'stroke': {'kind': 'solid', 'enabled': False},
}


class SharedMapCapabilityTests(unittest.TestCase):
    def test_requires_explicit_production_capability_and_exact_pid(self):
        process = SimpleNamespace(pid=17)
        capability = {'protocol':1, 'session':SESSION}
        ready = {'type':'ready', 'hwnd':101, 'pid':17, 'shared_gradient_map':capability}
        self.assertEqual(SharedMapHost.from_ready(process, ready), SharedMapHost(process,101,17,SESSION))
        for changes in ({'type':'gradient.shared.pipe.ready'}, {'pid':18}, {'hwnd':True},
                        {'shared_gradient_map':True}, {'shared_gradient_map':{'protocol':True,'session':SESSION}}):
            self.assertIsNone(SharedMapHost.from_ready(process, {**ready, **changes}))
        shared, reference = 'PX_MENU_SHARED_GRADIENT_MAP_TRIAL', 'PX_MENU_GRADIENT_MAP_TRIAL'
        for state in ({shared:'1',reference:'0'}, {shared:'0',reference:'1'}, {shared:'1',reference:'1'}):
            with patch.dict(os.environ,state):
                self.assertEqual(trial_enabled(), all(value=='1' for value in state.values()))

    def test_desktop_uses_only_production_ready_from_the_attached_process(self):
        for flag in ('0','1'):
            with self.subTest(shared_trial=flag):
                desktop=object.__new__(Desktop)
                desktop.process=process=SimpleNamespace(pid=17,stdout=[])
                desktop.overlay_closing=None
                desktop.shared_map_ipc=Mock()
                desktop.shared_map_ipc.ingest.return_value=False
                desktop.attach=Mock()
                desktop.token='desktop-fixture'
                desktop.status_changed=None
                desktop.menu_ready=Event()
                ready={'type':'ready','hwnd':101,'pid':17,
                       'shared_gradient_map':{'protocol':1,'session':SESSION}}
                with patch.dict(os.environ,{'PX_MENU_GRADIENT_MAP_TRIAL':'1','PX_MENU_SHARED_GRADIENT_MAP_TRIAL':flag}):
                    process.stdout=[json.dumps({**ready,'type':'gradient.shared.pipe.ready'}),json.dumps(ready)]
                    desktop._menu_events(process)
                desktop.attach.assert_called_once_with(101,17,'desktop-fixture')
                desktop.shared_map_ipc.eof.assert_called_once_with(process)
                if flag=='1':
                    desktop.shared_map_ipc.attach.assert_called_once_with(SharedMapHost(process,101,17,SESSION))
                else:
                    desktop.shared_map_ipc.attach.assert_not_called()

    def test_desktop_checks_frozen_target_again_before_pipe_write(self):
        desktop=object.__new__(Desktop)
        desktop.window_lock=RLock()
        desktop.process=process=SimpleNamespace(pid=17,poll=lambda:None)
        desktop.overlay_closing=None
        desktop.shared_map_ipc=SimpleNamespace(supports=lambda current: current is process)
        desktop.require_action_focus=Mock()
        desktop.visible=True
        desktop.menu_epoch=14
        desktop.target=200
        desktop.hwnd=101
        desktop.preview_input_guard=False
        desktop.panel_context=SimpleNamespace(current={'kind':'layers'})
        desktop.gui=SimpleNamespace(IsWindowVisible=lambda hwnd:hwnd==101, GetWindow=lambda *_:200)
        desktop.gradient_window=(0,0)
        desktop._workspace_root=lambda hwnd: hwnd
        desktop._send_menu_event=Mock(return_value=True)
        target={'session':'uxp-fixture','document_id':22,'active_layer_id':33,'layer_ids':[33]}
        desktop.menu_layer_context={**target,'kind':'adjustment','gradient_map':True}
        packet={'type':'gradient.open','shared_dock':{'owner':200,'owner_pid':18,'epoch':14},'target':target}
        with patch('backend.desktop.shared_map_trial',return_value=True), patch(
                'win32process.GetWindowThreadProcessId',return_value=(1,18)):
            self.assertTrue(desktop._send_shared_map_packet(process,packet))
            desktop._send_menu_event.assert_called_once_with(
                {'type':'gradient.open','shared_dock':packet['shared_dock']},expected_process=process)
            desktop.menu_layer_context.update(active_layer_id=34,layer_ids=[34])
            with self.assertRaises(SharedMapNotSent):
                desktop._send_shared_map_packet(process,packet)
            desktop._send_menu_event.assert_called_once()

    def test_desktop_writer_rechecks_the_exact_process_under_existing_lock(self):
        desktop=object.__new__(Desktop)
        desktop.menu_lock=Lock()
        desktop.process=SimpleNamespace(poll=lambda:None,stdin=Mock())
        desktop.overlay_closing=None
        desktop.last_menu_status=None
        event={'type':'gradient.close'}
        old=SimpleNamespace(poll=lambda:None,stdin=Mock())
        self.assertFalse(desktop._send_menu_event(event,expected_process=old))
        self.assertTrue(desktop._send_menu_event(event,expected_process=desktop.process))
        old.stdin.write.assert_not_called()
        self.assertEqual(json.loads(desktop.process.stdin.write.call_args.args[0]),event)


class SharedMapIpcTests(unittest.IsolatedAsyncioTestCase):
    def setUp(self):
        self.process=SimpleNamespace(pid=17)
        self.host=SharedMapHost(self.process,100,17,SESSION)
        self.send=Mock(return_value=True)
        self.peer=Mock(return_value=True)
        self.closed=Mock(return_value=True)
        self.ipc=SharedMapIpc(self.send,self.peer,self.closed)
        self.assertTrue(self.ipc.attach(self.host))

    async def open_editor(self, generation=27):
        dock=await self.ipc.open(self.process,200,18,14,generation,DRAFT,DRAFT)
        self.scope={'session':SESSION,'owner':200,'owner_pid':18,'epoch':14,'hwnd':300}
        published=self.send.call_args.args[1]
        self.assertEqual(published['shared_dock'],{**self.scope,'hwnd':0})
        return dock

    def receive(self, kind, generation=27, *, scope=None, process=None, **values):
        packet={'type':kind,'shared_dock':scope or self.scope,
                'map_mode':True,'map_generation':generation, **values}
        self.assertTrue(self.ipc.ingest(process or self.process, packet))

    async def arm(self, dock):
        task=asyncio.create_task(dock.arm())
        while not dock._arm_sent:
            await asyncio.sleep(0)
        self.receive('gradient.shared.armed', dock.generation)
        await task

    async def test_stale_ready_and_close_apply_cannot_claim_newer_dock(self):
        dock=await self.open_editor()
        other=SimpleNamespace(pid=17)
        self.receive('gradient.shared.ready',process=other,vertices=24)
        for key,value in (('owner',201),('epoch',15),('hwnd',100),('owner_pid',True),('session','wrong')):
            self.receive('gradient.shared.ready', scope={**self.scope,key:value}, vertices=24)
        self.peer.return_value=False
        self.receive('gradient.shared.ready',vertices=24)
        with self.assertRaises(asyncio.TimeoutError):
            await dock.wait_ready(.02)
        self.peer.return_value=True
        self.receive('gradient.shared.ready',vertices=24)
        self.assertEqual(await dock.wait_ready(),300)

        self.receive('gradient.apply',draft=DRAFT,pointerReleased=True)
        with self.assertRaises(asyncio.TimeoutError):
            await asyncio.wait_for(dock.next_event(), .02)
        await self.arm(dock)
        self.receive('gradient.apply',generation=26,draft=DRAFT,pointerReleased=True)
        self.receive('gradient.apply',draft=DRAFT,pointerReleased=True)
        self.receive('gradient.apply',draft=DRAFT,pointerReleased=True)
        self.assertEqual((await dock.next_event())['type'],'gradient.apply')
        self.assertFalse(await dock.request_close())
        with self.assertRaises(SharedMapTransportError):
            await dock.send_state('editing')
        self.receive('gradient.shared.closed',phase='closed')
        await asyncio.sleep(0)
        self.assertTrue(self.ipc.busy(self.process))

        await dock.send_state('closed',ack=True)
        self.closed.return_value=False
        self.receive('gradient.shared.closed',phase='closed')
        with self.assertRaises(asyncio.TimeoutError):
            await dock.wait_closed(.02)
        self.closed.return_value=True
        self.receive('gradient.shared.closed',phase='closed')
        await dock.wait_closed()
        self.assertFalse(self.ipc.busy(self.process))
        self.assertIsNone(await dock.next_event())

        with self.assertRaises(SharedMapTransportError):
            await self.open_editor()
        next_editor=await self.open_editor(28)
        self.receive('gradient.shared.ready',28,vertices=42)
        self.receive('gradient.shared.closed',27,phase='closed')
        self.receive('gradient.cancel',27,draft=DRAFT,pointerReleased=False)
        self.assertEqual(await next_editor.wait_ready(),300)
        self.ipc.eof(other)
        self.assertTrue(self.ipc.busy(self.process))
        self.assertIsNone(await self.ipc.open(other,200,18,14,29,DRAFT,DRAFT))

    async def test_transport_loss_is_not_a_terminal_close_and_earlier_receipt_wins(self):
        dock=await self.open_editor()
        self.receive('gradient.shared.ready',vertices=5)
        await dock.wait_ready()
        await dock.send_state('closed')
        self.receive('gradient.shared.closed',phase='closed')
        self.ipc.eof(self.process)
        await dock.wait_closed()

        fresh=SimpleNamespace(pid=19)
        self.process=fresh
        self.assertTrue(self.ipc.attach(SharedMapHost(fresh,102,19,SESSION)))
        active=await self.open_editor()
        self.receive('gradient.shared.ready',vertices=5)
        await active.wait_ready()
        await self.arm(active)
        self.receive('gradient.apply',draft=DRAFT,pointerReleased=True)
        self.assertEqual((await active.next_event())['type'],'gradient.apply')
        self.ipc.eof(fresh)
        with self.assertRaisesRegex(SharedMapTransportError,'ended before'):
            await active.wait_closed()
        self.assertFalse(self.ipc.busy(fresh))

    async def test_known_not_sent_releases_but_unconfirmed_send_keeps_route(self):
        self.send.side_effect=SharedMapNotSent('Scope changed before send')
        with self.assertRaises(SharedMapNotSent):
            await self.open_editor()
        self.assertFalse(self.ipc.busy(self.process))
        self.send.side_effect=None
        self.send.return_value=False
        with self.assertRaisesRegex(SharedMapTransportError,'not confirmed'):
            await self.open_editor(28)
        self.assertTrue(self.ipc.busy(self.process))
        self.assertTrue(self.ipc.unresolved())
        self.assertFalse(self.ipc.busy(SimpleNamespace(pid=18)))
        with self.assertRaisesRegex(SharedMapTransportError,'still owns'):
            await self.open_editor(29)

    async def test_renderer_loss_releases_only_the_exact_dead_window(self):
        dock=await self.open_editor()
        self.receive('gradient.shared.ready',vertices=12)
        await dock.wait_ready()
        await self.arm(dock)
        self.receive('gradient.apply',draft=DRAFT,pointerReleased=True)
        self.assertEqual((await dock.next_event())['type'],'gradient.apply')
        self.closed.return_value=False
        self.receive('gradient.shared.lost')
        self.receive('gradient.shared.refused',scope={**self.scope,'hwnd':0})
        await asyncio.sleep(0)
        self.assertTrue(self.ipc.busy(self.process))
        self.closed.return_value=True
        self.receive('gradient.shared.lost')
        with self.assertRaisesRegex(SharedMapTransportError,'lost before an exact close'):
            await dock.wait_closed()
        self.assertFalse(self.ipc.busy(self.process))

    async def test_matching_prearm_refusal_releases_without_retiring_a_newer_peer(self):
        dock=await self.open_editor()
        self.receive('gradient.shared.refused',scope={**self.scope,'hwnd':0})
        with self.assertRaisesRegex(SharedMapTransportError,'refused'):
            await dock.wait_ready()
        peer=await self.open_editor(28)
        self.receive('gradient.shared.refused',27,scope={**self.scope,'hwnd':0})
        self.receive('gradient.shared.ready',28,vertices=42)
        self.assertEqual(await peer.wait_ready(),300)

    async def test_cancel_is_once_and_stale_packets_never_look_like_main_actions(self):
        dock=await self.open_editor()
        self.assertFalse(self.ipc.ingest(self.process,{'type':[], 'shared_dock':{}}))
        self.assertFalse(self.ipc.ingest(self.process,{'type':'action','action':'gradient.open'}))
        self.receive('gradient.shared.ready',vertices=24)
        await dock.wait_ready()
        await self.arm(dock)
        self.assertTrue(await dock.request_close())
        self.assertFalse(await dock.request_close())
        self.receive('gradient.cancel',draft=DRAFT,pointerReleased=False)
        self.receive('gradient.cancel',draft=DRAFT,pointerReleased=False)
        self.assertEqual((await dock.next_event())['type'],'gradient.cancel')
        await dock.send_state('closing')
        self.receive('gradient.shared.closed',phase='closing')
        await dock.wait_closed()
        self.assertIsNone(await dock.next_event())


class SharedMapNativeTests(unittest.IsolatedAsyncioTestCase):
    @staticmethod
    def menu_command():
        exe=os.environ['PX_MENU_SHARED_MAP_TEST_EXE']
        return [exe,'--menu-host'] if os.path.basename(exe).lower()=='151500px-menu.exe' else [exe]

    @unittest.skipUnless(os.environ.get('PX_MENU_SHARED_MAP_TEST_EXE'), 'Requires the isolated native component')
    async def test_regular_menuhost_only_advertises_when_both_gates_are_enabled(self):
        sessions = []
        for first, second in (('0','0'), ('1','0'), ('0','1'), ('1','1'), ('1','1')):
            env = dict(os.environ, PX_MENU_GRADIENT_MAP_TRIAL=first,
                       PX_MENU_SHARED_GRADIENT_MAP_TRIAL=second)
            process = await asyncio.create_subprocess_exec(
                *self.menu_command(), '--parent', str(os.getpid()), env=env, stdin=asyncio.subprocess.PIPE,
                stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL,
                creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                line = await asyncio.wait_for(process.stdout.readline(),5)
                hello = json.loads(line)
                self.assertEqual(hello['type'],'ready')
                host = SharedMapHost.from_ready(process,hello)
                if (first,second)==('1','1'):
                    self.assertIsNotNone(host)
                    sessions.append(host.session)
                    # This is a real ordinary MenuHost with no Photoshop owner
                    # or authenticated Caps selection. Even with both flags an
                    # exact pipe session alone cannot open a production editor.
                    scope={'session':host.session,'owner':host.hwnd,'owner_pid':host.pid,'epoch':14,'hwnd':0}
                    packet={'type':'gradient.open','phase':'editing','draft':DRAFT,'base':DRAFT,'shared_dock':scope,
                            'map_mode':True,'map_generation':27}
                    process.stdin.write((json.dumps(packet)+'\n').encode())
                    await process.stdin.drain()
                    refusal = json.loads(await asyncio.wait_for(process.stdout.readline(),5))
                    self.assertEqual((refusal['type'],refusal['shared_dock'],refusal['map_generation']),
                                     ('gradient.shared.refused',scope,27))
                else:
                    self.assertIsNone(host)
                process.stdin.close()
                self.assertEqual(await asyncio.wait_for(process.wait(),5),0)
            finally:
                if process.returncode is None:
                    process.kill()
                    await asyncio.wait_for(process.wait(),5)
        self.assertEqual(len(set(sessions)),2)

    @unittest.skipUnless(os.environ.get('PX_MENU_SHARED_MAP_TEST_EXE'), 'Requires the isolated native CLI diagnostic')
    async def test_real_hidden_dock_uses_shared_pipe_until_main_eof(self):
        # The test deliberately admits the hidden peer. This handshake never
        # advertises the ordinary production MenuHost capability.
        process=subprocess.Popen(
            [*self.menu_command(),'--self-test-shared-surfaces','--shared-map-pipe',SESSION],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
            text=True, encoding='utf-8', creationflags=subprocess.CREATE_NO_WINDOW)
        loop=asyncio.get_running_loop()
        main=asyncio.Queue()
        pipe_lock=Lock()
        user=ctypes.windll.user32
        user.IsWindow.argtypes=(wintypes.HWND,)
        user.IsWindow.restype=wintypes.BOOL
        user.GetPropW.argtypes=(wintypes.HWND,wintypes.LPCWSTR)
        user.GetPropW.restype=wintypes.HANDLE

        def send(proc, event):
            if proc is not process:
                return False
            with pipe_lock:
                proc.stdin.write(json.dumps(event)+'\n')
                proc.stdin.flush()
            return True

        def peer(host, scope, generation, **options):
            import win32gui
            import win32process
            hwnd=scope['hwnd']
            return (win32gui.IsWindow(hwnd) and not win32gui.IsWindowVisible(hwnd) and
                    win32gui.GetWindow(hwnd,4)==scope['owner'] and
                    win32process.GetWindowThreadProcessId(hwnd)[1]==host.pid and
                    win32gui.GetClassName(hwnd)=='PhotoshopSharedGradientMapDock' and
                    user.GetPropW(hwnd,'PhotoshopMenu.SharedGradientMap.ReadyGeneration.v1')==generation)

        ipc=SharedMapIpc(send,peer,lambda hwnd:not user.IsWindow(hwnd))

        def reader():
            try:
                for raw in process.stdout:
                    event=json.loads(raw)
                    if not ipc.ingest(process,event):
                        loop.call_soon_threadsafe(main.put_nowait,event)
            finally:
                ipc.eof(process)

        consumer=Thread(target=reader,daemon=True)
        consumer.start()
        try:
            hello=await asyncio.wait_for(main.get(),4)
            self.assertEqual(hello['type'],'gradient.shared.pipe.ready')
            hint=hello['shared_dock']
            self.assertIsNone(SharedMapHost.from_ready(process,hello))
            self.assertEqual(hint['owner_pid'],process.pid)
            self.assertTrue(ipc.attach(SharedMapHost(process,hint['owner'],process.pid,hint['session'])))
            dock=await ipc.open(process,hint['owner'],hint['owner_pid'],hint['epoch'],27,DRAFT,DRAFT)
            hwnd=await dock.wait_ready()
            scope={**hint,'hwnd':hwnd}
            await dock.arm()
            send(process,{'type':'gradient.shared.pipe.apply','map_mode':True,'map_generation':27,'shared_dock':scope})
            action=await asyncio.wait_for(dock.next_event(),2)
            self.assertEqual(action['type'],'gradient.apply')
            self.assertEqual(action['draft']['fill']['stops'][0]['rgb'],[64,84,112])
            self.assertFalse(await dock.request_close())
            await dock.send_state('closed',ack=True)
            await dock.wait_closed()
            self.assertFalse(ipc.busy(process))
            send(process,{'type':'document','name':'main is still reachable'})
            send(process,{'type':'gradient.shared.pipe.probe','shared_dock':hint})
            proof=await asyncio.wait_for(main.get(),2)
            self.assertEqual((proof['document'],proof['active_generation']),('main is still reachable',0))
            self.assertIsNone(process.poll())
            process.stdin.close()
            self.assertEqual(await asyncio.to_thread(process.wait,4),0)
        finally:
            if process.poll() is None:
                process.kill()
                await asyncio.to_thread(process.wait,4)
            consumer.join(2)
            process.stdin.close()
            process.stdout.close()
