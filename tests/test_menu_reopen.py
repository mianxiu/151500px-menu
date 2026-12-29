import asyncio
import io
import json
import tempfile
import threading
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch
from backend.main import Application
from backend.desktop import Desktop, keyboard_menu_anchor, pie_layout
from backend.photoshop_bridge import PhotoshopBridge


def pie_bounds(*args, **kwargs):
    return pie_layout(*args, **kwargs)[0]


class MenuFocusTests(unittest.TestCase):
    def test_layer_escape_stays_in_photoshop_until_its_queue_advances(self):
        import os
        d=Desktop('http://localhost',lambda action:None)
        d.visible=True;d.target=1;d.hwnd=2;d.frame_host=3
        d.gui=SimpleNamespace(GetForegroundWindow=lambda:1,GetWindow=lambda *_:1)
        d._workspace_root=lambda h:h
        d._windows_tick=lambda:150
        d._activate_held_menu=Mock()
        d.edit_activation=(d.menu_epoch,1,2,100,{'edit_epoch':8,'edit':5,'control':4})
        props={'Window':4,'Owner':os.getpid(),'Host':3,'Current':8}
        d.input_focus=SimpleNamespace(user=SimpleNamespace(GetPropW=lambda h,k:props[k.split('.')[-2]]),
            native_sample=Mock(return_value={'workspace':True,'root':1,'focus':5,'class':'Edit','state':'input'}))
        self.assertTrue(d._await_edit_key())
        d._activate_held_menu.assert_not_called()
        props['Current']=9
        self.assertFalse(d._await_edit_key())
        d._activate_held_menu.assert_called_once_with()
        d._activate_held_menu.reset_mock()
        d.input_focus.native_sample.return_value['focus']=6
        self.assertFalse(d._await_edit_key())
        d.input_focus.native_sample.return_value['focus']=5
        props['Host']=7
        self.assertFalse(d._await_edit_key())
        props['Host']=3;d.menu_epoch+=1
        self.assertFalse(d._await_edit_key())
        d._activate_held_menu.assert_not_called()

    def test_layer_tab_cancel_and_late_ack_do_not_take_newer_surface(self):
        d=Desktop.__new__(Desktop)
        d.window_lock=threading.RLock()
        d.menu_epoch=4
        d.hwnd=10
        d.gui=Mock()
        d.layer_tab_stage=(110,4,10,20,30)
        d._layer_tab_current=Mock(return_value=False)
        d.hold_pin=Mock()
        # Skip the Windows thread DPI wrapper in this state transition test.
        handle=Desktop.layer_tab.__wrapped__.__wrapped__
        for phase in (0,1,2):
            handle(d,dict(tick=100,phase=phase))
        d._layer_tab_current.assert_not_called()
        d.gui.ShowWindow.assert_not_called()
        handle(d,dict(tick=110,phase=0))
        self.assertIsNone(d.layer_tab_stage)
        handle(d,dict(tick=110,phase=2))
        d.hold_pin.assert_not_called()
        d.gui.ShowWindow.assert_called_once_with(10,0)

    def test_layer_tab_preview_expires_only_its_own_disabled_surface(self):
        d=Desktop.__new__(Desktop)
        d.window_lock=threading.RLock()
        d.menu_epoch=4
        d.hwnd=10
        d.gui=Mock()
        d.layer_tab_stage=(100,4,10,20,30)
        d._discard_layer_tab((99,3,10,20,30))
        d.gui.ShowWindow.assert_not_called()
        d._discard_layer_tab(d.layer_tab_stage)
        d._discard_layer_tab()
        d.gui.ShowWindow.assert_called_once_with(10,0)
        d.gui.EnableWindow.assert_called_once_with(10,True)

    def test_layer_tab_requires_current_native_confirmation_and_focus(self):
        import os
        d=Desktop.__new__(Desktop)
        d.stop=threading.Event()
        d.settings={'enabled':True,'shortcuts':{'toggle':'tab'}}
        d.visible=d.hold_active=d.menu_tools_active=d.typeset_open=d.preview_input_guard=False
        d.panel_context=d.gui=Mock()
        d.gui.GetClassName.return_value='PSViewC'
        d.gui.GetAncestor.return_value=20
        d._workspace_root=lambda fg:20
        d._windows_tick=lambda:1200
        d.frame_host=41
        d.input_focus=Mock(native_epoch=7)
        sample=dict(root=20,workspace=True,focus=30,state='unknown')
        d.input_focus.native_sample.return_value=sample
        props={'InputContext.Window.v1':40,'InputContext.Owner.v1':os.getpid(),'Tab.EditHost.v2':41,
               'Tab.Tick.v1':1180,'Tab.PressTime.v2':1000,'Tab.PressId.v2':52,'Tab.LayerTick.v1':52,
               'Tab.PressFocus.v2':30,'Tab.PressEpoch.v2':9,'FrameKey.Current.v1':9}
        d.input_focus.user.GetPropW.side_effect=lambda hwnd,key:props.get(key.removeprefix('PhotoshopMenu.'))
        event=dict(phase=2,root=20,panel=30,identity=52,epoch=7,tick=1000)
        self.assertTrue(d._layer_tab_current(event))
        for key in list(props):
            value=props.pop(key)
            self.assertFalse(d._layer_tab_current(event),key)
            props[key]=value
        for patch_ in (dict(epoch=6),dict(identity=51),dict(tick=999),dict(panel=31),dict(root=21)):
            self.assertFalse(d._layer_tab_current({**event,**patch_}))
        for patch_ in (dict(focus=31),dict(state='input'),dict(blocked=True),dict(workspace=False)):
            d.input_focus.native_sample.return_value={**sample,**patch_}
            self.assertFalse(d._layer_tab_current(event))
        d.input_focus.native_sample.return_value=sample
        d._windows_tick=lambda:1451
        self.assertFalse(d._layer_tab_current(event))
        props['Tab.Tick.v1']=1428
        self.assertTrue(d._layer_tab_current(event))
        d._windows_tick=lambda:2001
        props['Tab.Tick.v1']=1989
        self.assertTrue(d._layer_tab_current(event))
        props['Tab.Tick.v1']=2001
        self.assertFalse(d._layer_tab_current(event))

    def test_recover_tab_allows_unknown_refresh_gap_but_rejects_input_and_canvas_text(self):
        d=Desktop.__new__(Desktop)
        d.window_lock=threading.RLock()
        d.visible=d.hold_active=False
        d.preview_input_guard=None
        d._windows_tick=lambda:1100
        d._workspace_root=lambda fg:20
        d.gui=SimpleNamespace(GetForegroundWindow=lambda:20)
        d.hold_begin=Mock()
        d.hold_pin=Mock(return_value={'message':'pinned'})
        d.input_language=SimpleNamespace(report={'canvas_text_editing':False,'canvas_entry_pending':False,'composition_busy':False})
        d.input_focus=SimpleNamespace(
            native_epoch=7,
            shortcut_context=Mock(return_value={'state':'unknown','root':0,'focus':0,'epoch':7}),
            native_sample=Mock(return_value={'workspace':True,'blocked':False,'state':'unknown','root':20,'focus':30}),
        )
        guard={'root':20,'focus':30,'epoch':7}
        res=Desktop.recover_tab.__wrapped__(d,cursor=(100,200),input_guard=guard,trigger_tick=1000)
        self.assertEqual(res,{'message':'pinned'})
        d.hold_begin.assert_called_once_with(cursor=(100,200),trigger_tick=1000)
        d.hold_begin.reset_mock();d.hold_pin.reset_mock()
        for state in ('non-input','unknown'):
            d.input_focus.shortcut_context.return_value={**guard,'state':state}
            for flag in ('composition_busy','canvas_entry_pending','canvas_text_editing',
                         'pending','legacy_pending','policy_residual','error_type'):
                with self.subTest(state=state,flag=flag):
                    with patch.dict(d.input_language.report,{flag:True}):
                        res=d.recover_tab(cursor=(100,200),input_guard=guard,trigger_tick=1000)
                        self.assertIn('忽略',res['message'])
                        d.hold_begin.assert_not_called()
        d.input_focus.shortcut_context.return_value={'state':'unknown','epoch':7}
        for malformed in (None,{},dict(root=20,focus=30),dict(guard,epoch=7.0)):
            res=d.recover_tab(cursor=(100,200),input_guard=malformed,trigger_tick=1000)
            self.assertIn('忽略',res['message'])
        with patch.dict(d.input_language.report,{},clear=True):
            self.assertIn('忽略',d.recover_tab(cursor=(100,200),input_guard=guard,trigger_tick=1000)['message'])
            d.input_language.report['state']='disabled'
            self.assertEqual(d.recover_tab(cursor=(100,200),input_guard=guard,trigger_tick=1000),{'message':'pinned'})
        with patch.dict(d.input_language.report,{'legacy_pending':True,'legacy_scope':'original-process-exited'}):
            self.assertEqual(d.recover_tab(cursor=(100,200),input_guard=guard,trigger_tick=1000),{'message':'pinned'})
        for state in ('outside','input'):
            with patch.dict(d.input_language.report,{'state':state}):
                self.assertIn('忽略',d.recover_tab(cursor=(100,200),input_guard=guard,trigger_tick=1000)['message'])
        d.hold_begin.reset_mock();d.hold_pin.reset_mock()
        # Active canvas text editing must reject unknown-gap recovery.
        d.input_language.report['canvas_text_editing']=True
        res=Desktop.recover_tab.__wrapped__(d,cursor=(100,200),input_guard=guard,trigger_tick=1000)
        self.assertIn('忽略',res['message'])
        d.hold_begin.assert_not_called()
        # Explicit input state must reject recovery even without canvas_text_editing.
        d.input_language.report['canvas_text_editing']=False
        d.input_focus.shortcut_context.return_value={'state':'input','root':20,'focus':30,'epoch':7}
        res=Desktop.recover_tab.__wrapped__(d,cursor=(100,200),input_guard=guard,trigger_tick=1000)
        self.assertIn('忽略',res['message'])
        d.hold_begin.assert_not_called()

    def test_keyboard_anchor_uses_visible_client_without_warping_pointer(self):
        work=(-1920,0,0,1040)
        client=(-2200,100,-100,1200)
        self.assertEqual(keyboard_menu_anchor((280,200),client,work),(-1010,570))
        self.assertEqual(keyboard_menu_anchor((-250,330),client,work),(-250,330))
        with self.assertRaises(RuntimeError):
            keyboard_menu_anchor((80,20),(0,0,800,600),work)


    def test_shape_press_requires_verified_current_menu_and_workspace(self):
        desktop=Desktop('http://localhost',lambda action:None)
        desktop.gui=Mock()
        desktop.target=42
        desktop.hwnd=76
        desktop._native_config=Mock()
        for epoch,case in enumerate(('verified','fail','reopen','hook','foreground','disabled'),1):
            desktop.gui.GetForegroundWindow.return_value=42
            desktop.gui.IsWindowEnabled.return_value=True
            desktop.visible=True
            desktop.menu_epoch=epoch
            desktop.begin_shape_draw(epoch)
            pending=desktop.shape_draw
            self.assertEqual(pending,(epoch,42,desktop.hook_generation,False))
            desktop.finish_shape_draw(epoch-1,True)
            self.assertEqual(desktop.shape_draw,pending)
            desktop.visible=False
            if case=='reopen':desktop.menu_epoch+=1
            if case=='hook':desktop.hook_generation+=1
            if case=='foreground':desktop.gui.GetForegroundWindow.return_value=55
            if case=='disabled':desktop.gui.IsWindowEnabled.return_value=False
            desktop.finish_shape_draw(epoch,case!='fail')
            self.assertEqual(desktop.shape_draw,(*pending[:3],True) if case=='verified' else None)
        with self.assertRaises(RuntimeError):desktop.begin_shape_draw(epoch)

    def test_early_first_frame_waits_for_its_own_open_timing(self):
        desktop=Desktop('http://localhost',lambda action:None)
        desktop.hook_event_log=Mock()
        started=threading.Event()
        def frames():
            started.set()
            for epoch in (3,3,4):
                yield json.dumps(dict(type='menu.first_frame',epoch=epoch,tick_ms=1042))
        process=desktop.process=SimpleNamespace(stdout=frames())
        worker=threading.Thread(target=desktop._menu_events,args=(process,))
        with desktop.window_lock:
            worker.start()
            self.assertTrue(started.wait(2))
            desktop._open_e2e_by_epoch[3]=dict(hook_tick_ms=1000,setup_ms=1.2,show_ms=60.1)
            desktop._open_e2e_by_epoch[4]=dict(hook_tick_ms=0,setup_ms=2,show_ms=3)
        worker.join(2)
        self.assertFalse(worker.is_alive())
        rows=[c.kwargs for c in desktop.hook_event_log.append.call_args_list]
        self.assertEqual(rows,[dict(epoch=3,hook_tick_ms=1000,e2e_ms=42,setup_ms=1.2,show_ms=60.1),
                               dict(epoch=4,hook_tick_ms=0,e2e_ms=None,setup_ms=2,show_ms=3)])

    def test_floating_document_popup_uses_main_owner_and_survives_document_hide(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd = 2
        foreground, visible, enabled = [4], {1,2,3,4}, {1,2,3,4}
        names = {1:'Photoshop',2:'PhotoshopMenuImGui',3:'OtherApp',4:'OWL.DocumentWindow'}
        desktop.gui = SimpleNamespace(
            GetForegroundWindow=lambda:foreground[0], IsWindow=lambda h:h in names,
            IsIconic=lambda h:False, IsWindowVisible=lambda h:h in visible,
            IsWindowEnabled=lambda h:h in enabled, GetClassName=lambda h:names[h],
            GetAncestor=lambda h,mode:1 if h==4 and mode==3 else h,
            GetWindowText=lambda h:'Untitled-1 @ 100%',
            GetWindowRect=lambda h:(0,0,1000,1000), WindowFromPoint=lambda p:4,
            SetWindowLong=Mock(), SetWindowPos=Mock(), SendMessageTimeout=Mock(return_value=(1,1)),
            SetForegroundWindow=lambda h:foreground.__setitem__(0,h), ShowWindow=Mock())
        desktop.panel_context=SimpleNamespace(snapshot=lambda h:{'kind':'layers'},current={'kind':'layers'})
        desktop.menu_context_requester=Mock()
        with patch('win32process.GetWindowThreadProcessId',side_effect=lambda h:(1,20 if h==2 else 10)), \
             patch('win32api.GetCursorPos',return_value=(500,500)), \
             patch('win32api.GetMonitorInfo',return_value={'Work':(0,0,1000,1000)}), \
             patch('win32api.MonitorFromPoint',return_value=1):
            desktop._open(hold=True,activate=False)
            self.assertEqual(foreground[0],4)
            self.assertTrue(desktop.gui.SetWindowPos.call_args.args[-1]&0x10)
            # The production SWP_SHOWWINDOW path has completed before any UXP
            # publication; the layer worker owns sharing retries, never open().
            desktop.gui.SetWindowPos.assert_called_once()
            desktop.menu_context_requester.assert_not_called()
            self.assertTrue(desktop.menu_context_pending['unpublished'])
            self.assertEqual(desktop.target,1)
            self.assertEqual(desktop.gui.SetWindowLong.call_args.args[2],1)
            foreground[0]=2  # A later intentional pin activated this owned popup.
            visible.remove(4)  # PS hides/replaces the original floating editor.
            self.assertTrue(desktop._scope())
            desktop.hide(restore=False)
            self.assertTrue(desktop._scope(), 'A neutral hide cannot strand an owned foreground')
            foreground[0]=1
            self.assertTrue(desktop._scope())
            foreground[0]=2  # PS/COM foreground can bounce back to hidden menu.
            self.assertTrue(desktop._scope())
            enabled.remove(1)
            desktop.hide(restore=False)
            self.assertFalse(desktop._scope(), 'Disabled PS still blocks actions')
            enabled.add(1)
            self.assertTrue(desktop._scope(), 'PS becoming ready restores the existing owned session')
            foreground[0]=3
            self.assertFalse(desktop._scope())
            foreground[0]=2
            self.assertFalse(desktop._scope(), 'Foreign app revokes the hidden session')

    def test_menu_publication_wait_does_not_lock_input_or_replace_a_reopened_menu(self):
        import threading,time
        desktop=Desktop('http://localhost',Mock());desktop.visible=True;desktop.menu_epoch=7
        old={'epoch':7,'unpublished':True,'deadline':time.monotonic()+10}
        desktop.menu_context_pending=old
        entered,release=threading.Event(),threading.Event()
        def publish(epoch):
            entered.set()
            if not release.wait(2):raise TimeoutError('test barrier')
            return {'id':'old','epoch':epoch,'deadline':time.monotonic()+10}
        desktop.menu_context_requester=Mock(side_effect=publish)
        worker=threading.Thread(target=desktop._publish_menu_context);worker.start()
        try:
            self.assertTrue(entered.wait(1))
            acquired=desktop.window_lock.acquire(blocking=False)
            self.assertTrue(acquired,'UXP publication must not hold the input/window lock')
            if acquired:
                try:
                    desktop.visible=False
                    desktop._finish_menu_context()
                    self.assertIsNone(desktop.menu_context_pending)
                    desktop.visible=True;desktop.menu_epoch=8
                    reopened={'epoch':8,'unpublished':True,'deadline':time.monotonic()+10}
                    desktop.menu_context_pending=reopened
                finally:desktop.window_lock.release()
        finally:release.set();worker.join(2)
        self.assertFalse(worker.is_alive())
        self.assertIs(desktop.menu_context_pending,reopened)
        desktop.menu_context_requester.assert_called_once_with(7)

    def test_deferred_publication_is_once_and_keeps_original_deadline(self):
        import time
        desktop=Desktop('http://localhost',Mock());desktop.visible=True;desktop.menu_epoch=7
        deadline=time.monotonic()+8
        desktop.menu_context_pending={'epoch':7,'unpublished':True,'deadline':deadline}
        desktop._finish_menu_context()  # No result ID exists while unpublished.
        desktop.menu_context_requester=Mock(return_value={'id':'one','epoch':7,'deadline':deadline+2})
        desktop._publish_menu_context();desktop._publish_menu_context()
        desktop.menu_context_requester.assert_called_once_with(7)
        self.assertEqual(desktop.menu_context_pending['deadline'],deadline)

    def test_held_menu_publishes_basic_immediately_with_a_shape_deadline(self):
        desktop=Desktop('http://localhost',Mock());desktop.visible=True;desktop.menu_epoch=7
        desktop.menu_context_pending={'epoch':7,'unpublished':True,'deadline':110,'shape_not_before_ms':100040,
                                      'hook_tick_ms':8800}
        desktop.menu_context_requester=Mock(return_value={'id':'new','epoch':7,'deadline':111})
        with patch('backend.desktop.time.monotonic',return_value=100.001):
            desktop._publish_menu_context()
            desktop._publish_menu_context()
        desktop.menu_context_requester.assert_called_once_with(7,shape_not_before_ms=100040)
        self.assertEqual(desktop.menu_context_pending['deadline'],110)
        self.assertEqual(desktop.menu_context_pending['hook_tick_ms'],8800)
        self.assertIn('published_clock',desktop.menu_context_pending)

    def test_read_cancel_is_outside_window_lock_and_bound_to_original_request(self):
        desktop=Desktop('http://localhost',Mock());desktop.menu_epoch=8;desktop.visible=False
        original={'id':'old','epoch':7};desktop.menu_context_active=original
        desktop.menu_context_canceller=Mock()
        desktop._cancel_closed_menu_context()
        desktop.menu_context_canceller.assert_called_once_with(original)
        self.assertIsNone(desktop.menu_context_active)
        desktop._cancel_closed_menu_context();self.assertEqual(desktop.menu_context_canceller.call_count,1)
        desktop.visible=True;desktop.menu_context_active={'id':'new','epoch':8}
        desktop._cancel_closed_menu_context();self.assertEqual(desktop.menu_context_canceller.call_count,1)

    def test_closed_or_expired_menu_never_publishes_and_read_retry_is_bounded(self):
        import time
        for visible,deadline in [(False,time.monotonic()+10),(True,time.monotonic()-1)]:
            desktop=Desktop('http://localhost',Mock());desktop.visible=visible;desktop.menu_epoch=7
            desktop.menu_context_pending={'epoch':7,'unpublished':True,'deadline':deadline}
            desktop.menu_context_requester=Mock();desktop._publish_menu_context()
            desktop.menu_context_requester.assert_not_called();self.assertIsNone(desktop.menu_context_pending)
        desktop.visible=True
        desktop.menu_context_pending={'epoch':7,'unpublished':True,'deadline':110}
        desktop.menu_context_requester=Mock(side_effect=PermissionError('read sharing'))
        with patch('backend.desktop.time.monotonic',return_value=100):
            with self.assertLogs(level='WARNING'):desktop._publish_menu_context()
            self.assertEqual(desktop.menu_context_delivery['phase'],'retrying')
            self.assertEqual(desktop.menu_context_pending['attempt'],1)
            self.assertEqual(desktop.menu_context_pending['epoch'],7)
            desktop._publish_menu_context()
            desktop.menu_context_requester.assert_called_once_with(7)
        with patch('backend.desktop.time.monotonic',return_value=100.26):
            with self.assertLogs(level='WARNING'):desktop._publish_menu_context()
            desktop._publish_menu_context()
        self.assertEqual(desktop.menu_context_requester.call_count,2)
        self.assertEqual(desktop.menu_context_delivery['phase'],'publish-failed')
        self.assertIsNone(desktop.menu_context_pending)

    def test_pending_read_retry_cannot_reopen_a_menu_or_unlock_a_different_epoch(self):
        for change in ('hide', 'reopen', 'shutdown', 'expire', 'ok'):
            with self.subTest(change=change):
                desktop=Desktop('http://localhost',Mock())
                desktop.visible=True
                desktop.menu_epoch=7
                target={'session':'old','document_id':3,'layer_ids':[42]}
                desktop.menu_context_pending={'epoch':7,'unpublished':True,'deadline':110,
                                              'text_target':target,'canvas_read':True}
                desktop.menu_context_requester=Mock(side_effect=[
                    PermissionError('sharing'), {'id':'second','epoch':7,'deadline':120}])
                with patch('backend.desktop.time.monotonic',return_value=100):
                    with self.assertLogs(level='WARNING'):
                        desktop._publish_menu_context()
                if change=='hide':desktop.visible=False
                if change=='reopen':desktop.menu_epoch=8
                if change=='shutdown':desktop.stop.set()
                with patch('backend.desktop.time.monotonic',return_value=107 if change=='expire' else 100.25):
                    desktop._publish_menu_context()
                    desktop._publish_menu_context()
                if change=='ok':
                    retry=desktop.menu_context_pending
                    self.assertEqual(desktop.menu_context_requester.call_count,2)
                    self.assertEqual((retry['id'],retry['attempt'],retry['deadline']),('second',1,106))
                    self.assertEqual(retry['text_target'],target)
                    self.assertTrue(retry['canvas_read'])
                else:
                    desktop.menu_context_requester.assert_called_once_with(7)
                    self.assertIsNone(desktop.menu_context_pending)
                    self.assertIsNone(desktop.menu_context_active)

    def test_hidden_owned_foreground_is_scoped_but_foreign_window_is_not(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.target, desktop.visible = 2, 1, False
        desktop.restore_pending = True  # An owned hide requested PS restoration.
        foreground = [2]
        desktop.gui = SimpleNamespace(GetForegroundWindow=lambda:foreground[0])
        desktop._is_menu_window = lambda hwnd:hwnd == 2
        desktop._is_photoshop = lambda hwnd:hwnd == 1
        desktop._workspace_root = lambda hwnd:1 if hwnd==1 else 0
        desktop.require_action_focus()
        foreground[0] = 3
        with self.assertRaisesRegex(RuntimeError, '仅在 Photoshop'):
            desktop.require_action_focus()
        desktop.target = 0
        foreground[0] = 2
        self.assertFalse(desktop._scope())

    def test_capslock_decision_is_logged_without_submitting_an_action(self):
        notify = Mock()
        desktop = Desktop('http://localhost', notify)
        event = {'type':'caps.trace','message':256,'process_scope':True,'blocked':True}
        desktop.native = SimpleNamespace(stdout=io.StringIO(json.dumps(event)+'\n'))
        with self.assertLogs(level='INFO') as logs:
            desktop._read_native_events()
        self.assertTrue(any('CapsLock hook decision' in item for item in logs.output))
        notify.assert_not_called()

    def test_hook_health_is_logged_without_submitting_an_action(self):
        notify = Mock()
        desktop = Desktop('http://localhost', notify)
        event = {'type':'hook.health','scan_us':12000,'renew_ok':True,'dropped_total':3}
        desktop.native = SimpleNamespace(stdout=io.StringIO(json.dumps(event)+'\n'))
        with self.assertLogs(level='INFO') as logs:
            desktop._read_native_events()
        self.assertTrue(any('Native hook health' in item and 'dropped_total' in item for item in logs.output))
        notify.assert_not_called()

    def test_activation_click_is_logged_without_submitting_an_action(self):
        notify = Mock()
        desktop = Desktop('http://localhost', notify)
        event = {'type':'activation.trace','message':513,'clicked_ps':True,'direct_switching':True}
        desktop.native = SimpleNamespace(stdout=io.StringIO(json.dumps(event)+'\n'))
        with self.assertLogs(level='INFO') as logs:
            desktop._read_native_events()
        self.assertTrue(any('Photoshop activation click' in item for item in logs.output))
        notify.assert_not_called()

    def test_caps_state_is_logged_without_submitting_an_action(self):
        notify = Mock()
        desktop = Desktop('http://localhost', notify)
        event = {'type':'caps.state','toggle_on':True,'previous':False,'tick_ms':123}
        desktop.native = SimpleNamespace(stdout=io.StringIO(json.dumps(event)+'\n'))
        with self.assertLogs(level='INFO') as logs:
            desktop._read_native_events()
        self.assertTrue(any('CapsLock system state' in item and 'toggle_on' in item for item in logs.output))
        notify.assert_not_called()

    def test_native_caps_toggle_is_not_a_leak_but_unexplained_toggle_is_logged(self):
        notify = Mock()
        desktop = Desktop('http://localhost', notify)
        desktop.hook_event_log = Mock()
        events = [dict(type='caps.state', process_scope=True, toggle_on=True, previous=False,
                       pid=17, tracked_down=False, **extra)
                  for extra in ({'intentional':True}, {'owned':True}, {'baseline':True}, {})]
        desktop.native = SimpleNamespace(stdout=io.StringIO(''.join(json.dumps(e)+'\n' for e in events)))
        desktop._read_native_events()
        desktop.hook_event_log.append.assert_called_once_with(
            'hook.caps_leaked', pid=17, toggle_on=True, tracked_down=False)
        notify.assert_not_called()

    def test_pie_is_centered_on_invocation_and_clamped_to_work_area(self):
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(960,520),1), (650,270,620,500))
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(1910,1030),1), (1300,540,620,500))
        self.assertEqual(pie_bounds((-1920,0,0,1080),(-1920,0,0,1040),(-960,520),1.5), (-1425,145,930,750))

    def test_color_editor_reserves_left_panel_without_displacing_radial_anchor(self):
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(960,520),1,color_editor=True),(310,210,920,620))
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(1330,520),2,color_editor=True),(30,0,1840,1040))
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(1910,1030),1,color_editor=True),(1000,420,920,620))

    def test_left_dock_keeps_radial_anchor_near_cursor_on_scaled_secondary_monitor(self):
        ps=(-1920,0,0,1080)
        work=(-1920,0,0,1040)
        bounds, anchor, right_panel=pie_layout(ps,work,(-1530,520),1.5,color_editor=True)
        self.assertTrue(right_panel)
        self.assertEqual(bounds[0]+anchor,-1530)
        self.assertEqual(bounds[1]+bounds[3]//2,520)
        bounds, anchor, right_panel=pie_layout(ps,work,(-1860,520),1.5,color_editor=True)
        self.assertTrue(right_panel)
        self.assertEqual(bounds[0]+anchor,-1620)

    def test_left_monitor_seam_preserves_original_layout_and_pointer_anchor(self):
        ps=(0,-29,7693,2061)
        work=(3840,-16,7680,2048)
        left_work=(0,0,3840,2064)
        for x in (3839,3877,3889,3947,3981,4129):
            for color_editor in (False,True):
                bounds, anchor, right_panel=pie_layout(ps,work,(x,744),2,color_editor=color_editor,left_work=left_work,right_inset=181)
                self.assertEqual(anchor,1300 if color_editor else 620)
                self.assertEqual(bounds[0]+anchor,x)
                self.assertFalse(right_panel)

    def test_adjacent_desktop_never_expands_the_photoshop_window(self):
        work=(3840,-16,7680,2048)
        for left in (3827,3840,4050):
            ps=(left,24,7200,1800)
            for scale in (1,1.5,2):
                for y in (30,900,1790):
                    bounds,anchor,flipped=pie_layout(ps,work,(left+40,y),scale,color_editor=True,left_work=(0,0,3840,2064))
                    x,top,width,height=bounds
                    self.assertTrue(flipped)
                    self.assertGreaterEqual(x,left)
                    self.assertLessEqual(x+width,ps[2])
                    self.assertGreaterEqual(top,ps[1])
                    self.assertLessEqual(top+height,ps[3])

    def test_left_monitor_gap_and_taskbar_keep_menu_in_photoshop_work_area(self):
        ps=(3827,-29,7693,2061)
        work=(3840,-16,7680,2048)
        for left_work in (None,(0,0,3800,2064),(0,300,3840,2064),(0,0,3840,700)):
            bounds, anchor, _=pie_layout(ps,work,(3889,744),2,left_work=left_work)
            self.assertEqual(bounds,(3840,244,1240,1000))
            self.assertEqual(anchor,400)

    def test_right_edge_uses_native_controls_and_shadow_width(self):
        ps=(3827,-29,7693,2061)
        work=(3840,-16,7680,2048)
        for color_editor in (False,True):
            for x, expected in ((7230,7230),(7654,7318)):
                bounds, anchor, editor_right=pie_layout(ps,work,(x,985),2,color_editor=color_editor,right_inset=181)
                self.assertEqual(bounds[0]+bounds[2],7680)
                self.assertEqual(bounds[0]+anchor,expected)
                self.assertEqual(bounds[1]+bounds[3]//2,985)
                self.assertFalse(editor_right)

    def test_home_grid_uses_wider_popup_and_clamps_at_monitor_edge(self):
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(960,520),1,home=True),(690,300,820,440))
        self.assertEqual(pie_bounds((0,0,1920,1080),(0,0,1920,1040),(1910,1030),1,home=True),(1100,600,820,440))
        self.assertEqual(pie_bounds((0,0,3840,2160),(0,0,3840,2080),(1920,1040),2,home=True),(1380,600,1640,880))

    def test_edges_keep_original_invocation_separate_from_clamped_center(self):
        # The physical press is also the native untouched-press exclusion.
        # It must not be replaced with the adjusted drawing anchor.
        for left,top,w,h in ((0,0,1920,1032),(-2560,-300,2560,1392),(1920,-900,3840,2080)):
            work=left,top,left+w,top+h
            for scale in (1,1.25,1.5,2):
                for color in (False,True):
                    for x in (left,left+1,left+w//2,left+w-2,left+w-1):
                        for y in (top,top+1,top+h//2,top+h-2,top+h-1):
                            press=[x,y]
                            bounds,anchor,flipped=pie_layout(work,work,press,scale,color_editor=color,right_inset=181)
                            px,py,width,height=bounds
                            self.assertEqual(press,[x,y])
                            self.assertTrue(left<=px<=x<px+width<=left+w)
                            self.assertTrue(top<=py<=y<py+height<=top+h)
                            self.assertTrue(0<anchor<width)
                            if x==left+w//2 and y==top+h//2:
                                self.assertEqual(py+height//2,y)
                                if color and w//2<round(650*scale):
                                    # Not enough room for the full editor on the left.
                                    self.assertTrue(flipped)
                                    self.assertEqual(anchor,round(230*scale))
                                else:
                                    self.assertEqual(px+anchor,x)
                            elif x!=left+w//2:
                                self.assertNotEqual(px+anchor,x)
                            else:
                                self.assertNotEqual(py+height//2,y)

    def test_hold_begin_requests_radial_layout_before_opening(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.visible = False
        desktop.open = Mock(return_value={'message':'opened'})
        desktop.hold_begin()
        desktop.open.assert_called_once_with(hold=True,origin=None,activate=False,trigger_tick=0)
        self.assertTrue(desktop.hold_active)

    def test_recovered_tab_pins_same_radial_once_without_a_second_release(self):
        desktop = Desktop('http://localhost', lambda action:None)
        guard = dict(root=42, focus=43, epoch=7)
        desktop._windows_tick = lambda: 1200
        desktop.input_focus = Mock(native_epoch=7)
        desktop.input_focus.shortcut_context.return_value = dict(guard, state='non-input')
        native = dict(workspace=True, root=42, focus=43)
        desktop.input_focus.native_sample.return_value = native
        desktop.gui = Mock()
        desktop.gui.GetForegroundWindow.return_value = 42
        desktop._scope = lambda:True
        desktop._menu_message = Mock()
        desktop._activate_held_menu = Mock()
        desktop.hwnd = 51
        desktop.open = Mock(side_effect=lambda **kw:setattr(desktop,'visible',True))
        def recover(tick=1000):
            desktop.recover_tab([-220,301],input_guard=guard,trigger_tick=tick)
        recover(949)
        recover(1201)
        native['focus'] = 44
        recover()
        native.update(focus=43, state='input')
        recover()
        native['state'] = 'non-input'
        desktop.input_focus.native_epoch = 8
        recover()
        desktop.input_focus.native_epoch = 7
        desktop.open.assert_not_called()
        recover()
        recover()
        desktop.hold_release()
        desktop.open.assert_called_once_with(hold=True,origin=[-220,301],activate=False,trigger_tick=1000)
        desktop._menu_message.assert_called_once_with(51,0x8010,1,0)
        desktop._activate_held_menu.assert_called_once_with()
        self.assertFalse(desktop.hold_active)

    def test_recovered_tab_accepts_floating_workspace_window_owned_by_root(self):
        desktop = Desktop('http://localhost', lambda action:None)
        guard = dict(root=42, focus=43, epoch=7)
        desktop._windows_tick = lambda: 1200
        desktop.input_focus = Mock(native_epoch=7)
        desktop.input_focus.shortcut_context.return_value = dict(guard, state='non-input')
        desktop.input_focus.native_sample.return_value = dict(workspace=True, root=42, focus=43)
        desktop.gui = Mock()
        desktop.gui.GetForegroundWindow.return_value = 99
        desktop._workspace_root = lambda hwnd: 42 if hwnd == 99 else 0
        desktop._scope = lambda: True
        desktop._menu_message = Mock()
        desktop._activate_held_menu = Mock()
        desktop.hwnd = 51
        desktop.open = Mock(side_effect=lambda **kw: setattr(desktop, 'visible', True))
        desktop.recover_tab([100, 200], input_guard=guard, trigger_tick=1050)
        desktop.open.assert_called_once_with(hold=True, origin=[100, 200], activate=False, trigger_tick=1050)
        desktop._menu_message.assert_called_once_with(51, 0x8010, 1, 0)
        desktop.visible = False
        desktop.open.reset_mock()
        desktop.gui.GetForegroundWindow.return_value = 100
        desktop.recover_tab([100, 200], input_guard=guard, trigger_tick=1050)
        desktop.open.assert_not_called()

    def test_trigger_clock_belongs_only_to_the_open_that_received_it(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.visible = False
        desktop._open = Mock()
        desktop.hold_begin(trigger_tick=123)
        desktop.toggle(trigger_tick=456)
        desktop.open(context=True)
        self.assertEqual([c.kwargs['trigger_tick'] for c in desktop._open.call_args_list], [123,456,0])

    def test_hold_release_is_once_and_hidden_menu_does_not_execute(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.visible, desktop.hold_active = 2, True, True
        desktop._scope = lambda:True
        desktop.gui = SimpleNamespace(SendMessageTimeout=Mock(return_value=(1,1)))
        desktop.hold_release()
        desktop.hold_release()
        desktop.gui.SendMessageTimeout.assert_called_once_with(2, 0x800e, 0, 0, 2, 500)
        desktop.gui.SendMessageTimeout.reset_mock()
        desktop.hold_active, desktop.visible = True, False
        desktop.hold_release()
        desktop.gui.SendMessageTimeout.assert_not_called()

    def test_short_tap_pins_in_place_and_ignores_later_release(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.visible, desktop.hold_active = 2, True, True
        desktop._scope = lambda:True
        def opened(**kwargs):
            desktop.visible = True
            return {'message':'opened'}
        desktop.open = Mock(side_effect=opened)
        desktop.target=1
        desktop._workspace_root=lambda hwnd:hwnd
        desktop.gui=SimpleNamespace(SendMessageTimeout=Mock(return_value=(1,1)),
            GetWindow=Mock(return_value=1),GetForegroundWindow=Mock(return_value=1),SetForegroundWindow=Mock())
        desktop.hold_pin()
        desktop.gui.SetForegroundWindow.assert_called_once_with(2)
        desktop.open.assert_not_called()
        self.assertFalse(desktop.hold_active)
        desktop.gui.SendMessageTimeout.assert_called_once_with(2, 0x8010, 1, 0, 2, 500)
        desktop.hold_release()
        self.assertEqual(desktop.gui.SendMessageTimeout.call_count, 1)

    def test_release_uses_frozen_keyup_coordinates_including_negative_monitor(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.visible, desktop.hold_active = 2, True, True
        desktop._scope = lambda:True
        desktop.gui = SimpleNamespace(SendMessageTimeout=Mock(return_value=(1,1)))
        desktop.hold_release(cursor=[-250, 730])
        desktop.gui.SendMessageTimeout.assert_called_once_with(2, 0x8015, -250, 730, 2, 500)
        desktop.hold_release(cursor=[-100, 900])
        self.assertEqual(desktop.gui.SendMessageTimeout.call_count, 1)
    def test_deferred_begin_keeps_the_original_physical_press_position(self):
        desktop=Desktop('http://localhost',lambda action:None);desktop.open=Mock(return_value={'message':'opened'})
        desktop.hold_begin(cursor=[-400,200])
        desktop.open.assert_called_once_with(hold=True,origin=[-400,200],activate=False,trigger_tick=0)

    def test_hold_release_after_focus_change_cancels_without_execution(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.visible, desktop.hold_active = 2, True, True
        desktop._scope = lambda:False
        desktop.hide = Mock(return_value={'message':'closed'})
        desktop.gui = SimpleNamespace(SendMessageTimeout=Mock(return_value=(1,1)))
        desktop.hold_release()
        desktop.hide.assert_called_once_with(restore=False)
        desktop.gui.SendMessageTimeout.assert_not_called()

    def test_capslock_closes_input_paused_menu(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.visible = True
        desktop._scope = lambda:True
        desktop.require_action_focus = Mock(side_effect=RuntimeError('input paused'))
        desktop.hide = Mock(return_value={'message':'closed'})
        self.assertEqual(desktop.toggle()['message'], 'closed')
        desktop.require_action_focus.assert_not_called()

    def test_preview_close_hides_immediately_and_preserves_cancel_transaction(self):
        from backend.mask_preview import MaskPreview
        from tests.test_mask_preview import paint
        for in_scope in (True,False):
            desktop=Desktop('http://localhost',lambda action:None)
            desktop.hwnd,desktop.target,desktop.visible=2,1,True
            desktop._scope=lambda:in_scope
            desktop._is_menu_window=lambda h:False
            desktop._is_photoshop=lambda h:h==1
            desktop.gui=SimpleNamespace(GetForegroundWindow=lambda:1 if in_scope else 3,
                IsWindow=lambda h:True,ShowWindow=Mock(),SetForegroundWindow=Mock())
            desktop.event=Mock()
            preview=MaskPreview(desktop.menu_epoch,paint());desktop.mask_preview=preview
            desktop.hide()
            self.assertEqual(preview.phase,'cancel')
            self.assertFalse(desktop.visible)
            self.assertTrue(preview.feedback_shown)
            desktop.event.assert_not_called()
            desktop.gui.ShowWindow.assert_called_once_with(2,0)
            desktop.gui.SetForegroundWindow.assert_not_called()

    def test_hide_restores_ps_even_if_showwindow_changes_foreground(self):
        for initial in (2, 4):  # Main menu and floating ImGui submenu.
            desktop = Desktop('http://localhost', lambda action:None)
            desktop.hwnd, desktop.target, desktop.visible = 2, 1, True
            foreground = [initial]
            desktop._is_menu_window = lambda hwnd: hwnd in (2, 4)
            desktop._is_photoshop = lambda hwnd: hwnd == 1
            desktop.gui = SimpleNamespace(
                GetForegroundWindow=lambda:foreground[0], IsWindow=lambda hwnd:True,
                ShowWindow=lambda *args:foreground.__setitem__(0, 3),
                SetForegroundWindow=lambda hwnd:foreground.__setitem__(0, hwnd))
            desktop.hide()
            self.assertEqual(foreground[0], 1)
            self.assertFalse(desktop.visible)

    def test_right_close_route_restores_focus_and_allows_fresh_hold(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.target = 2, 1
        desktop.visible = desktop.hold_active = True
        foreground = [2]
        desktop._is_menu_window = lambda hwnd: hwnd == 2
        desktop._is_photoshop = lambda hwnd: hwnd == 1
        desktop.gui = SimpleNamespace(
            GetForegroundWindow=lambda:foreground[0], IsWindow=lambda hwnd:True,
            ShowWindow=lambda *args:foreground.__setitem__(0, 3),
            SetForegroundWindow=lambda hwnd:foreground.__setitem__(0, hwnd))
        # Native right cancellation now sends Hide, not focus-neutral Dismiss.
        desktop.hide()
        self.assertEqual(foreground[0], 1)
        self.assertFalse(desktop.hold_active)
        def reopen(**kwargs):
            self.assertEqual(foreground[0], desktop.target)
            desktop.visible = True
            return {'message':'opened'}
        desktop.open = Mock(side_effect=reopen)
        desktop.hold_begin()
        self.assertTrue(desktop.visible and desktop.hold_active)
        desktop.open.assert_called_once_with(hold=True,origin=None,activate=False,trigger_tick=0)

    def test_close_never_restores_over_another_application(self):
        desktop = Desktop('http://localhost', lambda action:None)
        desktop.hwnd, desktop.target, desktop.visible = 2, 1, True
        desktop._is_menu_window = lambda hwnd: hwnd == 2
        desktop._is_photoshop = lambda hwnd: hwnd == 1
        desktop.gui = SimpleNamespace(GetForegroundWindow=lambda:3,
            IsWindow=lambda hwnd:True, ShowWindow=Mock(), SetForegroundWindow=Mock())
        desktop.hide()
        desktop.gui.SetForegroundWindow.assert_not_called()


class MenuReopenTests(unittest.IsolatedAsyncioTestCase):
    async def test_canvas_shape_query_is_bound_to_the_open_menu(self):
        from backend.uxp_bridge import UxpBridge
        bridge=Mock(spec=UxpBridge)
        bridge.busy=False
        desktop=SimpleNamespace(menu_epoch=8,visible=True,require_action_focus=Mock(),
                                require_menu_layer_target=Mock(),_send_menu_event=Mock())
        app=SimpleNamespace(bridge=bridge,desktop=desktop,require_uxp_enabled=Mock(),
                            operation_lock=asyncio.Lock(),panel_lock=asyncio.Lock(),
                            photoshop_launcher=SimpleNamespace(active=False))
        style={'fill':[107,72,84],'stroke':None,'width':1,'dash':'solid'}
        app._restore_canvas_shape=Application._restore_canvas_shape.__get__(app)
        request={'menu_epoch':8,'params':{'tool':'tool.pen'}}
        async def execute(name,before_dispatch,inspect_tool,prepare_tool):
            self.assertTrue(prepare_tool)
            self.assertTrue(inspect_tool)
            await before_dispatch({'active_layer_id':3})
            if reopen:desktop.menu_epoch+=1
            return {'target':{'active_layer_id':3},'result':json.dumps({'tool_style':style,'style_source':'stamp'})}
        bridge.execute=execute
        reopen=False
        await Application.read_canvas_shape(app,request)
        desktop._send_menu_event.assert_called_once_with({'type':'canvas.shape.style','epoch':8,'tool':'tool.pen','style':style})
        self.assertEqual(app.canvas_shape_source,(8,'tool.pen','stamp',None))
        desktop._send_menu_event.reset_mock()
        reopen=True
        with self.assertLogs(level='ERROR'):
            await Application.read_canvas_shape(app,request)
        self.assertIsNone(app.canvas_shape_source)
        desktop._send_menu_event.assert_not_called()

        # Escape during a slow preparation must restore exactly this request.
        cancelled=[]
        async def prepared(name,**kw):
            if kw.get('cancel_tool'):
                cancelled.append(kw)
                return {}
            target={'active_layer_id':3}
            await kw['before_dispatch'](target)
            desktop.visible=False
            return {'target':target,'result':json.dumps({'prepared':True,'tool_style':style,'style_source':'pre'})}
        desktop.menu_epoch=8
        bridge.execute=prepared
        with self.assertLogs(level='ERROR'):
            await Application.read_canvas_shape(app,request)
        await Application.cancel_canvas_shape(app,8)
        self.assertEqual(cancelled,[{'cancel_tool':True,'style_source':'pre','frozen_target':{'active_layer_id':3}}])
        desktop._send_menu_event.assert_not_called()
        app.canvas_shape_source=(9,'tool.pen','next',{'active_layer_id':4})
        await Application.cancel_canvas_shape(app,8)
        self.assertEqual(app.canvas_shape_source[2],'next')
        self.assertEqual(len(cancelled),1)

    async def test_busy_feedback_precedes_target_read_and_menu_can_reopen(self):
        with tempfile.TemporaryDirectory() as folder:
            started, release = asyncio.Event(), asyncio.Event()
            events = []
            class Bridge:
                busy = False
                async def execute(self, name, before_dispatch=None):
                    self.busy = True
                    self.event_seen = any(e.get('busy') and e.get('action') == name for e in events)
                    started.set()
                    await release.wait()
                    try:
                        await before_dispatch({})
                    finally:
                        self.busy = False
            bridge = Bridge()
            app = Application(15190, bridge=bridge, runtime=folder)
            desktop = SimpleNamespace(menu_epoch=1, visible=False, require_action_focus=lambda:None, hide=Mock())
            def reopen():
                desktop.menu_epoch += 1
                desktop.visible = True
            desktop.hold_begin = reopen
            app.desktop = desktop
            async def broadcast(event):events.append(event)
            app.broadcast = broadcast
            operation = asyncio.create_task(app.dispatch('action.execute', {'name':'label.red', 'menu_epoch':1}))
            await asyncio.wait_for(started.wait(), 2)
            self.assertTrue(bridge.event_seen)
            await asyncio.wait_for(app.dispatch('panel.hold_begin', {}), 1)
            self.assertTrue(desktop.visible)
            release.set()
            result = await operation
            self.assertTrue(result['cancelled'])
            self.assertIn('重新打开', result['message'])
            self.assertFalse(any(e.get('type')=='notice' and e.get('ok') is False for e in events))
            desktop.hide.assert_not_called()
            self.assertEqual(events[-1], {'type':'operation','busy':False})
            app.control.close()

    async def test_old_action_waiting_on_panel_lock_cannot_execute_after_reopen(self):
        with tempfile.TemporaryDirectory() as folder:
            bridge=SimpleNamespace(busy=False,execute=Mock())
            app=Application(15190,bridge=bridge,runtime=folder)
            app.desktop=SimpleNamespace(menu_epoch=1,require_action_focus=lambda:None,hide=Mock())
            async def broadcast(event):pass
            app.broadcast=broadcast
            await app.panel_lock.acquire()
            old=asyncio.create_task(app.dispatch('action.execute',{'name':'select','menu_epoch':1}))
            await asyncio.sleep(0)
            app.desktop.menu_epoch=2
            app.panel_lock.release()
            result=await old
            self.assertIn('旧菜单操作',result['message'])
            bridge.execute.assert_not_called()
            app.desktop.hide.assert_not_called()

    async def test_old_hide_waiting_on_panel_lock_does_not_close_new_pin(self):
        with tempfile.TemporaryDirectory() as folder:
            app = Application(15190, bridge=SimpleNamespace(busy=False), runtime=folder)
            app.desktop = SimpleNamespace(menu_epoch=1, hide=Mock())
            await app.panel_lock.acquire()
            stale = asyncio.create_task(app.dispatch('panel.hide', {'menu_epoch':1}))
            await asyncio.sleep(0)
            app.desktop.menu_epoch = 2
            app.panel_lock.release()
            await stale
            app.desktop.hide.assert_not_called()

    async def test_fast_reopen_survives_previous_operation_completion(self):
        with tempfile.TemporaryDirectory() as folder:
            started, release = asyncio.Event(), asyncio.Event()
            class Bridge:
                busy = False
                async def execute(self, name, before_dispatch=None):
                    self.busy = True
                    if before_dispatch:
                        await before_dispatch({'document_id':1,'active_layer_id':2,'layer_ids':[2]})
                    started.set()
                    await release.wait()
                    self.busy = False
                    return {'message':'done'}
            desktop = SimpleNamespace(visible=True, require_action_focus=lambda:None)
            def hide():
                desktop.visible = False
            desktop.hide = Mock(side_effect=hide)
            app = Application(15190, bridge=Bridge(), runtime=folder)
            app.desktop = desktop
            async def broadcast(event):
                pass
            app.broadcast = broadcast
            for _ in range(100):
                desktop.visible = True
                started.clear(); release.clear()
                operation = asyncio.create_task(app.dispatch('action.execute', {'name':'color'}))
                await asyncio.wait_for(started.wait(), 2)
                self.assertFalse(desktop.visible, 'Old menu must close before COM starts')
                desktop.visible = True  # A fresh CapsLock menu during COM.
                release.set()
                await operation
                self.assertTrue(desktop.visible, 'Completion must not close the newly opened menu')
            self.assertEqual(desktop.hide.call_count, 100)
            app.control.close()

    async def test_busy_status_preserves_connection_without_waiting_for_com(self):
        bridge = PhotoshopBridge()
        try:
            bridge._status = lambda:{'connected':True, 'document':'test.psd', 'message':'connected'}
            await bridge.status()
            bridge.busy = True
            bridge._status = Mock(side_effect=AssertionError('Busy status must not query COM'))
            status = await bridge.status()
            self.assertTrue(status['connected'])
            self.assertEqual(status['document'], 'test.psd')
            self.assertTrue(status['busy'])
            bridge._status.assert_not_called()
        finally:
            bridge.busy = False
            await bridge.close()
