import time,unittest,json,tempfile,threading
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock,patch
from backend.layer_context import validate,flags,require_menu_target,unavailable
from backend.tasks import TaskCancelled
from backend.desktop import Desktop
from backend.uxp_bridge import UxpBridge

class LayerContextTests(unittest.TestCase):
    def setUp(self):
        self.now=time.time()*1000
        self.value={'schema':1,'session':'one','document_id':12,'layer_ids':[2],
                    'kind':'pixel','mask':15,'plugin_time_ms':self.now,'same_parent':True}
    def test_empty_canvas_only_enables_tool_defaults_for_a_verified_document(self):
        value=dict(self.value,kind='none',layer_ids=[],mask=0)
        target=dict(session='one',document_id=12,layer_ids=[],active_layer_id=None)
        self.assertTrue(flags(value)&(1<<27))
        require_menu_target(value,'tool.pen',target)
        for invalid in [dict(value,document_id=None),dict(value,kind='unknown'),dict(value,selection_count=1)]:
            self.assertFalse(flags(invalid)&(1<<27))
            with self.assertRaises(TaskCancelled):require_menu_target(invalid,'tool.pen',target)
        for key,item in [('session','new'),('active_layer_id',2),('document_id',13),('layer_ids',[2])]:
            with self.assertRaises(TaskCancelled):require_menu_target(value,'tool.pen',dict(target,**{key:item}))
        for action in ['shape.paint','copyStyle','pasteStyle','label.red']:
            with self.assertRaises(TaskCancelled):require_menu_target(value,action,target)

    def test_document_creation_requires_confirmed_empty_selection_and_matching_document(self):
        raw=dict(self.value,kind='none',layer_ids=[],mask=0,selection_count=0,quick_mask=123)
        target=dict(session='one',document_id=12,layer_ids=[],active_layer_id=None)
        checked=validate(raw,'one',self.now)
        self.assertEqual((flags(checked)>>32)&127,123)
        for name in ('layer.new','layer.solid','adjustment.curves','adjustment.hueSaturation',
                     'adjustment.colorBalance','adjustment.blackWhite'):
            require_menu_target(checked,name,target)
        for name in ('layer.group','label.red','select','copyStyle','moveToTop'):
            with self.assertRaises(TaskCancelled):require_menu_target(checked,name,target)
        for change in (dict(session='old'),dict(document_id=9),dict(active_layer_id=2),dict(layer_ids=[2])):
            with self.assertRaises(TaskCancelled):require_menu_target(checked,'layer.new',dict(target,**change))
        for change in (dict(quick_mask=127),dict(kind='unknown'),dict(selection_count=False),
                       dict(active_layer_id=1),dict(document_id=None),dict(selection_count=1)):
            self.assertEqual(validate(dict(raw,**change),'one',self.now),unavailable())

    def test_rejects_stale_future_session_and_partial_selection(self):
        for changes in ({'session':'old'},{'plugin_time_ms':self.now-2100},
                        {'plugin_time_ms':self.now+1},{'layer_ids':[2,2]},
                        {'layer_ids':[True]},{'mask':16},{'kind':'none'},
                        {'background':True},{'kind':'unknown'}):
            self.assertEqual(validate({**self.value,**changes},'one',self.now)['mask'],0)
        self.assertEqual(validate(self.value,'one',self.now)['mask'],15)
    def test_gradient_invitation_requires_single_unlocked_eligible_target(self):
        def invitation(**kw):
            return validate({**self.value,'gradient_invitation':'style',**kw},'one',self.now).get('gradient_invitation')
        for kind in ('pixel','group','smart','adjustment','text'):
            self.assertEqual(invitation(kind=kind),'style')
            self.assertIsNone(invitation(kind=kind,gradient_invitation='convert'))
        for changes in ({'kind':'mixed'},{'locked':True},{'layer_ids':[2,3]},{'session':'old'},
                        {'gradient_invitation':'unknown'},{'plugin_time_ms':self.now-3000}):
            self.assertIsNone(invitation(**changes))
        for route in ('convert','split','style'):
            self.assertEqual(invitation(kind='shape-fill',gradient_invitation=route),route)

    def test_packed_metadata_preserves_old_panel_bits(self):
        value=validate(self.value,'one',self.now)
        packed=flags(value)
        self.assertEqual(packed&63,0)
        self.assertTrue(packed&64);self.assertEqual((packed>>8)&15,15)
        self.assertEqual((packed>>12)&15,2);self.assertEqual((packed>>17)&255,1)
        self.assertEqual((flags(unavailable())>>8)&15,0)
    def test_only_verified_object_metadata_enables_text_source(self):
        from backend import text_object
        from tests.test_text_object import SOURCE
        xmp=text_object.write('',SOURCE).replace('</rdf:Description>',
            '<pxText:render xmlns:pxText="'+text_object.NAMESPACE+'">'+'a'*64+'</pxText:render></rdf:Description>')
        candidate={**self.value,'kind':'smart','text_source_xmp':xmp}
        confirmed=validate(candidate,'one',self.now)
        self.assertNotIn('text_source_xmp',confirmed)
        self.assertTrue(flags(confirmed)&(1<<58))
        self.assertFalse(flags(confirmed)&(1<<60))
        for changes in ({'text_source_xmp':None,'text_source':True},{'locked':True},
                        {'layer_ids':[2,3]},{'kind':'pixel'},
                        {'text_source_xmp':xmp.replace('MicrosoftYaHei','ChangedFont')}):
            result=validate({**candidate,**changes},'one',self.now)
            self.assertFalse(flags(result)&(1<<58))
    def test_only_verified_table_source_sets_caps_table_label_bit(self):
        from backend import text_object
        from tests.test_text_object import SOURCE
        table={'schema':3,'canvas':SOURCE['canvas'],'table':[['One','Two']]}
        xmp=text_object.write('',table).replace('</rdf:Description>',
            '<pxText:render xmlns:pxText="'+text_object.NAMESPACE+'">'+'a'*64+'</pxText:render></rdf:Description>')
        candidate={**self.value,'kind':'smart','text_source_xmp':xmp}
        confirmed=validate(candidate,'one',self.now)
        self.assertEqual(flags(confirmed)&((1<<58)|(1<<60)),(1<<58)|(1<<60))
        for changes in ({'text_source_xmp':None,'table_source':True}, {'locked':True}, {'layer_ids':[2,3]},
                        {'text_source_xmp':xmp.replace('One','Changed')}, {'session':'obsolete'}):
            self.assertFalse(flags(validate({**candidate,**changes},'one',self.now))&(1<<60))
    def test_quick_capabilities_use_high_bits_and_frozen_selection(self):
        value={**self.value,'quick_mask':127}
        self.assertEqual(flags(value)>>32,127)
        require_menu_target(value,'layer.new',value)
        require_menu_target(value,'adjustment.blackWhite',value)
        with self.assertRaisesRegex(RuntimeError,'不可用'):
            require_menu_target({**value,'quick_mask':3},'layer.group',value)
        with self.assertRaisesRegex(RuntimeError,'已改变'):
            require_menu_target(value,'layer.solid',{**value,'document_id':99})
        self.assertEqual(validate({**value,'quick_mask':128},'one',self.now)['mask'],0)
    def test_frozen_target_rejects_document_session_and_selection_changes(self):
        require_menu_target(self.value,'label.red',self.value)
        for changes in ({'session':'two'},{'document_id':99},{'layer_ids':[3]}):
            with self.assertRaisesRegex(RuntimeError,'已改变'):
                require_menu_target(self.value,'label.red',{**self.value,**changes})
        with self.assertRaisesRegex(RuntimeError,'不可用'):
            require_menu_target({**self.value,'mask':2},'moveToTop',self.value)
    def test_dispatch_uses_frozen_snapshot_without_reading_provider(self):
        desktop=Desktop('http://localhost',Mock())
        desktop.layer_context_provider=Mock(side_effect=AssertionError('No IPC in menu dispatch'))
        desktop.menu_layer_context=dict(self.value)
        desktop.layer_context={**self.value,'layer_ids':[3]}
        desktop.require_menu_layer_target('label.blue',self.value)
        desktop.layer_context_provider.assert_not_called()
    def test_open_freezes_memory_snapshot_and_adds_no_provider_read(self):
        d=Desktop('http://localhost',Mock());d.hwnd=2
        foreground=[1]
        d.layer_context_provider=Mock(side_effect=AssertionError('No disk/UXP wait in open'))
        d.layer_context=dict(self.value)
        d.gui=SimpleNamespace(GetForegroundWindow=lambda:foreground[0],IsWindow=lambda h:True,
            IsIconic=lambda h:False,IsWindowVisible=lambda h:True,IsWindowEnabled=lambda h:True,
            GetClassName=lambda h:'Photoshop' if h==1 else 'PhotoshopMenuImGui',
            GetWindowText=lambda h:'test @ 100%',GetWindowRect=lambda h:(0,0,1000,1000),
            GetAncestor=lambda h,mode:h,WindowFromPoint=lambda p:1,SetWindowLong=Mock(),
            SetWindowPos=Mock(),SendMessageTimeout=Mock(return_value=(1,1)),ShowWindow=Mock(),
            SetForegroundWindow=lambda h:foreground.__setitem__(0,h))
        with patch('win32process.GetWindowThreadProcessId',side_effect=lambda h:(1,10 if h==1 else 20)), \
             patch('win32api.GetCursorPos',return_value=(500,500)), \
             patch('win32api.GetMonitorInfo',return_value={'Work':(0,0,1000,1000)}), \
             patch('win32api.MonitorFromPoint',return_value=1):
            import ctypes
            from ctypes import wintypes as W
            class CopyData(ctypes.Structure):
                _fields_=[('tag',ctypes.c_size_t),('size',W.DWORD),('data',ctypes.c_void_p)]
            received=[]
            def message(hwnd, code, unused, address, send_flags, timeout):
                self.assertEqual((hwnd,code),(2,0x4a))
                packet=CopyData.from_address(address)
                self.assertEqual(packet.tag,0x4d4f504e)
                self.assertEqual(ctypes.string_at(packet.data+packet.size-1,1),b"\0")
                received.append(json.loads(ctypes.string_at(packet.data,packet.size-1)))
                return 1,1
            d.gui.SendMessageTimeout.side_effect=message
            d._open(hold=True,origin=(480,510))
        d.layer_context_provider.assert_not_called()
        d.gui.SendMessageTimeout.assert_called_once()
        self.assertEqual(received[0]['epoch'],d.menu_epoch)
        self.assertEqual(received[0]['origin'],[480,510])
        self.assertEqual((received[0]['flags']>>8)&15,15)
        self.assertEqual(received[0]['shape'],{'available':False})
        d.layer_context={'kind':'background','mask':0}
        self.assertEqual(d.menu_layer_context['kind'],'pixel')
    def test_partial_overwrite_keeps_only_fresh_same_session_cache(self):
        with tempfile.TemporaryDirectory() as temp:
            folder=Path(temp);bridge=UxpBridge(task_history=folder/'tasks.json',config=folder/'config.json')
            bridge.transport=SimpleNamespace(folder=folder)
            heartbeat=folder/'probe-last.json';heartbeat.write_text(json.dumps({'session':'one'}))
            source=folder/'layer-context.json';source.write_text(json.dumps(self.value))
            self.assertEqual(bridge.read_layer_context()['mask'],15)
            source.write_text('{')
            self.assertEqual(bridge.read_layer_context()['mask'],15)
            heartbeat.write_text(json.dumps({'session':'two'}))
            self.assertEqual(bridge.read_layer_context()['mask'],0)
            bridge.layer_context={**self.value,'plugin_time_ms':self.now-2100}
            self.assertEqual(bridge.read_layer_context()['mask'],0)
            bridge.executor.shutdown(wait=True)
    def test_type_cache_updates_while_ui_window_lock_is_busy(self):
        d=Desktop('http://localhost',Mock());updated=threading.Event()
        d.gui=SimpleNamespace(GetForegroundWindow=lambda:42)
        d._is_photoshop=lambda hwnd:hwnd==42
        def provider():updated.set();return dict(self.value)
        d.layer_context_provider=provider
        worker=threading.Thread(target=d._monitor_layer_context)
        try:
            with d.window_lock:
                worker.start()
                self.assertTrue(updated.wait(.5),'Type cache blocked behind window/UIA lock')
                deadline=time.monotonic()+.5
                while not d.layer_context and time.monotonic()<deadline:time.sleep(.001)
                self.assertEqual(d.layer_context['mask'],15)
        finally:d.stop.set();d.layer_wake.set();worker.join(1)
        self.assertFalse(worker.is_alive())
    def test_type_monitor_skips_uxp_discovery_outside_photoshop(self):
        d=Desktop('http://localhost',Mock())
        d.gui=SimpleNamespace(GetForegroundWindow=Mock(side_effect=[17,42,17]))
        d._is_photoshop=lambda hwnd:hwnd==42
        d.stop=Mock()
        d.stop.is_set.side_effect=[False,False,False,True]
        d.layer_wake=Mock()
        d.layer_context_provider=Mock(return_value=dict(self.value))
        d._monitor_layer_context()
        d.layer_context_provider.assert_called_once_with()
        self.assertEqual([call.args[0] for call in d.layer_wake.wait.call_args_list],[2,.04,2])
        self.assertEqual(d.layer_context['kind'],'unknown')

    def test_native_focus_transitions_wake_sleeping_observers(self):
        d=Desktop('http://localhost',Mock())
        d.gui=SimpleNamespace(GetForegroundWindow=Mock(side_effect=[42,42,17]))
        d._is_photoshop=lambda hwnd:hwnd==42
        d.status_changed=Mock()
        d.layer_wake=Mock()
        d.window_wake=Mock()
        d.input_language=Mock()
        d.input_focus=Mock()
        d.native=SimpleNamespace(stdout=[json.dumps({'type':'input.language.activity','hwnd':hwnd})
                                         for hwnd in (42,43,17)])
        d._read_native_events()
        self.assertEqual(d.status_changed.call_count,2)
        self.assertEqual(d.layer_wake.set.call_count,2)
        self.assertEqual(d.window_wake.set.call_count,2)
        self.assertEqual(d.input_language.activity.call_count,3)
        self.assertEqual(d.input_focus.focus_changed.call_count,3)
        self.assertFalse(d.photoshop_foreground)

    def test_thumbnail_arms_by_panel_and_fresh_text_source_across_host_versions(self):
        desktop=Desktop('http://localhost',Mock())
        desktop.gui=Mock()
        desktop.gui.GetForegroundWindow.return_value=10
        desktop.gui.WindowFromPoint.return_value=20
        desktop.gui.GetClassName.return_value='PSViewC'
        desktop._workspace_root=lambda hwnd:hwnd
        desktop.thumbnail_allowed=lambda:True
        desktop.menu_context_requester=Mock()
        desktop.panel_context=Mock()
        desktop.panel_context.layer_list_window.return_value=20
        desktop.layer_context={**self.value,'kind':'smart'}
        desktop._text_thumbnail_source_stamp=Mock(return_value=self.now)
        desktop._thumbnail_tick=lambda:1000
        with patch.dict('sys.modules',{'win32api':Mock()}):
            for host in ('23.3.0','24.0.1','24.7.5','25.5.1','27.0.0',''):
                with self.subTest(host=host):
                    desktop.pattern_host_version=host
                    candidate=desktop._text_thumbnail_candidate(None)
                    self.assertEqual(candidate['selection'],('one',12,2))
                    self.assertGreater(candidate['config'][2],0)
            desktop._text_thumbnail_source_stamp.return_value=0
            self.assertEqual(desktop._text_thumbnail_candidate(None)['config'],[10,20,0,0])
            desktop.thumbnail_window=None
            desktop.panel_context.layer_list_window.return_value=0
            desktop.panel_context.docked_layer_list_window.return_value=0
            desktop._text_thumbnail_source_stamp.return_value=self.now
            self.assertEqual(desktop._text_thumbnail_candidate(None)['config'],[0,0,0,0])
            desktop.gui.WindowFromPoint.return_value=10
            desktop.thumbnail_docked_window=None
            desktop.panel_context.docked_layer_list_window.return_value=25
            desktop.thumbnail_source=(('one',12,2),self.now)
            candidate=desktop._text_thumbnail_candidate(None)
            self.assertEqual(candidate['config'][:2],[10,25])
            self.assertGreater(candidate['config'][2],0)
            self.assertTrue(desktop._text_thumbnail_source_stamp.call_args.kwargs['refresh'])

    def test_thumbnail_click_uses_fresh_selection_after_slow_read_and_checks_workspace(self):
        desktop=Desktop('http://localhost',Mock())
        desktop.gui=Mock()
        desktop.gui.GetForegroundWindow.return_value=11
        desktop._workspace_root=lambda hwnd:10 if hwnd in (10,11) else hwnd
        desktop.require_action_focus=Mock()
        desktop.thumbnail_allowed=lambda:True
        desktop.thumbnail_generation=7
        desktop.thumbnail_target={'config':[10,20,7,1650],'selection':('one',12,2)}
        desktop.layer_context={**self.value,'kind':'smart'}
        event={'root':10,'hwnd':20,'identity':7,'tick':1000}
        desktop._thumbnail_tick=lambda:1020
        accepted=desktop.require_text_thumbnail(event)
        self.assertEqual(accepted['thumbnail_owner'],10)
        desktop._thumbnail_tick=lambda:2000
        desktop.thumbnail_target=None
        self.assertIsNone(desktop.require_text_thumbnail(event))
        self.assertIsNotNone(desktop.require_text_thumbnail(event,accepted=accepted))
        desktop.gui.GetForegroundWindow.return_value=99
        self.assertIsNone(desktop.require_text_thumbnail(event,accepted=accepted))
        desktop.gui.GetForegroundWindow.return_value=11
        desktop.layer_context={**desktop.layer_context,'session':'other'}
        self.assertIsNone(desktop.require_text_thumbnail(event,accepted=accepted))

    def test_native_mouse_activation_wakes_thumbnail_observer_before_ime(self):
        d=Desktop('http://localhost',Mock())
        d.gui=SimpleNamespace(GetForegroundWindow=Mock(side_effect=[42,42,17,17]))
        d._is_photoshop=lambda hwnd:hwnd==42
        d.status_changed=Mock()
        d.layer_wake=Mock()
        d.window_wake=Mock()
        d.native=SimpleNamespace(stdout=[json.dumps({'type':'activation.foreground','foreground':hwnd})
                                        for hwnd in (42,42,42,17)])
        d._read_native_events()
        # The queued event may lag a real focus change. The live foreground
        # wakes both observers once on entry and once on exit.
        self.assertEqual(d.layer_wake.set.call_count,2)
        self.assertEqual(d.window_wake.set.call_count,2)
        self.assertEqual(d.status_changed.call_count,2)
        self.assertFalse(d.photoshop_foreground)

    def test_precise_wall_clock_prevents_coarse_tick_false_future_rejection(self):
        from backend import wall_clock
        precise_ms = 1_798_560_796_455.2
        # Simulate Windows GetSystemTimeAsFileTime lagging GetSystemTimePreciseAsFileTime
        # by 12 ms while UXP Date.now() produced plugin_time_ms=1798560796451.
        snapshot = {**self.value, 'plugin_time_ms': 1_798_560_796_451}
        future = {**self.value, 'plugin_time_ms': 1_798_560_796_456}
        with patch.object(wall_clock, '_PRECISE_FILETIME', object()), \
             patch.object(wall_clock, '_precise_filetime_100ns', return_value=int(precise_ms * 10000)):
            checked = validate(snapshot, 'one')
            self.assertEqual(checked['mask'], 15)
            self.assertEqual(checked['layer_ids'], [2])
            # Truly future timestamps remain strictly rejected.
            self.assertEqual(validate(future, 'one'), unavailable())
        # Respects patched time.time in unit tests even when precise clock is available.
        with patch.object(wall_clock, '_PRECISE_FILETIME', object()), \
             patch.object(wall_clock, '_precise_filetime_100ns', side_effect=AssertionError('should use patched clock')), \
             patch('backend.layer_context.time.time', return_value=1_798_560_796.452):
            self.assertEqual(validate(snapshot, 'one')['mask'], 15)
            self.assertEqual(validate(future, 'one'), unavailable())

if __name__=='__main__':unittest.main()

class DocumentSortTargetTests(unittest.TestCase):
    def test_individual_smart_allows_cross_parent_but_rejects_locks_and_stale_target(self):
        value={'session':'s','document_id':1,'layer_ids':[2,3],'kind':'mixed','same_parent':False}
        require_menu_target(value,'convertSmartObjectsIndividually',value)
        for change in ({'locked':True},{'background':True},{'kind':'unknown'}):
            with self.assertRaises(TaskCancelled):require_menu_target({**value,**change},'convertSmartObjectsIndividually',value)
        with self.assertRaises(TaskCancelled):require_menu_target(value,'convertSmartObjectsIndividually',{**value,'layer_ids':[2]})
    def test_document_sort_rejects_locked_background_cross_parent_and_stale_selection(self):
        base={'session':'s','document_id':1,'layer_ids':[2],'kind':'pixel'}
        for name in ('moveDocumentTop','moveDocumentBottom'):
            require_menu_target(base,name,base)
            for value in (None,{**base,'locked':True},{**base,'background':True},{**base,'same_parent':False}):
                with self.assertRaises(TaskCancelled):require_menu_target(value,name,base)
            with self.assertRaises(TaskCancelled):require_menu_target(base,name,{**base,'layer_ids':[3]})
